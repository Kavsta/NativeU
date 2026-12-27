// shreplay (macshgen 2026-12-26): offline replay of a shcap capture on the Metal GPU. Each captured draw is
// rendered in isolation with its real inputs (uniform images, vertex/index buffers, textures, samplers, the
// pass's colour targets as background) twice: with the stock fragment MSL and with a transformed one. The colour
// targets are compared byte for byte; the draw is then timed (GPUEndTime - GPUStartTime of a pass repeating
// the draw R times, min over rounds, arms interleaved).
// Isolation: depth and stencil tests are off in the replay (both arms alike), so it checks the fragment results
// and their cost, not inter-draw visibility; a shader that writes depth gets a Depth32Float target compared too.
//
// Build: clang++ -std=c++20 -O2 -fobjc-arc tools/shcap/shreplay.mm nWiiURuntime/src/msl_shgen.cpp -InWiiURuntime/include \
//          -framework Metal -framework Foundation -o shreplay
// Use:   shreplay <capture dir> <variant[,variant..]> [out.tsv]
//   variant "v:<name>" applies <name> to the vertex shader (fs column = vertex shader hash, depth always compared)
//   env: SHR_ROUNDS (5), SHR_TARGET_MS (1.0: R is grown until the stock pass takes this long), SHR_LIMIT (draws),
//        SHR_ONLY=<fs hash prefix>, SHR_NOTIME=1 (exactness only)
// Variants: see msl_variants.h (tools/shcap). "stock" compares the stock shader against itself (control).
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
#include "msl_variants.h"

namespace {
std::string root;
struct Shader { int stage; uint32_t ns, nu; std::string hash, entry, code; };
struct Tex { int type, format; uint32_t usage, w, h, d, levels, samples; };
struct Samp { int minf, magf, mip, au, av, aw; float bias, aniso; int cmp; float minlod, maxlod; int en_aniso, en_cmp; };
struct Buf { uint32_t usage, size; };
struct ColorDesc { int format, srcc, dstc, opc, srca, dsta, opa; uint32_t mask; int blend, en_mask; };
struct VB { uint32_t slot, pitch; int rate; uint32_t step; };
struct VA { uint32_t loc, slot; int fmt; uint32_t off; };
struct Pipe {
    uint64_t vs, fs; int prim, fill, cull, front; float dbc, dbclamp, dbs; int en_bias, en_clip, samples, a2c, cmp,
        en_dt, en_dw, en_st; uint32_t cmask, wmask; int st[8]; std::vector<ColorDesc> colors; int dsfmt, has_ds;
    std::vector<VB> vbs; std::vector<VA> attrs;
};
struct ColorT { uint64_t tex; uint32_t mip, layer; int load, store; float clear[4]; };
struct Pass { uint64_t id; long frame; std::vector<ColorT> colors; uint64_t depth_tex = 0; };
struct UniRef { uint32_t slot; std::string blob; uint32_t size; };
struct Draw {
    uint64_t pass; uint32_t seq; uint64_t pipe; int vp_set; float vp[6]; int sc_set; int sc[4]; uint32_t sref;
    float bc[4]; std::vector<std::pair<uint64_t, uint32_t>> vb; uint64_t ib; uint32_t iboff; int ibsize;
    std::vector<std::pair<uint64_t, uint64_t>> vsamp, fsamp; std::vector<UniRef> vu, fu;
    int indexed; uint32_t count, inst, first; int32_t voff; uint32_t first_inst; int depth_sampled;
};
struct Level { uint32_t mip, layer, w, h, d, size; std::string blob; };
std::unordered_map<uint64_t, Shader> shaders;
std::unordered_map<uint64_t, Tex> texs;
std::unordered_map<uint64_t, Samp> samps;
std::unordered_map<uint64_t, Buf> bufs;
std::unordered_map<uint64_t, Pipe> pipes;
std::map<uint64_t, Pass> passes;
std::vector<Draw> draws;
std::map<std::pair<uint64_t, uint64_t>, std::vector<Level>> texdata;   // (tex, pass)
std::map<std::pair<uint64_t, uint64_t>, std::string> bufdata;          // (buf, pass) -> blob
std::map<std::pair<uint64_t, uint32_t>, Level> colordata;              // (pass, idx)
std::map<std::pair<uint64_t, uint64_t>, Level> zdata;                  // (depth tex, pass) as R32F

std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
float hf(const std::string& s) { return std::strtof(s.c_str(), nullptr); }

void load_manifest() {
    std::ifstream f(root + "/manifest.txt");
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream is(line);
        std::string k;
        is >> k;
        auto F = [&] { std::string t; is >> t; return hf(t); };
        if (k == "S") {
            uint64_t id; char st; Shader s; uint32_t nsb, nst;
            is >> id >> st >> s.ns >> s.nu >> nsb >> nst >> s.hash >> s.entry;
            s.stage = st == 'v' ? 0 : 1;
            s.code = slurp(root + "/shaders/" + s.hash + ".msl");
            shaders[id] = s;
        } else if (k == "T") {
            uint64_t id; Tex t;
            is >> id >> t.type >> t.format >> t.usage >> t.w >> t.h >> t.d >> t.levels >> t.samples;
            texs[id] = t;
        } else if (k == "X") {
            uint64_t id; Samp s;
            is >> id >> s.minf >> s.magf >> s.mip >> s.au >> s.av >> s.aw;
            s.bias = F(); s.aniso = F(); is >> s.cmp; s.minlod = F(); s.maxlod = F(); is >> s.en_aniso >> s.en_cmp;
            samps[id] = s;
        } else if (k == "B") {
            uint64_t id; Buf b; is >> id >> b.usage >> b.size; bufs[id] = b;
        } else if (k == "P") {
            uint64_t id; Pipe p;
            is >> id >> p.vs >> p.fs >> p.prim >> p.fill >> p.cull >> p.front;
            p.dbc = F(); p.dbclamp = F(); p.dbs = F();
            is >> p.en_bias >> p.en_clip >> p.samples >> p.a2c >> p.cmp >> p.en_dt >> p.en_dw >> p.en_st >> p.cmask >> p.wmask;
            for (int& v : p.st) is >> v;
            uint32_t n; is >> n;
            for (uint32_t i = 0; i < n; ++i) {
                ColorDesc c;
                is >> c.format >> c.srcc >> c.dstc >> c.opc >> c.srca >> c.dsta >> c.opa >> c.mask >> c.blend >> c.en_mask;
                p.colors.push_back(c);
            }
            is >> p.dsfmt >> p.has_ds >> n;
            for (uint32_t i = 0; i < n; ++i) { VB v; is >> v.slot >> v.pitch >> v.rate >> v.step; p.vbs.push_back(v); }
            is >> n;
            for (uint32_t i = 0; i < n; ++i) { VA a; is >> a.loc >> a.slot >> a.fmt >> a.off; p.attrs.push_back(a); }
            pipes[id] = p;
        } else if (k == "R") {
            Pass p; uint32_t n; is >> p.id >> p.frame >> n;
            for (uint32_t i = 0; i < n; ++i) {
                ColorT c; is >> c.tex >> c.mip >> c.layer >> c.load >> c.store;
                for (float& v : c.clear) v = F();
                p.colors.push_back(c);
            }
            is >> p.depth_tex;
            passes[p.id] = p;
        } else if (k == "D") {
            Draw d; is >> d.pass >> d.seq >> d.pipe >> d.vp_set;
            for (float& v : d.vp) v = F();
            is >> d.sc_set;
            for (int& v : d.sc) is >> v;
            is >> d.sref;
            for (float& v : d.bc) v = F();
            uint32_t n; is >> n;
            for (uint32_t i = 0; i < n; ++i) { uint64_t b; uint32_t o; is >> b >> o; d.vb.push_back({b, o}); }
            is >> d.ib >> d.iboff >> d.ibsize;
            for (auto* arr : {&d.vsamp, &d.fsamp}) {
                is >> n;
                for (uint32_t i = 0; i < n; ++i) { uint64_t t, s; is >> t >> s; arr->push_back({t, s}); }
            }
            for (auto* arr : {&d.vu, &d.fu}) {
                is >> n;
                for (uint32_t i = 0; i < n; ++i) { UniRef u; is >> u.slot >> u.blob >> u.size; arr->push_back(u); }
            }
            is >> d.indexed >> d.count >> d.inst >> d.first >> d.voff >> d.first_inst >> d.depth_sampled;
            draws.push_back(d);
        } else if (k == "TD") {
            uint64_t t, p; Level l; is >> t >> p >> l.mip >> l.layer >> l.w >> l.h >> l.d >> l.size >> l.blob;
            texdata[{t, p}].push_back(l);
        } else if (k == "TZ") {  // depth texture copied to R32_FLOAT by the capture
            uint64_t t, p; Level l; is >> t >> p >> l.mip >> l.layer >> l.w >> l.h >> l.d >> l.size >> l.blob;
            zdata[{t, p}] = l;
        } else if (k == "BD") {
            uint64_t b, p; uint32_t size; std::string blob; is >> b >> p >> size >> blob; bufdata[{b, p}] = blob;
        } else if (k == "CD") {
            uint64_t t, p; uint32_t idx; Level l; is >> t >> p >> idx >> l.mip >> l.layer >> l.w >> l.h >> l.d >> l.size >> l.blob;
            colordata[{p, idx}] = l;
        }
    }
}

// ---------------------------------------------------------------- SDL -> Metal
MTLPixelFormat pf(int f) {
    switch (f) {
        case 1: return MTLPixelFormatA8Unorm;
        case 2: return MTLPixelFormatR8Unorm;
        case 3: return MTLPixelFormatRG8Unorm;
        case 4: return MTLPixelFormatRGBA8Unorm;
        case 5: return MTLPixelFormatR16Unorm;
        case 6: return MTLPixelFormatRG16Unorm;
        case 7: return MTLPixelFormatRGBA16Unorm;
        case 8: return MTLPixelFormatRGB10A2Unorm;
        case 9: return MTLPixelFormatB5G6R5Unorm;
        case 10: return MTLPixelFormatBGR5A1Unorm;
        case 11: return MTLPixelFormatABGR4Unorm;
        case 12: return MTLPixelFormatBGRA8Unorm;
        case 13: return MTLPixelFormatBC1_RGBA;
        case 14: return MTLPixelFormatBC2_RGBA;
        case 15: return MTLPixelFormatBC3_RGBA;
        case 16: return MTLPixelFormatBC4_RUnorm;
        case 17: return MTLPixelFormatBC5_RGUnorm;
        case 18: return MTLPixelFormatBC7_RGBAUnorm;
        case 19: return MTLPixelFormatBC6H_RGBFloat;
        case 20: return MTLPixelFormatBC6H_RGBUfloat;
        case 21: return MTLPixelFormatR8Snorm;
        case 22: return MTLPixelFormatRG8Snorm;
        case 23: return MTLPixelFormatRGBA8Snorm;
        case 24: return MTLPixelFormatR16Snorm;
        case 25: return MTLPixelFormatRG16Snorm;
        case 26: return MTLPixelFormatRGBA16Snorm;
        case 27: return MTLPixelFormatR16Float;
        case 28: return MTLPixelFormatRG16Float;
        case 29: return MTLPixelFormatRGBA16Float;
        case 30: return MTLPixelFormatR32Float;
        case 31: return MTLPixelFormatRG32Float;
        case 32: return MTLPixelFormatRGBA32Float;
        case 33: return MTLPixelFormatRG11B10Float;
        case 34: return MTLPixelFormatR8Uint;
        case 35: return MTLPixelFormatRG8Uint;
        case 36: return MTLPixelFormatRGBA8Uint;
        case 37: return MTLPixelFormatR16Uint;
        case 38: return MTLPixelFormatRG16Uint;
        case 39: return MTLPixelFormatRGBA16Uint;
        case 40: return MTLPixelFormatR32Uint;
        case 41: return MTLPixelFormatRG32Uint;
        case 42: return MTLPixelFormatRGBA32Uint;
        case 43: return MTLPixelFormatR8Sint;
        case 44: return MTLPixelFormatRG8Sint;
        case 45: return MTLPixelFormatRGBA8Sint;
        case 46: return MTLPixelFormatR16Sint;
        case 47: return MTLPixelFormatRG16Sint;
        case 48: return MTLPixelFormatRGBA16Sint;
        case 49: return MTLPixelFormatR32Sint;
        case 50: return MTLPixelFormatRG32Sint;
        case 51: return MTLPixelFormatRGBA32Sint;
        case 52: return MTLPixelFormatRGBA8Unorm_sRGB;
        case 53: return MTLPixelFormatBGRA8Unorm_sRGB;
        case 54: return MTLPixelFormatBC1_RGBA_sRGB;
        case 55: return MTLPixelFormatBC2_RGBA_sRGB;
        case 56: return MTLPixelFormatBC3_RGBA_sRGB;
        case 57: return MTLPixelFormatBC7_RGBAUnorm_sRGB;
        case 58: return MTLPixelFormatDepth16Unorm;
        case 59: case 60: case 61: case 62: return MTLPixelFormatDepth32Float;
        default: return MTLPixelFormatInvalid;
    }
}
bool is_bc(int f) { return (f >= 13 && f <= 20) || (f >= 54 && f <= 57); }
uint32_t bc_block_bytes(int f) { return (f == 13 || f == 16 || f == 54) ? 8 : 16; }
MTLVertexFormat vf(int f) {
    static const MTLVertexFormat t[] = {
        MTLVertexFormatInvalid, MTLVertexFormatInt, MTLVertexFormatInt2, MTLVertexFormatInt3, MTLVertexFormatInt4,
        MTLVertexFormatUInt, MTLVertexFormatUInt2, MTLVertexFormatUInt3, MTLVertexFormatUInt4, MTLVertexFormatFloat,
        MTLVertexFormatFloat2, MTLVertexFormatFloat3, MTLVertexFormatFloat4, MTLVertexFormatChar2, MTLVertexFormatChar4,
        MTLVertexFormatUChar2, MTLVertexFormatUChar4, MTLVertexFormatChar2Normalized, MTLVertexFormatChar4Normalized,
        MTLVertexFormatUChar2Normalized, MTLVertexFormatUChar4Normalized, MTLVertexFormatShort2, MTLVertexFormatShort4,
        MTLVertexFormatUShort2, MTLVertexFormatUShort4, MTLVertexFormatShort2Normalized, MTLVertexFormatShort4Normalized,
        MTLVertexFormatUShort2Normalized, MTLVertexFormatUShort4Normalized, MTLVertexFormatHalf2, MTLVertexFormatHalf4};
    return f >= 0 && f < (int)(sizeof t / sizeof t[0]) ? t[f] : MTLVertexFormatInvalid;
}
MTLBlendFactor bfac(int f) {
    static const MTLBlendFactor t[] = {MTLBlendFactorZero, MTLBlendFactorZero, MTLBlendFactorOne,
        MTLBlendFactorSourceColor, MTLBlendFactorOneMinusSourceColor, MTLBlendFactorDestinationColor,
        MTLBlendFactorOneMinusDestinationColor, MTLBlendFactorSourceAlpha, MTLBlendFactorOneMinusSourceAlpha,
        MTLBlendFactorDestinationAlpha, MTLBlendFactorOneMinusDestinationAlpha, MTLBlendFactorBlendColor,
        MTLBlendFactorOneMinusBlendColor, MTLBlendFactorSourceAlphaSaturated};
    return f >= 0 && f < 14 ? t[f] : MTLBlendFactorOne;
}
MTLBlendOperation bop(int o) {
    static const MTLBlendOperation t[] = {MTLBlendOperationAdd, MTLBlendOperationAdd, MTLBlendOperationSubtract,
        MTLBlendOperationReverseSubtract, MTLBlendOperationMin, MTLBlendOperationMax};
    return o >= 0 && o < 6 ? t[o] : MTLBlendOperationAdd;
}
MTLCompareFunction cmpf(int c) {
    static const MTLCompareFunction t[] = {MTLCompareFunctionAlways, MTLCompareFunctionNever, MTLCompareFunctionLess,
        MTLCompareFunctionEqual, MTLCompareFunctionLessEqual, MTLCompareFunctionGreater, MTLCompareFunctionNotEqual,
        MTLCompareFunctionGreaterEqual, MTLCompareFunctionAlways};
    return c >= 0 && c < 9 ? t[c] : MTLCompareFunctionAlways;
}
MTLPrimitiveType prim(int p) {
    static const MTLPrimitiveType t[] = {MTLPrimitiveTypeTriangle, MTLPrimitiveTypeTriangleStrip, MTLPrimitiveTypeLine,
        MTLPrimitiveTypeLineStrip, MTLPrimitiveTypePoint};
    return p >= 0 && p < 5 ? t[p] : MTLPrimitiveTypeTriangle;
}
MTLSamplerAddressMode addr(int a) {
    return a == 0 ? MTLSamplerAddressModeRepeat : a == 1 ? MTLSamplerAddressModeMirrorRepeat : MTLSamplerAddressModeClampToEdge;
}

id<MTLDevice> dev;
id<MTLCommandQueue> q;
std::unordered_map<std::string, id<MTLBuffer>> blob_bufs;
id<MTLBuffer> blob_buffer(const std::string& b, size_t min_size = 0) {
    const std::string key = b + "/" + std::to_string(min_size);
    auto it = blob_bufs.find(key);
    if (it != blob_bufs.end()) return it->second;
    std::string data = slurp(root + "/blob/" + b + ".bin");
    const size_t n = std::max<size_t>({data.size(), min_size, 16});
    id<MTLBuffer> buf = [dev newBufferWithLength:n options:MTLResourceStorageModeShared];
    std::memcpy(buf.contents, data.data(), data.size());
    blob_bufs[key] = buf;
    return buf;
}
std::map<std::pair<uint64_t, uint64_t>, id<MTLTexture>> tex_cache;
id<MTLTexture> texture_for(uint64_t tid, uint64_t pass, bool* complete) {
    auto key = std::make_pair(tid, pass);
    auto it = tex_cache.find(key);
    if (it != tex_cache.end()) return it->second;
    const auto& t = texs[tid];
    if (auto z = zdata.find(key); z != zdata.end()) {  // sampled depth: R32Float with the captured depth values
        MTLTextureDescriptor* zd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Float
                                                                                     width:t.w height:t.h mipmapped:NO];
        zd.storageMode = MTLStorageModeShared;
        zd.usage = MTLTextureUsageShaderRead;
        id<MTLTexture> zt = [dev newTextureWithDescriptor:zd];
        std::string data = slurp(root + "/blob/" + z->second.blob + ".bin");
        if (data.size() >= (size_t)t.w * t.h * 4)
            [zt replaceRegion:MTLRegionMake2D(0, 0, t.w, t.h) mipmapLevel:0 withBytes:data.data() bytesPerRow:t.w * 4];
        else *complete = false;
        tex_cache[key] = zt;
        return zt;
    }
    MTLTextureDescriptor* d = [MTLTextureDescriptor new];
    d.textureType = t.type == 1 ? MTLTextureType2DArray : t.type == 2 ? MTLTextureType3D
                    : t.type == 3 ? MTLTextureTypeCube : t.type == 4 ? MTLTextureTypeCubeArray : MTLTextureType2D;
    MTLPixelFormat f = pf(t.format);
    d.pixelFormat = f;
    d.width = t.w; d.height = t.h;
    if (t.type == 1) d.arrayLength = t.d;
    else if (t.type == 2) d.depth = t.d;
    else if (t.type == 4) d.arrayLength = t.d / 6;
    d.mipmapLevelCount = std::max(1u, t.levels);
    const bool depth = t.format >= 58 && t.format <= 62;
    d.storageMode = depth ? MTLStorageModePrivate : MTLStorageModeShared;
    d.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> tex = [dev newTextureWithDescriptor:d];
    auto dit = texdata.find(key);
    if (dit == texdata.end() || depth) {
        *complete = false;
    } else {
        for (const auto& l : dit->second) {
            std::string data = slurp(root + "/blob/" + l.blob + ".bin");
            uint32_t bpr, rows;
            if (is_bc(t.format)) { bpr = ((l.w + 3) / 4) * bc_block_bytes(t.format); rows = (l.h + 3) / 4; }
            else { rows = l.h; bpr = l.size / std::max(1u, l.h * l.d); }
            if (data.size() < (size_t)bpr * rows * l.d) { *complete = false; continue; }
            [tex replaceRegion:MTLRegionMake3D(0, 0, 0, l.w, l.h, l.d) mipmapLevel:l.mip slice:(t.type == 2 ? 0 : l.layer)
                     withBytes:data.data() bytesPerRow:bpr bytesPerImage:(NSUInteger)bpr * rows];
        }
    }
    tex_cache[key] = tex;
    return tex;
}
std::unordered_map<uint64_t, id<MTLSamplerState>> samp_cache;
id<MTLSamplerState> sampler_for(uint64_t sid) {
    auto it = samp_cache.find(sid);
    if (it != samp_cache.end()) return it->second;
    const auto& s = samps[sid];
    MTLSamplerDescriptor* d = [MTLSamplerDescriptor new];
    d.minFilter = s.minf ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.magFilter = s.magf ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.mipFilter = s.mip ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
    d.sAddressMode = addr(s.au); d.tAddressMode = addr(s.av); d.rAddressMode = addr(s.aw);
    d.lodMinClamp = s.minlod; d.lodMaxClamp = s.maxlod;
    d.maxAnisotropy = s.en_aniso ? std::max(1, (int)s.aniso) : 1;
    if (s.en_cmp) d.compareFunction = cmpf(s.cmp);
    id<MTLSamplerState> st = [dev newSamplerStateWithDescriptor:d];
    samp_cache[sid] = st;
    return st;
}

struct Lib { id<MTLFunction> fn; std::string err; };
std::map<std::string, Lib> lib_cache;
Lib function_for(const std::string& src, const std::string& entry, const shv::CompileOpts& o) {
    const std::string key = std::to_string(std::hash<std::string>{}(src)) + "/" + entry + "/" + o.key();
    auto it = lib_cache.find(key);
    if (it != lib_cache.end()) return it->second;
    MTLCompileOptions* opts = nil;
    if (o.any()) {
        opts = [MTLCompileOptions new];
        if (o.math_safe) opts.mathMode = MTLMathModeSafe;
        if (o.math_relaxed) opts.mathMode = MTLMathModeRelaxed;
        if (o.preserve_invariance) opts.preserveInvariance = YES;
        if (o.lang == 24) opts.languageVersion = MTLLanguageVersion2_4;
        if (o.lang == 30) opts.languageVersion = MTLLanguageVersion3_0;
        if (o.lang == 31) opts.languageVersion = MTLLanguageVersion3_1;
    }
    NSError* e = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:@(src.c_str()) options:opts error:&e];
    Lib r;
    if (lib) r.fn = [lib newFunctionWithName:@(entry.c_str())];
    if (!r.fn) r.err = e ? e.localizedDescription.UTF8String : "no function";
    lib_cache[key] = r;
    return r;
}
bool writes_depth(const std::string& fs) { return fs.find("[[depth(") != std::string::npos; }

struct Built { id<MTLRenderPipelineState> ps; std::string err; };
std::map<std::string, Built> pso_cache;
Built pipeline_for(uint64_t pid, const std::string& fs_src, const shv::CompileOpts& fo, bool depth,
                   const std::string* vs_src = nullptr) {
    const auto& p = pipes[pid];
    const std::string key = std::to_string(pid) + "/" + std::to_string(std::hash<std::string>{}(fs_src)) + fo.key() +
                            (vs_src ? "/v" + std::to_string(std::hash<std::string>{}(*vs_src)) : "") + (depth ? "/z" : "");
    auto it = pso_cache.find(key);
    if (it != pso_cache.end()) return it->second;
    Built b;
    const auto& vs = shaders[p.vs];
    Lib v = function_for(vs_src ? *vs_src : vs.code, vs.entry, shv::CompileOpts{});
    Lib f = function_for(fs_src, shaders[p.fs].entry, fo);
    if (!v.fn || !f.fn) { b.err = v.fn ? f.err : v.err; pso_cache[key] = b; return b; }
    MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = v.fn;
    d.fragmentFunction = f.fn;
    MTLVertexDescriptor* vd = [MTLVertexDescriptor vertexDescriptor];
    for (const auto& vb : p.vbs) {
        vd.layouts[16 + vb.slot].stride = vb.pitch;
        vd.layouts[16 + vb.slot].stepFunction = vb.rate ? MTLVertexStepFunctionPerInstance : MTLVertexStepFunctionPerVertex;
        vd.layouts[16 + vb.slot].stepRate = 1;
    }
    for (const auto& a : p.attrs) {
        vd.attributes[a.loc].format = vf(a.fmt);
        vd.attributes[a.loc].offset = a.off;
        vd.attributes[a.loc].bufferIndex = 16 + a.slot;
    }
    d.vertexDescriptor = vd;
    for (size_t i = 0; i < p.colors.size(); ++i) {
        const auto& c = p.colors[i];
        auto* ca = d.colorAttachments[i];
        ca.pixelFormat = pf(c.format);
        ca.blendingEnabled = c.blend ? YES : NO;
        ca.sourceRGBBlendFactor = bfac(c.srcc); ca.destinationRGBBlendFactor = bfac(c.dstc);
        ca.rgbBlendOperation = bop(c.opc);
        ca.sourceAlphaBlendFactor = bfac(c.srca); ca.destinationAlphaBlendFactor = bfac(c.dsta);
        ca.alphaBlendOperation = bop(c.opa);
        if (c.en_mask) {
            MTLColorWriteMask m = MTLColorWriteMaskNone;
            if (c.mask & 1) m |= MTLColorWriteMaskRed;
            if (c.mask & 2) m |= MTLColorWriteMaskGreen;
            if (c.mask & 4) m |= MTLColorWriteMaskBlue;
            if (c.mask & 8) m |= MTLColorWriteMaskAlpha;
            ca.writeMask = m;
        }
    }
    if (depth) d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
    NSError* e = nil;
    b.ps = [dev newRenderPipelineStateWithDescriptor:d error:&e];
    if (!b.ps) b.err = e ? e.localizedDescription.UTF8String : "pso";
    pso_cache[key] = b;
    return b;
}

struct Targets { std::vector<id<MTLTexture>> color; id<MTLTexture> depth = nil; uint32_t w = 0, h = 0; };
Targets make_targets(const Draw& d, bool depth) {
    Targets t;
    const auto& pass = passes[d.pass];
    for (size_t i = 0; i < pass.colors.size(); ++i) {
        const auto& c = pass.colors[i];
        const auto& tx = texs[c.tex];
        const uint32_t w = std::max(1u, tx.w >> c.mip), h = std::max(1u, tx.h >> c.mip);
        t.w = w; t.h = h;
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pf(tx.format)
                                                                                      width:w height:h mipmapped:NO];
        td.storageMode = MTLStorageModeShared;
        td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        t.color.push_back([dev newTextureWithDescriptor:td]);
    }
    if (depth && t.w) {
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                                                                      width:t.w height:t.h mipmapped:NO];
        td.storageMode = MTLStorageModePrivate;
        td.usage = MTLTextureUsageRenderTarget;
        t.depth = [dev newTextureWithDescriptor:td];
    }
    return t;
}
// Background: a fixed byte pattern (default; a discarded or uncovered pixel can never equal a shaded one by
// accident of the background) or, with SHR_BG=pass, the pass's captured result.
void fill_background(const Draw& d, Targets& t) {
    static const bool pass_bg = std::getenv("SHR_BG") && std::string(std::getenv("SHR_BG")) == "pass";
    if (!pass_bg) {
        for (id<MTLTexture> tx : t.color) {
            const size_t bpr = tx.width * 16;
            std::vector<uint8_t> pat(bpr * tx.height);
            for (size_t k = 0; k < pat.size(); ++k) pat[k] = (uint8_t)((k * 2654435761u) >> 13) | 0x21;
            [tx replaceRegion:MTLRegionMake2D(0, 0, tx.width, tx.height) mipmapLevel:0 withBytes:pat.data()
                  bytesPerRow:tx.width * [&]() -> size_t {
                      switch (tx.pixelFormat) {
                          case MTLPixelFormatR8Unorm: case MTLPixelFormatA8Unorm: case MTLPixelFormatR8Uint: return 1;
                          case MTLPixelFormatRG8Unorm: case MTLPixelFormatR16Float: case MTLPixelFormatR16Unorm: return 2;
                          case MTLPixelFormatRGBA16Float: case MTLPixelFormatRG32Float: case MTLPixelFormatRGBA16Unorm: return 8;
                          case MTLPixelFormatRGBA32Float: return 16;
                          default: return 4;
                      }
                  }()];
        }
        return;
    }
    for (size_t i = 0; i < t.color.size(); ++i) {
        auto it = colordata.find({d.pass, (uint32_t)i});
        id<MTLTexture> tx = t.color[i];
        if (it == colordata.end()) continue;
        std::string data = slurp(root + "/blob/" + it->second.blob + ".bin");
        const uint32_t bpr = it->second.size / std::max(1u, it->second.h);
        if (data.size() >= (size_t)bpr * tx.height && it->second.w == tx.width)
            [tx replaceRegion:MTLRegionMake2D(0, 0, tx.width, tx.height) mipmapLevel:0 withBytes:data.data() bytesPerRow:bpr];
    }
}
std::vector<std::string> read_targets(Targets& t) {
    std::vector<std::string> out;
    for (id<MTLTexture> tx : t.color) {
        const size_t bpp = [&]() -> size_t {
            switch (tx.pixelFormat) {
                case MTLPixelFormatR8Unorm: case MTLPixelFormatA8Unorm: case MTLPixelFormatR8Uint: return 1;
                case MTLPixelFormatRG8Unorm: case MTLPixelFormatR16Float: case MTLPixelFormatR16Unorm: return 2;
                case MTLPixelFormatRGBA16Float: case MTLPixelFormatRG32Float: case MTLPixelFormatRGBA16Unorm: return 8;
                case MTLPixelFormatRGBA32Float: return 16;
                default: return 4;
            }
        }();
        std::string s(tx.width * tx.height * bpp, '\0');
        [tx getBytes:s.data() bytesPerRow:tx.width * bpp fromRegion:MTLRegionMake2D(0, 0, tx.width, tx.height) mipmapLevel:0];
        out.push_back(std::move(s));
    }
    if (t.depth) {
        id<MTLBuffer> b = [dev newBufferWithLength:t.w * t.h * 4 options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
        [be copyFromTexture:t.depth sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                 sourceSize:MTLSizeMake(t.w, t.h, 1) toBuffer:b destinationOffset:0
        destinationBytesPerRow:t.w * 4 destinationBytesPerImage:t.w * t.h * 4];
        [be endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        out.emplace_back(static_cast<const char*>(b.contents), t.w * t.h * 4);
    }
    return out;
}

// Encodes the draw `reps` times into one pass; returns GPU ms (or -1 on error).
double run_draw(const Draw& d, id<MTLRenderPipelineState> ps, Targets& t, int reps, bool load_bg) {
    const auto& p = pipes[d.pipe];
    MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
    for (size_t i = 0; i < t.color.size(); ++i) {
        rp.colorAttachments[i].texture = t.color[i];
        rp.colorAttachments[i].loadAction = load_bg ? MTLLoadActionLoad : MTLLoadActionDontCare;
        rp.colorAttachments[i].storeAction = MTLStoreActionStore;
    }
    if (t.depth) {
        rp.depthAttachment.texture = t.depth;
        rp.depthAttachment.loadAction = MTLLoadActionClear;
        rp.depthAttachment.clearDepth = 0.5;
        rp.depthAttachment.storeAction = MTLStoreActionStore;
    }
    id<MTLCommandBuffer> cb = [q commandBuffer];
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
    [e setRenderPipelineState:ps];
    if (t.depth) {
        static id<MTLDepthStencilState> ds = nil;
        if (!ds) {
            MTLDepthStencilDescriptor* dd = [MTLDepthStencilDescriptor new];
            dd.depthCompareFunction = MTLCompareFunctionAlways;
            dd.depthWriteEnabled = YES;
            ds = [dev newDepthStencilStateWithDescriptor:dd];
        }
        [e setDepthStencilState:ds];
    }
    MTLViewport vp{0, 0, (double)t.w, (double)t.h, 0, 1};
    if (d.vp_set) vp = MTLViewport{d.vp[0], d.vp[1], d.vp[2], d.vp[3], d.vp[4], d.vp[5]};
    [e setViewport:vp];
    if (d.sc_set) {
        const int x = std::clamp(d.sc[0], 0, (int)t.w), y = std::clamp(d.sc[1], 0, (int)t.h);
        const int w = std::clamp(d.sc[2], 0, (int)t.w - x), h = std::clamp(d.sc[3], 0, (int)t.h - y);
        [e setScissorRect:MTLScissorRect{(NSUInteger)x, (NSUInteger)y, (NSUInteger)w, (NSUInteger)h}];
    }
    [e setCullMode:p.cull == 0 ? MTLCullModeNone : p.cull == 1 ? MTLCullModeFront : MTLCullModeBack];
    [e setFrontFacingWinding:p.front == 0 ? MTLWindingCounterClockwise : MTLWindingClockwise];
    [e setTriangleFillMode:p.fill ? MTLTriangleFillModeLines : MTLTriangleFillModeFill];
    if (p.en_bias) [e setDepthBias:p.dbc slopeScale:p.dbs clamp:p.dbclamp];
    [e setDepthClipMode:p.en_clip ? MTLDepthClipModeClip : MTLDepthClipModeClamp];
    [e setBlendColorRed:d.bc[0] green:d.bc[1] blue:d.bc[2] alpha:d.bc[3]];
    for (const auto& u : d.vu) [e setVertexBuffer:blob_buffer(u.blob, 65536) offset:0 atIndex:u.slot];
    for (const auto& u : d.fu) [e setFragmentBuffer:blob_buffer(u.blob, 65536) offset:0 atIndex:u.slot];
    for (size_t i = 0; i < d.vb.size(); ++i) {
        auto bit = bufdata.find({d.vb[i].first, d.pass});
        if (bit == bufdata.end()) continue;
        [e setVertexBuffer:blob_buffer(bit->second) offset:d.vb[i].second atIndex:16 + i];
    }
    bool complete = true;
    for (size_t i = 0; i < d.vsamp.size(); ++i) {
        if (!d.vsamp[i].first) continue;
        [e setVertexTexture:texture_for(d.vsamp[i].first, d.pass, &complete) atIndex:i];
        [e setVertexSamplerState:sampler_for(d.vsamp[i].second) atIndex:i];
    }
    for (size_t i = 0; i < d.fsamp.size(); ++i) {
        if (!d.fsamp[i].first) continue;
        [e setFragmentTexture:texture_for(d.fsamp[i].first, d.pass, &complete) atIndex:i];
        [e setFragmentSamplerState:sampler_for(d.fsamp[i].second) atIndex:i];
    }
    id<MTLBuffer> ib = nil;
    if (d.indexed) {
        auto bit = bufdata.find({d.ib, d.pass});
        if (bit == bufdata.end()) { [e endEncoding]; return -1; }
        ib = blob_buffer(bit->second);
    }
    for (int r = 0; r < reps; ++r) {
        if (d.indexed)
            [e drawIndexedPrimitives:prim(p.prim) indexCount:d.count
                           indexType:d.ibsize == 2 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32 indexBuffer:ib
                   indexBufferOffset:d.iboff + (NSUInteger)d.first * d.ibsize instanceCount:std::max(1u, d.inst)
                          baseVertex:d.voff baseInstance:d.first_inst];
        else
            [e drawPrimitives:prim(p.prim) vertexStart:d.first vertexCount:d.count instanceCount:std::max(1u, d.inst)
                 baseInstance:d.first_inst];
    }
    [e endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    if (cb.status != MTLCommandBufferStatusCompleted) return -1;
    return (cb.GPUEndTime - cb.GPUStartTime) * 1000.0;
}

struct Cmp { uint64_t bytes = 0, diff_bytes = 0; int maxd = 0; };
int verbose_w = 0;  // SHR_VERBOSE: print the first differing bytes (target width for coordinates)
Cmp compare(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    Cmp c;
    int shown = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        c.bytes += a[i].size();
        for (size_t k = 0; k < a[i].size() && k < b[i].size(); ++k) {
            if (a[i][k] != b[i][k]) {
                ++c.diff_bytes;
                if (verbose_w && shown < 12 && a[i].size() >= (size_t)verbose_w * 4) {
                    const size_t bpp = a[i].size() / ((size_t)verbose_w * (a[i].size() / ((size_t)verbose_w * 4) ));
                    const size_t px = k / bpp;
                    std::fprintf(stderr, "  diff t%zu x=%zu y=%zu byte%zu %u->%u\n", i, px % verbose_w, px / verbose_w,
                                 k % bpp, (unsigned)(uint8_t)a[i][k], (unsigned)(uint8_t)b[i][k]);
                    ++shown;
                }
                c.maxd = std::max(c.maxd, std::abs((int)(uint8_t)a[i][k] - (int)(uint8_t)b[i][k]));
            }
        }
    }
    return c;
}
}  // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc < 3) { std::fprintf(stderr, "usage: shreplay <capture dir> <variant[,..]> [out.tsv]\n"); return 2; }
        root = argv[1];
        std::vector<std::string> variants;
        { std::stringstream ss(argv[2]); std::string v; while (std::getline(ss, v, ',')) variants.push_back(v); }
        FILE* out = argc > 3 ? std::fopen(argv[3], "w") : stdout;
        const int rounds = std::getenv("SHR_ROUNDS") ? std::atoi(std::getenv("SHR_ROUNDS")) : 5;
        const double target = std::getenv("SHR_TARGET_MS") ? std::atof(std::getenv("SHR_TARGET_MS")) : 1.0;
        const size_t limit = std::getenv("SHR_LIMIT") ? std::atol(std::getenv("SHR_LIMIT")) : SIZE_MAX;
        const char* only = std::getenv("SHR_ONLY");
        const bool notime = std::getenv("SHR_NOTIME") != nullptr;
        dev = MTLCreateSystemDefaultDevice();
        q = [dev newCommandQueue];
        load_manifest();
        std::fprintf(stderr, "shreplay: %zu draws, %zu passes, %zu pipelines, %zu shaders, device %s\n", draws.size(),
                     passes.size(), pipes.size(), shaders.size(), dev.name.UTF8String);
        std::fprintf(out, "draw\tpass\tseq\tfs\tvariant\tapplies\tstatus\tbytes\tdiff_bytes\tmaxd\tctl_diff\treps\tstock_ms\tvar_ms\tcomplete\n");
        size_t n = 0;
        for (const auto& d : draws) {
            if (n++ >= limit) break;
            @autoreleasepool {
                auto pit = pipes.find(d.pipe);
                if (pit == pipes.end() || !shaders.count(pit->second.fs) || !shaders.count(pit->second.vs)) continue;
                const auto& fs = shaders[pit->second.fs];
                if (only && fs.hash.rfind(only, 0) != 0) continue;
                // depth target in the replay: the shader writes depth, or the draw writes depth (then discards are
                // observable in the depth buffer even when no colour is written)
                // vertex variants ("v:<variant>", e.g. v:inline) transform the vertex shader text instead and always
                // get a Depth32Float target, so the interpolated depth of every covered pixel is compared too
                const bool vvar_any = std::any_of(variants.begin(), variants.end(), [](const std::string& v) { return v.rfind("v:", 0) == 0; });
                const bool depth = vvar_any || writes_depth(fs.code) || (pit->second.has_ds && pit->second.en_dt && pit->second.en_dw);
                const auto& vsh = shaders[pit->second.vs];
                // fragment uniform image of slot 0 (variant applicability, e.g. the alpha-test word)
                std::string fu0;
                for (const auto& u : d.fu) if (u.slot == 0) fu0 = slurp(root + "/blob/" + u.blob + ".bin");
                Built stock = pipeline_for(d.pipe, fs.code, shv::CompileOpts{}, depth);
                for (const auto& vname : variants) {
                    const bool vvar = vname.rfind("v:", 0) == 0;
                    shv::Result vr = shv::apply(vvar ? vname.substr(2) : vname, vvar ? vsh.code : fs.code, fu0);
                    const char* status = "ok";
                    if (!stock.ps) status = "stock_fail";
                    Built var{};
                    if (stock.ps && vr.applies) {
                        var = vvar ? pipeline_for(d.pipe, fs.code, shv::CompileOpts{}, depth, &vr.text)
                                   : pipeline_for(d.pipe, vr.text, vr.opts, depth);
                        if (!var.ps) status = "var_fail";
                    }
                    if (!vr.applies && stock.ps) status = "n/a";
                    Cmp c{}, ctl{};
                    double ts = -1, tv = -1;
                    int reps = 1;
                    bool complete = true;
                    for (const auto& s : d.fsamp)
                        if (s.first && !texdata.count({s.first, d.pass}) && !zdata.count({s.first, d.pass})) complete = false;
                    if (stock.ps && var.ps) {
                        Targets t = make_targets(d, depth);
                        if (t.color.empty() && !t.depth) { status = "no_target"; }
                        else {
                            fill_background(d, t);
                            if (run_draw(d, stock.ps, t, 1, true) < 0) status = "run_fail";
                            auto a = read_targets(t);
                            fill_background(d, t);
                            run_draw(d, stock.ps, t, 1, true);
                            auto a2 = read_targets(t);
                            fill_background(d, t);
                            run_draw(d, var.ps, t, 1, true);
                            auto b = read_targets(t);
                            if (std::getenv("SHR_VERBOSE")) { verbose_w = (int)t.w; std::fprintf(stderr, "draw %zu %s:\n", n - 1, vname.c_str()); }
                            c = compare(a, b);
                            verbose_w = 0;
                            ctl = compare(a, a2);
                            if (!notime && std::string(status) == "ok") {
                                run_draw(d, stock.ps, t, 1, false);  // warm-up
                                run_draw(d, var.ps, t, 1, false);
                                double t1 = run_draw(d, stock.ps, t, 1, false);
                                while (t1 > 0 && t1 < target && reps < 4096) { reps *= 4; t1 = run_draw(d, stock.ps, t, reps, false); }
                                ts = tv = 1e9;
                                for (int r = 0; r < rounds; ++r) {
                                    ts = std::min(ts, run_draw(d, stock.ps, t, reps, false));
                                    tv = std::min(tv, run_draw(d, var.ps, t, reps, false));
                                }
                                ts /= reps; tv /= reps;
                            }
                        }
                    }
                    std::fprintf(out, "%zu\t%llu\t%u\t%s\t%s\t%d\t%s\t%llu\t%llu\t%d\t%llu\t%d\t%.6f\t%.6f\t%d\n", n - 1,
                                 (unsigned long long)d.pass, d.seq, (vvar ? vsh.hash : fs.hash).c_str(), vname.c_str(), vr.applies ? 1 : 0,
                                 status, (unsigned long long)c.bytes, (unsigned long long)c.diff_bytes, c.maxd,
                                 (unsigned long long)ctl.diff_bytes, reps, ts, tv, complete ? 1 : 0);
                    if (std::string(status) == "var_fail" || std::string(status) == "stock_fail")
                        std::fprintf(stderr, "draw %zu fs %s %s: %s\n", n - 1, fs.hash.c_str(), vname.c_str(),
                                     (stock.ps ? var.err : stock.err).substr(0, 400).c_str());
                }
            }
        }
        if (out != stdout) std::fclose(out);
    }
    return 0;
}

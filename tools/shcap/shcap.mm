// shcap (macshgen 2026-12-26): per-draw capture of the real Metal inputs of a NativeU Mac title, as a DYLD
// interposer on the SDL3 GPU API (no app rebuild, any title). Diagnostic only: never shipped, never in a release.
//
// Build:  clang++ -std=c++20 -O1 -fobjc-arc -dynamiclib tools/shcap/shcap.mm -I/opt/homebrew/include \
//           -L/opt/homebrew/lib -lSDL3 -o shcap.dylib
// Use:    DYLD_INSERT_LIBRARIES=/abs/shcap.dylib SHCAP_DIR=/abs/out SHCAP_FRAME=<n> <app binary> ...
//         SHCAP_FRAME = number of SDL_RenderPresent calls before the captured frame (frame n+1 is captured).
//         SHCAP_FRAMES=<k> captures k consecutive frames (default 1).
// Output (game-derived: keep under work/, never in a repo):
//   <dir>/manifest.txt   one line per object / pass / draw / data item (format in tools/shcap/README section of
//                        the research doc and in shreplay.mm's parser)
//   <dir>/blob/<h>.bin   content-addressed data (uniform images, buffers, texture levels, pass results)
//   <dir>/shaders/<h>.msl the MSL text exactly as handed to SDL_CreateGPUShader
// Inputs at draw time: uniforms are copied at the push; textures, vertex and index buffers are downloaded at the
// end of the render pass that used them (a pass cannot write what it samples, so the contents equal the ones
// the draws saw); the colour targets are downloaded after the pass (replay background). Depth/stencil formats
// are not downloaded (SDL cannot); draws that sample one are marked in the manifest.
#include <SDL3/SDL.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define INTERPOSE(rep, orig)                                                                    \
    __attribute__((used)) static struct {                                                       \
        const void* r;                                                                          \
        const void* o;                                                                          \
    } _ip_##orig __attribute__((section("__DATA,__interpose"))) = {(const void*)(rep), (const void*)(orig)};

namespace {
std::recursive_mutex mu;
std::string dir;
long first_frame = -1, nframes = 1;
std::atomic<long> frame{0};
SDL_GPUDevice* dev = nullptr;
FILE* man = nullptr;
uint64_t next_id = 1;

uint64_t fnv(const void* p, size_t n, uint64_t h = 14695981039346656037ull) {  // FNV-1a 64 = msl_source_hash
    auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}
std::string hex(uint64_t v) {
    char s[17];
    std::snprintf(s, sizeof s, "%016llx", (unsigned long long)v);
    return s;
}
bool init_env() {
    static int st = -1;
    if (st >= 0) return st == 1;
    const char* d = std::getenv("SHCAP_DIR");
    const char* f = std::getenv("SHCAP_FRAME");
    if (!d || !*d || !f) { st = 0; return false; }
    dir = d;
    first_frame = std::atol(f);
    if (const char* k = std::getenv("SHCAP_FRAMES")) nframes = std::max(1L, std::atol(k));
    mkdir(dir.c_str(), 0755);
    mkdir((dir + "/blob").c_str(), 0755);
    mkdir((dir + "/shaders").c_str(), 0755);
    man = std::fopen((dir + "/manifest.txt").c_str(), "w");
    std::fprintf(stderr, "shcap: dir=%s frame=%ld frames=%ld\n", d, first_frame, nframes);
    st = man ? 1 : 0;
    return st == 1;
}
bool capturing() {
    if (!init_env()) return false;
    const long f = frame.load();
    return f >= first_frame && f < first_frame + nframes;
}
std::unordered_set<uint64_t> written;
std::string put_blob(const void* p, size_t n) {
    const uint64_t h = fnv(p, n, n * 0x9e3779b97f4a7c15ull);
    const std::string name = hex(h);
    if (written.insert(h).second) {
        if (FILE* fp = std::fopen((dir + "/blob/" + name + ".bin").c_str(), "wb")) {
            std::fwrite(p, 1, n, fp);
            std::fclose(fp);
        }
    }
    return name;
}

struct ShaderRec { uint64_t id; int stage; uint32_t ns, nu, nsb, nst; std::string code, entry; bool dumped = false; std::string h; };
struct PipeRec { uint64_t id; std::string line; uint64_t vsid; uint64_t fsid; bool dumped = false; };
// pipelines keep copies of their shaders: SDL lets the caller release a shader once the pipeline exists
std::unordered_map<uint64_t, struct ShaderRec> pipe_shaders;  // shader id -> record (filled at pipeline creation)
struct TexRec { uint64_t id; SDL_GPUTextureCreateInfo ci; bool dumped = false; };
struct SampRec { uint64_t id; SDL_GPUSamplerCreateInfo ci; bool dumped = false; };
struct BufRec { uint64_t id; uint32_t usage, size; bool dumped = false; };
std::unordered_map<void*, ShaderRec> shaders;
std::unordered_map<void*, PipeRec> pipes;
std::unordered_map<void*, TexRec> texs;
std::unordered_map<void*, SampRec> samps;
std::unordered_map<void*, BufRec> bufs;

struct CmdState {
    std::vector<uint8_t> uni[2][4];  // [vertex/fragment][slot] last pushed image
    struct Dl { SDL_GPUTransferBuffer* tb; uint32_t size; std::string tag; };
    std::vector<Dl> dls;
};
std::unordered_map<SDL_GPUCommandBuffer*, CmdState> cmds;

struct PassState {
    uint64_t id; SDL_GPUCommandBuffer* cmd; bool cap;
    std::vector<SDL_GPUColorTargetInfo> colors; bool has_depth = false; SDL_GPUDepthStencilTargetInfo depth{};
    void* pipe = nullptr;
    SDL_GPUBufferBinding vb[16]{}; uint32_t nvb = 0;
    SDL_GPUBufferBinding ib{}; int ibsize = 0;
    SDL_GPUTextureSamplerBinding vsamp[16]{}, fsamp[16]{}; uint32_t nvs = 0, nfs = 0;
    bool vp_set = false; SDL_GPUViewport vp{}; bool sc_set = false; SDL_Rect sc{};
    uint8_t sref = 0; SDL_FColor bc{0, 0, 0, 0};
    std::unordered_set<void*> used_tex, used_buf;
    uint32_t seq = 0;
};
std::unordered_map<SDL_GPURenderPass*, PassState> passes;

bool depth_format(SDL_GPUTextureFormat f) {
    return f == SDL_GPU_TEXTUREFORMAT_D16_UNORM || f == SDL_GPU_TEXTUREFORMAT_D24_UNORM ||
           f == SDL_GPU_TEXTUREFORMAT_D32_FLOAT || f == SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT ||
           f == SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
}

std::unordered_set<uint64_t> dumped_shaders;
void dump_shader_rec(ShaderRec& r) {
    if (dumped_shaders.count(r.id)) return;
    r.h = hex(fnv(r.code.data(), r.code.size()));
    if (FILE* fp = std::fopen((dir + "/shaders/" + r.h + ".msl").c_str(), "wb")) {
        std::fwrite(r.code.data(), 1, r.code.size(), fp);
        std::fclose(fp);
    }
    std::fprintf(man, "S %llu %c %u %u %u %u %s %s\n", (unsigned long long)r.id, r.stage == 0 ? 'v' : 'f', r.ns,
                 r.nu, r.nsb, r.nst, r.h.c_str(), r.entry.c_str());
    dumped_shaders.insert(r.id);
}
uint64_t tex_id(void* t) {
    auto it = texs.find(t);
    if (it == texs.end()) return 0;
    auto& r = it->second;
    if (!r.dumped) {
        const auto& c = r.ci;
        std::fprintf(man, "T %llu %d %d %u %u %u %u %u %d\n", (unsigned long long)r.id, (int)c.type, (int)c.format,
                     (unsigned)c.usage, c.width, c.height, c.layer_count_or_depth, c.num_levels, (int)c.sample_count);
        r.dumped = true;
    }
    return r.id;
}
uint64_t samp_id(void* s) {
    auto it = samps.find(s);
    if (it == samps.end()) return 0;
    auto& r = it->second;
    if (!r.dumped) {
        const auto& c = r.ci;
        std::fprintf(man, "X %llu %d %d %d %d %d %d %a %a %d %a %a %d %d\n", (unsigned long long)r.id, (int)c.min_filter,
                     (int)c.mag_filter, (int)c.mipmap_mode, (int)c.address_mode_u, (int)c.address_mode_v,
                     (int)c.address_mode_w, c.mip_lod_bias, c.max_anisotropy, (int)c.compare_op, c.min_lod, c.max_lod,
                     c.enable_anisotropy ? 1 : 0, c.enable_compare ? 1 : 0);
        r.dumped = true;
    }
    return r.id;
}
uint64_t buf_id(void* b) {
    auto it = bufs.find(b);
    if (it == bufs.end()) return 0;
    auto& r = it->second;
    if (!r.dumped) {
        std::fprintf(man, "B %llu %u %u\n", (unsigned long long)r.id, r.usage, r.size);
        r.dumped = true;
    }
    return r.id;
}
uint64_t pipe_id(void* p) {
    auto it = pipes.find(p);
    if (it == pipes.end()) return 0;
    auto& r = it->second;
    if (!r.dumped) {
        uint64_t vs = 0, fs = 0;
        if (auto it = pipe_shaders.find(r.vsid); it != pipe_shaders.end()) { dump_shader_rec(it->second); vs = r.vsid; }
        if (auto it = pipe_shaders.find(r.fsid); it != pipe_shaders.end()) { dump_shader_rec(it->second); fs = r.fsid; }
        std::fprintf(man, "P %llu %llu %llu %s\n", (unsigned long long)r.id, (unsigned long long)vs,
                     (unsigned long long)fs, r.line.c_str());
        r.dumped = true;
    }
    return r.id;
}

void queue_download_tex(SDL_GPUCopyPass* cp, CmdState& cs, void* t, uint32_t mip, uint32_t layer, const std::string& tag) {
    auto& r = texs[t];
    const auto& c = r.ci;
    const uint32_t w = std::max(1u, c.width >> mip), h = std::max(1u, c.height >> mip);
    const uint32_t d = c.type == SDL_GPU_TEXTURETYPE_3D ? std::max(1u, c.layer_count_or_depth >> mip) : 1;
    const uint32_t size = SDL_CalculateGPUTextureFormatSize(c.format, w, h, d);
    if (size == 0) return;
    SDL_GPUTransferBufferCreateInfo tci{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, size, 0};
    auto* tb = SDL_CreateGPUTransferBuffer(dev, &tci);
    if (!tb) return;
    SDL_GPUTextureRegion reg{};
    reg.texture = static_cast<SDL_GPUTexture*>(t);
    reg.mip_level = mip;
    reg.layer = c.type == SDL_GPU_TEXTURETYPE_3D ? 0 : layer;
    reg.w = w; reg.h = h; reg.d = d;
    SDL_GPUTextureTransferInfo dst{tb, 0, 0, 0};
    SDL_DownloadFromGPUTexture(cp, &reg, &dst);
    char extra[96];
    std::snprintf(extra, sizeof extra, " %u %u %u %u %u", mip, layer, w, h, d);
    cs.dls.push_back({tb, size, tag + extra});
}
void queue_download_buf(SDL_GPUCopyPass* cp, CmdState& cs, void* b, const std::string& tag) {
    auto& r = bufs[b];
    if (r.size == 0) return;
    SDL_GPUTransferBufferCreateInfo tci{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, r.size, 0};
    auto* tb = SDL_CreateGPUTransferBuffer(dev, &tci);
    if (!tb) return;
    SDL_GPUBufferRegion reg{static_cast<SDL_GPUBuffer*>(b), 0, r.size};
    SDL_GPUTransferBufferLocation dst{tb, 0};
    SDL_DownloadFromGPUBuffer(cp, &reg, &dst);
    cs.dls.push_back({tb, r.size, tag});
}
void finish_downloads(SDL_GPUCommandBuffer* cmd, SDL_GPUFence* fence) {
    auto it = cmds.find(cmd);
    if (it == cmds.end()) return;
    if (!it->second.dls.empty() && fence) {
        SDL_WaitForGPUFences(dev, true, &fence, 1);
        for (auto& d : it->second.dls) {
            void* p = SDL_MapGPUTransferBuffer(dev, d.tb, false);
            std::string name = p ? put_blob(p, d.size) : std::string("-");
            if (p) SDL_UnmapGPUTransferBuffer(dev, d.tb);
            SDL_ReleaseGPUTransferBuffer(dev, d.tb);
            std::fprintf(man, "%s %u %s\n", d.tag.c_str(), d.size, name.c_str());
        }
        std::fflush(man);
    }
    cmds.erase(it);
}

// Depth textures cannot be downloaded through SDL: a sampled 2D depth texture is copied by a draw into an R32_FLOAT
// colour texture (exact texel reads), which is downloaded instead ("TZ" lines; the replay binds an R32Float texture).
const char* kDepthCopyVs = "#include <metal_stdlib>\nusing namespace metal;\nstruct O { float4 p [[position]]; };\n"
    "vertex O main0(uint v [[vertex_id]]) { O o; float2 q = float2((v << 1) & 2, v & 2); o.p = float4(q * 2.0 - 1.0, 0, 1); return o; }\n";
const char* kDepthCopyFs = "#include <metal_stdlib>\nusing namespace metal;\nstruct O { float4 c [[color(0)]]; };\n"
    "fragment O main0(float4 p [[position]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { O o; o.c = float4(t.read(uint2(p.xy)).x, 0, 0, 1); return o; }\n";
SDL_GPUGraphicsPipeline* depth_copy_pipe = nullptr;
SDL_GPUSampler* depth_copy_samp = nullptr;
std::unordered_map<void*, SDL_GPUTexture*> depth_copy_rt;  // per depth texture (no cycling between two sources)
SDL_GPUTexture* depth_to_r32f(SDL_GPUCommandBuffer* cmd, void* t, uint32_t w, uint32_t h) {
    if (!depth_copy_pipe) {
        SDL_GPUShaderCreateInfo vi{std::strlen(kDepthCopyVs), (const Uint8*)kDepthCopyVs, "main0", SDL_GPU_SHADERFORMAT_MSL,
                                   SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, 0, 0, 0};
        SDL_GPUShaderCreateInfo fi{std::strlen(kDepthCopyFs), (const Uint8*)kDepthCopyFs, "main0", SDL_GPU_SHADERFORMAT_MSL,
                                   SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0, 0, 0, 0};
        SDL_GPUShader* vs = SDL_CreateGPUShader(dev, &vi);
        SDL_GPUShader* fs = SDL_CreateGPUShader(dev, &fi);
        if (!vs || !fs) return nullptr;
        SDL_GPUColorTargetDescription ctd{};
        ctd.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.target_info.color_target_descriptions = &ctd;
        pi.target_info.num_color_targets = 1;
        depth_copy_pipe = SDL_CreateGPUGraphicsPipeline(dev, &pi);
        SDL_ReleaseGPUShader(dev, vs);
        SDL_ReleaseGPUShader(dev, fs);
        SDL_GPUSamplerCreateInfo si{};
        depth_copy_samp = SDL_CreateGPUSampler(dev, &si);
        if (!depth_copy_pipe || !depth_copy_samp) return nullptr;
    }
    auto& rt = depth_copy_rt[t];
    if (!rt) {
        SDL_GPUTextureCreateInfo ci{SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
                                    SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, w, h, 1, 1,
                                    SDL_GPU_SAMPLECOUNT_1, 0};
        rt = SDL_CreateGPUTexture(dev, &ci);
        if (!rt) return nullptr;
    }
    SDL_GPUColorTargetInfo ct{};
    ct.texture = rt;
    ct.load_op = SDL_GPU_LOADOP_DONT_CARE;
    ct.store_op = SDL_GPU_STOREOP_STORE;
    ct.cycle = false;
    auto* rp = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
    if (!rp) return nullptr;
    SDL_BindGPUGraphicsPipeline(rp, depth_copy_pipe);
    SDL_GPUTextureSamplerBinding b{static_cast<SDL_GPUTexture*>(t), depth_copy_samp};
    SDL_BindGPUFragmentSamplers(rp, 0, &b, 1);
    SDL_DrawGPUPrimitives(rp, 3, 1, 0, 0);
    SDL_EndGPURenderPass(rp);
    return rt;
}
}  // namespace

// ---------------------------------------------------------------- object creation
static SDL_GPUDevice* my_CreateGPUDevice(SDL_GPUShaderFormat f, bool dbg, const char* name) {
    auto* d = SDL_CreateGPUDevice(f, dbg, name);
    std::lock_guard<std::recursive_mutex> l(mu);
    if (!dev) dev = d;
    return d;
}
INTERPOSE(my_CreateGPUDevice, SDL_CreateGPUDevice)
static SDL_GPUDevice* my_CreateGPUDeviceWithProperties(SDL_PropertiesID p) {
    auto* d = SDL_CreateGPUDeviceWithProperties(p);
    std::lock_guard<std::recursive_mutex> l(mu);
    if (!dev) dev = d;
    return d;
}
INTERPOSE(my_CreateGPUDeviceWithProperties, SDL_CreateGPUDeviceWithProperties)

static SDL_GPUShader* my_CreateGPUShader(SDL_GPUDevice* d, const SDL_GPUShaderCreateInfo* ci) {
    auto* s = SDL_CreateGPUShader(d, ci);
    if (s && init_env()) {
        std::lock_guard<std::recursive_mutex> l(mu);
        if (!dev) dev = d;
        ShaderRec r{next_id++, (int)ci->stage, ci->num_samplers, ci->num_uniform_buffers, ci->num_storage_buffers,
                    ci->num_storage_textures, std::string(reinterpret_cast<const char*>(ci->code), ci->code_size),
                    ci->entrypoint ? ci->entrypoint : "main0"};
        while (!r.code.empty() && r.code.back() == '\0') r.code.pop_back();
        shaders[s] = std::move(r);
    }
    return s;
}
INTERPOSE(my_CreateGPUShader, SDL_CreateGPUShader)
static void my_ReleaseGPUShader(SDL_GPUDevice* d, SDL_GPUShader* s) {
    { std::lock_guard<std::recursive_mutex> l(mu); shaders.erase(s); }
    SDL_ReleaseGPUShader(d, s);
}
INTERPOSE(my_ReleaseGPUShader, SDL_ReleaseGPUShader)

static SDL_GPUGraphicsPipeline* my_CreateGPUGraphicsPipeline(SDL_GPUDevice* d, const SDL_GPUGraphicsPipelineCreateInfo* ci) {
    auto* p = SDL_CreateGPUGraphicsPipeline(d, ci);
    if (p && init_env()) {
        std::lock_guard<std::recursive_mutex> l(mu);
        std::string s;
        char b[256];
        const auto& rs = ci->rasterizer_state;
        const auto& ds = ci->depth_stencil_state;
        std::snprintf(b, sizeof b, "%d %d %d %d %a %a %a %d %d %d %d %d %d %d %d %u %u", (int)ci->primitive_type,
                      (int)rs.fill_mode, (int)rs.cull_mode, (int)rs.front_face, rs.depth_bias_constant_factor,
                      rs.depth_bias_clamp, rs.depth_bias_slope_factor, rs.enable_depth_bias, rs.enable_depth_clip,
                      (int)ci->multisample_state.sample_count, ci->multisample_state.enable_alpha_to_coverage,
                      (int)ds.compare_op, ds.enable_depth_test, ds.enable_depth_write, ds.enable_stencil_test,
                      ds.compare_mask, ds.write_mask);
        s += b;
        for (const auto* st : {&ds.front_stencil_state, &ds.back_stencil_state}) {
            std::snprintf(b, sizeof b, " %d %d %d %d", (int)st->fail_op, (int)st->pass_op, (int)st->depth_fail_op,
                          (int)st->compare_op);
            s += b;
        }
        const auto& ti = ci->target_info;
        std::snprintf(b, sizeof b, " %u", ti.num_color_targets);
        s += b;
        for (uint32_t i = 0; i < ti.num_color_targets; ++i) {
            const auto& c = ti.color_target_descriptions[i];
            const auto& bs = c.blend_state;
            std::snprintf(b, sizeof b, " %d %d %d %d %d %d %d %u %d %d", (int)c.format, (int)bs.src_color_blendfactor,
                          (int)bs.dst_color_blendfactor, (int)bs.color_blend_op, (int)bs.src_alpha_blendfactor,
                          (int)bs.dst_alpha_blendfactor, (int)bs.alpha_blend_op, (unsigned)bs.color_write_mask,
                          bs.enable_blend, bs.enable_color_write_mask);
            s += b;
        }
        std::snprintf(b, sizeof b, " %d %d", (int)ti.depth_stencil_format, ti.has_depth_stencil_target);
        s += b;
        const auto& vi = ci->vertex_input_state;
        std::snprintf(b, sizeof b, " %u", vi.num_vertex_buffers);
        s += b;
        for (uint32_t i = 0; i < vi.num_vertex_buffers; ++i) {
            const auto& v = vi.vertex_buffer_descriptions[i];
            std::snprintf(b, sizeof b, " %u %u %d %u", v.slot, v.pitch, (int)v.input_rate, v.instance_step_rate);
            s += b;
        }
        std::snprintf(b, sizeof b, " %u", vi.num_vertex_attributes);
        s += b;
        for (uint32_t i = 0; i < vi.num_vertex_attributes; ++i) {
            const auto& a = vi.vertex_attributes[i];
            std::snprintf(b, sizeof b, " %u %u %d %u", a.location, a.buffer_slot, (int)a.format, a.offset);
            s += b;
        }
        uint64_t ids[2] = {0, 0};
        int k = 0;
        for (void* sh : {(void*)ci->vertex_shader, (void*)ci->fragment_shader}) {
            auto it = shaders.find(sh);
            if (it != shaders.end()) { ids[k] = it->second.id; pipe_shaders.emplace(it->second.id, it->second); }
            ++k;
        }
        pipes[p] = PipeRec{next_id++, s, ids[0], ids[1]};
    }
    return p;
}
INTERPOSE(my_CreateGPUGraphicsPipeline, SDL_CreateGPUGraphicsPipeline)
static void my_ReleaseGPUGraphicsPipeline(SDL_GPUDevice* d, SDL_GPUGraphicsPipeline* p) {
    { std::lock_guard<std::recursive_mutex> l(mu); pipes.erase(p); }
    SDL_ReleaseGPUGraphicsPipeline(d, p);
}
INTERPOSE(my_ReleaseGPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline)

static SDL_GPUTexture* my_CreateGPUTexture(SDL_GPUDevice* d, const SDL_GPUTextureCreateInfo* ci) {
    auto* t = SDL_CreateGPUTexture(d, ci);
    if (t && init_env()) { std::lock_guard<std::recursive_mutex> l(mu); texs[t] = TexRec{next_id++, *ci}; }
    return t;
}
INTERPOSE(my_CreateGPUTexture, SDL_CreateGPUTexture)
static void my_ReleaseGPUTexture(SDL_GPUDevice* d, SDL_GPUTexture* t) {
    { std::lock_guard<std::recursive_mutex> l(mu); texs.erase(t); }
    SDL_ReleaseGPUTexture(d, t);
}
INTERPOSE(my_ReleaseGPUTexture, SDL_ReleaseGPUTexture)
static SDL_GPUSampler* my_CreateGPUSampler(SDL_GPUDevice* d, const SDL_GPUSamplerCreateInfo* ci) {
    auto* s = SDL_CreateGPUSampler(d, ci);
    if (s && init_env()) { std::lock_guard<std::recursive_mutex> l(mu); samps[s] = SampRec{next_id++, *ci}; }
    return s;
}
INTERPOSE(my_CreateGPUSampler, SDL_CreateGPUSampler)
static void my_ReleaseGPUSampler(SDL_GPUDevice* d, SDL_GPUSampler* s) {
    { std::lock_guard<std::recursive_mutex> l(mu); samps.erase(s); }
    SDL_ReleaseGPUSampler(d, s);
}
INTERPOSE(my_ReleaseGPUSampler, SDL_ReleaseGPUSampler)
static SDL_GPUBuffer* my_CreateGPUBuffer(SDL_GPUDevice* d, const SDL_GPUBufferCreateInfo* ci) {
    auto* b = SDL_CreateGPUBuffer(d, ci);
    if (b && init_env()) { std::lock_guard<std::recursive_mutex> l(mu); bufs[b] = BufRec{next_id++, (uint32_t)ci->usage, ci->size}; }
    return b;
}
INTERPOSE(my_CreateGPUBuffer, SDL_CreateGPUBuffer)
static void my_ReleaseGPUBuffer(SDL_GPUDevice* d, SDL_GPUBuffer* b) {
    { std::lock_guard<std::recursive_mutex> l(mu); bufs.erase(b); }
    SDL_ReleaseGPUBuffer(d, b);
}
INTERPOSE(my_ReleaseGPUBuffer, SDL_ReleaseGPUBuffer)

// ---------------------------------------------------------------- frame boundary
static bool my_RenderPresent(SDL_Renderer* r) {
    const bool ok = SDL_RenderPresent(r);
    const long f = ++frame;
    if (init_env() && f == first_frame + nframes) {
        std::lock_guard<std::recursive_mutex> l(mu);
        std::fprintf(man, "E %ld\n", f);
        std::fflush(man);
        std::fprintf(stderr, "shcap: frames %ld..%ld captured\n", first_frame, f - 1);
    }
    return ok;
}
INTERPOSE(my_RenderPresent, SDL_RenderPresent)

// ---------------------------------------------------------------- command state
static void my_PushGPUVertexUniformData(SDL_GPUCommandBuffer* c, Uint32 slot, const void* data, Uint32 len) {
    if (init_env() && slot < 4) {
        std::lock_guard<std::recursive_mutex> l(mu);
        auto& v = cmds[c].uni[0][slot];
        v.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + len);
    }
    SDL_PushGPUVertexUniformData(c, slot, data, len);
}
INTERPOSE(my_PushGPUVertexUniformData, SDL_PushGPUVertexUniformData)
static void my_PushGPUFragmentUniformData(SDL_GPUCommandBuffer* c, Uint32 slot, const void* data, Uint32 len) {
    if (init_env() && slot < 4) {
        std::lock_guard<std::recursive_mutex> l(mu);
        auto& v = cmds[c].uni[1][slot];
        v.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + len);
    }
    SDL_PushGPUFragmentUniformData(c, slot, data, len);
}
INTERPOSE(my_PushGPUFragmentUniformData, SDL_PushGPUFragmentUniformData)

static SDL_GPURenderPass* my_BeginGPURenderPass(SDL_GPUCommandBuffer* c, const SDL_GPUColorTargetInfo* col, Uint32 n,
                                                const SDL_GPUDepthStencilTargetInfo* ds) {
    auto* p = SDL_BeginGPURenderPass(c, col, n, ds);
    if (p && capturing()) {
        std::lock_guard<std::recursive_mutex> l(mu);
        PassState s;
        s.id = next_id++;
        s.cmd = c;
        s.cap = true;
        s.colors.assign(col, col + n);
        if (ds) { s.has_depth = true; s.depth = *ds; }
        std::string line = "R " + std::to_string(s.id) + " " + std::to_string(frame.load()) + " " + std::to_string(n);
        char b[200];
        for (uint32_t i = 0; i < n; ++i) {
            std::snprintf(b, sizeof b, " %llu %u %u %d %d %a %a %a %a", (unsigned long long)tex_id(col[i].texture),
                          col[i].mip_level, col[i].layer_or_depth_plane, (int)col[i].load_op, (int)col[i].store_op,
                          col[i].clear_color.r, col[i].clear_color.g, col[i].clear_color.b, col[i].clear_color.a);
            line += b;
        }
        if (ds) {
            std::snprintf(b, sizeof b, " %llu %a %d %d %d %d %u %u %u", (unsigned long long)tex_id(ds->texture),
                          ds->clear_depth, (int)ds->load_op, (int)ds->store_op, (int)ds->stencil_load_op,
                          (int)ds->stencil_store_op, ds->clear_stencil, ds->mip_level, ds->layer);
            line += b;
        } else {
            line += " 0";
        }
        std::fprintf(man, "%s\n", line.c_str());
        passes[p] = std::move(s);
    }
    return p;
}
INTERPOSE(my_BeginGPURenderPass, SDL_BeginGPURenderPass)

#define PASS_OR_RETURN(p)                                   \
    std::lock_guard<std::recursive_mutex> l(mu);            \
    auto it_ = passes.find(p);                              \
    if (it_ == passes.end()) return;                        \
    auto& ps = it_->second;

static void my_BindGPUGraphicsPipeline(SDL_GPURenderPass* p, SDL_GPUGraphicsPipeline* g) {
    SDL_BindGPUGraphicsPipeline(p, g);
    PASS_OR_RETURN(p)
    ps.pipe = g;
}
INTERPOSE(my_BindGPUGraphicsPipeline, SDL_BindGPUGraphicsPipeline)
static void my_BindGPUVertexBuffers(SDL_GPURenderPass* p, Uint32 first, const SDL_GPUBufferBinding* b, Uint32 n) {
    SDL_BindGPUVertexBuffers(p, first, b, n);
    PASS_OR_RETURN(p)
    for (uint32_t i = 0; i < n && first + i < 16; ++i) ps.vb[first + i] = b[i];
    ps.nvb = std::max(ps.nvb, std::min(16u, first + n));
}
INTERPOSE(my_BindGPUVertexBuffers, SDL_BindGPUVertexBuffers)
static void my_BindGPUIndexBuffer(SDL_GPURenderPass* p, const SDL_GPUBufferBinding* b, SDL_GPUIndexElementSize s) {
    SDL_BindGPUIndexBuffer(p, b, s);
    PASS_OR_RETURN(p)
    ps.ib = *b;
    ps.ibsize = s == SDL_GPU_INDEXELEMENTSIZE_16BIT ? 2 : 4;
}
INTERPOSE(my_BindGPUIndexBuffer, SDL_BindGPUIndexBuffer)
static void my_BindGPUVertexSamplers(SDL_GPURenderPass* p, Uint32 first, const SDL_GPUTextureSamplerBinding* b, Uint32 n) {
    SDL_BindGPUVertexSamplers(p, first, b, n);
    PASS_OR_RETURN(p)
    for (uint32_t i = 0; i < n && first + i < 16; ++i) ps.vsamp[first + i] = b[i];
    ps.nvs = std::max(ps.nvs, std::min(16u, first + n));
}
INTERPOSE(my_BindGPUVertexSamplers, SDL_BindGPUVertexSamplers)
static void my_BindGPUFragmentSamplers(SDL_GPURenderPass* p, Uint32 first, const SDL_GPUTextureSamplerBinding* b, Uint32 n) {
    SDL_BindGPUFragmentSamplers(p, first, b, n);
    PASS_OR_RETURN(p)
    for (uint32_t i = 0; i < n && first + i < 16; ++i) ps.fsamp[first + i] = b[i];
    ps.nfs = std::max(ps.nfs, std::min(16u, first + n));
}
INTERPOSE(my_BindGPUFragmentSamplers, SDL_BindGPUFragmentSamplers)
static void my_SetGPUViewport(SDL_GPURenderPass* p, const SDL_GPUViewport* v) {
    SDL_SetGPUViewport(p, v);
    PASS_OR_RETURN(p)
    ps.vp = *v;
    ps.vp_set = true;
}
INTERPOSE(my_SetGPUViewport, SDL_SetGPUViewport)
static void my_SetGPUScissor(SDL_GPURenderPass* p, const SDL_Rect* r) {
    SDL_SetGPUScissor(p, r);
    PASS_OR_RETURN(p)
    ps.sc = *r;
    ps.sc_set = true;
}
INTERPOSE(my_SetGPUScissor, SDL_SetGPUScissor)
static void my_SetGPUStencilReference(SDL_GPURenderPass* p, Uint8 r) {
    SDL_SetGPUStencilReference(p, r);
    PASS_OR_RETURN(p)
    ps.sref = r;
}
INTERPOSE(my_SetGPUStencilReference, SDL_SetGPUStencilReference)
static void my_SetGPUBlendConstants(SDL_GPURenderPass* p, SDL_FColor c) {
    SDL_SetGPUBlendConstants(p, c);
    PASS_OR_RETURN(p)
    ps.bc = c;
}
INTERPOSE(my_SetGPUBlendConstants, SDL_SetGPUBlendConstants)

static void record_draw(PassState& ps, bool indexed, uint32_t count, uint32_t inst, uint32_t first, int32_t voff,
                        uint32_t first_inst) {
    auto& cs = cmds[ps.cmd];
    std::string line = "D " + std::to_string(ps.id) + " " + std::to_string(ps.seq++) + " " +
                       std::to_string(pipe_id(ps.pipe));
    char b[256];
    std::snprintf(b, sizeof b, " %d %a %a %a %a %a %a %d %d %d %d %d %u %a %a %a %a", ps.vp_set ? 1 : 0, ps.vp.x,
                  ps.vp.y, ps.vp.w, ps.vp.h, ps.vp.min_depth, ps.vp.max_depth, ps.sc_set ? 1 : 0, ps.sc.x, ps.sc.y,
                  ps.sc.w, ps.sc.h, ps.sref, ps.bc.r, ps.bc.g, ps.bc.b, ps.bc.a);
    line += b;
    line += " " + std::to_string(ps.nvb);
    for (uint32_t i = 0; i < ps.nvb; ++i) {
        line += " " + std::to_string(buf_id(ps.vb[i].buffer)) + " " + std::to_string(ps.vb[i].offset);
        if (ps.vb[i].buffer) ps.used_buf.insert(ps.vb[i].buffer);
    }
    if (indexed && ps.ib.buffer) ps.used_buf.insert(ps.ib.buffer);
    line += " " + std::to_string(indexed ? buf_id(ps.ib.buffer) : 0) + " " + std::to_string(ps.ib.offset) + " " +
            std::to_string(ps.ibsize);
    int depth_sampled = 0;
    for (auto [arr, n] : {std::pair{ps.vsamp, ps.nvs}, std::pair{ps.fsamp, ps.nfs}}) {
        line += " " + std::to_string(n);
        for (uint32_t i = 0; i < n; ++i) {
            line += " " + std::to_string(tex_id(arr[i].texture)) + " " + std::to_string(samp_id(arr[i].sampler));
            if (arr[i].texture) {
                ps.used_tex.insert(arr[i].texture);
                if (texs.count(arr[i].texture) && depth_format(texs[arr[i].texture].ci.format)) depth_sampled = 1;
            }
        }
    }
    for (int st = 0; st < 2; ++st) {
        int n = 0;
        std::string u;
        for (int s = 0; s < 4; ++s) {
            if (cs.uni[st][s].empty()) continue;
            ++n;
            u += " " + std::to_string(s) + " " + put_blob(cs.uni[st][s].data(), cs.uni[st][s].size()) + " " +
                 std::to_string(cs.uni[st][s].size());
        }
        line += " " + std::to_string(n) + u;
    }
    std::snprintf(b, sizeof b, " %d %u %u %u %d %u %d", indexed ? 1 : 0, count, inst, first, voff, first_inst,
                  depth_sampled);
    line += b;
    std::fprintf(man, "%s\n", line.c_str());
}
static void my_DrawGPUIndexedPrimitives(SDL_GPURenderPass* p, Uint32 ni, Uint32 inst, Uint32 fi, Sint32 vo, Uint32 finst) {
    SDL_DrawGPUIndexedPrimitives(p, ni, inst, fi, vo, finst);
    PASS_OR_RETURN(p)
    record_draw(ps, true, ni, inst, fi, vo, finst);
}
INTERPOSE(my_DrawGPUIndexedPrimitives, SDL_DrawGPUIndexedPrimitives)
static void my_DrawGPUPrimitives(SDL_GPURenderPass* p, Uint32 nv, Uint32 inst, Uint32 fv, Uint32 finst) {
    SDL_DrawGPUPrimitives(p, nv, inst, fv, finst);
    PASS_OR_RETURN(p)
    record_draw(ps, false, nv, inst, fv, 0, finst);
}
INTERPOSE(my_DrawGPUPrimitives, SDL_DrawGPUPrimitives)

static void my_EndGPURenderPass(SDL_GPURenderPass* p) {
    SDL_EndGPURenderPass(p);
    std::lock_guard<std::recursive_mutex> l(mu);
    auto it = passes.find(p);
    if (it == passes.end()) return;
    PassState ps = std::move(it->second);
    passes.erase(it);
    if (ps.seq == 0 || !dev) return;
    auto& cs = cmds[ps.cmd];
    const std::string pid = std::to_string(ps.id);
    struct ZCopy { uint64_t id; SDL_GPUTexture* rt; uint32_t w, h; };
    std::vector<ZCopy> zcopies;
    for (void* t : ps.used_tex) {
        if (!texs.count(t)) continue;
        const auto& c = texs[t].ci;
        if (depth_format(c.format) && c.type == SDL_GPU_TEXTURETYPE_2D && c.sample_count == SDL_GPU_SAMPLECOUNT_1)
            if (auto* rt = depth_to_r32f(ps.cmd, t, c.width, c.height)) zcopies.push_back({texs[t].id, rt, c.width, c.height});
    }
    auto* cp = SDL_BeginGPUCopyPass(ps.cmd);
    if (!cp) return;
    for (const auto& z : zcopies) {
        const uint32_t size = z.w * z.h * 4;
        SDL_GPUTransferBufferCreateInfo tci{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, size, 0};
        auto* tb = SDL_CreateGPUTransferBuffer(dev, &tci);
        if (!tb) continue;
        SDL_GPUTextureRegion reg{};
        reg.texture = z.rt; reg.w = z.w; reg.h = z.h; reg.d = 1;
        SDL_GPUTextureTransferInfo dst{tb, 0, 0, 0};
        SDL_DownloadFromGPUTexture(cp, &reg, &dst);
        char extra[96];
        std::snprintf(extra, sizeof extra, "TZ %llu %s 0 0 %u %u 1", (unsigned long long)z.id, pid.c_str(), z.w, z.h);
        cs.dls.push_back({tb, size, extra});
    }
    for (void* t : ps.used_tex) {
        if (!texs.count(t)) continue;
        const auto& c = texs[t].ci;
        if (depth_format(c.format) || c.sample_count != SDL_GPU_SAMPLECOUNT_1) {
            std::fprintf(man, "TS %llu %s skipped\n", (unsigned long long)texs[t].id, pid.c_str());
            continue;
        }
        const uint32_t layers = c.type == SDL_GPU_TEXTURETYPE_3D ? 1
                                : c.type == SDL_GPU_TEXTURETYPE_CUBE ? 6
                                                                     : std::max(1u, c.layer_count_or_depth);
        for (uint32_t m = 0; m < std::max(1u, c.num_levels); ++m)
            for (uint32_t ly = 0; ly < layers; ++ly)
                queue_download_tex(cp, cs, t, m, ly, "TD " + std::to_string(texs[t].id) + " " + pid);
    }
    for (void* b : ps.used_buf) {
        if (!bufs.count(b)) continue;
        queue_download_buf(cp, cs, b, "BD " + std::to_string(bufs[b].id) + " " + pid);
    }
    for (size_t i = 0; i < ps.colors.size(); ++i) {
        void* t = ps.colors[i].texture;
        if (!texs.count(t) || depth_format(texs[t].ci.format)) continue;
        queue_download_tex(cp, cs, t, ps.colors[i].mip_level, ps.colors[i].layer_or_depth_plane,
                           "CD " + std::to_string(texs[t].id) + " " + pid + " " + std::to_string(i));
    }
    SDL_EndGPUCopyPass(cp);
}
INTERPOSE(my_EndGPURenderPass, SDL_EndGPURenderPass)

static bool my_SubmitGPUCommandBuffer(SDL_GPUCommandBuffer* c) {
    std::unique_lock<std::recursive_mutex> l(mu);
    auto it = cmds.find(c);
    if (it == cmds.end() || it->second.dls.empty()) {
        if (it != cmds.end()) cmds.erase(it);
        l.unlock();
        return SDL_SubmitGPUCommandBuffer(c);
    }
    SDL_GPUFence* f = SDL_SubmitGPUCommandBufferAndAcquireFence(c);
    if (!f) { cmds.erase(c); return false; }
    finish_downloads(c, f);
    SDL_ReleaseGPUFence(dev, f);
    return true;
}
INTERPOSE(my_SubmitGPUCommandBuffer, SDL_SubmitGPUCommandBuffer)
static SDL_GPUFence* my_SubmitGPUCommandBufferAndAcquireFence(SDL_GPUCommandBuffer* c) {
    SDL_GPUFence* f = SDL_SubmitGPUCommandBufferAndAcquireFence(c);
    std::lock_guard<std::recursive_mutex> l(mu);
    if (cmds.count(c)) {
        if (f) finish_downloads(c, f);
        else cmds.erase(c);
    }
    return f;
}
INTERPOSE(my_SubmitGPUCommandBufferAndAcquireFence, SDL_SubmitGPUCommandBufferAndAcquireFence)
static bool my_CancelGPUCommandBuffer(SDL_GPUCommandBuffer* c) {
    {
        std::lock_guard<std::recursive_mutex> l(mu);
        auto it = cmds.find(c);
        if (it != cmds.end()) {
            for (auto& d : it->second.dls) SDL_ReleaseGPUTransferBuffer(dev, d.tb);
            cmds.erase(it);
        }
    }
    return SDL_CancelGPUCommandBuffer(c);
}
INTERPOSE(my_CancelGPUCommandBuffer, SDL_CancelGPUCommandBuffer)

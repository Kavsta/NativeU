// dksh_cache translate (docs/shader-cache-from-dump-plan.md, step 4): the shader variants of a shader manifest
// (runtime/src/gfx/deko/shader_manifest.cpp) translated again on the computer, with the same Latte decompiler and
// the same inputs as the console's runtime, into a shadercache_gl.bin (WGS1) whose GLSL sources `dksh_cache build`
// then compiles. The programs come from the player's own dump (tools/switch/shader_manifest.py programs).
//
//     dksh_cache translate <shader_manifest.bin> <programs.bin> <shadercache_gl.bin> [<reference shadercache_dksh.bin>]
//                          [--map <file>]
//
// programs.bin (WSP1): u32 count, then {u64 hash, u32 size, bytes}: each program's bytes as the GPU gets them.
// With a reference WDK1 file (a console's cache), it also counts how many of the GLSL hashes it has: the GLSL
// matches the console's exactly only when the translation is the same.
// A variant's fetch shader: the GX2 microcode (compact flag 0, as the console records it), the runtime's compact
// description (1, "WWFS") or semantic attributes (2, "WWFA0001": the code-free form a shipped manifest holds, issue
// #88; decoded by the runtime's own gx2/fetch_attributes.cpp).
// --map: one line per variant, in the manifest's order: "<index> <v|p> <GLSL hash>" (16 hex digits; 0 when it was not
// translated), for tools/switch/shader_manifest.py distill.
// --gs <WGP1> (swhd-base gspack): geometry-shader programs (gs_programs.h: a Cemu cache's GS entries). A variant
// drawn in GS mode (VGT_GS_MODE) is translated as the runtime does with YEXP_GS=1 (gfx/deko/shaders_dk.cpp translate /
// translate_geometry): its vertex shader as the ES (the decompiler's usesGeometryShader, ring outputs), its pixel
// shader with the GS's outputs as inputs, and each GS program whose registers are the variant's (gs_programs.h
// for_state) with the copy shader inlined: a GS source (WGS1 stage byte 2, GLSL seed 0x3333). Without --gs a GS-mode
// variant gives its ES and pixel shader only.
#include <zlib.h>

#include <algorithm>
#include <functional>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "Cafe/HW/Latte/Renderer/OpenGL/OpenGLRenderer.h"
#include "fetch_attributes.h"
#include "shader_files.h"
#include "strict_mul.h"  // (yoshi-exp bow) YEXP_STRICT_MUL, as the console reads it
#include "util/helpers/StringBuf.h"
#include "variant_key.h"  // (swhd-base yexpshaderall) the runtime's variant key, for transrec
#include "gs_programs.h"  // (swhd-base gspack) the GS programs of --gs
#include "yexp/yexp_gs.h"  // (swhd-base gspack) GS mode, record stages, seeds

LatteDecompilerShader* FinishDecompiledShader(LatteDecompilerOutput_t& output);
LatteFetchShader* LatteShaderRecompiler_createFetchShader(LatteFetchShader::CacheHash hash, uint32* regs, uint32* code,
                                                          uint32 size);

// what runtime/src/gx2/decompiler_glue.cpp gives the decompiler on the console: its OpenGL mode (deko3d's)
std::unique_ptr<Renderer> g_renderer = std::make_unique<OpenGLRenderer>();
void cemu_shim_log(const std::string& msg) { fprintf(stderr, "[decompiler] %s\n", msg.c_str()); }
void cemu_shim_printf(const char* format, ...) {  // (yoshi-exp) the decompiler prints through it too
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
}

namespace {

constexpr uint32_t kNumRegs = 0x10000;

// gfx/deko shaders_dk.cpp hash_bytes
uint64_t hash_bytes(const void* bytes, size_t size, uint64_t hash = 0x9E3779B97F4A7C15ull) {
    const auto* p = static_cast<const uint8_t*>(bytes);
    size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        uint64_t word;
        memcpy(&word, p + i, 8);
        hash = (hash ^ word) * 0xFF51AFD7ED558CCDull;
        hash ^= hash >> 32;
    }
    for (; i < size; ++i) hash = (hash ^ p[i]) * 0x100000001B3ull;
    return hash ^ (hash >> 29);
}

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// gx2::build_fetch_shader (runtime/src/gx2/gx2_resources.cpp) over the recorded bytes of the runtime's compact
// fetch program ("WWFS", count, 16 bytes per attribute, big-endian as the game's memory): keep the two in step
LatteConst::VertexFetchEndianMode default_endian(uint32_t fmt) {
    switch (fmt) {
    case 0: case 1: case 4: case 10: return LatteConst::VertexFetchEndianMode::SWAP_NONE;
    case 2: case 3: case 7: case 8: case 14: case 15: return LatteConst::VertexFetchEndianMode::SWAP_U16;
    default: return LatteConst::VertexFetchEndianMode::SWAP_U32;
    }
}
const uint32_t kRawToFetchFormat[] = {1, 2, 5, 6, 7, 0xD, 0xE, 0xF, 0x10, 0x16, 0x1A, 0x19, 0x1D, 0x1E, 0x1F, 0x20, 0x2F, 0x30, 0x22, 0x23};

LatteFetchShader* compact_fetch_shader(const std::vector<uint8_t>& b) {
    if (b.size() < 16 || be32(b.data()) != 0x57574653) return nullptr;
    const uint32_t n = be32(b.data() + 4);
    if (b.size() < 16 + size_t(n) * 16) return nullptr;
    auto* fs = new LatteFetchShader();
    auto* attrs = new LatteParsedFetchShaderAttribute[n];
    std::vector<std::vector<LatteParsedFetchShaderAttribute*>> groups(16);
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* e = b.data() + 16 + i * 16;
        uint32_t w0 = be32(e), offset = be32(e + 4), w2 = be32(e + 8), destSel = be32(e + 12);
        uint32_t location = w0 & 0xFF, buffer = (w0 >> 8) & 0xFF, indexType = (w0 >> 16) & 0xFF, endian = w0 >> 24;
        uint32_t fmt = w2 & 0xFFFF, divisor = w2 >> 16;
        LatteParsedFetchShaderAttribute& a = attrs[i];
        a = {};
        a.attributeBufferIndex = (uint8)buffer;
        a.semanticId = (uint8)location;
        a.format = (Latte::E_HWFMT)(kRawToFetchFormat[std::min<uint32_t>(fmt & 0x3F, 19)] & 0x3F);
        a.nfa = (fmt & 0x800) ? 2 : (fmt & 0x100) ? 1 : 0;
        a.isSigned = (fmt & 0x200) ? 1 : 0;
        a.endianSwap = endian == 3 ? default_endian(fmt & 0x3F) : (LatteConst::VertexFetchEndianMode)endian;
        a.fetchType = indexType ? LatteConst::VertexFetchType2::INSTANCE_DATA : LatteConst::VertexFetchType2::VERTEX_DATA;
        a.aluDivisor = indexType ? (sint32)std::max<uint32_t>(divisor, 1) : 0;
        a.offset = offset;
        for (int k = 0; k < 4; k++) a.ds[k] = (destSel >> (24 - 8 * k)) & 7;
        if (buffer < 16) groups[buffer].push_back(&a);
    }
    auto* sorted = new LatteParsedFetchShaderAttribute[n];
    uint32_t k = 0;
    for (uint32_t bi = 0; bi < 16; bi++) {
        if (groups[bi].empty()) continue;
        LatteParsedFetchShaderBufferGroup g{};
        g.attributeBufferIndex = (uint8)bi;
        g.attribCount = (sint8)groups[bi].size();
        g.attrib = &sorted[k];
        g.minOffset = 0xFFFFFFFF;
        for (auto* a : groups[bi]) {
            sorted[k++] = *a;
            g.minOffset = std::min(g.minOffset, a->offset);
            if (a->fetchType == LatteConst::VertexFetchType2::VERTEX_DATA) g.hasVtxIndexAccess = true;
            else g.hasInstanceIndexAccess = true;
        }
        fs->bufferGroups.push_back(g);
        fs->attributeBufferMask |= 1u << bi;
    }
    delete[] attrs;
    fs->key = 0;  // (the console's is the program's address: not part of the GLSL)
    return fs;
}

bool read_all(const char* path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    out.resize(size_t(ftell(f)));
    fseek(f, 0, SEEK_SET);
    const bool ok = out.empty() || fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}

template <class T> T get(const uint8_t* p) {
    T v;
    memcpy(&v, p, sizeof v);
    return v;
}

struct Variant {
    bool vertex = false;
    uint64_t programHash = 0;
    uint32_t programSize = 0;
    uint8_t fetchCompact = 0;  // 0 GX2 microcode, 1 WWFS, 2 WWFA0001
    std::vector<uint8_t> fetch;
    std::vector<std::pair<uint16_t, uint32_t>> regs;
    uint64_t recordedKey = 0;  // the console's variant key when it was recorded (0: an older record without it)
};

// WSM1 (runtime/src/gfx/deko/shader_manifest.cpp)
bool read_manifest(const char* path, std::vector<Variant>& out) {
    std::vector<uint8_t> d;
    if (!read_all(path, d) || d.size() < 8 || memcmp(d.data(), "WSM1", 4) || get<uint32_t>(d.data() + 4) != 1) return false;
    size_t at = 8;
    while (at + 9 <= d.size() && d[at] == 1) {
        const uint32_t packed = get<uint32_t>(d.data() + at + 1), size = get<uint32_t>(d.data() + at + 5);
        if (at + 9 + packed > d.size()) break;
        std::vector<uint8_t> r(size);
        uLongf outSize = size;
        if (uncompress(r.data(), &outSize, d.data() + at + 9, packed) != Z_OK || outSize != size) break;
        at += 9 + packed;
        const uint8_t* p = r.data();
        Variant v;
        v.vertex = p[0];
        v.programHash = get<uint64_t>(p + 1);
        v.programSize = get<uint32_t>(p + 9);
        v.fetchCompact = p[21];
        const uint32_t fs = get<uint32_t>(p + 22);
        size_t o = 26;
        v.fetch.assign(p + o, p + o + fs);
        o += fs;
        const uint32_t count = get<uint32_t>(p + o);
        o += 4;
        for (uint32_t i = 0; i < count && o + 6 <= r.size(); i++, o += 6) v.regs.emplace_back(get<uint16_t>(p + o), get<uint32_t>(p + o + 2));
        if (o + 8 <= r.size()) v.recordedKey = get<uint64_t>(p + o);
        out.push_back(std::move(v));
    }
    return true;
}

// WSP1 (tools/switch/shader_manifest.py programs)
bool read_programs(const char* path, std::map<std::pair<uint64_t, uint32_t>, std::vector<uint8_t>>& out) {
    std::vector<uint8_t> d;
    if (!read_all(path, d) || d.size() < 8 || memcmp(d.data(), "WSP1", 4)) return false;
    const uint32_t count = get<uint32_t>(d.data() + 4);
    size_t at = 8;
    for (uint32_t i = 0; i < count && at + 12 <= d.size(); i++) {
        const uint64_t h = get<uint64_t>(d.data() + at);
        const uint32_t n = get<uint32_t>(d.data() + at + 8);
        if (at + 12 + n > d.size()) return false;
        out[{h, n}].assign(d.data() + at + 12, d.data() + at + 12 + n);
        at += 12 + n;
    }
    return true;
}

// ---- (swhd-base gspack) geometry-shader programs (gs_programs.h)
using gs_programs::GsProgram;
bool read_gs_programs(const char* path, std::vector<GsProgram>& out) {
    std::vector<uint8_t> d;
    return read_all(path, d) && gs_programs::read_wgp1(d, out, [](const void* p, size_t n) { return hash_bytes(p, n); });
}

// the GS of a GS-mode variant translated as translate_geometry does: es ring parameter count from the variant's ES
struct GsTranslation {
    bool ok = false;
    uint64_t base = 0;
    std::string glsl;
    LatteDecompilerOutput_t output{};
    LatteDecompilerShader* shader = nullptr;  // (FinishDecompiledShader's; the caller frees it)
};
void translate_gs(uint32_t* regs, const GsProgram& g, uint32_t ringParams, GsTranslation& t) {
    std::vector<uint8_t> gs = g.gs, copy = g.copy;  // (aligned, writable copies as the decompiler reads them)
    t.base = gs_programs::geometry_base(g.gsHash, g.copyHash, ringParams);
    LatteShader_UpdatePSInputs(regs);
    LatteDecompilerOptions options;
    options.usesGeometryShader = true;
    options.strictMul = gfxdk::strict_mul_for(gfxdk::strict_mul_mode(), true);  // (runtime: as the vertex stage)
    LatteDecompiler_DecompileGeometryShader(t.base, regs, gs.data(), uint32_t(gs.size()), copy.data(), uint32_t(copy.size()),
                                            std::min<uint32_t>(ringParams, 255), options, &t.output);
    if (!t.output.shader || t.output.shader->hasError || !t.output.shader->strBuf_shaderSource) return;
    t.shader = FinishDecompiledShader(t.output);
    t.glsl = t.shader->strBuf_shaderSource->c_str();
    t.ok = true;
}

void free_decompiled(LatteDecompilerShader* d) {
    if (!d) return;
    delete d->strBuf_shaderSource;
    d->strBuf_shaderSource = nullptr;
    delete d;
}

// a WGS1 record 1 (gfx/deko shaders_dk.cpp cache_gl_source): stage byte yexp_gs kWgs1*
std::vector<uint8_t> wgs1_source(uint8_t stage, uint64_t hash, const std::string& glsl) {
    uLongf packed = compressBound(glsl.size());
    std::vector<uint8_t> record(18 + packed);
    if (compress2(record.data() + 18, &packed, (const Bytef*)glsl.data(), glsl.size(), 6) != Z_OK) return {};
    const uint32_t sizes[2] = {uint32_t(packed), uint32_t(glsl.size())};
    record[0] = 1;
    record[1] = stage;
    memcpy(record.data() + 2, &hash, 8);
    memcpy(record.data() + 10, sizes, 8);
    record.resize(18 + packed);
    return record;
}

}  // namespace

int translate(const char* manifestPath, const char* programsPath, const char* outPath, const char* referencePath,
              const char* mapPath, const char* gsPath) {
    std::vector<Variant> variants;
    if (!read_manifest(manifestPath, variants)) {
        fprintf(stderr, "%s: not a shader manifest (WSM1)\n", manifestPath);
        return 1;
    }
    std::map<std::pair<uint64_t, uint32_t>, std::vector<uint8_t>> programs;
    if (!read_programs(programsPath, programs)) {
        fprintf(stderr, "%s: not a programs file (WSP1)\n", programsPath);
        return 1;
    }
    std::vector<GsProgram> gsPrograms;  // (gspack)
    if (gsPath && !read_gs_programs(gsPath, gsPrograms)) {
        fprintf(stderr, "%s: not a GS programs file (WGP1)\n", gsPath);
        return 1;
    }
    std::unordered_set<uint64_t> reference;
    if (referencePath) {
        std::vector<uint8_t> d;
        std::vector<gfxdk::DkshRecord> recs;
        uint64_t uamId = 0;
        std::string error;
        if (!read_all(referencePath, d) || !gfxdk::read_wdk1(d, &recs, &uamId, &error)) {
            fprintf(stderr, "%s: %s\n", referencePath, error.empty() ? "cannot read" : error.c_str());
            return 1;
        }
        for (auto& r : recs) reference.insert(r.glslHash);
    }

    FILE* out = fopen(outPath, "wb");
    if (!out) {
        fprintf(stderr, "cannot write %s\n", outPath);
        return 1;
    }
    fwrite("WGS1", 1, 4, out);
    FILE* map = mapPath ? fopen(mapPath, "w") : nullptr;
    if (mapPath && !map) {
        fprintf(stderr, "cannot write %s\n", mapPath);
        fclose(out);
        return 1;
    }
    size_t index = 0;
    auto mapLine = [&](const Variant& v, uint64_t hash) {
        if (map) fprintf(map, "%zu %c %016llx\n", index, v.vertex ? 'v' : 'p', (unsigned long long)hash);
    };
    std::unordered_set<uint64_t> written;
    size_t noProgram = 0, failed = 0, translated = 0, inReference = 0, cubeFixed = 0;
    size_t esVariants = 0, gsTranslated = 0, gsFailed = 0, gsNoProgram = 0;  // (gspack)
    std::vector<uint32_t> regs(kNumRegs);
    for (Variant& v : variants) {
        struct Next {  // the map's line for this variant (0 unless translated), then the next index
            std::function<void()> f;
            ~Next() { f(); }
        };
        uint64_t mapped = 0;
        Next next{[&] { mapLine(v, mapped); index++; }};
        auto it = programs.find({v.programHash, v.programSize});
        if (it == programs.end()) {
            noProgram++;
            continue;
        }
        std::fill(regs.begin(), regs.end(), 0);
        for (auto& [i, value] : v.regs) regs[i] = value;
        LatteFetchShader* fetch = nullptr;
        if (v.vertex) {
            std::vector<uint8_t> fb = v.fetch;
            fetch = v.fetchCompact == 2 ? gx2::decode_fetch_attributes_bytes(std::span<const uint8_t>(fb.data(), fb.size()))
                    : v.fetchCompact    ? compact_fetch_shader(fb)
                                        : LatteShaderRecompiler_createFetchShader(0, regs.data(), reinterpret_cast<uint32*>(fb.data()),
                                                                                 uint32_t(fb.size()));
            if (!fetch) {
                failed++;
                continue;
            }
        }
        std::vector<uint8_t> program = it->second;  // (the decompiler may read it as words: an aligned copy)
        const uint64_t base = v.programHash ^ (v.vertex ? 0x1111 : 0x2222);
        // (gspack) a GS-mode draw (runtime YEXP_GS=1 decompile): the vertex shader is the ES, the pixel shader reads
        // the GS's outputs
        const bool gsMode = yexp_gs::gs_mode(regs[Latte::REGADDR::VGT_GS_MODE]);
        uint32_t ringParams = 0;
        auto decompile = [&](std::string& glsl) {
            LatteShader_UpdatePSInputs(regs.data());
            LatteDecompilerOptions options;
            options.usesGeometryShader = gsMode;
            options.strictMul = gfxdk::strict_mul_for(gfxdk::strict_mul_mode(), v.vertex);  // (default off)
            LatteDecompilerOutput_t output{};
            if (v.vertex)
                LatteDecompiler_DecompileVertexShader(base, regs.data(), program.data(), v.programSize, fetch, options,
                                                      &output);
            else
                LatteDecompiler_DecompilePixelShader(base, regs.data(), program.data(), v.programSize, options, &output);
            if (!output.shader || output.shader->hasError || !output.shader->strBuf_shaderSource) return false;
            ringParams = output.shader->ringParameterCount;
            glsl = FinishDecompiledShader(output)->strBuf_shaderSource->c_str();
            return true;
        };
        std::string glsl;
        if (!decompile(glsl)) {
            failed++;
            continue;
        }
        // a guessed state (shader_manifest.py speculate) takes its textures from another program's: a program that
        // reads a unit as a cube map (SET_CUBEMAP_INDEX) may find a 2D texture there, and the GLSL uses a
        // cubeMapArrayIndexN it never declares (uam rejects it). The game binds a cube map to that unit, so the
        // variant it makes has the unit's dimension set to one: translated again that way
        bool cube = false;
        for (uint32_t unit = 0; unit < Latte::GPU_LIMITS::NUM_TEXTURES_PER_STAGE; unit++) {
            const std::string name = "cubeMapArrayIndex" + std::to_string(unit);
            if (glsl.find(name + " =") == std::string::npos || glsl.find("float " + name + " ") != std::string::npos)
                continue;
            const uint32_t word0 = (v.vertex ? Latte::REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS
                                             : Latte::REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS) + unit * 7;
            cube = true;
            for (auto& [i, value] : v.regs)
                if (i == word0) value = (value & ~7u) | uint32_t(Latte::E_DIM::DIM_CUBEMAP);
            if (!std::any_of(v.regs.begin(), v.regs.end(), [&](auto& r) { return r.first == word0; }))
                v.regs.emplace_back(word0, uint32_t(Latte::E_DIM::DIM_CUBEMAP));
        }
        if (cube) {
            std::fill(regs.begin(), regs.end(), 0);
            for (auto& [i, value] : v.regs) regs[i] = value;
            if (!decompile(glsl)) {
                failed++;
                continue;
            }
            cubeFixed++;
        }
        const uint64_t hash = hash_bytes(glsl.data(), glsl.size(), v.vertex ? 0x1111 : 0x2222);
        translated++;
        mapped = hash;
        // record 1 of shadercache_gl.bin (gfx/deko shaders_dk.cpp cache_gl_source)
        auto source = [&](uint8_t stage, uint64_t h, const std::string& text) {
            if (!written.insert(h).second) return;
            if (reference.count(h)) inReference++;
            const std::vector<uint8_t> record = wgs1_source(stage, h, text);
            if (!record.empty()) fwrite(record.data(), 1, record.size(), out);
        };
        source(v.vertex ? yexp_gs::kWgs1Vertex : yexp_gs::kWgs1Pixel, hash, glsl);
        if (!(gsMode && v.vertex)) continue;
        // (gspack) the ES's GS: each GS program of these registers, with the ES's ring parameter count
        esVariants++;
        const auto gss = gs_programs::for_state(regs.data(), gsPrograms);
        if (gss.empty()) gsNoProgram++;
        for (const GsProgram* g : gss) {
            std::fill(regs.begin(), regs.end(), 0);
            for (auto& [i, value] : v.regs) regs[i] = value;
            GsTranslation t;
            translate_gs(regs.data(), *g, ringParams, t);
            if (!t.ok) {  // (counted on its own: a GS candidate that fails never stops the pack's other shaders)
                gsFailed++;
                continue;
            }
            gsTranslated++;
            source(yexp_gs::kWgs1Geometry, hash_bytes(t.glsl.data(), t.glsl.size(), yexp_gs::kSeedGeometry), t.glsl);
            free_decompiled(t.shader);
        }
    }
    fclose(out);
    if (map) fclose(map);
    printf("%zu variants: %zu translated (%zu distinct GLSL sources written to %s), %zu without their program in the "
           "dump, %zu failed; %zu guessed with a cube map unit\n",
           variants.size(), translated, written.size(), outPath, noProgram, failed, cubeFixed);
    if (esVariants || !gsPrograms.empty())
        printf("geometry: %zu GS-mode vertex variants (ES), %zu GS translations, %zu failed, %zu without their GS program "
               "(%zu GS programs given)\n",
               esVariants, gsTranslated, gsFailed, gsNoProgram, gsPrograms.size());
    if (referencePath)
        printf("%zu of the %zu sources are in %s (the console's translation gave the same GLSL)\n", inReference,
               written.size(), referencePath);
    return failed ? 2 : 0;
}

// ---- (swhd-base yexpshaderall) dksh_cache transrec: translation records made on the computer
//
//     dksh_cache transrec <out.wdt1> <programs.wsp1> <manifest.wsm1>... [--pack <WDK1>] [--gl <out.wgs1>]
//                         [--check <shadercache_dk_translations.bin>] [--map <file>]
//
// Every manifest variant (console, rig or Cemu-derived states) is translated with the runtime's decompiler and
// written as the record runtime/src/gfx/deko/shaders_dk.cpp cache_dk_translation writes (WDT1, kTransVersion 5),
// keyed with the runtime's own key (variant_key.h). A console given this file (YEXP_DK_TRANS_SEED) rebuilds those
// variants from their records instead of running the decompiler on its render thread (5-10 ms each on the Erista).
// Same environment as the console: YEXP_STRICT_MUL / YEXP_MUL_FMZ as its package (the key and GLSL depend on it).
// --pack: only records whose GLSL hash has a DKSH in that WDK1 file are written (a record without its DKSH is
//         skipped by the console anyway); the others' GLSL goes to --gl (WGS1, to compile and pack, then run again).
// --check: the records of a console's / the rig's own translations file are compared by key, byte for byte (the
//          texture-list entries past the list's count excepted: comparable()).
// --map: one line per variant: "<index> <v|p> <key> <GLSL hash> <recorded key> <variant_core> <fetch hash> <texture
//        state hash> <unfetched>" (0 when not translated): the key's parts, for key studies.
// Exit 0; 1 on I/O errors; 2 when --check found a record of the same key with other bytes, or two variants of one key
// gave different outputs (a key collision: the key misses state the decompiler reads).
namespace {
constexpr uint32_t kTransVersion = 5;  // runtime shaders_dk.cpp kTransVersion: keep in step

struct Writer {
    std::vector<uint8_t> b;
    template <class T> void put(const T& v) {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        b.insert(b.end(), p, p + sizeof v);
    }
};

// shaders_dk.cpp translate(): the pixel shader's discard / depth reasons from its GLSL
uint8_t fragment_why(const std::string& glsl) {
    auto count = [&](const char* w) {
        size_t n = 0;
        for (size_t at = glsl.find(w); at != std::string::npos; at = glsl.find(w, at + 1)) n++;
        return n;
    };
    const size_t discards = count("discard"), alphaTests = count("uf_alphaTestRef) == false) discard");
    const bool depthOrMemory = count("gl_FragDepth") || count("imageStore") || count("imageAtomic") || count("atomic");
    return uint8_t((alphaTests ? 1 : 0) | (discards > alphaTests ? 2 : 0) | (depthOrMemory ? 4 : 0));
}

// shaders_dk.cpp cache_dk_translation's payload (without its u32 size). (gspack) stage: yexp_gs RecordStage (an ES
// record ends with its ring parameter count, a GS record has no exports), the head and tail as the runtime writes them
std::vector<uint8_t> trans_payload(uint8_t stage, uint64_t key, uint64_t base, uint32_t units, const LatteDecompilerShader* d,
                                   uint64_t glslHash, uint8_t why, const LatteDecompilerShaderResourceMapping& mapping,
                                   const LatteDecompilerOutputUniformOffsets& uniforms,
                                   const std::array<uint32_t, LATTE_NUM_MAX_UNIFORM_BUFFERS>& uboBytes, uint32_t ringParams) {
    Writer w;
    const bool vertex = yexp_gs::record_is_vertex(stage);
    yexp_gs::RecordHead head;
    head.stage = stage;
    head.key = key;
    head.base = base;
    head.units = units;
    head.exports = vertex ? d->outputParameterMask : 0;
    head.glslHash = glslHash;
    yexp_gs::put_head(w.b, head);
    w.put<uint8_t>(stage == yexp_gs::kRecPixel ? why : 0);
    w.put<uint32_t>(d->pixelColorOutputMask);
    w.put<uint8_t>(d->textureUnitListCount);
    for (int t = 0; t < LATTE_NUM_MAX_TEX_UNITS; t++) w.put<uint8_t>(d->textureUnitList[t]);
    for (int t = 0; t < LATTE_NUM_MAX_TEX_UNITS; t++) w.put<uint16_t>(d->textureUnitSamplerAssignment[t]);
    for (int t = 0; t < LATTE_NUM_MAX_TEX_UNITS; t++) w.put<uint8_t>(d->textureUsesDepthCompare[t]);
    w.put(mapping);
    w.put(uniforms);
    for (uint32_t b : uboBytes) w.put(b);
    w.put<uint32_t>(uint32_t(d->list_remappedUniformEntries_register.size()));
    for (auto& e : d->list_remappedUniformEntries_register) {
        w.put<uint32_t>(e.indexOffset);
        w.put<uint32_t>(e.mappedIndexOffset);
    }
    w.put<uint32_t>(uint32_t(d->list_remappedUniformEntries_bufferGroups.size()));
    for (auto& g : d->list_remappedUniformEntries_bufferGroups) {
        w.put<uint16_t>(g.bufferId);
        w.put<uint16_t>(g.kcacheBankIdOffset);
        w.put<uint32_t>(uint32_t(g.entries.size()));
        for (auto& e : g.entries) {
            w.put<uint16_t>(e.indexOffset);
            w.put<uint16_t>(e.mappedIndexOffset);
        }
    }
    yexp_gs::put_tail(w.b, stage, std::min<uint32_t>(ringParams, 255));  // (runtime: Shader::ringParams, a u8)
    return w.b;
}

// a record as compared: the texture-list entries past textureUnitListCount zeroed (the console never sets them, so
// its file holds whatever the heap held there; shader_from_record reads them, fill_texture_lists uses the first count)
std::vector<uint8_t> comparable(std::vector<uint8_t> p) {
    constexpr size_t kList = 1 + 8 + 8 + 4 + 4 + 8 + 1 + 4;  // textureUnitListCount
    if (p.size() < kList + 1 + 4 * LATTE_NUM_MAX_TEX_UNITS) return p;
    for (size_t t = p[kList]; t < LATTE_NUM_MAX_TEX_UNITS; t++) {
        p[kList + 1 + t] = 0;
        p[kList + 1 + LATTE_NUM_MAX_TEX_UNITS + 2 * t] = p[kList + 1 + LATTE_NUM_MAX_TEX_UNITS + 2 * t + 1] = 0;
    }
    return p;
}

// WDT1 records by key: key -> payload (the first of a key)
bool read_trans(const char* path, std::map<uint64_t, std::vector<uint8_t>>& out, uint32_t* versionOut) {
    std::vector<uint8_t> t;
    if (!read_all(path, t) || t.size() < 8 || memcmp(t.data(), "WDT1", 4)) return false;
    *versionOut = get<uint32_t>(t.data() + 4);
    size_t at = 8;
    while (at + 4 <= t.size()) {
        const uint32_t size = get<uint32_t>(t.data() + at);
        if (size < 33 || at + 4 + size > t.size()) break;
        out.try_emplace(get<uint64_t>(t.data() + at + 5), t.begin() + at + 4, t.begin() + at + 4 + size);
        at += 4 + size;
    }
    return true;
}
}  // namespace

int transrec(int argc, char** argv) {
    // argv: <out> <programs> <manifest>... [--pack P] [--gl G] [--check C] [--map M]
    const char *outPath = nullptr, *programsPath = nullptr, *packPath = nullptr, *glPath = nullptr, *checkPath = nullptr,
               *mapPath = nullptr, *gsPath = nullptr;
    std::vector<const char*> manifests;
    for (int i = 0; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--pack" && i + 1 < argc) packPath = argv[++i];
        else if (a == "--gl" && i + 1 < argc) glPath = argv[++i];
        else if (a == "--check" && i + 1 < argc) checkPath = argv[++i];
        else if (a == "--map" && i + 1 < argc) mapPath = argv[++i];
        else if (a == "--gs" && i + 1 < argc) gsPath = argv[++i];
        else if (!outPath) outPath = argv[i];
        else if (!programsPath) programsPath = argv[i];
        else manifests.push_back(argv[i]);
    }
    if (!outPath || !programsPath || manifests.empty()) {
        fprintf(stderr, "usage: dksh_cache transrec <out.wdt1> <programs.wsp1> <manifest.wsm1>... [--pack WDK1] [--gl "
                        "out.wgs1] [--check translations.bin] [--map file] [--gs WGP1]\n");
        return 1;
    }
    std::vector<Variant> variants;
    for (const char* m : manifests)
        if (!read_manifest(m, variants)) {
            fprintf(stderr, "%s: not a shader manifest (WSM1)\n", m);
            return 1;
        }
    std::map<std::pair<uint64_t, uint32_t>, std::vector<uint8_t>> programs;
    if (!read_programs(programsPath, programs)) {
        fprintf(stderr, "%s: not a programs file (WSP1)\n", programsPath);
        return 1;
    }
    std::vector<GsProgram> gsPrograms;  // (gspack)
    if (gsPath && !read_gs_programs(gsPath, gsPrograms)) {
        fprintf(stderr, "%s: not a GS programs file (WGP1)\n", gsPath);
        return 1;
    }
    std::unordered_set<uint64_t> inPack;
    if (packPath) {
        std::vector<uint8_t> d;
        std::vector<gfxdk::DkshRecord> recs;
        uint64_t uamId = 0;
        std::string error;
        if (!read_all(packPath, d) || !gfxdk::read_wdk1(d, &recs, &uamId, &error)) {
            fprintf(stderr, "%s: %s\n", packPath, error.empty() ? "cannot read" : error.c_str());
            return 1;
        }
        for (auto& r : recs)
            if (!r.dksh.empty()) inPack.insert(r.glslHash);
    }
    std::map<uint64_t, std::vector<uint8_t>> reference;
    if (checkPath) {
        uint32_t version = 0;
        if (!read_trans(checkPath, reference, &version) || version != kTransVersion) {
            fprintf(stderr, "%s: not a WDT1 file of version %u\n", checkPath, kTransVersion);
            return 1;
        }
    }
    FILE* out = fopen(outPath, "wb");
    FILE* gl = glPath ? fopen(glPath, "wb") : nullptr;
    FILE* map = mapPath ? fopen(mapPath, "w") : nullptr;
    if (!out || (glPath && !gl) || (mapPath && !map)) {
        fprintf(stderr, "cannot write the outputs\n");
        return 1;
    }
    fwrite("WDT1", 1, 4, out);
    fwrite(&kTransVersion, 4, 1, out);
    if (gl) fwrite("WGS1", 1, 4, gl);
    std::unordered_set<uint64_t> keys, glWritten;
    std::unordered_map<uint64_t, std::vector<uint8_t>> firstOutput;  // key -> its first variant's record (comparable)
    size_t collisions = 0;
    std::unordered_map<std::string, LatteFetchShader*> fetchShaders;  // by compact flag + bytes
    size_t noProgram = 0, failed = 0, written = 0, dupKeys = 0, noDksh = 0, recordedSame = 0, recordedOther = 0;
    size_t checkSame = 0, checkDiffer = 0;
    size_t esWritten = 0, gsWritten = 0, gsFailed = 0, gsNoProgram = 0;  // (gspack)
    std::vector<uint32_t> regs(kNumRegs);
    // one record: the key's promise (one key, one output), the first of a key written, the --check comparison, and
    // the pack filter (a record without its DKSH: its GLSL to --gl). Returns whether it was written.
    auto emit = [&](size_t index, uint64_t key, uint64_t glslHash, uint8_t wgs1Stage, const std::vector<uint8_t>& payload,
                    const std::string& glsl) {
        // the key's promise: one key, one decompiler output (a variant of the same key with another output = the key
        // leaves out state the decompiler reads)
        if (auto [at, fresh] = firstOutput.try_emplace(key, comparable(payload)); !fresh && at->second != comparable(payload)) {
            collisions++;
            if (collisions <= 5)
                fprintf(stderr, "transrec: key %016llx: variant %zu has another output than the first of its key\n",
                        (unsigned long long)key, index);
        }
        if (!keys.insert(key).second) {
            dupKeys++;
            return false;
        }
        if (auto r = reference.find(key); r != reference.end())
            (comparable(r->second) == comparable(payload) ? checkSame : checkDiffer)++;
        if (packPath && !inPack.count(glslHash)) {
            noDksh++;
            if (gl && glWritten.insert(glslHash).second) {
                const std::vector<uint8_t> record = wgs1_source(wgs1Stage, glslHash, glsl);
                if (!record.empty()) fwrite(record.data(), 1, record.size(), gl);
            }
            return false;
        }
        const uint32_t size = uint32_t(payload.size());
        fwrite(&size, 4, 1, out);
        fwrite(payload.data(), 1, payload.size(), out);
        written++;
        return true;
    };
    for (size_t index = 0; index < variants.size(); index++) {
        Variant& v = variants[index];
        uint64_t key = 0, glslHash = 0, coreHash = 0, fsKeyOut = 0, texHash = 0;
        uint32_t unfetchedOut = 0;
        std::string fetchDesc = "-";  // (key studies) the fetch attributes as the canonical hash takes them
        struct Line {
            std::function<void()> f;
            ~Line() { f(); }
        } line{[&] {
            if (map)
                fprintf(map, "%zu %c %016llx %016llx %016llx %016llx %016llx %016llx %08x %s\n", index, v.vertex ? 'v' : 'p',
                        (unsigned long long)key, (unsigned long long)glslHash, (unsigned long long)v.recordedKey,
                        (unsigned long long)coreHash, (unsigned long long)fsKeyOut, (unsigned long long)texHash, unfetchedOut,
                        fetchDesc.c_str());
        }};
        auto it = programs.find({v.programHash, v.programSize});
        if (it == programs.end()) {
            noProgram++;
            continue;
        }
        std::fill(regs.begin(), regs.end(), 0);
        for (auto& [i, value] : v.regs) regs[i] = value;
        LatteFetchShader* fetch = nullptr;
        uint64_t fsKey = 0;
        if (v.vertex) {
            std::string fk(1, char(v.fetchCompact));
            fk.append(reinterpret_cast<const char*>(v.fetch.data()), v.fetch.size());
            if (auto f = fetchShaders.find(fk); f != fetchShaders.end()) fetch = f->second;
            else {
                std::vector<uint8_t> fb = v.fetch;
                fetch = v.fetchCompact == 2 ? gx2::decode_fetch_attributes_bytes(std::span<const uint8_t>(fb.data(), fb.size()))
                        : v.fetchCompact    ? compact_fetch_shader(fb)
                                            : LatteShaderRecompiler_createFetchShader(0, regs.data(), reinterpret_cast<uint32*>(fb.data()),
                                                                                     uint32_t(fb.size()));
                fetchShaders.emplace(std::move(fk), fetch);
            }
            if (!fetch) {
                failed++;
                continue;
            }
            fsKey = variant_key::canon_fetch_on() ? variant_key::canonical_fetch_hash(fetch)  // (YEXP_DK_CANON_FETCH=1)
                                                  : variant_key::hash_bytes(v.fetch.data(), v.fetch.size());  // get_fetch_shader
        }
        std::vector<uint8_t> program = it->second;
        const uint64_t base = v.programHash ^ (v.vertex ? 0x1111 : 0x2222);
        const uint32_t unfetched = v.vertex ? LatteDecompiler_UnfetchedVertexInputs(regs.data(), fetch) : 0;
        const uint64_t strictTerm = gfxdk::strict_mul_key_term(gfxdk::strict_mul_for(gfxdk::strict_mul_mode(), v.vertex));
        // (gspack) a GS-mode draw as the runtime translates it with YEXP_GS=1: the vertex shader as the ES (record
        // stage 3, its own export-mask entry on the console, the key formula unchanged), the pixel shader reading the
        // GS's outputs
        const bool gsMode = yexp_gs::gs_mode(regs[Latte::REGADDR::VGT_GS_MODE]);
        const bool es = v.vertex && gsMode;
        LatteShader_UpdatePSInputs(regs.data());
        LatteDecompilerOptions options;
        options.usesGeometryShader = gsMode;
        options.strictMul = gfxdk::strict_mul_for(gfxdk::strict_mul_mode(), v.vertex);
        LatteDecompilerOutput_t output{};
        if (v.vertex)
            LatteDecompiler_DecompileVertexShader(base, regs.data(), program.data(), v.programSize, fetch, options, &output);
        else
            LatteDecompiler_DecompilePixelShader(base, regs.data(), program.data(), v.programSize, options, &output);
        if (!output.shader || output.shader->hasError || !output.shader->strBuf_shaderSource) {
            failed++;
            continue;
        }
        const uint32_t units = uint32_t(output.textureUnitMask.to_ulong());
        const uint32_t exports = v.vertex ? output.shader->outputParameterMask : 0;
        key = variant_key::variant_key(regs.data(), v.vertex, fetch, base, fsKey, units, exports, unfetched, strictTerm);
        coreHash = variant_key::variant_core(regs.data(), v.vertex, fetch, exports);
        fsKeyOut = fsKey;
        if (fetch && map) {
            fetchDesc.clear();
            for (const auto& g : fetch->bufferGroups)
                for (int i = 0; i < g.attribCount; ++i) {
                    const auto& at = g.attrib[i];
                    char b[96];
                    snprintf(b, sizeof b, "%s%u:%x:%u:%u:%u:%u%u%u%u:%u:%d:b%u:o%u", fetchDesc.empty() ? "" : "/", at.semanticId,
                             unsigned(at.format), at.nfa, at.isSigned, unsigned(at.endianSwap), at.ds[0], at.ds[1], at.ds[2],
                             at.ds[3], unsigned(at.fetchType), at.aluDivisor, at.attributeBufferIndex, at.offset);
                    fetchDesc += b;
                }
            if (fetchDesc.empty()) fetchDesc = "none";
        }
        texHash = variant_key::texture_state_hash(regs.data(), v.vertex, units);
        unfetchedOut = unfetched;
        const uint32_t ringParams = es ? output.shader->ringParameterCount : 0;
        LatteDecompilerShader* d = FinishDecompiledShader(output);
        const std::string glsl = d->strBuf_shaderSource->c_str();
        glslHash = variant_key::hash_bytes(glsl.data(), glsl.size(), v.vertex ? 0x1111 : 0x2222);
        if (v.recordedKey) (v.recordedKey == key ? recordedSame : recordedOther)++;
        std::array<uint32_t, LATTE_NUM_MAX_UNIFORM_BUFFERS> ubo{};
        const LatteDecompilerShaderResourceMapping mapping = output.resourceMappingVK;
        for (int i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++)
            if (mapping.uniformBuffersBindingPoint[i] >= 0) ubo[i] = variant_key::declared_block_bytes(glsl, v.vertex, i);
        const std::vector<uint8_t> payload =
            trans_payload(yexp_gs::record_stage(v.vertex, false, es), key, base, units, d, glslHash,
                          v.vertex ? 0 : fragment_why(glsl), mapping, output.uniformOffsetsVK, ubo, ringParams);
        free_decompiled(d);
        if (emit(index, key, glslHash, v.vertex ? yexp_gs::kWgs1Vertex : yexp_gs::kWgs1Pixel, payload, glsl) && es) esWritten++;
        if (!es) continue;
        // (gspack) the ES's GS (translate_geometry): each GS program of these registers
        const auto gss = gs_programs::for_state(regs.data(), gsPrograms);
        if (gss.empty()) gsNoProgram++;
        for (const GsProgram* g : gss) {
            std::fill(regs.begin(), regs.end(), 0);
            for (auto& [i, value] : v.regs) regs[i] = value;
            GsTranslation t;
            translate_gs(regs.data(), *g, ringParams, t);
            if (!t.ok) {  // (counted on its own: a GS candidate that fails never stops the pack's other shaders)
                gsFailed++;
                continue;
            }
            const uint32_t gsUnits = uint32_t(t.output.textureUnitMask.to_ulong());
            const uint64_t gsKey = variant_key::geometry_variant_key(
                regs.data(), t.base, gsUnits, gfxdk::strict_mul_key_term(gfxdk::strict_mul_for(gfxdk::strict_mul_mode(), true)));
            const uint64_t gsHash = variant_key::hash_bytes(t.glsl.data(), t.glsl.size(), yexp_gs::kSeedGeometry);
            std::array<uint32_t, LATTE_NUM_MAX_UNIFORM_BUFFERS> gsUbo{};
            const LatteDecompilerShaderResourceMapping gsMapping = t.output.resourceMappingVK;
            for (int i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++)
                if (gsMapping.uniformBuffersBindingPoint[i] >= 0)
                    gsUbo[i] = variant_key::declared_block_bytes(t.glsl, false, i, true);
            const std::vector<uint8_t> gsPayload = trans_payload(yexp_gs::kRecGeometry, gsKey, t.base, gsUnits, t.shader, gsHash,
                                                                 0, gsMapping, t.output.uniformOffsetsVK, gsUbo, 0);
            free_decompiled(t.shader);
            if (emit(index, gsKey, gsHash, yexp_gs::kWgs1Geometry, gsPayload, t.glsl)) gsWritten++;
        }
    }
    const bool ioOk = fclose(out) == 0;
    if (gl) fclose(gl);
    if (map) fclose(map);
    printf("transrec: %zu variants: %zu records written to %s, %zu same key again, %zu without their program, %zu failed, "
           "%zu without a DKSH in the pack (%zu sources to %s); recorded keys equal %zu / other %zu; KEY COLLISIONS %zu%s\n",
           variants.size(), written, outPath, dupKeys, noProgram, failed, noDksh, glWritten.size(), glPath ? glPath : "-",
           recordedSame, recordedOther, collisions, variant_key::canon_fetch_on() ? " (YEXP_DK_CANON_FETCH=1 keys)" : "");
    if (esWritten || gsWritten || gsFailed || gsNoProgram || !gsPrograms.empty())
        printf("transrec geometry: %zu ES records, %zu GS records written, %zu GS failed, %zu ES variants without their GS "
               "program (%zu GS programs given)\n", esWritten, gsWritten, gsFailed, gsNoProgram, gsPrograms.size());
    if (checkPath)
        printf("check %s: %zu records; same key: %zu byte-identical, %zu differ; %zu of its keys not made here\n", checkPath,
               reference.size(), checkSame, checkDiffer,
               size_t(std::count_if(reference.begin(), reference.end(), [&](auto& r) { return !keys.count(r.first); })));
    if (!ioOk) return 1;
    return checkDiffer || collisions ? 2 : 0;
}

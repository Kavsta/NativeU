// SPDX-License-Identifier: MPL-2.0
// (swhd-base) MPL-2.0.
//
// YEXP_GS=1: GX2 geometry shaders (GS) on the deko3d renderer. Default off: GS draws are counted and skipped
// (gx2_core.cpp yexp_skip_draw), as before.
//
// Technique (from Cemu's GX2 HLE and its OpenGL/Vulkan shader path; our own code): GX2SetGeometryShader writes the GS
// program, the copy program (into the VS registers: on Latte the VS runs the copy shader and the game's vertex shader
// runs as the export shader, ES, whose registers GX2SetVertexShader writes in GS mode), the ring item sizes, the
// output primitive and the GS mode. The renderer translates three stages with Cemu's decompiler: ES as a vertex
// shader whose outputs are the ES->GS ring (the "v2g" interface block, passV2GParameterN), the GS with the copy
// shader inlined (MEM_RING writes of the GS -> its outputs + EmitVertex, the GS->VS ring), and the pixel shader with
// the GS's outputs as inputs. The rings never exist in memory: as in Cemu's GL and Vulkan backends they are shader
// interface variables, so GX2SetGeometryShader{Input,Output}RingBuffer stay stubs.
//
// Pure logic here (host unit tests: tools/swhdbase/test_gs.sh); the HLE in gx2/gx2_resources.cpp, the draw gate in
// gx2/gx2_core.cpp, translation in gfx/deko/shaders_dk.cpp, the draw in gfx/deko/draw.cpp.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace yexp_gs {

// YEXP_GS: unset / "0" / anything else = 0 (off), "1" = on
inline int parse_mode(const char* s) {
    if (!s || !*s || s[1]) return 0;
    return s[0] == '1' ? 1 : 0;
}

// VGT_GS_MODE.MODE (bits 0-1): 0 off, else a GS scenario
inline bool gs_mode(uint32_t vgtGsMode) { return (vgtGsMode & 3u) != 0; }
// the GX2 front end's gate: a GS draw is skipped unless YEXP_GS is on
inline bool skip_draw(uint32_t vgtGsMode, bool on) { return gs_mode(vgtGsMode) && !on; }

// ---- registers (checked against Cemu's RegDefines.h / LatteReg.h in gx2_shader_regs.cpp)
inline constexpr uint32_t kSqPgmStartVs = 0xA216, kSqPgmResourcesVs = 0xA21A, kSqPgmStartGs = 0xA21B,
                          kSqPgmResourcesGs = 0xA21F, kSqPgmStartEs = 0xA220, kSqEsgsRingItemsize = 0xA22A,
                          kSqGsvsRingItemsize = 0xA22B, kSqGsVertItemsize = 0xA232, kSpiVsOutId0 = 0xA185,
                          kSpiVsOutConfig = 0xA1B1, kPaClVsOutCntl = 0xA207, kVgtGsMode = 0xA290,
                          kVgtGsOutPrimType = 0xA29B, kVgtStrmoutVtxStride0 = 0xA2B5, kVgtStrmoutBufferEn = 0xA2C8;

// ---- GX2GeometryShader (Cemu GX2_Shader.h GX2GeometryShader_t)
// regs[19]: 0 SQ_PGM_RESOURCES_GS, 1 VGT_GS_OUT_PRIM_TYPE, 2 VGT_GS_MODE, 3 PA_CL_VS_OUT_CNTL, 4 SQ_PGM_RESOURCES_VS
// (the copy shader's), 5 SQ_GS_VERT_ITEMSIZE, 6 SPI_VS_OUT_CONFIG, 7 the SPI_VS_OUT_ID count, 8-17 SPI_VS_OUT_ID_n,
// 18 VGT_STRMOUT_BUFFER_EN
inline constexpr uint32_t kGsRegs = 0x00, kGsShaderSize = 0x4C, kGsShaderPtr = 0x50, kGsCopySize = 0x54,
                          kGsCopyPtr = 0x58, kGsRingItemsize = 0x88, kGsUseStreamout = 0x8C, kGsStreamoutStride = 0x90,
                          kGsRBuffer = 0xA0, kGsRBufferCopy = 0xB0;
// GX2RBuffer: +0 flags, +4 elementSize, +8 elementCount, +C pointer

struct RegWrite {
    uint32_t reg, value;
};
inline constexpr size_t kMaxWrites = 40;

// The register writes of GX2SetGeometryShader(gs), in GX2's order (Cemu GX2_shader_legacy.cpp). ld(address) reads a
// big-endian guest word. Returns how many were written to out (at most kMaxWrites); 0 when gs is null.
template <class Load>
size_t geometry_shader_writes(uint32_t gs, Load&& ld, RegWrite* out) {
    if (!gs) return 0;
    size_t n = 0;
    auto put = [&](uint32_t reg, uint32_t value) {
        if (n < kMaxWrites) out[n++] = {reg, value};
    };
    auto reg = [&](uint32_t i) { return ld(gs + kGsRegs + 4 * i); };
    auto program = [&](uint32_t ptrAt, uint32_t sizeAt, uint32_t rbuffer, uint32_t& size) {
        if (const uint32_t p = ld(gs + ptrAt)) {
            size = ld(gs + sizeAt);
            return p;
        }
        size = ld(gs + rbuffer + 4) * ld(gs + rbuffer + 8);
        return ld(gs + rbuffer + 0xC);
    };
    uint32_t size = 0;
    const uint32_t prog = program(kGsShaderPtr, kGsShaderSize, kGsRBuffer, size);
    put(kSqPgmStartGs, prog >> 8);
    put(kSqPgmStartGs + 1, size >> 3);
    put(kSqPgmResourcesGs, reg(0));
    put(kVgtGsOutPrimType, reg(1));
    uint32_t mode = reg(2);
    if (!gs_mode(mode)) mode |= 3;  // (a bound GS is GS mode: SCENARIO_G)
    put(kVgtGsMode, mode);
    put(kSqGsVertItemsize, reg(5));
    if (ld(gs + kGsUseStreamout))
        for (uint32_t i = 0; i < 4; i++) put(kVgtStrmoutVtxStride0 + 4 * i, ld(gs + kGsStreamoutStride + 4 * i) >> 2);
    put(kVgtStrmoutBufferEn, reg(18));
    // the copy shader runs as the VS (the game's vertex shader went to the ES registers)
    uint32_t copySize = 0;
    const uint32_t copy = program(kGsCopyPtr, kGsCopySize, kGsRBufferCopy, copySize);
    put(kSqPgmStartVs, copy >> 8);
    put(kSqPgmStartVs + 1, copySize >> 3);
    put(kSqPgmResourcesVs, reg(4));
    put(kPaClVsOutCntl, reg(3));
    const uint32_t ids = reg(7) < 10 ? reg(7) : 10;
    for (uint32_t i = 0; i < ids; i++) put(kSpiVsOutId0 + i, reg(8 + i));
    put(kSpiVsOutConfig, reg(6));
    put(kSqGsvsRingItemsize, ld(gs + kGsRingItemsize) & 0x7FFF);
    return n;
}

// ---- translation records (shaders_dk.cpp, shadercache_dk_trans.bin): the first payload byte is the stage. Version
// 2 readers took it as "vertex" (!= 0); the new kinds are keys those readers never look up (GS draws never reach their
// renderer), so the file version stays and the old records read as before.
enum RecordStage : uint8_t {
    kRecPixel = 0,
    kRecVertex = 1,
    kRecGeometry = 2,  // a GS: the copy shader inlined; the same payload layout as the others
    kRecVertexEs = 3,  // a vertex shader translated as the ES of a GS: + u32 ring parameter count at the end
};
inline uint8_t record_stage(bool vertex, bool geometry, bool es) {
    return geometry ? kRecGeometry : !vertex ? kRecPixel : es ? kRecVertexEs : kRecVertex;
}
// The export-mask map (shaders_dk.cpp exportMasks: a vertex program's exports, known after its first translation, part
// of its key) has its own entry for a program translated as an ES: the ring exports are not the VS's out ids, and a
// lookup that cannot find the ES's mask misses its variant on every draw (HW 291: the ES decompiled 3 times a frame
// and never became ready, so no GS draw ran).
inline constexpr uint64_t kEsMaskSalt = 0xE5E5E5E5A5A5A5A5ull;
inline uint64_t export_mask_base(uint64_t base, bool es) { return es ? base ^ kEsMaskSalt : base; }

// what the record loader takes the record for: its exports field is a vertex shader's (exportMasks)
inline bool record_is_vertex(uint8_t stage) { return stage == kRecVertex || stage == kRecVertexEs; }
inline bool record_has_exports(uint8_t stage) { return record_is_vertex(stage); }
inline bool record_known(uint8_t stage) { return stage <= kRecVertexEs; }

// The record's head (the fields the start-up scan reads at fixed offsets: shaders_dk.cpp) and the ES tail (the last
// 4 bytes of a kRecVertexEs payload). Little-endian, packed.
struct RecordHead {
    uint8_t stage = 0;
    uint64_t key = 0, base = 0;
    uint32_t units = 0, exports = 0;
    uint64_t glslHash = 0;
};
inline constexpr size_t kRecordHeadSize = 1 + 8 + 8 + 4 + 4 + 8;
inline size_t tail_size(uint8_t stage) { return stage == kRecVertexEs ? 4 : 0; }
template <class Vec>
void put_head(Vec& out, const RecordHead& h) {
    auto put = [&](const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        out.insert(out.end(), b, b + n);
    };
    put(&h.stage, 1);
    put(&h.key, 8);
    put(&h.base, 8);
    put(&h.units, 4);
    put(&h.exports, 4);
    put(&h.glslHash, 8);
}
inline bool read_head(const uint8_t* p, size_t n, RecordHead* h) {
    if (n < kRecordHeadSize) return false;
    h->stage = p[0];
    std::memcpy(&h->key, p + 1, 8);
    std::memcpy(&h->base, p + 9, 8);
    std::memcpy(&h->units, p + 17, 4);
    std::memcpy(&h->exports, p + 21, 4);
    std::memcpy(&h->glslHash, p + 25, 8);
    return true;
}
template <class Vec>
void put_tail(Vec& out, uint8_t stage, uint32_t ringParams) {
    if (stage != kRecVertexEs) return;
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&ringParams);
    out.insert(out.end(), b, b + 4);
}
// the ES tail of a whole payload of n bytes (0 for other stages); false when the payload cannot hold it
inline bool read_tail(const uint8_t* p, size_t n, uint8_t stage, uint32_t* ringParams) {
    *ringParams = 0;
    if (stage != kRecVertexEs) return true;
    if (n < kRecordHeadSize + 4) return false;
    std::memcpy(ringParams, p + n - 4, 4);
    return true;
}
// a lookup for (want, key) takes the record
inline bool record_accepts(const RecordHead& h, uint8_t want, uint64_t key) { return h.stage == want && h.key == key; }

// ---- the GLSL hash seed (shaders_dk.cpp hash_bytes; yexp_pack.py glsl_hash) and the WGS1 record-1 stage byte
// (old readers: != 0 = vertex; a GS source in an old build's background list fails there and is compiled again here)
inline constexpr uint64_t kSeedVertex = 0x1111, kSeedPixel = 0x2222, kSeedGeometry = 0x3333;
inline constexpr uint8_t kWgs1Pixel = 0, kWgs1Vertex = 1, kWgs1Geometry = 2;
// uam::Stage / the WDK1 record's stage byte
inline constexpr uint8_t kDkVertex = 0, kDkGeometry = 3, kDkFragment = 4;
inline uint8_t dk_stage_of_wgs1(uint8_t wgs1) {
    return wgs1 == kWgs1Geometry ? kDkGeometry : wgs1 ? kDkVertex : kDkFragment;
}
inline uint64_t seed_of_wgs1(uint8_t wgs1) {
    return wgs1 == kWgs1Geometry ? kSeedGeometry : wgs1 ? kSeedVertex : kSeedPixel;
}

// a DKSH code compiled for one stage serves a shader of a stage: a failure recorded for another stage (an old build
// compiled a GS source as a vertex shader) is not this stage's result and is compiled again
inline bool failure_counts(uint8_t recordStage, uint8_t wantStage) { return recordStage == wantStage; }

}  // namespace yexp_gs

// (yexp_gs.cpp) at global scope: the gx2 and deko sides declare them through this header
bool yexp_gs_on();  // YEXP_GS=1
extern std::atomic<uint64_t> g_yexp_gs_draws, g_yexp_gs_drawn, g_yexp_gs_not_ready;

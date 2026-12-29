// SPDX-License-Identifier: MPL-2.0
// (swhd-base) MPL-2.0.
//
// YEXP_RECT=1: the game's GX2SetSpecialState(0) clear helper rects (GX2 primitive 0x11, RECT_LIST), drawn.
//
// The deko renderer has no rect primitive and skipped these draws (4 per frame in Yoshi's 1-1: the post chain's
// clears, so the targets they clear kept stale content). GX2SetSpecialState(0, on) writes PA_CL_VTE_CNTL = 0x300
// (no viewport scale / offset: the vertex position is WINDOW coordinates, pixels from the top-left, z as depth) and
// PA_CL_CLIP_CNTL = clip off + DX clip space (Cemu GX2_State.cpp _setSpecialState0). The statically linked helper
// draws one rect list of count 4 whose vertex shader has no attributes or samplers and returns VS uniform register
// [vertex id]; the hardware takes the first 3 vertices as 3 corners and derives the 4th. Drawn as an ordinary
// clip-space quad the pixel rect (0,0)-(w,h) would clear only the top-right quarter of the target.
//
// Technique (ported from NativeU's runtime/special_state.h, our own code): the render thread
// tracks the special-state flags in order with the draws (OP_SPECIAL_STATE). A rect draw of that shape under state 0
// gets VS uniform registers 0..3 rewritten to the clip-space corners of the rect (a perimeter quad for the (0,1,2)
// (0,2,3) expansion, keeping the winding, w = 1) and a whole-target viewport with depth range 0..1, for that draw
// only; the registers are put back after it. No shader, cache key or pipeline changes: 0 new shader variants.
// Everything else that is a rect stays skipped (counted as refused).
//
// Pure logic here (host unit tests: tools/swhdbase/test_rect.sh); the deko glue is in gfx/deko/draw.cpp.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace yexp_rect {

inline constexpr unsigned kStates = 9;  // GX2_SPECIAL_STATE 0..8
inline constexpr unsigned kClear = 0, kClearAsDepth = 8;

// the flag word after GX2SetSpecialState(id, enable); unknown ids leave it as it is
inline uint16_t apply(uint16_t flags, uint32_t id, uint32_t enable) {
    if (id >= kStates) return flags;
    const uint16_t bit = uint16_t(1u << id);
    return enable ? uint16_t(flags | bit) : uint16_t(flags & ~bit);
}
inline bool on(uint16_t flags, unsigned id) { return id < kStates && ((flags >> id) & 1u) != 0; }

// YEXP_RECT: unset / "0" / garbage = 0 (off), "1" = on, "2" = on + log the first accepted and refused draws
inline int parse_mode(const char* s) {
    if (!s || !*s || s[1]) return 0;
    return s[0] == '1' ? 1 : s[0] == '2' ? 2 : 0;
}

// Why a rect draw is not drawn (0 = it is the helper's window rect)
enum Refusal : uint8_t {
    kOk = 0,
    kNotState0,       // special state 0 is off (a rect list in clip space: no derived corner here)
    kState8,          // state 8 is on as well (clear colour as depth: not modelled)
    kCount,           // not 3 or 4 vertices (one rect)
    kIndexed,
    kFirstVertex,     // base vertex not 0
    kInstanced,
    kVertexInputs,    // the vertex shader fetches attributes
    kVertexSamplers,  // ... or samples textures
    kUniforms,        // ... or does not read its corners from the uniform registers
    kVte,             // the VS was translated with a viewport scale off (it converts window space itself)
    kCorners,         // the registers are not an axis-aligned pixel rect (or not finite)
    kTarget,          // no render target with a size
    kRefusals
};
inline const char* refusal_name(unsigned r) {
    static const char* const names[kRefusals] = {"ok",       "state 0 off", "state 8 on", "count",  "indexed",  "first vertex",
                                                 "instanced", "vs inputs",   "vs samplers", "uniforms", "vte", "corners", "target"};
    return r < kRefusals ? names[r] : "?";
}

// the draw shape this path handles (registers checked later by window_rect_to_clip)
inline Refusal window_rect_draw(uint16_t flags, uint32_t count, bool indexed, uint32_t baseVertex, uint32_t instances,
                                size_t vertexInputs, size_t vertexSamplers, bool uniformRegisters,
                                bool viewportTransform) {
    if (!on(flags, kClear)) return kNotState0;
    if (on(flags, kClearAsDepth)) return kState8;
    if (count != 3 && count != 4) return kCount;
    if (indexed) return kIndexed;
    if (baseVertex != 0) return kFirstVertex;
    if (instances > 1) return kInstanced;
    if (vertexInputs != 0) return kVertexInputs;
    if (vertexSamplers != 0) return kVertexSamplers;
    if (!uniformRegisters) return kUniforms;
    if (!viewportTransform) return kVte;
    return kOk;
}

// (yexprect2) Whether the vertex shader reads its corners from uniform registers 0..2 (3), judged from what BOTH a
// freshly translated shader and one rebuilt from its translation record carry: the uniform block's offsets
// (LatteDecompilerOutputUniformOffsets) and the remapped register entries. The decompiler's uniformMode is not read: a
// record does not store it (shader_from_record leaves 0 = none), so where translation records load, every
// rect was refused "uniforms" while a fresh translation drew them.
//   cfileOffset / cfileCount: offset_uniformRegister / count_uniformRegister (vec4s), the register file (FULL_CFILE);
//     the quad's 4 vertices read registers 0..3, so at least 4 of them.
//   remappedOffset: offset_remapped (REMAPPED); its register entries (indexOffset, bytes: register n = 16 n) must
//     include registers 0, 1 and 2, and it may read no uniform block (bufferGroups).
// Anything else (no uniforms, uniform buffers / FULL_CBANK) is refused.
template <class Entries>
inline bool corner_registers(int32_t cfileOffset, int32_t cfileCount, int32_t remappedOffset, const Entries& regs,
                             size_t bufferGroups) {
    if (cfileOffset >= 0) return cfileCount >= 4;
    if (remappedOffset < 0 || bufferGroups != 0) return false;
    unsigned seen = 0;
    for (const auto& e : regs)
        if (e.indexOffset < 64 && e.indexOffset % 16 == 0) seen |= 1u << (e.indexOffset / 16);
    return (seen & 7u) == 7u;
}

// Registers 0..3 (16 words, float bits) of the first 3 corners in window pixels -> the clip-space corners of the same
// rect for a whole-target viewport (window_viewport), as a perimeter quad, w = 1. Winding: the quad lands in the
// framebuffer (row 0 at the top) with the winding the first 3 corners have there (window space, y down), so the
// game's cull / two-sided stencil state sees what the hardware does; clip y points up, so the clip-space order is
// the opposite one. (NativeU's version kept the clip-space sign: the legacy draw's winding, not the hardware's.) z: the depth the rect writes is corner 0's z; halfZ = the vertex shader was translated for DX clip space
// (PA_CL_CLIP_CNTL bit 19: it passes z on), else it maps z to (z + 1) / 2, so -1..1 z is written as 2 z - 1.
// Returns false and leaves the words as they are when the 3 corners are not an axis-aligned pixel rect.
inline bool window_rect_to_clip(uint32_t* c, size_t words, float targetW, float targetH, bool halfZ) {
    if (c == nullptr || words < 16 || !(targetW > 0.0f) || !(targetH > 0.0f)) return false;
    float p[3][4];
    std::memcpy(p, c, sizeof p);
    for (const auto& v : p)
        for (unsigned i = 0; i < 3; ++i)
            if (!(v[i] >= -65536.0f && v[i] <= 65536.0f)) return false;  // (also refuses NaN)
    const float x0 = std::min({p[0][0], p[1][0], p[2][0]}), x1 = std::max({p[0][0], p[1][0], p[2][0]});
    const float y0 = std::min({p[0][1], p[1][1], p[2][1]}), y1 = std::max({p[0][1], p[1][1], p[2][1]});
    if (!(x1 > x0) || !(y1 > y0)) return false;
    for (const auto& v : p)  // each corner on a corner of the box
        if ((v[0] != x0 && v[0] != x1) || (v[1] != y0 && v[1] != y1)) return false;
    const float area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1]);
    if (area == 0.0f) return false;  // (two corners on one)
    const float l = x0 * 2.0f / targetW - 1.0f, r = x1 * 2.0f / targetW - 1.0f;
    const float t = 1.0f - y0 * 2.0f / targetH, b = 1.0f - y1 * 2.0f / targetH;
    const float z = halfZ ? p[0][2] : p[0][2] * 2.0f - 1.0f;
    const float ccw[4][4] = {{l, b, z, 1.0f}, {r, b, z, 1.0f}, {r, t, z, 1.0f}, {l, t, z, 1.0f}};
    const float cw[4][4] = {{l, b, z, 1.0f}, {l, t, z, 1.0f}, {r, t, z, 1.0f}, {r, b, z, 1.0f}};
    std::memcpy(c, area > 0.0f ? cw : ccw, sizeof ccw);
    return true;
}

// PA_CL_VPORT_XSCALE, XOFFSET, YSCALE, YOFFSET, ZSCALE, ZOFFSET (float bits, the registers' order) of the whole target
// as GX2SetViewport(0, 0, w, h, 0, 1) writes them: clip x -1..1 -> 0..w, clip y 1..-1 -> rows 0..h, depth 0..1 (the
// near / far the renderer derives: DX clip space near = zoffset, else zoffset - zscale; far = zoffset + zscale)
inline void window_viewport(float targetW, float targetH, bool halfZ, uint32_t out[6]) {
    const float v[6] = {targetW * 0.5f, targetW * 0.5f, -targetH * 0.5f, targetH * 0.5f, halfZ ? 1.0f : 0.5f,
                        halfZ ? 0.0f : 0.5f};
    std::memcpy(out, v, sizeof v);
}

}  // namespace yexp_rect

// (yexp_rect.cpp) at global scope: the gx2 and deko sides declare them through this header
int yexp_rect_mode();                                       // YEXP_RECT: 0 off, 1 on, 2 on + log
bool yexp_rect_on();
void yexp_special_state(uint32_t id, uint32_t enable);      // render thread: OP_SPECIAL_STATE
extern uint16_t g_yexp_special_flags;                       // render thread: the flags it has executed
extern std::atomic<uint64_t> g_yexp_rect_draws, g_yexp_rect_refused;  // the stats line's rect_draws / rect_refused

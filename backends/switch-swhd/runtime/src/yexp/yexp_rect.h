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
#include <cmath>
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
    kState8Alias,     // (state 8) colour buffer 0 is not the depth buffer's memory: no surface known to clear
    kState8Surface,   // (state 8) that surface cannot be cleared (depth / compressed / no image / a format that cannot render)
    kClipCorners,     // (state 0 off) registers 0..3 are not a rectangle whose 4th corner is v0 + v2 - v1
    kRefusals
};
inline const char* refusal_name(unsigned r) {
    static const char* const names[kRefusals] = {"ok",       "state 0 off", "state 8 on", "count",  "indexed",  "first vertex",
                                                 "instanced", "vs inputs",   "vs samplers", "uniforms", "vte", "corners", "target",
                                                 "state 8 alias", "state 8 surface", "clip corners"};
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

// ---- (gapsrect 12-30) a rect list outside state 0: clip space, the ordinary viewport
// Yoshi draws one at a level load with special state 2 on (flags 0x004, a different vertex shader): registers 0..3 =
// (-1,1) (1,1) (1,-1) (-1,-1), a whole-target quad in clip space. Cemu draws rect lists outside state 0 like any other
// (its geometry-shader rect emulation; the renderers act on states 5 and 8 only). The hardware takes vertices 0..2 and
// derives the 4th corner as v0 + v2 - v1 (the right angle at v1). When register 3 already holds exactly that corner
// (all 4 components) and the angle at v1 is a right angle, drawing vertices 0..3 as a quad (0,1,2)(0,2,3) gives the
// hardware's rect for any vertex shader affine in its uniform registers (f(v0) + f(v2) - f(v1) = f(v3)), with the
// winding of (0,1,2): no register, viewport or shader change. Anything else stays refused.
inline bool clip_rect_quad(const uint32_t* c) {
    if (c == nullptr) return false;
    float p[4][4];
    std::memcpy(p, c, sizeof p);
    for (const auto& v : p)
        for (unsigned i = 0; i < 4; ++i)
            if (!(v[i] >= -65536.0f && v[i] <= 65536.0f)) return false;  // (also NaN)
    for (unsigned i = 0; i < 4; ++i)
        if (p[3][i] != p[0][i] + p[2][i] - p[1][i]) return false;
    if (p[0][3] != p[1][3] || p[2][3] != p[1][3] || !(p[1][3] > 0.0f)) return false;  // one w: a parallelogram on screen too
    const float ax = p[0][0] - p[1][0], ay = p[0][1] - p[1][1], bx = p[2][0] - p[1][0], by = p[2][1] - p[1][1];
    return ax * bx + ay * by == 0.0f && ax * by - ay * bx != 0.0f;  // a right angle at v1, not flat
}
inline Refusal clip_rect_draw(uint16_t flags, uint32_t count, bool indexed, uint32_t baseVertex, uint32_t instances,
                              size_t vertexInputs, size_t vertexSamplers, bool uniformRegisters, const uint32_t* c) {
    if (on(flags, kClear)) return kNotState0;  // (wrong caller: the window-space path)
    if (on(flags, kClearAsDepth)) return kState8;
    if (count != 3 && count != 4) return kCount;
    if (indexed) return kIndexed;
    if (baseVertex != 0) return kFirstVertex;
    if (instances > 1) return kInstanced;
    if (vertexInputs != 0) return kVertexInputs;
    if (vertexSamplers != 0) return kVertexSamplers;
    if (!uniformRegisters) return kUniforms;
    if (!clip_rect_quad(c)) return kClipCorners;
    return kOk;
}

// ---- (gapsrect 12-30) state 8: "clear colour as depth"
// The helper's other rect (special states 0 and 8 on, flags 0x101): the colour surface's memory is bound as the depth
// buffer too and the rect writes the clear colour's bits as depth (Yoshi: the 854x480 GamePad buffer, corner z
// -2.71559e+38 = bits FF4C4C4C, a grey). Cemu (LatteDraw_handleSpecialState8_clearAsDepth) and NativeU
// (special_state.h clear_value / clear_targets) instead clear the colour surface at the depth buffer's address to the
// PIXEL uniform register 0 value, the whole surface. Here: the colour surface bound as colour buffer 0 when it is the
// depth buffer's memory (the helper's alias, NativeU create_from_bound) is cleared to pixel register 0 within the
// rect's pixel box. Not drawn as a draw: no shader, no host depth image.
inline bool state8_clear(uint16_t flags) { return on(flags, kClear) && on(flags, kClearAsDepth); }

// colour buffer 0 is the depth buffer's memory: the same address, or the same apart from a macro-tiled surface's
// swizzle bits (0x700: the renderer keeps them out of a surface's address, surfaces.cpp split_swizzle)
inline bool state8_alias(uint32_t depthBase, uint32_t colorBase) {
    return depthBase != 0 && colorBase != 0 && (colorBase & ~0x700u) == (depthBase & ~0x700u);
}

// pixel uniform register 0 (4 words, float bits) -> the clear value; NaN / inf -> 0 (a colour clear cannot take them)
inline void state8_value(const uint32_t* psReg0, float out[4]) {
    for (unsigned i = 0; i < 4; ++i) {
        float f = 0.0f;
        if (psReg0) std::memcpy(&f, &psReg0[i], sizeof f);
        out[i] = (f == f && f > -3.0e38f && f < 3.0e38f) ? f : 0.0f;
    }
}

// a 32-bit word as RGBA8 in memory order (byte 0 = R), 0..1: what the rect's depth bits leave in an RGBA8 surface
// (the log's cross-check of state8_value)
inline void rgba8_from_bits(uint32_t bits, float out[4]) {
    for (unsigned i = 0; i < 4; ++i) out[i] = float((bits >> (8 * i)) & 0xFFu) / 255.0f;
}

// The pixel box of the first 3 corners (registers 0..2, window pixels), clamped to the target: x0 y0 x1 y1 (x1 / y1
// exclusive). False when the corners are not finite or the box is empty after the clamp.
inline bool pixel_box(const uint32_t* c, uint32_t targetW, uint32_t targetH, uint32_t box[4]) {
    if (c == nullptr || targetW == 0 || targetH == 0) return false;
    float p[3][4];
    std::memcpy(p, c, sizeof p);
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (const auto& v : p) {
        if (!(v[0] >= -65536.0f && v[0] <= 65536.0f) || !(v[1] >= -65536.0f && v[1] <= 65536.0f)) return false;
        x0 = std::min(x0, v[0]), x1 = std::max(x1, v[0]), y0 = std::min(y0, v[1]), y1 = std::max(y1, v[1]);
    }
    const auto clamp = [](float f, uint32_t hi) { return uint32_t(std::clamp(f, 0.0f, float(hi)) + 0.5f); };
    box[0] = clamp(x0, targetW), box[1] = clamp(y0, targetH), box[2] = clamp(x1, targetW), box[3] = clamp(y1, targetH);
    return box[2] > box[0] && box[3] > box[1];
}

// the box covers the whole w x h surface (then the clear is a whole-surface one: nothing of the old content kept)
inline bool covers_whole(const uint32_t box[4], uint32_t w, uint32_t h) {
    return box[0] == 0 && box[1] == 0 && box[2] >= w && box[3] >= h;
}
// a guest-pixel box -> the image's pixels (pw x ph for a w x h surface: internal resolution), x y width height;
// edges outward (floor / ceil), clamped to the image
inline void scale_box(const uint32_t box[4], uint32_t w, uint32_t h, uint32_t pw, uint32_t ph, uint32_t out[4]) {
    const double sx = w ? double(pw) / w : 1.0, sy = h ? double(ph) / h : 1.0;
    const uint32_t x0 = std::min<uint32_t>(uint32_t(std::floor(box[0] * sx)), pw);
    const uint32_t y0 = std::min<uint32_t>(uint32_t(std::floor(box[1] * sy)), ph);
    const uint32_t x1 = std::min<uint32_t>(uint32_t(std::ceil(box[2] * sx)), pw);
    const uint32_t y1 = std::min<uint32_t>(uint32_t(std::ceil(box[3] * sy)), ph);
    out[0] = x0, out[1] = y0, out[2] = x1 > x0 ? x1 - x0 : 0, out[3] = y1 > y0 ? y1 - y0 : 0;
}

// ---- the log: one line per kind of rect (YEXP_RECT=2), not only the first few of the run (the menus' rects came
// after the boot's 6 in job 111). Kind = drawn / why, flags, count, vertex shader, the corners' box.
inline uint64_t signature(bool drawn, unsigned why, uint16_t flags, uint32_t count, uint32_t vs, const uint32_t* c) {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](uint64_t v) {
        for (unsigned i = 0; i < 8; ++i) h = (h ^ ((v >> (8 * i)) & 0xFF)) * 1099511628211ull;
    };
    mix(drawn), mix(why), mix(flags), mix(count), mix(vs);
    if (c)
        for (unsigned v = 0; v < 3; ++v) mix(uint64_t(c[4 * v]) << 32 | c[4 * v + 1]);  // x, y of corners 0..2
    return h;
}
template <size_t N>
struct SeenSet {
    uint64_t sig[N]{};
    size_t n = 0;
    // true the first time sig is seen while there is room (then the caller logs it); false afterwards or when full
    bool first(uint64_t s) {
        for (size_t i = 0; i < n; ++i)
            if (sig[i] == s) return false;
        if (n == N) return false;
        sig[n++] = s;
        return true;
    }
};

}  // namespace yexp_rect

// (yexp_rect.cpp) at global scope: the gx2 and deko sides declare them through this header
int yexp_rect_mode();                                       // YEXP_RECT: 0 off, 1 on, 2 on + log
bool yexp_rect_on();
void yexp_special_state(uint32_t id, uint32_t enable);      // render thread: OP_SPECIAL_STATE
extern uint16_t g_yexp_special_flags;                       // render thread: the flags it has executed
extern std::atomic<uint64_t> g_yexp_rect_draws, g_yexp_rect_refused;  // the stats line's rect_draws / rect_refused
// (gapsrect) state-8 rects: cleared (rect_s8_clears), or not cleared on purpose because the surface is the GamePad
// picture's only while the GamePad picture is not shown, or the TV's only while the TV picture is not (rect_unshown:
// the renderer's own GamePad-only / TV-only clear skips, clear_color)
extern std::atomic<uint64_t> g_yexp_rect_s8_clears, g_yexp_rect_unshown;

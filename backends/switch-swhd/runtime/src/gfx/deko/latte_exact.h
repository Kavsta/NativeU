// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (swhd-base stubaudit) GX2 / Latte state the deko3d renderer approximated, next to Cemu's implementation
// (cemu-project/Cemu, MPL-2.0: src/Cafe/HW/Latte/Renderer/Vulkan/VulkanRendererCore.cpp sampler creation,
// VulkanPipelineCompiler.cpp rasterizer). Pure logic, host-tested (tools/swhdbase/test_latte_exact.sh).
//
//   YEXP_LATTE_EXACT=1 (default off; unset / anything else = the old behaviour, bit for bit):
//     - sampler wrap: every SQ_TEX_CLAMP value to the Maxwell mode of the same name (deko3d has all eight). The old
//       table (gfx/gl's) drew CLAMP_HALF_BORDER as full border and both MIRROR_ONCE_*BORDER as mirror-clamp-to-edge.
//       Cemu's Vulkan table has no half-border mode either (4 -> edge, 5 / 7 -> border); here they are exact.
//     - border colour REGISTER (BORDER_COLOR_TYPE 3): the colour from TD_{PS,VS,GS}_SAMPLER<n>_BORDER_RED..ALPHA
//       (GX2Set*SamplerBorderColor), as Cemu's VK_EXT_custom_border_color path; before: transparent black.
//     - points: PA_SU_POINT_SIZE WIDTH (bits 16-31; Cemu's choice) instead of HEIGHT (bits 0-15). Equal for
//       GX2SetPointSize(w, w).
//     - lines: PA_SU_LINE_CNTL width (GX2SetLineWidth writes width * 8) instead of deko3d's fixed 1 pixel (Cemu: 1).
//     - polygon offset: PA_SU_POLY_OFFSET_CLAMP as the depth-bias clamp (Cemu's vkCmdSetDepthBias); before: no clamp.
//   YEXP_ANISO_GAME=1 (default off): the sampler's own MAX_ANISO_RATIO (1 << ratio, as Cemu) on mipmapped linear
//     samplers without depth compare; the larger of it and the overlay / WWHD_ANISO level. Costs GPU time.
//   YEXP_STATE_CENSUS=1 (default off): counts, per draw and per bound sampler, the state above and the state both
//     renderers still ignore; "[gx2-state-census]" rows at exit (gx2/yexp_gx2_counts.cpp).
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace gfxdk::latte_exact {

// deko3d's DkWrapMode values (deko3d.h; descriptors.cpp static_asserts them)
enum : uint32_t {
    kRepeat = 0,
    kMirroredRepeat = 1,
    kClampToEdge = 2,
    kClampToBorder = 3,
    kClamp = 4,  // GL_CLAMP: half border
    kMirrorClampToEdge = 5,
    kMirrorClampToBorder = 6,
    kMirrorClamp = 7,  // mirror once, half border
};

inline bool word_on(const char* v) { return v && !strcmp(v, "1"); }
inline bool exact_on() {
    static const bool on = word_on(getenv("YEXP_LATTE_EXACT"));
    return on;
}
inline bool aniso_game_on() {
    static const bool on = word_on(getenv("YEXP_ANISO_GAME"));
    return on;
}
inline bool census_on() {
    static const bool on = word_on(getenv("YEXP_STATE_CENSUS"));
    return on;
}

// ---- SQ_TEX_SAMPLER_WORD0 fields (LatteReg.h LATTE_SQ_TEX_SAMPLER_WORD0_0)
inline uint32_t clamp_x(uint32_t w0) { return w0 & 7; }
inline uint32_t clamp_y(uint32_t w0) { return (w0 >> 3) & 7; }
inline uint32_t clamp_z(uint32_t w0) { return (w0 >> 6) & 7; }
inline uint32_t mip_filter(uint32_t w0) { return (w0 >> 17) & 3; }
inline uint32_t max_aniso_ratio(uint32_t w0) { return (w0 >> 19) & 7; }
inline uint32_t border_type(uint32_t w0) { return (w0 >> 22) & 3; }
constexpr uint32_t kBorderRegister = 3;

// the old table (gfx/gl draw.cpp sampler()): 4 and 6 full border, 3 / 5 / 7 mirror clamp to edge
inline uint32_t wrap_legacy(uint32_t clamp) {
    switch (clamp & 7) {
    case 0: return kRepeat;
    case 1: return kMirroredRepeat;
    case 2: return kClampToEdge;
    case 3: case 5: case 7: return kMirrorClampToEdge;
    default: return kClampToBorder;
    }
}
// Latte SQ_TEX_CLAMP: WRAP, MIRROR, CLAMP_LAST_TEXEL, MIRROR_ONCE_LAST_TEXEL, CLAMP_HALF_BORDER,
// MIRROR_ONCE_HALF_BORDER, CLAMP_BORDER, MIRROR_ONCE_BORDER
inline uint32_t wrap_exact(uint32_t clamp) {
    static const uint32_t t[8] = {kRepeat, kMirroredRepeat, kClampToEdge, kMirrorClampToEdge,
                                  kClamp,  kMirrorClamp,    kClampToBorder, kMirrorClampToBorder};
    return t[clamp & 7];
}
inline uint32_t wrap(uint32_t clamp, bool exact) { return exact ? wrap_exact(clamp) : wrap_legacy(clamp); }

// a mode that can read the border colour (half or full border)
inline bool clamp_reads_border(uint32_t clamp) { return (clamp & 7) >= 4; }
inline bool reads_border(uint32_t w0) {
    return clamp_reads_border(clamp_x(w0)) || clamp_reads_border(clamp_y(w0)) || clamp_reads_border(clamp_z(w0));
}
// an axis whose old mode differs from the exact one (4, 5, 7)
inline bool wrap_differs(uint32_t w0) {
    const uint32_t c[3] = {clamp_x(w0), clamp_y(w0), clamp_z(w0)};
    for (uint32_t i = 0; i < 3; i++)
        if (wrap_legacy(c[i]) != wrap_exact(c[i])) return true;
    return false;
}
// the sampler takes its border colour from the TD_*_SAMPLER registers (the old path drew transparent black)
inline bool border_from_registers(uint32_t w0) { return border_type(w0) == kBorderRegister; }

// the register block of a stage's sampler: TD_PS_SAMPLER0_BORDER_RED 0x2900, VS 0x2980, GS 0x2A00 (LatteReg.h),
// four words per stage-relative sampler index (Cemu: stageSamplerIndex)
inline uint32_t border_reg(int stage, uint32_t samplerIndex) {
    const uint32_t base = stage == 2 ? 0x2A00u : stage == 0 ? 0x2980u : 0x2900u;  // (draw.cpp: 0 vertex, 1 pixel, 2 geometry)
    return base + samplerIndex * 4;
}

// the game's anisotropy: 1 << MAX_ANISO_RATIO (Cemu), at most 16
inline int game_aniso(uint32_t w0) {
    const uint32_t r = max_aniso_ratio(w0);
    return r >= 4 ? 16 : 1 << r;
}
// the level a sampler gets: the user's level, or with YEXP_ANISO_GAME the larger of it and the game's
inline int aniso_level(int user, uint32_t w0, bool gameOn) {
    const int g = gameOn ? game_aniso(w0) : 1;
    return g > user ? g : user;
}

// ---- rasterizer
// PA_SU_POINT_SIZE: HEIGHT bits 0-15, WIDTH bits 16-31, 1/8 pixel; 0 is the smallest (1/8, as both renderers)
inline float point_size(uint32_t reg, bool exact) {
    const uint32_t v = exact ? reg >> 16 : reg & 0xFFFF;
    const float p = float(v) / 8.0f;
    return p == 0 ? 0.125f : p;
}
// PA_SU_LINE_CNTL as GX2SetLineWidth writes it (width * 8); 0 = 1 pixel (deko3d's default)
inline float line_width(uint32_t reg) {
    const uint32_t v = reg & 0xFFFF;
    return v ? float(v) / 8.0f : 1.0f;
}
// GX2 primitive modes that draw lines (LINES, LINE_STRIP, LINE_LOOP)
inline bool line_prim(uint32_t prim) { return prim == 2 || prim == 3 || prim == 0x12; }

// ---- the census: what a draw / a bound sampler uses that the renderer approximates or ignores
enum Census : uint32_t {
    kCensusDraws,             // draws seen (denominator)
    kCensusSamplers,          // sampler binds seen (denominator)
    kCensusBorderRegister,    // reads the border with BORDER_COLOR_TYPE 3
    kCensusBorderRegisterSet, // ... and its register colour is not transparent black (the old path differs)
    kCensusWrapDiffers,       // CLAMP 4 / 5 / 7 on an axis (the old table differs)
    kCensusAnisoGame,         // MAX_ANISO_RATIO > 0 (ignored unless YEXP_ANISO_GAME)
    kCensusLodInverted,       // mipmapped with MIN_LOD > MAX_LOD
    kCensusPointWh,           // points with WIDTH != HEIGHT
    kCensusLineWide,          // lines wider than 1 pixel
    kCensusPolyBack,          // a non-culled back face whose polygon offset differs from what is drawn (upper bound)
    kCensusAlphaToMask,       // DB_ALPHA_TO_MASK on (ignored here and by Cemu; single-sampled)
    kCensusUserClip,          // PA_CL_CLIP_CNTL UCP_ENA_0..5 (ignored here and by Cemu)
    kCensusZClipSplit,        // near and far clipping disabled separately (Cemu asserts; here far decides)
    kCensusPolyClamp,         // triangles with OFFSET_FRONT and a non-zero PA_SU_POLY_OFFSET_CLAMP (dropped unless EXACT)
    kCensusCount
};
inline const char* const kCensusNames[kCensusCount] = {
    "draws", "sampler_binds", "smp_border_register", "smp_border_register_set", "smp_wrap_differs",
    "smp_aniso_game", "smp_lod_inverted", "point_w_ne_h", "line_wide", "poly_offset_back",
    "alpha_to_mask", "user_clip_planes", "zclip_split", "poly_offset_clamp"};

// one bound sampler: words = SQ_TEX_SAMPLER_WORD0..2, border = its four TD_*_BORDER words
inline void census_sampler(const uint32_t* words, const uint32_t* border, uint64_t* c) {
    const uint32_t w0 = words[0], w1 = words[1];
    c[kCensusSamplers]++;
    if (reads_border(w0) && border_from_registers(w0)) {
        c[kCensusBorderRegister]++;
        if (border[0] | border[1] | border[2] | border[3]) c[kCensusBorderRegisterSet]++;
    }
    if (wrap_differs(w0)) c[kCensusWrapDiffers]++;
    if (max_aniso_ratio(w0)) c[kCensusAnisoGame]++;
    if (mip_filter(w0) && (w1 & 0x3FF) > ((w1 >> 10) & 0x3FF)) c[kCensusLodInverted]++;
}

// register offsets the draw census reads (LatteReg.h REGADDR)
constexpr uint32_t kPaClClipCntl = 0xA204, kPaSuScModeCntl = 0xA205, kPaSuPointSize = 0xA280, kPaSuLineCntl = 0xA282,
                   kPaSuPolyFrontScale = 0xA380, kPaSuPolyFrontOffset = 0xA381, kPaSuPolyBackScale = 0xA382,
                   kPaSuPolyBackOffset = 0xA383, kDbAlphaToMask = 0xA351,
                   kPaSuPolyClamp = 0xA37F;

// one draw: r = the register file
inline void census_draw(const uint32_t* r, uint32_t prim, uint64_t* c) {
    c[kCensusDraws]++;
    const uint32_t sc = r[kPaSuScModeCntl], clip = r[kPaClClipCntl];
    if (prim == 1 && (r[kPaSuPointSize] >> 16) != (r[kPaSuPointSize] & 0xFFFF)) c[kCensusPointWh]++;
    if (line_prim(prim) && line_width(r[kPaSuLineCntl]) != 1.0f) c[kCensusLineWide]++;
    // the back face: Latte offsets it with the back values when OFFSET_BACK is on; drawn here with the front values when
    // OFFSET_FRONT is on (deko3d DkPolygonFlag_All), else without. A culled back face draws nothing either way.
    const bool front = (sc >> 11) & 1, back = (sc >> 12) & 1, backCulled = (sc >> 1) & 1;
    const bool tri = prim >= 4 && !line_prim(prim);  // (points and lines take no polygon offset here)
    if (tri && !backCulled && (back != front || (back && (r[kPaSuPolyBackScale] != r[kPaSuPolyFrontScale] ||
                                                   r[kPaSuPolyBackOffset] != r[kPaSuPolyFrontOffset]))))
        c[kCensusPolyBack]++;
    if (tri && front && (r[kPaSuPolyClamp] & 0x7FFFFFFFu)) c[kCensusPolyClamp]++;  // (+0.0 / -0.0: no clamp)
    if (r[kDbAlphaToMask] & 1) c[kCensusAlphaToMask]++;
    if (clip & 0x3F) c[kCensusUserClip]++;
    if (((clip >> 26) & 1) != ((clip >> 27) & 1)) c[kCensusZClipSplit]++;
}

}  // namespace gfxdk::latte_exact

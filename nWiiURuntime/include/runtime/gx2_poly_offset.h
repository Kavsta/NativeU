#pragma once

// wwhd4 NWIIU_POLY_OFFSET=1 (default off; on in the wwhd profiles): GX2
// polygon offset (PA_SU_POLY_OFFSET_*, enabled by PA_SU_SC_MODE_CNTL
// POLY_OFFSET_FRONT_ENABLE) becomes the pipeline's depth bias, like Cemu
// (VulkanRendererCore draw_updateDepthBias: constant = FRONT_OFFSET, slope =
// FRONT_SCALE / 16, clamp = CLAMP; front values only). Shadow passes rely on
// it: without it the receivers self-shadow (acne), which the screen-space
// mask blur turns into large over-dark areas (Wind Waker HD's lookout deck).
//
// The guest's constant offset is in units of its depth format's resolution;
// ours renders depth as D32F, whose resolution near z = 0.5..1 is 2^-24
// against 2^-16 for D16, so the constant is scaled by kD16ToD32Units (exact
// for z in [0.5, 1), smaller depths get a proportionally larger offset than
// the guest asked for). The slope factor is format independent.
//
// Pipeline key: SDL_GPU depth bias is pipeline state. The three floats ride
// in the pipeline key's per-target blend words of attachments 5-7
// (mrt_blend[4..6]), which only exist for 6+ colour targets; a draw with more
// than 5 targets keeps no bias (logged once). With the gate off those words
// are 0 as before, so every key and journal record is unchanged.

#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <optional>

namespace nwii::runtime {

inline std::atomic<int>& poly_offset_override() {
    static std::atomic<int> value{-1};
    return value;
}
inline void poly_offset_set_for_test(int value) { poly_offset_override().store(value); }
// tphdgfx: NWIIU_POLY_OFFSET=1 = wwhd4 (the constant in D16 units for every
// depth format); =2 = the constant in units of the guest depth buffer's format
// (D16 x256, 24-bit / float depth x1: Twilight Princess HD's D24S8 scene with
// offsets like -10 got 256 times too much bias under =1, whole slabs of
// geometry jumped in front of the sky). Any other non-zero value = 1.
inline int poly_offset_mode_from(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return 0;
    return v[0] == '2' ? 2 : 1;
}
inline int poly_offset_mode() {
    const int o = poly_offset_override().load();
    if (o >= 0) return o;
    static const int mode = poly_offset_mode_from(std::getenv("NWIIU_POLY_OFFSET"));
    return mode;
}
inline bool poly_offset_enabled() { return poly_offset_mode() != 0; }

inline constexpr float kD16ToD32Units = 256.0f;  // 2^-16 / 2^-24

// Host (D32F, z in [0.5, 1)) depth units per guest constant-offset unit for a
// GX2 depth surface format: UNORM_16 (D16) 2^-16 / 2^-24 = 256; 24-bit unorm
// (D24S8 / X24) and float depth (R32F / D32F_S8) 1; anything else keeps the
// D16 factor (the wwhd4 behaviour).
constexpr float poly_offset_units(uint32_t gx2_depth_format) {
    switch (gx2_depth_format & 0x3Fu) {
    case 0x05: return kD16ToD32Units;  // UNORM_R16 / D16
    case 0x11:                         // UNORM_R24_X8 / D24_S8
    case 0x06:                         // FLOAT_R32 / D32
    case 0x1E:                         // FLOAT_D24_S8 (D32F + S8)
        return 1.0f;
    default: return kD16ToD32Units;
    }
}
inline constexpr unsigned kPolyOffsetMaxTargets = 5;  // words 4..6 free up to here

// GX2 polygon offset as the guest set it (front / back offset and scale in
// GX2SetPolygonOffset's units, clamp in depth units).
struct Gx2PolyOffset {
    float front_offset{}, front_scale{}, back_offset{}, back_scale{}, clamp{};
};
// GX2SetPolygonOffset(frontOffset, frontScale, backOffset, backScale, clamp).
constexpr Gx2PolyOffset poly_offset_from_args(float front_offset, float front_scale,
                                              float back_offset, float back_scale,
                                              float clamp) {
    return {front_offset, front_scale, back_offset, back_scale, clamp};
}
// GX2PolygonOffsetReg words (float bits): FRONT_SCALE (x16), FRONT_OFFSET,
// BACK_SCALE (x16), BACK_OFFSET, CLAMP (Cemu GX2InitPolygonOffsetReg).
inline Gx2PolyOffset poly_offset_from_reg(const std::array<uint32_t, 5>& w) {
    return {std::bit_cast<float>(w[1]), std::bit_cast<float>(w[0]) / 16.0f,
            std::bit_cast<float>(w[3]), std::bit_cast<float>(w[2]) / 16.0f,
            std::bit_cast<float>(w[4])};
}

// Host depth bias of a draw (front values, Cemu), nullopt = none.
struct HostDepthBias {
    float constant{}, slope{}, clamp{};
    bool operator==(const HostDepthBias&) const = default;
};
inline std::optional<HostDepthBias> host_depth_bias(bool on, bool front_enable,
                                                    const Gx2PolyOffset& o,
                                                    float units = kD16ToD32Units) {
    if (!on || !front_enable) return std::nullopt;
    const HostDepthBias b{o.front_offset * units, o.front_scale, o.clamp};
    if (b.constant == 0.0f && b.slope == 0.0f) return std::nullopt;
    return b;
}

// Pack into / read from the pipeline key's blend words 4..6.
inline bool pack_depth_bias(std::array<uint32_t, 7>& words, unsigned color_targets,
                            const HostDepthBias& b) {
    if (color_targets > kPolyOffsetMaxTargets) return false;
    words[4] = std::bit_cast<uint32_t>(b.constant);
    words[5] = std::bit_cast<uint32_t>(b.slope);
    words[6] = std::bit_cast<uint32_t>(b.clamp);
    return true;
}
inline std::optional<HostDepthBias> unpack_depth_bias(const std::array<uint32_t, 7>& words,
                                                      unsigned color_targets) {
    if (color_targets > kPolyOffsetMaxTargets || (words[4] == 0 && words[5] == 0)) {
        return std::nullopt;
    }
    return HostDepthBias{std::bit_cast<float>(words[4]), std::bit_cast<float>(words[5]),
                         std::bit_cast<float>(words[6])};
}

}  // namespace nwii::runtime

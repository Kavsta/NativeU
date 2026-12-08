#pragma once

// wwhd5 NWIIU_BLEND_CONSTANT=1 (default off): the CONSTANT_COLOR /
// ONE_MINUS_CONSTANT_COLOR blend factors use the game's blend constant
// (GX2SetBlendConstantColor, and GX2SetBlendConstantColorReg, which was a
// no-op) as the pass blend constants (SDL_SetGPUBlendConstants per draw).
// Before, the renderer never sent them, so those factors read SDL's pass
// default. Wind Waker HD's bloom pyramid adds each level onto the next with
// dst factor CONSTANT_COLOR and per-draw constants (Cemu: 0.523 0.575 0.765 1
// and 1 0.828 0.454 1).

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime {

inline constexpr uint32_t kGx2BlendConstantColorRegSize = 0x10;  // CB_BLEND_RED..ALPHA

inline std::atomic<int>& blend_constant_override() {
    static std::atomic<int> value{-1};
    return value;
}
inline void blend_constant_set_for_test(int value) { blend_constant_override().store(value); }
inline bool blend_constant_enabled() {
    const int o = blend_constant_override().load();
    if (o >= 0) return o != 0;
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_BLEND_CONSTANT");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
// Display-list payload for GX2SetBlendConstantColorReg (the register struct by
// value, like the other *Reg setters); 0 = not recorded by value.
inline uint32_t blend_constant_payload_bytes(bool on, std::string_view name) {
    return on && name == "GX2SetBlendConstantColorReg" ? kGx2BlendConstantColorRegSize : 0u;
}

} // namespace nwii::runtime

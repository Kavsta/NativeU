#pragma once

// nu-pad: analog stick -> four directions, one shared piece of math.
//
// Used for (1) the VPAD stick-emulation hold bits (VPAD_STICK_L/R_EMULATION_*),
// which the console fills from the stick and which titles (Yoshi's Woolly
// World, menus of many titles) read instead of the analog values, and (2) the
// opt-in "stick drives the d-pad" mode for GamePad / Pro Controller / Wii
// Remote (sideways) so a title that only reads the d-pad can be played on a
// stick. Pure: no SDL, no guest memory, no allocation.
//
// Method (the common best practice, Steam Input "8-way overlap" style + Cemu's
// hold threshold, see work/research/nativeu-pad-2026-12-20.md):
//   1. radial test on the PAIR (x, y): engage at `engage_radius`, keep until it
//      falls below `release_radius` (Schmitt trigger on the magnitude);
//   2. direction from the angle, not per axis: each cardinal owns a wedge of
//      `range_deg` centred on its axis. 135 deg = eight 45 deg sectors (a
//      diagonal sets the two adjacent cardinals), 90 deg = four quadrants;
//   3. angular hysteresis: a cardinal engages inside (range/2 - h) and is kept
//      until (range/2 + h), so a stick resting on a sector boundary cannot
//      flicker;
//   4. never "engaged but no direction": if the wedges leave a gap the nearest
//      cardinal (or the previous one) is held.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace nwii::runtime::stick_dpad {

enum Dir : uint8_t { up = 1, down = 2, left = 4, right = 8 };

struct Params {
    float engage_radius = 0.50F;   // stick magnitude to start a direction (Cemu: 0.5)
    float release_radius = 0.30F;  // magnitude below which all directions drop (Cemu hold: 0.1)
    float rotation_deg = 0.0F;     // rotate the cardinal axes (counter-clockwise)
    float range_deg = 135.0F;      // angular width of one cardinal's wedge
    float hysteresis_deg = 6.0F;   // sector boundary hysteresis (half-band)
};

struct State {
    uint8_t mask = 0;
};

namespace detail {
inline float wrap180(float degrees) {
    degrees = std::fmod(degrees + 180.0F, 360.0F);
    if (degrees < 0.0F) degrees += 360.0F;
    return degrees - 180.0F;
}
}  // namespace detail

// y is up-positive (VPAD convention: pushing the stick up gives ly > 0).
// Returns the new mask and stores it in `state`.
inline uint8_t update(State& state, float x, float y, const Params& p = {}) {
    if (!std::isfinite(x) || !std::isfinite(y)) {
        state.mask = 0;
        return 0;
    }
    const float radius = std::hypot(x, y);
    const bool held = state.mask != 0;
    if (radius < (held ? p.release_radius : p.engage_radius) || radius == 0.0F) {
        state.mask = 0;
        return 0;
    }
    constexpr float kRad2Deg = 57.29577951308232F;
    const float theta = std::atan2(y, x) * kRad2Deg - p.rotation_deg;
    struct Axis { Dir dir; float angle; };
    constexpr Axis axes[4] = {{right, 0.0F}, {up, 90.0F}, {left, 180.0F}, {down, -90.0F}};
    const float half = std::clamp(p.range_deg, 1.0F, 360.0F) * 0.5F;
    const float h = std::max(0.0F, p.hysteresis_deg);
    uint8_t mask = 0;
    uint8_t nearest = 0;
    uint8_t kept = 0;
    float nearest_distance = 1.0e9F;
    for (const auto& axis : axes) {
        const float d = std::fabs(detail::wrap180(theta - axis.angle));
        const bool was = (state.mask & axis.dir) != 0;
        if (d < nearest_distance) {
            nearest_distance = d;
            nearest = axis.dir;
        }
        if (d < (was ? half + h : half - h)) mask |= axis.dir;
        if (was && d < half + h) kept |= axis.dir;
    }
    if (mask == 0) mask = kept != 0 ? kept : nearest;  // wedge gap: hold, else nearest
    state.mask = mask;
    return mask;
}

// Which controller types get the stick on the d-pad (NWIIU_STICK_DPAD).
//   unset / "0"        none (the stick-emulation hold bits are always on)
//   "1" / "gamepad"    the GamePad
//   "pro"              the Pro Controller (NWIIU_KPAD_PRO)
//   "remote"           the Wii Remote, held sideways (stick = its d-pad)
//   "all"              every type
// A comma list combines: "gamepad,pro".
struct Modes {
    bool gamepad = false;
    bool pro = false;
    bool remote = false;
    bool any() const { return gamepad || pro || remote; }
};

inline Modes parse_modes(const char* value) {
    Modes modes;
    if (value == nullptr) return modes;
    std::string_view rest(value);
    while (!rest.empty()) {
        const auto comma = rest.find(',');
        const std::string_view token = rest.substr(0, comma);
        if (token == "1" || token == "gamepad") modes.gamepad = true;
        else if (token == "pro") modes.pro = true;
        else if (token == "remote") modes.remote = true;
        else if (token == "all") modes.gamepad = modes.pro = modes.remote = true;
        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
    }
    return modes;
}

// VPADStatus.hold bits. Stick emulation (WUT VPAD_STICK_{L,R}_EMULATION_*).
namespace vpad_emulation {
inline constexpr uint32_t l_up = 0x10000000, l_down = 0x08000000,
                          l_left = 0x40000000, l_right = 0x20000000;
inline constexpr uint32_t r_up = 0x01000000, r_down = 0x00800000,
                          r_left = 0x04000000, r_right = 0x02000000;
}  // namespace vpad_emulation

inline constexpr uint32_t kEmulationMaskL = 0x78000000;
inline constexpr uint32_t kEmulationMaskR = 0x07800000;

inline uint32_t vpad_emulation_bits(uint8_t mask, bool right_stick) {
    namespace e = vpad_emulation;
    uint32_t bits = 0;
    if (mask & up) bits |= right_stick ? e::r_up : e::l_up;
    if (mask & down) bits |= right_stick ? e::r_down : e::l_down;
    if (mask & left) bits |= right_stick ? e::r_left : e::l_left;
    if (mask & right) bits |= right_stick ? e::r_right : e::l_right;
    return bits;
}

// The physical GamePad / Pro d-pad bits (VPAD_BUTTON_UP.. 0x200/0x100/0x800/0x400).
inline uint32_t vpad_dpad_bits(uint8_t mask) {
    uint32_t bits = 0;
    if (mask & up) bits |= 0x00200;
    if (mask & down) bits |= 0x00100;
    if (mask & left) bits |= 0x00800;
    if (mask & right) bits |= 0x00400;
    return bits;
}

// WPAD / KPAD core button bits of a Wii Remote (WPAD_BUTTON_*).
namespace wpad_core {
inline constexpr uint32_t left = 0x0001, right = 0x0002, down = 0x0004, up = 0x0008,
                          plus = 0x0010, two = 0x0100, one = 0x0200, b = 0x0400,
                          a = 0x0800, minus = 0x1000, home = 0x8000;
}

// Remote held sideways, buttons 1/2 to the right (the usual NES-style grip):
// the physical top of the d-pad points to the player's left, so the player's
// up is the d-pad RIGHT bit, down = LEFT, left = UP, right = DOWN.
inline uint32_t wpad_sideways_bits(uint8_t mask) {
    uint32_t bits = 0;
    if (mask & up) bits |= wpad_core::right;
    if (mask & down) bits |= wpad_core::left;
    if (mask & left) bits |= wpad_core::up;
    if (mask & right) bits |= wpad_core::down;
    return bits;
}

// Both sticks of one pad plus the per-pad hysteresis state; one instance per
// guest-visible controller so each type keeps its own sector memory.
struct Pair {
    State left_stick;
    State right_stick;
    State dpad;  // the opt-in d-pad mirror of the left stick (own hysteresis)
};

}  // namespace nwii::runtime::stick_dpad

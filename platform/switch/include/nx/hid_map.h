// nxm3: libnx HID pad state -> the SDL gamepad state NativeU's input layer reads (runtime/sdl_controller.h).
// Pure logic with no libnx or SDL include, so it is unit-tested on the Mac (tests/nx_hid_map_test.cpp); the
// bit values are libnx's HidNpadButton_* and are static_assert-ed against libnx in src/sdl_nx/nx_sdl_core.cpp.
//
// Face buttons keep their physical place: Switch A/B/X/Y (right/down/up/left) -> SDL EAST/SOUTH/NORTH/WEST,
// which sdl_controller.h turns into Wii U A/B/X/Y (same places on the GamePad). ZL/ZR become full-scale trigger
// axes (the controller treats >= 16384 as pressed). HID stick y is up-positive, SDL's is down-positive.
// Covers handheld, Pro Controller and a Joy-Con pair: libnx's padUpdate merges them into one state.
#pragma once

#include <cstdint>

namespace nwii::nx {

namespace hid_bit {
inline constexpr uint64_t A = 1ull << 0, B = 1ull << 1, X = 1ull << 2, Y = 1ull << 3;
inline constexpr uint64_t StickL = 1ull << 4, StickR = 1ull << 5, L = 1ull << 6, R = 1ull << 7;
inline constexpr uint64_t ZL = 1ull << 8, ZR = 1ull << 9, Plus = 1ull << 10, Minus = 1ull << 11;
inline constexpr uint64_t Left = 1ull << 12, Up = 1ull << 13, Right = 1ull << 14, Down = 1ull << 15;
}  // namespace hid_bit

// Mirrors SDL_GamepadButton / SDL_GamepadAxis by name (the shim converts; values are not SDL's).
enum class PadButton : int {
    South, East, West, North, Back, Guide, Start, LeftStick, RightStick, LeftShoulder, RightShoulder,
    DpadUp, DpadDown, DpadLeft, DpadRight, Count
};
enum class PadAxis : int { LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger, Count };

struct HidPad {
    uint64_t buttons{};          // HidNpadButton_* bits held
    int32_t lx{}, ly{}, rx{}, ry{};  // -32767..32767, y up-positive
};

struct SdlPadState {
    uint32_t buttons{};          // bit (1 << PadButton)
    int16_t axes[static_cast<int>(PadAxis::Count)]{};
    bool pressed(PadButton b) const { return (buttons >> static_cast<int>(b)) & 1u; }
};

inline int16_t hid_axis_to_sdl(int32_t v, bool invert) {
    if (v > 32767) v = 32767;
    if (v < -32767) v = -32767;
    return static_cast<int16_t>(invert ? -v : v);
}

inline SdlPadState map_hid_to_sdl(const HidPad& in) {
    static constexpr struct {
        uint64_t hid;
        PadButton sdl;
    } table[] = {
        {hid_bit::A, PadButton::East},          {hid_bit::B, PadButton::South},
        {hid_bit::X, PadButton::North},         {hid_bit::Y, PadButton::West},
        {hid_bit::StickL, PadButton::LeftStick}, {hid_bit::StickR, PadButton::RightStick},
        {hid_bit::L, PadButton::LeftShoulder},  {hid_bit::R, PadButton::RightShoulder},
        {hid_bit::Plus, PadButton::Start},      {hid_bit::Minus, PadButton::Back},
        {hid_bit::Up, PadButton::DpadUp},       {hid_bit::Down, PadButton::DpadDown},
        {hid_bit::Left, PadButton::DpadLeft},   {hid_bit::Right, PadButton::DpadRight},
    };
    SdlPadState out;
    for (const auto& e : table) {
        if (in.buttons & e.hid) out.buttons |= 1u << static_cast<int>(e.sdl);
    }
    out.axes[static_cast<int>(PadAxis::LeftX)] = hid_axis_to_sdl(in.lx, false);
    out.axes[static_cast<int>(PadAxis::LeftY)] = hid_axis_to_sdl(in.ly, true);
    out.axes[static_cast<int>(PadAxis::RightX)] = hid_axis_to_sdl(in.rx, false);
    out.axes[static_cast<int>(PadAxis::RightY)] = hid_axis_to_sdl(in.ry, true);
    out.axes[static_cast<int>(PadAxis::LeftTrigger)] = (in.buttons & hid_bit::ZL) ? 32767 : 0;
    out.axes[static_cast<int>(PadAxis::RightTrigger)] = (in.buttons & hid_bit::ZR) ? 32767 : 0;
    return out;
}

// nxslow: SDL's gamepad string names for the shim's SDL_GetGamepadButtonFromString / ...AxisFromString (the input
// bindings resolve their default table "start", "dpup", "+lefttrigger", "-leftx" ... through them). Before this the
// shim returned INVALID for every name, so on the Switch only A/B/X/Y (bound by face name) reached the game:
// no d-pad, Plus/Minus, L/R, ZL/ZR, stick clicks or sticks. Index = PadButton / PadAxis; -1 = unknown.
inline constexpr const char* kPadButtonNames[] = {"a", "b", "x", "y", "back", "guide", "start", "leftstick",
                                                  "rightstick", "leftshoulder", "rightshoulder", "dpup", "dpdown",
                                                  "dpleft", "dpright"};
inline constexpr const char* kPadAxisNames[] = {"leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger"};
static_assert(sizeof(kPadButtonNames) / sizeof(kPadButtonNames[0]) == static_cast<int>(PadButton::Count));
static_assert(sizeof(kPadAxisNames) / sizeof(kPadAxisNames[0]) == static_cast<int>(PadAxis::Count));

inline bool pad_name_eq(const char* a, const char* b) {
    if (a == nullptr || b == nullptr) return false;
    for (; *a != '\0' && *b != '\0'; ++a, ++b) {
        const char ca = (*a >= 'A' && *a <= 'Z') ? char(*a - 'A' + 'a') : *a;
        if (ca != *b) return false;
    }
    return *a == *b;
}
inline int pad_button_from_name(const char* name) {
    for (int i = 0; i < static_cast<int>(PadButton::Count); ++i) {
        if (pad_name_eq(name, kPadButtonNames[i])) return i;
    }
    return -1;
}
inline int pad_axis_from_name(const char* name) {
    for (int i = 0; i < static_cast<int>(PadAxis::Count); ++i) {
        if (pad_name_eq(name, kPadAxisNames[i])) return i;
    }
    return -1;
}

// nxslow: pad activity for the hardware logs (first real input, button changes per window). Pure, unit tested.
struct PadActivity {
    uint64_t samples{0}, changes{0};  // samples seen; samples whose button set differs from the previous one
    uint64_t last_buttons{0};
    bool seen_input{false};           // a button or a stick past the dead zone was seen at least once
    // Feeds one sample; true exactly once: on the first sample with input.
    bool step(const HidPad& p, int32_t dead_zone = 8000) {
        ++samples;
        const uint64_t b = p.buttons & 0xFFFFull;  // the 16 buttons hid_map uses (stick-direction bits ignored)
        if (samples > 1 && b != last_buttons) ++changes;
        last_buttons = b;
        const auto past = [dead_zone](int32_t v) { return v > dead_zone || v < -dead_zone; };
        const bool input = b != 0 || past(p.lx) || past(p.ly) || past(p.rx) || past(p.ry);
        if (input && !seen_input) {
            seen_input = true;
            return true;
        }
        return false;
    }
};

}  // namespace nwii::nx

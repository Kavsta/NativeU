// nxm3: HID -> SDL gamepad mapping (nx/hid_map.h) on synthetic pad states: handheld/Pro/Joy-Con pair all arrive
// as one merged HidPad, so the cases are per button, stick direction and the trigger threshold.
#include "nx/hid_map.h"

#include <cstdio>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

using namespace nwii::nx;

int main() {
    // idle
    {
        const SdlPadState s = map_hid_to_sdl({});
        CHECK(s.buttons == 0);
        for (int16_t a : s.axes) CHECK(a == 0);
    }
    // Switch A -> east (Wii U A place), B -> south, X -> north, Y -> west; nothing else set
    {
        struct { uint64_t hid; PadButton sdl; } cases[] = {
            {hid_bit::A, PadButton::East}, {hid_bit::B, PadButton::South}, {hid_bit::X, PadButton::North},
            {hid_bit::Y, PadButton::West}, {hid_bit::Plus, PadButton::Start}, {hid_bit::Minus, PadButton::Back},
            {hid_bit::L, PadButton::LeftShoulder}, {hid_bit::R, PadButton::RightShoulder},
            {hid_bit::StickL, PadButton::LeftStick}, {hid_bit::StickR, PadButton::RightStick},
            {hid_bit::Up, PadButton::DpadUp}, {hid_bit::Down, PadButton::DpadDown},
            {hid_bit::Left, PadButton::DpadLeft}, {hid_bit::Right, PadButton::DpadRight},
        };
        for (const auto& c : cases) {
            HidPad p;
            p.buttons = c.hid;
            const SdlPadState s = map_hid_to_sdl(p);
            CHECK(s.buttons == (1u << static_cast<int>(c.sdl)));
        }
    }
    // chord + unrelated high HID bits (pseudo stick buttons, SL/SR) are ignored
    {
        HidPad p;
        p.buttons = hid_bit::A | hid_bit::Right | (1ull << 17) | (1ull << 24) | (1ull << 27);
        const SdlPadState s = map_hid_to_sdl(p);
        CHECK(s.pressed(PadButton::East) && s.pressed(PadButton::DpadRight));
        CHECK(s.buttons == ((1u << static_cast<int>(PadButton::East)) | (1u << static_cast<int>(PadButton::DpadRight))));
    }
    // triggers: ZL/ZR are digital on Switch -> full-scale axes (>= 16384 = pressed in sdl_controller.h)
    {
        HidPad p;
        p.buttons = hid_bit::ZL;
        SdlPadState s = map_hid_to_sdl(p);
        CHECK(s.axes[static_cast<int>(PadAxis::LeftTrigger)] == 32767);
        CHECK(s.axes[static_cast<int>(PadAxis::RightTrigger)] == 0);
        CHECK(s.buttons == 0);
        p.buttons = hid_bit::ZR;
        s = map_hid_to_sdl(p);
        CHECK(s.axes[static_cast<int>(PadAxis::RightTrigger)] == 32767);
        CHECK(s.axes[static_cast<int>(PadAxis::LeftTrigger)] == 0);
    }
    // sticks: x as is, y inverted (HID up-positive -> SDL down-positive), clamped
    {
        HidPad p;
        p.lx = 32767; p.ly = 32767; p.rx = -32767; p.ry = -20000;
        SdlPadState s = map_hid_to_sdl(p);
        CHECK(s.axes[static_cast<int>(PadAxis::LeftX)] == 32767);
        CHECK(s.axes[static_cast<int>(PadAxis::LeftY)] == -32767);
        CHECK(s.axes[static_cast<int>(PadAxis::RightX)] == -32767);
        CHECK(s.axes[static_cast<int>(PadAxis::RightY)] == 20000);
        p.lx = 99999; p.ly = -99999;  // out-of-range garbage must not wrap int16
        s = map_hid_to_sdl(p);
        CHECK(s.axes[static_cast<int>(PadAxis::LeftX)] == 32767);
        CHECK(s.axes[static_cast<int>(PadAxis::LeftY)] == 32767);
    }
    // nxslow: the binding names the input layer resolves through the shim (before: all INVALID on the Switch)
    {
        const char* buttons[] = {"start", "back", "dpup", "dpdown", "dpleft", "dpright", "leftshoulder",
                                 "rightshoulder", "leftstick", "rightstick", "guide"};
        for (const char* n : buttons) CHECK(pad_button_from_name(n) >= 0);
        CHECK(pad_button_from_name("start") == int(PadButton::Start));
        CHECK(pad_button_from_name("DPUP") == int(PadButton::DpadUp));
        CHECK(pad_button_from_name("a") == int(PadButton::South));
        CHECK(pad_button_from_name("bogus") == -1);
        CHECK(pad_button_from_name(nullptr) == -1);
        CHECK(pad_button_from_name("star") == -1);
        CHECK(pad_axis_from_name("lefttrigger") == int(PadAxis::LeftTrigger));
        CHECK(pad_axis_from_name("righty") == int(PadAxis::RightY));
        CHECK(pad_axis_from_name("leftx") == int(PadAxis::LeftX));
        CHECK(pad_axis_from_name("left") == -1);
        for (int i = 0; i < int(PadButton::Count); ++i) CHECK(pad_button_from_name(kPadButtonNames[i]) == i);
        for (int i = 0; i < int(PadAxis::Count); ++i) CHECK(pad_axis_from_name(kPadAxisNames[i]) == i);
    }
    // nxslow: pad activity (first input fires once; button changes counted; small stick noise ignored)
    {
        PadActivity a;
        HidPad idle;
        CHECK(!a.step(idle));
        HidPad drift; drift.lx = 3000;
        CHECK(!a.step(drift));
        HidPad press; press.buttons = hid_bit::A;
        CHECK(a.step(press));
        CHECK(!a.step(press));
        CHECK(!a.step(idle));
        CHECK(a.changes == 2);
        HidPad stick; stick.ly = -20000;
        PadActivity b;
        CHECK(b.step(stick));
        CHECK(b.changes == 0 && b.samples == 1);
        HidPad high; high.buttons = 1ull << 20;  // stick-direction bits: no button change, no input
        PadActivity c;
        CHECK(!c.step(high));
    }
    if (g_failures == 0) std::printf("nx_hid_map_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}

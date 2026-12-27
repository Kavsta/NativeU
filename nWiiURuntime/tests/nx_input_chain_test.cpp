// nxinput: the Switch input chain on the host, synthetic pads only.
//  A. NWIIU_NX_FAKE_HID parser + timing (nx/fake_hid.h).
//  B. (SDL, dummy video) every Switch HID button -> nx/hid_map.h (the shim's mapping) -> an SDL virtual gamepad ->
//     SdlInputControls (default bindings, pad thread) -> fast latch -> VPADRead hold word = the expected Wii U
//     GamePad bit, with no pad script; pad_read_stats counts what the game received. Same code as the NRO except the
//     SDL backend (libnx shim there, a virtual pad here). Skipped (77) without SDL gamepad support, skipped when a
//     physical pad is connected.
#undef NDEBUG
#include "nx/fake_hid.h"
#include "nx/hid_map.h"
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/pad_read_stats.h"
#include "runtime/sdl_input_controls.h"
#include "test_support.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

using namespace nwii::runtime;
namespace nx = nwii::nx;

namespace {
constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kVpadRead = 0xC000102C;

struct Guest {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> cafe;
    std::unique_ptr<Executor> executor;
    Guest() {
        image.memory.map(kData, 0x200, {true, true, false});
        image.memory.map(kReturn, 4, {true, false, true}, {reinterpret_cast<const uint8_t*>("\x48\0\0\0"), 4});
        image.imports.emplace(kVpadRead, ImportTarget{"vpad", "VPADRead"});
        cafe = std::make_unique<CafeRuntime>(image);
        executor = std::make_unique<Executor>(image);
        cafe->register_imports(*executor);
    }
    uint32_t hold() {
        CPUContext cpu;
        cpu.pc = kVpadRead;
        cpu.lr = kReturn;
        cpu.gpr[3] = 0;
        cpu.gpr[4] = kData;
        cpu.gpr[5] = 1;
        test::require(executor->run(cpu, 1).category == StopCategory::instruction_budget, "VPADRead runs");
        return image.memory.read32(kData, 0);
    }
};

void fake_hid_case() {
    nx::FakeHid f;
    test::require(f.parse("A:1000:500:100") == 1 && f.rejected == 0, "one press parsed");
    test::require(f.buttons_at(0) == 0 && f.buttons_at(999) == 0, "nothing before start");
    test::require(f.buttons_at(1000) == nx::hid_bit::A && f.buttons_at(1099) == nx::hid_bit::A, "held 100 ms");
    test::require(f.buttons_at(1100) == 0 && f.buttons_at(1499) == 0, "released until the next period");
    test::require(f.buttons_at(1500) == nx::hid_bit::A, "repeats every 500 ms");
    test::require(f.parse("plus:0:0:200,Up:50:400:50") == 2, "two presses, case-insensitive");
    test::require(f.buttons_at(60) == (nx::hid_bit::Plus | nx::hid_bit::Up), "chord when both hold");
    test::require(f.buttons_at(250) == 0 && f.buttons_at(5000) == 0, "period 0 = once");
    test::require(f.parse("Q:0:10:5,A:0:10,A:0:10:10,A:x:1:1,ZR:0:100:10") == 1 && f.rejected == 4,
                  "bad name / missing field / hold >= period / non-number rejected");
    test::require(f.buttons_at(5) == nx::hid_bit::ZR, "the good entry survives");
    test::require(f.parse("") == 0 && f.parse(nullptr) == 0, "empty value");
    // route segments: the second segment starts on the first matching file open after the first started
    nx::FakeHidRoute r;
    test::require(r.parse("A:0:1000:100;@WORLDMAP_000|UP:500:0:200;@drawenv/map0|RIGHT:0:0:1000") == 3 && r.segs == 3 &&
                      r.rejected == 0, "three segments");
    test::require(r.buttons_at(10000) == nx::hid_bit::A, "segment 0 from the first poll");
    test::require(!r.on_file("vol/content/data/drawenv/map008.txt", 10100), "segment 2 cannot skip segment 1");
    test::require(r.on_file("vol/content/data/drawenv/WORLDMAP_000.txt", 10200) && r.active == 1, "map marker");
    test::require(r.buttons_at(10200) == 0 && r.buttons_at(10700) == nx::hid_bit::Up &&
                      r.buttons_at(10900) == 0, "segment 1 clock restarts at the marker");
    test::require(!r.on_file("vol/content/data/drawenv/WORLDMAP_000.txt", 11000), "a marker fires once");
    test::require(r.on_file("vol/content/data/drawenv/map008_sample_000.txt", 12000) && r.active == 2, "level marker");
    test::require(r.buttons_at(12500) == nx::hid_bit::Right, "segment 2");
    test::require(r.parse("A:0:10:5;nomarker|B:0:10:5") == 1 && r.rejected == 1, "segment without @ rejected");
    test::require(r.parse("swap:A:200:60:4") == 1 && r.swap_clock && r.buttons_at(0) == 0 && r.buttons_at(203) == nx::hid_bit::A &&
                      r.buttons_at(204) == 0, "swap clock prefix");
    test::require(r.parse("A:0:60:4") == 1 && !r.swap_clock, "ms clock by default");
    std::puts("fake hid case ok");
}

// The shim's SDL button / axis order (nx_sdl_core.cpp kButtonOrder / kAxisOrder).
constexpr SDL_GamepadButton kButtonOrder[] = {
    SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
    SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_GUIDE, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK,
    SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
    SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
    SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
constexpr SDL_GamepadAxis kAxisOrder[] = {SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX,
                                          SDL_GAMEPAD_AXIS_RIGHTY, SDL_GAMEPAD_AXIS_LEFT_TRIGGER,
                                          SDL_GAMEPAD_AXIS_RIGHT_TRIGGER};

void push(SDL_Joystick* js, const nx::HidPad& hid) {
    const nx::SdlPadState s = nx::map_hid_to_sdl(hid);
    for (int i = 0; i < int(nx::PadButton::Count); ++i) SDL_SetJoystickVirtualButton(js, kButtonOrder[i], s.pressed(nx::PadButton(i)));
    for (int i = 0; i < int(nx::PadAxis::Count); ++i) SDL_SetJoystickVirtualAxis(js, kAxisOrder[i], s.axes[i]);
}

int sdl_case() {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        std::printf("skip: SDL gamepad unavailable: %s\n", SDL_GetError());
        return 77;
    }
    int devices = 0;
    SDL_free(SDL_GetGamepads(&devices));
    if (devices != 0) {
        std::printf("sdl case skipped: a physical gamepad is connected\n");
        SDL_Quit();
        return 0;
    }
    unsetenv("NWIIU_PAD_SCRIPT");
    unsetenv("NWIIU_PAD_SCRIPT_ONLY");
    setenv("NWIIU_INPUT_CONFIG", "/nonexistent/nwiiu-nx-input-controls.ini", 1);
    setenv("NWIIU_PAD_THREAD", "4000", 1);  // the Switch env value
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.name = "nxinput chain pad";
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    test::require(id != 0, "virtual pad attached");
    SDL_Joystick* js = SDL_OpenJoystick(id);
    test::require(js != nullptr, "virtual pad opened");

    SdlInputControls controls;
    controls.initialize();
    test::require(controls.fast_latch() != nullptr, "pad thread started");
    Guest g;
    g.cafe->set_fast_pad(controls.fast_latch());
    const auto wait_hold = [&](uint32_t want) {
        const auto t0 = std::chrono::steady_clock::now();
        uint32_t h = 0;
        while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(500)) {
            h = g.hold();
            if (h == want) return h;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return h;
    };
    const struct { uint64_t hid; uint32_t vpad; const char* name; } cases[] = {
        {nx::hid_bit::A, vpad_button::a, "A"},           {nx::hid_bit::B, vpad_button::b, "B"},
        {nx::hid_bit::X, vpad_button::x, "X"},           {nx::hid_bit::Y, vpad_button::y, "Y"},
        {nx::hid_bit::L, vpad_button::l, "L"},           {nx::hid_bit::R, vpad_button::r, "R"},
        {nx::hid_bit::ZL, vpad_button::zl, "ZL"},        {nx::hid_bit::ZR, vpad_button::zr, "ZR"},
        {nx::hid_bit::Plus, vpad_button::plus, "PLUS"},  {nx::hid_bit::Minus, vpad_button::minus, "MINUS"},
        {nx::hid_bit::Up, vpad_button::up, "UP"},        {nx::hid_bit::Down, vpad_button::down, "DOWN"},
        {nx::hid_bit::Left, vpad_button::left, "LEFT"},  {nx::hid_bit::Right, vpad_button::right, "RIGHT"},
        {nx::hid_bit::StickL, vpad_button::stick_l, "LSTICK"},
        {nx::hid_bit::StickR, vpad_button::stick_r, "RSTICK"},
    };
    auto& gc = pad_stats::counters();
    const uint64_t presses0 = gc.vpad_trigger.load();
    for (const auto& c : cases) {
        nx::HidPad hid;
        hid.buttons = c.hid;
        push(js, hid);
        const uint32_t h = wait_hold(c.vpad);
        if (h != c.vpad) std::fprintf(stderr, "HID %s: hold %08X want %08X\n", c.name, h, c.vpad);
        test::require(h == c.vpad, "Switch button reaches VPADRead as the Wii U GamePad button");
        push(js, {});
        test::require(wait_hold(0) == 0, "release reaches VPADRead");
    }
    test::require(gc.vpad_trigger.load() - presses0 == std::size(cases), "one game-side press per button");
    test::require((gc.vpad_held_or.load() & vpad_button::a) != 0, "held_or saw A");

    // A fake-HID schedule driven through the same chain: A every 60 ms, held 20 ms -> several game-side presses.
    nx::FakeHid f;
    test::require(f.parse("A:0:60:20") == 1, "schedule parsed");
    const uint64_t p0 = gc.vpad_trigger.load();
    const auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        const auto ms = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
        if (ms > 600) break;
        nx::HidPad hid;
        hid.buttons = f.buttons_at(ms);
        push(js, hid);
        g.hold();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const uint64_t got = gc.vpad_trigger.load() - p0;
    std::fprintf(stderr, "NX-INPUT chain: fake A schedule 600 ms -> %llu game-side presses\n", (unsigned long long)got);
    test::require(got >= 7 && got <= 11, "about one press per 60 ms period");

    push(js, {});
    SDL_CloseJoystick(js);
    SDL_DetachVirtualJoystick(id);
    controls.shutdown();
    g.cafe->set_fast_pad(nullptr);
    SDL_Quit();
    std::puts("sdl chain case ok");
    return 0;
}
}  // namespace

int main() {
    fake_hid_case();
    const int rc = sdl_case();
    if (rc == 0) std::puts("nx_input_chain_test: PASS");
    return rc;
}

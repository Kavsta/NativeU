// nu-pad end to end, synthetic pads only:
//  A. VPADRead hold word for a swept stick: VPAD_STICK_L/R_EMULATION_* bits from the
//     host sample (radial engage / release, 8-way, no flicker), NWIIU_STICK_DPAD=gamepad
//     adds the d-pad bits, the analog stick floats are untouched, a pad-script stick
//     (LS:x:y) also drives the bits, the fast pad latch merges at read time.
//  B. (SDL, dummy video) an SDL virtual gamepad -> SdlInputControls pad thread -> latch ->
//     VPADRead, with the main thread never pumping: change -> guest-visible latency.
// B is skipped (exit 77) when SDL has no gamepad support; skipped when a physical pad is
// connected (never drive a real pad).
#undef NDEBUG
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/sdl_input_controls.h"
#include "runtime/stick_dpad.h"
#include "test_support.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace nwii::runtime;
namespace sd = nwii::runtime::stick_dpad;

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
    // One VPADRead: hold word and left stick as the guest sees them.
    struct Sample { uint32_t hold; float lx, ly; };
    Sample read() {
        CPUContext cpu;
        cpu.pc = kVpadRead;
        cpu.lr = kReturn;
        cpu.gpr[3] = 0;
        cpu.gpr[4] = kData;
        cpu.gpr[5] = 1;
        test::require(executor->run(cpu, 1).category == StopCategory::instruction_budget, "VPADRead runs");
        const auto f = [&](uint32_t off) {
            const uint32_t bits = image.memory.read32(kData + off, 0);
            float v;
            std::memcpy(&v, &bits, 4);
            return v;
        };
        return {image.memory.read32(kData, 0), f(0x0C), f(0x10)};
    }
};

constexpr uint32_t kL = sd::kEmulationMaskL;
constexpr uint32_t kDpad = 0x0F00;

void stick_bits_case() {
    constexpr float kPi = 3.14159265F;
    Guest g;
    const auto push = [&](float deg, float r) {
        VpadInput in;
        in.sticks = {r * std::cos(deg * kPi / 180), r * std::sin(deg * kPi / 180), 0.F, 0.F};
        g.cafe->set_vpad_input(in);
        return g.read();
    };
    auto s = push(0, 0);
    test::require((s.hold & (kL | sd::kEmulationMaskR)) == 0, "neutral stick: no emulation bits");
    s = push(0, 1);
    test::require((s.hold & kL) == sd::vpad_emulation::l_right, "stick right -> VPAD_STICK_L_EMULATION_RIGHT only");
    test::require(std::abs(s.lx - 1.0F) < 1e-5F, "analog stick float unchanged");
    test::require((s.hold & kDpad) == 0, "d-pad bits not set by default");
    s = push(90, 1);
    test::require((s.hold & kL) == sd::vpad_emulation::l_up, "stick up -> EMULATION_UP");
    s = push(180, 1);
    test::require((s.hold & kL) == sd::vpad_emulation::l_left, "stick left -> EMULATION_LEFT");
    s = push(-90, 1);
    test::require((s.hold & kL) == sd::vpad_emulation::l_down, "stick down -> EMULATION_DOWN");
    s = push(45, 1);
    test::require((s.hold & kL) == (sd::vpad_emulation::l_up | sd::vpad_emulation::l_right), "diagonal -> two bits");
    // Hysteresis through the runtime: engaged at 0.6, stays at 0.4, drops at 0.2.
    push(0, 0.6F);
    s = push(0, 0.4F);
    test::require((s.hold & kL) == sd::vpad_emulation::l_right, "held between release and engage radius");
    s = push(0, 0.2F);
    test::require((s.hold & kL) == 0, "released below the release radius");
    // No flicker for a stick jittering on the 22.5 deg boundary.
    push(0, 1);
    uint32_t last = g.read().hold & kL;
    int flips = 0;
    for (int i = 0; i < 200; ++i) {
        const uint32_t now = push(22.5F + ((i & 1) ? 2.F : -2.F), 1).hold & kL;
        flips += now != last;
        last = now;
    }
    test::require(flips == 0, "no flicker at a sector boundary through VPADRead");
    // Right stick uses the R bits.
    VpadInput in;
    in.sticks = {0.F, 0.F, -1.F, 0.F};
    g.cafe->set_vpad_input(in);
    s = g.read();
    test::require((s.hold & sd::kEmulationMaskR) == sd::vpad_emulation::r_left, "right stick left -> R_EMULATION_LEFT");
    test::require((s.hold & kL) == 0, "left bits clear");
    // Buttons survive next to the emulation bits.
    in = {};
    in.buttons = vpad_button::a;
    in.sticks = {0.F, 1.F, 0.F, 0.F};
    g.cafe->set_vpad_input(in);
    s = g.read();
    test::require((s.hold & vpad_button::a) && (s.hold & kL) == sd::vpad_emulation::l_up, "A + stick up together");

    // Opt-in d-pad (NWIIU_STICK_DPAD=gamepad).
    Guest d;
    d.cafe->set_stick_dpad_modes(sd::parse_modes("gamepad"));
    in = {};
    in.sticks = {-1.F, 1.F, 0.F, 0.F};
    d.cafe->set_vpad_input(in);
    s = d.read();
    test::require((s.hold & kDpad) == (vpad_button::left | vpad_button::up), "stick up-left drives d-pad LEFT + UP");
    test::require((s.hold & kL) == (sd::vpad_emulation::l_left | sd::vpad_emulation::l_up), "emulation bits too");
    in.sticks = {0.F, 0.F, 0.F, 0.F};
    d.cafe->set_vpad_input(in);
    s = d.read();
    test::require((s.hold & (kDpad | kL)) == 0, "released: both clear");

    // Fast pad latch merged at read time (no set_vpad_input call at all).
    Guest f;
    SeqLatch<VpadInput> latch;
    f.cafe->set_fast_pad(&latch);
    VpadInput pad;
    pad.buttons = vpad_button::b;
    pad.sticks = {0.F, -1.F, 0.F, 0.F};
    latch.publish(pad);
    s = f.read();
    test::require((s.hold & vpad_button::b) && (s.hold & kL) == sd::vpad_emulation::l_down,
                  "fast pad reaches VPADRead without a main-thread publish");
    in = {};
    in.buttons = vpad_button::a;  // keyboard A from the main thread
    f.cafe->set_vpad_input(in);
    s = f.read();
    test::require((s.hold & (vpad_button::a | vpad_button::b)) == (vpad_button::a | vpad_button::b),
                  "main sample and fast pad buttons are ORed");
    f.cafe->set_fast_pad(nullptr);
    s = f.read();
    test::require((s.hold & vpad_button::b) == 0, "fast pad off: main sample only");
    std::puts("stick bits case ok");
}

SDL_JoystickID attach(const char* name) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.name = name;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    return SDL_AttachVirtualJoystick(&desc);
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
    setenv("NWIIU_INPUT_CONFIG", "/nonexistent/nwiiu-pad-e2e-controls.ini", 1);
    setenv("NWIIU_PAD_THREAD", "1000", 1);
    const SDL_JoystickID id = attach("nu-pad e2e pad");
    test::require(id != 0, "virtual pad attached");
    SDL_Joystick* js = SDL_OpenJoystick(id);
    test::require(js != nullptr, "virtual pad opened");

    SdlInputControls controls;
    controls.initialize();
    test::require(controls.fast_latch() != nullptr, "pad thread started");
    Guest g;
    g.cafe->set_fast_pad(controls.fast_latch());

    // The main thread NEVER pumps or reads from here on: only the pad thread moves the state.
    const auto wait_for = [&](auto&& pred, int ms) {
        const auto t0 = std::chrono::steady_clock::now();
        for (;;) {
            if (pred(g.read())) {
                return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            }
            if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(ms)) return -1.0;
            std::this_thread::yield();
        }
    };
    std::vector<double> lat;
    for (int i = 0; i < 60; ++i) {
        const bool right = (i % 2) == 0;
        SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTX, right ? 32767 : 0);
        SDL_SetJoystickVirtualButton(js, SDL_GAMEPAD_BUTTON_SOUTH, right);
        const double ms = wait_for([&](const Guest::Sample& s) {
            const bool bits = (s.hold & kL) == sd::vpad_emulation::l_right;
            const bool b = (s.hold & vpad_button::b) != 0;
            return right ? (bits && b) : (!bits && !b);
        }, 500);
        test::require(ms >= 0.0, "virtual pad change reaches VPADRead with no main-thread pump");
        lat.push_back(ms);
        SDL_DelayNS(3000000);
    }
    std::sort(lat.begin(), lat.end());
    std::fprintf(stderr, "PAD-FAST e2e: SDL virtual pad -> VPADRead hold, main thread idle: p50 %.2f ms p95 %.2f ms max %.2f ms "
                 "(polls %llu, max gap %llu us)\n",
                 lat[lat.size() / 2], lat[lat.size() * 95 / 100], lat.back(),
                 (unsigned long long)controls.poller().polls(), (unsigned long long)controls.poller().max_gap_us());
    test::require(lat[lat.size() / 2] < 20.0, "median change->guest latency is a few ms, not a frame");

    // Diagonal through the whole chain: stick up-left.
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTX, -32768);
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTY, -32768);
    test::require(wait_for([](const Guest::Sample& s) {
                      return (s.hold & kL) == (sd::vpad_emulation::l_left | sd::vpad_emulation::l_up);
                  }, 500) >= 0.0, "SDL stick up-left -> LEFT + UP emulation bits");
    // Menu input editing mutes the pad thread too (the main-thread path always did).
    controls.set_editing_for_test(true);
    test::require(wait_for([](const Guest::Sample& s) { return (s.hold & kL) == 0; }, 500) >= 0.0,
                  "editing input: the pad thread stops feeding the guest");
    controls.set_editing_for_test(false);
    test::require(wait_for([](const Guest::Sample& s) {
                      return (s.hold & kL) == (sd::vpad_emulation::l_left | sd::vpad_emulation::l_up);
                  }, 500) >= 0.0, "editing done: the pad feeds the guest again");
    // Unplug -> neutral.
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTX, 0);
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTY, 0);
    SDL_CloseJoystick(js);
    SDL_DetachVirtualJoystick(id);
    controls.shutdown();
    g.cafe->set_fast_pad(nullptr);
    SDL_Quit();
    std::puts("sdl pad thread case ok");
    return 0;
}
}  // namespace

int main() {
    stick_bits_case();
    return sdl_case();
}

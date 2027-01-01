// pm33: end-to-end input tests for the upstream SDL input paths (cdbad00 SdlGamePadDisplay,
// 4407dbf 16:9 presentation, c659634 SdlController), synthetic events only, no device and no game:
//  1. GamePad touch: window pointer events -> SdlGamePadDisplay -> CafeRuntime touch queue ->
//     the VPADRead import, for the corner inset of a 16:9 and a letterboxed 16:10 window
//     (inside / outside / drag clamped at the edge / motion without a press / hidden layout /
//     focus loss and clear_touch_area cancelling a drag).
//  2. SdlController: an SDL virtual gamepad updated at 1 kHz (every step read back, a button and
//     a stick changed in the same step seen together), unplug -> neutral, a new pad is picked up.
// Skips (77) when SDL has no dummy video driver; the controller part is skipped when a physical
// gamepad is connected (never drive or alter a real pad).
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/sdl_controller.h"
#include "runtime/sdl_gamepad_display.h"
#include "runtime/sdl_present_geometry.h"
#include "test_support.h"

#include <SDL3/SDL.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <tuple>
#include <utility>

using namespace nwii::runtime;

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
    struct Sample { uint16_t x, y; bool down; };
    Sample read() {
        CPUContext cpu;
        cpu.pc = kVpadRead;
        cpu.lr = kReturn;
        cpu.gpr[3] = 0;
        cpu.gpr[4] = kData;
        cpu.gpr[5] = 1;
        test::require(executor->run(cpu, 1).category == StopCategory::instruction_budget, "VPADRead runs");
        return {image.memory.read16(kData + 0x52, 0), image.memory.read16(kData + 0x54, 0),
                image.memory.read16(kData + 0x56, 0) == 1};
    }
};

SDL_Event button(SDL_Window* w, bool down, float x, float y, Uint8 which = SDL_BUTTON_LEFT) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = SDL_GetWindowID(w);
    e.button.button = which;
    e.button.down = down;
    e.button.x = x;
    e.button.y = y;
    return e;
}
SDL_Event motion(SDL_Window* w, float x, float y) {
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.windowID = SDL_GetWindowID(w);
    e.motion.x = x;
    e.motion.y = y;
    return e;
}
SDL_Event window_event(SDL_Window* w, SDL_EventType type) {
    SDL_Event e{};
    e.type = type;
    e.window.windowID = SDL_GetWindowID(w);
    return e;
}

bool near(int a, int b, int tol = 2) { return std::abs(a - b) <= tol; }

void touch_case(int win_w, int win_h) {
    SDL_Window* window = SDL_CreateWindow("pm33 touch", win_w, win_h, 0);
    if (window == nullptr) std::printf("SDL_CreateWindow: %s (driver %s)\n", SDL_GetError(), SDL_GetCurrentVideoDriver());
    test::require(window != nullptr, "dummy-driver window");
    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    test::require(renderer != nullptr, "software renderer for the dummy window");
    SDL_Texture* scan = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, 854, 480);
    test::require(scan != nullptr, "GamePad scan texture");
    int out_w = 0, out_h = 0, pt_w = 0, pt_h = 0;
    SDL_GetRenderOutputSize(renderer, &out_w, &out_h);
    SDL_GetWindowSize(window, &pt_w, &pt_h);

    Guest guest;
    SdlGamePadDisplay pad(*guest.cafe);
    pad.initialize(window, renderer, GamePadLayout::corner);
    const SDL_FRect tv = present_geometry::tv(out_w, out_h);
    test::require(pad.draw_corner(scan, 854, 480, tv, out_w, out_h), "corner inset drawn");
    const SDL_FRect inset = present_geometry::gamepad_inset(tv, 854, 480);
    // window points for a fraction (fx, fy) of the inset (drawable pixels and points share fractions)
    const auto at = [&](float fx, float fy) {
        return SDL_FPoint{(inset.x + fx * inset.w) / out_w * pt_w, (inset.y + fy * inset.h) / out_h * pt_h};
    };
    const auto raw_x = [](float fx) { return int(std::lround(fx * 4095)); };
    const auto raw_y = [](float fy) { return int(std::lround((1 - fy) * 4094 + 1)); };

    auto p = at(0.5f, 0.5f);
    auto e = button(window, true, p.x, p.y);
    test::require(pad.handle(e), "a press inside the inset is GamePad touch");
    auto s = guest.read();
    test::require(s.down && near(s.x, raw_x(0.5f)) && near(s.y, raw_y(0.5f)),
                  "inset centre -> raw (2048, 2048), touching");
    p = at(1.6f, 0.25f);  // drag leaves the inset to the right: clamped to the edge
    e = motion(window, p.x, p.y);
    test::require(pad.handle(e), "drag motion stays captured outside the inset");
    s = guest.read();
    test::require(s.down && s.x == 4095 && near(s.y, raw_y(0.25f)), "drag outside clamps x to 4095");
    e = button(window, false, p.x, p.y);
    test::require(pad.handle(e), "release ends the drag");
    s = guest.read();
    test::require(!s.down && s.x == 4095, "release at the last (clamped) position");

    e = motion(window, at(0.5f, 0.5f).x, at(0.5f, 0.5f).y);
    test::require(!pad.handle(e), "motion without a press is not touch");
    e = button(window, true, 4.0f, 4.0f);
    test::require(!pad.handle(e), "a press on the TV picture outside the inset is not touch");
    e = button(window, true, at(0.5f, 0.5f).x, at(0.5f, 0.5f).y, SDL_BUTTON_RIGHT);
    test::require(!pad.handle(e), "only the primary button touches");
    for (const auto [fx, fy] : {std::pair{0.5f, -0.05f}, std::pair{-0.05f, 0.5f}}) {
        e = button(window, true, at(fx, fy).x, at(fx, fy).y);
        test::require(!pad.handle(e), "a press just above / left of the inset is not touch");
    }
    if (tv.x > 1.0f) {  // pillarboxed: the bar right of the picture is not part of the inset
        e = button(window, true, at(1.05f, 0.5f).x, at(1.05f, 0.5f).y);
        test::require(!pad.handle(e), "the bar right of the TV picture is not touch");
    }
    if (tv.y > 1.0f) {  // letterboxed: the bar under the picture is not part of the inset
        e = button(window, true, at(0.5f, 0.5f).x, (tv.y + tv.h + 2.0f) / out_h * pt_h);
        test::require(!pad.handle(e), "the letterbox bar below the TV picture is not touch");
    }
    p = at(0.999f, 0.999f);
    e = button(window, true, p.x, p.y);
    test::require(pad.handle(e), "bottom-right corner of the inset");
    s = guest.read();
    test::require(s.down && near(s.x, 4095, 6) && near(s.y, 1, 6),
                  "inset bottom-right -> raw (4095, 1): inset sits in the TV picture's corner");
    pad.handle(window_event(window, SDL_EVENT_WINDOW_FOCUS_LOST));
    s = guest.read();
    test::require(!s.down, "focus loss during a drag releases the touch");
    e = button(window, false, p.x, p.y);
    test::require(!pad.handle(e), "a release after the cancel is not a touch event");

    e = button(window, true, at(0.25f, 0.75f).x, at(0.25f, 0.75f).y);
    test::require(pad.handle(e), "new press");
    test::require(guest.read().down, "touching");
    pad.clear_touch_area();  // a loading card replaced the picture
    test::require(!guest.read().down, "clear_touch_area cancels the drag");
    e = button(window, true, at(0.25f, 0.75f).x, at(0.25f, 0.75f).y);
    test::require(!pad.handle(e), "no touch area until the inset is drawn again");

    pad.select_layout(GamePadLayout::hidden);
    test::require(!pad.visible() && pad.layout() == GamePadLayout::hidden, "hidden layout");
    test::require(pad.draw_corner(scan, 854, 480, tv, out_w, out_h), "hidden: draw_corner is a no-op");
    e = button(window, true, at(0.5f, 0.5f).x, at(0.5f, 0.5f).y);
    test::require(!pad.handle(e), "hidden GamePad: no touch");
    // pushmo 12-31 NWIIU_DRC_TV_TOUCH: hidden GamePad, the TV picture is the touch panel.
    pad.draw_tv_touch(tv, out_w, out_h);
    test::require(!pad.handle(button(window, true, at(0.5f, 0.5f).x, at(0.5f, 0.5f).y)),
                  "tv touch off: still no touch");
    pad.set_tv_touch(true);
    pad.draw_tv_touch(tv, out_w, out_h);
    const auto tv_at = [&](float fx, float fy) {
        return SDL_FPoint{(tv.x + fx * tv.w) / out_w * pt_w, (tv.y + fy * tv.h) / out_h * pt_h};
    };
    p = tv_at(0.25f, 0.75f);
    test::require(pad.handle(button(window, true, p.x, p.y)), "tv touch: a press on the TV picture is touch");
    s = guest.read();
    test::require(s.down && near(s.x, raw_x(0.25f), 4) && near(s.y, raw_y(0.75f), 4),
                  "tv touch: TV fractions map to the whole panel");
    test::require(pad.handle(button(window, false, p.x, p.y)), "tv touch: release");
    test::require(!guest.read().down, "tv touch: released");
    if (tv.x > 1.0f) {
        p = tv_at(-0.02f, 0.5f);
        test::require(!pad.handle(button(window, true, p.x, p.y)), "tv touch: the pillarbox bar is not touch");
    }
    pad.clear_touch_area();
    test::require(!pad.handle(button(window, true, tv_at(0.5f, 0.5f).x, tv_at(0.5f, 0.5f).y)),
                  "tv touch: cleared area (loading card) is not touch");
    pad.select_layout(GamePadLayout::corner);
    pad.draw_tv_touch(tv, out_w, out_h);  // ignored outside the hidden layout
    test::require(!pad.handle(button(window, true, tv_at(0.02f, 0.02f).x, tv_at(0.02f, 0.02f).y)),
                  "tv touch: corner layout keeps the inset as the only touch area");
    pad.set_tv_touch(false);
    test::require(pad.draw_corner(scan, 854, 480, tv, out_w, out_h), "corner again");
    test::require(pad.handle(button(window, true, at(0.5f, 0.5f).x, at(0.5f, 0.5f).y)), "touch again");
    pad.handle(button(window, false, at(0.5f, 0.5f).x, at(0.5f, 0.5f).y));

    // asa: stacked layout. The TV shrinks to the upper part, the GamePad fills the lower part and
    // takes touch there; the TV part is not touch.
    pad.select_layout(GamePadLayout::stacked);
    test::require(pad.in_window() && pad.visible(), "stacked is an in-window layout");
    const SDL_FRect tv_st = pad.tv_rect(out_w, out_h);
    test::require(pad.draw_corner(scan, 854, 480, tv_st, out_w, out_h), "stacked GamePad drawn");
    const auto st = present_geometry::split(true, out_w, out_h, 854, 480);
    test::require(near(tv_st.y, st.tv.y) && near(tv_st.h, st.tv.h), "tv_rect is the split's TV half");
    const auto at_st = [&](float fx, float fy) {
        return SDL_FPoint{(st.pad.x + fx * st.pad.w) / out_w * pt_w, (st.pad.y + fy * st.pad.h) / out_h * pt_h};
    };
    p = at_st(0.25f, 0.5f);
    test::require(pad.handle(button(window, true, p.x, p.y)), "press in the stacked GamePad is touch");
    s = guest.read();
    test::require(s.down && near(s.x, raw_x(0.25f)) && near(s.y, raw_y(0.5f)), "stacked touch maps to raw");
    pad.handle(button(window, false, p.x, p.y));
    const float tv_mid_y = (st.tv.y + st.tv.h / 2) / out_h * pt_h;
    test::require(!pad.handle(button(window, true, at_st(0.5f, 0).x, tv_mid_y)), "the TV half is not touch");
    pad.select_layout(GamePadLayout::side);
    test::require(pad.draw_corner(scan, 854, 480, pad.tv_rect(out_w, out_h), out_w, out_h), "side drawn");
    // asa-look: the pop-up. From side: the TV takes the whole window, the GamePad sits centred at 80 % and takes
    // touch there (not on the TV picture around it); the second toggle restores side. From hidden: through the corner.
    pad.toggle_popped();
    test::require(pad.popped() && pad.layout() == GamePadLayout::side && pad.in_window(), "side popped up");
    const SDL_FRect tv_pop = pad.tv_rect(out_w, out_h), tv_full = present_geometry::tv(out_w, out_h);
    test::require(near(tv_pop.x, tv_full.x) && near(tv_pop.w, tv_full.w) && near(tv_pop.h, tv_full.h),
                  "popped: the TV picture fills the window again");
    test::require(pad.draw_corner(scan, 854, 480, tv_pop, out_w, out_h), "popped GamePad drawn");
    const padpopup::Rect pr = padpopup::popped_rect(854, 480, float(out_w), float(out_h));
    test::require(near(pr.w, std::min(out_w * 0.8f, out_h * 0.8f * 854 / 480)) &&
                      near(pr.x + pr.w / 2, out_w / 2) && near(pr.y + pr.h / 2, out_h / 2),
                  "popped rectangle: 80 %, centred");
    const auto at_pop = [&](float fx, float fy) {
        return SDL_FPoint{(pr.x + fx * pr.w) / out_w * pt_w, (pr.y + fy * pr.h) / out_h * pt_h};
    };
    p = at_pop(0.75f, 0.25f);
    test::require(pad.handle(button(window, true, p.x, p.y)), "press in the popped GamePad is touch");
    s = guest.read();
    test::require(s.down && near(s.x, raw_x(0.75f)) && near(s.y, raw_y(0.25f)), "popped touch maps to raw");
    pad.handle(button(window, false, p.x, p.y));
    test::require(!pad.handle(button(window, true, at_pop(-0.05f, 0.5f).x, at_pop(-0.05f, 0.5f).y)),
                  "the TV picture left of the popped GamePad is not touch");
    pad.toggle_popped();
    test::require(!pad.popped() && pad.layout() == GamePadLayout::side, "toggled back: side again");
    test::require(near(pad.tv_rect(out_w, out_h).w, present_geometry::split(false, out_w, out_h, 854, 480).tv.w),
                  "side's TV half again");
    pad.select_layout(GamePadLayout::hidden);
    pad.toggle_popped();
    test::require(pad.popped() && pad.visible() && pad.layout() == GamePadLayout::corner, "hidden pops up via corner");
    pad.select_layout(GamePadLayout::stacked);
    test::require(!pad.popped(), "a layout chosen from the menu ends the pop-up");
    pad.toggle_popped();
    pad.select_layout(GamePadLayout::stacked);
    test::require(!pad.popped() && pad.layout() == GamePadLayout::stacked, "choosing the shown layout ends it too");
    // asa-mac-popup2: ASA's own layout (stacked) popped up; a left click on the tutorial card's "ok" (panel
    // 0.705,0.623; ok spans u 0.65-0.76, v 0.57-0.68) and on the scanner system (0.205,0.865) reaches the guest
    // with those panel places, a click beside the panel does not
    pad.toggle_popped();
    test::require(pad.popped() && pad.layout() == GamePadLayout::stacked, "stacked popped up");
    test::require(pad.draw_corner(scan, 854, 480, pad.tv_rect(out_w, out_h), out_w, out_h), "popped from stacked drawn");
    for (const auto& [fx, fy, what] : {std::tuple{0.705f, 0.623f, "ok"}, std::tuple{0.205f, 0.865f, "scanner"}}) {
        p = at_pop(fx, fy);
        test::require(pad.handle(button(window, true, p.x, p.y)), std::string("click on ") + what + ": touch");
        s = guest.read();
        test::require(s.down && near(s.x, raw_x(fx)) && near(s.y, raw_y(fy)),
                      std::string("click on ") + what + ": the guest's raw touch is that panel place");
        pad.handle(button(window, false, p.x, p.y));
        s = guest.read();
        test::require(!s.down, std::string("click on ") + what + ": let go");
    }
    test::require(!pad.handle(button(window, true, at_pop(1.05f, 0.5f).x, at_pop(1.05f, 0.5f).y)),
                  "stacked popped: right of the panel is not touch");
    pad.toggle_popped();
    test::require(!pad.popped() && pad.layout() == GamePadLayout::stacked, "stacked again");
    pad.select_layout(GamePadLayout::hidden);
    pad.toggle_popped();
    pad.toggle_popped();
    test::require(!pad.popped() && pad.layout() == GamePadLayout::hidden, "hidden restored");
    // the hold reaches the renderer through VPADRead's apply_pad_popup (NWIIU_PAD_POPUP=X:2000, set in main)
    {
        static uint64_t base = 0;  // monotonic across the three window cases (one hold state per process)
        base += 100000000000ull;
        const uint64_t ms = 1000000ull, t0 = guest.cafe->pad_popup_toggles();
        test::require(guest.cafe->pad_popup_button() != nullptr && std::string(guest.cafe->pad_popup_button()) == "X",
                      "the word's button");
        test::require(guest.cafe->apply_pad_popup(vpad_button::x | vpad_button::a, base + 1000 * ms) == vpad_button::a,
                      "X held: withheld, A passes");
        test::require(guest.cafe->apply_pad_popup(vpad_button::x, base + 3000 * ms) == 0 &&
                          guest.cafe->pad_popup_toggles() == t0 + 1,
                      "2 s: one toggle");
        test::require(guest.cafe->apply_pad_popup(0, base + 3100 * ms) == 0, "release after the toggle: no X");
        test::require(guest.cafe->apply_pad_popup(vpad_button::x, base + 4000 * ms) == 0 &&
                          guest.cafe->apply_pad_popup(0, base + 4100 * ms) == vpad_button::x &&
                          guest.cafe->pad_popup_toggles() == t0 + 1,
                      "a short X reaches the game after its release");
        guest.cafe->apply_pad_popup(0, base + 9000 * ms);
    }
    test::require(gamepad_layout_from_env(nullptr, "stacked") == GamePadLayout::hidden &&
                      gamepad_layout_from_env("0", nullptr) == GamePadLayout::hidden &&
                      gamepad_layout_from_env("1", nullptr) == GamePadLayout::corner &&
                      gamepad_layout_from_env("1", "stacked") == GamePadLayout::stacked &&
                      gamepad_layout_from_env("1", "side") == GamePadLayout::side &&
                      gamepad_layout_from_env("1", "window") == GamePadLayout::popup &&
                      gamepad_layout_from_env("side", nullptr) == GamePadLayout::side &&
                      gamepad_layout_from_env("stacked", "side") == GamePadLayout::stacked &&
                      gamepad_layout_from_env("1", "bogus") == GamePadLayout::corner,
                  "NWIIU_DRC_PRESENT / NWIIU_DRC_LAYOUT start layouts");
    pad.shutdown();
    SDL_DestroyTexture(scan);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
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

// Gamepads other than `mine` (a virtual pad this test attached).
int other_gamepads(SDL_JoystickID mine) {
    int n = 0, other = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int i = 0; i < n; ++i) other += ids[i] != mine;
    SDL_free(ids);
    return other;
}

bool controller_case() {
    SdlController controller;
    controller.initialize(nullptr);
    const auto pump = [&controller] {
        SDL_UpdateJoysticks();
        SDL_Event event;
        while (SDL_PollEvent(&event)) controller.handle(event);
    };
    const SDL_JoystickID id = attach("pm33 1 kHz pad");
    test::require(id != 0, "virtual pad attached");
    SDL_Joystick* js = SDL_OpenJoystick(id);
    test::require(js != nullptr, "virtual pad opened");
    pump();
    // A physical pad that showed up since main's check (Bluetooth pads enumerate late: the pointer case's guest
    // opened one on the laptop) is merged into every read, so exact per-step values cannot be checked: skip.
    if (const int other = other_gamepads(id); other != 0) {
        std::printf("controller case skipped: %d physical gamepad(s) appeared (merged into the reads)\n", other);
        SDL_CloseJoystick(js);
        SDL_DetachVirtualJoystick(id);
        controller.shutdown();
        return false;
    }
    int seen = 0;
    for (int i = 0; i < 1000; ++i) {  // 1 kHz: one update per step, read back every step
        const Sint16 lx = Sint16((i % 64) * 512);
        const bool b = (i % 2) == 0;
        SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTX, lx);
        SDL_SetJoystickVirtualButton(js, SDL_GAMEPAD_BUTTON_SOUTH, b);
        pump();
        const auto st = controller.read();
        const float raw = float(lx) / 32767.0f;
        const float want = raw <= 0.14f ? 0.0f : std::min(1.0f, (raw - 0.14f) / 0.86f);
        test::require(((st.buttons & vpad_button::b) != 0) == b && std::abs(st.sticks[0] - want) < 1e-4f,
                      "every 1 kHz step: the button and the stick of that step are read together");
        seen += b;
        SDL_DelayNS(1000000);
    }
    test::require(seen == 500, "all steps read");
    SDL_CloseJoystick(js);
    test::require(SDL_DetachVirtualJoystick(id), "virtual pad detached");
    pump();
    const auto gone = controller.read();
    test::require(gone.buttons == 0 && gone.sticks == std::array<float, 4>{}, "unplug: neutral input");
    const SDL_JoystickID id2 = attach("pm33 second pad");
    SDL_Joystick* js2 = SDL_OpenJoystick(id2);
    test::require(id2 != 0 && js2 != nullptr, "second virtual pad attached");
    pump();
    SDL_SetJoystickVirtualButton(js2, SDL_GAMEPAD_BUTTON_START, true);
    pump();
    test::require(controller.read().buttons == vpad_button::plus, "a newly plugged pad is picked up (START = PLUS)");
    SDL_CloseJoystick(js2);
    SDL_DetachVirtualJoystick(id2);
    pump();
    controller.shutdown();
    return true;
}
// input-lib2 (run as sdl_input_e2e_pointer: NWIIU_PAD_POINTER=on): the pointer through the real VPADRead import.
// Panel down: every button is the game's and the mouse touch passes as it was. Panel up: the D-pad moves the cursor
// (not the game's), A touches where it is (the guest's raw values right of the middle after a step right), a short
// click still lasts its minimum, B puts the panel back (a toggle, not the game's B), the gyro on a fullscreen
// window moves it, a mouse press lands with its exact raw values and the cursor follows it.
struct PadRead { uint32_t held; uint16_t x, y; bool down; float rx; };
PadRead pad_read(Guest& guest, uint32_t buttons, float rx = 0.0f) {
    VpadInput in;
    in.buttons = buttons;
    in.sticks[2] = rx;
    guest.cafe->set_vpad_input(in);
    const Guest::Sample t = guest.read();
    uint32_t rbits = guest.image.memory.read32(kData + 0x14, 0);
    float r = 0;
    std::memcpy(&r, &rbits, 4);
    return {guest.image.memory.read32(kData, 0) & 0x007FFFFFu, t.x, t.y, t.down, r};  // (no repeat, no stick-emulation bits)
}
void pointer_case() {
    Guest guest;
    test::require(guest.cafe->pad_pointer_enabled(), "NWIIU_PAD_POINTER=on with the pop-up word: on");
    using namespace vpad_button;
    // panel down: the game's buttons and stick
    guest.cafe->set_pad_panel_state(false, false);
    PadRead r = pad_read(guest, a | right, 0.8f);
    test::require(r.held == (a | right) && !r.down && r.rx > 0.7f, "panel down: A, the D-pad and the stick are the game's");
    r = pad_read(guest, 0);
    guest.cafe->queue_vpad_touch(1000, 3000, true, false);
    r = pad_read(guest, 0);
    test::require(r.down && r.x == 1000 && r.y == 3000, "panel down: a mouse touch passes with its raw values");
    guest.cafe->queue_vpad_touch(1000, 3000, false, false);
    r = pad_read(guest, 0);
    test::require(!r.down, "... and lets go");
    // panel up: the cursor (starts in the middle)
    guest.cafe->set_pad_panel_state(true, false);
    r = pad_read(guest, 0);
    test::require(guest.cafe->pad_pointer_view().cursor, "panel up: the cursor is drawn");
    r = pad_read(guest, right);
    test::require(r.held == 0, "the D-pad is the cursor's");
    r = pad_read(guest, 0);
    const uint64_t t0 = guest.cafe->pad_popup_toggles();
    r = pad_read(guest, a);
    test::require(r.down && r.held == 0, "A = a touch, not the game's A");
    test::require(r.x > 2048 + 200 && r.x < 2048 + 400 && std::abs(int(r.y) - 2048) < 4,
                  "one step right of the middle (1/16 of the panel), same height");
    const uint16_t cx = r.x, cy = r.y;
    // a short click lasts its minimum (50 ms), then lets go where it was
    r = pad_read(guest, 0);
    test::require(r.down, "released at once: still down (the click's minimum)");
    bool up = false;
    for (int i = 0; i < 400 && !up; ++i) {
        SDL_DelayNS(2000000);
        r = pad_read(guest, 0);
        up = !r.down;
    }
    test::require(up && r.x == cx && r.y == cy, "the click lets go at the place it was");
    // the stick is the cursor's while it moves it
    r = pad_read(guest, 0, 1.0f);
    test::require(r.rx == 0.0f, "panel up: a moving right stick is the cursor's");
    // gyro: a fullscreen window (a big screen, size unknown) takes it
    guest.cafe->set_pad_panel_state(true, true);
    guest.cafe->set_pointer_gyro(0.0f, 0.25f, true);  // nose down
    for (int i = 0; i < 40; ++i) SDL_DelayNS(5000000), pad_read(guest, 0);
    guest.cafe->set_pointer_gyro(0.0f, 0.0f, true);
    r = pad_read(guest, a);
    test::require(r.down && r.y < cy - 200, "the gyro turned down: the touch lands lower (the guest's y grows upwards)");
    for (int i = 0; i < 400 && r.down; ++i) SDL_DelayNS(2000000), r = pad_read(guest, 0);
    test::require(!r.down, "let go");
    guest.cafe->set_pointer_gyro(0.0f, 0.0f, false);
    // the mouse on the popped panel: its exact raw values, and the cursor goes there
    guest.cafe->queue_vpad_touch(3000, 1000, true, false);
    r = pad_read(guest, 0);
    test::require(r.down && r.x == 3000 && r.y == 1000, "panel up: a mouse press lands with its raw values");
    r = pad_read(guest, a);
    test::require(r.down && r.x == 3000 && r.y == 1000 && r.held == 0, "A while the mouse holds: still the mouse's touch");
    guest.cafe->queue_vpad_touch(3000, 1000, false, false);
    r = pad_read(guest, a);
    test::require(!r.down, "the mouse lets go: A pressed meanwhile is nobody's until let go");
    // (the A pressed behind the mouse is a click the guest never got; it still runs out its 50 ms minimum)
    for (int i = 0; i < 40; ++i) SDL_DelayNS(2000000), r = pad_read(guest, 0);
    r = pad_read(guest, a);
    test::require(r.down && std::abs(int(r.x) - 3000) <= 1 && std::abs(int(r.y) - 1000) <= 1,
                  "A again: the cursor is where the mouse was");
    for (int i = 0; i < 400 && r.down; ++i) SDL_DelayNS(2000000), r = pad_read(guest, 0);
    // B puts the panel back: a toggle, not the game's B
    r = pad_read(guest, b);
    test::require(r.held == 0 && guest.cafe->pad_popup_toggles() == t0 + 1, "B = back (one toggle)");
    guest.cafe->set_pad_panel_state(false, false);  // (the renderer applied it)
    r = pad_read(guest, b);
    test::require(r.held == 0, "B still held from the close: withheld until let go");
    r = pad_read(guest, 0);
    r = pad_read(guest, b | a | right);
    test::require(r.held == (b | a | right) && !r.down, "panel down again: everything is the game's");
    r = pad_read(guest, 0);
    test::require(!guest.cafe->pad_pointer_view().cursor, "panel down: no cursor");
    // the pop-up's own hold still works with the pointer on (X 2 s: toggle; a short X reaches the game)
    const uint64_t t1 = guest.cafe->pad_popup_toggles();
    r = pad_read(guest, x);
    test::require(r.held == 0, "X held: withheld");
    SDL_DelayNS(2100000000ull);
    r = pad_read(guest, x);
    test::require(guest.cafe->pad_popup_toggles() == t1 + 1, "X 2 s: one toggle");
    r = pad_read(guest, 0);
    std::printf("pointer case ok\n");
}
}  // namespace

int main() {
    setenv("NWIIU_PAD_POPUP", "X:2000", 1);  // asa-look: before the word is first read (cached)
    const bool pointer = std::getenv("NWIIU_E2E_POINTER") != nullptr;  // input-lib2: the second ctest entry
    if (pointer) setenv("NWIIU_PAD_POINTER", "on", 1);
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");  // windows + software renderer, no display
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        std::printf("skip: SDL dummy video / gamepad unavailable: %s\n", SDL_GetError());
        return 77;
    }
    if (pointer) pointer_case();  // (the touch cases below then run through the pointer's path too: unchanged)
    touch_case(1280, 720);   // 16:9: the TV picture fills the window
    touch_case(1440, 900);   // 16:10: letterboxed TV picture, inset inside the picture's corner
    touch_case(2560, 1080);  // ultrawide: pillarboxed TV picture
    int devices = 0;
    SDL_free(SDL_GetGamepads(&devices));
    if (devices != 0) {
        std::printf("touch cases ok; controller case skipped: a physical gamepad is connected\n");
        SDL_Quit();
        return 0;
    }
    const bool ran = controller_case();
    SDL_Quit();
    std::printf(ran ? "sdl_input_e2e_test: ok\n" : "sdl_input_e2e_test: ok (controller case skipped)\n");
    return 0;
}

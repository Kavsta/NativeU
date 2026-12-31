// SPDX-License-Identifier: MPL-2.0
// (asa-look) host test of runtime/src/platform/pad_popup.h (YEXP_PAD_POPUP / NWIIU_PAD_POPUP): synthetic presses, no
// game data. The same file is NativeU's nWiiURuntime/tests/pad_popup_test.cpp.
#include <cmath>
#include <cstdio>
#include "runtime/pad_popup.h"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static constexpr uint64_t kMs = 1'000'000ull;
static constexpr uint32_t kX = 0x2000, kA = 0x8000, kZR = 0x0040;

int main() {
    using padpopup::Config;
    // words
    Config c;
    CHECK(padpopup::parse("X", c) && c.mask == kX && c.hold_ns == 2000 * kMs && c.pulse_ns == 100 * kMs);
    CHECK(padpopup::parse("X:2000", c) && c.mask == kX && c.hold_ns == 2000 * kMs);
    CHECK(padpopup::parse("ZR:300", c) && c.mask == kZR && c.hold_ns == 300 * kMs);
    CHECK(padpopup::parse("StickL:10000", c) && c.mask == 0x40000 && c.hold_ns == 10000 * kMs);
    CHECK(padpopup::parse("StickR", c) && c.mask == 0x20000);
    CHECK(padpopup::parse("Minus:1500", c) && c.mask == 0x0004 && c.hold_ns == 1500 * kMs);
    CHECK(padpopup::parse("A", c) && c.mask == kA);
    CHECK(padpopup::parse("Left", c) && c.mask == 0x0800 && padpopup::parse("Down", c) && c.mask == 0x0100);
    const char* bad[] = {nullptr, "", "0", "1", "x", "X:", "X:299", "X:10001", "X:2s", "X:-5", "XX", "X 2000", "Z",
                         "X:99999999999999999999", "X:18446744073709553616", "X:50:", "Home", "Sync", ":2000", "Stick"};
    for (const char* w : bad) {
        c.mask = 7, c.hold_ns = 7;
        CHECK(!padpopup::parse(w, c) && c.mask == 0 && c.hold_ns == 0);
    }
    // off: buttons pass untouched, nothing toggles
    {
        padpopup::Hold h;
        bool t = true;
        CHECK(h.apply(Config{}, kX | kA, 0, t) == (kX | kA) && !t);
        CHECK(h.apply(Config{}, kX, 5000 * kMs, t) == kX && !t);
    }
    padpopup::parse("X:2000", c);
    // a short press: withheld while down, then a 100 ms pulse after the release; other buttons pass at once
    {
        padpopup::Hold h;
        bool t = true;
        CHECK(h.apply(c, kX | kA, 1000 * kMs, t) == kA && !t);
        CHECK(h.apply(c, kX, 1500 * kMs, t) == 0 && !t);
        CHECK(h.progress(c, 1500 * kMs) == 0.25f);
        CHECK(h.apply(c, 0, 1600 * kMs, t) == kX && !t);           // released: the game gets X now
        CHECK(h.progress(c, 1600 * kMs) == 0.0f);
        CHECK(h.apply(c, kA, 1699 * kMs, t) == (kX | kA) && !t);   // still in the pulse
        CHECK(h.apply(c, 0, 1700 * kMs, t) == 0 && !t);            // pulse over
        CHECK(h.apply(c, 0, 9000 * kMs, t) == 0 && !t);
    }
    // a hold: toggles once at exactly 2 s, the release sends nothing; a second hold toggles again
    {
        padpopup::Hold h;
        bool t = false;
        CHECK(h.apply(c, kX, 100 * kMs, t) == 0 && !t);
        CHECK(h.progress(c, 5000 * kMs) == 1.0f);  // due, not yet polled
        CHECK(h.apply(c, kX, 2099 * kMs, t) == 0 && !t);
        CHECK(h.progress(c, 2099 * kMs) > 0.99f && h.progress(c, 2099 * kMs) < 1.0f);
        CHECK(h.apply(c, kX, 2100 * kMs, t) == 0 && t);
        CHECK(h.progress(c, 2100 * kMs) == 0.0f);                  // toggled: no hint bar
        CHECK(h.apply(c, kX | kA, 2200 * kMs, t) == kA && !t);     // held on: no second toggle, X still withheld
        CHECK(h.apply(c, kX, 9000 * kMs, t) == 0 && !t);
        CHECK(h.apply(c, 0, 9100 * kMs, t) == 0 && !t);            // release after a toggle: no press for the game
        CHECK(h.apply(c, 0, 9150 * kMs, t) == 0 && !t);
        CHECK(h.apply(c, kX, 10000 * kMs, t) == 0 && !t);
        CHECK(h.apply(c, kX, 12000 * kMs, t) == 0 && t);           // the next hold toggles back
        CHECK(h.apply(c, 0, 12001 * kMs, t) == 0 && !t);
    }
    // a clock read on another thread before `since` (Mac: VPADRead on several cores): no toggle, no progress
    {
        padpopup::Hold h;
        bool t;
        h.apply(c, kX, 5000 * kMs, t);
        CHECK(h.apply(c, kX, 4999 * kMs, t) == 0 && !t);
        CHECK(h.progress(c, 4000 * kMs) == 0.0f);
        CHECK(h.apply(c, kX, 7000 * kMs, t) == 0 && t);  // then the real 2 s
    }
    // a short press right after a toggle's release is a normal short press
    {
        padpopup::Hold h;
        bool t;
        h.apply(c, kX, 0, t);
        h.apply(c, kX, 2000 * kMs, t);
        CHECK(t);
        h.apply(c, 0, 2100 * kMs, t);
        CHECK(h.apply(c, kX, 2200 * kMs, t) == 0 && !t);
        CHECK(h.apply(c, 0, 2300 * kMs, t) == kX && !t);
    }
    // the pulse length follows the config
    {
        Config p = c;
        p.pulse_ns = 30 * kMs;
        padpopup::Hold h;
        bool t;
        h.apply(p, kX, 0, t);
        CHECK(h.apply(p, 0, 10 * kMs, t) == kX);
        CHECK(h.apply(p, 0, 39 * kMs, t) == kX && h.apply(p, 0, 40 * kMs, t) == 0);
    }
    // popped rectangle: 854x480 in 1280x720 -> 80 % of the width binds (1024 x 575.5), centred
    {
        const padpopup::Rect r = padpopup::popped_rect(854, 480, 1280, 720);
        CHECK(std::fabs(r.w - 1024.0f) < 0.01f && std::fabs(r.h - 1024.0f * 480 / 854) < 0.01f);
        CHECK(std::fabs(r.x - 128.0f) < 0.01f && std::fabs(r.y - (720 - r.h) / 2) < 0.01f);
        const padpopup::Rect t = padpopup::popped_rect(854, 480, 1000, 1000);  // wide picture, square window
        CHECK(std::fabs(t.w - 800.0f) < 0.01f && std::fabs(t.x - 100.0f) < 0.01f);
        const padpopup::Rect s = padpopup::popped_rect(480, 854, 1280, 720);  // tall picture: the height binds
        CHECK(std::fabs(s.h - 576.0f) < 0.01f && std::fabs(s.w - 576.0f * 480 / 854) < 0.01f);
        CHECK(std::fabs(s.y - 72.0f) < 0.01f && std::fabs(s.x - (1280 - s.w) / 2) < 0.01f);
        const padpopup::Rect h = padpopup::popped_rect(854, 480, 1280, 720, 0.5f);
        CHECK(std::fabs(h.w - 640.0f) < 0.01f && std::fabs(h.x - 320.0f) < 0.01f);
        const padpopup::Rect z = padpopup::popped_rect(0, 480, 1280, 720);
        CHECK(z.w == 0 && z.h == 0);
        CHECK(padpopup::popped_rect(854, 0, 1280, 720).w == 0 && padpopup::popped_rect(854, 480, 0, 720).w == 0 &&
              padpopup::popped_rect(854, 480, 1280, 0).w == 0 && padpopup::popped_rect(854, 480, NAN, 720).w == 0 &&
              padpopup::popped_rect(854, 480, 1280, 720, 0).w == 0);
    }
    if (fails) return 1;
    std::printf("pad_popup: all checks passed\n");
    return 0;
}

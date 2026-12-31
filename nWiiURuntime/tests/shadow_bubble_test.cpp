// yoshi3p lane B: shadow bubble (runtime/shadow_bubble.h) on a synthetic guest heap.
#include "runtime/shadow_bubble.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
namespace sb = nwii::runtime::sbubble;
using nwii::runtime::GuestMemory;

constexpr const char* kSpec =
    "actobj=4FC,actctrl=28,act=1D4,vt=20,bubble=4B4,bubble_arg=1,calm=26+27+28+6A+6B,skip=1F+20+22,ride=564,"
    "cam=3C,cam2=24,cam_pos=14,cam_at=20,half_x=500,half_y=300,pos=A0,out=90,grace=120,retry=60";

// Heap: body 10010000 (+4FC -> owner 10011000, owner+28 -> ctrl 10012000,
// ctrl+20 -> vtable 10013000, vtable+4B4 -> 02000400), body+3C -> view
// 10014000, view+24 -> camera 10015000 (eye z = 100 above the look-at = the
// screen centre at (0, 0, 0): half width 50, half height 30).
constexpr uint32_t kBody = 0x10010000, kCtrl = 0x10012000, kCam = 0x10015000, kFn = 0x02000400;

struct Rig {
    GuestMemory mem;
    Rig() {
        mem.map(0x02000000, 0x1000, {true, true, true});
        mem.map(0x10000000, 0x40000, {true, true, false});
        mem.write32(kBody + 0x4FC, 0x10011000, 0);
        mem.write32(0x10011000 + 0x28, kCtrl, 0);
        mem.write32(kCtrl + 0x20, 0x10013000, 0);
        mem.write32(0x10013000 + 0x4B4, kFn, 0);
        mem.write32(kBody + 0x3C, 0x10014000, 0);
        mem.write32(0x10014000 + 0x24, kCam, 0);
        eye(0, 0, 100);
        at(0, 0, 0);
        act(0x14);
        pos(0, 0);
    }
    void putf(uint32_t a, float v) { uint32_t w; std::memcpy(&w, &v, 4); mem.write32(a, w, 0); }
    void eye(float x, float y, float z) { putf(kCam + 0x14, x); putf(kCam + 0x18, y); putf(kCam + 0x1C, z); }
    void at(float x, float y, float z) { putf(kCam + 0x20, x); putf(kCam + 0x24, y); putf(kCam + 0x28, z); }
    void pos(float x, float y) { putf(kBody + 0xA0, x); putf(kBody + 0xA4, y); putf(kBody + 0xA8, 0); }
    void act(uint32_t a) { mem.write32(kCtrl + 0x1D4, a, 0); }
};

void test_parse() {
    const sb::Spec s = sb::parse_spec(kSpec);
    test::require(s.actobj == 0x4FC && s.actctrl == 0x28 && s.act == 0x1D4 && s.vt == 0x20 && s.bubble == 0x4B4 &&
                      s.bubble_arg == 1 && s.ride == 0x564 && s.cam == 0x3C && s.cam2 == 0x24 && s.cam_pos == 0x14 &&
                      s.cam_at == 0x20 && s.pos == 0xA0,
                  "hex keys");
    test::require(s.half_x == 500 && s.half_y == 300 && s.out == 90 && s.grace == 120 && s.retry == 60, "decimal keys");
    test::require(s.calm.test(0x26) && s.calm.test(0x6B) && !s.calm.test(0x25) && s.calm.count() == 5, "calm acts");
    test::require(s.skip.test(0x1F) && s.skip.test(0x22) && s.skip.count() == 3, "skip acts");
    const sb::Spec d = sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,cam=5,cam2=6,half_x=7,half_y=8,out=9");
    test::require(d.vt == 0x20 && d.bubble_arg == 1 && d.cam_pos == 0x14 && d.cam_at == 0x20 && d.pos == 0xA0 &&
                      d.grace == 120 && d.retry == 60 && d.ride == 0 && d.calm.none() && d.skip.none(),
                  "defaults");
    test::require(sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,cam=5,cam2=6,half_x=7,half_y=8,out=10").out == 10,
                  "out is decimal");
    test::require_throws([] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,cam=5,cam2=6,half_x=7,half_y=8"); },
                         "needs actobj", "out missing");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,cam=5,cam2=6,half_x=7,half_y=8,out=9,zz=1"); },
        "unknown key", "unknown key");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,cam=5,cam2=6,half_x=0,half_y=8,out=9"); },
        "half_x and half_y", "zero half width");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=0,cam=5,cam2=6,half_x=7,half_y=8,out=9"); },
        "act and bubble", "zero bubble slot");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,cam=5,cam2=6,half_x=7,half_y=8,out=9,calm=100"); },
        "above FF", "act id too big");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,cam=5,cam2=6,half_x=7,half_y=8,out=9,calm=26+"); },
        "empty value", "trailing plus");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,cam=5,cam2=6,half_x=7,half_y=8,out=9,retry=0"); },
        "retry", "retry 0");
    test::require_throws([] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,cam=5,cam2=6,half_x=7,half_y=8,out=-1"); },
                         "bad value", "negative");
    test::require_throws([] { sb::parse_spec("actobj"); }, "no '='", "no equals");
}

void test_enabled() {
    test::require(sb::enabled_in(nullptr) && sb::enabled_in("1"), "on by default");
    test::require(!sb::enabled_in("0"), "0 = off");
}

void test_screen() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    test::require(b.screen(r.mem, kBody) == sb::Screen::on, "centre");
    r.pos(49.9f, 29.9f);
    test::require(b.screen(r.mem, kBody) == sb::Screen::on, "just inside the corner");
    r.pos(50.1f, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::off, "right edge");
    r.pos(-50.1f, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::off, "left edge");
    r.pos(0, 30.1f);
    test::require(b.screen(r.mem, kBody) == sb::Screen::off, "top");
    r.pos(0, -30.1f);
    test::require(b.screen(r.mem, kBody) == sb::Screen::off, "bottom (a pit)");
    r.eye(0, 0, 200);  // zoomed out: twice the visible area
    r.pos(99.0f, 59.0f);
    test::require(b.screen(r.mem, kBody) == sb::Screen::on, "the view scales with the camera distance");
    r.at(100, 0, 0);
    r.eye(100, 0, 100);
    r.pos(140, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::on, "relative to the look-at, not the origin");
    r.pos(40, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::off, "left of a scrolled screen");
    r.eye(100, 0, 0);  // eye on the target: no view
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "degenerate camera");
    r.eye(100, 0, 100);
    r.mem.write32(kBody + 0xA0, 0x7FC00000, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::off, "NaN position counts as off");
    r.mem.write32(0x10014000 + 0x24, 0, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "no camera");
    r.mem.write32(kBody + 0x3C, 0, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "no view");
    r.mem.write32(kBody + 0x3C, 0x20000000, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "unreadable view");
}

void test_timeout_then_bubble() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    test::require(b.step(r.mem, kBody).call_fn == 0, "on screen: nothing");
    r.pos(80, 0);
    for (uint32_t i = 1; i < 90; ++i) {
        const auto f = b.step(r.mem, kBody);
        test::require(f.call_fn == 0 && f.count == i && f.hold_leash && f.screen == sb::Screen::off,
                      "counting, the leash waits");
    }
    const auto f = b.step(r.mem, kBody);
    test::require(f.call_fn == kFn && f.call_a0 == kCtrl && f.call_a1 == 1 && f.count == 90 && f.hold_leash,
                  "bubble after exactly `out` frames, on the act ctrl");
    test::require(b.bubbles() == 1, "counted");
    r.act(0x26);  // the game took it: the bubble float
    for (int i = 0; i < 500; ++i) {
        const auto g = b.step(r.mem, kBody);
        test::require(g.call_fn == 0 && g.hold_leash && g.count == 0 && g.act == 0x26, "in the bubble: hold, no count");
    }
    r.act(0x14);  // popped out, falls back on screen
    r.pos(0, 0);
    const auto h = b.step(r.mem, kBody);
    test::require(h.call_fn == 0 && !h.hold_leash && h.count == 0, "back on screen: the leash is free again");
}

void test_back_on_screen_resets() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(80, 0);
    for (int i = 0; i < 89; ++i) b.step(r.mem, kBody);
    r.pos(0, 0);
    test::require(b.step(r.mem, kBody).count == 0, "back on screen resets");
    r.pos(80, 0);
    for (int i = 0; i < 89; ++i) test::require(b.step(r.mem, kBody).call_fn == 0, "counts from zero again");
    test::require(b.step(r.mem, kBody).call_fn == kFn, "then the bubble");
}

void test_retry_and_fallback() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(0, -80);  // fell into a pit
    for (int i = 0; i < 89; ++i) b.step(r.mem, kBody);
    test::require(b.step(r.mem, kBody).call_fn == kFn, "first bubble call");
    // the call did not take (act unchanged): retry after `retry` frames
    for (int i = 0; i < 59; ++i) test::require(b.step(r.mem, kBody).call_fn == 0, "retry wait");
    const auto g = b.step(r.mem, kBody);
    test::require(g.call_fn == kFn && g.count == 150, "second call after 60 frames");
    // still not taken: at out + grace the leash may act (the fallback)
    bool released = false;
    for (int i = 0; i < 100 && !released; ++i) released = !b.step(r.mem, kBody).hold_leash;
    test::require(released, "leash fallback after out + grace");
    test::require(b.bubbles() >= 2, "both calls counted");
}

void test_calm_and_skip() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(80, 0);
    for (uint32_t a : {0x26u, 0x27u, 0x28u, 0x6Au, 0x6Bu, 0x1Fu, 0x20u, 0x22u}) {
        r.act(a);
        for (int i = 0; i < 200; ++i) {
            const auto f = b.step(r.mem, kBody);
            test::require(f.call_fn == 0 && f.hold_leash && f.count == 0, "calm / skip act: hold, never bubble");
        }
    }
    r.act(0x21);  // not listed: counts
    test::require(b.step(r.mem, kBody).count == 1, "an unlisted act counts");
}

void test_ride_blocks() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.mem.write32(kBody + 0x564, 6, 0);  // transformed
    r.pos(80, 0);
    for (int i = 0; i < 300; ++i) test::require(b.step(r.mem, kBody).call_fn == 0, "transformed: no bubble");
    test::require(!b.step(r.mem, kBody).hold_leash, "transformed: the leash is the fallback");
    r.mem.write32(kBody + 0x564, 0, 0);
    test::require(b.step(r.mem, kBody).call_fn == kFn, "back to normal: bubble at once (count kept)");
}

void test_unreadable() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(80, 0);
    r.mem.write32(kCtrl + 0x20, 0, 0);  // no vtable
    for (int i = 0; i < 200; ++i) test::require(b.step(r.mem, kBody).call_fn == 0, "no vtable: no call");
    r.mem.write32(kCtrl + 0x20, 0x10013000, 0);
    r.mem.write32(0x10013000 + 0x4B4, 0, 0);
    for (int i = 0; i < 10; ++i) test::require(b.step(r.mem, kBody).call_fn == 0, "no slot: no call");
    r.mem.write32(kBody + 0x4FC, 0, 0);  // no owner: act unreadable
    const auto f = b.step(r.mem, kBody);
    test::require(f.call_fn == 0 && f.act == 0xFFFFFFFFu, "no act ctrl: no call, act unreadable");
    test::require(b.act_ctrl(r.mem, kBody) == 0, "act ctrl 0");
    r.mem.write32(kBody + 0x4FC, 0x20000000, 0);
    test::require(b.act_ctrl(r.mem, kBody) == 0, "unreadable owner");
    r.mem.write32(kBody + 0x4FC, 0x10011000, 0);
    r.act(0x300);  // out of range: treated as unknown, no call
    for (int i = 0; i < 70; ++i) test::require(b.step(r.mem, kBody).call_fn == 0, "act above FF: no call");
    test::require(b.step(r.mem, 0).call_fn == 0 && b.step(r.mem, 0).count == 0, "no body: nothing");
}

void test_unknown_keeps_count() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(80, 0);
    for (int i = 0; i < 50; ++i) b.step(r.mem, kBody);
    r.eye(0, 0, 0);  // degenerate for a moment (cut, load)
    test::require(b.step(r.mem, kBody).count == 50, "unknown keeps the count");
    r.eye(0, 0, 100);
    test::require(b.step(r.mem, kBody).count == 51, "and goes on");
}

void test_new_body_and_reset() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(80, 0);
    for (int i = 0; i < 89; ++i) b.step(r.mem, kBody);
    test::require(b.step(r.mem, kBody + 0x1000).count == 0, "another body starts from zero");
    for (int i = 0; i < 89; ++i) b.step(r.mem, kBody);
    test::require(b.step(r.mem, kBody).call_fn == kFn, "first bubble");
    b.reset();
    test::require(b.bubbles() == 1, "reset keeps the counter");
    for (int i = 0; i < 89; ++i) test::require(b.step(r.mem, kBody).call_fn == 0, "reset: count from zero, no wait");
    test::require(b.step(r.mem, kBody).call_fn == kFn, "bubble again after reset");
}

} // namespace

int main() {
    test_parse();
    test_enabled();
    test_screen();
    test_timeout_then_bubble();
    test_back_on_screen_resets();
    test_retry_and_fallback();
    test_calm_and_skip();
    test_ride_blocks();
    test_unreadable();
    test_unknown_keeps_count();
    test_new_body_and_reset();
    std::puts("shadow_bubble_test: ok");
    return 0;
}

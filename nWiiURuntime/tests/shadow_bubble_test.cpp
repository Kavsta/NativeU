// yoshi3p lane B: shadow bubble (runtime/shadow_bubble.h) on a synthetic guest heap.
#include "runtime/shadow_bubble.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

namespace {
namespace sb = nwii::runtime::sbubble;
using nwii::runtime::GuestMemory;

constexpr const char* kSpec =
    "actobj=4FC,actctrl=28,act=1D4,vt=20,bubble=4B4,bubble_arg=1,calm=26+27+28+6A+6B,skip=1F+20+22,ride=564,"
    "view=10000000,view1=E4,view2=1D0,planes=3D8,nplanes=6,margin=0,pos=AC,out=90,grace=120,retry=60";

// Heap: body 10010000 (+4FC -> owner 10011000, owner+28 -> ctrl 10012000,
// ctrl+20 -> vtable 10013000, vtable+4B4 -> 02000400); [10000000] -> stage
// 10014000, stage+E4 -> 10016000, +1D0 -> camera 10015000 whose six clip
// planes at +3D8 bound the box x -50..50, y -30..30 around (cx, cy).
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
        mem.write32(0x10000000, 0x10014000, 0);
        mem.write32(0x10014000 + 0xE4, 0x10016000, 0);
        mem.write32(0x10016000 + 0x1D0, kCam, 0);
        box(0, 0, 50, 30);
        act(0x14);
        pos(0, 0);
    }
    void putf(uint32_t a, float v) { uint32_t w; std::memcpy(&w, &v, 4); mem.write32(a, w, 0); }
    void plane(int k, float nx, float ny, float nz, float d) {
        const uint32_t a = kCam + 0x3D8 + 16 * k;
        putf(a, nx); putf(a + 4, ny); putf(a + 8, nz); putf(a + 12, d);
    }
    // n.p + d >= 0 inside: x >= cx - hx, x <= cx + hx, y likewise, |z| <= 1000
    void box(float cx, float cy, float hx, float hy) {
        plane(0, 1, 0, 0, hx - cx);
        plane(1, -1, 0, 0, hx + cx);
        plane(2, 0, 1, 0, hy - cy);
        plane(3, 0, -1, 0, hy + cy);
        plane(4, 0, 0, 1, 1000);
        plane(5, 0, 0, -1, 1000);
    }
    void pos(float x, float y) { putf(kBody + 0xAC, x); putf(kBody + 0xB0, y); putf(kBody + 0xB4, 0); }
    void act(uint32_t a) { mem.write32(kCtrl + 0x1D4, a, 0); }
};

void test_parse() {
    const sb::Spec s = sb::parse_spec(kSpec);
    test::require(s.actobj == 0x4FC && s.actctrl == 0x28 && s.act == 0x1D4 && s.vt == 0x20 && s.bubble == 0x4B4 &&
                      s.bubble_arg == 1 && s.ride == 0x564 && s.view == 0x10000000 && s.view1 == 0xE4 &&
                      s.view2 == 0x1D0 && s.planes == 0x3D8 && s.pos == 0xAC,
                  "hex keys");
    test::require(s.nplanes == 6 && s.margin == 0 && s.out == 90 && s.grace == 120 && s.retry == 60, "decimal keys");
    test::require(s.calm.test(0x26) && s.calm.test(0x6B) && !s.calm.test(0x25) && s.calm.count() == 5, "calm acts");
    test::require(s.skip.test(0x1F) && s.skip.test(0x22) && s.skip.count() == 3, "skip acts");
    const sb::Spec d = sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=9");
    test::require(d.vt == 0x20 && d.bubble_arg == 1 && d.nplanes == 6 && d.margin == 0 && d.pos == 0xAC &&
                      d.grace == 120 && d.retry == 60 && d.ride == 0 && d.calm.none() && d.skip.none(),
                  "defaults");
    test::require(sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=10").out == 10,
                  "out is decimal");
    test::require_throws([] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8"); },
                         "needs actobj", "out missing");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=9,zz=1"); },
        "unknown key", "unknown key");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=0,view1=6,view2=7,planes=8,out=9"); },
        "view must be", "zero view");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=9,nplanes=9"); },
        "nplanes", "too many planes");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=9,nplanes=0"); },
        "nplanes", "no planes");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=0,view=5,view1=6,view2=7,planes=8,out=9"); },
        "act and bubble", "zero bubble slot");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=9,calm=100"); },
        "above FF", "act id too big");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=9,calm=26+"); },
        "empty value", "trailing plus");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=9,retry=0"); },
        "retry", "retry 0");
    test::require_throws([] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=-1"); },
                         "bad value", "negative");
    test::require_throws([] { sb::parse_spec("actobj"); }, "no '='", "no equals");
    test::require_throws(
        [] { sb::parse_spec("actobj=1,actctrl=2,act=3,bubble=4,view=5,view1=6,view2=7,planes=8,out=-0"); },
        "bad value", "minus zero");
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
    r.box(100, 10, 50, 30);  // the camera scrolled
    r.pos(140, 35);
    test::require(b.screen(r.mem, kBody) == sb::Screen::on, "inside the scrolled view");
    r.pos(40, 10);
    test::require(b.screen(r.mem, kBody) == sb::Screen::off, "left of the scrolled view");
    {
        sb::Bubble m(sb::parse_spec(std::string(kSpec) + ",margin=5"));
        r.pos(45.5f, 10);
        test::require(m.screen(r.mem, kBody) == sb::Screen::on, "inside the margin");
        r.pos(44.5f, 10);
        test::require(m.screen(r.mem, kBody) == sb::Screen::off, "beyond the margin");
    }
    r.pos(140, 35);
    r.putf(kBody + 0xB4, 2000);  // behind the far plane (the last one)
    test::require(b.screen(r.mem, kBody) == sb::Screen::off, "every plane counts, the last one too");
    r.plane(2, 0, 0, 0, 0);  // an unset plane is skipped
    r.pos(100, -500);
    test::require(b.screen(r.mem, kBody) == sb::Screen::on, "unset plane ignored");
    for (int k = 0; k < 6; ++k) r.plane(k, 0, 0, 0, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "no planes at all");
    r.box(0, 0, 50, 30);
    r.plane(1, 0, 0, 0, std::numeric_limits<float>::quiet_NaN());
    r.pos(0, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "NaN plane");
    r.box(0, 0, 50, 30);
    r.mem.write32(kBody + 0xAC, 0x7FC00000, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::off, "NaN position counts as off");
    r.mem.write32(0x10016000 + 0x1D0, 0, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "no camera");
    r.mem.write32(0x10014000 + 0xE4, 0, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "no holder");
    r.mem.write32(0x10000000, 0, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "no stage");
    r.mem.write32(0x10000000, 0x20000000, 0);
    test::require(b.screen(r.mem, kBody) == sb::Screen::unknown, "unreadable stage");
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
    test::require(h.call_fn == 0 && h.hold_leash && h.count == 0 && h.screen == sb::Screen::on,
                  "back on screen: the leash still waits (no pull on screen)");
}

void test_on_screen_holds() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(0, 0);
    for (int i = 0; i < 500; ++i) {
        const auto f = b.step(r.mem, kBody);
        test::require(f.hold_leash && f.call_fn == 0 && f.screen == sb::Screen::on, "on screen: leash held, no call");
    }
    r.mem.write32(0x10016000 + 0x1D0, 0, 0);  // no camera, nothing counted: the leash is free
    const auto u = b.step(r.mem, kBody);
    test::require(!u.hold_leash && u.screen == sb::Screen::unknown, "unknown view, count 0: leash free");
    r.mem.write32(0x10016000 + 0x1D0, kCam, 0);
    r.mem.write32(kBody + 0x564, 6, 0);  // transformed on screen
    test::require(!b.step(r.mem, kBody).hold_leash, "transformed on screen: leash free");
    r.mem.write32(kBody + 0x564, 0, 0);
    test::require(b.step(r.mem, kBody).hold_leash, "normal again: held");
    sb::Bubble n(sb::parse_spec("actobj=4FC,actctrl=28,act=1D4,bubble=4B4,view=10000000,view1=E4,view2=1D0,planes=3D8,out=90"));
    test::require(n.step(r.mem, kBody).hold_leash, "no ride key: on screen held");
    // the ride word unreadable (body + ride wraps to an unmapped address): as if transformed
    sb::Bubble u2(sb::parse_spec(std::string(kSpec) + ",ride=F0000000"));
    test::require(!u2.step(r.mem, kBody).hold_leash, "unreadable ride word: leash free");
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
    for (int i = 0; i < 49; ++i) b.step(r.mem, kBody);
    r.act(0x26);
    b.step(r.mem, kBody);
    r.act(0x21);
    test::require(b.step(r.mem, kBody).count == 1, "a calm frame restarts the count");
}

void test_ride_blocks() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.mem.write32(kBody + 0x564, 6, 0);  // transformed
    r.pos(80, 0);
    for (int i = 0; i < 300; ++i) {
        const auto f = b.step(r.mem, kBody);
        test::require(f.call_fn == 0 && !f.hold_leash, "transformed: no bubble, the leash is the fallback");
    }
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
    test::require(b.bubbles() == 0, "no call, nothing counted");
    r.mem.write32(0x10013000 + 0x4B4, kFn, 0);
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

void test_unknown_while_waiting() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.mem.write32(0x10016000 + 0x1D0, 0, 0);  // no camera
    test::require(b.step(r.mem, kBody).count == 0, "unknown from on screen: no count");
    r.mem.write32(0x10016000 + 0x1D0, kCam, 0);
    r.pos(80, 0);
    for (int i = 0; i < 50; ++i) b.step(r.mem, kBody);
    r.mem.write32(0x10016000 + 0x1D0, 0, 0);  // no camera for a while (cut, load)
    test::require(b.step(r.mem, kBody).count == 51, "unknown while waiting: the clock runs");
    for (uint32_t c = 52; c < 210; ++c) {
        const auto f = b.step(r.mem, kBody);
        test::require(f.call_fn == 0 && f.count == c, "no call without a view");
    }
    test::require(!b.step(r.mem, kBody).hold_leash, "a long unknown run ends the hold");
}

void test_release_frame_pinned() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.mem.write32(0x10013000 + 0x4B4, 0, 0);  // the bubble never takes (no slot)
    r.pos(80, 0);
    for (uint32_t c = 1; c < 210; ++c) test::require(b.step(r.mem, kBody).hold_leash, "held up to out + grace - 1");
    test::require(!b.step(r.mem, kBody).hold_leash, "released at exactly out + grace");
}

void test_calm_cap() {
    Rig r;
    sb::Bubble b(sb::parse_spec(std::string(kSpec) + ",calm_cap=100"));
    r.act(0x6B);  // dead, and the game never revives it
    for (int i = 0; i < 100; ++i) test::require(b.step(r.mem, kBody).hold_leash, "calm: held up to the cap");
    test::require(!b.step(r.mem, kBody).hold_leash, "stuck past the cap: the leash is back");
    r.act(0x14);
    b.step(r.mem, kBody);
    r.act(0x6B);
    test::require(b.step(r.mem, kBody).hold_leash, "a new calm stretch starts again");
    test::require(sb::parse_spec(kSpec).calm_cap == 1800, "default cap 30 s");
}

void test_not_taken() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(80, 0);
    for (int i = 0; i < 89; ++i) b.step(r.mem, kBody);
    test::require(b.step(r.mem, kBody).call_fn == kFn && b.bubbles() == 1, "asked");
    b.not_taken();
    test::require(b.bubbles() == 0, "not issued: not counted");
    test::require(b.step(r.mem, kBody).call_fn == kFn, "asked again the next frame");
    b.not_taken();
    b.not_taken();  // twice: no underflow, no effect
    test::require(b.bubbles() == 0, "not_taken twice");
    test::require(b.step(r.mem, kBody).call_fn == kFn, "and again");
    test::require(b.step(r.mem, kBody).call_fn == 0, "issued: the retry wait holds");
    r.act(0x26);  // taken: the bubble; the wait runs out
    for (int i = 0; i < 70; ++i) b.step(r.mem, kBody);
    b.not_taken();  // nothing pending: no effect
    test::require(b.bubbles() == 1, "not_taken without a pending call changes nothing");
}

void test_level_change() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(80, 0);
    for (int i = 0; i < 89; ++i) b.step(r.mem, kBody);
    r.mem.write32(0x10000000, 0x10018000, 0);  // a new stage object (new level), same body address
    r.mem.write32(0x10018000 + 0xE4, 0x10016000, 0);
    test::require(b.step(r.mem, kBody).count == 1, "a new level counts from zero");
}

void test_new_body_and_reset() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(80, 0);
    for (int i = 0; i < 89; ++i) b.step(r.mem, kBody);
    const uint32_t other = kBody + 0x1000;  // a second body: same act ctrl, also off screen
    r.mem.write32(other + 0x4FC, 0x10011000, 0);
    r.putf(other + 0xAC, 80);
    test::require(b.step(r.mem, other).count == 1, "another body starts from zero");
    for (int i = 0; i < 89; ++i) b.step(r.mem, kBody);
    test::require(b.step(r.mem, kBody).call_fn == kFn, "first bubble");
    b.reset();
    test::require(b.bubbles() == 1, "reset keeps the counter");
    for (int i = 0; i < 89; ++i) test::require(b.step(r.mem, kBody).call_fn == 0, "reset: count from zero, no wait");
    test::require(b.step(r.mem, kBody).call_fn == kFn, "bubble again after reset");
}

} // namespace

// yoshi3p int: calm_act = the egg / revive / dead acts only (not skip acts, not unreadable)
void test_int_calm_act() {
    sb::Bubble b(sb::parse_spec(kSpec));
    test::require(b.calm_act(0x26) && b.calm_act(0x6B) && b.calm_act(0x28), "calm acts");
    test::require(!b.calm_act(0x1F) && !b.calm_act(0x25) && !b.calm_act(0xFFFFFFFFu) && !b.calm_act(0x126), "others not");
}

// yoshi3p int: settling (the level-start spawn) counts as on screen: no count, no call, leash held
void test_int_settle_counts_as_on_screen() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.pos(80, 0);  // off screen
    for (int i = 0; i < 5; ++i) b.step(r.mem, kBody);
    test::require(b.step(r.mem, kBody).count == 6, "counting before the level start");
    for (int i = 0; i < 200; ++i) {
        const auto f = b.step(r.mem, kBody, true);
        test::require(f.call_fn == 0 && f.count == 0 && f.hold_leash && f.screen == sb::Screen::on, "settling: as on screen");
    }
    const auto g = b.step(r.mem, kBody, false);
    test::require(g.count == 1 && g.screen == sb::Screen::off && g.call_fn == 0, "settled: the clock starts at 1");
    r.act(0x26);
    test::require(b.step(r.mem, kBody, true).act == 0x26, "calm acts still read while settling");
}

// reviewfix 01-01: calm_body = the body's act is a calm act (the source's egg / revive, for the follow skip)
void test_calm_body() {
    Rig r;
    sb::Bubble b(sb::parse_spec(kSpec));
    r.act(0x26);
    test::require(b.calm_body(r.mem, kBody), "egg act");
    r.act(0x6B);
    test::require(b.calm_body(r.mem, kBody), "revive act");
    r.act(0x1F);
    test::require(!b.calm_body(r.mem, kBody), "a skip act is not calm");
    r.act(0x14);
    test::require(!b.calm_body(r.mem, kBody), "a normal act");
    r.act(0x26);
    test::require(!b.calm_body(r.mem, 0), "no body");
    r.mem.write32(0x10011000 + 0x28, 0x30000000, 0);  // act ctrl unmapped
    test::require(!b.calm_body(r.mem, kBody), "unreadable act");
    r.mem.write32(kBody + 0x4FC, 0, 0);
    test::require(!b.calm_body(r.mem, kBody), "no act ctrl");
}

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
    test_unknown_while_waiting();
    test_on_screen_holds();
    test_release_frame_pinned();
    test_calm_cap();
    test_not_taken();
    test_level_change();
    test_new_body_and_reset();
    test_int_calm_act();
    test_calm_body();
    test_int_settle_counts_as_on_screen();
    std::puts("shadow_bubble_test: ok");
    return 0;
}

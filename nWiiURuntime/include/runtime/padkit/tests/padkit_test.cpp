// SPDX-License-Identifier: MPL-2.0
// padkit (input-lib) host tests: screen policy, pointer (cursor, click / drag / close, hotspots, mapping, arbiter),
// touch marker + log line, players plan, Session; state-machine walks in odd orders and property / fuzz runs over
// the coordinate mapping, the cursor and the hold / tap timing. Synthetic input only, no game data.
// The same file in NativeU and the SWHD fork (tests/run.sh builds it; NativeU's ctest runs it as padkit_test).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "../padkit.h"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); if (++fails > 40) return 1; } } while (0)
#define CHECKV(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++fails; } } while (0)

static constexpr uint64_t kMs = 1'000'000ull;
static constexpr uint32_t kA = 0x8000, kB = 0x4000, kX = 0x2000, kY = 0x1000, kZR = 0x0040, kL = 0x0020, kStickR = 0x20000,
                          kLeft = 0x0800, kRight = 0x0400, kUp = 0x0200, kDown = 0x0100;
static constexpr float kAspect = 854.0f / 480.0f;

struct Rng {
    uint64_t s;
    uint32_t next() {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        return uint32_t(s >> 16);
    }
    float unit() { return float(next() & 0xFFFFFF) / float(0x1000000); }  // [0, 1)
    float range(float lo, float hi) { return lo + (hi - lo) * unit(); }
    bool chance(float p) { return unit() < p; }
};

using namespace padkit;

static void test_screen() {
    using namespace screen;
    Host handheld;
    handheld.touch = true, handheld.diag_inches = 6.2f, handheld.fullscreen = true;
    Decision d = decide(Policy::automatic, handheld);
    CHECKV(d.touch_direct && !d.controller_pointer && !d.mouse_pointer);
    Host docked = handheld;
    docked.docked = true;
    d = decide(Policy::automatic, docked);
    CHECKV(!d.touch_direct && d.controller_pointer);
    CHECKV(large_screen(docked));   // docked wins over a small reported size (the console reports its own panel)
    Host laptop;
    laptop.mouse = true, laptop.diag_inches = 14.2f;
    d = decide(Policy::automatic, laptop);
    CHECKV(!d.touch_direct && d.mouse_pointer && !d.controller_pointer);
    Host tv = laptop;
    tv.diag_inches = 55.0f;
    d = decide(Policy::automatic, tv);
    CHECKV(d.mouse_pointer && d.controller_pointer);
    Host edge = laptop;
    edge.diag_inches = 20.0f;
    CHECKV(large_screen(edge));
    edge.diag_inches = 19.99f;
    CHECKV(!large_screen(edge));
    CHECKV(large_screen(edge, 15.0f) && !large_screen(tv, 60.0f) && decide(Policy::automatic, tv, 60.0f).controller_pointer == false);
    // unknown size: fullscreen without a touch screen = large; a window = not
    Host unknown;
    unknown.mouse = true, unknown.fullscreen = true;
    CHECKV(large_screen(unknown));
    unknown.fullscreen = false;
    CHECKV(!large_screen(unknown));
    unknown.fullscreen = true, unknown.touch = true;
    CHECKV(!large_screen(unknown));
    unknown.diag_inches = NAN;
    CHECKV(!large_screen(unknown));
    unknown.diag_inches = -5;
    CHECKV(!large_screen(unknown));
    unknown.diag_inches = INFINITY;
    CHECKV(!large_screen(unknown));
    // the word's policy
    CHECKV(decide(Policy::on, handheld).controller_pointer && decide(Policy::on, handheld).touch_direct);
    CHECKV(!decide(Policy::off, docked).controller_pointer && !decide(Policy::off, tv).controller_pointer);
    CHECKV(decide(Policy::off, tv).mouse_pointer);
    Policy p = Policy::off;
    CHECKV(parse_policy("auto", 4, p) && p == Policy::automatic);
    CHECKV(parse_policy("on", 2, p) && p == Policy::on && parse_policy("1", 1, p) && p == Policy::on);
    CHECKV(parse_policy("off", 3, p) && p == Policy::off && parse_policy("0", 1, p) && p == Policy::off);
    CHECKV(!parse_policy("auto", 3, p) && !parse_policy("", 0, p) && !parse_policy("ON", 2, p) && !parse_policy("offf", 4, p));
    Decision a, b;
    CHECKV(a == b && !(a != b));
    b.touch_direct = true;
    CHECKV(a != b);
    b = a, b.mouse_pointer = true;
    CHECKV(a != b);
    b = a, b.controller_pointer = true;
    CHECKV(a != b);

    // Tracker: first sample at once; a change only after 500 ms unbroken; a flap restarts the wait
    Tracker t;
    bool ch = true;
    const Decision hh = decide(Policy::automatic, handheld), dk = decide(Policy::automatic, docked);
    CHECKV(t.update(hh, 1000 * kMs, ch) == hh && !ch);
    CHECKV(t.update(dk, 1100 * kMs, ch) == hh && !ch);
    CHECKV(t.update(dk, 1599 * kMs, ch) == hh && !ch);
    CHECKV(t.update(dk, 1600 * kMs, ch) == dk && ch);
    CHECKV(t.update(dk, 1616 * kMs, ch) == dk && !ch);
    CHECKV(t.update(hh, 2000 * kMs, ch) == dk && !ch);
    CHECKV(t.update(dk, 2300 * kMs, ch) == dk && !ch);   // back before the wait ran out
    CHECKV(t.update(hh, 2400 * kMs, ch) == dk && !ch);   // the wait starts again here
    CHECKV(t.update(hh, 2800 * kMs, ch) == dk && !ch);
    CHECKV(t.update(hh, 2900 * kMs, ch) == hh && ch);
    // a third decision while waiting for a second restarts the wait for the third
    Decision third = dk;
    third.mouse_pointer = true;
    CHECKV(t.update(dk, 3000 * kMs, ch) == hh && !ch);
    CHECKV(t.update(third, 3400 * kMs, ch) == hh && !ch);
    CHECKV(t.update(third, 3600 * kMs, ch) == hh && !ch);
    CHECKV(t.update(third, 3900 * kMs, ch) == third && ch);
    // a clock that goes back restarts the wait, never a change from it
    CHECKV(t.update(hh, 5000 * kMs, ch) == third && !ch);
    CHECKV(t.update(hh, 4000 * kMs, ch) == third && !ch);
    CHECKV(t.update(hh, 4499 * kMs, ch) == third && !ch);
    CHECKV(t.update(hh, 4500 * kMs, ch) == hh && ch);
    Tracker t0;   // settle 0: at once
    CHECKV(t0.update(hh, 0, ch, 0) == hh && !ch && t0.update(dk, 1, ch, 0) == dk && ch);
}

static void test_pointer_words() {
    using pointer::Config;
    Config c;
    CHECKV(pointer::parse("auto", c) && c.enabled && c.policy == screen::Policy::automatic && c.click == kA && c.close == kB &&
           c.recentre == 0 && c.precise == kL && c.dpad && c.fov_deg == 40.0f && c.smooth_ms == 30.0f && c.dead_dps == 1.0f &&
           c.owner == 0 && c.stick_speed == 0.8f && c.snap == 0.04f && !c.invert_x && !c.invert_y);
    CHECKV(pointer::parse("on", c) && c.policy == screen::Policy::on && pointer::parse("1", c) && c.policy == screen::Policy::on);
    CHECKV(pointer::parse("nogyro", c) && c.enabled && c.policy == screen::Policy::off);
    CHECKV(pointer::parse("auto,click=ZR,close=Y,recentre=StickR,precise=ZL,fov=60,smooth=0,dead=3,stick=12,snap=100,invert=xy,owner=2", c) &&
           c.click == kZR && c.close == kY && c.recentre == kStickR && c.precise == 0x80 && c.fov_deg == 60.0f &&
           c.smooth_ms == 0.0f && c.dead_dps == 3.0f && c.stick_speed == 1.2f && c.snap == 0.1f && c.invert_x && c.invert_y && c.owner == 1);
    CHECKV(pointer::parse("on,invert=x", c) && c.invert_x && !c.invert_y);
    CHECKV(pointer::parse("on,invert=y", c) && !c.invert_x && c.invert_y);
    CHECKV(pointer::parse("on,recentre=X,recentre=none,close=none,precise=none", c) && c.recentre == 0 && c.close == 0 && c.precise == 0);
    CHECKV(pointer::parse("on,fov=10", c) && c.fov_deg == 10.0f && pointer::parse("on,fov=120", c) && c.fov_deg == 120.0f);
    CHECKV(pointer::parse("on,smooth=200,dead=20,stick=50,owner=4,stick=0,snap=0,snap=200", c) && c.smooth_ms == 200.0f &&
           c.dead_dps == 20.0f && c.owner == 3 && c.stick_speed == 0.0f && c.snap == 0.2f);
    // the D-pad's buttons can have another job only when the D-pad does not step
    CHECKV(pointer::parse("on,dpad=0,click=Up,close=Down", c) && !c.dpad && c.click == kUp && c.close == kDown);
    CHECKV(pointer::parse("on,dpad=1", c) && c.dpad);
    const char* bad[] = {nullptr, "", "off", "0", "maybe", "auto,", ",auto", "auto,click", "auto,click=", "auto,click=Q",
                         "auto,click=none", "auto,fov=9", "auto,fov=121", "auto,fov=4x", "auto,fov=", "auto,smooth=201",
                         "auto,dead=21", "auto,stick=51", "auto,snap=201", "auto,invert=z", "auto,invert=", "auto,invert=xyx",
                         "auto,owner=0", "auto,owner=5", "auto,speed=3", "auto,click=A,recentre=A", "auto,recentre=Q",
                         "auto,fov=0000040", "auto,fov=-40", "off,click=B", "auto click=B", "AUTO", "auto,,click=B",
                         "auto,click=B,", "auto,=B", "auto,click=B", "auto,close=A", "auto,precise=A", "auto,precise=B",
                         "auto,click=Up", "auto,close=Left", "auto,dpad=2", "auto,dpad=", "auto,recentre=B", "nogyro,close=Q",
                         "auto,precise=Q", "auto,click=L", "nogyros", "nogyr", "auto,c=Y", "auto,clic=Y", "auto,f=50", "auto,sn=10"};
    for (const char* w : bad) {
        c.enabled = true, c.click = 7, c.fov_deg = 7;
        const bool ok = pointer::parse(w, c);
        if (ok || c.enabled || c.click != kA || c.fov_deg != 40.0f) std::printf("FAIL bad pointer word accepted: %s\n", w ? w : "(null)"), ++fails;
    }
    // the pop-up's own word, as the Session reads it (its full test is the pop-up's own: pad_popup_test)
    padpopup::Config pc;
    CHECKV(padpopup::parse("X", pc) && pc.hold_ns == 2000 * kMs && padpopup::parse("X:300", pc) && pc.hold_ns == 300 * kMs &&
           !padpopup::parse("X:299", pc) && padpopup::parse("X:10000", pc) && !padpopup::parse("X:10001", pc));
    {
        // a clock older than the hold's start never toggles
        padpopup::parse("X:300", pc);
        padpopup::Hold h;
        bool t = false;
        h.apply(pc, kX, 5000 * kMs, t);
        h.apply(pc, kX, 4000 * kMs, t);
        CHECKV(!t && h.progress(pc, 4000 * kMs) == 0);
        h.apply(pc, kX, 5300 * kMs, t);
        CHECKV(t);
    }
    // every word
    Words w;
    CHECKV(parse_words("X:2000", "auto,click=A", w) == 0 && w.popup.mask == kX && w.pointer.enabled && w.touch_mark && w.hotspot_count == 0);
    CHECKV(parse_words("X:2000", nullptr, w) == 0 && w.popup.mask == kX && !w.pointer.enabled);
    CHECKV(parse_words("X:2000", "off", w) == 0 && !w.pointer.enabled);
    CHECKV(parse_words("X:2000", "off,click=B", w) == 0 && !w.pointer.enabled);
    CHECKV(parse_words("X:2000", "sideways", w) == 2 && w.popup.mask == kX && !w.pointer.enabled);
    CHECKV(parse_words("Q", "auto", w) == 1 && !w.popup.mask && !w.pointer.enabled);   // no pop-up: no pointer
    CHECKV(parse_words(nullptr, "auto", w) == 0 && !w.popup.mask && !w.pointer.enabled);
    CHECKV(parse_words("0", "", w) == 0 && parse_words("", nullptr, w) == 0);
    CHECKV(parse_words("X:1", "auto,fov=1", w) == 3);
    // the pop-up's own button cannot be the pointer's
    CHECKV(parse_words("A:2000", "auto", w) == 8 && w.popup.mask == kA && !w.pointer.enabled);
    CHECKV(parse_words("B:2000", "auto", w) == 8 && parse_words("L:2000", "auto", w) == 8 && parse_words("Up:2000", "auto", w) == 8);
    CHECKV(parse_words("Up:2000", "auto,dpad=0", w) == 0 && w.pointer.enabled);
    CHECKV(parse_words("StickR:2000", "auto,recentre=StickR", w) == 8);
    CHECKV(parse_words("L:2000", "auto,precise=none", w) == 0 && w.pointer.enabled);
    // hotspots + the mark word
    CHECKV(parse_words("X:2000", "auto", w, "100,100,200,100;500,500,100,100", "0") == 0 && w.hotspot_count == 2 && !w.touch_mark &&
           w.hotspots[1].x == 0.5f && w.hotspots[1].w == 0.1f);
    CHECKV(parse_words("X:2000", "auto", w, "100,100,200", "1") == 4 && w.hotspot_count == 0 && w.touch_mark);
    CHECKV(parse_words("X:2000", nullptr, w, "100,100,200,100") == 0 && w.hotspot_count == 0);   // no pointer: unused
    CHECKV(marker::word_on(nullptr) && marker::word_on("") && marker::word_on("1") && !marker::word_on("0") && marker::word_on("00") && marker::word_on("off"));
}

static int test_hotspots() {
    using pointer::Hotspot;
    Hotspot h[pointer::kMaxHotspots + 1];
    CHECK(pointer::parse_hotspots(nullptr, h, 64) == 0 && pointer::parse_hotspots("", h, 64) == 0);
    CHECK(pointer::parse_hotspots("0,0,1000,1000", h, 64) == 1 && h[0].x == 0 && h[0].y == 0 && h[0].w == 1.0f && h[0].h == 1.0f);
    CHECK(pointer::parse_hotspots("100,200,300,400;500,600,250,125", h, 64) == 2 && h[0].x == 0.1f && h[0].y == 0.2f &&
          h[0].w == 0.3f && h[0].h == 0.4f && h[1].x == 0.5f && h[1].y == 0.6f && h[1].w == 0.25f && h[1].h == 0.125f);
    const char* bad[] = {"1", "1,2,3", "1,2,3,4,5", "1,2,3,4;", ";1,2,3,4", "1,2,3,4;;5,6,7,8", "a,2,3,4", "1,2,3,x", "1 ,2,3,4",
                         "1,2,0,4", "1,2,3,0", "900,0,101,10", "0,900,10,101", "1001,0,1,1", "0,0,1001,1", "-1,2,3,4",
                         "1,2,3,4,", "1,2,3,4 ", "1.5,2,3,4", "0000001,2,3,4", "1,2,3,4;5,6,7", "1 2 3 4", "1,2;3,4", "1,2,3;4", "1;2;3;4"};
    for (const char* w : bad)
        if (pointer::parse_hotspots(w, h, 64) != -1) std::printf("FAIL bad hotspot word accepted: %s\n", w), ++fails;
    CHECK(pointer::parse_hotspots("900,0,100,10", h, 64) == 1 && pointer::parse_hotspots("0,900,10,100", h, 64) == 1);
    CHECK(pointer::parse_hotspots("1,2,3,4;5,6,7,8", h, 1) == -1 && pointer::parse_hotspots("1,2,3,4;5,6,7,8", h, 2) == 2);
    {
        char many[65 * 12 + 1] = {};
        size_t n = 0;
        for (int i = 0; i < 65; ++i) n += size_t(std::snprintf(many + n, sizeof many - n, "%s%d,0,1,1", i ? ";" : "", i));
        CHECK(pointer::parse_hotspots(many, h, 65) == -1);
        *std::strrchr(many, ';') = '\0';
        CHECK(pointer::parse_hotspots(many, h, 65) == 64 && h[63].x == 0.063f);
    }
    // snapping: three controls: a button, a wide slider, a small switch
    const Hotspot hs[3] = {{0.10f, 0.10f, 0.20f, 0.10f}, {0.50f, 0.40f, 0.40f, 0.05f}, {0.10f, 0.80f, 0.05f, 0.05f}};
    float u = 0.2f, v = 0.15f;
    CHECK(pointer::snap_point(hs, 3, 0.04f, kAspect, u, v) == 0 && u == 0.2f && v == 0.15f);   // inside: unchanged
    u = 0.9f, v = 0.45f;
    CHECK(pointer::snap_point(hs, 3, 0.04f, kAspect, u, v) == 1 && u == 0.9f && v == 0.45f);   // on the edge: inside
    u = 0.33f, v = 0.15f;   // 0.03 right of the button: lands just inside its right edge, same height
    CHECK(pointer::snap_point(hs, 3, 0.04f, kAspect, u, v) == 0 && std::fabs(u - (0.30f - 0.004f)) < 1e-5f && v == 0.15f);
    u = 0.345f, v = 0.15f;   // 0.049 from the pulled-in edge: too far
    CHECK(pointer::snap_point(hs, 3, 0.04f, kAspect, u, v) == -1 && u == 0.345f && v == 0.15f);
    // vertical distances count in panel WIDTHS: 0.06 of the height below the slider = 0.034 widths: near enough
    u = 0.7f, v = 0.45f + 0.06f;
    CHECK(pointer::snap_point(hs, 3, 0.04f, kAspect, u, v) == 1 && u == 0.7f && std::fabs(v - (0.45f - 0.001f)) < 1e-5f);
    u = 0.7f, v = 0.45f + 0.08f;   // 0.08 of the height = 0.045 widths: too far
    CHECK(pointer::snap_point(hs, 3, 0.04f, kAspect, u, v) == -1);
    // the nearest of two candidates wins; a corner approach lands in the corner
    const Hotspot two[2] = {{0.10f, 0.10f, 0.10f, 0.10f}, {0.24f, 0.10f, 0.10f, 0.10f}};
    u = 0.225f, v = 0.15f;
    CHECK(pointer::snap_point(two, 2, 0.05f, kAspect, u, v) == 1 && std::fabs(u - 0.242f) < 1e-5f);
    u = 0.215f, v = 0.15f;
    CHECK(pointer::snap_point(two, 2, 0.05f, kAspect, u, v) == 0 && std::fabs(u - 0.198f) < 1e-5f);
    u = 0.09f, v = 0.09f;
    CHECK(pointer::snap_point(two, 2, 0.05f, kAspect, u, v) == 0 && std::fabs(u - 0.102f) < 1e-5f && std::fabs(v - 0.102f) < 1e-5f);
    u = 0.5f, v = 0.5f;
    CHECK(pointer::snap_point(two, 2, 0.0f, kAspect, u, v) == -1 && pointer::snap_point(nullptr, 2, 1, kAspect, u, v) == -1 &&
          pointer::snap_point(two, 0, 1, kAspect, u, v) == -1 && pointer::snap_point(two, 2, 1, 0.0f, u, v) == -1 &&
          pointer::snap_point(two, 2, NAN, kAspect, u, v) == -1 && u == 0.5f && v == 0.5f);
    // the D-pad's jump
    CHECK(pointer::next_hotspot(hs, 3, kAspect, 0.2f, 0.15f, 1, 0) == 1);    // right of the button: the slider
    CHECK(pointer::next_hotspot(hs, 3, kAspect, 0.2f, 0.15f, 0, 1) == 2);    // below it: the switch (straighter than the slider)
    CHECK(pointer::next_hotspot(hs, 3, kAspect, 0.2f, 0.15f, -1, 0) == -1 && pointer::next_hotspot(hs, 3, kAspect, 0.2f, 0.15f, 0, -1) == -1);
    CHECK(pointer::next_hotspot(hs, 3, kAspect, 0.7f, 0.425f, -1, 0) == 0);  // left of the slider: the button (the switch is further down)
    CHECK(pointer::next_hotspot(hs, 3, kAspect, 0.125f, 0.825f, 0, -1) == 0 && pointer::next_hotspot(hs, 3, kAspect, 0.125f, 0.825f, 1, 0) == 1);
    CHECK(pointer::next_hotspot(hs, 3, kAspect, 0.2f, 0.15f, 0, 0) == -1);
    CHECK(pointer::next_hotspot(nullptr, 3, kAspect, 0, 0, 1, 0) == -1 && pointer::next_hotspot(hs, 0, kAspect, 0, 0, 1, 0) == -1 &&
          pointer::next_hotspot(hs, 3, 0, 0, 0, 1, 0) == -1);
    // straighter beats nearer: sideways distance counts double
    const Hotspot st[2] = {{0.25f, 0.70f, 0.10f, 0.10f}, {0.40f, 0.45f, 0.10f, 0.10f}};
    CHECK(pointer::next_hotspot(st, 2, kAspect, 0.1f, 0.5f, 1, 0) == 1);
    // the control the cursor is on is never "next"
    CHECK(pointer::next_hotspot(hs, 1, kAspect, 0.2f, 0.15f, 1, 0) == -1 && pointer::next_hotspot(hs, 1, kAspect, 0.2f, 0.15f, 0, 1) == -1);

    // properties: a snapped point is inside (or on) its control and within the radius of where it was; a point inside
    // a control never moves; with no control within the radius nothing moves; jumps always go strictly ahead and a
    // jump there and back along a row of equal controls returns
    Rng rng{0xA24BAED4963EE407ull};
    for (int i = 0; i < 20000; ++i) {
        Hotspot r[8];
        const int n = 1 + int(rng.next() % 8);
        for (int k = 0; k < n; ++k) {
            r[k].w = rng.range(0.01f, 0.3f), r[k].h = rng.range(0.01f, 0.3f);
            r[k].x = rng.range(0, 1 - r[k].w), r[k].y = rng.range(0, 1 - r[k].h);
        }
        const float radius = rng.range(0, 0.2f), pu = rng.unit(), pv = rng.unit();
        float su = pu, sv = pv;
        const int got = pointer::snap_point(r, n, radius, kAspect, su, sv);
        bool inside_any = false;
        float nearest = 1e9f;
        for (int k = 0; k < n; ++k) {
            const bool in = pu >= r[k].x && pu <= r[k].x + r[k].w && pv >= r[k].y && pv <= r[k].y + r[k].h;
            inside_any |= in;
            const float cu = pu < r[k].x ? r[k].x : (pu > r[k].x + r[k].w ? r[k].x + r[k].w : pu);
            const float cv = pv < r[k].y ? r[k].y : (pv > r[k].y + r[k].h ? r[k].y + r[k].h : pv);
            const float d = std::sqrt((cu - pu) * (cu - pu) + (cv - pv) * (cv - pv) / (kAspect * kAspect));
            if (d < nearest) nearest = d;
        }
        if (inside_any) CHECK(got >= 0 && su == pu && sv == pv);
        if (got >= 0) {
            CHECK(su >= r[got].x - 1e-6f && su <= r[got].x + r[got].w + 1e-6f && sv >= r[got].y - 1e-6f && sv <= r[got].y + r[got].h + 1e-6f);
            const float moved = std::sqrt((su - pu) * (su - pu) + (sv - pv) * (sv - pv) / (kAspect * kAspect));
            CHECK(inside_any || moved <= radius + 1e-5f);
            CHECK(su >= 0 && su <= 1 && sv >= 0 && sv <= 1);
        } else {
            CHECK(su == pu && sv == pv && !inside_any);
            CHECK(nearest > radius - 0.007f);   // (the landing point is up to 2 % of a control inside its edge)
        }
        const int dx = int(rng.next() % 3) - 1, dy = dx ? 0 : (rng.chance(0.5f) ? 1 : -1);
        const int j = pointer::next_hotspot(r, n, kAspect, pu, pv, dx, dy);
        if (j >= 0) {
            const float cu = r[j].x + r[j].w * 0.5f, cv = r[j].y + r[j].h * 0.5f;
            CHECK(dx ? (cu - pu) * float(dx) > 0 : (cv - pv) * float(dy) > 0);
            CHECK(std::fabs(dx ? (cv - pv) / kAspect : cu - pu) <= 2.01f * std::fabs(dx ? cu - pu : (cv - pv) / kAspect));
        } else {
            for (int k = 0; k < n; ++k) {
                const float cu = r[k].x + r[k].w * 0.5f, cv = r[k].y + r[k].h * 0.5f;
                const float ahead = dx ? (cu - pu) * float(dx) : (cv - pv) / kAspect * float(dy);
                const float side = std::fabs(dx ? (cv - pv) / kAspect : cu - pu);
                CHECK(!(ahead > 0.006f && side < 1.99f * ahead));
            }
        }
    }
    const Hotspot row[4] = {{0.1f, 0.4f, 0.1f, 0.1f}, {0.3f, 0.4f, 0.1f, 0.1f}, {0.5f, 0.4f, 0.1f, 0.1f}, {0.7f, 0.4f, 0.1f, 0.1f}};
    for (int k = 0; k < 3; ++k) {
        CHECK(pointer::next_hotspot(row, 4, kAspect, row[k].x + 0.05f, 0.45f, 1, 0) == k + 1);
        CHECK(pointer::next_hotspot(row, 4, kAspect, row[k + 1].x + 0.05f, 0.45f, -1, 0) == k);
    }
    return 0;
}

static pointer::Config ptr_config(const char* word = "on,smooth=0,dead=0") {
    pointer::Config c;
    if (!pointer::parse(word, c)) std::printf("FAIL test word %s\n", word), ++fails;
    return c;
}

static int test_cursor() {
    using pointer::Cursor;
    using pointer::Out;
    using pointer::Sample;
    // off / not on: nothing taken, nothing drawn
    {
        Cursor k;
        pointer::Config off;
        Sample s;
        s.now = 5 * kMs, s.buttons = kA | kB | kUp, s.gyro = true, s.yaw = 1, s.sx = 1;
        Out o = k.step(off, s, true);
        CHECK(o.buttons == (kA | kB | kUp) && !o.down && !o.cursor && !k.active && !o.stick_taken && !o.close);
        const pointer::Config c = ptr_config();
        o = k.step(c, s, false);
        CHECK(o.buttons == (kA | kB | kUp) && !o.down && !o.cursor && !k.active && !o.stick_taken && !o.close);
    }
    // gyro travel: fov degrees of yaw cross the panel's width, whatever the poll rate
    for (const double hz : {30.0, 60.0, 200.0, 1000.0}) {
        Cursor k;
        const pointer::Config c = ptr_config();
        Sample s;
        s.gyro = true;
        s.now = 1000 * kMs;
        Out o = k.step(c, s, true, kAspect);
        CHECK(o.cursor && o.u == 0.5f && o.v == 0.5f);
        s.yaw = 20.0f / 360.0f;   // 20 deg/s for 0.5 s = 10 degrees = a quarter of the 40 degree panel
        const int n = int(0.5 * hz + 0.5);
        for (int i = 1; i <= n; ++i) {
            s.now = 1000 * kMs + uint64_t(double(i) * 1e9 / hz);
            o = k.step(c, s, true, kAspect);
        }
        CHECK(std::fabs(o.u - 0.75f) < 0.004f && std::fabs(o.v - 0.5f) < 1e-6f);
        // pitch: the same turn travels the same DISTANCE, so aspect times as much of the panel's height
        s.yaw = 0, s.pitch = -4.0f / 360.0f;
        const uint64_t t0 = s.now;
        for (int i = 1; i <= n; ++i) {
            s.now = t0 + uint64_t(double(i) * 1e9 / hz);
            o = k.step(c, s, true, kAspect);
        }
        CHECK(std::fabs(o.v - (0.5f - 0.05f * kAspect)) < 0.004f && std::fabs(o.u - 0.75f) < 0.004f);
    }
    // edges: the cursor stops there, and coming back starts at once (the hand is re-centred by the edge)
    {
        Cursor k;
        const pointer::Config c = ptr_config();
        Sample s;
        s.gyro = true, s.now = 0;
        k.step(c, s, true);
        s.yaw = 1.0f, s.pitch = 1.0f;   // 360 deg/s
        Out o;
        for (int i = 1; i <= 60; ++i) s.now = uint64_t(i) * 16 * kMs, o = k.step(c, s, true);
        CHECK(o.u == 1.0f && o.v == 1.0f);
        s.yaw = -20.0f / 360.0f, s.pitch = 0;
        for (int i = 61; i <= 70; ++i) s.now = uint64_t(i) * 16 * kMs, o = k.step(c, s, true);
        CHECK(std::fabs(o.u - (1.0f - 0.16f * 20.0f / 40.0f)) < 0.002f);
        s.yaw = -1.0f, s.pitch = -1.0f;
        for (int i = 71; i <= 140; ++i) s.now = uint64_t(i) * 16 * kMs, o = k.step(c, s, true);
        CHECK(o.u == 0.0f && o.v == 0.0f);
    }
    // invert, dead zone, smoothing, the gyro flag
    {
        Cursor k;
        const pointer::Config c = ptr_config("on,smooth=0,dead=0,invert=xy");
        Sample s;
        s.gyro = true, s.now = 0;
        k.step(c, s, true);
        s.yaw = 0.1f, s.pitch = 0.05f, s.now = 100 * kMs;
        Out o = k.step(c, s, true);
        CHECK(o.u < 0.5f && o.v < 0.5f);
        // the stick is inverted too
        Cursor k2;
        Sample s2;
        s2.now = 0;
        k2.step(c, s2, true);
        s2.sx = 1, s2.sy = 0, s2.now = 100 * kMs;
        o = k2.step(c, s2, true);
        CHECK(o.u < 0.5f);
        s2.sx = 0, s2.sy = 1, s2.now = 200 * kMs;
        o = k2.step(c, s2, true);
        CHECK(o.v > 0.5f);
        const pointer::Config cx = ptr_config("on,smooth=0,dead=0,invert=x");
        Cursor k3;
        Sample s3;
        s3.gyro = true, s3.now = 0;
        k3.step(cx, s3, true);
        s3.yaw = 0.1f, s3.pitch = 0.05f, s3.now = 100 * kMs;
        o = k3.step(cx, s3, true);
        CHECK(o.u < 0.5f && o.v > 0.5f);
    }
    {
        Cursor k;
        const pointer::Config c = ptr_config("on,smooth=0,dead=2");
        Sample s;
        s.gyro = true, s.now = 0;
        k.step(c, s, true);
        Out o;
        s.yaw = 1.9f / 360.0f, s.pitch = 0.5f / 360.0f;   // 1.96 deg/s: drift
        for (int i = 1; i <= 600; ++i) s.now = uint64_t(i) * 16 * kMs, o = k.step(c, s, true);
        CHECK(o.u == 0.5f && o.v == 0.5f);
        s.yaw = 2.2f / 360.0f, s.pitch = 0;   // just over the dead zone: slow, starting from zero at its edge
        const uint64_t t0 = s.now;
        for (int i = 1; i <= 100; ++i) s.now = t0 + uint64_t(i) * 10 * kMs, o = k.step(c, s, true);
        CHECK(o.u > 0.5f && std::fabs(o.u - (0.5f + 0.2f / 40.0f)) < 0.0005f);
        // gyro not in use (the screen's policy, or no sensor): its readings move nothing
        Cursor n;
        Sample q;
        q.now = 0;
        n.step(c, q, true);
        q.yaw = 1, q.pitch = 1, q.now = 100 * kMs;
        o = n.step(c, q, true);
        CHECK(o.u == 0.5f && o.v == 0.5f && o.cursor);
    }
    {
        // smoothing: the filtered rate reaches 63 % of a step after one time constant, and the travel lags behind
        Cursor k, raw;
        const pointer::Config c = ptr_config("on,smooth=100,dead=0"), c0 = ptr_config();
        Sample s;
        s.gyro = true, s.now = 0;
        k.step(c, s, true), raw.step(c0, s, true);
        s.yaw = 0.1f;
        Out o, r;
        for (int i = 1; i <= 100; ++i) s.now = uint64_t(i) * kMs, o = k.step(c, s, true), r = raw.step(c0, s, true);
        CHECK(std::fabs(k.fy - 0.1f * 0.632f) < 0.002f);
        CHECK(o.u > 0.5f && o.u < r.u && std::fabs((o.u - 0.5f) / (r.u - 0.5f) - 0.368f) < 0.02f);
        // the filter is emptied when the gyro goes out of use
        s.gyro = false, s.now = 101 * kMs;
        k.step(c, s, true);
        CHECK(k.fy == 0 && k.fp == 0);
    }
    // a stalled poll (2 s gap) moves like 100 ms, a clock going back moves nothing
    {
        Cursor k;
        const pointer::Config c = ptr_config();
        Sample s;
        s.gyro = true, s.now = 10000 * kMs;
        k.step(c, s, true);
        s.yaw = 20.0f / 360.0f, s.now = 12000 * kMs;
        Out o = k.step(c, s, true);
        CHECK(std::fabs(o.u - (0.5f + 2.0f / 40.0f)) < 1e-4f);
        s.now = 11000 * kMs;
        const float before = o.u;
        o = k.step(c, s, true);
        CHECK(o.u == before);
        s.now = 11016 * kMs;   // 16 ms on from there
        o = k.step(c, s, true);
        CHECK(std::fabs(o.u - (before + 0.016f * 20.0f / 40.0f)) < 1e-4f);
        s.now = 12016 * kMs;
        o = k.step(c, s, true);
        s.now = 12116 * kMs;   // exactly 100 ms: not capped
        const float b2 = o.u;
        o = k.step(c, s, true);
        CHECK(std::fabs(o.u - (b2 + 0.1f * 20.0f / 40.0f)) < 1e-4f);
    }
    // click: withheld from the game, touch down where the cursor is; the gyro frozen for the press; drag; release
    {
        Cursor k;
        const pointer::Config c = ptr_config();
        Sample s;
        s.gyro = true, s.now = 0, s.buttons = kY;
        Out o = k.step(c, s, true);
        CHECK(o.buttons == kY && !o.down);
        s.now = 16 * kMs, s.buttons = kA | kY;
        o = k.step(c, s, true);
        CHECK(o.buttons == kY && o.down && o.u == 0.5f && o.v == 0.5f);
        s.yaw = 0.5f;   // the hand shakes on the press: nothing moves for 80 ms
        s.now = 50 * kMs, o = k.step(c, s, true);
        CHECK(o.down && o.u == 0.5f);
        s.now = 95 * kMs, o = k.step(c, s, true);
        CHECK(o.down && o.u == 0.5f);
        s.yaw = 20.0f / 360.0f;   // then the held click drags
        s.now = 96 * kMs, o = k.step(c, s, true);
        CHECK(o.down && o.u > 0.5f && o.u < 0.501f);   // (96 is the first poll past the freeze: 1 ms of travel)
        s.now = 196 * kMs, o = k.step(c, s, true);
        CHECK(o.down && o.u > 0.54f && o.u < 0.56f);
        s.buttons = kY, s.now = 212 * kMs;
        o = k.step(c, s, true);
        CHECK(!o.down && o.buttons == kY && o.cursor);
        // the stick is deliberate: it is not frozen by a press
        Cursor k2;
        Sample s2;
        s2.now = 0;
        k2.step(c, s2, true);
        s2.buttons = kA, s2.sx = 1, s2.now = 16 * kMs;
        o = k2.step(c, s2, true);
        s2.now = 66 * kMs;
        o = k2.step(c, s2, true);
        CHECK(o.down && o.u > 0.53f);
    }
    {
        // a tap shorter than a guest frame still reaches the game as a 50 ms touch
        Cursor k;
        const pointer::Config c = ptr_config();
        Sample s;
        s.now = 1000 * kMs;
        k.step(c, s, true);
        s.now = 1001 * kMs, s.buttons = kA;
        Out o = k.step(c, s, true);
        CHECK(o.down);
        s.now = 1002 * kMs, s.buttons = 0;
        o = k.step(c, s, true);
        CHECK(o.down);
        s.now = 1050 * kMs, o = k.step(c, s, true);
        CHECK(o.down);
        s.now = 1051 * kMs, o = k.step(c, s, true);
        CHECK(!o.down);
        // a second press inside the first's minimum joins it; the touch then follows the button
        s.now = 1100 * kMs, s.buttons = kA, o = k.step(c, s, true);
        CHECK(o.down);
        s.now = 1101 * kMs, s.buttons = 0, o = k.step(c, s, true);
        s.now = 1120 * kMs, s.buttons = kA, o = k.step(c, s, true);
        CHECK(o.down);
        s.now = 1400 * kMs, o = k.step(c, s, true);
        CHECK(o.down);
        s.now = 1401 * kMs, s.buttons = 0, o = k.step(c, s, true);
        CHECK(!o.down);
        // the clock goes back during a touch: never stuck, it ends once the minimum has passed from there
        s.now = 2000 * kMs, s.buttons = kA, o = k.step(c, s, true);
        CHECK(o.down);
        s.now = 1500 * kMs, s.buttons = 0, o = k.step(c, s, true);
        CHECK(o.down);
        s.now = 1549 * kMs, o = k.step(c, s, true);
        CHECK(o.down);
        s.now = 1550 * kMs, o = k.step(c, s, true);
        CHECK(!o.down);
    }
    {
        // buttons held when the pointer comes up are not presses; held when it goes away they stay withheld
        Cursor k;
        const pointer::Config c = ptr_config();
        Sample s;
        s.now = 0, s.buttons = kA | kB | kRight;
        Out o = k.step(c, s, true);
        CHECK(!o.down && !o.close && o.buttons == 0 && o.u == 0.5f);
        s.now = 500 * kMs, o = k.step(c, s, true);
        CHECK(!o.down && !o.close && o.u == 0.5f);   // (no D-pad repeat from a direction that was never pressed here)
        s.buttons = 0, s.now = 516 * kMs, o = k.step(c, s, true);
        s.buttons = kA, s.now = 532 * kMs, o = k.step(c, s, true);
        CHECK(o.down);
        // the pointer goes away mid-drag: the panel is let go at once; A is NOT the game's until it is let go
        s.now = 548 * kMs, o = k.step(c, s, false);
        CHECK(!o.down && !o.cursor && o.buttons == 0);
        s.buttons = kA | kY, s.now = 564 * kMs, o = k.step(c, s, false);
        CHECK(o.buttons == kY);
        s.buttons = kY, s.now = 580 * kMs, o = k.step(c, s, false);
        s.buttons = kA | kY, s.now = 596 * kMs, o = k.step(c, s, false);
        CHECK(o.buttons == (kA | kY));   // a new press is the game's
        // back up with A held: not a click, cursor in the middle again
        s.now = 612 * kMs, o = k.step(c, s, true);
        CHECK(!o.down && o.cursor && o.u == 0.5f && o.buttons == kY);
        // a button pressed while it was down and never part of the pointer passes at once when the pointer goes
        s.buttons = kY | kZR, s.now = 628 * kMs, o = k.step(c, s, false);
        CHECK(o.buttons == (kY | kZR));
        // a button of the pointer's pressed AFTER it went is the game's (only the ones held across are withheld)
        s.buttons = kB, s.now = 644 * kMs, o = k.step(c, s, false);
        CHECK(o.buttons == kB);
        // every time the pointer comes up the cursor starts in the middle (nothing is kept from the last time)
        s.buttons = 0, s.now = 700 * kMs, k.step(c, s, true);
        s.sx = 1, s.now = 800 * kMs, o = k.step(c, s, true);
        CHECK(o.u > 0.55f);
        s.sx = 0, s.now = 816 * kMs, k.step(c, s, false);
        s.now = 832 * kMs, o = k.step(c, s, true);
        CHECK(o.u == 0.5f && o.v == 0.5f);
    }
    {
        // close: once per press, withheld; recentre: on the press, withheld; held does not pin the cursor
        Cursor k;
        const pointer::Config c = ptr_config("on,smooth=0,dead=0,recentre=StickR");
        Sample s;
        s.gyro = true, s.now = 0;
        k.step(c, s, true);
        s.yaw = 0.2f, s.now = 100 * kMs;
        Out o = k.step(c, s, true);
        CHECK(o.u > 0.6f && !o.close);
        s.yaw = 0, s.buttons = kStickR | kY, s.now = 116 * kMs;
        o = k.step(c, s, true);
        CHECK(o.u == 0.5f && o.v == 0.5f && o.buttons == kY);
        s.yaw = 0.2f, s.now = 216 * kMs;
        o = k.step(c, s, true);
        CHECK(o.u > 0.6f && o.buttons == kY);
        s.now = 316 * kMs;
        o = k.step(c, s, true);
        CHECK(o.u > 0.8f);   // still held: the cursor keeps moving
        s.buttons = kB | kY, s.now = 232 * kMs;
        o = k.step(c, s, true);
        CHECK(o.close && o.buttons == kY);
        s.now = 248 * kMs, o = k.step(c, s, true);
        CHECK(!o.close && o.buttons == kY);
        s.buttons = kY, s.now = 264 * kMs, o = k.step(c, s, true);
        s.buttons = kB, s.now = 280 * kMs, o = k.step(c, s, true);
        CHECK(o.close);
        // close=none: B is the game's
        const pointer::Config nc = ptr_config("on,close=none");
        Cursor k2;
        Sample s2;
        s2.now = 0;
        k2.step(nc, s2, true);
        s2.buttons = kB, s2.now = 16 * kMs;
        o = k2.step(nc, s2, true);
        CHECK(!o.close && o.buttons == kB);
    }
    {
        // the right stick: always the cursor's past its dead zone (y up = cursor up), speed = square of the push,
        // 4x slower with the precision button (which still reaches the game)
        Cursor k;
        const pointer::Config c = ptr_config();
        Sample s;
        s.now = 0;
        k.step(c, s, true, kAspect);
        s.sx = 1.0f, s.sy = 0, s.now = 100 * kMs;
        Out o = k.step(c, s, true, kAspect);
        CHECK(o.stick_taken && std::fabs(o.u - 0.58f) < 1e-4f && o.v == 0.5f);
        s.sx = 0, s.sy = 1.0f, s.now = 200 * kMs;
        o = k.step(c, s, true, kAspect);
        CHECK(o.stick_taken && std::fabs(o.v - (0.5f - 0.08f * kAspect)) < 1e-4f && std::fabs(o.u - 0.58f) < 1e-4f);
        // half way between the dead zone and full: a quarter of the speed
        const float half = pointer::kStickDead + (1 - pointer::kStickDead) * 0.5f;
        s.sx = half, s.sy = 0, s.now = 300 * kMs;
        const float u0 = o.u;
        o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - (u0 + 0.02f)) < 1e-4f);
        // precision
        s.sx = 1.0f, s.buttons = kL, s.now = 400 * kMs;
        const float u1 = o.u;
        o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - (u1 + 0.02f)) < 1e-4f && o.buttons == kL);
        // inside the dead zone it is the game's
        s.buttons = 0, s.sx = 0.1f, s.sy = -0.1f, s.now = 500 * kMs;
        const float u2 = o.u;
        o = k.step(c, s, true, kAspect);
        CHECK(!o.stick_taken && o.u == u2);
        s.sx = 0.1499f, s.sy = 0, s.now = 600 * kMs;
        CHECK(!k.step(c, s, true, kAspect).stick_taken);
        // a diagonal at full push moves at the same speed as a straight push (the direction is normalised)
        s.sx = 0.8f, s.sy = 0.8f, s.now = 700 * kMs;
        o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - (u2 + 0.08f * 0.70710678f)) < 1e-4f);
        // with the gyro in use the stick still moves it (they mix)
        Cursor g;
        Sample q;
        q.gyro = true, q.now = 0;
        g.step(c, q, true, kAspect);
        q.sx = 1.0f, q.yaw = 20.0f / 360.0f, q.now = 100 * kMs;
        o = g.step(c, q, true, kAspect);
        CHECK(o.stick_taken && std::fabs(o.u - (0.5f + 0.08f + 0.05f)) < 1e-4f);
        // stick=0: the stick stays the game's
        const pointer::Config nostick = ptr_config("on,stick=0");
        Cursor n;
        Sample z;
        z.now = 0;
        n.step(nostick, z, true);
        z.sx = 1, z.now = 100 * kMs;
        o = n.step(nostick, z, true);
        CHECK(!o.stick_taken && o.u == 0.5f);
    }
    {
        // D-pad: a step per press (1/16 of the width; the same distance vertically), repeat after 300 ms every 80 ms
        Cursor k;
        const pointer::Config c = ptr_config();
        Sample s;
        s.now = 0;
        k.step(c, s, true, kAspect);
        s.buttons = kRight | kY, s.now = 16 * kMs;
        Out o = k.step(c, s, true, kAspect);
        CHECK(o.buttons == kY && std::fabs(o.u - 0.5625f) < 1e-6f && o.v == 0.5f);
        s.now = 300 * kMs, o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - 0.5625f) < 1e-6f);
        s.now = 316 * kMs, o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - 0.625f) < 1e-6f);
        s.now = 380 * kMs, o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - 0.625f) < 1e-6f);
        s.now = 396 * kMs, o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - 0.6875f) < 1e-6f);
        s.buttons = 0, s.now = 400 * kMs, o = k.step(c, s, true, kAspect);
        s.buttons = kUp, s.now = 416 * kMs, o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.v - (0.5f - 0.0625f * kAspect)) < 1e-6f && std::fabs(o.u - 0.6875f) < 1e-6f);
        s.buttons = kUp | kLeft, s.now = 432 * kMs, o = k.step(c, s, true, kAspect);   // Left joins Up: only Left steps
        CHECK(std::fabs(o.v - (0.5f - 0.0625f * kAspect)) < 1e-6f && std::fabs(o.u - 0.625f) < 1e-6f);
        s.buttons = kLeft, s.now = 448 * kMs, o = k.step(c, s, true, kAspect);          // Up let go: no step
        CHECK(std::fabs(o.v - (0.5f - 0.0625f * kAspect)) < 1e-6f && std::fabs(o.u - 0.625f) < 1e-6f);
        s.buttons = kDown, s.now = 464 * kMs, o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.v - 0.5f) < 1e-6f && std::fabs(o.u - 0.625f) < 1e-6f);
        s.buttons = 0, s.now = 480 * kMs, o = k.step(c, s, true, kAspect);
        s.buttons = kDown | kRight, s.now = 496 * kMs, o = k.step(c, s, true, kAspect);  // both at once: a diagonal
        CHECK(std::fabs(o.v - (0.5f + 0.0625f * kAspect)) < 1e-6f && std::fabs(o.u - 0.6875f) < 1e-6f);
        s.now = 796 * kMs, o = k.step(c, s, true, kAspect);                              // ... which repeats as one
        CHECK(std::fabs(o.v - (0.5f + 0.125f * kAspect)) < 1e-6f && std::fabs(o.u - 0.75f) < 1e-6f);
        // a clock read out of order is no time: the repeat is not early, not lost
        s.buttons = 0, s.now = 800 * kMs, o = k.step(c, s, true, kAspect);
        s.buttons = kLeft, s.now = 900 * kMs, o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - 0.6875f) < 1e-6f);
        s.now = 890 * kMs, o = k.step(c, s, true, kAspect);
        s.now = 1199 * kMs, o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - 0.6875f) < 1e-6f);
        s.now = 1200 * kMs, o = k.step(c, s, true, kAspect);
        CHECK(std::fabs(o.u - 0.625f) < 1e-6f);
        {
            // (review) a tap whose release is read with a slightly older clock still lasts its minimum
            Cursor j;
            Sample y;
            y.now = 1000 * kMs, j.step(c, y, true);
            y.buttons = kA, y.now = 1016 * kMs;
            CHECK(j.step(c, y, true).down);
            y.buttons = 0, y.now = 1015 * kMs;
            CHECK(j.step(c, y, true).down);
            y.now = 1065 * kMs;
            CHECK(j.step(c, y, true).down);     // 49 ms since the press: the read out of order is not counted twice
            y.now = 1066 * kMs;
            CHECK(!j.step(c, y, true).down);
            // (review 2) ... nor does it end early when the release itself is read far out of order
            y.buttons = kA, y.now = 1116 * kMs;
            CHECK(j.step(c, y, true).down);
            y.buttons = 0, y.now = 1060 * kMs;
            CHECK(j.step(c, y, true).down);
            y.now = 1118 * kMs;
            CHECK(j.step(c, y, true).down);
            y.now = 1166 * kMs;
            CHECK(!j.step(c, y, true).down);
            // a clock that jumps far back cannot keep the touch: time counts on from there
            y.buttons = kA, y.now = 1100 * kMs, j.step(c, y, true);
            y.buttons = 0, y.now = 5 * kMs;
            CHECK(j.step(c, y, true).down);
            y.now = 55 * kMs;
            CHECK(!j.step(c, y, true).down);
        }
        // dpad=0: the D-pad is the game's
        const pointer::Config nd = ptr_config("on,dpad=0");
        Cursor n;
        Sample z;
        z.now = 0;
        n.step(nd, z, true);
        z.buttons = kRight, z.now = 16 * kMs;
        o = n.step(nd, z, true);
        CHECK(o.buttons == kRight && o.u == 0.5f);
    }
    {
        // hotspots: the D-pad jumps control to control (no free steps), a press near a control lands on it
        const pointer::Hotspot hs[3] = {{0.10f, 0.10f, 0.20f, 0.10f}, {0.60f, 0.45f, 0.30f, 0.10f}, {0.10f, 0.80f, 0.05f, 0.05f}};
        Cursor k;
        const pointer::Config c = ptr_config();
        Sample s;
        s.now = 0;
        k.step(c, s, true, kAspect, hs, 3);
        s.buttons = kRight, s.now = 16 * kMs;
        Out o = k.step(c, s, true, kAspect, hs, 3);
        CHECK(o.hotspot == 1 && std::fabs(o.u - 0.75f) < 1e-6f && std::fabs(o.v - 0.5f) < 1e-6f);
        s.buttons = 0, s.now = 32 * kMs, o = k.step(c, s, true, kAspect, hs, 3);
        CHECK(o.hotspot == -1);
        s.buttons = kRight, s.now = 48 * kMs, o = k.step(c, s, true, kAspect, hs, 3);   // nothing further right: stays
        CHECK(o.hotspot == -1 && std::fabs(o.u - 0.75f) < 1e-6f);
        s.buttons = 0, s.now = 64 * kMs, k.step(c, s, true, kAspect, hs, 3);
        s.buttons = kLeft, s.now = 80 * kMs, o = k.step(c, s, true, kAspect, hs, 3);
        CHECK(o.hotspot == 0 && std::fabs(o.u - 0.20f) < 1e-6f && std::fabs(o.v - 0.15f) < 1e-6f);
        s.buttons = kLeft | kUp, s.now = 96 * kMs, o = k.step(c, s, true, kAspect, hs, 3);   // a diagonal: no jump
        CHECK(o.hotspot == -1 && std::fabs(o.u - 0.20f) < 1e-6f);
        // a diagonal from the slider, where "left" alone would jump: still no jump
        k.u = 0.75f, k.v = 0.5f;
        s.buttons = 0, s.now = 100 * kMs, k.step(c, s, true, kAspect, hs, 3);
        s.buttons = kLeft | kUp, s.now = 104 * kMs, o = k.step(c, s, true, kAspect, hs, 3);
        CHECK(o.hotspot == -1 && o.u == 0.75f && o.v == 0.5f);
        k.u = 0.20f, k.v = 0.15f;
        // move just off the button with the stick, then click: the press lands on the button
        s.buttons = 0, s.now = 112 * kMs, k.step(c, s, true, kAspect, hs, 3);
        k.u = 0.32f, k.v = 0.15f;
        s.buttons = kA, s.now = 128 * kMs, o = k.step(c, s, true, kAspect, hs, 3);
        CHECK(o.down && o.hotspot == 0 && std::fabs(o.u - 0.296f) < 1e-5f && o.v == 0.15f);
        // dragging off the control is free (a slider's drag is not pulled back)
        s.sx = 1, s.now = 228 * kMs, o = k.step(c, s, true, kAspect, hs, 3);
        CHECK(o.down && o.hotspot == -1 && std::fabs(o.u - 0.376f) < 1e-4f);
        // a press far from every control lands where the cursor is
        s.buttons = 0, s.sx = 0, s.now = 300 * kMs, k.step(c, s, true, kAspect, hs, 3);
        k.u = 0.5f, k.v = 0.9f;
        s.buttons = kA, s.now = 316 * kMs, o = k.step(c, s, true, kAspect, hs, 3);
        CHECK(o.down && o.hotspot == -1 && o.u == 0.5f && o.v == 0.9f);
    }
    {
        // the mouse / finger places the cursor (only while the pointer is up; bad numbers are ignored)
        Cursor k;
        const pointer::Config c = ptr_config();
        k.place(0.9f, 0.9f);
        CHECK(k.u == 0.5f);
        Sample s;
        s.now = 0;
        k.step(c, s, true);
        k.place(0.9f, 0.1f);
        CHECK(k.u == 0.9f && k.v == 0.1f);
        k.place(NAN, 0.2f), k.place(0.2f, INFINITY);
        CHECK(k.u == 0.9f && k.v == 0.1f);
        k.place(7, -7);
        CHECK(k.u == 1.0f && k.v == 0.0f);
    }
    {
        // a bad aspect falls back to the GamePad's
        Cursor a, b;
        const pointer::Config c = ptr_config();
        Sample s;
        s.gyro = true, s.now = 0;
        a.step(c, s, true, kAspect), b.step(c, s, true, NAN);
        s.pitch = 0.05f, s.now = 50 * kMs;
        const Out oa = a.step(c, s, true, kAspect), ob = b.step(c, s, true, 0.0f);
        CHECK(oa.v == ob.v && oa.v > 0.5f);
        Cursor d;
        s.now = 0, s.pitch = 0;
        d.step(c, s, true, -2.0f);
        s.pitch = 0.05f, s.now = 50 * kMs;
        CHECK(d.step(c, s, true, INFINITY).v == oa.v);
    }
    return 0;
}

static int test_mapping() {
    using pointer::Rect;
    float u = -1, v = -1;
    const Rect panel{128, 72, 1024, 576};
    CHECK(pointer::map_to_panel(panel, 128, 72, u, v) && u == 0.0f && v == 0.0f);
    CHECK(pointer::map_to_panel(panel, 640, 360, u, v) && u == 0.5f && v == 0.5f);
    CHECK(pointer::map_to_panel(panel, 1151.9f, 647.9f, u, v) && u > 0.999f && u < 1.0f && v > 0.999f && v < 1.0f);
    u = v = 7;
    CHECK(!pointer::map_to_panel(panel, 1152, 360, u, v) && u == 7 && v == 7);   // the right edge is outside
    CHECK(!pointer::map_to_panel(panel, 640, 648, u, v) && !pointer::map_to_panel(panel, 127.9f, 360, u, v) &&
          !pointer::map_to_panel(panel, 640, 71.9f, u, v));
    // a drag that left the panel is pinned to its edge
    CHECK(pointer::map_to_panel(panel, 2000, -50, u, v, true) && u == 1.0f && v == 0.0f);
    CHECK(pointer::map_to_panel(panel, 0, 900, u, v, true) && u == 0.0f && v == 1.0f);
    // no panel / bad numbers
    CHECK(!pointer::map_to_panel(Rect{}, 0, 0, u, v, true) && !pointer::map_to_panel(Rect{0, 0, -5, 5}, 0, 0, u, v, true) &&
          !pointer::map_to_panel(Rect{0, 0, 5, -5}, 0, 0, u, v, true) && !pointer::map_to_panel(Rect{0, 0, 5, 0}, 0, 0, u, v, true));
    CHECK(!pointer::map_to_panel(panel, NAN, 100, u, v, true) && !pointer::map_to_panel(panel, 100, INFINITY, u, v, true));
    CHECK(!pointer::map_to_panel(Rect{NAN, 0, 5, 5}, 1, 1, u, v, true) && !pointer::map_to_panel(Rect{0, 0, INFINITY, 5}, 1, 1, u, v, true) &&
          !pointer::map_to_panel(Rect{0, INFINITY, 5, 5}, 1, 1, u, v, true) && !pointer::map_to_panel(Rect{0, 0, 5, NAN}, 1, 1, u, v, true) &&
          !pointer::map_to_panel(Rect{0, 0, 5, INFINITY}, 1, 1, u, v, true) && !pointer::map_to_panel(Rect{INFINITY, 0, 5, 5}, 1, 1, u, v, true));

    // (coordinator 12-31) a touch at screen point P on the popped rectangle reaches the guest at the expected panel
    // coordinate: 80 % of the window, centred, the GamePad's aspect kept; handheld 1280x720 and docked / TV sizes
    struct Case { float ww, wh; } const sizes[] = {{1280, 720}, {1920, 1080}, {3840, 2160}, {1512, 982}, {800, 900}, {2560, 1080}};
    for (const Case& z : sizes) {
        const padpopup::Rect pr = padpopup::popped_rect(854, 480, z.ww, z.wh);
        const Rect popped{pr.x, pr.y, pr.w, pr.h};
        // the rectangle itself: aspect kept, centred, 80 % of the binding side
        CHECK(std::fabs(pr.w / pr.h - kAspect) < 1e-4f);
        CHECK(std::fabs(pr.x + pr.w / 2 - z.ww / 2) < 0.01f && std::fabs(pr.y + pr.h / 2 - z.wh / 2) < 0.01f);
        CHECK((std::fabs(pr.w - z.ww * 0.8f) < 0.01f && pr.h <= z.wh * 0.8f + 0.01f) || (std::fabs(pr.h - z.wh * 0.8f) < 0.01f && pr.w <= z.ww * 0.8f + 0.01f));
        // the centre of the window = the centre of the panel = raw 2048, 2048
        uint16_t gx = 0, gy = 0;
        CHECK(pointer::map_to_panel(popped, z.ww / 2, z.wh / 2, u, v) && std::fabs(u - 0.5f) < 1e-5f && std::fabs(v - 0.5f) < 1e-5f);
        pointer::to_vpad_raw(u, v, gx, gy);
        CHECK(gx == 2048 && gy == 2048);
        // the corners of the drawn panel = the corners of the GamePad (raw y runs bottom to top: 4095 at the top)
        CHECK(pointer::map_to_panel(popped, pr.x, pr.y, u, v) && u == 0 && v == 0);
        pointer::to_vpad_raw(u, v, gx, gy);
        CHECK(gx == 0 && gy == 4095);
        CHECK(pointer::map_to_panel(popped, pr.x + pr.w - 0.01f, pr.y + pr.h - 0.01f, u, v));
        pointer::to_vpad_raw(u, v, gx, gy);
        CHECK(gx == 4095 && gy == 1);
        // a quarter in from the left, three quarters down
        CHECK(pointer::map_to_panel(popped, pr.x + pr.w * 0.25f, pr.y + pr.h * 0.75f, u, v) && std::fabs(u - 0.25f) < 1e-4f && std::fabs(v - 0.75f) < 1e-4f);
        pointer::to_vpad_raw(u, v, gx, gy);
        CHECK(std::abs(int(gx) - 1024) <= 1 && std::abs(int(gy) - 1025) <= 1);
        // just outside the drawn panel (the TV picture around it): not a GamePad touch
        CHECK(!pointer::map_to_panel(popped, pr.x - 1, z.wh / 2, u, v) && !pointer::map_to_panel(popped, pr.x + pr.w + 1, z.wh / 2, u, v) &&
              !pointer::map_to_panel(popped, z.ww / 2, pr.y - 1, u, v) && !pointer::map_to_panel(popped, z.ww / 2, pr.y + pr.h + 1, u, v));
    }
    {
        // the handheld numbers by hand: 1280x720 -> the panel is 1024 x 575.55 at (128, 72.22)
        const padpopup::Rect pr = padpopup::popped_rect(854, 480, 1280, 720);
        CHECK(std::fabs(pr.x - 128.0f) < 0.01f && std::fabs(pr.w - 1024.0f) < 0.01f && std::fabs(pr.h - 1024.0f * 480 / 854) < 0.01f &&
              std::fabs(pr.y - (720 - 1024.0f * 480 / 854) / 2) < 0.01f);
        // docked 1920x1080: 1536 x 863.3 at (192, 108.3)
        const padpopup::Rect pd = padpopup::popped_rect(854, 480, 1920, 1080);
        CHECK(std::fabs(pd.x - 192.0f) < 0.01f && std::fabs(pd.w - 1536.0f) < 0.01f && std::fabs(pd.y - (1080 - 1536.0f * 480 / 854) / 2) < 0.01f);
        // a tall window: the width binds; a very wide one: the height binds
        const padpopup::Rect pt = padpopup::popped_rect(854, 480, 800, 900), pw = padpopup::popped_rect(854, 480, 2560, 1080);
        CHECK(std::fabs(pt.w - 640.0f) < 0.01f && std::fabs(pw.h - 864.0f) < 0.01f && std::fabs(pw.w - 864.0f * 854 / 480) < 0.01f);
    }
    // raw GamePad values: x 0..4095, y 4095 at the top down to 1 (the Mac mouse path's numbers)
    uint16_t x = 9, y = 9;
    pointer::to_vpad_raw(0, 0, x, y);
    CHECK(x == 0 && y == 4095);
    pointer::to_vpad_raw(1, 1, x, y);
    CHECK(x == 4095 && y == 1);
    pointer::to_vpad_raw(0.5f, 0.5f, x, y);
    CHECK(x == 2048 && y == 2048);
    pointer::to_vpad_raw(-3, 7, x, y);
    CHECK(x == 0 && y == 1);
    pointer::to_vpad_raw(NAN, NAN, x, y);
    CHECK(x == 0 && y == 4095);
    CHECK(pointer::clamp01(NAN) == 0 && pointer::clamp01(-1) == 0 && pointer::clamp01(2) == 1 && pointer::clamp01(0.25f) == 0.25f &&
          pointer::clamp01(0) == 0 && pointer::clamp01(1) == 1);
    CHECK(pointer::finite01(0) && pointer::finite01(1) && !pointer::finite01(1.001f) && !pointer::finite01(-0.001f) && !pointer::finite01(NAN));
    CHECK(pointer::sane(NAN, 5) == 0 && pointer::sane(INFINITY, 5) == 0 && pointer::sane(9, 5) == 5 && pointer::sane(-9, 5) == -5 && pointer::sane(2, 5) == 2);

    // property: every point inside maps into [0,1) and back to itself; every point outside is refused, or pinned to
    // the nearest edge when dragging; u, v are monotonic in x, y
    Rng rng{0x9E3779B97F4A7C15ull};
    for (int i = 0; i < 20000; ++i) {
        const Rect r{rng.range(-500, 2000), rng.range(-500, 2000), rng.range(0.5f, 3000), rng.range(0.5f, 3000)};
        const float px = rng.range(-1000, 5500), py = rng.range(-1000, 5500);
        float mu = 9, mv = 9;
        const bool inside = px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h;
        const bool got = pointer::map_to_panel(r, px, py, mu, mv);
        // (float rounding at the edges: a point within one part in 1e5 of an edge may fall either way)
        const float eu = (px - r.x) / r.w, ev = (py - r.y) / r.h;
        const bool edge = std::fabs(eu) < 1e-5f || std::fabs(eu - 1) < 1e-5f || std::fabs(ev) < 1e-5f || std::fabs(ev - 1) < 1e-5f;
        if (!edge) CHECK(got == inside);
        if (got) {
            CHECK(mu >= 0 && mu <= 1 && mv >= 0 && mv <= 1);
            CHECK(std::fabs(r.x + mu * r.w - px) <= 1e-3f * (1 + std::fabs(px) + r.w) && std::fabs(r.y + mv * r.h - py) <= 1e-3f * (1 + std::fabs(py) + r.h));
        } else {
            CHECK(mu == 9 && mv == 9);
        }
        float cu = 9, cv = 9;
        CHECK(pointer::map_to_panel(r, px, py, cu, cv, true) && cu >= 0 && cu <= 1 && cv >= 0 && cv <= 1);
        if (px < r.x) CHECK(cu == 0);
        if (px >= r.x + r.w && !edge) CHECK(cu == 1);
        if (py < r.y) CHECK(cv == 0);
        if (py >= r.y + r.h && !edge) CHECK(cv == 1);
        float cu2 = 0, cv2 = 0;
        const float dx = rng.range(0, 300), dy = rng.range(0, 300);
        CHECK(pointer::map_to_panel(r, px + dx, py + dy, cu2, cv2, true) && cu2 >= cu && cv2 >= cv);
        uint16_t rx = 0, ry = 0, rx2 = 0, ry2 = 0;
        pointer::to_vpad_raw(cu, cv, rx, ry);
        CHECK(rx <= 4095 && ry >= 1 && ry <= 4095);
        pointer::to_vpad_raw(cu2, cv2, rx2, ry2);
        CHECK(rx2 >= rx && ry2 <= ry);
    }
    // property: the popped rectangle sits inside the window, centred, with the picture's aspect, for any sizes; and
    // screen -> panel -> screen through it is the identity
    for (int i = 0; i < 20000; ++i) {
        const uint32_t pw = 1 + rng.next() % 4000, ph = 1 + rng.next() % 4000;
        const float ww = rng.range(1, 8000), wh = rng.range(1, 8000), f = rng.range(0.05f, 1.0f);
        const padpopup::Rect q = padpopup::popped_rect(pw, ph, ww, wh, f);
        CHECK(q.w > 0 && q.h > 0 && q.x >= -1e-3f && q.y >= -1e-3f && q.x + q.w <= ww * (1 + 1e-5f) + 1e-3f && q.y + q.h <= wh * (1 + 1e-5f) + 1e-3f);
        CHECK(std::fabs((q.x + q.w / 2) - ww / 2) <= 1e-3f * ww + 1e-3f && std::fabs((q.y + q.h / 2) - wh / 2) <= 1e-3f * wh + 1e-3f);
        CHECK(std::fabs(q.w / q.h - float(pw) / float(ph)) <= 1e-3f * (float(pw) / float(ph)));
        CHECK(q.w <= ww * f * (1 + 1e-5f) && q.h <= wh * f * (1 + 1e-5f));
        CHECK(q.w >= ww * f * (1 - 1e-4f) || q.h >= wh * f * (1 - 1e-4f));   // one side binds
        const float tu = rng.range(0.001f, 0.999f), tv = rng.range(0.001f, 0.999f);
        float bu = 0, bv = 0;
        if (q.w >= 16 && q.h >= 16)   // (a panel of a few pixels far from the origin: float steps are a large part of it)
            CHECK(pointer::map_to_panel(Rect{q.x, q.y, q.w, q.h}, q.x + tu * q.w, q.y + tv * q.h, bu, bv) && std::fabs(bu - tu) < 2e-3f && std::fabs(bv - tv) < 2e-3f);
    }
    return 0;
}

static int test_marker() {
    using marker::Marker;
    Marker m;
    CHECK(m.alpha(0) == 0 && m.alpha(5000 * kMs) == 0);
    CHECK(!m.update(pointer::Touch{}, 100 * kMs) && m.alpha(100 * kMs) == 0 && m.downs == 0);
    CHECK(m.update(pointer::Touch{true, 0.25f, 0.75f}, 200 * kMs) && m.downs == 1 && m.alpha(200 * kMs) == 1 && m.u == 0.25f && m.v == 0.75f);
    CHECK(!m.update(pointer::Touch{true, 0.3f, 0.7f}, 216 * kMs) && m.downs == 1 && m.u == 0.3f && m.v == 0.7f && m.alpha(9000 * kMs) == 1);
    // the touch ends: the dot stays where the guest last got it and fades over 400 ms
    CHECK(!m.update(pointer::Touch{false, 0.9f, 0.9f}, 300 * kMs) && m.u == 0.3f && m.v == 0.7f);
    CHECK(m.alpha(300 * kMs) == 1 && std::fabs(m.alpha(400 * kMs) - 0.75f) < 1e-6f && std::fabs(m.alpha(500 * kMs) - 0.5f) < 1e-6f &&
          m.alpha(699 * kMs) > 0 && m.alpha(700 * kMs) == 0 && m.alpha(99999 * kMs) == 0);
    CHECK(m.alpha(250 * kMs) == 1);   // a clock a little older than the release: still shown
    CHECK(!m.update(pointer::Touch{}, 316 * kMs) && std::fabs(m.alpha(500 * kMs) - 0.5f) < 1e-6f);   // staying up does not restart the fade
    CHECK(m.update(pointer::Touch{true, 7, -7}, 800 * kMs) && m.downs == 2 && m.u == 1 && m.v == 0);   // clamped to the panel
    // the log line
    char line[200];
    marker::touch_log(line, sizeof line, 3, "touch", 640, 360, 1280, 720, 0.5f, 0.5f);
    CHECK(std::strcmp(line, "PAD-TOUCH #3 touch screen 640.0,360.0 of 1280x720 -> panel 0.5000,0.5000 -> guest 2048,2048") == 0);
    marker::touch_log(line, sizeof line, 12, "cursor", -1, -1, 0, 0, 0.25f, 0.75f);
    CHECK(std::strcmp(line, "PAD-TOUCH #12 cursor -> panel 0.2500,0.7500 -> guest 1024,1025") == 0);
    marker::touch_log(line, sizeof line, 1, "mouse", 0, 0, 1920, 1080, 0, 0);
    CHECK(std::strcmp(line, "PAD-TOUCH #1 mouse screen 0.0,0.0 of 1920x1080 -> panel 0.0000,0.0000 -> guest 0,4095") == 0);
    marker::touch_log(line, sizeof line, 1, "mouse", NAN, 5, 1920, 1080, 1, 1);
    CHECK(std::strcmp(line, "PAD-TOUCH #1 mouse -> panel 1.0000,1.0000 -> guest 4095,1") == 0);
    marker::touch_log(line, sizeof line, 1, "mouse", 5, -0.5f, 1920, 1080, 1, 1);
    CHECK(std::strstr(line, "screen") == nullptr);
    char small[16];
    CHECK(marker::touch_log(small, sizeof small, 3, "touch", 640, 360, 1280, 720, 0.5f, 0.5f) > 15 && std::strlen(small) == 15);
    return 0;
}

static int test_arbiter() {
    using pointer::Arbiter;
    using pointer::Touch;
    Arbiter a;
    const Touch none{}, d{true, 0.1f, 0.2f}, c{true, 0.8f, 0.9f};
    Touch t = a.route(none, none);
    CHECK(!t.down && a.owner == Arbiter::kNone);
    t = a.route(d, none);
    CHECK(t.down && t.u == 0.1f && a.owner == Arbiter::kDirect);
    t = a.route(d, c);   // the cursor presses during the finger's touch: dropped
    CHECK(t.down && t.u == 0.1f);
    t = a.route(none, c);   // the finger lifts: the cursor's old press does NOT take over
    CHECK(!t.down && a.owner == Arbiter::kNone);
    t = a.route(none, none);
    t = a.route(none, c);   // a new press does
    CHECK(t.down && t.u == 0.8f && a.owner == Arbiter::kCursor);
    t = a.route(d, c);
    CHECK(t.down && t.u == 0.8f);
    t = a.route(d, none);
    CHECK(!t.down);
    t = a.route(none, none);
    t = a.route(d, c);   // both in one poll: the finger
    CHECK(t.down && t.u == 0.1f);
    a.drop();   // whatever is held is nobody's until lifted
    t = a.route(d, c);
    CHECK(!t.down && a.owner == Arbiter::kNone);
    t = a.route(none, c);
    CHECK(!t.down);
    t = a.route(d, none);
    CHECK(t.down && t.u == 0.1f);
    t = a.route(d, c);
    t = a.route(none, none);
    t = a.route(none, c);
    CHECK(t.down && t.u == 0.8f);

    // property against a model: the output is the owner's touch or nothing; the owner never changes while its source
    // stays down; a source that pressed while the other owned (or across a drop) never owns without lifting first
    Rng rng{0xD1B54A32D192ED03ull};
    Arbiter f;
    bool dd = false, cd = false;
    int owner = Arbiter::kNone;
    bool d_fresh = true, c_fresh = true;
    for (int i = 0; i < 200000; ++i) {
        const bool nd = rng.chance(0.1f) ? !dd : dd, nc = rng.chance(0.1f) ? !cd : cd;
        if (rng.chance(0.01f)) {
            f.drop();
            owner = Arbiter::kNone, d_fresh = false, c_fresh = false;
        }
        const Touch td{nd, rng.unit(), rng.unit()}, tc{nc, rng.unit(), rng.unit()};
        const Touch out = f.route(td, tc);
        if (!nd) d_fresh = true;
        if (!nc) c_fresh = true;
        bool freed = false;
        if (owner == Arbiter::kDirect && !nd) owner = Arbiter::kNone, freed = true;
        if (owner == Arbiter::kCursor && !nc) owner = Arbiter::kNone, freed = true;
        if (freed) CHECK(!out.down);   // an up between two sources' touches
        if (owner == Arbiter::kNone && !freed) {
            if (nd && d_fresh) owner = Arbiter::kDirect;
            else if (nc && c_fresh) owner = Arbiter::kCursor;
        }
        if (owner == Arbiter::kDirect && nc) c_fresh = false;
        if (owner == Arbiter::kCursor && nd) d_fresh = false;
        CHECK(int(f.owner) == owner);
        if (owner == Arbiter::kDirect) CHECK(out.down && out.u == td.u && out.v == td.v);
        else if (owner == Arbiter::kCursor) CHECK(out.down && out.u == tc.u && out.v == tc.v);
        else CHECK(!out.down);
        dd = nd, cd = nc;
    }
    return 0;
}

static int test_players() {
    using namespace players;
    CHECK(count_from(nullptr) == 1 && count_from("") == 1 && count_from("0") == 1 && count_from("1") == 1);
    CHECK(count_from("2") == 2 && count_from("3") == 3 && count_from("4") == 4 && count_from("5") == 4 && count_from("9") == 4);
    CHECK(count_from("12") == 1 && count_from("x") == 1 && count_from("3 ") == 1 && count_from("-1") == 1 && count_from(":") == 1);
    // ASA: 3 players: the GamePad + two Pro Controllers on channels 0 and 1
    Plan p = make_plan(3);
    CHECK(p.count == 3 && !p.p1_pro && p.guest[0] == Guest::gamepad && p.guest[1] == Guest::pro && p.guest[2] == Guest::pro &&
          p.guest[3] == Guest::none);
    CHECK(p.channel[0] == -1 && p.channel[1] == 0 && p.channel[2] == 1 && p.channel[3] == -1 && p.pointer_owner == 0);
    CHECK(player_of_channel(p, 0) == 1 && player_of_channel(p, 1) == 2 && player_of_channel(p, 2) == -1 &&
          player_of_channel(p, 3) == -1 && player_of_channel(p, 4) == -1 && player_of_channel(p, 0xFFFFFFFFu) == -1);
    // player 1 shown as a Pro Controller too: channel 0 is player 1, the others move up
    p = make_plan(4, true);
    CHECK(p.p1_pro && p.channel[0] == 0 && p.channel[1] == 1 && p.channel[2] == 2 && p.channel[3] == 3 && p.guest[0] == Guest::gamepad);
    CHECK(player_of_channel(p, 0) == 0 && player_of_channel(p, 3) == 3);
    p = make_plan(1);
    CHECK(p.count == 1 && p.channel[0] == -1 && p.guest[1] == Guest::none && player_of_channel(p, 0) == -1);
    p = make_plan(1, true);
    CHECK(player_of_channel(p, 0) == 0 && player_of_channel(p, 1) == -1);
    CHECK(make_plan(0).count == 1 && make_plan(-3).count == 1 && make_plan(9).count == 4 && make_plan(4).count == 4);
    p = make_plan(4);
    p.count = 2;   // players beyond the count are nobody, whatever their channel says
    CHECK(player_of_channel(p, 0) == 1 && player_of_channel(p, 1) == -1 && player_of_channel(p, 2) == -1);
    // the same numbers as the Mac device layer's player_of_channel (GamePad mode: channel c = player c + 1; Pro: c)
    for (int n = 1; n <= 4; ++n)
        for (int pro = 0; pro < 2; ++pro)
            for (uint32_t ch = 0; ch < 6; ++ch) {
                const int q = pro ? int(ch) : int(ch) + 1;
                const int want = ch >= 4 ? -1 : (q < n ? q : -1);
                CHECK(player_of_channel(make_plan(n, pro != 0), ch) == want);
            }
    // the pointer's owner: the GamePad player by default; another player by word; never a player outside the plan;
    // two players pressing at once: only the owner's controller is the pointer, nobody else's ever takes over
    CHECK(make_plan(3, false, 2).pointer_owner == 2 && make_plan(3, false, 3).pointer_owner == 0 && make_plan(3, false, -1).pointer_owner == 0);
    const bool all[4] = {true, true, true, true}, no_p1[4] = {false, true, true, true}, only_p1[4] = {true, false, false, false};
    p = make_plan(3);
    CHECK(pointer_player(p, all, 4) == 0 && pointer_player(p, no_p1, 4) == -1 && pointer_player(p, only_p1, 4) == 0);
    CHECK(pointer_player(p, nullptr, 4) == -1 && pointer_player(p, all, 0) == -1);
    p = make_plan(3, false, 1);
    CHECK(pointer_player(p, all, 4) == 1 && pointer_player(p, only_p1, 4) == -1 && pointer_player(p, all, 1) == -1 && pointer_player(p, all, 2) == 1);
    return 0;
}

static In base_in(uint64_t ms, uint32_t buttons = 0) {
    In in;
    in.now = ms * kMs, in.buttons = buttons;
    return in;
}

static int test_session() {
    // 1. words off: everything passes, nothing happens (today's builds without the words)
    {
        Session s;
        In in = base_in(1000, kX | kA | kB | kUp);
        in.popped = true, in.host.docked = true, in.gyro = true, in.yaw = 1, in.sx = 1;
        Out o = s.poll(in);
        CHECK(o.buttons == (kX | kA | kB | kUp) && !o.toggled && !o.cursor && !o.touch.down && o.progress == 0 && !o.stick_taken);
        in.now = 9000 * kMs;
        o = s.poll(in);
        CHECK(o.buttons == (kX | kA | kB | kUp) && !o.toggled && o.mark_alpha == 0);
    }
    // 2. pop-up word only (the builds before the pointer): exactly padpopup::Hold; A, B, D-pad, stick untouched
    {
        Session s;
        CHECK(parse_words("X:2000", nullptr, s.words) == 0);
        padpopup::Hold ref;
        Rng rng{12345};
        uint64_t now = 5000 * kMs;
        uint32_t held = 0;
        bool popped = false;
        for (int i = 0; i < 20000; ++i) {
            now += uint64_t(1 + rng.next() % 40) * kMs;
            if (rng.chance(0.03f)) held ^= kX;
            if (rng.chance(0.05f)) held ^= kA;
            if (rng.chance(0.05f)) held ^= kB;
            if (rng.chance(0.05f)) held ^= kRight;
            In in = base_in(0, held);
            in.now = now, in.host.touch = true, in.popped = popped, in.sx = 1, in.gyro = true, in.yaw = 1;
            bool t = false;
            const uint32_t want = ref.apply(s.words.popup, held, now, t);
            const Out o = s.poll(in);
            CHECK(o.buttons == want && o.toggled == t && o.progress == ref.progress(s.words.popup, now) && !o.cursor && !o.stick_taken);
            if (t) popped = !popped;
        }
    }
    // 2b. pop-up word only: the glue's own touch passes exactly as given, on any screen, across toggles and blocks
    //     (nothing of the pointer's rules applies); the dot and the edge still follow it. And poll() is the two
    //     halves in order.
    {
        Session s, halves;
        parse_words("X:300", nullptr, s.words), parse_words("X:300", nullptr, halves.words);
        Rng rng{777};
        In in = base_in(1000);
        bool popped = false, prev = false;
        for (int i = 0; i < 20000; ++i) {
            in.now += uint64_t(1 + rng.next() % 30) * kMs;
            if (rng.chance(0.05f)) in.buttons ^= kX;
            if (rng.chance(0.05f)) in.direct.down = !in.direct.down;
            in.direct.u = rng.range(-1, 2), in.direct.v = rng.range(-1, 2);
            if (rng.chance(0.01f)) in.host.docked = !in.host.docked;
            if (rng.chance(0.01f)) in.host.touch = !in.host.touch;
            if (rng.chance(0.01f)) in.blocked = !in.blocked;
            in.popped = popped;
            const Out o = s.poll(in);
            CHECK(o.touch.down == in.direct.down && o.touch.u == in.direct.u && o.touch.v == in.direct.v && !o.from_cursor && !o.cursor);
            CHECK(o.touch_edge == (in.direct.down && !prev) && !o.mode.controller_pointer);
            if (in.direct.down) CHECK(o.mark_alpha == 1 && o.mark_u >= 0 && o.mark_u <= 1);
            prev = in.direct.down;
            bool t = false;
            float pr = 0;
            In rest = in;
            rest.buttons = halves.hold_button(in.now, in.buttons, in.panel, in.blocked || !in.owner_live, t, pr);
            const Out h = halves.pointer(rest);
            CHECK(h.buttons == o.buttons && (h.toggled || t) == o.toggled && pr == o.progress && h.touch.down == o.touch.down);
            if (o.toggled) popped = !popped;
        }
    }
    // 3. blocked (menu, cards): the button is dropped, no toggle; no panel (Pro Controller mode): the button is the game's
    {
        Session s;
        parse_words("X:300", nullptr, s.words);
        In in = base_in(1000, kX | kY);
        in.blocked = true;
        Out o = s.poll(in);
        in.now = 2000 * kMs;
        o = s.poll(in);
        CHECK(o.buttons == kY && !o.toggled);
        in.blocked = false, in.now = 2016 * kMs;   // the block ends with X still held: that press is nobody's
        o = s.poll(in);
        CHECK(o.buttons == kY && !o.toggled && o.progress == 0);
        in.now = 2316 * kMs, o = s.poll(in);
        CHECK(o.buttons == kY && !o.toggled);
        in.buttons = kY, in.now = 2332 * kMs, o = s.poll(in);   // let go: no late press either
        CHECK(o.buttons == kY);
        in.now = 2348 * kMs, o = s.poll(in);
        CHECK(o.buttons == kY);
        in.buttons = kX, in.now = 2400 * kMs, o = s.poll(in);   // a new press holds as ever
        in.now = 2700 * kMs, o = s.poll(in);
        CHECK(o.toggled);
        // no panel: X is the game's. The panel appears with X held: that press stays the game's (no release, no
        // second press later); the next one holds
        Session q;
        parse_words("X:300", nullptr, q.words);
        In ip = base_in(1000, kX);
        ip.panel = false;
        o = q.poll(ip);
        ip.now = 5000 * kMs;
        o = q.poll(ip);
        CHECK(o.buttons == kX && !o.toggled && o.progress == 0);
        ip.panel = true, ip.now = 5016 * kMs, o = q.poll(ip);
        CHECK(o.buttons == kX && !o.toggled && o.progress == 0);
        ip.now = 5400 * kMs, o = q.poll(ip);
        CHECK(o.buttons == kX && !o.toggled);
        ip.buttons = 0, ip.now = 5416 * kMs, o = q.poll(ip);
        CHECK(o.buttons == 0);
        ip.now = 5432 * kMs, o = q.poll(ip);
        CHECK(o.buttons == 0);
        ip.buttons = kX, ip.now = 5500 * kMs, o = q.poll(ip);
        CHECK(o.buttons == 0);
        ip.now = 5799 * kMs;
        CHECK(!q.poll(ip).toggled);
        ip.now = 5800 * kMs;
        CHECK(q.poll(ip).toggled);
        // the picture goes away in the middle of a hold and comes back with X still held: that press is nobody's
        // (the game never gets half of it), a new one holds
        Session r;
        parse_words("X:300", nullptr, r.words);
        In ir = base_in(1000, kX);
        r.poll(ir);
        ir.panel = false, ir.now = 1100 * kMs, o = r.poll(ir);
        CHECK(o.buttons == 0);
        ir.panel = true, ir.now = 6000 * kMs, o = r.poll(ir);
        CHECK(!o.toggled && o.buttons == 0);
        ir.now = 6400 * kMs, o = r.poll(ir);
        CHECK(!o.toggled && o.buttons == 0);
        ir.buttons = 0, ir.now = 6416 * kMs, o = r.poll(ir);
        CHECK(o.buttons == 0);
        ir.buttons = kX, ir.now = 6500 * kMs, r.poll(ir);
        ir.now = 6800 * kMs;
        CHECK(r.poll(ir).toggled);
        // (review) a menu opens in the middle of a hold: no press reaches the menu or the game, during or after
        for (int unplug = 0; unplug < 2; ++unplug) {
            Session m;
            parse_words("X:300", nullptr, m.words);
            In im = base_in(1000, kX);
            m.poll(im);
            (unplug ? im.owner_live : im.blocked) = unplug ? false : true;
            if (unplug) im.buttons = 0;   // (an unplugged controller holds nothing)
            for (uint64_t ms = 1100; ms < 1700; ms += 16) {
                im.now = ms * kMs, o = m.poll(im);
                CHECK(o.buttons == 0 && !o.toggled && o.progress == 0);
            }
            im.blocked = false, im.owner_live = true;
            for (uint64_t ms = 1700; ms < 2300; ms += 16) {
                im.now = ms * kMs, o = m.poll(im);
                CHECK(o.buttons == 0 && !o.toggled);
            }
            im.buttons = 0;
            for (uint64_t ms = 2300; ms < 2600; ms += 16) {
                im.now = ms * kMs, o = m.poll(im);
                CHECK(o.buttons == 0 && !o.toggled);
            }
        }
        // (review) the hold toggled, X still held, a menu flaps: no second toggle from that press
        {
            Session m;
            parse_words("X:300", nullptr, m.words);
            In im = base_in(1000, kX);
            m.poll(im);
            im.now = 1300 * kMs;
            CHECK(m.poll(im).toggled);
            im.blocked = true, im.now = 1316 * kMs, m.poll(im);
            im.blocked = false;
            for (uint64_t ms = 1332; ms < 2400; ms += 16) {
                im.now = ms * kMs, o = m.poll(im);
                CHECK(o.buttons == 0 && !o.toggled);
            }
        }
    }
    // 3a. no panel and a menu at once: a press of X is still the game's (the glue's own menu rule decides);
    //     no pop-up word at all: no dot, whatever is touched (a title without the words looks as before)
    {
        Session s;
        parse_words("X:300", nullptr, s.words);
        In in = base_in(1000, kX);
        in.panel = false, in.blocked = true;
        CHECK(s.poll(in).buttons == kX);
        in.now = 1016 * kMs;
        CHECK(s.poll(in).buttons == kX);
        Session n;
        In im = base_in(1000);
        im.popped = true, im.host.touch = true, im.direct = pointer::Touch{true, 0.5f, 0.5f};
        const Out o = n.poll(im);
        CHECK(o.touch.down && o.touch_edge && o.mark_alpha == 0);
    }
    // 3b. (review) a finger held across a menu is not a new touch when the menu closes; nor is one this screen did
    //     not take, or one whose position went bad, until it is lifted
    {
        Session s;
        parse_words("X:300", "auto", s.words);
        In in = base_in(1000);
        in.popped = true, in.host.touch = true, in.direct = pointer::Touch{true, 0.3f, 0.3f};
        Out o = s.poll(in);
        CHECK(o.touch.down);
        in.blocked = true, in.now = 1016 * kMs, o = s.poll(in);
        CHECK(!o.touch.down);
        in.blocked = false, in.now = 1032 * kMs, o = s.poll(in);   // (the tap on the menu's "Resume")
        CHECK(!o.touch.down);
        in.now = 1500 * kMs, o = s.poll(in);
        CHECK(!o.touch.down && !o.touch_edge);
        in.direct.down = false, in.now = 1516 * kMs, o = s.poll(in);
        in.direct.down = true, in.now = 1532 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.touch_edge);
        in.direct.u = NAN, in.now = 1548 * kMs, o = s.poll(in);    // one bad sample ends the touch ...
        CHECK(!o.touch.down);
        in.direct.u = 0.4f, in.now = 1564 * kMs, o = s.poll(in);   // ... and it does not come back by itself
        CHECK(!o.touch.down);
        in.direct.down = false, in.now = 1580 * kMs, o = s.poll(in);
        in.direct.down = true, in.now = 1596 * kMs, o = s.poll(in);
        CHECK(o.touch.down);
        // one source lets go and the other presses in the same poll: an up between them, then the new touch
        in.direct.down = false, in.buttons = kA, in.now = 1612 * kMs, o = s.poll(in);
        CHECK(!o.touch.down);
        in.now = 1628 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.from_cursor && o.touch_edge);
        in.direct = pointer::Touch{true, 0.9f, 0.9f}, in.buttons = 0, in.now = 1700 * kMs, o = s.poll(in);
        CHECK(!o.touch.down);
        in.now = 1716 * kMs, o = s.poll(in);
        CHECK(o.touch.down && !o.from_cursor && o.touch_edge && o.touch.u == 0.9f);
        // (review 2) ... and the click whose first poll was that up still gets its whole minimum: a tap let go
        // before the next poll, which comes late (a hitch), is delivered there and lasts 50 ms from there
        in.direct.down = false, in.buttons = kA, in.now = 1800 * kMs, o = s.poll(in);
        CHECK(!o.touch.down);
        in.buttons = 0, in.now = 1870 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.from_cursor && o.touch_edge);
        in.now = 1919 * kMs, o = s.poll(in);
        CHECK(o.touch.down);
        in.now = 1920 * kMs, o = s.poll(in);
        CHECK(!o.touch.down);
        // a tap of A while the finger has the panel is dropped whole, and the next click works
        in.direct = pointer::Touch{true, 0.2f, 0.2f}, in.now = 2000 * kMs, o = s.poll(in);
        in.buttons = kA, in.now = 2016 * kMs, o = s.poll(in);
        in.buttons = 0, in.now = 2032 * kMs, o = s.poll(in);
        CHECK(o.touch.down && !o.from_cursor);
        in.direct.down = false, in.now = 2200 * kMs, o = s.poll(in);
        in.now = 2216 * kMs, o = s.poll(in);
        CHECK(!o.touch.down);
        in.buttons = kA, in.now = 2300 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.from_cursor);
        in.buttons = 0, in.now = 2400 * kMs, o = s.poll(in);
        CHECK(!o.touch.down);
        // a click just begun when the screen mode changes under it is dropped whole too; the next one works
        Session q;
        parse_words("X:300", "auto", q.words);
        In iq = base_in(1000);
        iq.popped = true, iq.host.docked = true;
        q.poll(iq);
        iq.host.docked = false, iq.host.touch = true, iq.now = 1016 * kMs, q.poll(iq);
        iq.buttons = kA, iq.now = 1500 * kMs, o = q.poll(iq);
        CHECK(o.touch.down && o.from_cursor);
        iq.now = 1516 * kMs, o = q.poll(iq);   // the mode has settled: the panel's touch is nobody's
        CHECK(!o.touch.down && !o.mode.controller_pointer);
        iq.buttons = 0, iq.now = 1532 * kMs, o = q.poll(iq);
        iq.now = 1700 * kMs, o = q.poll(iq);
        CHECK(!o.touch.down);
        iq.buttons = kA, iq.now = 1716 * kMs, o = q.poll(iq);
        CHECK(o.touch.down && o.from_cursor);
    }
    // 4. panel DOWN with the pointer word: nothing of the pointer's is touched (A, B, D-pad, stick are the game's)
    {
        Session s;
        CHECK(parse_words("X:2000", "auto", s.words) == 0);
        In in = base_in(1000, kA | kB | kUp | kL);
        in.host.docked = true, in.gyro = true, in.yaw = 1, in.sx = 1;
        for (int i = 0; i < 100; ++i) {
            in.now = (1000 + uint64_t(i) * 16) * kMs;
            const Out o = s.poll(in);
            CHECK(o.buttons == (kA | kB | kUp | kL) && !o.cursor && !o.touch.down && !o.stick_taken && !o.toggled && !o.gyro_used);
        }
    }
    // 5. docked: the cursor over the popped panel; gyro in use; A = touch, held = drag; B closes; A / B never leak
    {
        Session s;
        parse_words("X:2000", "auto,smooth=0,dead=0", s.words);
        In in = base_in(1000, kA);
        in.host.touch = true, in.host.docked = true, in.gyro = true;
        Out o = s.poll(in);
        CHECK(o.buttons == kA && !o.cursor && o.mode.controller_pointer && !o.mode.touch_direct);
        in.popped = true, in.now = 1016 * kMs;
        o = s.poll(in);
        CHECK(o.buttons == 0 && o.cursor && !o.touch.down && o.gyro_used);   // A was held when it popped: not a click
        in.buttons = 0, in.now = 1032 * kMs, o = s.poll(in);
        in.yaw = 10.0f / 360.0f, in.now = 1132 * kMs, o = s.poll(in);
        CHECK(o.cursor && std::fabs(o.cu - 0.525f) < 1e-4f && !o.touch.down);
        in.yaw = 0, in.buttons = kA | kY, in.now = 1148 * kMs;
        o = s.poll(in);
        const float cu = o.cu;
        CHECK(o.buttons == kY && o.touch.down && o.touch.u == cu && o.touch.v == 0.5f && o.from_cursor && o.touch_edge && o.mark_alpha == 1);
        // a finger on the docked console's screen is not a GamePad touch
        in.direct = pointer::Touch{true, 0.1f, 0.1f};
        in.now = 1164 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.touch.u == cu && !o.touch_edge);
        in.direct.down = false;
        // drag with the stick: the touch moves with the cursor
        in.sx = 1, in.now = 1264 * kMs, o = s.poll(in);
        CHECK(o.touch.down && std::fabs(o.touch.u - (cu + 0.08f)) < 1e-4f && o.stick_taken);
        // B closes mid-drag: the toggle fires; next poll (panel back) the touch has ended and neither A nor B leaks
        in.sx = 0, in.buttons = kA | kB | kY, in.now = 1280 * kMs, o = s.poll(in);
        CHECK(o.toggled && o.buttons == kY && o.touch.down);
        in.popped = false, in.now = 1296 * kMs, o = s.poll(in);
        CHECK(!o.touch.down && !o.cursor && o.buttons == kY && !o.toggled);
        in.now = 1500 * kMs, o = s.poll(in);
        CHECK(o.buttons == kY && o.mark_alpha > 0 && o.mark_alpha < 1);   // the dot is fading where the drag ended
        in.buttons = kB | kY, in.now = 1516 * kMs, o = s.poll(in);        // A let go, B still held: still withheld
        CHECK(o.buttons == kY);
        in.buttons = kY, in.now = 1532 * kMs, o = s.poll(in);
        in.buttons = kA | kB | kY, in.now = 1548 * kMs, o = s.poll(in);   // new presses: the game's
        CHECK(o.buttons == (kA | kB | kY) && o.mark_alpha > 0);
        in.now = 1800 * kMs, o = s.poll(in);
        CHECK(o.mark_alpha == 0);
    }
    // 6. handheld: the cursor is there too (stick / D-pad), the gyro is not used; the finger is the touch and the
    //    cursor follows it; A clicks where the finger last was
    {
        Session s;
        parse_words("X:2000", "auto", s.words);
        In in = base_in(1000);
        in.host.touch = true, in.popped = true, in.gyro = true, in.yaw = 0.3f;
        Out o = s.poll(in);
        in.now = 1100 * kMs;
        o = s.poll(in);
        CHECK(o.cursor && !o.gyro_used && o.cu == 0.5f && o.mode.touch_direct && !o.mode.controller_pointer);
        in.now = 1116 * kMs, in.direct = pointer::Touch{true, 0.25f, 0.75f};
        o = s.poll(in);
        CHECK(o.touch.down && o.touch.u == 0.25f && o.touch.v == 0.75f && !o.from_cursor && o.cu == 0.25f && o.cv == 0.75f);
        in.direct.down = false, in.now = 1132 * kMs, o = s.poll(in);
        CHECK(!o.touch.down && o.cu == 0.25f);
        in.buttons = kA, in.now = 1148 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.from_cursor && o.touch.u == 0.25f && o.touch.v == 0.75f && o.buttons == 0);
        // the finger presses during the click: the click keeps the panel, the cursor is not pulled away
        in.direct = pointer::Touch{true, 0.9f, 0.9f}, in.now = 1164 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.touch.u == 0.25f && o.cu == 0.25f);
        // the click ends while the finger is still down: the finger's old press does not take over
        in.buttons = 0, in.now = 1300 * kMs, o = s.poll(in);
        CHECK(!o.touch.down && o.cu == 0.25f);
        in.direct.down = false, in.now = 1316 * kMs, o = s.poll(in);
        // a bad direct position is no touch
        in.direct = pointer::Touch{true, NAN, 0.5f}, in.now = 1332 * kMs;
        CHECK(!s.poll(in).touch.down);
        in.direct = pointer::Touch{true, 1.5f, 0.5f}, in.now = 1348 * kMs;
        CHECK(!s.poll(in).touch.down);
        // word "on": the gyro in handheld too; "nogyro": never, even docked
        Session on, ng;
        parse_words("X:2000", "on", on.words), parse_words("X:2000", "nogyro", ng.words);
        In i2 = base_in(1000);
        i2.host.touch = true, i2.popped = true, i2.gyro = true;
        CHECK(on.poll(i2).gyro_used);
        i2.host.docked = true;
        o = ng.poll(i2);
        CHECK(o.cursor && !o.gyro_used && !o.mode.controller_pointer);
        i2.gyro = false;   // a controller without a gyro on a large screen: cursor yes, gyro no
        Session ag;
        parse_words("X:2000", "auto", ag.words);
        o = ag.poll(i2);
        CHECK(o.cursor && !o.gyro_used && o.mode.controller_pointer);
    }
    // 7. undocking mid-drag: after the 500 ms settle the screen's mode changes and the held touch is dropped until
    //    lifted (the cursor's and the finger's alike); docking mid-touch the same
    {
        Session s;
        parse_words("X:2000", "auto", s.words);
        In in = base_in(1000);
        in.host.touch = true, in.host.docked = true, in.popped = true, in.gyro = true;
        Out o = s.poll(in);
        in.now = 1016 * kMs, in.buttons = kA, o = s.poll(in);
        CHECK(o.touch.down && o.cursor && o.gyro_used);
        in.host.docked = false;
        in.now = 1100 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.mode.controller_pointer);   // not settled yet
        in.now = 1500 * kMs, o = s.poll(in);
        CHECK(o.touch.down);
        in.now = 1600 * kMs, o = s.poll(in);
        CHECK(!o.touch.down && o.cursor && !o.gyro_used && !o.mode.controller_pointer && o.mode.touch_direct && o.buttons == 0);
        in.now = 1700 * kMs, o = s.poll(in);
        CHECK(!o.touch.down);   // A still held: dropped until lifted
        in.buttons = 0, in.now = 1716 * kMs, o = s.poll(in);
        in.buttons = kA, in.now = 1732 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.from_cursor);
        // handheld finger down, then docked: after the settle the finger is no touch any more
        Session q;
        parse_words("X:2000", "auto", q.words);
        In iq = base_in(1000);
        iq.host.touch = true, iq.popped = true, iq.direct = pointer::Touch{true, 0.3f, 0.3f};
        o = q.poll(iq);
        CHECK(o.touch.down);
        iq.host.docked = true, iq.now = 1016 * kMs, o = q.poll(iq);
        CHECK(o.touch.down);
        iq.now = 1516 * kMs, o = q.poll(iq);
        CHECK(!o.touch.down && !o.mode.touch_direct);
        // back to handheld with the finger still down: dropped until it lifts
        iq.host.docked = false, iq.now = 1532 * kMs, o = q.poll(iq);
        iq.now = 2100 * kMs, o = q.poll(iq);
        CHECK(!o.touch.down && o.mode.touch_direct);
        iq.direct.down = false, iq.now = 2116 * kMs, o = q.poll(iq);
        iq.direct.down = true, iq.now = 2132 * kMs, o = q.poll(iq);
        CHECK(o.touch.down && o.touch.u == 0.3f);
        // a finger held across a pop-up toggle is dropped until lifted too
        iq.popped = false, iq.now = 2148 * kMs, o = q.poll(iq);
        CHECK(!o.touch.down);
        iq.now = 2164 * kMs, o = q.poll(iq);
        CHECK(!o.touch.down);
        iq.direct.down = false, iq.now = 2180 * kMs, o = q.poll(iq);
        iq.direct.down = true, iq.now = 2196 * kMs, o = q.poll(iq);
        CHECK(o.touch.down);   // (panel down: the corner picture's touches still pass through the session)
        // ... and a finger held across the toggle does not pull the cursor to where it is
        iq.direct = pointer::Touch{true, 0.9f, 0.1f}, iq.popped = true, iq.now = 2212 * kMs, o = q.poll(iq);
        CHECK(!o.touch.down && o.cursor && o.cu == 0.5f && o.cv == 0.5f);
        iq.now = 2228 * kMs, o = q.poll(iq);
        CHECK(!o.touch.down && o.cu == 0.5f);
        // the panel's own aspect reaches the cursor: a D-pad step up on a 4:3 panel
        iq.direct.down = false, iq.aspect = 4.0f / 3.0f, iq.now = 2244 * kMs, o = q.poll(iq);
        iq.buttons = kUp, iq.now = 2260 * kMs, o = q.poll(iq);
        CHECK(std::fabs(o.cv - (0.5f - 0.0625f * 4.0f / 3.0f)) < 1e-6f);
    }
    // 8. the owner's controller unplugged mid-drag: the touch ends at once, no cursor, the mouse still works; back
    //    again with A still held: not a click
    {
        Session s;
        parse_words("X:2000", "on", s.words);
        In in = base_in(1000);
        in.popped = true, in.host.mouse = true;
        Out o = s.poll(in);
        in.buttons = kA, in.now = 1016 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.from_cursor);
        in.owner_live = false, in.buttons = 0, in.now = 1032 * kMs, o = s.poll(in);
        CHECK(!o.touch.down && !o.cursor);
        in.direct = pointer::Touch{true, 0.4f, 0.6f}, in.now = 1048 * kMs, o = s.poll(in);
        CHECK(!o.cursor && o.touch.down && o.touch.u == 0.4f && !o.from_cursor);
        in.direct.down = false, in.owner_live = true, in.buttons = kA, in.now = 1064 * kMs, o = s.poll(in);
        CHECK(o.cursor && !o.touch.down && o.buttons == 0);
        // blocked mid-drag (a menu opens): the touch ends, no direct touch either
        in.buttons = 0, in.now = 1080 * kMs, o = s.poll(in);
        in.buttons = kA, in.now = 1096 * kMs, o = s.poll(in);
        CHECK(o.touch.down);
        in.blocked = true, in.direct = pointer::Touch{true, 0.5f, 0.5f}, in.now = 1112 * kMs, o = s.poll(in);
        CHECK(!o.cursor && !o.touch.down && o.buttons == 0);
        // the panel's picture goes away mid-drag (Pro Controller mode): the same
        in.blocked = false, in.direct.down = false, in.buttons = 0, in.now = 1128 * kMs, o = s.poll(in);
        in.buttons = kA, in.now = 1144 * kMs, o = s.poll(in);
        CHECK(o.touch.down);
        in.panel = false, in.now = 1160 * kMs, o = s.poll(in);
        CHECK(!o.cursor && !o.touch.down && o.buttons == 0);
    }
    // 9. Mac: a mouse on a laptop screen: clicks are touches, the cursor follows the mouse, no gyro; on a TV: gyro
    {
        Session s;
        parse_words("X:2000", "auto", s.words);
        In in = base_in(1000);
        in.host.mouse = true, in.host.diag_inches = 14.2f, in.popped = true, in.gyro = true;
        Out o = s.poll(in);
        CHECK(o.cursor && o.mode.mouse_pointer && !o.gyro_used);
        in.host.diag_inches = 55, in.now = 1016 * kMs, o = s.poll(in);
        in.now = 1600 * kMs, o = s.poll(in);
        CHECK(o.cursor && o.mode.mouse_pointer && o.gyro_used);
        in.direct = pointer::Touch{true, 0.2f, 0.2f}, in.now = 1616 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.touch.u == 0.2f && o.cu == 0.2f);
    }
    // 10. the pop-up button while the pointer is up: its hold still puts the panel back; hotspots reach the cursor;
    //     the mark word off: no dot
    {
        Session s;
        CHECK(parse_words("X:300", "on", s.words, "100,100,200,100", "0") == 0);
        In in = base_in(1000, kX);
        in.popped = true;
        Out o = s.poll(in);
        CHECK(o.buttons == 0 && o.cursor);
        in.now = 1300 * kMs, o = s.poll(in);
        CHECK(o.toggled && o.buttons == 0);
        in.buttons = 0, in.now = 1316 * kMs, o = s.poll(in);
        in.buttons = kLeft, in.now = 1332 * kMs, o = s.poll(in);
        CHECK(std::fabs(o.cu - 0.2f) < 1e-6f && std::fabs(o.cv - 0.15f) < 1e-6f);
        in.buttons = kA, in.now = 1348 * kMs, o = s.poll(in);
        CHECK(o.touch.down && o.mark_alpha == 0 && o.touch_edge);
        // B and the pop-up hold in the same poll: one toggle
        Session t;
        parse_words("X:300", "on", t.words);
        In it = base_in(1000, kX);
        it.popped = true;
        t.poll(it);
        it.buttons = kX | kB, it.now = 1300 * kMs;
        o = t.poll(it);
        CHECK(o.toggled);
    }
    return 0;
}

// Fuzz: random streams through a whole Session, with the harness as the renderer. Whatever comes in (NaNs, time
// going back, flapping screens, unplugged controllers): outputs stay finite and in range, the pointer's buttons
// never reach the game while the panel is up, every touch-down has a touch-up, no touch is stuck.
static int fuzz_session() {
    uint64_t downs = 0, ups = 0, closes = 0, cursor_touches = 0, direct_touches = 0;
    for (uint64_t seed = 1; seed <= 60; ++seed) {
        Rng rng{seed * 0x9E3779B97F4A7C15ull + 7};
        Session s;
        const char* popups[] = {"X:2000", "X:300", "StickR:500", "ZR:1000"};
        const char* pointers[] = {"auto", "on", "nogyro", "on,click=Y,close=Minus,recentre=StickL", "auto,fov=10,smooth=0,dead=0",
                                  "on,smooth=200,fov=120,dpad=0,stick=0", "auto,close=none,precise=none,stick=50", nullptr, "off"};
        const char* hots[] = {nullptr, "100,100,200,100;600,450,300,100;100,800,50,50", "0,0,1000,1000", "0,0,1,1;999,999,1,1"};
        CHECK(parse_words(popups[rng.next() % 4], pointers[rng.next() % 9], s.words, hots[rng.next() % 4], rng.chance(0.3f) ? "0" : nullptr) == 0);
        Session halves;
        halves.words = s.words;
        const pointer::Config& pc = s.words.pointer;
        const uint32_t ptr_owned = pc.enabled ? pointer::Cursor::owned(pc) : 0;
        In in = base_in(100000);
        bool popped = false, prev_touch = false;
        uint64_t idle_fwd = 0, prev_now = in.now, release_at = 0, mlast = 0;
        bool press_toggled = false;
        uint32_t withheld = 0;   // (model) the pointer's buttons held when it went away: not the game's until let go
        bool was_idle = false, prev_up = false, press_no_panel = false, was_held = false, back_since_release = false;
        for (int i = 0; i < 30000; ++i) {
            if ((seed & 1) && rng.chance(0.002f)) in.now -= uint64_t(rng.next() % 3000) * kMs;   // the clock goes back (odd seeds)
            else in.now += uint64_t(rng.next() % 40) * kMs / (rng.chance(0.1f) ? 40 : 1);
            if (rng.chance(0.08f)) in.buttons ^= 1u << (rng.next() % 19);
            if (rng.chance(0.04f)) in.buttons ^= pc.click;
            if (rng.chance(0.3f)) in.yaw = rng.range(-2, 2), in.pitch = rng.range(-2, 2);
            if (rng.chance(0.004f)) in.yaw = NAN;
            if (rng.chance(0.004f)) in.pitch = INFINITY;
            if (rng.chance(0.004f)) in.sx = -INFINITY, in.sy = NAN;
            else if (rng.chance(0.2f)) in.sx = rng.range(-1.5f, 1.5f), in.sy = rng.range(-1.5f, 1.5f);
            if (rng.chance(0.01f)) in.gyro = !in.gyro;
            if (rng.chance(0.004f)) in.host.docked = !in.host.docked;
            if (rng.chance(0.004f)) in.host.touch = !in.host.touch;
            if (rng.chance(0.004f)) in.host.mouse = !in.host.mouse;
            if (rng.chance(0.004f)) in.host.fullscreen = !in.host.fullscreen;
            if (rng.chance(0.004f)) in.host.diag_inches = rng.chance(0.2f) ? NAN : rng.range(-10, 90);
            if (rng.chance(0.005f)) in.blocked = !in.blocked;
            if (rng.chance(0.003f)) in.panel = !in.panel;
            if (rng.chance(0.005f)) in.owner_live = !in.owner_live;
            if (rng.chance(0.004f)) in.aspect = rng.chance(0.3f) ? NAN : rng.range(-1, 4);
            if (rng.chance(0.05f)) in.direct.down = !in.direct.down;
            if (rng.chance(0.3f)) in.direct.u = rng.range(-0.2f, 1.2f), in.direct.v = rng.range(-0.2f, 1.2f);
            if (rng.chance(0.003f)) in.direct.u = NAN;
            if (rng.chance(0.001f)) popped = !popped;   // the menu changed the layout under us
            in.popped = popped;
            const Out o = s.poll(in);
            {
                bool t = false;
                float pr = 0;
                In rest = in;
                rest.buttons = halves.hold_button(in.now, in.buttons, in.panel, in.blocked || !in.owner_live, t, pr);
                const Out h = halves.pointer(rest);
                CHECK(h.buttons == o.buttons && (h.toggled || t) == o.toggled && pr == o.progress && h.touch.down == o.touch.down &&
                      h.cursor == o.cursor && h.cu == o.cu && h.cv == o.cv);
            }
            const bool up = pc.enabled && in.popped && in.panel && !in.blocked && in.owner_live;
            // buttons: never one the controller does not hold, except the pop-up's own late pulse; never lose one
            // the library does not own
            CHECK((o.buttons & ~in.buttons & ~s.words.popup.mask) == 0);
            CHECK(((in.buttons & ~(ptr_owned | s.words.popup.mask)) & ~o.buttons) == 0);
            // while the pointer is up none of its buttons reach the game; when it goes, the ones held then stay
            // withheld until let go (no half press), and every other press of them is the game's (none swallowed)
            if (up) CHECK((o.buttons & ptr_owned) == 0);
            if (prev_up && !up) withheld = in.buttons & ptr_owned;
            withheld &= in.buttons;
            if (!up) CHECK((o.buttons & ptr_owned) == (in.buttons & ptr_owned & ~withheld));
            prev_up = up;
            // the pop-up's button: while physically held it reaches the game only as a press the game already had
            // (made with no panel); let go, only as the short press's pulse, 100 ms at most, never behind a menu
            {
                const uint32_t pm = s.words.popup.mask;
                const bool held = (in.buttons & pm) != 0;
                if (in.now < prev_now) back_since_release = true;
                const bool by_close = up && pc.close && (in.buttons & pc.close);
                if (held) {
                    if (!was_held) press_no_panel = !in.panel, press_toggled = false;   // (a press's fate is set at its start)
                    if (press_no_panel) CHECK(o.buttons & pm);                          // the game's press stays the game's
                    if (o.toggled && !by_close) {   // one press, one toggle
                        CHECK(!press_toggled);
                        press_toggled = true;
                    }
                    // (or the tail of the last short press's pulse, when pressed again inside it)
                    if (o.buttons & pm) CHECK(press_no_panel || back_since_release || in.now - release_at < s.words.popup.pulse_ns);
                } else {
                    press_no_panel = false;
                    if (was_held) release_at = in.now, back_since_release = false;
                    if (o.buttons & pm) {
                        CHECK(in.panel && !in.blocked && in.owner_live);
                        if (!back_since_release) CHECK(in.now - release_at < s.words.popup.pulse_ns);
                    }
                }
                was_held = held;
            }
            // the precision button always passes
            if (pc.enabled && pc.precise && (in.buttons & pc.precise)) CHECK(o.buttons & pc.precise);
            CHECK(o.cursor == up);
            CHECK(std::isfinite(o.progress) && o.progress >= 0 && o.progress <= 1);
            CHECK(std::isfinite(o.cu) && std::isfinite(o.cv) && o.cu >= 0 && o.cu <= 1 && o.cv >= 0 && o.cv <= 1);
            CHECK(std::isfinite(o.mark_alpha) && o.mark_alpha >= 0 && o.mark_alpha <= 1 && o.mark_u >= 0 && o.mark_u <= 1 && o.mark_v >= 0 && o.mark_v <= 1);
            if (!s.words.touch_mark) CHECK(o.mark_alpha == 0);
            if (o.touch.down) {
                if (pc.enabled) CHECK(std::isfinite(o.touch.u) && std::isfinite(o.touch.v) && o.touch.u >= 0 && o.touch.u <= 1 && o.touch.v >= 0 && o.touch.v <= 1);
                // a touch is the finger / mouse where this screen takes it, or the cursor's click over a popped panel
                if (o.from_cursor) CHECK(up && o.touch.u == o.cu && o.touch.v == o.cv);
                else if (pc.enabled) CHECK(in.direct.down && (o.mode.touch_direct || o.mode.mouse_pointer) && !in.blocked && o.touch.u == in.direct.u && o.touch.v == in.direct.v);
                else CHECK(in.direct.down);
                if (s.words.touch_mark) CHECK(o.mark_alpha == 1 && o.mark_u == pointer::clamp01(o.touch.u) && o.mark_v == pointer::clamp01(o.touch.v));
            } else {
                CHECK(!o.from_cursor);
            }
            CHECK(o.touch_edge == (o.touch.down && !prev_touch));
            if (o.touch.down && !prev_touch) ++downs, ++(o.from_cursor ? cursor_touches : direct_touches);
            if (!o.touch.down && prev_touch) ++ups;
            prev_touch = o.touch.down;
            if (!pc.enabled) CHECK(!o.cursor && !o.stick_taken && !o.mode.controller_pointer && !o.gyro_used);
            if (o.stick_taken) CHECK(up && pc.stick_speed > 0);
            if (o.gyro_used) CHECK(up && in.gyro && o.mode.controller_pointer);
            if (o.toggled) {
                CHECK(in.panel && !in.blocked);
                CHECK((in.buttons & s.words.popup.mask) || (up && pc.close && (in.buttons & pc.close)));
                popped = !popped, ++closes;
            }
            // no stuck touch: with every source let go, the touch is gone within the click's minimum length
            // (forward time only: a clock read out of order is no time)
            const bool idle = !in.direct.down && !(in.buttons & pc.click);
            uint64_t el = 0;
            if (in.now > mlast) el = in.now - mlast, mlast = in.now;
            else if (mlast - in.now > 100 * kMs) mlast = in.now;
            idle_fwd = idle ? idle_fwd + (was_idle ? el : 0) : 0;
            if (idle && o.touch.down) CHECK(o.from_cursor && idle_fwd < pc.min_down_ns);
            was_idle = idle, prev_now = in.now;
        }
        // let everything go: the stream ends with no touch held
        in.buttons = 0, in.direct.down = false;
        for (int i = 0; i < 10; ++i) {
            in.now += 16 * kMs, in.popped = popped;
            const Out o = s.poll(in);
            if (o.toggled) popped = !popped;
            if (!o.touch.down && prev_touch) ++ups;
            if (o.touch.down && !prev_touch) ++downs;
            prev_touch = o.touch.down;
        }
        CHECK(!prev_touch);
    }
    CHECK(downs == ups && downs > 2000 && closes > 250 && cursor_touches > 500 && direct_touches > 500);
    std::printf("padkit_test: fuzz_session %llu touches (%llu cursor, %llu direct), every one ended; %llu toggles\n",
                static_cast<unsigned long long>(downs), static_cast<unsigned long long>(cursor_touches),
                static_cast<unsigned long long>(direct_touches), static_cast<unsigned long long>(closes));
    return 0;
}

// Fuzz: the cursor alone against the rules, over random streams: always inside the panel; a touch only from a click
// pressed while up; it lasts at least min_down unless the pointer goes away; ends at most one poll after release
// once min_down has passed.
static int fuzz_cursor() {
    for (uint64_t seed = 1; seed <= 40; ++seed) {
        Rng rng{seed * 0x94D049BB133111EBull + 11};
        const char* words[] = {"on", "on,smooth=0,dead=0", "on,click=ZR,close=none", "on,fov=10,stick=50", "nogyro,dpad=0"};
        const pointer::Config c = ptr_config(words[seed % 5]);
        pointer::Cursor k;
        pointer::Sample s;
        s.now = 50000 * kMs;
        bool on = false, prev_down = false, prev_on = false, pressed_up = false;
        uint64_t down_at = 0;
        for (int i = 0; i < 40000; ++i) {
            s.now += uint64_t(1 + rng.next() % 30) * kMs;
            if (rng.chance(0.06f)) s.buttons ^= 1u << (rng.next() % 19);
            if (rng.chance(0.3f)) s.yaw = rng.range(-3, 3), s.pitch = rng.range(-3, 3), s.sx = rng.range(-1, 1), s.sy = rng.range(-1, 1);
            if (rng.chance(0.02f)) s.gyro = !s.gyro;
            if (rng.chance(0.01f)) on = !on;
            const bool ck = (s.buttons & c.click) != 0;
            const pointer::Out o = k.step(c, s, on, rng.chance(0.01f) ? NAN : kAspect);
            CHECK(o.u >= 0 && o.u <= 1 && o.v >= 0 && o.v <= 1 && std::isfinite(o.u) && std::isfinite(o.v));
            CHECK(o.cursor == on);
            if (!on) CHECK(!o.down && !o.close && !o.stick_taken);
            if (on && !prev_on) pressed_up = false;
            if (on && !ck) pressed_up = true;   // the click was seen up since the pointer came up
            if (o.down && !prev_down) {
                CHECK(on && ck && pressed_up);
                down_at = s.now;
            }
            if (!o.down && prev_down && on) CHECK(!ck && s.now - down_at >= c.min_down_ns);
            if (o.down && !ck) CHECK(s.now - down_at < c.min_down_ns);
            if (on) CHECK((o.buttons & pointer::Cursor::owned(c)) == 0);
            CHECK((o.buttons & ~s.buttons) == 0 && ((s.buttons & ~pointer::Cursor::owned(c)) & ~o.buttons) == 0);
            prev_down = o.down, prev_on = on;
        }
    }
    return 0;
}

// Fuzz: the hold / tap timing of the pop-up button against a model that knows only the rules:
//  - the button never reaches the game while it is physically down;
//  - a press shorter than the hold reaches the game as ONE pulse of `pulse` after its release;
//  - a press that reaches the hold toggles exactly once, at the first poll at or after the hold time, and sends nothing.
static int fuzz_hold() {
    for (uint64_t seed = 1; seed <= 60; ++seed) {
        Rng rng{seed * 0xBF58476D1CE4E5B9ull + 3};
        padpopup::Config c;
        const uint64_t hold_ms = 300 + rng.next() % 2000;
        char word[32];
        std::snprintf(word, sizeof word, "X:%llu", static_cast<unsigned long long>(hold_ms));
        CHECK(padpopup::parse(word, c) && c.hold_ns == hold_ms * kMs);
        padpopup::Hold h;
        uint64_t now = 1000 * kMs;
        bool down = false, fired = false, long_press = false;
        uint64_t since = 0, pulse_until = 0;
        uint64_t toggles = 0, want_toggles = 0, pulses = 0;
        for (int i = 0; i < 40000; ++i) {
            now += uint64_t(1 + rng.next() % 33) * kMs;
            // presses of random length: mostly short taps, some long holds
            if (!down && rng.chance(0.04f)) down = true, fired = false, since = now, long_press = rng.chance(0.3f);
            else if (down && rng.chance(long_press ? 0.004f : 0.2f)) {
                down = false;
                if (!fired) pulse_until = now + c.pulse_ns, ++pulses;
            }
            bool want_toggle = false;
            if (down && !fired && now - since >= c.hold_ns) fired = true, want_toggle = true, ++want_toggles;
            const uint32_t other = rng.next() & (kA | kB | kZR);
            bool t = false;
            const uint32_t out = h.apply(c, other | (down ? kX : 0), now, t);
            if (t) ++toggles;
            CHECK(t == want_toggle);
            CHECK((out & ~kX) == other);
            CHECK(((out & kX) != 0) == (now < pulse_until));
            const float p = h.progress(c, now);
            CHECK(p >= 0 && p <= 1 && ((p > 0) == (down && !fired && now > since)));
        }
        CHECK(toggles == want_toggles && toggles > 3 && pulses > 50);
    }
    return 0;
}

// (input-lib2) the gyro axis signs of both platforms' sensors, the raw touch round trip, and the end to end walk the
// glues run: a sensor turn -> the platform's mapping -> Session -> where the cursor goes and where the click lands.
static int test_axes() {
    float yaw = 9, pitch = 9;
    // libnx: rotations/s about x (right), y (far end), z (up)
    pointer::hos_turn(0, 0, 0.25f, yaw, pitch);
    CHECK(yaw == -0.25f && pitch == 0);                  // + z = nose left
    pointer::hos_turn(0, 0, -0.25f, yaw, pitch);
    CHECK(yaw == 0.25f && pitch == 0);                   // - z = nose right
    pointer::hos_turn(0.1f, 0, 0, yaw, pitch);
    CHECK(yaw == 0 && pitch == -0.1f);                   // + x = far end up
    pointer::hos_turn(-0.1f, 0, 0, yaw, pitch);
    CHECK(pitch == 0.1f);                                // - x = far end down
    pointer::hos_turn(0, 5.0f, 0, yaw, pitch);
    CHECK(yaw == 0 && pitch == 0);                       // a roll moves nothing
    pointer::hos_turn(NAN, 0, INFINITY, yaw, pitch);
    CHECK(yaw == 0 && pitch == 0);
    pointer::hos_turn(-1e9f, 0, 1e9f, yaw, pitch);
    CHECK(yaw == -64.0f && pitch == 64.0f);
    // SDL: rad/s about x (right), y (up), z (toward the player)
    const float pi = 3.14159265359f;
    pointer::sdl_turn(0, pi, 0, yaw, pitch);
    CHECK(std::fabs(yaw + 0.5f) < 1e-6f && pitch == 0);  // + y = nose left, half a turn a second
    pointer::sdl_turn(0, -pi, 0, yaw, pitch);
    CHECK(std::fabs(yaw - 0.5f) < 1e-6f);                // - y = nose right
    pointer::sdl_turn(-2 * pi, 0, 0, yaw, pitch);
    CHECK(yaw == 0 && std::fabs(pitch - 1.0f) < 1e-6f);  // - x = nose down
    pointer::sdl_turn(2 * pi, 0, 0, yaw, pitch);
    CHECK(std::fabs(pitch + 1.0f) < 1e-6f);              // + x = nose up
    pointer::sdl_turn(0, 0, 7.0f, yaw, pitch);
    CHECK(yaw == 0 && pitch == 0);                       // a roll moves nothing
    pointer::sdl_turn(NAN, -INFINITY, 0, yaw, pitch);
    CHECK(yaw == 0 && pitch == 0);
    // raw touch: every raw value the glue can write comes back unchanged
    for (int r = 0; r <= 4095; ++r) {
        float u = -1, v = -1;
        uint16_t x = 0, y = 0;
        pointer::from_vpad_raw(uint16_t(r), uint16_t(r < 1 ? 1 : r), u, v);
        CHECKV(u >= 0 && u <= 1 && v >= 0 && v <= 1);
        pointer::to_vpad_raw(u, v, x, y);
        CHECKV(x == r && y == (r < 1 ? 1 : r));
    }
    {
        float u = -1, v = -1;
        pointer::from_vpad_raw(0, 0, u, v);  // (y 0 is below the bottom row: the bottom edge)
        CHECK(u == 0 && v == 1);
        pointer::from_vpad_raw(65535, 65535, u, v);
        CHECK(u == 1 && v == 0);
    }
    // end to end, both sensors: a steady turn right-and-down for 0.4 s on a TV (gyro policy auto, docked / fullscreen)
    // moves the cursor right and down; A then lands there and the guest gets a touch right of and below the middle.
    for (int platform = 0; platform < 2; ++platform) {
        for (int dir = 0; dir < 4; ++dir) {
            const float sx = (dir & 1) ? -1.0f : 1.0f, sy = (dir & 2) ? -1.0f : 1.0f;  // + = right / down
            Session s;
            CHECK(parse_words("X:2000", "auto", s.words) == 0);
            In in = base_in(1000);
            in.popped = true, in.gyro = true;
            if (platform == 0) in.host.docked = true;        // Switch on the TV
            else in.host.mouse = true, in.host.fullscreen = true;  // Mac, fullscreen, size unknown
            const float turn = 0.1f;  // turns/s
            if (platform == 0) pointer::hos_turn(-sy * turn, 0, -sx * turn, in.yaw, in.pitch);
            else pointer::sdl_turn(-sy * turn * 6.28318530718f, -sx * turn * 6.28318530718f, 0, in.yaw, in.pitch);
            Out o{};
            for (int i = 0; i < 40; ++i) in.now += 10 * kMs, o = s.poll(in);
            CHECK(o.cursor && o.gyro_used && o.mode.controller_pointer);
            CHECK((o.cu - 0.5f) * sx > 0.05f && (o.cv - 0.5f) * sy > 0.05f);
            in.yaw = in.pitch = 0;
            for (int i = 0; i < 20; ++i) in.now += 10 * kMs, in.buttons = kA, o = s.poll(in);
            CHECK(o.touch.down && o.from_cursor && (o.touch.u - 0.5f) * sx > 0.05f && (o.touch.v - 0.5f) * sy > 0.05f);
            uint16_t gx = 0, gy = 0;
            pointer::to_vpad_raw(o.touch.u, o.touch.v, gx, gy);
            CHECK((int(gx) - 2048) * sx > 0 && (int(gy) - 2048) * sy < 0);  // the guest's y grows upwards
            CHECK(!(o.buttons & kA));
            in.buttons = 0, in.now += 10 * kMs, o = s.poll(in);
            CHECK(!o.touch.down);
        }
    }
    return 0;
}

int main() {
    test_screen();
    test_pointer_words();
    if (test_hotspots() || test_cursor() || test_mapping() || test_marker() || test_arbiter() || test_players() || test_session() || test_axes() ||
        fuzz_session() || fuzz_cursor() || fuzz_hold()) {
        std::printf("padkit_test: stopped after %d failures\n", fails);
        return 1;
    }
    if (fails) {
        std::printf("padkit_test: %d failures\n", fails);
        return 1;
    }
    std::printf("padkit_test: ok\n");
    return 0;
}

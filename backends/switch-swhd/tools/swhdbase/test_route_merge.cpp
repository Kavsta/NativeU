// SPDX-License-Identifier: MPL-2.0
// (asa-touch-ack) host test of runtime/src/yexp/route_merge.h: the game's controller while a YEXP_ROUTE plays.
// Synthetic pads only, no game data. The tap case follows one GamePad tap from the person's controller through the
// route merge, vpad_touch.h's panel bytes and the calibration of VPADGetTPCalibratedPointEx (854x480, as Unity asks)
// into a model of the touch phase machine Unity's Wii U player runs on every VPADRead sample (began on touch 1 +
// validity 0, ended on touch 0), as read from its TouchTracker code: the tap must give began, then ended, on the spot.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "hle/vpad_touch.h"
#include "yexp/route_merge.h"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static bool same(const pad::State& a, const pad::State& b) {
    return a.buttons == b.buttons && a.lx == b.lx && a.ly == b.ly && a.rx == b.rx && a.ry == b.ry && a.touch == b.touch &&
           a.tx == b.tx && a.ty == b.ty;
}
static uint16_t be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

// Unity's touch phases (0 began, 1 moved, 2 stationary, 3 ended); a fresh tracker counts as ended
struct Phase {
    int phase = 3;
    // one calibrated sample (touch, validity); returns true when the phase changed (Unity then sends the event)
    bool track(uint16_t touch, uint16_t validity) {
        const int old = phase;
        if (phase <= 2) phase = touch == 1 ? 2 : 3;
        else if (touch == 1 && validity == 0) phase = 0;
        return phase != old;
    }
};

int main() {
    using pad::State;
    State route;
    route.buttons = pad::kA;
    route.ry = -1.0f;
    State idle;
    idle.lx = 0.3f, idle.ry = 0.45f;  // stick drift, no button, no touch

    {  // unattended: the route alone, whatever the sticks do, and the latch stays off
        yexp::LiveLatch l;
        CHECK(same(yexp::route_merge(idle, route, l), route));
        State full = idle;
        full.lx = 1.0f, full.ry = -1.0f;  // a stick alone (a mod's synthetic swing) never takes over
        CHECK(same(yexp::route_merge(full, route, l), route));
        CHECK(!l.live.load());
        CHECK(same(yexp::route_merge(State{}, State{}, l), State{}));
    }
    {  // a button takes over: from then on the live controller with the route's presses added
        yexp::LiveLatch l;
        State b;
        b.buttons = pad::kB;
        b.lx = 0.25f;
        bool first = false;
        CHECK(same(yexp::route_merge(idle, route, l, &first), route) && !first);
        State o = yexp::route_merge(b, route, l, &first);
        CHECK(l.live.load() && first);
        first = false;
        yexp::route_merge(b, route, l, &first);
        CHECK(!first);  // the log line once
        CHECK(o.buttons == (pad::kA | pad::kB));
        CHECK(o.lx == 0.25f);                  // the route's left stick is at rest: the live one
        CHECK(o.ry == -1.0f);                  // the route's right stick is pushed: it wins
        o = yexp::route_merge(idle, State{}, l);  // sticky: later idle reads stay live
        CHECK(same(o, idle));
        State r2;
        r2.lx = 0.5f, r2.ly = -0.5f, r2.rx = 0.75f;
        o = yexp::route_merge(idle, r2, l);
        CHECK(o.lx == 0.5f && o.ly == -0.5f && o.rx == 0.75f && o.ry == 0.45f && o.buttons == 0);
        State rt;  // a route touch (TOUCH@x,y) wins over the live finger; no route touch keeps the live one
        rt.touch = true, rt.tx = 0.25f, rt.ty = 0.75f;
        State fing = idle;
        fing.touch = true, fing.tx = 0.5f, fing.ty = 0.5f;
        o = yexp::route_merge(fing, rt, l);
        CHECK(o.touch && o.tx == 0.25f && o.ty == 0.75f);
        o = yexp::route_merge(fing, State{}, l);
        CHECK(o.touch && o.tx == 0.5f && o.ty == 0.5f);
        o = yexp::route_merge(idle, rt, l);
        CHECK(o.touch && o.tx == 0.25f && o.ty == 0.75f);
    }
    {  // the tap of job 910: the pointer's A over "ok" (panel 0.7238, 0.6350) for 3 reads, then up
        yexp::LiveLatch l;
        Phase unity;
        vpadtouch::Raw last;
        int began = -1, ended = -1, began_x = -1, began_y = -1;
        for (int read = 0; read < 10; read++) {
            State live;
            if (read >= 4 && read < 7) live.touch = true, live.tx = 0.7238f, live.ty = 0.6350f;
            const State g = yexp::route_merge(live, State{}, l);  // a route with nothing held now
            last = vpadtouch::sample(g.touch, g.tx, g.ty, last);
            uint8_t st[0xAC] = {};
            vpadtouch::write_panel(st, true, last);
            // tpNormal (0x52) calibrated to 854x480 as system_stubs.cpp tp_to_screen does
            const int x = int(std::max<int>(be16(st + 0x52) - 92, 0) / 3883.0 * 854);
            const int y = int(std::max<int>(4095 - int(be16(st + 0x54)) - 254, 0) / 3694.0 * 480);
            if (unity.track(be16(st + 0x56), be16(st + 0x58))) {
                if (unity.phase == 0) began = read, began_x = x, began_y = y;
                if (unity.phase == 3) ended = read;
            }
        }
        CHECK(began == 4);
        CHECK(ended == 7);
        CHECK(std::abs(began_x - 618) <= 1 && std::abs(began_y - 304) <= 1);  // 0.7238 * 854, 0.6350 * 480
    }
    {  // model of the old pad::read (the route alone, so the game got State{}): the tap never begins (job 910). The pad::read
        // wiring itself is not under this host test (system_stubs.cpp): the rig run proves it
        Phase unity;
        vpadtouch::Raw last;
        bool began = false;
        for (int read = 0; read < 10; read++) {
            const State g = State{};  // what the game got
            last = vpadtouch::sample(g.touch, g.tx, g.ty, last);
            uint8_t st[0xAC] = {};
            vpadtouch::write_panel(st, true, last);
            if (unity.track(be16(st + 0x56), be16(st + 0x58)) && unity.phase == 0) began = true;
        }
        CHECK(!began);
    }
    std::printf("%s\n", fails ? "route_merge: FAILED" : "route_merge: ok");
    return fails ? 1 : 0;
}

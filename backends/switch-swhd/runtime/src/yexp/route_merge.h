// SPDX-License-Identifier: MPL-2.0
// (asa-touch-ack) The game's controller while a YEXP_ROUTE plays. Before: the route REPLACED the host's controller
// (pad::read returned the route alone), so in a person-present run (a person-present queue run, the route still taking the game
// to its level) no live button, stick or GamePad touch ever reached the game: HW job 910 drew the pointer and logged
// PAD-TOUCH on the "ok" button while the game saw "no touch" (ASA stuck on its tutorial card).
// Now: the route alone until the person's controller first presses a button or touches the screen (sticks do not
// count: drift, and a mod's synthetic stick (mods/camera.cpp swing), must not take over a run), so an unattended run
// stays exactly as scripted; from then on the live controller with the route's presses added (route buttons OR'd,
// a route stick that is not at rest wins, a route touch (asa-light2 TOUCH@x,y) wins). Injected presses
// (YEXP_TEST_KEYS, the debug server) count as the person's: that is how a rig proves the path. `first` (optional) is set
// on the one read that took over, for the log line. Pure logic, so the host test includes it.
#pragma once
#include <atomic>

#include "../scbl/pad.h"

namespace yexp {

struct LiveLatch {
    std::atomic<bool> live{false};  // the person has used the controller (sticky; any thread)
};

inline bool live_active(const pad::State& s) { return s.buttons != 0 || s.touch; }

inline pad::State route_merge(const pad::State& live, const pad::State& route, LiveLatch& latch, bool* first = nullptr) {
    if (!latch.live.load(std::memory_order_relaxed) && live_active(live) && !latch.live.exchange(true) && first) *first = true;
    if (!latch.live.load(std::memory_order_relaxed)) return route;
    pad::State o = live;
    o.buttons |= route.buttons;
    if (route.lx != 0) o.lx = route.lx;
    if (route.ly != 0) o.ly = route.ly;
    if (route.rx != 0) o.rx = route.rx;
    if (route.ry != 0) o.ry = route.ry;
    if (route.touch) o.touch = true, o.tx = route.tx, o.ty = route.ty;
    return o;
}

}  // namespace yexp

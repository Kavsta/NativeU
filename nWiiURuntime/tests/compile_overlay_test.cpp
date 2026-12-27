// yoshiload NWIIU_COMPILE_OVERLAY: show/hide logic of the async-build corner badge.
#include "runtime/compile_progress.h"

#include <cstdio>

using namespace nwii::runtime::progress;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static Snapshot q(uint64_t queued, uint64_t finished) {
    Snapshot s;
    s.async_queued = queued;
    s.async_finished = finished;
    return s;
}

int main() {
    {  // word off (old behaviour): async work never shows the badge
        Overlay o(false);
        CHECK(o.step(q(5, 0), 1000).mode == Mode::Hidden);
    }
    {  // empty queue: hidden
        Overlay o(true);
        CHECK(o.step(q(0, 0), 1000).mode == Mode::Hidden);
        CHECK(o.step(q(7, 7), 2000).mode == Mode::Hidden);  // old finished work only
    }
    {  // pending -> badge with count and bar; hides kAsyncHoldMs after the queue empties
        Overlay o(true);
        o.step(q(10, 10), 0);
        View v = o.step(q(14, 10), 100);
        CHECK(v.mode == Mode::Badge);
        CHECK(v.phase == kPhaseAsync);
        CHECK(v.live == 4);
        CHECK(v.total == 4 && v.done == 0);
        v = o.step(q(14, 12), 200);
        CHECK(v.live == 2 && v.done == 2 && v.fraction > 0.49f && v.fraction < 0.51f);
        v = o.step(q(15, 13), 300);  // more queued in the same episode
        CHECK(v.total == 5 && v.done == 3);
        v = o.step(q(15, 15), 400);
        CHECK(v.mode == Mode::Badge);  // hold
        CHECK(v.live == 0 && v.fraction > 0.99f);
        CHECK(o.step(q(15, 15), 300 + kAsyncHoldMs - 1).mode == Mode::Badge);
        CHECK(o.step(q(15, 15), 300 + kAsyncHoldMs + 1).mode == Mode::Hidden);
        v = o.step(q(16, 15), 5000);  // new episode starts its own bar
        CHECK(v.mode == Mode::Badge && v.total == 1 && v.done == 0);
    }
    {  // the prewarm card still wins over the async badge
        Overlay o(true);
        Snapshot s = q(3, 0);
        s.replay_total = 100;
        s.replay_done = 10;
        CHECK(o.step(s, 10).mode == Mode::Card);
    }
    {  // live stall badge unchanged when no async work
        Overlay o(true);
        Snapshot s;
        s.live = 1;
        View v = o.step(s, 10);
        CHECK(v.mode == Mode::Badge && v.phase != kPhaseAsync);
    }
    {  // env word
        CHECK(async_overlay_enabled(nullptr));
        CHECK(async_overlay_enabled("1"));
        CHECK(!async_overlay_enabled("0"));
        View v;
        v.mode = Mode::Badge;
        v.phase = kPhaseAsync;
        v.live = 3;
        v.done = 1;
        v.total = 4;
        CHECK(format_status(v) == "compiling 3 (1/4)");
    }
    if (fails == 0) std::puts("compile_overlay_test ok");
    return fails == 0 ? 0 : 1;
}

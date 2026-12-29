// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p9audio) licence TBD by USER. Host tests of runtime/src/audio_health.h: the words, the per-window counters,
// the audout drain (YEXP_AUDOUT_DRAIN) against a model of audout
// (one released buffer per GetReleased call, one autoclear event per wake). Synthetic data only.
#include "audio_health.h"

#include <cstdio>
#include <deque>
#include <vector>

static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(c)) { ++g_fail; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } \
    } while (0)

using namespace audiohealth;

// audout model: `queued` plays in order, one buffer per tick; finished buffers go to `released`; the event is set on
// any finish and cleared by a wake. The thread wakes on ticks it may run (not stalled) when the event is set.
struct Audout {
    std::deque<int> queued, released;
    bool event = false;
    int dry = 0;
    void tick() {
        if (queued.empty()) { ++dry; return; }
        released.push_back(queued.front());
        queued.pop_front();
        event = true;
    }
};
struct Result { int dry_after; size_t min_depth_after; uint32_t drained; };
// stalls: the thread cannot run on these ticks; depth measured from tick `from`
static Result simulate(bool drain, const std::vector<std::pair<int, int>>& stalls, int ticks, int from, int late_every) {
    Audout a;
    for (int i = 0; i < 4; ++i) a.queued.push_back(i);
    Result r{0, 99, 0};
    int dry_before = 0;
    for (int t = 0; t < ticks; ++t) {
        if (t == from) dry_before = a.dry;
        a.tick();
        bool stalled = false;
        for (auto& s : stalls) stalled |= t >= s.first && t < s.second;
        if (late_every && t % late_every == 0) stalled = true;  // a one-tick wake delay now and then
        if (!stalled && a.event) {
            a.event = false;
            if (a.released.empty()) continue;
            int first = a.released.front();
            a.released.pop_front();
            r.drained += refill_released(
                first, drain, 4, [&](int b) { a.queued.push_back(b); },
                [&](int& b) {
                    if (a.released.empty()) return false;
                    b = a.released.front();
                    a.released.pop_front();
                    return true;
                });
        }
        if (t >= from && a.queued.size() < r.min_depth_after) r.min_depth_after = a.queued.size();
    }
    r.dry_after = a.dry - dry_before;
    return r;
}

int main() {
    // words
    CHECK(prio_word(nullptr) == 0);
    CHECK(prio_word("") == 0);
    CHECK(prio_word("0") == 0);
    CHECK(prio_word("1") == 0x2A);
    CHECK(prio_word("0x2A") == 0x2A);
    CHECK(prio_word("0x2B") == 0x2B);
    CHECK(prio_word("28") == 28);
    CHECK(prio_word("43") == 43);
    CHECK(prio_word("27") == 0);
    CHECK(prio_word("44") == 0);
    CHECK(prio_word("0x2C") == 0);
    CHECK(prio_word("12x") == 0);
    CHECK(prio_word("30x") == 0);
    CHECK(prio_word("0x2Bz") == 0);
    CHECK(prio_word("-1") == 0);
    CHECK(prio_word("11") == 0);
    CHECK(drain_word(nullptr));
    CHECK(drain_word("1"));
    CHECK(drain_word(""));
    CHECK(!drain_word("0"));
    CHECK(drain_word("00"));
    // counters
    {
        Window w;
        Snapshot s0 = w.take();
        CHECK(s0.ring_min == kNone && s0.pulls == 0);
        w.pull(960, 128);
        w.pull(100, 128);
        w.pull(2000, 128);
        w.pull(0, 128);
        w.ax_frame(-5, true);
        w.ax_frame(0, true);
        w.ax_frame(2500000, true);
        w.ax_frame(3000000, true);
        w.ax_frame(7000000, true);
        w.ax_frame(9000000, false);  // overruns: counted apart, not as wake latency
        w.ax_frame(-1, false);
        w.out_refill(2666666, 10666666, 0);
        w.out_refill(12000000, 10666666, 2);
        w.out_refill(10666666, 10666666, 1);
        Snapshot s = w.take();
        CHECK(s.pulls == 4);
        CHECK(s.underrun_events == 2);
        CHECK(s.underrun_frames == 28 + 128);
        CHECK(s.ring_min == 0);
        CHECK(s.ring_max == 2000);
        CHECK(s.ax_frames == 7);
        CHECK(s.ax_overruns == 2);
        CHECK(s.ax_overrun_max_ns == 9000000);
        CHECK(s.ax_late_max_ns == 7000000);
        CHECK(s.ax_late_over_3ms == 1);
        CHECK(s.out_refills == 3);
        CHECK(s.out_gap_max_ns == 12000000);
        CHECK(s.out_dry == 1);
        CHECK(s.out_drained == 3);
        Snapshot e = w.take();  // take() resets the window
        CHECK(e.pulls == 0 && e.underrun_events == 0 && e.underrun_frames == 0 && e.ring_min == kNone && e.ring_max == 0);
        CHECK(e.ax_frames == 0 && e.ax_late_max_ns == 0 && e.ax_late_over_3ms == 0 && e.ax_overruns == 0 && e.ax_overrun_max_ns == 0);
        CHECK(e.out_refills == 0 && e.out_gap_max_ns == 0 && e.out_dry == 0 && e.out_drained == 0);
        w.pull(500, 128);
        CHECK(w.take().ring_min == 500);
        w.pull(128, 128);  // exactly enough: no underrun
        Snapshot x = w.take();
        CHECK(x.underrun_events == 0 && x.underrun_frames == 0 && x.pulls == 1);
        CHECK(&window() == &window());
    }

    // refill_released: limits
    {
        int refilled = 0, asked = 0;
        auto ref = [&](int) { ++refilled; };
        auto many = [&](int& b) { ++asked; b = 7; return true; };
        CHECK(refill_released(1, true, 4, ref, many) == 3 && refilled == 4 && asked == 3);
        refilled = asked = 0;
        CHECK(refill_released(1, false, 4, ref, many) == 0 && refilled == 1 && asked == 0);
        refilled = asked = 0;
        auto none = [&](int&) { ++asked; return false; };
        CHECK(refill_released(1, true, 4, ref, none) == 0 && refilled == 1 && asked == 1);
        refilled = asked = 0;
        CHECK(refill_released(1, true, 1, ref, many) == 0 && refilled == 1 && asked == 0);
        std::vector<int> got;
        int src[] = {5, 6};
        int k = 0;
        refill_released(4, true, 4, [&](int b) { got.push_back(b); }, [&](int& b) { if (k == 2) return false; b = src[k++]; return true; });
        CHECK(got.size() == 3 && got[0] == 4 && got[1] == 5 && got[2] == 6);
    }

    // the audout model: a 3-tick stall strands buffers without the drain; the drain gets the queue back to 4
    {
        const std::vector<std::pair<int, int>> stall{{100, 103}};
        Result off = simulate(false, stall, 2000, 200, 0);
        Result on = simulate(true, stall, 2000, 200, 0);
        std::printf("model stall: old min depth %zu (drained %u), drain min depth %zu (drained %u)\n", off.min_depth_after,
                    off.drained, on.min_depth_after, on.drained);
        CHECK(off.min_depth_after < 3);  // the old loop never got its depth back
        CHECK(on.min_depth_after == 4);  // (measured after the wake: refilled)
        CHECK(on.drained >= 2);
        CHECK(off.drained == 0);
        // later one-tick wake delays: the stranded queue runs dry, the drained one does not
        Result off2 = simulate(false, {{100, 103}, {300, 302}}, 3000, 400, 7);
        Result on2 = simulate(true, {{100, 103}, {300, 302}}, 3000, 400, 7);
        std::printf("model jitter: old dry %d, drain dry %d\n", off2.dry_after, on2.dry_after);
        CHECK(off2.dry_after > 0);
        CHECK(on2.dry_after == 0);
        // without any stall both loops keep the full queue
        Result a = simulate(false, {}, 1000, 10, 0), b = simulate(true, {}, 1000, 10, 0);
        CHECK(a.min_depth_after == 4 && b.min_depth_after == 4 && a.dry_after == 0 && b.dry_after == 0);
    }

    std::printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "OK", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

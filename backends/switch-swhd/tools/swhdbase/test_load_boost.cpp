// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base port, licence TBD by USER) yexp_load_boost.h: the LoadBoost cases of NativeU's nx_clock_plan_test (ours),
// boot counted in swaps.
#include "yexp/yexp_load_boost.h"

#include <cstdio>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

using namespace yexp::loadboost;

int main() {
    {   // the GPU clock hold beside the boost
        CHECK(hold_may_set(false) && !hold_may_set(true));
        CHECK(!hold_wait_over(0, 0, 0) && !hold_wait_over(0, 3, 3));
        CHECK(!hold_wait_over(kHoldPeriodTicks - 1, 4, 4));
        CHECK(hold_wait_over(kHoldPeriodTicks, 4, 4) && hold_wait_over(kHoldPeriodTicks + 1, 3, 3));
        CHECK(hold_wait_over(0, boost_epoch(2, false), boost_epoch(1, true)));  // boost went off
        CHECK(hold_wait_over(0, boost_epoch(1, true), boost_epoch(0, false)));  // boost came on
        CHECK(hold_wait_over(0, boost_epoch(2, false), boost_epoch(0, false)));  // on and off between two looks
        CHECK(hold_wait_over(0, boost_epoch(1, false), boost_epoch(1, true)));  // off by the applet hook (no transition)
        CHECK(kHoldPeriodTicks == 20);
    }
    {   // nxboost: LoadBoost with a fake backend
        struct Fake {
            LoadBoost b; bool boosted = false; int calls = 0; bool ok = true;
            void tick(uint64_t t, bool load, uint64_t draws) {
                const int d = b.step(t, load, draws);
                if (d == 0) return;
                ++calls;
                if (ok) boosted = d > 0;
                b.applied(d, ok, t);
            }
        };
        Fake f; f.b.enabled = true;
        f.tick(0, false, 0); CHECK(f.boosted);                  // boot
        f.tick(1000, false, kBootSwapsOff - 1); CHECK(f.boosted);
        f.tick(2000, false, kBootSwapsOff); CHECK(!f.boosted);  // first title frames: off
        f.tick(3000, true, kBootSwapsOff); CHECK(f.boosted);    // episode opens
        f.tick(4000, true, kBootSwapsOff); CHECK(f.calls == 3); // no repeated calls
        f.tick(5000, false, kBootSwapsOff); CHECK(!f.boosted);  // episode closes
        f.tick(10000, true, kBootSwapsOff); CHECK(f.boosted);
        f.tick(10000 + kBoostMaxMs - 1, true, kBootSwapsOff); CHECK(f.boosted);
        f.tick(10000 + kBoostMaxMs, true, kBootSwapsOff); CHECK(!f.boosted && f.b.caps == 1);  // cap
        f.tick(10000 + kBoostMaxMs + 1000, true, kBootSwapsOff); CHECK(!f.boosted);  // cooldown
        f.tick(10000 + kBoostMaxMs + kBoostCooldownMs, true, kBootSwapsOff); CHECK(f.boosted);  // back
        f.b.suspend(); f.tick(200000, true, kBootSwapsOff); CHECK(!f.boosted);  // applet focus lost / exit
        f.tick(200500, true, kBootSwapsOff); CHECK(!f.boosted);
        f.b.resume(); f.tick(201000, true, kBootSwapsOff); CHECK(f.boosted);
        // disabled: never calls
        Fake g; g.tick(0, true, 0); CHECK(g.calls == 0);
        // failing backend: gives up after kBoostMaxFails, then stays quiet
        Fake h; h.b.enabled = true; h.ok = false;
        for (int i = 0; i < 10; ++i) h.tick(1000 * i, true, 0);
        CHECK(h.calls == kBoostMaxFails && !h.b.enabled && !h.boosted);
    }
    {   // before the first present the frames count as stopped, however early it is
        LoadBoost b;
        CHECK(b.presents_stopped(0));
    }
    {   // best5: LOAD_BOOST=2 present-gap mode
        CHECK(parse_load_boost(nullptr) == 0 && parse_load_boost("0") == 0 && parse_load_boost("") == 0);
        CHECK(parse_load_boost("1") == 1 && parse_load_boost("2") == 2 && parse_load_boost("yes") == 1);
        struct Fake {
            LoadBoost b; bool boosted = false; int calls = 0;
            void tick(uint64_t t, bool load, uint64_t presents) {
                b.note_presents(t, presents);
                const int d = b.step(t, load, kBootSwapsOff);  // boot done
                if (d == 0) return;
                ++calls; boosted = d > 0; b.applied(d, true, t);
            }
        };
        Fake f; f.b.enabled = true; f.b.gap_mode = true;
        uint64_t t = 0, p = 0;
        for (int i = 0; i < 10; ++i) f.tick(t += 33, false, ++p);  // 30 fps: no boost
        CHECK(!f.boosted && f.calls == 0);
        CHECK(f.b.stall_threshold() == kBoostGapMs);   // 33 ms frames: the floor (1000 ms) rules
        f.tick(t += 400, false, p); CHECK(!f.boosted);  // 433 ms: under the gap
        f.tick(t += 500, false, p); CHECK(!f.boosted);  // 933 ms: still under
        f.tick(t += 200, false, p); CHECK(f.boosted && f.b.gap_boosts == 1);  // 1133 ms without a present: stall
        f.tick(t += 5000, false, p); CHECK(f.boosted);  // long guest-bound load
        // the device steps this from a 50 ms timer thread (no presents needed to evaluate): a stall is seen
        // within one tick of crossing the gap
        {
            Fake q; q.b.enabled = true; q.b.gap_mode = true; uint64_t qt = 0, qp = 0;
            for (int i = 0; i < 8; ++i) q.tick(qt += 33, false, ++qp);
            const uint64_t last = qt;
            while (!q.boosted && qt < last + 1000) q.tick(qt += 50, false, qp);
            CHECK(q.boosted && qt - last <= q.b.gap_ms + 50);
        }
        f.tick(t += 33, false, ++p); CHECK(!f.boosted);  // best5c: the first present after the stall ends it
        f.tick(t += 33, false, ++p); CHECK(!f.boosted);
        // slow but steady frames (200 ms each) are a cadence, not a stall
        for (int i = 0; i < 10; ++i) f.tick(t += 200, false, ++p);
        CHECK(!f.boosted);
        // several presents inside one 100 ms step count as several normal presents
        f.tick(t += 1200, false, p); CHECK(f.boosted);
        f.tick(t += 100, false, p += 4); CHECK(!f.boosted);  // presents again: off at once
        // cap + cooldown still apply to a stall
        f.tick(t += 1200, false, p); CHECK(f.boosted);
        const uint64_t on_at = t;
        f.tick(on_at + kBoostMaxMs, false, p); CHECK(!f.boosted && f.b.caps == 1);
        f.tick(on_at + kBoostMaxMs + 1000, false, p); CHECK(!f.boosted);  // cooldown while still stalled
        f.tick(on_at + kBoostMaxMs + kBoostCooldownMs, false, p); CHECK(f.boosted);
        // best5c: an open LOAD-BLOCK episode no longer holds the boost while frames render (hw22/hw23: hub 2.3 fps
        // boosted -> 9.8 after); it boosts only once the presents stop, and drops at the first present
        Fake g; g.b.enabled = true; g.b.gap_mode = true; t = 0; p = 0;
        for (int i = 0; i < 10; ++i) g.tick(t += 33, true, ++p);
        CHECK(!g.boosted && g.calls == 0);
        Fake m1; m1.b.enabled = true; t = 0; p = 0;  // mode 1 (gap_mode off): same rule for its load episodes
        for (int i = 0; i < 30; ++i) m1.tick(t += 300, true, ++p);  // a slow scene rendering inside an episode
        CHECK(!m1.boosted && m1.calls == 0);
        for (int k = 0; k < 25; ++k) m1.tick(t += 50, true, p);    // the presents stop (file load)
        CHECK(m1.boosted);
        m1.tick(t += 50, true, ++p); CHECK(!m1.boosted);           // first present: off, episode still open
        for (int k = 0; k < 25; ++k) m1.tick(t += 50, false, p);   // no episode: mode 1 never gap-boosts
        CHECK(!m1.boosted && m1.b.gap_boosts == 0);
        Fake h; h.b.enabled = true; t = 0; p = 0;
        h.tick(t += 33, false, ++p); h.tick(t += 5000, false, p); CHECK(!h.boosted);
        // HW 12-23 regression: a steady slow scene (title at ~3.5 fps, 285 ms frames, polled every 50 ms by the
        // timer thread) never boosts - a 250 ms gap rule kept FastLoad (GPU at minimum) on and halved its fps
        {
            Fake s; s.b.enabled = true; s.b.gap_mode = true; uint64_t st = 0, sp = 0;
            for (int i = 0; i < 60; ++i) {
                for (int k = 0; k < 5; ++k) s.tick(st += 50, false, sp);  // 250 ms of polls without a present
                s.tick(st += 35, false, ++sp);                             // the 285 ms frame lands
            }
            CHECK(!s.boosted && s.calls == 0 && s.b.gap_boosts == 0);
            CHECK(s.b.median_interval() == 285 && s.b.stall_threshold() == 4 * 285);
            for (int k = 0; k < 28; ++k) s.tick(st += 50, false, sp);    // 1400 ms with no frame: a real stall
            CHECK(s.boosted && s.b.gap_boosts == 1);
        }
        {   // very slow steady frames (600 ms): the threshold rises to 4x the median (2400 ms)
            Fake s; s.b.enabled = true; s.b.gap_mode = true; uint64_t st = 0, sp = 0;
            for (int i = 0; i < 20; ++i) s.tick(st += 600, false, ++sp);
            CHECK(s.b.stall_threshold() == 2400);
            s.tick(st += 1500, false, sp); CHECK(!s.boosted);
            s.tick(st += 1000, false, sp); CHECK(s.boosted);
        }
        // HW 12-23 hub lock-in: a slow scene (285 ms frames) that gets slower while boosted (FastLoad = GPU at
        // minimum -> 700 ms frames) must not latch: one real stall boosts once, every present drops it
        {
            Fake s; s.b.enabled = true; s.b.gap_mode = true; uint64_t st = 0, sp = 0;
            for (int i = 0; i < 20; ++i) s.tick(st += 285, false, ++sp);
            for (int k = 0; k < 26; ++k) s.tick(st += 50, false, sp);  // 1300 ms load hitch
            CHECK(s.boosted);
            int boosted_frames = 0;
            for (int i = 0; i < 100; ++i) {
                const uint64_t frame = s.boosted ? 700 : 285;           // boost slows the frames
                for (uint64_t e = 50; e < frame; e += 50) s.tick(st += 50, false, sp);
                s.tick(st += frame % 50 == 0 ? 50 : frame % 50, false, ++sp);
                if (s.boosted) ++boosted_frames;
            }
            CHECK(!s.boosted && boosted_frames == 0 && s.b.gap_boosts == 1);
        }
        // no present seen yet (before the renderer): gap mode waits for the first present (boot rule covers it)
        Fake k; k.b.enabled = true; k.b.gap_mode = true;
        k.tick(10000, false, 0); CHECK(!k.boosted);
    }
    if (g_failures == 0) std::printf("test_load_boost: PASS\n");
    return g_failures == 0 ? 0 : 1;
}

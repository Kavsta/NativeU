// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base port, licence TBD by USER) YEXP_LOAD_BOOST: the console's own CPU boost mode (appletSetCpuBoostMode FastLoad:
// CPU 1785 MHz, GPU at its minimum, the official mode retail games use while loading) only while nothing renders.
// Pure state machine ported from our NativeU nx/clock_plan.h LoadBoost (nxboost / best5 / best5c, HW-tuned 12-23);
// host test tools/swhdbase/test_load_boost.cpp; the applet calls are in yexp_load_boost_switch.cpp.
//   YEXP_LOAD_BOOST = 0 (default: never) | 1 (boot: until the game's kBootSwapsOff-th swap) | 2 (1 + present-gap stalls:
//                     on while no swap comes for max(YEXP_LOAD_BOOST_GAP_MS (1000), 4 x the median recent frame
//                     interval), off at the FIRST swap). Caps: kBoostMaxMs on, then kBoostCooldownMs off; Normal at
//                     focus loss and on the way out.
// Rule: boost while loading only, never held during play; no other clock is touched.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace yexp::loadboost {

inline constexpr uint64_t kBootSwapsOff = 30;  // the boot (pack load, prewarm, the game's start) ends at this swap
inline constexpr uint64_t kBoostMaxMs = 60'000;       // longest continuous boost
inline constexpr uint64_t kBoostCooldownMs = 30'000;  // off this long after the cap
inline constexpr int kBoostMaxFails = 3;              // failed enables in a row: give up (applet mode, old HOS)

// nxboost: load-episode -> boost state machine. step() returns +1 (turn boost on now), -1 (turn it off now), 0.
// The caller applies the call and reports the result with applied().
inline constexpr uint64_t kBoostGapMs = 1000;  // minimum present gap that counts as a stall (LOAD_BOOST=2)
inline constexpr uint64_t kBoostGapMedianX = 4;  // ... and at least this many times the median recent interval
inline constexpr size_t kBoostGapWindow = 15;    // recent present intervals kept for that median
inline constexpr uint32_t kBoostCadence = 4;  // presents in a row under the gap = normal cadence again

// "1" -> 1, "2" -> 2, other set non-"0" values -> 1, unset/"0" -> 0.
inline int parse_load_boost(const char* v) {
    if (!(v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0'))) return 0;
    return (v[0] == '2' && v[1] == '\0') ? 2 : 1;
}

struct LoadBoost {
    bool enabled{false}, on{false}, boot_done{false}, suspended{false};
    uint64_t on_since{0}, cool_until{0}, transitions{0}, caps{0};
    int fails{0};
    // LOAD_BOOST=2: present-gap tracking (note_presents() before step()).
    bool gap_mode{false};
    uint64_t gap_ms{kBoostGapMs}, last_presents{0}, last_present_ms{0}, gap_boosts{0};
    uint32_t cadence{kBoostCadence};
    bool seen_present{false};
    std::array<uint64_t, kBoostGapWindow> intervals{};
    size_t n_intervals{0}, next_interval{0};
    // Median of the recent per-present intervals (0 when none yet).
    uint64_t median_interval() const {
        if (n_intervals == 0) return 0;
        std::array<uint64_t, kBoostGapWindow> v = intervals;
        std::sort(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n_intervals));
        return v[n_intervals / 2];
    }
    // Present gap that counts as a stall: never below gap_ms, and well above the scene's own steady frame time.
    uint64_t stall_threshold() const {
        const uint64_t m = median_interval() * kBoostGapMedianX;
        return m > gap_ms ? m : gap_ms;
    }
    void note_presents(uint64_t now_ms, uint64_t presents) {
        if (presents == last_presents) return;
        if (seen_present) {
            const uint64_t gap = now_ms - last_present_ms;
            const uint64_t n = presents - last_presents;
            const bool normal = gap < stall_threshold();
            intervals[next_interval] = gap / n;  // per-present interval (several presents may land between polls)
            next_interval = (next_interval + 1) % kBoostGapWindow;
            if (n_intervals < kBoostGapWindow) ++n_intervals;
            if (normal) cadence = static_cast<uint32_t>(cadence + n > kBoostCadence ? kBoostCadence : cadence + n);
            else cadence = 0;
        }
        seen_present = true;
        last_presents = presents;
        last_present_ms = now_ms;
    }
    // A stall: no present for the stall threshold. (cadence is kept for the log/tests only; it no longer holds the boost.)
    bool gap_stall(uint64_t now_ms) const {
        if (!gap_mode || !seen_present) return false;
        return presents_stopped(now_ms);
    }
    // best5c (all modes): no present for the stall threshold (true before the first present). FastLoad drops the GPU
    // to minimum, so it only helps while nothing renders: hw22/hw23 scenes ran 1.4-3 fps boosted, 7-10 after.
    bool presents_stopped(uint64_t now_ms) const {
        return !seen_present || now_ms - last_present_ms >= stall_threshold();  // any present ends it
    }
    // want_load: a load episode is open (the fork has none yet: false). swaps: guest swaps so far (boot ends at kBootSwapsOff).
    int step(uint64_t now_ms, bool want_load, uint64_t swaps) {
        if (!boot_done && swaps >= kBootSwapsOff) boot_done = true;
        if (!enabled) return 0;
        if (suspended) return on ? (++transitions, -1) : 0;
        const bool stall = gap_stall(now_ms);
        // a LOAD-BLOCK episode only boosts while the presents have stopped (best5c; it used to hold through renders)
        const bool want = (want_load && presents_stopped(now_ms)) || !boot_done || stall;
        if (on) {
            if (!want) return ++transitions, -1;
            if (now_ms - on_since >= kBoostMaxMs) {
                ++caps;
                cool_until = now_ms + kBoostCooldownMs;
                return ++transitions, -1;
            }
            return 0;
        }
        if (want && now_ms >= cool_until) {
            if (stall && !want_load && boot_done) ++gap_boosts;
            return ++transitions, +1;
        }
        return 0;
    }
    // Report the result of the call step() asked for (+1 or -1).
    void applied(int dir, bool ok, uint64_t now_ms) {
        if (dir > 0) {
            if (ok) { on = true; on_since = now_ms; fails = 0; }
            else if (++fails >= kBoostMaxFails) enabled = false;
        } else if (dir < 0) {
            on = false;  // even a failed Normal: do not keep believing we are boosted
        }
    }
    // Applet focus lost / exit asked / shutdown: Normal now and stay off until resume().
    void suspend() { suspended = true; }
    void resume() { suspended = false; }
};

// The GPU clock hold (yexp_clock_switch.cpp, YEXP_GPU_MHZ) beside the boost, as NativeU's g_boost_hold: no clock is set
// while the boost is on (FastLoad is CPU 1785 with the GPU at its minimum; a held GPU clock on top of it is more power
// than the official mode), and the held clock is set again at once when the boost goes off, not at the next 2 s period.
inline constexpr int kHoldPeriodTicks = 20;  // 100 ms ticks between two sets
inline bool hold_may_set(bool boost_on) { return !boost_on; }
// The boost epoch changes with every switch, so one that went on and off between two looks is still seen.
inline uint64_t boost_epoch(uint64_t transitions, bool on) { return transitions * 2 + (on ? 1 : 0); }
inline bool hold_wait_over(int ticks, uint64_t epoch, uint64_t epoch_at_set) {
    return ticks >= kHoldPeriodTicks || epoch != epoch_at_set;
}

}  // namespace yexp::loadboost

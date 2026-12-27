// nxslow: CPU clock words for the Switch build (pure logic, unit tested in tests/nx_clock_plan_test.cpp).
//
//   NWIIU_NX_CPU_MHZ=<MHz>   run the CPU at this official rate for the whole session (clkrst, pcv before 8.0.0);
//                           the rate is restored at exit and re-applied when the system changes it (dock/undock).
//                           Accepted: the stock rates 1020, 1224, 1326, 1428, 1581, 1683, 1785 (no overclock).
//   NWIIU_NX_CPU_TEST_MHZ=<MHz>  test only (nx/cpu_test_clock.h): wins over NWIIU_NX_CPU_MHZ, logs the read-back.
//   NWIIU_NX_BOOST_LOAD=1    the console's own "boost mode" (appletSetCpuBoostMode FastLoad: CPU 1785 MHz, GPU at
//                           its minimum) while the title boots: shader prewarm + the guest's start, until the GPU
//                           has drawn kBoostDrawsOff draws in total (the first real pictures); then normal mode.
//   NWIIU_NX_LOAD_BOOST=1    (nxboost, default off) the same boost mode, but for every LOAD: on while the boot runs
//                           (best5c: an episode boosts only while no present comes for the stall threshold)
//                           (until kBoostDrawsOff draws) and while a LOAD-BLOCK episode is open; Normal when it
//                           closes. Caps: kBoostMaxMs continuous, then kBoostCooldownMs off. Always Normal at
//                           exit / applet focus loss. Supersedes NWIIU_NX_BOOST_LOAD when both are set.
//   NWIIU_NX_LOAD_BOOST=2    (best5) =1 plus present-gap mode: also on while the game shows no new frame for
//                           the stall threshold - a guest-bound load stall after the files were read, when the GPU
//                           idles anyway - and off again at the FIRST present (best5c: no cadence hold; HW 12-23 hub
//                           3 fps: FastLoad lowers the GPU clock, frames slowed, the hold kept it on). Threshold = max(NWIIU_NX_LOAD_BOOST_GAP_MS (default 1000),
//                           kBoostGapMedianX x the median of the last kBoostGapWindow present intervals), so a slow
//                           but steady scene (HW 12-23: the title at ~3.5 fps, 250-300 ms frames, went 4 -> 2 fps when a
//                           250 ms gap kept FastLoad on and the GPU at minimum) never boosts. Same caps / cooldown.
//
// Hardware context (nxslow 2026-12-22): Horizon runs applications at 1020 MHz by default; the game was CPU bound
// on one core (guest thread) everywhere we measured.
#pragma once
#include <cstddef>
#include <algorithm>
#include <array>

#include <cstdint>
#include <cstdlib>

namespace nwii::nx::clockplan {

inline constexpr uint32_t kRatesMhz[] = {1020, 1224, 1326, 1428, 1581, 1683, 1785};
inline constexpr uint64_t kBoostDrawsOff = 300;  // ~30 title frames (title ~10 draws a frame)

// Returns the rate in Hz, or 0 (unset, malformed or not a stock rate: leave the clock alone).
inline uint32_t parse_cpu_mhz(const char* v) {
    if (v == nullptr || v[0] == '\0') return 0;
    char* end = nullptr;
    const long mhz = std::strtol(v, &end, 10);
    if (end == v || *end != '\0') return 0;
    for (uint32_t r : kRatesMhz) {
        if (static_cast<long>(r) == mhz) return r * 1000000u;
    }
    return 0;
}

inline bool flag_on(const char* v) { return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0'); }

// Boost-mode state machine: on at start (when asked), off once the GPU has drawn `kBoostDrawsOff` draws.
struct BoostLoad {
    bool requested{false}, active{false}, finished{false};
    // Returns +1 = turn boost on now, -1 = turn it off now, 0 = nothing to do.
    int step(uint64_t draws_total) {
        if (!requested || finished) return 0;
        if (!active) {
            active = true;
            return draws_total >= kBoostDrawsOff ? (finished = true, active = false, 0) : +1;
        }
        if (draws_total >= kBoostDrawsOff) {
            active = false;
            finished = true;
            return -1;
        }
        return 0;
    }
};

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
    if (!flag_on(v)) return 0;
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
    // want_load: a LOAD-BLOCK episode is open. draws_total: GPU draws so far (boot ends at kBoostDrawsOff).
    int step(uint64_t now_ms, bool want_load, uint64_t draws_total) {
        if (!boot_done && draws_total >= kBoostDrawsOff) boot_done = true;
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

}  // namespace nwii::nx::clockplan

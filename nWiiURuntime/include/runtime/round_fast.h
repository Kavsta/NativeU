#pragma once
// nxround (2026-12-24): a cheaper parallel-scheduler round, word NWIIU_NX_ROUND_FAST=1 | verify (default 0 = today's
// code). nxcensus20 (best20 rig, Yoshi level): ~655 rounds/f, ~17.4 ms/f gated hold, threads_ = 21 entries while only
// ~1.8 are ready per pick. Every round walked all of threads_ (a deque of ~1 KiB Thread objects, so one or two cache
// lines per entry, often written by the other worker) up to four times: wake_elapsed_sleepers, the pick for each
// tried core and the starve-guard pass; sync_direct_ok walked it once more per MP task boundary.
//
// With the word:
//   * ready hint: Machine::ready_hint_ holds every thread that may be ready (a superset). A thread only becomes
//     ready through enqueue() or creation as ready (main thread, add_thread) or a save-state load; each of those
//     adds it (once: Thread::in_ready_hint). The fast pick first drops entries that are no longer ready, then runs the
//     unchanged eligibility tests over the hint only. The deque position (Thread::order, fixed at creation and
//     re-numbered on load) is the last tie-break: the old scan took the first deque entry among equal keys
//     (priority + enqueue sequence for the pick, ready tick for the starve guard), so (key, order) picks the same
//     thread. The pinned-core test (core_available) is evaluated once per pick instead of once per candidate.
//   * sleeper floor: Machine::sleep_floor_ <= the wake tick of every sleeping waiter (lowered at the two places that
//     start a timed sleep, recomputed by every full scan, 0 after a load). Below it no sleeper is due, so the scan
//     (and with no sleeper at all, the clock read) is skipped. A full scan still wakes in deque order.
//   * sync_direct_ok: the "higher-priority ready thread may take this core" test over the hint.
// Pick order, rotation, starve grants, callbacks begun, wake order: unchanged (round_fast_test proves it against the
// old scan, word off / on / verify). verify (=2) runs both picks and both sleeper decisions each time, uses the old
// result and counts (and prints the first 16) mismatches; nxgate gets ` roundfast=skip:..,scan:..,mismatch:..`.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "runtime/sched_shape.h"

namespace nwii::runtime::roundfast {

inline int word_from(const char* w) {
    if (w == nullptr || w[0] == '\0') return 0;
    if (std::string(w) == "verify") return 2;
    return std::atoi(w) > 0 ? 1 : 0;
}
inline int& word() {
    // nxsched: NWIIU_NX_SCHED=hostthreads implies the fast round unless this word is set (also to 0).
    static int w = [] {
        const char* e = std::getenv("NWIIU_NX_ROUND_FAST");
        const int implied = schedshape::implied_round_fast(e, schedshape::mode());
        return implied >= 0 ? implied : word_from(e);
    }();
    return w;
}

struct Counters {
    std::atomic<uint64_t> picks{}, sleep_skip{}, sleep_scan{}, mismatch{};
};
inline Counters& counters() {
    static Counters c;
    return c;
}

// Test hooks (negative controls). 1 = the fast pick breaks ties the wrong way (last deque entry); 2 = enqueue does not
// add to the ready hint; 3 = the sleeper floor is not lowered when a sleep starts.
inline std::atomic<int>& fault_for_test() {
    static std::atomic<int> f{0};
    return f;
}

inline void note_mismatch(const char* what, uint32_t core, uint32_t old_pick, uint32_t new_pick) {
    const uint64_t n = counters().mismatch.fetch_add(1, std::memory_order_relaxed);
    if (n < 16)
        std::fprintf(stderr, "roundfast: mismatch %s core=%u old=%08X new=%08X\n", what, core, old_pick, new_pick);
}

inline std::string take_line(uint64_t frames) {
    auto& c = counters();
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    char buf[128];
    std::snprintf(buf, sizeof buf, " roundfast=skip:%.1f,scan:%.1f,picks:%.1f,mismatch:%llu",
                  c.sleep_skip.exchange(0) / f, c.sleep_scan.exchange(0) / f, c.picks.exchange(0) / f,
                  static_cast<unsigned long long>(c.mismatch.load()));
    return buf;
}

}  // namespace nwii::runtime::roundfast

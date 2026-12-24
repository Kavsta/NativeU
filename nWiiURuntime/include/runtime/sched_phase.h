#pragma once
// fableF1 part A: NWIIU_SCHED_PHASE=1 (diagnostic, default off; needs NWIIU_NX_LOCK_CENSUS=1). Splits the parallel
// scheduler's gate holds (census "sched=") into the phases of one host_worker round, per Cafe core slot c0..c2, and
// appends to the nxgate: line:
//   " sched_phase=c0:ctl_top:<ms/f>/<n/f>,sleepers:..;c1:.." phase time and marks per frame
//   " sched_cnt=c0:slice:<n/f>,idle:..,pause:..,ctl_miss:..,wake_all:..,notify_one:..,repick:..,ready:<mean>,
//     threads:<mean>;.."
//   " sched_other=c0:<ms/f>,c1:..,c2:.." census sched hold minus the phase sum (self-check: under 5 % of sched=).
// Each host worker arms its thread once; every mark on a thread that is not armed (word off, cooperative loop,
// SDL main thread) costs one thread-local bool test. Times are wall time between two marks.
// Kept out of machine.h (header closure of the generated shards).

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime::schedphase {

enum Phase : uint32_t {
    kCtlTop,     // first host.ctl lock of the round (+ the park hand-over)
    kSleepers,   // thread-dump service + wake_elapsed_sleepers
    kAlarms,     // fire_due_alarms
    kPick,       // select_for_core over the tried cores, without kCb
    kCb,         // begin_callback (the AX mix)
    kDispatch,   // picked thread -> gate unlock
    kPost,       // after re-lock: framecost, notify, profile, advance_ticks
    kPrint,      // GATE-COST / nxgate / thread-trace lines (written under the gate)
    kRequeue,    // terminal handling / enqueue + finish_thread
    kCtlBot,     // budget check under host.ctl
    kIdleSleep,  // advance_idle_to from wake_earliest_sleeper (sleeps with the gate held)
    kIdleRound,  // the rest of a round that found nothing to run
    kPhases
};
inline constexpr const char* kPhaseName[kPhases] = {"ctl_top", "sleepers", "alarms",  "pick",   "cb",         "dispatch",
                                                    "post",    "print",    "requeue", "ctl_bot", "idle_sleep", "idle_round"};
enum Counter : uint32_t {
    kEndSlice, kEndIdle, kEndPause, kCtlMiss, kWakeAll, kNotifyOne, kRepick,
    kPicks, kReadySum, kThreadsSum,  // the last two are printed as means over kPicks
    kCounters
};
inline constexpr uint32_t kSlots = 3;

struct Slot {
    std::array<std::atomic<uint64_t>, kPhases> ns{}, n{};
    std::array<std::atomic<uint64_t>, kCounters> count{};
};
inline std::array<Slot, kSlots> g_slots{};

using Clock = uint64_t (*)();
inline uint64_t steady_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline Clock g_clock = &steady_ns;  // tests replace it before any thread runs

inline bool word_from_env(const char* name) {
    const char* e = std::getenv(name);
    return e != nullptr && e[0] == '1' && e[1] == '\0';
}
// Read on first use (not at static init: platform env defaults are set in main()). Tests may assign it.
inline bool& enabled() {
    static bool v = word_from_env("NWIIU_SCHED_PHASE") && word_from_env("NWIIU_NX_LOCK_CENSUS");
    return v;
}

inline thread_local bool t_armed = false;
inline thread_local uint32_t t_slot = 0;
inline thread_local uint64_t t_last = 0;

// Called by each host worker with its Cafe core slot.
inline void arm(uint32_t slot) {
    t_armed = enabled() && slot < kSlots;
    t_slot = slot;
    t_last = 0;
}
// The gate was just taken: start timing.
inline void begin() {
    if (t_armed) t_last = g_clock();
}
inline void charge(Phase p, uint64_t marks) {
    const uint64_t now = g_clock();
    auto& s = g_slots[t_slot];
    s.ns[p].fetch_add(now - t_last, std::memory_order_relaxed);
    if (marks != 0) s.n[p].fetch_add(marks, std::memory_order_relaxed);
    t_last = now;
}
// Time since the previous mark belongs to `p`.
inline void mark(Phase p) {
    if (t_armed) charge(p, 1);
}
// Same, for the first part of an interrupted phase (no mark counted).
inline void split(Phase p) {
    if (t_armed) charge(p, 0);
}
inline void count(Counter c, uint64_t v = 1) {
    if (t_armed) g_slots[t_slot].count[c].fetch_add(v, std::memory_order_relaxed);
}
// A phase nested in another: `outer` gets the time before it.
struct Nested {
    Phase inner;
    Nested(Phase outer, Phase in) : inner(in) { split(outer); }
    ~Nested() { mark(inner); }
    Nested(const Nested&) = delete;
    Nested& operator=(const Nested&) = delete;
};

// The three fields for `frames` frames; resets the accumulators. `sched_ns` = census scheduler hold of c0..c2 for
// the same window. Word off: empty.
inline std::string take_line(uint64_t frames, const std::array<uint64_t, kSlots>& sched_ns) {
    if (!enabled()) return {};
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    std::string phase = " sched_phase=", cnt = " sched_cnt=", other = " sched_other=";
    char buf[320];
    for (uint32_t s = 0; s < kSlots; ++s) {
        auto& slot = g_slots[s];
        std::snprintf(buf, sizeof buf, "%sc%u:", s ? ";" : "", s);
        phase += buf;
        cnt += buf;
        uint64_t sum = 0;
        for (uint32_t p = 0; p < kPhases; ++p) {
            const uint64_t ns = slot.ns[p].exchange(0), n = slot.n[p].exchange(0);
            sum += ns;
            std::snprintf(buf, sizeof buf, "%s%s:%.3f/%.1f", p ? "," : "", kPhaseName[p], ns / 1e6 / f, n / f);
            phase += buf;
        }
        std::array<uint64_t, kCounters> c{};
        for (uint32_t i = 0; i < kCounters; ++i) c[i] = slot.count[i].exchange(0);
        const double picks = c[kPicks] == 0 ? 1.0 : static_cast<double>(c[kPicks]);
        std::snprintf(buf, sizeof buf,
                      "slice:%.1f,idle:%.1f,pause:%.1f,ctl_miss:%.1f,wake_all:%.1f,notify_one:%.1f,repick:%.1f,"
                      "ready:%.1f,threads:%.1f",
                      c[kEndSlice] / f, c[kEndIdle] / f, c[kEndPause] / f, c[kCtlMiss] / f, c[kWakeAll] / f,
                      c[kNotifyOne] / f, c[kRepick] / f, c[kReadySum] / picks, c[kThreadsSum] / picks);
        cnt += buf;
        std::snprintf(buf, sizeof buf, "%sc%u:%.3f", s ? "," : "", s,
                      (static_cast<double>(sched_ns[s]) - static_cast<double>(sum)) / 1e6 / f);
        other += buf;
    }
    return phase + cnt + other;
}

}  // namespace nwii::runtime::schedphase

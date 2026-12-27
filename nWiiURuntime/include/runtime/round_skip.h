#pragma once
// yoshirounds (2026-12-26): budget-end rounds skipped when nothing can change their outcome, word
// NWIIU_NX_ROUND_SKIP=1 | verify (default 0 = today's code). Parallel scheduler only (host workers).
//
// Rig census (b1, Yoshi level, HW-like words incl. TIMED_PARK=1, gate37 NRO): ~335 scheduler rounds/f; on the
// Cafe core 1 worker (main) 85 slice-end rounds/f, 47 of them re-pick the main thread on its own core (sched_cnt
// repick). Those are quantum (budget) ends with nothing else to run on core 1: each costs a gate take (contended
// when the core 0/2 worker holds it), post / requeue / ctl / sleepers / alarms / pick / dispatch and a gate release,
// to land on the same thread.
//
// With the word, on a host worker that serves exactly one Cafe core and is not the audio-point worker:
//   * at every round dispatch (under the gate) the worker takes a snapshot: valid only when no queued callback and no
//     saved callback context exist, the core is not pinned by another thread, and no other thread is ready and
//     eligible on this core (affinity / pinned core; so neither a priority peer nor the starve guard can win). It
//     records the core's generation Machine::skip_gen_[core], CafeCoreinit's alarm generation and the round's
//     deadline = min(sleeper floor, alarm check tick) (both lower bounds kept under the gate: below them
//     wake_elapsed_sleepers and fire_due_alarms do nothing).
//   * skip_gen_[c] is bumped (release, under the gate) by every enqueue of a thread eligible on c and, for every core,
//     by each change that can turn a pick: queued callback, priority / affinity / pin change, a pinned thread
//     blocking, suspend / terminate / block of another thread, a new thread created ready, a timed sleep started, a
//     save-state load. arm_alarm bumps the alarm generation.
//   * at a quantum end with a valid snapshot, before taking the gate: unchanged generations, no thread-dump request,
//     no timed-park drain pending, guest time below the deadline, and (under host.ctl, the round's own run-control
//     lock) no pause / budget / terminal / shutdown and the slice's instructions keep the run under its budget. Then
//     the slice's instructions go to the guest clock (atomic add, also on the gated paths while the word is on) and
//     the run budget, and the thread goes on with a fresh quantum, as the round would have dispatched it. Anything
//     else: today's round.
// Why the guest sees the same: the round would requeue the thread (enqueue), wake no sleeper, fire no alarm, find no
// other eligible ready thread and pick it again on the same core (single-core worker: no rotation), so the only
// state it leaves behind is the thread's enqueue sequence / ready tick (overwritten by the thread's next enqueue
// before it is ever compared, since only ready threads are picked), the global enqueue counter (monotonic, order
// unchanged) and a guest thread-state word written ready then running (an interleaving where nobody read it in
// between). Reading a generation just before a concurrent bump is the interleaving where that change came right
// after this quantum end (the gate is free between the slice's end and the worker's lock()).
// verify (=2): no skip; at a quantum end the worker takes the gate, computes the same verdict under it, runs the
// round and counts verdict-skip rounds whose outcome differed (another pick / core, a sleeper woken, an alarm or a
// callback queued, a starve grant): ` rskip=...,vchk:<n/f>,vbad:<total>` and the first 8 printed.
// Census: nxgate line field ` rskip=skip:,budget:,gen:,alarm:,due:,ctl:,mail:,nosnap:,vchk:,vbad:` and, without the
// census, a `rskip:` line every 300 swaps. Boot line `nxroundskip: round_skip=1|verify`. featlog: round_skips.
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime::roundskip {

inline int word_from(const char* w) {
    if (w == nullptr || w[0] == '\0') return 0;
    if (std::string(w) == "verify") return 2;
    return std::atoi(w) > 0 ? 1 : 0;
}
// Read on first use; tests may assign before the workers start.
inline int& word() {
    static int w = word_from(std::getenv("NWIIU_NX_ROUND_SKIP"));
    return w;
}
inline bool on() { return word() != 0; }

enum Counter : uint32_t {
    kSnap,      // snapshots taken (valid) at a dispatch
    kNoSnap,    // dispatches on an eligible worker without a valid snapshot
    kBudget,    // quantum ends with a valid snapshot
    kSkip,      // rounds skipped
    kRefGen,    // refused: a core generation moved
    kRefAlarm,  // refused: an alarm was armed
    kRefDue,    // refused: guest time reached the deadline (sleeper / alarm)
    kRefCtl,    // refused: pause / budget / terminal / shutdown, or the run budget would be crossed
    kRefMail,   // refused: thread-dump request or timed-park drain pending
    kVerify,    // verify: verdict-skip rounds checked
    kCounters
};
inline constexpr const char* kName[kCounters] = {"snap",  "nosnap", "budget", "skip", "gen",
                                                 "alarm", "due",    "ctl",    "mail", "vchk"};
struct Counters {
    std::array<std::atomic<uint64_t>, kCounters> c{};
    std::atomic<uint64_t> mismatch{};  // verify: total, never reset
};
inline Counters& counters() {
    static Counters c;
    return c;
}
inline void count(Counter k) { counters().c[k].fetch_add(1, std::memory_order_relaxed); }

// Fault injection for the negative controls (tests only): 1 = enqueue bumps no generation, 2 = deadline ignored.
inline std::atomic<int>& fault_for_test() {
    static std::atomic<int> v{0};
    return v;
}

inline void note_mismatch(const char* what, uint32_t thread, uint32_t picked, uint32_t core, uint32_t picked_core) {
    const uint64_t n = counters().mismatch.fetch_add(1, std::memory_order_relaxed);
    if (n < 8)
        std::fprintf(stderr, "nxroundskip: MISMATCH %s thread=%08X picked=%08X core=%u picked_core=%u\n", what, thread,
                     picked, core, picked_core);
}

inline std::string take_line(uint64_t frames) {
    auto& c = counters();
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    std::string out = " rskip=";
    char buf[48];
    for (uint32_t k = 0; k < kCounters; ++k) {
        std::snprintf(buf, sizeof buf, "%s%s:%.1f", k ? "," : "", kName[k], c.c[k].exchange(0) / f);
        out += buf;
    }
    std::snprintf(buf, sizeof buf, ",vbad:%llu", static_cast<unsigned long long>(c.mismatch.load()));
    return out + buf;
}

}  // namespace nwii::runtime::roundskip

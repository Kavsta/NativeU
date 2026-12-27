#pragma once
// yoshigate (2026-12-26): MP task-queue imports without the big gate, word NWIIU_NX_MP_UNGATED=1 (default 0 = today).
//
// yoshiwaits rig census (wt1, Yoshi level, per frame): main's lock cost is the big gate bounced between the guest main
// worker and the Cafe 0+2 worker (~185 hand-offs each way, main parks 5.6 ms + spins 2.4 ms). Main takes the gate
// ~1300 times per frame and ~570 of those are MPInitTask + MPEnqueTask (14.5 forks/f x ~25 tasks), with
// MPGetTaskQInfo / MPTermTaskQ / MPWaitTaskQ around every fork; the T0 / T2 task threads add MPWaitTaskQ /
// MPRunTasksFromTaskQ polls. Those handlers only read and write the guest MP objects (task, queue, task array): no
// scheduler state, no other HLE table.
//
// With the word the lean import path (NWIIU_LEAN_IMPORT + NWIIU_GX2_LEAN=import, also the direct imports) runs them
// holding only the MP queue lock that NWIIU_NX_EXIT_FAST introduced (cafe_coreinit_mp.cpp); with this word that lock is
// taken by every MP handler (inside the gate on the gated path, lock order gate -> mp, as with EXIT_FAST) and by every
// task completion. The fast path runs the same body as the gated handler. It declines (touches nothing, the gated
// handler runs) whenever the call needs the scheduler or another gated table:
//   MPWaitTaskQ / MPWaitTaskQWithTimeout  wait not met (sleep), or NWIIU_NX_TIMED_PARK=mpq (waiter list + wakes)
//   MPTermTaskQ                           tasks still running (sleep-poll), or mpq and the call stops the queue
//   MPEnqueTask                           mpq and the queue is DONE (the enqueue restarts it: waiter wake)
//   MPStartTaskQ / MPStopTaskQ            mpq (waiter wake)
//   MPRunTasksFromTaskQ                   a task can be claimed (it starts a synchronous guest callback)
// Always ungated: MPInitTask, MPTermTask, MPGetTaskInfo, MPGet/SetTaskUserData, MPInitTaskQ, MPGetTaskQInfo,
// MPResetTaskQ, MPDequeTask(s).
// Why the guest sees the same: every reader / writer of an MP object in the runtime holds the MP lock, so each import
// is atomic against the others exactly as under the gate; an ungated import that ran between two gated ones is an
// interleaving the gate already allows (it is free between imports). No handler on the list blocks, reschedules or
// touches the clock, the run budget or a thread. Guest code reads the same words without any lock either way.
// Savestates are taken at run boundaries (workers parked at a round top), never inside an import.
//
// Census (NWIIU_NX_LOCK_CENSUS): " mpug=<ungated/f>,decl:<declined/f>" on the nxgate line; boot line
// "nxmpungated: mp_ungated=1". Featlog evidence: mp_ungated_calls.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime::mpungated {

inline int word_from(const char* v) {
    if (v == nullptr || v[0] == '\0') return 0;
    return std::atoi(v) > 0 ? 1 : 0;
}
// Read on first use; tests may assign before the coreinit handlers are registered.
inline int& word() {
    static int v = word_from(std::getenv("NWIIU_NX_MP_UNGATED"));
    return v;
}
inline bool on() { return word() != 0; }

struct Counters {
    std::atomic<uint64_t> ungated{}, declined{};
};
inline Counters& counters() {
    static Counters c;
    return c;
}
inline std::string take_line(uint64_t frames) {
    auto& c = counters();
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    char buf[80];
    std::snprintf(buf, sizeof buf, " mpug=%.1f,decl:%.1f", c.ungated.exchange(0) / f, c.declined.exchange(0) / f);
    return buf;
}

// Negative control: the ungated path skips the MP queue lock (TSan must report the race with the gated handlers).
inline std::atomic<bool>& no_mp_lock_for_test() {
    static std::atomic<bool> v{false};
    return v;
}

}  // namespace nwii::runtime::mpungated

// OSRendezvous arrival state (coreinit OSInitRendezvous / OSWaitRendezvous[WithTimeout]).
//
// Cafe OS keeps one arrival flag per core in the rendezvous: a waiter sets the flag of the core it
// runs on (OSGetCoreId), then waits until the flag of every core in its mask (bits 0-2) is set.
// Arrivals are per core, not a count: two threads on the same core are one arrival, and a caller
// whose own core is not in the mask still marks its core. Nothing clears the flags after a wait
// (also not on timeout); only OSInitRendezvous does.
//
// threads.cpp holds this behind the HLE's mutex and parks waiters on a condition variable; the
// logic is here so runtime/tools/rendezvous_test.cpp can check it without the guest runtime.
#pragma once
#include <cstdint>

namespace threads {
struct RendezvousCores {
    static constexpr uint32_t kCoreMask = 7;  // Espresso cores 0-2
    uint32_t arrived = 0;                     // bit n: core n has called OSWaitRendezvous since init

    void reset() { arrived = 0; }
    void arrive(uint32_t core) {
        if (core <= 2) arrived |= 1u << core;
    }
    bool complete(uint32_t mask) const { return (arrived & (mask & kCoreMask)) == (mask & kCoreMask); }
};
}  // namespace threads

// ---------------------------------------------------------------- (yoshi-exp) YEXP_RDV_FAST
// The job batches of Yoshi's Woolly World: the main thread (emulated core 1) and two job workers meet at three
// rendezvous per batch (start A, start B, end C), ~54 waits per thread a frame. The plain wait (threads.cpp) notifies
// with the rendezvous mutex held and takes the mutex again after every wake. On the Switch a contended mutex is handed
// to the next waiter by the kernel; that waiter is often the other job worker, which has no host core (the render
// thread owns one, the last arriver the other), so the main thread then blocks on a mutex whose owner cannot run
// (HW: 6.4 ms a frame in svcArbitrateLock inside the rendezvous wait).
// The fast protocol (YEXP_RDV_FAST=1, threads.cpp; this header so runtime/tools/rendezvous_test.cpp runs the same code):
//   - `arrived` is an atomic copy of RendezvousCores::arrived, written under the mutex (release);
//   - an arrival unlocks the mutex first and notifies after (only when a waiter is parked);
//   - the spinner (the main thread on emulated core 1; never a job worker: they share host cores at one priority) polls
//     the atomic for a short budget with its core kept, and returns without the mutex when the mask completes; an
//     object whose last spin missed is skipped, with a probe every 16th wait;
//   - a parked waiter does not take the mutex again after its wake: completion stays complete until OSInitRendezvous
//     (or a save state load) resets the flags, so the atomic is re-checked after the wake and the waiter parks again
//     only when it was reset.
// Guest-visible behaviour is the same: a waiter passes once every core of its mask has arrived since the last reset.
#include <atomic>
#include <condition_variable>
#include <mutex>

namespace threads {
struct RdvFast {
    std::atomic<uint32_t> arrived{0};  // copy of RendezvousCores::arrived (written under the object's mutex)
    uint32_t parked = 0;               // waiters on the condition variable (under the object's mutex)
    std::atomic<uint32_t> skip{0};     // spinner: 0 = spin; n > 0 = waits since the last missed spin (probe every 16th)

    bool complete(uint32_t mask) const {
        const uint32_t m = mask & RendezvousCores::kCoreMask;
        return (arrived.load(std::memory_order_acquire) & m) == m;
    }
    // the spin gate: whether this wait may spin (and the skip count advanced when it may not)
    bool may_spin() {
        const uint32_t s = skip.load(std::memory_order_relaxed);
        if (s == 0) return true;
        skip.store(s + 1, std::memory_order_relaxed);
        return (s & 15) == 0;  // a probe at 16, 32, ... waits after the miss
    }
    void spin_result(bool hit) {
        if (hit) skip.store(0, std::memory_order_relaxed);
        else if (skip.load(std::memory_order_relaxed) == 0) skip.store(1, std::memory_order_relaxed);
    }
};
// the flags and their atomic copy together (OSInitRendezvous, save state load); the mutex held
inline void rdv_set(RendezvousCores& cores, RdvFast& f, uint32_t arrived) {
    cores.arrived = arrived & RendezvousCores::kCoreMask;
    f.arrived.store(cores.arrived, std::memory_order_release);
}
struct RdvFastCounters {
    std::atomic<uint64_t> spin_hit{0}, spin_miss{0}, park{0};
};

// One OSWaitRendezvous (no timeout) in the fast protocol. Hooks (threads.cpp: the scheduler; the test: plain):
//   void lock(std::mutex&)                         take the mutex (threads.cpp: a short try-lock spin first)
//   void arrived(uint32_t arrived_cores)           after the caller's arrival (event trace)
//   uint64_t now_ns()                              a monotonic clock for the spin budget
//   void relax()                                   one spin step (yield instruction)
//   void before_spin()                             before the spin (threads.cpp: deliver deferred wakes, as a park would)
//   void park_begin(std::unique_lock<std::mutex>&) before the condition wait, lock held on entry and exit (marks,
//                                                  park state, the core given up: unlock, block_begin, lock)
//   void park_end()                                after the wake, without the lock (save-state gate, core taken back)
// spin_ns = 0: no spin. Returns once the mask is complete.
template <class Hooks>
void rdv_fast_wait(std::mutex& m, std::condition_variable& cv, RendezvousCores& cores, RdvFast& f, uint32_t core,
                   uint32_t mask, uint64_t spin_ns, RdvFastCounters& ctr, Hooks& h) {
    h.lock(m);
    std::unique_lock<std::mutex> lk(m, std::adopt_lock);
    cores.arrive(core);
    f.arrived.store(cores.arrived, std::memory_order_release);
    const bool notify = f.parked != 0;
    const bool done = cores.complete(mask);
    h.arrived(cores.arrived);
    lk.unlock();
    if (notify) cv.notify_all();  // after the unlock: a woken waiter does not find the mutex held by this thread
    if (done) return;
    if (spin_ns && f.may_spin()) {
        h.before_spin();  // (a thread the spinner waits for may wait for a wake this thread deferred)
        const uint64_t t0 = h.now_ns();
        for (uint32_t i = 1;; i++) {
            if (f.complete(mask)) {
                ctr.spin_hit.fetch_add(1, std::memory_order_relaxed);
                f.spin_result(true);
                return;
            }
            h.relax();
            if ((i & 31) == 0 && h.now_ns() - t0 >= spin_ns) break;
        }
        ctr.spin_miss.fetch_add(1, std::memory_order_relaxed);
        f.spin_result(false);
    }
    ctr.park.fetch_add(1, std::memory_order_relaxed);
    h.lock(m);
    lk = std::unique_lock<std::mutex>(m, std::adopt_lock);
    for (;;) {
        if (cores.complete(mask)) return;  // (lk releases)
        f.parked++;
        h.park_begin(lk);
        cv.wait(lk, [&] { return cores.complete(mask); });
        f.parked--;
        lk.unlock();
        h.park_end();
        if (f.complete(mask)) return;  // no second lock: complete stays complete until a reset
        h.lock(m);                     // reset meanwhile (OSInitRendezvous / state load): wait again
        lk = std::unique_lock<std::mutex>(m, std::adopt_lock);
    }
}
}  // namespace threads

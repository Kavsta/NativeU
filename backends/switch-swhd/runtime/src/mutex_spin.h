// SPDX-License-Identifier: MPL-2.0
// (base/p7) MPL-2.0. YEXP_MUTEX_SPIN_US=<n> (threads.cpp): the main thread (emulated core 1) finding a guest
// mutex (OSLockMutex) held by another thread polls an atomic copy of its owner for up to n us before it takes the lock
// path, which parks it (the core given up, a kernel wait and a wake: HW p6 profile, the main thread's contended locks).
// A spin that sees the mutex free only lets the lock path run at once: the claim stays under the object's host mutex, so
// a thread that gets there first still wins and the spinner then parks as before (guest-visible behaviour unchanged).
// A mutex whose last spin missed is skipped, with a probe every 16th lock (the rendezvous gate, rendezvous.h).
// This header so runtime/tools/mutex_spin_test.cpp runs the same code.
#pragma once
#include <atomic>
#include <cstdint>

namespace threads {

struct MutexFast {
    std::atomic<const void*> owner{nullptr};  // copy of the owner (written under the object's mutex, release)
    std::atomic<uint32_t> skip{0};            // 0 = spin; n > 0 = locks since the last missed spin (probe every 16th)
    std::atomic<uint32_t> owner_core{~0u};    // the owner's emulated core (~0: none / unknown); threads.cpp skips the
                                              // spin when it is the spinner's own core (the owner cannot run then)

    void set_owner(const void* o, uint32_t core = ~0u) {
        owner_core.store(o ? core : ~0u, std::memory_order_relaxed);
        owner.store(o, std::memory_order_release);
    }
    // (yoshi-heap-1231) YEXP_MUTEX_LEAN=1 (mutex_fast.h): the same copy without the release barrier. The copy is a
    // hint only: a spinner that sees it free retries the claim on the mutex word (acquire), it never reads data
    // through it, so a late or early copy changes only how long a spin lasts, or (a copy seen free a few ns before the
    // word is) sends the spinner to the host-mutex slow path, which claims or parks correctly (review 12-31).
    void set_owner_relaxed(const void* o, uint32_t core = ~0u) {
        owner_core.store(o ? core : ~0u, std::memory_order_relaxed);
        owner.store(o, std::memory_order_relaxed);
    }
    bool may_spin() {
        const uint32_t s = skip.load(std::memory_order_relaxed);
        if (s == 0) return true;
        skip.store(s + 1, std::memory_order_relaxed);
        return (s & 15) == 0;
    }
    void spin_result(bool hit) {
        if (hit) skip.store(0, std::memory_order_relaxed);
        else if (skip.load(std::memory_order_relaxed) == 0) skip.store(1, std::memory_order_relaxed);
    }
};
struct MutexSpinCounters {
    std::atomic<uint64_t> spin_hit{0}, spin_miss{0}, spin_skip{0};
};

// Before the lock path of a guest mutex. Hooks: uint64_t now_ns(), void relax(), void before_spin() (as rendezvous.h).
// True: the owner was seen to let go within spin_ns. False: free or the caller's own (no spin), spin_ns 0, the gate
// skipped it, or the budget ran out.
template <class Hooks>
bool mutex_spin(MutexFast& f, const void* self, uint64_t spin_ns, MutexSpinCounters& ctr, Hooks& h) {
    const void* o = f.owner.load(std::memory_order_relaxed);
    if (!spin_ns || !o || o == self) return false;
    if (!f.may_spin()) {
        ctr.spin_skip.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    h.before_spin();
    const uint64_t t0 = h.now_ns();
    for (uint32_t i = 1;; i++) {
        if (!f.owner.load(std::memory_order_acquire)) {
            ctr.spin_hit.fetch_add(1, std::memory_order_relaxed);
            f.spin_result(true);
            return true;
        }
        h.relax();
        if ((i & 31) == 0 && h.now_ns() - t0 >= spin_ns) break;
    }
    ctr.spin_miss.fetch_add(1, std::memory_order_relaxed);
    f.spin_result(false);
    return false;
}

}  // namespace threads

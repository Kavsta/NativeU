// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) YEXP_MP_QUIET=1 for the coreinit MP task queues (yexp_mp.cpp). The plain form notifies the queues'
// condition variable at every state change with the lock held: a kernel call (svcSignalProcessWideKey) per enqueue
// and per finished batch even when nobody waits (HW: 0.57 ms a frame on the main thread, 0.26 / 0.70 on the job
// workers), and a woken waiter then finds the lock still held. Quiet:
//   - waiters (MPWaitTaskQ, MPTermTaskQ, the timeout form) are counted under the lock for as long as they wait;
//   - a change notifies only when that count is non-zero, and after the lock is released;
//   - the lock is taken with a short try-lock spin before the kernel wait.
// No lost wake: a waiter counts itself and tests its condition under the lock before it waits, a changer changes the
// state and reads the count under the same lock, so either the waiter sees the change or the changer sees the waiter
// (which is inside the condition wait by the time the changer can take the lock). Header-only so
// runtime/tools/yexp_mp_quiet_test.cpp runs the same code.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace yexp_mp {

struct Sync {
    std::mutex m;
    std::condition_variable cv;
    uint32_t waiters = 0;  // (m held) threads inside a wait of this lock's condition
    bool quiet = false;    // YEXP_MP_QUIET=1 (set once before any use)
    std::atomic<uint64_t> notifies{0};  // notify_all calls (tests; one relaxed add next to a kernel call)
    void notify() {
        notifies.fetch_add(1, std::memory_order_relaxed);
        cv.notify_all();
    }
};

inline void lock(Sync& s) {
    if (s.quiet) {
        for (int i = 0; i < 128; i++) {
            if (s.m.try_lock()) return;
#if defined(__aarch64__)
            __asm__ __volatile__("yield");
#elif defined(__x86_64__)
            __builtin_ia32_pause();
#endif
        }
    }
    s.m.lock();
}

// a changer's scope: the lock for its lifetime; changed() marks a state change. Plain: notifies at once (lock held, as
// before). Quiet: one notify after the unlock, only if a waiter was counted.
class Guard {
public:
    explicit Guard(Sync& s) : s_(s) { lock(s_); }
    ~Guard() {
        const bool notify = dirty_ && s_.waiters != 0;
        s_.m.unlock();
        if (notify) s_.notify();
    }
    void changed() {
        if (s_.quiet) dirty_ = true;
        else s_.notify();
    }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;

private:
    Sync& s_;
    bool dirty_ = false;
};

// a change made under a unique_lock the caller keeps (it parks right after: MPTermTaskQ): quiet notifies only with
// waiters, with the lock held (a rare path)
inline void changed_locked(Sync& s) {
    if (!s.quiet || s.waiters != 0) s.notify();
}

// a waiter's count: constructed after the lock is taken, destroyed before it is released (declare it after the lock)
class Waiter {
public:
    explicit Waiter(Sync& s) : s_(s) { s_.waiters++; }
    ~Waiter() { s_.waiters--; }
    Waiter(const Waiter&) = delete;
    Waiter& operator=(const Waiter&) = delete;

private:
    Sync& s_;
};

}  // namespace yexp_mp

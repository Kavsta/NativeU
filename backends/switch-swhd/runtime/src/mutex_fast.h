// SPDX-License-Identifier: MPL-2.0
// (yoshispikes2) YEXP_MUTEX_FAST=1 (threads.cpp, default off): the guest mutex (OSLockMutex / OSTryLockMutex /
// OSUnlockMutex, the GHS C library locks) without the host mutex when nobody waits. HW 12-30 (job 230, Yoshi W4-1
// model-build spikes): ~26 ms of each ~200 ms spike were the uncontended lock / unlock path of the engine heap's lock
// wrappers (host mutex + condition-variable object, libnx mutexLock / mutexUnlock, the object table probe).
//
// The owner lives in one atomic word: owner pointer | kWait (bit 0), 0 = free. The recursion count belongs to the owner.
//   lock:    own word -> count + 1; free word -> CAS 0 -> self (count 1). Else the slow path below.
//   unlock:  by the owner, count - 1; at 0 CAS self -> 0. When the CAS fails kWait is set: the slow path.
//   slow:    under the object's host mutex (as before): waiters + 1, then a loop: a free word is claimed (with kWait
//            when other waiters are left), an owned word gets kWait and the thread parks on the condition variable
//            until it sees the word without kWait (free, or taken by a thread that came by the fast path: it sets
//            kWait again and parks again). The slow unlock stores 0 under the host mutex and wakes one waiter.
// Guest-visible behaviour is the old path's (threads.cpp mutex_lock / mutex_trylock / mutex_unlock): recursive, owned
// by the calling thread; a free mutex goes to whoever claims it first (the old path let a thread that came after the
// unlock take it before a woken waiter too: no queue order existed, the condition variable picks the waiter); an
// unlock by a thread that is not the owner keeps the old rule (count - 1 under the host mutex, at 0 the mutex is
// free and a waiter is woken), as does OSInitMutex (free, every waiter woken) and a save-state load (owner + count
// set, every waiter woken). The spin copy (mutex_spin.h MutexFast) is kept in step.
// Differences that only a guest bug can see (review 12-30): a cross-thread unlock racing the owner's own lock / unlock
// is not serialised with it (the count is updated with atomic adds on both sides; the old path held the host mutex);
// a thread that comes by the fast path right after an unlock takes the mutex before a woken waiter more often than
// on the old path (the old path had no order either).
// This header so runtime/tools/mutex_fast_test.cpp runs the same code.
//
// (yoshi-heap-1231) YEXP_MUTEX_LEAN=1 (needs YEXP_MUTEX_FAST=1, default off): the template argument Lean = true.
// HW 12-31 job 740 (Yoshi 1-1, the 146 ms actor-creation frame at music+1712): the engine heap's lock wrappers lock and
// unlock one guest mutex around every alloc / free; their OSLockMutex / OSUnlockMutex were ~25 of 140 samples, and
// the samples sit right after the barrier instructions (ldar / ldaxr / stlr / stlxr: on the A57 each one waits for
// the store buffer, full of the game's own stores). An uncontended lock + unlock had six of them: the claim (CAS
// acquire) and the release (CAS release) the mutex needs, plus the spin copy's release store and release CAS, plus
// threads.cpp's two guard loads of the word switch (a function-local static). Lean keeps the two the mutex needs and
// writes the spin copy relaxed (MutexFast::set_owner_relaxed, mw_clear_copy<true>); threads.cpp reads its switch
// from a plain byte and skips the yield-park notify for a mutex no parked thread watches (yield_watch.h). The word,
// the count and every slow path are the same code as without Lean: what the guest can observe does not change.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>

#include "mutex_spin.h"

namespace threads {

struct MutexWord {
    static constexpr uintptr_t kWait = 1;
    std::atomic<uintptr_t> word{0};  // owner | kWait; 0 = free
    std::atomic<int> count{0};       // recursion count (the owner's; relaxed: other threads read it only for state saves)
};

static inline uintptr_t mw_self(const void* self) { return reinterpret_cast<uintptr_t>(self); }
static inline const void* mw_owner(const MutexWord& w) {
    return reinterpret_cast<const void*>(w.word.load(std::memory_order_acquire) & ~MutexWord::kWait);
}

// M: { std::mutex m; std::condition_variable cv; uint32_t waiters; MutexFast fast; MutexWord mw; }
// The fast paths: true = done.
template <bool Lean = false, class M>
inline bool mw_lock_fast(M& mx, const void* self, uint32_t core) {
    uintptr_t cur = mx.mw.word.load(std::memory_order_relaxed);
    if ((cur & ~MutexWord::kWait) == mw_self(self)) {  // recursion (the word is ours: nobody else changes it)
        mx.mw.count.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    if (cur == 0 && mx.mw.word.compare_exchange_strong(cur, mw_self(self), std::memory_order_acquire, std::memory_order_relaxed)) {
        mx.mw.count.store(1, std::memory_order_relaxed);
        if (Lean) mx.fast.set_owner_relaxed(self, core);
        else mx.fast.set_owner(self, core);
        return true;
    }
    return false;
}

// the slow lock: lk holds mx.m. park(lk, pred) waits on mx.cv until pred() (threads.cpp: park_wait, the core given up)
template <class M, class Park>
inline void mw_lock_slow(M& mx, std::unique_lock<std::mutex>& lk, const void* self, uint32_t core, Park park) {
    mx.waiters++;
    bool handed = false;
    for (;;) {
        uintptr_t cur = mx.mw.word.load(std::memory_order_relaxed);
        if ((cur & ~MutexWord::kWait) == mw_self(self)) {  // a save-state load gave it to us, with its count
            handed = true;
            break;
        }
        if (cur == 0) {
            if (mx.mw.word.compare_exchange_strong(cur, mw_self(self) | (mx.waiters > 1 ? MutexWord::kWait : 0),
                                                   std::memory_order_acquire, std::memory_order_relaxed))
                break;
            continue;
        }
        if (!(cur & MutexWord::kWait) &&
            !mx.mw.word.compare_exchange_strong(cur, cur | MutexWord::kWait, std::memory_order_relaxed, std::memory_order_relaxed))
            continue;
        // wake when the word has no kWait (free, or a thread came by the fast path: set kWait again), or when a state
        // load gave the mutex to this thread (another waiter may have set kWait on it first)
        park(lk, [&] {
            const uintptr_t w = mx.mw.word.load(std::memory_order_relaxed);
            return !(w & MutexWord::kWait) || (w & ~MutexWord::kWait) == mw_self(self);
        });
    }
    mx.waiters--;
    if (handed) return;
    mx.mw.count.store(1, std::memory_order_relaxed);
    mx.fast.set_owner(self, core);
}

template <bool Lean = false, class M, class Park>
inline void mw_lock(M& mx, const void* self, uint32_t core, Park park) {
    if (mw_lock_fast<Lean>(mx, self, core)) return;
    std::unique_lock<std::mutex> lk(mx.m);
    mw_lock_slow(mx, lk, self, core, park);
}

template <bool Lean = false, class M>
inline bool mw_trylock(M& mx, const void* self, uint32_t core) {
    for (;;) {
        uintptr_t cur = mx.mw.word.load(std::memory_order_relaxed);
        if ((cur & ~MutexWord::kWait) == mw_self(self)) {
            mx.mw.count.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        if (cur != 0) return false;
        if (mx.mw.word.compare_exchange_strong(cur, mw_self(self), std::memory_order_acquire, std::memory_order_relaxed)) {
            mx.mw.count.store(1, std::memory_order_relaxed);
            if (Lean) mx.fast.set_owner_relaxed(self, core);
            else mx.fast.set_owner(self, core);
            return true;
        }
    }
}

// The unlock. Returns true when the mutex became free (threads.cpp then notifies the yield park, as before).
// The spin copy is cleared after the word is released, and only while it still names this owner (review: cleared
// before, a spinner saw "free" while the word was still held, failed its claim and parked).
template <bool Lean = false, class M>
inline void mw_clear_copy(M& mx, const void* self) {
    const void* exp = self;
    mx.fast.owner.compare_exchange_strong(exp, nullptr, Lean ? std::memory_order_relaxed : std::memory_order_release,
                                          std::memory_order_relaxed);
}
template <bool Lean = false, class M>
inline bool mw_unlock(M& mx, const void* self) {
    uintptr_t cur = mx.mw.word.load(std::memory_order_relaxed);
    if ((cur & ~MutexWord::kWait) == mw_self(self)) {
        const int left = mx.mw.count.fetch_sub(1, std::memory_order_relaxed) - 1;
        if (left > 0) return false;
        if (left < 0) mx.mw.count.store(0, std::memory_order_relaxed);  // (after a cross-thread unlock)
        if (!(cur & MutexWord::kWait) &&
            mx.mw.word.compare_exchange_strong(cur, 0, std::memory_order_release, std::memory_order_relaxed)) {
            mw_clear_copy<Lean>(mx, self);
            return true;  // nobody waits
        }
        bool wake;
        {
            std::lock_guard<std::mutex> lk(mx.m);
            // still ours (a cross-thread unlock or OSInitMutex may have freed it and another thread claimed it since)
            if ((mx.mw.word.load(std::memory_order_relaxed) & ~MutexWord::kWait) == mw_self(self))
                mx.mw.word.store(0, std::memory_order_release);
            wake = mx.waiters != 0;
        }
        mw_clear_copy(mx, self);
        if (wake) mx.cv.notify_one();
        return true;
    }
    // not the owner's unlock (or a free mutex): the old rule, under the host mutex
    bool wake;
    {
        std::lock_guard<std::mutex> lk(mx.m);
        const uintptr_t w = mx.mw.word.load(std::memory_order_relaxed);
        if (w == 0) {  // free: nothing to write (review: a store here could erase a fast claim made meanwhile)
            wake = mx.waiters != 0;
        } else {
            const int left = mx.mw.count.fetch_sub(1, std::memory_order_relaxed) - 1;
            if (left > 0) return false;
            mx.mw.count.store(0, std::memory_order_relaxed);
            mx.fast.set_owner(nullptr);
            mx.mw.word.store(0, std::memory_order_release);
            wake = mx.waiters != 0;
        }
    }
    if (wake) mx.cv.notify_one();
    return true;
}

// OSInitMutex, and a save-state load: owner (nullptr = free) and count set under the host mutex; every waiter re-checks
template <class M>
inline void mw_set(M& mx, const void* owner, int count, uint32_t core) {
    {
        std::lock_guard<std::mutex> lk(mx.m);
        mx.mw.count.store(owner ? count : 0, std::memory_order_relaxed);  // (review) before the word: a claim in
        mx.mw.word.store(mw_self(owner), std::memory_order_release);      // between keeps its own count
        mx.fast.set_owner(owner, core);
    }
    mx.cv.notify_all();
}

}  // namespace threads

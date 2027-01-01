// SPDX-License-Identifier: MPL-2.0
// (yoshi-heap-1231) YEXP_MUTEX_LEAN=1 (threads.cpp): which guest mutexes a parked thread may be watching, without a lock.
// The idle yield park (threads.cpp yield_idle_park) parks a polling thread until the mutex it locked last is unlocked by
// another thread; every unlock that frees a mutex while any thread is parked took the park's global host mutex and looked
// the address up in its map (yield_park_notify). HW 12-31 job 740: ~5 of the 140 samples of the 146 ms 1-1 frame, all
// for the engine heap's mutex, which nobody watches.
// Here: one counter per bucket of mutex addresses (64 buckets), +1 when a parked thread starts watching an address,
// -1 when it stops (both under the park's host mutex, as the map). An unlock looks only at its bucket: 0 = no parked
// thread watches this address (nor any other address of the bucket), the notify is skipped; else it takes the old way
// (the map decides). A shared bucket costs only the old path, never a lost wake.
// Ordering: the counter is read relaxed after the unlock's release (also when another watcher already made the
// parked count non-zero: the old path would then have taken the park mutex and could have seen the new watcher). A watcher that registers while the unlock runs can
// read the old unlock generation and miss that unlock: the old path had the same window (a notify before the watcher
// took the park mutex found no watcher); the park ends at its time limit (YEXP_YIELD_PARK_US, default 1 ms) in both.
// This header so runtime/tools/yield_watch_test.cpp runs the same code.
#pragma once
#include <atomic>
#include <cstdint>

namespace threads {

struct YieldWatch {
    static constexpr uint32_t kBuckets = 64;
    std::atomic<uint32_t> n[kBuckets] = {};

    static uint32_t bucket(uint32_t addr) { return (addr * 0x9E3779B1u) >> 26; }
    void add(uint32_t addr) { n[bucket(addr)].fetch_add(1, std::memory_order_relaxed); }
    void remove(uint32_t addr) { n[bucket(addr)].fetch_sub(1, std::memory_order_relaxed); }
    // false: no parked thread watches addr (the notify can be skipped); true: maybe one does
    bool maybe(uint32_t addr) const { return n[bucket(addr)].load(std::memory_order_relaxed) != 0; }
};

// the mode: lean only on top of the word mutex (YEXP_MUTEX_FAST): OSInitMutex and state loads pick their path by
// YEXP_MUTEX_FAST alone, so lean without it would lock on the word while they edit the old fields (review 12-31)
inline bool lean_mode(bool want_lean, bool mutex_fast) { return want_lean && mutex_fast; }

// a parked thread starts / stops watching w (under the park mutex, with the map; w = 0: nothing watched)
inline void watch_begin(YieldWatch& f, bool lean, uint32_t w) { if (w && lean) f.add(w); }
inline void watch_end(YieldWatch& f, bool lean, uint32_t w) { if (w && lean) f.remove(w); }

// the unlock's decision: notify the park when the unlock freed the mutex, some thread is parked, and (lean) its bucket
// is watched. Without lean the bucket is not looked at (the old rule).
inline bool yield_should_notify(bool freed, int parked, bool lean, const YieldWatch& w, uint32_t addr) {
    if (!freed || parked == 0) return false;
    return !lean || w.maybe(addr);
}

}  // namespace threads

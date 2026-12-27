#pragma once
// nxtimedpark item 3 (2026-12-25, fablewaits design C, first user only): ParkWord, word NWIIU_NX_PARK_WORD=1
// (alias NWIIU_PARK_WORD; default off = today's condition variables).
//
// A futex-style wait on a 32-bit word: wait(word, expected, timeout) sleeps while word == expected; the waker changes
// the word first, then wake(word). No lost wake-up: the kernel (or the fallback's bucket lock) compares the word
// atomically with the sleep. One svc per park and one per real wake on the Switch, against libnx CondVar under
// std::condition_variable_any (park = svcWaitProcessWideKeyAtomic + the inner mutex, wake = svcSignalProcessWideKey
// + svcArbitrateUnlock when the woken thread queues on the inner mutex).
//
// Backends:
//   Horizon  svcWaitForAddress(addr, ArbitrationType_WaitIfEqual, expected, timeout_ns) /
//            svcSignalToAddress(addr, SignalType_Signal, 0, count) (HOS >= 4.0.0; libnx switch/kernel/svc.h:
//            Result svcWaitForAddress(void*, u32 arb_type, s64 value, s64 timeout),
//            Result svcSignalToAddress(void*, u32 signal_type, s32 value, s32 count); syscalls 0x34 / 0x35).
//            Used only when envIsSyscallHinted(0x34) && envIsSyscallHinted(0x35): a missing svc aborts the process,
//            so there is no call-and-see probe. Otherwise the fallback.
//   macOS    os_sync_wait_on_address_with_timeout / os_sync_wake_by_address_{any,all} (macOS 14.4+, checked at run
//            time); older macOS the fallback.
//   fallback 16 hashed buckets of mutex + condition variable (also the backend under ThreadSanitizer, which does not
//            model the kernel calls).
// First user: the parallel scheduler's idle park (machine_host_threads.cpp): the worker's existing kick counter
// (idle_spin.h Shared::kick) is the word; every notify of an idle worker bumps it and wakes it.
// Kept out of machine.h (header closure of the generated shards).
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "runtime/thr_census.h"  // yoshiwaits: role + wait-site tags

#if defined(__SWITCH__)
#include <switch.h>
#elif defined(__APPLE__)
#include <AvailabilityMacros.h>
#if defined(MAC_OS_VERSION_14_4)
#include <os/clock.h>
#include <os/os_sync_wait_on_address.h>
#define NWII_PARKWORD_DARWIN 1
#endif
#endif

#if defined(__SANITIZE_THREAD__)
#define NWII_PARKWORD_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define NWII_PARKWORD_TSAN 1
#endif
#endif

namespace nwii::runtime::parkword {

inline bool flag_from(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }
// Read on first use; tests assign.
inline bool& word() {
    static bool v = flag_from(std::getenv("NWIIU_NX_PARK_WORD") != nullptr ? std::getenv("NWIIU_NX_PARK_WORD")
                                                                           : std::getenv("NWIIU_PARK_WORD"));
    return v;
}
inline bool on() { return word(); }

enum class Backend { fallback = 0, horizon = 1, darwin = 2 };
inline const char* name(Backend b) {
    return b == Backend::horizon ? "svc" : b == Backend::darwin ? "os_sync" : "condvar";
}
inline Backend detect() {
#if defined(NWII_PARKWORD_TSAN)
    return Backend::fallback;
#elif defined(__SWITCH__)
    return envIsSyscallHinted(0x34) && envIsSyscallHinted(0x35) ? Backend::horizon : Backend::fallback;
#elif defined(NWII_PARKWORD_DARWIN)
    if (__builtin_available(macOS 14.4, *)) return Backend::darwin;
    return Backend::fallback;
#else
    return Backend::fallback;
#endif
}
// Tests may force the fallback (both backends must pass the same tests).
inline Backend& backend() {
    static Backend b = detect();
    return b;
}

namespace detail {
struct Bucket {
    std::mutex m;
    std::condition_variable cv;
};
inline Bucket& bucket(const void* addr) {
    static Bucket buckets[16];
    return buckets[(reinterpret_cast<uintptr_t>(addr) >> 2) & 15];
}
}  // namespace detail

// Sleeps while w == expected, at most timeout_ns. true = the word changed (or a spurious return), false = timed out
// with the word unchanged. The caller re-checks its condition either way.
inline bool wait(std::atomic<uint32_t>& w, uint32_t expected, uint64_t timeout_ns) {
    switch (backend()) {
#if defined(__SWITCH__)
    case Backend::horizon: {
        const s64 to = timeout_ns > static_cast<uint64_t>(INT64_MAX) ? INT64_MAX : static_cast<s64>(timeout_ns);
        const uint64_t ws_t0 = waitsite::on() ? armGetSystemTick() : 0;  // yoshiwaits
        (void)svcWaitForAddress(reinterpret_cast<void*>(&w), ArbitrationType_WaitIfEqual,
                                static_cast<s64>(static_cast<s32>(expected)), to);
        const bool changed = w.load(std::memory_order_acquire) != expected;
        if (ws_t0 != 0) {
            waitsite::note(waitsite::kArb, thrcensus::t_role, armTicksToNs(armGetSystemTick() - ws_t0),
                           reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
            waitsite::note_woken(thrcensus::t_role, &w, !changed);
        }
        return changed;
    }
#endif
#if defined(NWII_PARKWORD_DARWIN)
    case Backend::darwin:
        if (__builtin_available(macOS 14.4, *)) {
            (void)os_sync_wait_on_address_with_timeout(reinterpret_cast<void*>(&w), expected, sizeof(uint32_t),
                                                       OS_SYNC_WAIT_ON_ADDRESS_NONE, OS_CLOCK_MACH_ABSOLUTE_TIME,
                                                       timeout_ns == 0 ? 1 : timeout_ns);
            return w.load(std::memory_order_acquire) != expected;
        }
        break;
#endif
    default:
        break;
    }
    auto& b = detail::bucket(&w);
    std::unique_lock lock(b.m);
    const auto until = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout_ns);
    while (w.load(std::memory_order_acquire) == expected)
        if (b.cv.wait_until(lock, until) == std::cv_status::timeout)
            return w.load(std::memory_order_acquire) != expected;
    return true;
}
// Wakes up to `count` waiters of w (count <= 0: all). Call after changing the word.
inline void wake(std::atomic<uint32_t>& w, int32_t count) {
    switch (backend()) {
#if defined(__SWITCH__)
    case Backend::horizon:
        waitsite::note_signal(thrcensus::t_role, &w);  // yoshiwaits
        (void)svcSignalToAddress(reinterpret_cast<void*>(&w), SignalType_Signal, 0, count <= 0 ? -1 : count);
        return;
#endif
#if defined(NWII_PARKWORD_DARWIN)
    case Backend::darwin:
        if (__builtin_available(macOS 14.4, *)) {
            if (count == 1) (void)os_sync_wake_by_address_any(reinterpret_cast<void*>(&w), sizeof(uint32_t),
                                                               OS_SYNC_WAKE_BY_ADDRESS_NONE);
            else (void)os_sync_wake_by_address_all(reinterpret_cast<void*>(&w), sizeof(uint32_t),
                                                   OS_SYNC_WAKE_BY_ADDRESS_NONE);
            return;
        }
        break;
#endif
    default:
        break;
    }
    auto& b = detail::bucket(&w);
    {
        std::lock_guard lock(b.m);  // orders the word change before a waiter's re-check under the bucket lock
    }
    b.cv.notify_all();  // buckets are shared: every waiter re-checks its own word
}

}  // namespace nwii::runtime::parkword

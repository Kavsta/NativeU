#pragma once
// multicore2 (2026-12-23): targeted wake-ups of idle host workers (parallel scheduler, NWIIU_GUEST_CORES=2|3).
// Machine::enqueue sets t_cores to the Cafe cores the newly ready thread may run on just before it calls
// notify_host_threads(); that wakes only the idle workers serving one of those cores (one condition variable per
// worker), not all of them. Every other caller leaves the mask at kAll. A worker that misses a wake-up still
// re-checks after its 2 ms idle timeout, as before. NWIIU_GUEST_CORES_NOTIFY=all restores the wake-all behaviour.
// Kept out of machine.h (header closure of the generated shards).

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace nwii::runtime::hostnotify {

inline constexpr uint8_t kAll = 0x7;
extern thread_local uint8_t t_cores;

// Cores a ready thread may run on: its pinned core, else its affinity mask (0 = any).
inline uint8_t cores_of(uint8_t affinity, uint32_t pinned_core) {
    if (pinned_core < 3) return static_cast<uint8_t>(1u << pinned_core);
    const uint8_t mask = static_cast<uint8_t>(affinity & kAll);
    return mask == 0 ? kAll : mask;
}

// Workers to wake: those idle whose served cores intersect `cores` (bit w of the result = worker w).
inline uint32_t workers_to_wake(const uint8_t* worker_cores, const bool* worker_idle, uint32_t workers,
                                uint8_t cores) {
    uint32_t wake = 0;
    for (uint32_t w = 0; w < workers; ++w)
        if (worker_idle[w] && (worker_cores[w] & cores) != 0) wake |= 1u << w;
    return wake;
}

// nxwakeprecise (2026-12-25): NWIIU_NX_WAKE_PRECISE=1|verify (generic alias NWIIU_WAKE_PRECISE; default off). A
// slice that leaves its thread ready (slice end, rendezvous hand-off) wakes only the idle workers that serve one of
// the thread's cores AND are not the worker that just ran it (that one picks again itself); no such core = no wake.
// With a callback queued and nobody else to wake, one idle worker is woken instead of all. The kAll case (a queued
// callback) signals idle workers only, never sched_cv. verify counts idle timeouts that find a ready thread on an own
// core without a signal having been sent (late_wake, must stay 0). The 2 ms idle timeout stays the safety net.
inline int precise_from(const char* nx, const char* generic) {
    const char* v = nx != nullptr && nx[0] != '\0' ? nx : generic;
    if (v == nullptr) return 0;
    if (std::strcmp(v, "1") == 0) return 1;
    return std::strcmp(v, "verify") == 0 ? 2 : 0;
}
// Read on first use (platform env defaults are set in main()); tests assign it.
inline int& precise() {
    static int v = precise_from(std::getenv("NWIIU_NX_WAKE_PRECISE"), std::getenv("NWIIU_WAKE_PRECISE"));
    return v;
}
// Set (with t_cores) by a slice-left caller to the cores its own worker serves; 0 = any other notify.
extern thread_local uint8_t t_own_cores;

struct PreciseCounters {
    std::atomic<uint64_t> skip{}, one{}, late{};  // psk / one / late_wake
};
inline PreciseCounters& precise_counters() {
    static PreciseCounters c;
    return c;
}
// Test hook (negative control): 1 = precise_mask wakes nobody for a foreign-core thread.
inline std::atomic<int>& precise_fault_for_test() {
    static std::atomic<int> f{0};
    return f;
}

struct PreciseWake {
    uint32_t wake = 0;  // bit w = signal worker w
    bool one = false;   // the single wake for a queued callback
};
// ready_cores = cores that have a ready thread (only read when callback_pending).
inline PreciseWake precise_mask(uint8_t thread_cores, uint8_t own_cores, bool callback_pending,
                                const uint8_t* worker_cores, const bool* worker_idle, uint32_t workers,
                                uint8_t ready_cores) {
    PreciseWake r;
    const uint8_t foreign = static_cast<uint8_t>(thread_cores & ~own_cores & kAll);
    if (foreign != 0 && precise_fault_for_test().load(std::memory_order_relaxed) != 1)
        r.wake = workers_to_wake(worker_cores, worker_idle, workers, foreign);
    if (r.wake == 0 && callback_pending) {
        for (uint32_t w = 0; w < workers; ++w)
            if (worker_idle[w] && (worker_cores[w] & (own_cores | ready_cores)) == 0) {
                r.wake = 1u << w;
                r.one = true;
                break;
            }
    }
    return r;
}

}  // namespace nwii::runtime::hostnotify

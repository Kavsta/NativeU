#pragma once
// multicore2 (2026-12-23): targeted wake-ups of idle host workers (parallel scheduler, NWIIU_GUEST_CORES=2|3).
// Machine::enqueue sets t_cores to the Cafe cores the newly ready thread may run on just before it calls
// notify_host_threads(); that wakes only the idle workers serving one of those cores (one condition variable per
// worker), not all of them. Every other caller leaves the mask at kAll. A worker that misses a wake-up still
// re-checks after its 2 ms idle timeout, as before. NWIIU_GUEST_CORES_NOTIFY=all restores the wake-all behaviour.
// Kept out of machine.h (header closure of the generated shards).

#include <cstdint>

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

}  // namespace nwii::runtime::hostnotify

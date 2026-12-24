// nxpadref (2026-12-23): hardware stall watchdog + on-screen state for the Switch NRO. hw11: the title froze when the
// USER pressed buttons and the logs on the card ended early, so a stall left no trace. The watchdog thread (own core,
// sleeps 250 ms) notices "no present for stall_ms", then writes guest threads (Machine::dump_threads), the host
// guest/render thread PCs + CPU time and the main loop's stage to sdmc:/nxport/watchdog.txt (open/write/fsync/close
// per dump, no shared stdio locks), and updates the overlay text (nx/overlay_text.h) 4x a second. A sync thread
// fflush+fsyncs stderr / stdout / yoshi_log / bench once a second.
//   NWIIU_NX_WATCHDOG_MS=n   stall threshold (default 3000; 0 = watchdog off)
//   NWIIU_NX_OVERLAY=1       on-screen strip (default off)
// The decision logic below is pure and unit tested (nx_watchdog_test).
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace nwii::nx::watchdog {

struct Detector {
    uint64_t stall_ms = 3000;   // no present for this long = stall
    uint64_t repeat_ms = 5000;  // further dumps in the same stall
    int max_dumps = 4;          // per stall episode

    uint64_t last_presents = 0, last_progress_ms = 0, last_dump_ms = 0;
    int dumps = 0;
    bool stalled = false;
    uint64_t stall_started_ms = 0;
    uint64_t episodes = 0;

    enum class Event { none, dump, recovered };
    Event step(uint64_t now_ms, uint64_t presents) {
        if (last_progress_ms == 0) last_progress_ms = now_ms;
        if (presents != last_presents) {
            last_presents = presents;
            last_progress_ms = now_ms;
            if (stalled) {
                stalled = false;
                dumps = 0;
                return Event::recovered;
            }
            return Event::none;
        }
        if (stall_ms == 0 || now_ms - last_progress_ms < stall_ms) return Event::none;
        if (!stalled) {
            stalled = true;
            ++episodes;
            stall_started_ms = last_progress_ms;
            dumps = 0;
        }
        if (dumps >= max_dumps) return Event::none;
        if (dumps > 0 && now_ms - last_dump_ms < repeat_ms) return Event::none;
        ++dumps;
        last_dump_ms = now_ms;
        return Event::dump;
    }
    uint64_t since_progress_ms(uint64_t now_ms) const { return now_ms - last_progress_ms; }
};

inline uint64_t stall_ms_from(const char* v) {
    if (v == nullptr || *v == '\0') return 3000;
    return std::strtoull(v, nullptr, 10);
}

// nxfix2: sleep `ns` in slices of `slice_ns` via sleep(ns); false as soon as `stop` is set (the caller returns, so
// the thread can be joined within one slice). Pure: sleep is injected.
template <class Stop, class Sleep>
inline bool sleep_unless_stopped(const Stop& stop, int64_t ns, int64_t slice_ns, Sleep sleep) {
    while (ns > 0) {
        if (stop.load(std::memory_order_acquire)) return false;
        const int64_t step = ns < slice_ns ? ns : slice_ns;
        sleep(step);
        ns -= step;
    }
    return !stop.load(std::memory_order_acquire);
}

}  // namespace nwii::nx::watchdog

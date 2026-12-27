#pragma once
// nxtouchfix: cost counters of the fault-mode slow paths, host independent (a Ryujinx run gives the hardware count).
// Counted only in fault mode (unchecked-access images); other builds never touch these. Bumped in memory.cpp.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

namespace nwii::runtime::faultcensus {

inline std::atomic<uint64_t> g_mark_passes{0};    // granules walked by the fault-mode marking
inline std::atomic<uint64_t> g_touch_pages{0};    // GuestMemory::touch_page calls
inline std::atomic<uint64_t> g_validate_slow{0};  // validate_slow + validate_range_slow calls

struct Snapshot {
    uint64_t mark_passes{}, touch_pages{}, validate_slow{};
};
inline Snapshot snapshot() {
    return {g_mark_passes.load(std::memory_order_relaxed), g_touch_pages.load(std::memory_order_relaxed),
            g_validate_slow.load(std::memory_order_relaxed)};
}

// "fault_mark_passes_f=.. touch_page_f=.. validate_slow_f=.." per frame since `last` (updated to now).
inline std::string take_line(Snapshot& last, uint64_t frames) {
    const Snapshot now = snapshot();
    const double f = frames ? static_cast<double>(frames) : 1.0;
    char buf[160];
    std::snprintf(buf, sizeof buf, "fault_mark_passes_f=%.1f touch_page_f=%.1f validate_slow_f=%.1f",
                  static_cast<double>(now.mark_passes - last.mark_passes) / f,
                  static_cast<double>(now.touch_pages - last.touch_pages) / f,
                  static_cast<double>(now.validate_slow - last.validate_slow) / f);
    last = now;
    return buf;
}

}  // namespace nwii::runtime::faultcensus

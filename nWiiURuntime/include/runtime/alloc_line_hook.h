#pragma once

// nxfastmalloc (2026-12-24): a platform allocator's counter line, printed by the renderer every 300 swaps (stderr)
// when a platform set it (Switch: NWIIU_NX_FASTMALLOC=1 -> "fmalloc: ..."). Unset (default): one load per 300 swaps.
#include <atomic>
#include <cstdint>
#include <string>

namespace nwii::runtime::alloclines {

using LineFn = std::string (*)(uint64_t swap);
inline std::atomic<LineFn>& line_ref() {
    static std::atomic<LineFn> f{nullptr};
    return f;
}
inline void set_line(LineFn f) { line_ref().store(f, std::memory_order_release); }
inline LineFn line() { return line_ref().load(std::memory_order_acquire); }
// nxcensus2: the allocation census ("acensus:" lines, NWIIU_NX_ALLOC_CENSUS=2), printed the same way.
inline std::atomic<LineFn>& census_line_ref() {
    static std::atomic<LineFn> f{nullptr};
    return f;
}
inline void set_census_line(LineFn f) { census_line_ref().store(f, std::memory_order_release); }
inline LineFn census_line() { return census_line_ref().load(std::memory_order_acquire); }

}  // namespace nwii::runtime::alloclines

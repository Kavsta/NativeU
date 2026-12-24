#pragma once
// nxover (2026-12-22) NWIIU_GMEM_SLOW_CENSUS=1 (diagnostic, default off): counts the guest accesses that reach the
// out-of-line GuestMemory::read*_slow / write*_slow paths, per direction and width. On a Switch NRO (no arena) every
// guest load/store of generated code lands there, so the count per frame is the number the paged-store cost scales
// with (host independent: a Ryujinx run gives the hardware count). Off costs one load of a global bool per slow access.
// Kept out of memory.h on purpose: every recompiled shard includes memory.h.

#include "runtime/hot_inline.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime::gmemcensus {

inline bool parse_on(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

inline bool g_on = parse_on(std::getenv("NWIIU_GMEM_SLOW_CENSUS"));
inline std::atomic<uint64_t> g_reads[4]{};
inline std::atomic<uint64_t> g_writes[4]{};

// width 1/2/4/8 -> slot 0..3
constexpr unsigned slot(unsigned width) { return width >= 8 ? 3u : width >= 4 ? 2u : width >= 2 ? 1u : 0u; }

// Forced inline: GCC -Os otherwise emits a call per guest access just to test the flag.
NWII_FORCE_INLINE void count_read(unsigned width) {
    if (g_on) [[unlikely]] g_reads[slot(width)].fetch_add(1, std::memory_order_relaxed);
}
NWII_FORCE_INLINE void count_write(unsigned width) {
    if (g_on) [[unlikely]] g_writes[slot(width)].fetch_add(1, std::memory_order_relaxed);
}
inline void set_enabled(bool on) { g_on = on; }
inline bool enabled() { return g_on; }

struct Snapshot {
    uint64_t reads[4]{}, writes[4]{};
    uint64_t total() const {
        uint64_t t = 0;
        for (int i = 0; i < 4; ++i) t += reads[i] + writes[i];
        return t;
    }
};
inline Snapshot snapshot() {
    Snapshot s;
    for (int i = 0; i < 4; ++i) {
        s.reads[i] = g_reads[i].load(std::memory_order_relaxed);
        s.writes[i] = g_writes[i].load(std::memory_order_relaxed);
    }
    return s;
}

// " gmem_slow_k_f=<total> r8=.. r16=.. r32=.. r64=.. w8=.. w16=.. w32=.. w64=.." in thousands per frame since `last`
// (updated to now).
inline std::string take_line(Snapshot& last, uint64_t frames) {
    const Snapshot now = snapshot();
    const double f = frames ? static_cast<double>(frames) * 1000.0 : 1000.0;
    const auto d = [&](uint64_t a, uint64_t b) { return static_cast<double>(a - b) / f; };
    char buf[256];
    std::snprintf(buf, sizeof buf,
                  "gmem_slow_k_f=%.2f r8=%.2f r16=%.2f r32=%.2f r64=%.2f w8=%.2f w16=%.2f w32=%.2f w64=%.2f",
                  d(now.total(), last.total()), d(now.reads[0], last.reads[0]), d(now.reads[1], last.reads[1]),
                  d(now.reads[2], last.reads[2]), d(now.reads[3], last.reads[3]), d(now.writes[0], last.writes[0]),
                  d(now.writes[1], last.writes[1]), d(now.writes[2], last.writes[2]), d(now.writes[3], last.writes[3]));
    last = now;
    return buf;
}

}  // namespace nwii::runtime::gmemcensus

// nxshade (2026-12-22): loose-file open diagnostics for the Switch DKSH loader. Pure helpers (host-tested).
// First hardware run: DKSH files that were on the FAT32 card (7403 entries in one directory) failed fopen consistently,
// and the loose-file prewarm sat 10+ min. The loader now logs errno + the raw FS Result of a failed open, retries
// once, and keeps open-time stats so slow directory lookups show up in the log.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace nwii::nx::filediag {

// Horizon Result -> "2002-0001" (module + 2000, description), the form the Switch error screen and switchbrew use.
inline int format_result(uint32_t rc, char* out, size_t n) {
    const unsigned module = rc & 0x1ffu, desc = (rc >> 9) & 0x1fffu;
    return std::snprintf(out, n, "%04u-%04u (0x%08x)", 2000u + module, desc, rc);
}

// fsFsOpenFile wants the path inside the device: strip a "sdmc:" prefix ("sdmc:/a" -> "/a"); other paths unchanged.
inline const char* device_path(const char* p) {
    return std::strncmp(p, "sdmc:", 5) == 0 ? p + 5 : p;
}

// Open-time statistics. slow = an open (hit or miss) that took >= slow_us.
struct OpenStats {
    uint64_t opens = 0, fails = 0, retries_ok = 0, slow = 0, total_us = 0, max_us = 0;
    uint64_t slow_us = 50000;
    // returns true when this open should be logged as slow (first 10 slow ones, then every 100th)
    bool note(uint64_t us, bool ok) {
        ++opens;
        if (!ok) ++fails;
        total_us += us;
        if (us > max_us) max_us = us;
        if (us < slow_us) return false;
        ++slow;
        return slow <= 10 || slow % 100 == 0;
    }
    uint64_t mean_us() const { return opens ? total_us / opens : 0; }
};

}  // namespace nwii::nx::filediag

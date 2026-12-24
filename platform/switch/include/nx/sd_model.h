// nxproxy (2026-12-23): Switch SD-card cost model for test runs (NWIIU_NX_SD_MODEL). Pure helpers (host-tested).
// Ryujinx serves sdmc: from the Mac's file system, so per-call SD costs never show there: the old frame dump
// (921,600 three-byte fwrites, ~2,700 newlib buffer flushes) took 37 s on the console (hw9, present 300) and froze hw11,
// but < 0.2 s in Ryujinx even with the CPU throttled to Switch speed (nxproxy pxcal1). The model wraps the sdmc devoptab
// and charges each call a hardware-calibrated time (sleep, i.e. blocking I/O, not CPU), plus a census per thread role
// so a run shows which thread would wait on the card on hardware.
//   NWIIU_NX_SD_MODEL=census     count calls/bytes/modelled ms per thread role, no delay (safe on hardware too)
//   NWIIU_NX_SD_MODEL=1|sleep    census + sleep the modelled time in every call (Ryujinx/test only)
//   NWIIU_NX_SD_COSTS=write=13,open=2,...   override single costs (ms; *_kb = ms per KiB)
// Calibration (console, 2026-12-22): boot breadcrumb = open(a) + write + fsync + close ~ 22 ms (hw9/hw11 B-line spacing);
// frame dump 2.76 MB in ~2,700 buffered writes = 37 s -> ~13 ms per small write; FSOpenFile 16 ms over ~30 metadata
// calls (hw7, before nxload) -> ~0.5 ms per stat; rpx/content reads ~20 MB/s.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nwii::nx::sdmodel {

enum class Mode { off, census, sleep };
enum Op : unsigned { op_open, op_close, op_write, op_read, op_fsync, op_stat, op_mkdir, op_rename, op_unlink, op_dirnext, op_count };
inline const char* op_name(unsigned op) {
    static const char* const n[op_count] = {"open", "close", "write", "read", "fsync", "stat", "mkdir", "rename", "unlink", "dirnext"};
    return op < op_count ? n[op] : "?";
}

inline Mode mode_from(const char* v) {
    if (v == nullptr || v[0] == 0 || std::strcmp(v, "0") == 0 || std::strcmp(v, "off") == 0) return Mode::off;
    if (std::strcmp(v, "census") == 0) return Mode::census;
    return Mode::sleep;  // "1", "sleep", anything else non-empty
}

// Cost table in microseconds: fixed per call + per KiB moved (write/read only).
struct Costs {
    uint32_t call_us[op_count] = {2000, 3000, 13000, 300, 5000, 500, 2000, 5000, 3000, 200};
    uint32_t write_kb_us = 50;  // ~20 MB/s
    uint32_t read_kb_us = 50;
    uint64_t cost_us(unsigned op, size_t bytes) const {
        if (op >= op_count) return 0;
        uint64_t us = call_us[op];
        const uint64_t kb = (static_cast<uint64_t>(bytes) + 1023) / 1024;
        if (op == op_write) us += kb * write_kb_us;
        if (op == op_read) us += kb * read_kb_us;
        return us;
    }
};

// "write=13,open=2.5,write_kb=0.05,read_kb=0.05" (ms). Unknown names are ignored; returns how many were applied.
inline int apply_overrides(Costs& c, const char* spec) {
    if (spec == nullptr) return 0;
    int applied = 0;
    const char* p = spec;
    while (*p != 0) {
        const char* eq = std::strchr(p, '=');
        if (eq == nullptr) break;
        const size_t len = static_cast<size_t>(eq - p);
        char* end = nullptr;
        const double ms = std::strtod(eq + 1, &end);
        const uint32_t us = ms < 0 ? 0u : static_cast<uint32_t>(ms * 1000.0 + 0.5);
        auto is = [&](const char* name) { return std::strlen(name) == len && std::strncmp(p, name, len) == 0; };
        bool hit = true;
        if (is("write_kb")) c.write_kb_us = us;
        else if (is("read_kb")) c.read_kb_us = us;
        else {
            hit = false;
            for (unsigned op = 0; op < op_count; ++op)
                if (is(op_name(op))) { c.call_us[op] = us; hit = true; break; }
        }
        if (hit) ++applied;
        p = end != nullptr ? end : eq + 1;
        while (*p != 0 && *p != ',') ++p;
        if (*p == ',') ++p;
    }
    return applied;
}

// Census: per thread role (guest, render, other) per op: calls, bytes, modelled us. Lock-free enough for a census
// (relaxed adds from several threads; totals are read for a log line).
enum Role : unsigned { role_guest, role_render, role_other, role_count };
inline const char* role_name(unsigned r) { return r == role_guest ? "guest" : r == role_render ? "render" : "other"; }

struct Cell { uint64_t calls = 0, bytes = 0, us = 0, max_us = 0; };
struct Census {
    Cell cell[role_count][op_count];
    void note(unsigned role, unsigned op, size_t bytes, uint64_t us) {
        if (role >= role_count || op >= op_count) return;
        Cell& c = cell[role][op];
        __atomic_add_fetch(&c.calls, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&c.bytes, static_cast<uint64_t>(bytes), __ATOMIC_RELAXED);
        __atomic_add_fetch(&c.us, us, __ATOMIC_RELAXED);
        uint64_t m = __atomic_load_n(&c.max_us, __ATOMIC_RELAXED);
        while (us > m && !__atomic_compare_exchange_n(&c.max_us, &m, us, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    }
    uint64_t role_us(unsigned role) const {
        uint64_t s = 0;
        for (unsigned op = 0; op < op_count; ++op) s += __atomic_load_n(&cell[role][op].us, __ATOMIC_RELAXED);
        return s;
    }
};

// One log line per role with calls: "guest ms=812 write=40/13.0KB open=12 fsync=3 ..." (only ops that were called).
inline int format_role(const Census& c, unsigned role, char* out, size_t n) {
    int w = std::snprintf(out, n, "%s ms=%llu", role_name(role), static_cast<unsigned long long>(c.role_us(role) / 1000));
    for (unsigned op = 0; op < op_count && w >= 0 && static_cast<size_t>(w) < n; ++op) {
        const Cell& x = c.cell[role][op];
        const uint64_t calls = __atomic_load_n(&x.calls, __ATOMIC_RELAXED);
        if (calls == 0) continue;
        const uint64_t bytes = __atomic_load_n(&x.bytes, __ATOMIC_RELAXED);
        if (op == op_write || op == op_read)
            w += std::snprintf(out + w, n - static_cast<size_t>(w), " %s=%llu/%lluKB", op_name(op),
                               static_cast<unsigned long long>(calls), static_cast<unsigned long long>(bytes / 1024));
        else
            w += std::snprintf(out + w, n - static_cast<size_t>(w), " %s=%llu", op_name(op), static_cast<unsigned long long>(calls));
    }
    return w;
}

// Sleep mode pays the modelled time through a per-thread debt: a call adds its cost, the thread sleeps only once the
// debt reaches min_us, and what the host really slept is subtracted (so host oversleep, e.g. Ryujinx under
// taskpolicy -b turning a 0.3 ms sleep into ~15 ms, is paid back by later calls instead of piling up).
struct SleepDebt {
    int64_t debt_us = 0;
    // Returns how long to sleep now (0 = keep accruing).
    int64_t add(uint64_t cost_us, int64_t min_us) {
        debt_us += static_cast<int64_t>(cost_us);
        if (debt_us < -1000000) debt_us = -1000000;  // never bank more than 1 s of oversleep
        return debt_us >= min_us ? debt_us : 0;
    }
    void slept(int64_t actual_us) { debt_us -= actual_us; }
};

}  // namespace nwii::nx::sdmodel

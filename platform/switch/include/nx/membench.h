#pragma once
// nxdrawfast (2026-12-26): small-copy memory bench for the Switch shim's deko3d pools, pure (host-testable).
//  NWIIU_NX_MEMBENCH=1 runs it once at start-up and goes on; NWIIU_NX_MEMBENCH=exit runs it and ends the launch
//  (NXDONE) before the guest starts, so a card folder proves the uncached-store question in a few seconds.
//  Question (swhd row 5): are small copies into CpuUncached deko3d memory (uniform ring, command memory, transfer
//  buffers) much slower than into CpuCached memory + one cache clean before the submit?
//  Patterns per pool and size: `copy` = memcpy of `size` bytes to consecutive slots of a ring (how uniform pushes and
//  arena uploads write), `flush1` = the same into cached memory + one clean of the written range at the end (one per
//  submit), `flushN` = a clean after every copy (worst case), `st32` = sequential 4-byte stores (how deko3d writes
//  command words), `rd` = a read of the slot back (verify paths, readbacks).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace nwii::nx::membench {

enum class Mode : uint8_t { copy, flush1, flushN, st32, rd };
inline const char* mode_name(Mode m) {
    switch (m) {
    case Mode::copy: return "copy";
    case Mode::flush1: return "flush1";
    case Mode::flushN: return "flushN";
    case Mode::st32: return "st32";
    case Mode::rd: return "rd";
    }
    return "?";
}

// Copy sizes (bytes): 40 = issue-#72 case, 64 = one line, up to 4 KB (a typical uniform image is 0.3-30 KB).
inline constexpr uint32_t kSizes[] = {40, 64, 256, 1024, 2048, 4096};
inline constexpr uint32_t kRegion = 1u << 20;  // ring the copies walk through (half the A57's 2 MB L2, as a ring chunk)

struct Opts {
    bool on{false};
    bool exit_after{false};
    uint64_t budget{1u << 20};  // bytes written per cell (ops = budget / size, at least 64)
};

// "1" = run and continue, "exit" = run and end the launch, "<n>k" / "<n>m" after a comma = budget per cell.
inline Opts parse(const char* v) {
    Opts o;
    if (v == nullptr || v[0] == '\0' || (v[0] == '0' && v[1] == '\0')) return o;
    if (std::strncmp(v, "exit", 4) == 0) o.on = o.exit_after = true;
    else if (v[0] == '1') o.on = true;
    else return o;
    if (const char* c = std::strchr(v, ','); c != nullptr) {
        char* end = nullptr;
        const unsigned long long n = std::strtoull(c + 1, &end, 10);
        uint64_t mul = 1;
        if (end != nullptr && (*end == 'k' || *end == 'K')) mul = 1024;
        if (end != nullptr && (*end == 'm' || *end == 'M')) mul = 1024 * 1024;
        const uint64_t b = n * mul;
        if (b >= 4096 && b <= (64ull << 20)) o.budget = b;
    }
    return o;
}

inline uint64_t ops_for(uint32_t size, uint64_t budget) {
    const uint64_t n = size == 0 ? 0 : budget / size;
    return n < 64 ? 64 : n;
}

struct Cell {
    std::string pool;
    Mode mode{Mode::copy};
    uint32_t size{0};
    uint64_t ops{0};
    uint64_t bytes{0};
    uint64_t ns{0};
    uint64_t flushes{0};
    double ns_per_op() const { return ops == 0 ? 0.0 : double(ns) / double(ops); }
    double mbps() const { return ns == 0 ? 0.0 : double(bytes) * 1000.0 / double(ns); }
};

// One memory region under test: CPU pointer + size, a clean (flush) callback for cached memory.
struct Region {
    const char* name;
    uint8_t* cpu;
    uint32_t size;  // usable bytes (>= the size of the largest copy)
    bool cached;    // flush modes only run on cached regions
};

// Runs one cell. now() returns nanoseconds; flush(off, len) cleans [off, off+len) of the region.
// The destination walks a ring of min(region.size, kRegion) bytes in steps of `size` aligned to 16 (uniform pushes are
// 256-aligned, arena records 4/16-aligned: 16 keeps every copy unaligned to lines for sizes that are not multiples of 64).
template <class Now, class Flush>
Cell run(const Region& r, Mode mode, uint32_t size, const uint8_t* src, uint64_t budget, Now&& now, Flush&& flush) {
    Cell c;
    c.pool = r.name;
    c.mode = mode;
    c.size = size;
    const uint32_t ring = r.size < kRegion ? r.size : kRegion;
    const uint32_t step = (size + 15u) & ~15u;
    if (size == 0 || step > ring) return c;
    c.ops = ops_for(size, budget);
    uint32_t off = 0;
    uint64_t lo = UINT64_MAX, hi = 0;  // written range since the last flush (flush1)
    volatile uint32_t sink = 0;
    const uint64_t t0 = now();
    for (uint64_t i = 0; i < c.ops; ++i) {
        if (off + step > ring) off = 0;
        uint8_t* dst = r.cpu + off;
        switch (mode) {
        case Mode::copy:
        case Mode::flush1:
        case Mode::flushN:
            std::memcpy(dst, src, size);
            break;
        case Mode::st32: {
            auto* w = reinterpret_cast<volatile uint32_t*>(dst);
            for (uint32_t k = 0; k < size / 4; ++k) w[k] = uint32_t(i + k);
            break;
        }
        case Mode::rd: {
            uint32_t acc = 0;
            const auto* w = reinterpret_cast<const volatile uint32_t*>(dst);
            for (uint32_t k = 0; k < size / 4; ++k) acc += w[k];
            sink = sink + acc;
            break;
        }
        }
        if (mode == Mode::flushN) {
            flush(off, size);
            ++c.flushes;
        } else if (mode == Mode::flush1) {
            if (off < lo) lo = off;
            if (off + size > hi) hi = off + size;
            if (off + step + step > ring) {  // the ring wraps next op: one clean per pass (= per submit)
                flush(uint32_t(lo), uint32_t(hi - lo));
                ++c.flushes;
                lo = UINT64_MAX, hi = 0;
            }
        }
        off += step;
    }
    if (mode == Mode::flush1 && hi > lo) {
        flush(uint32_t(lo), uint32_t(hi - lo));
        ++c.flushes;
    }
    c.ns = now() - t0;
    c.bytes = c.ops * size;
    (void)sink;
    return c;
}

// Modes a region gets: uncached = copy, st32, rd; cached = copy, flush1, flushN, st32, rd.
inline std::vector<Mode> modes_for(const Region& r) {
    if (r.cached) return {Mode::copy, Mode::flush1, Mode::flushN, Mode::st32, Mode::rd};
    return {Mode::copy, Mode::st32, Mode::rd};
}

template <class Now, class Flush>
std::vector<Cell> run_all(const std::vector<Region>& regions, const uint8_t* src, uint64_t budget, Now&& now,
                          Flush&& flush_for /* (region index, off, len) */) {
    std::vector<Cell> out;
    for (size_t ri = 0; ri < regions.size(); ++ri) {
        const Region& r = regions[ri];
        for (const Mode m : modes_for(r))
            for (const uint32_t s : kSizes)
                out.push_back(run(r, m, s, src, budget, now,
                                  [&](uint32_t off, uint32_t len) { flush_for(ri, off, len); }));
    }
    return out;
}

inline std::string tsv_header() { return "pool\tmode\tsize\tops\tbytes\tns\tns_per_op\tmbps\tflushes"; }
inline std::string tsv_row(const Cell& c) {
    char b[256];
    std::snprintf(b, sizeof b, "%s\t%s\t%u\t%llu\t%llu\t%llu\t%.1f\t%.1f\t%llu", c.pool.c_str(), mode_name(c.mode), c.size,
                  (unsigned long long)c.ops, (unsigned long long)c.bytes, (unsigned long long)c.ns, c.ns_per_op(),
                  c.mbps(), (unsigned long long)c.flushes);
    return b;
}

inline const Cell* find(const std::vector<Cell>& cells, const std::string& pool, Mode m, uint32_t size) {
    for (const auto& c : cells)
        if (c.pool == pool && c.mode == m && c.size == size) return &c;
    return nullptr;
}

// Summary per size: uncached copy ns/op over cached flush1 ns/op (the swhd question). 0 = missing cell.
inline double ratio(const std::vector<Cell>& cells, const std::string& uncached, const std::string& cached,
                    uint32_t size) {
    const Cell* u = find(cells, uncached, Mode::copy, size);
    const Cell* c = find(cells, cached, Mode::flush1, size);
    if (u == nullptr || c == nullptr || c->ns_per_op() <= 0.0) return 0.0;
    return u->ns_per_op() / c->ns_per_op();
}

inline std::string summary_line(const std::vector<Cell>& cells, const std::string& uncached, const std::string& cached) {
    std::string s = "nxmembench: ratio " + uncached + "/copy over " + cached + "/flush1:";
    char b[64];
    for (const uint32_t sz : kSizes) {
        std::snprintf(b, sizeof b, " %u=%.1fx", sz, ratio(cells, uncached, cached, sz));
        s += b;
    }
    return s;
}

}  // namespace nwii::nx::membench

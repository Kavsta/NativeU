#pragma once
// nxsnapspan step 0 (fablecopy brief 2): NWIIU_NX_READ32_CENSUS=1 (default off; counters only).
// Who on the render side reads guest memory word by word, and what SnapView::find costs them.
// A thread-local site tag is set by a Scope in the renderer functions that read guest memory; the RenderMemory
// accessors (read8/16/32, spans, read_bytes) and SnapView::find count per tag:
//   rd  = RenderMemory reads made while a SnapView overlay was bound, hit = served by the overlay (find != null),
//   fd  = SnapView::find calls (all callers: reads, captured_span, flat_span, ...), fhit = find returned bytes,
//   rus / fus = sampled wall time (1 in 64 calls per thread, scaled by 64).
// One line per 300 swaps (render thread prints; the resolve-ahead helper's counts are included):
//   rd32: swap=<n> frames=<f> <tag>:<rd/f>,<hit%>,<rus/f>,<fd/f>,<fus/f> ... (tags with no calls are left out)
// Word off: every hook is a single relaxed load of g_on, nothing is counted. Counters are thread-local and flushed
// into the global atomics every kFlushEvery events and at the printer's swap (no RMW per read).
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime::rd32census {

enum Tag : uint8_t {
    kOther = 0,  // no scope set
    kDesc,       // texture descriptor words (surface, surface_level, surface_live, desc_read32)
    kTarget,     // colour / depth target descriptors, target bookkeeping
    kSampler,    // sampler words
    kUniform,    // uniform vectors / blocks
    kFetch,      // fetch shader / attribute tables, fetch rates
    kVertex,     // vertex stream decode
    kIndex,      // index buffer prep
    kShader,     // shader keys, hashes, shader input reads
    kStreamOut,  // stream-out
    kTexData,    // texel data (CPU decode / upload / block view)
    kTags
};
inline const char* tag_name(uint32_t t) {
    static constexpr const char* n[kTags] = {"other", "desc", "target", "sampler", "uniform", "fetch",
                                             "vertex", "index", "shader", "so",     "texdata"};
    return t < kTags ? n[t] : "?";
}

inline bool flag_from(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }
// Lazy: the NX env file is applied with setenv after static init. 0 = not read yet, 1 = off, 2 = on.
inline std::atomic<uint8_t> g_on{0};
inline bool on() {
    uint8_t v = g_on.load(std::memory_order_relaxed);
    if (v == 0) [[unlikely]] {
        v = flag_from(std::getenv("NWIIU_NX_READ32_CENSUS")) ? 2 : 1;
        g_on.store(v, std::memory_order_relaxed);
    }
    return v == 2;
}
inline void set_on_for_test(bool v) { g_on.store(v ? 2 : 1, std::memory_order_relaxed); }

inline thread_local uint8_t t_tag = kOther;
// Innermost scope wins (a descriptor read inside the sampler block is "desc").
struct Scope {
    uint8_t prev;
    bool active;
    // nxswhd49: t_tag (a TLS call on Switch) is touched only while the census is on
    explicit Scope(Tag t) : prev(kOther), active(on()) {
        if (active) {
            prev = t_tag;
            t_tag = t;
        }
    }
    ~Scope() {
        if (active) t_tag = prev;
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};
// Descriptor helpers (surface, desc_read32, ...) serve targets too: inside a kTarget scope their reads stay target.
struct DescScope {
    uint8_t prev;
    bool active;
    DescScope() : prev(kOther), active(false) {  // nxswhd49: no TLS read with the census off
        if (on() && t_tag != kTarget) {
            active = true;
            prev = t_tag;
            t_tag = kDesc;
        }
    }
    ~DescScope() {
        if (active) t_tag = prev;
    }
    DescScope(const DescScope&) = delete;
    DescScope& operator=(const DescScope&) = delete;
};

enum Field : uint8_t { kRd = 0, kRdHit, kRdNs, kFd, kFdHit, kFdNs, kFields };
struct Global {
    std::array<std::array<std::atomic<uint64_t>, kFields>, kTags> c{};
};
inline Global g_totals{};

inline constexpr uint32_t kSampleShift = 6;  // 1 in 64
inline constexpr uint32_t kFlushEvery = 4096;

struct Local {
    std::array<std::array<uint64_t, kFields>, kTags> c{};
    uint32_t events{};
    uint32_t rd_sample{}, fd_sample{};
    bool last_hit{};
    void flush() {
        for (uint32_t t = 0; t < kTags; ++t)
            for (uint32_t f = 0; f < kFields; ++f)
                if (c[t][f]) {
                    g_totals.c[t][f].fetch_add(c[t][f], std::memory_order_relaxed);
                    c[t][f] = 0;
                }
        events = 0;
    }
    ~Local() { flush(); }
    void bump() {
        if (++events >= kFlushEvery) flush();
    }
};
inline Local& local() {
    static thread_local Local l;
    return l;
}
inline void flush_this_thread() { local().flush(); }

inline uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

// Time one call in 64 (per thread); hit = the last SnapView::find made inside `fn` returned bytes.
template <class Fn>
inline auto count_read(Fn&& fn) {
    auto& l = local();
    const uint8_t t = t_tag;
    const bool sample = (l.rd_sample++ & ((1u << kSampleShift) - 1)) == 0;
    l.last_hit = false;
    const uint64_t t0 = sample ? now_ns() : 0;
    auto r = fn();
    if (sample) l.c[t][kRdNs] += (now_ns() - t0) << kSampleShift;
    ++l.c[t][kRd];
    if (l.last_hit) ++l.c[t][kRdHit];
    l.bump();
    return r;
}
// SnapView::find: a sampled call is timed, the others only counted.
inline bool find_sample() { return (local().fd_sample++ & ((1u << kSampleShift) - 1)) == 0; }
inline void count_find(bool hit, uint64_t ns_scaled) {
    auto& l = local();
    const uint8_t t = t_tag;
    ++l.c[t][kFd];
    if (hit) ++l.c[t][kFdHit];
    l.c[t][kFdNs] += ns_scaled;
    l.last_hit = hit;
    l.bump();
}

struct Snapshot {
    std::array<std::array<uint64_t, kFields>, kTags> c{};
};
inline Snapshot snapshot() {
    Snapshot s;
    for (uint32_t t = 0; t < kTags; ++t)
        for (uint32_t f = 0; f < kFields; ++f) s.c[t][f] = g_totals.c[t][f].load(std::memory_order_relaxed);
    return s;
}

inline std::string line(uint64_t swap, uint64_t frames, const Snapshot& now, const Snapshot& prev) {
    std::string out = "rd32: swap=" + std::to_string(swap) + " frames=" + std::to_string(frames);
    const double fr = frames ? static_cast<double>(frames) : 1.0;
    uint64_t tot_rd = 0, tot_fd = 0;
    double tot_rus = 0, tot_fus = 0;
    for (uint32_t t = 0; t < kTags; ++t) {
        uint64_t d[kFields];
        for (uint32_t f = 0; f < kFields; ++f) d[f] = now.c[t][f] - prev.c[t][f];
        if (!d[kRd] && !d[kFd]) continue;
        tot_rd += d[kRd];
        tot_fd += d[kFd];
        tot_rus += d[kRdNs] / 1e3;
        tot_fus += d[kFdNs] / 1e3;
        char b[160];
        std::snprintf(b, sizeof b, " %s:%.0f,%.0f%%,%.0f,%.0f,%.0f", tag_name(t), d[kRd] / fr,
                      d[kRd] ? 100.0 * d[kRdHit] / d[kRd] : 0.0, d[kRdNs] / 1e3 / fr, d[kFd] / fr,
                      d[kFdNs] / 1e3 / fr);
        out += b;
    }
    char b[128];
    std::snprintf(b, sizeof b, " all:%.0f,-,%.0f,%.0f,%.0f", tot_rd / fr, tot_rus / fr, tot_fd / fr, tot_fus / fr);
    out += b;
    return out;
}

}  // namespace nwii::runtime::rd32census

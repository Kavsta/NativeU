#pragma once

// nucp S0 (2026-12-21) NWIIU_CP_PROF=1[,<swaps>]: render-thread command
// processor profile. Every draw is cut into sequential phases by mark() calls
// (one clock read each); the time since the previous mark goes to the phase
// that just ended. Events (draw / swap / clear / copy / other) and the
// render-thread intake (ring slot + snapshot view, live mode) are timed whole.
// Per-frame counters say what the draws carried (fetch-block draws, uniform
// bytes per stage, sampled slots, legacy geometry). One CP-PROF line per
// window (default 300 swaps). Off by default; render thread only, no locks.
// nxdrawfast NWIIU_NX_DRAW_STAGES=1|<n>: the phases run on 1 draw in n only (sample); the line then says
// "sample=1/n", draw_us is per sampled draw and the per-frame phase ms are scaled by n. On without NWIIU_CP_PROF.

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "runtime/draw_stages.h"

namespace nwii::runtime::cpprof {

enum Phase : uint32_t {
    Shader,    // shader identity / translation lookup
    Prep,      // PREP-DRAW key (index hash, descriptor words) + probe + span validation
    Geometry,  // index read, stream decode, triangle expansion, de-instancing
    Plan,      // depth attachment + MRT plan
    Textures,  // VS + PS sampled-texture resolution
    Uniforms,  // uniform assembly (registers, blocks, fetch blocks, suffixes)
    Targets,   // output target, pending clears, MRT targets, depth-only pass
    Samplers,  // GX2 sampler words -> host samplers
    Raster,    // blend word, traces, raster state, pipeline key, dumps
    Align,     // stream: pass alignment before the draw
    Pipeline,  // pipeline lookup (map + mutex)
    Record,    // vertex bindings, index/uniform staging, stream record
    Flush,     // a flush that ran inside the draw (batch full)
    Tail,      // after the record: PREP-DRAW record build, dumps
    kPhases
};
inline constexpr std::array<const char*, kPhases> kPhaseNames{
    "shader", "prep", "geom", "plan", "tex", "uni", "tgt", "smp", "raster",
    "align", "pipe", "rec", "flush", "tail"};

// EvSo (yoshidraw): stream-out GPU round trips (upload, dispatch, fence wait,
// readback, guest write). Nested: it is also inside the draw (or other) event.
enum Event : uint32_t { EvIntake, EvDraw, EvSwap, EvClear, EvCopy, EvOther, EvFlushOut, EvSo, kEvents };
inline constexpr std::array<const char*, kEvents> kEventNames{
    "intake", "draw", "swap", "clear", "copy", "other", "flush_out", "so"};

enum Count : uint32_t {
    Draws,          // gpu_draw entries
    Recorded,       // draws that reached the record
    FetchDraws,     // draws whose VS or PS fetches from a uniform block
    VsUniBytes,     // vertex-stage uniform bytes handed to the GPU layer
    PsUniBytes,     // pixel-stage uniform bytes
    SampledSlots,   // VS + PS sampled slots resolved
    SamplerSlots,   // PS sampler words decoded
    PrepReused,     // PREP-DRAW hits (geometry skipped)
    LegacyGeom,     // draws that decoded geometry (no reuse)
    PipeSkips,      // pipeline pending: draw skipped
    UniSkips,       // NWIIU_UNIFORM_DIRECT: pushes skipped (same image as bound)
    IndexMemoHits,  // NWIIU_PREP_INDEX_MEMO: index hashes served from the memo
    SoDraws,        // yoshidraw: stream-out draws run (records written)
    SoWaits,        // yoshidraw: stream-out fence waits (1 per draw, or 1 per NWIIU_SO_BATCH flush)
    kCounts
};
inline constexpr std::array<const char*, kCounts> kCountNames{
    "draws", "recorded", "fetch_draws", "vs_uni_kb", "ps_uni_kb", "sampled",
    "samplers", "prep_reused", "legacy_geom", "pipe_skips", "uni_skips", "idx_memo",
    "so_draws", "so_waits"};

inline uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

// Parse "1" / "1,<swaps>" / "0". Returns the window in swaps, 0 = off.
inline uint32_t parse_window(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return 0;
    uint32_t window = 300;
    if (const char* comma = std::strchr(v, ','); comma != nullptr) {
        const unsigned long w = std::strtoul(comma + 1, nullptr, 10);
        if (w >= 10 && w <= 100000) window = static_cast<uint32_t>(w);
    }
    return window;
}

struct Prof {
    uint32_t window{};  // swaps per report, 0 = off
    std::array<uint64_t, kPhases> phase_ns{};
    std::array<uint64_t, kEvents> event_ns{};
    std::array<uint64_t, kCounts> counts{};
    uint32_t frames{};
    bool in_draw{};
    uint64_t last{};
    uint64_t flush_t0{};
    uint32_t sample{1};    // nxdrawfast: phases on 1 draw in `sample`
    uint32_t left{0};
    uint64_t sampled{0};   // draws that ran the phases

    bool on() const { return window != 0; }
    // nxdrawfast: true = this draw runs the phase marks (the first draw always does)
    bool take() {
        if (sample <= 1) return true;
        if (left == 0) {
            left = sample - 1;
            return true;
        }
        --left;
        return false;
    }
    void begin_draw(uint64_t t) { in_draw = true; last = t; ++counts[Draws]; ++sampled; }
    void skip_draw() { ++counts[Draws]; }
    void mark(Phase p, uint64_t t) {
        if (!in_draw) return;
        phase_ns[p] += t - last;
        last = t;
    }
    void end_draw(uint64_t t) { mark(Tail, t); in_draw = false; }
    void event(Event e, uint64_t ns) { event_ns[e] += ns; }
    void count(Count c, uint64_t n = 1) { counts[c] += n; }
    // A flush inside a draw ends the running phase as Record and is its own
    // phase; outside a draw it is timed whole (it is inside its event too).
    void flush_begin(uint64_t t) {
        if (in_draw) mark(Record, t);
        flush_t0 = t;
    }
    void flush_end(uint64_t t) {
        if (in_draw) mark(Flush, t);
        else event(EvFlushOut, t - flush_t0);
    }
    uint64_t draw_phase_ns() const {
        uint64_t s = 0;
        for (const auto v : phase_ns) s += v;
        return s;
    }
    // Called once per swap; returns the report line when the window is full.
    std::string swap(unsigned long long swap_count) {
        if (!on() || ++frames < window) return {};
        const double f = frames;
        const double draws = static_cast<double>(counts[Draws]);
        // nxdrawfast: per-draw figures over the draws that ran the phases; per-frame ms scaled up by the period
        const double per = sample > 1 ? static_cast<double>(sampled) : draws;
        const double scale = sample > 1 ? static_cast<double>(sample) : 1.0;
        char buf[256];
        std::string line;
        std::snprintf(buf, sizeof buf, "CP-PROF swap=%llu frames=%u draws=%.1f/f draw_us=%.2f |",
                      swap_count, frames, draws / f,
                      per > 0 ? draw_phase_ns() / 1e3 / per : 0.0);
        line += buf;
        if (sample > 1) {
            std::snprintf(buf, sizeof buf, " sample=1/%u sampled=%llu |", sample,
                          static_cast<unsigned long long>(sampled));
            line += buf;
        }
        for (uint32_t i = 0; i < kPhases; ++i) {
            std::snprintf(buf, sizeof buf, " %s=%.3f/%.2f", kPhaseNames[i], phase_ns[i] * scale / f / 1e6,
                          per > 0 ? phase_ns[i] / 1e3 / per : 0.0);
            line += buf;
        }
        line += " | ev_ms/f:";
        for (uint32_t i = 0; i < kEvents; ++i) {
            std::snprintf(buf, sizeof buf, " %s=%.3f", kEventNames[i], event_ns[i] / f / 1e6);
            line += buf;
        }
        line += " | per_f:";
        for (uint32_t i = 0; i < kCounts; ++i) {
            const bool kb = i == VsUniBytes || i == PsUniBytes;
            std::snprintf(buf, sizeof buf, " %s=%.1f", kCountNames[i],
                          counts[i] / f / (kb ? 1024.0 : 1.0));
            line += buf;
        }
        phase_ns = {};
        event_ns = {};
        counts = {};
        frames = 0;
        sampled = 0;
        return line;
    }
};

// The render thread's profile (one renderer per process).
inline Prof& prof() {
    static Prof p = [] {
        Prof q{parse_window(std::getenv("NWIIU_CP_PROF"))};
        if (const uint32_t n = drawstages::every(); n != 0) {  // nxdrawfast NWIIU_NX_DRAW_STAGES
            if (q.window == 0) q.window = 300;
            q.sample = n;
        }
        return q;
    }();
    return p;
}
inline bool on() { return prof().on(); }
inline void mark(Phase p) {
    if (auto& pr = prof(); pr.on() && pr.in_draw) pr.mark(p, now_ns());
}
inline void count(Count c, uint64_t n = 1) {
    if (auto& pr = prof(); pr.on()) pr.count(c, n);
}

// gpu_draw scope: begin at construction, Tail at destruction (every return).
struct DrawScope {
    bool active;
    DrawScope() : active(on()) {
        if (!active) return;
        if (auto& p = prof(); p.take()) {
            p.begin_draw(now_ns());
        } else {  // nxdrawfast: not sampled, counted only
            p.skip_draw();
            active = false;
        }
    }
    ~DrawScope() { if (active) prof().end_draw(now_ns()); }
    DrawScope(const DrawScope&) = delete;
    DrawScope& operator=(const DrawScope&) = delete;
};
struct FlushScope {
    bool active;
    FlushScope() : active(on()) { if (active) prof().flush_begin(now_ns()); }
    ~FlushScope() { if (active) prof().flush_end(now_ns()); }
    FlushScope(const FlushScope&) = delete;
    FlushScope& operator=(const FlushScope&) = delete;
};
struct EventScope {
    Event e;
    uint64_t t0;
    EventScope(Event ev) : e(ev), t0(on() ? now_ns() : 0) {}
    ~EventScope() { if (t0 != 0) prof().event(e, now_ns() - t0); }
    EventScope(const EventScope&) = delete;
    EventScope& operator=(const EventScope&) = delete;
};

}  // namespace nwii::runtime::cpprof

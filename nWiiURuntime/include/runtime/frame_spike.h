// yoshismooth: per-frame spike log. NWIIU_SPIKE_LOG=1 (default off) logs every flip interval over
// NWIIU_SPIKE_MS (default 20) with the cause tags that changed in that interval, plus a SPIKE-SUMMARY
// every kSummarySwaps flips (spikes/min, per-tag totals). Pure logic: the renderer feeds counter samples.
#pragma once
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <string>

namespace nwii::runtime::framespike {

inline constexpr uint64_t kSummarySwaps = 600;

// Pacing sleeps in ns, monotonic, published by the GX2 runtime at every flip (host wait for the vblank).
inline std::atomic<int64_t> g_pace_sleep_ns{0};
inline std::atomic<int64_t> g_idle_sleep_ns{0};

// Monotonic counters sampled once per swap.
struct Sample {
    uint64_t async_skipped = 0;   // draws skipped while an async build was pending
    uint64_t async_built = 0;     // async pipeline builds that finished (live_async)
    uint64_t live_pipeline = 0;   // pipelines created in-frame (render thread)
    uint64_t live_translate = 0;  // shader translations in-frame
    uint64_t pipelines = 0;       // pipeline object count (any creation incl. prewarm)
    uint64_t tex_late = 0;        // texture first uses with no finished preload (late + unknown)
    uint64_t tex_adopt_ns = 0;    // ns spent adopting/uploading preloaded textures at swap
    uint64_t holds = 0;           // frames the present hold kept back
    uint64_t audio_underruns = 0;
    // per-frame time breakdown (monotonic ns; the delta over a flip interval is printed on spikes)
    uint64_t rt_busy_ns = 0;      // render thread busy (encode + waits inside commands)
    uint64_t guest_wait_ns = 0;   // guest blocked on render-thread fences (DrawDone / swap)
    int64_t pace_ns = 0;          // host sleep for vsync/flip pacing
    int64_t idle_ns = 0;          // guest idle sleep (nothing runnable)
    uint64_t cmds = 0;            // render commands executed
    uint64_t swap_ns = 0;         // last swap processing time (instantaneous, not monotonic)
    uint64_t so_wait_ns = 0;      // yoshislow: render thread waiting on stream-out round trips (so_flush)
};

// Dominant cost of a flip interval: the frame's work = ms - pacing sleeps. "rt" = render thread busy covers
// most of it, "gwait" = guest blocked on fences, "guest" = guest CPU (the rest), "idle" = mostly pacing.
// yoshislow: vblank_ms > 0 adds the vsync-quantisation rule. A render thread
// busier than one vblank cannot make that vblank, so the flip lands on the
// next one: rt 21 ms -> a 33.3 ms interval at 60 Hz. The wait for that vblank
// is not a published pacing sleep, so without this rule it was counted as
// "guest" (USER draw2 log 12-22: rt 21 + gwait 14 on 33.4 ms flips read dom=guest).
inline const char* dominant(double ms, const Sample& p, const Sample& c, double vblank_ms = 0.0) {
    const double rt = (c.rt_busy_ns - p.rt_busy_ns) / 1e6;
    const double gw = (c.guest_wait_ns - p.guest_wait_ns) / 1e6;
    const double sl = ((c.pace_ns - p.pace_ns) + (c.idle_ns - p.idle_ns)) / 1e6;
    const double work = ms - sl;
    const double guest = work - gw;
    if (work < 0.5 * ms) return "idle";
    if (rt >= 0.8 * work) return "rt";
    if (vblank_ms > 0.0 && rt > 0.9 * vblank_ms &&
        ms <= std::ceil(rt / vblank_ms) * vblank_ms + 0.15 * vblank_ms) return "rt";
    if (gw >= guest && gw >= 0.25 * work) return "gwait";
    return "guest";
}

inline bool parse_enabled(const char* v) { return v != nullptr && v[0] != '\0' && v[0] != '0'; }
inline uint64_t parse_ms(const char* v, uint64_t def) {
    if (v == nullptr || v[0] == '\0') return def;
    char* end = nullptr;
    const unsigned long long x = std::strtoull(v, &end, 10);
    return (end != v && *end == '\0' && x >= 1 && x <= 10000) ? x : def;
}

// Cause tags for the change cur-prev (a texture adopt over 2 ms counts as a texture upload cost).
inline std::string tags(const Sample& p, const Sample& c) {
    std::string t;
    const auto add = [&](const char* s) { if (!t.empty()) t += ','; t += s; };
    if (c.async_skipped > p.async_skipped) add("async_skip");
    if (c.async_built > p.async_built) add("async_done");
    if (c.live_pipeline > p.live_pipeline) add("pipe_in_frame");
    if (c.live_translate > p.live_translate) add("translate_in_frame");
    if (c.pipelines > p.pipelines) add("pipe_new");
    if (c.tex_late > p.tex_late) add("tex_late");
    if (c.tex_adopt_ns - p.tex_adopt_ns > 2'000'000) add("tex_upload");
    if (c.holds > p.holds) add("held");
    if (c.audio_underruns > p.audio_underruns) add("audio");
    if (t.empty()) t = "none";  // unexplained: GC/allocation/guest CPU
    return t;
}

class Log {
public:
    Log() = default;
    Log(bool on, uint64_t thresh_ms, double vblank_ms = 0.0) : on_(on), thresh_ms_(thresh_ms), vblank_ms_(vblank_ms) {}
    bool on() const { return on_; }
    // ms = wall ms since the previous swap. Returns the line to print ("" = none).
    std::string step(uint64_t swap, double ms, const Sample& cur) {
        std::string out;
        if (on_ && have_prev_) {
            ++frames_; window_ms_ += ms;
            if (ms > static_cast<double>(thresh_ms_)) {
                ++spikes_;
                if (ms > worst_) worst_ = ms;
                const std::string tg = tags(prev_, cur);
                if (tg == "none") ++unexplained_;
                if (tg.find("async_skip") != std::string::npos) ++by_async_;
                if (tg.find("tex_") != std::string::npos) ++by_tex_;
                if (tg.find("pipe_") != std::string::npos || tg.find("translate") != std::string::npos) ++by_pipe_;
                if (tg.find("held") != std::string::npos) ++by_hold_;
                const double rt = (cur.rt_busy_ns - prev_.rt_busy_ns) / 1e6;
                const double gw = (cur.guest_wait_ns - prev_.guest_wait_ns) / 1e6;
                const double pace = (cur.pace_ns - prev_.pace_ns) / 1e6;
                const double idle = (cur.idle_ns - prev_.idle_ns) / 1e6;
                const char* dom = dominant(ms, prev_, cur, vblank_ms_);
                if (dom[0] == 'r') ++dom_rt_; else if (dom[0] == 'g' && dom[1] == 'w') ++dom_gwait_;
                else if (dom[0] == 'g') ++dom_guest_; else ++dom_idle_;
                char b[320];
                std::snprintf(b, sizeof(b),
                              "SPIKE swap=%llu ms=%.1f cause=%s rt=%.1f gwait=%.1f guest=%.1f pace=%.1f idle=%.1f "
                              "cmds=%llu swap_ms=%.1f dom=%s so=%.1f",
                              static_cast<unsigned long long>(swap), ms, tg.c_str(), rt, gw,
                              ms - gw - pace - idle, pace, idle,
                              static_cast<unsigned long long>(cur.cmds - prev_.cmds), cur.swap_ns / 1e6, dom,
                              (cur.so_wait_ns - prev_.so_wait_ns) / 1e6);
                out = b;
            }
            if (frames_ >= kSummarySwaps) {
                char b[320];
                std::snprintf(b, sizeof(b),
                              "SPIKE-SUMMARY swap=%llu frames=%llu spikes=%llu spikes_per_min=%.2f worst_ms=%.1f "
                              "async_skip=%llu tex=%llu pipe=%llu held=%llu unexplained=%llu thresh_ms=%llu "
                              "dom_rt=%llu dom_gwait=%llu dom_guest=%llu dom_idle=%llu",
                              static_cast<unsigned long long>(swap), static_cast<unsigned long long>(frames_),
                              static_cast<unsigned long long>(spikes_),
                              window_ms_ > 0 ? spikes_ * 60000.0 / window_ms_ : 0.0, worst_,
                              static_cast<unsigned long long>(by_async_), static_cast<unsigned long long>(by_tex_),
                              static_cast<unsigned long long>(by_pipe_), static_cast<unsigned long long>(by_hold_),
                              static_cast<unsigned long long>(unexplained_),
                              static_cast<unsigned long long>(thresh_ms_),
                              static_cast<unsigned long long>(dom_rt_), static_cast<unsigned long long>(dom_gwait_),
                              static_cast<unsigned long long>(dom_guest_), static_cast<unsigned long long>(dom_idle_));
                if (!out.empty()) out += '\n';
                out += b;
                frames_ = spikes_ = by_async_ = by_tex_ = by_pipe_ = by_hold_ = unexplained_ = dom_rt_ = dom_gwait_ = dom_guest_ = dom_idle_ = 0;
                window_ms_ = worst_ = 0;
            }
        }
        prev_ = cur;
        have_prev_ = true;
        return out;
    }

private:
    bool on_ = false, have_prev_ = false;
    double vblank_ms_ = 0.0;
    uint64_t thresh_ms_ = 20, frames_ = 0, spikes_ = 0, by_async_ = 0, by_tex_ = 0, by_pipe_ = 0, by_hold_ = 0,
             unexplained_ = 0, dom_rt_ = 0, dom_gwait_ = 0, dom_guest_ = 0, dom_idle_ = 0;
    double window_ms_ = 0, worst_ = 0;
    Sample prev_;
};

}  // namespace nwii::runtime::framespike

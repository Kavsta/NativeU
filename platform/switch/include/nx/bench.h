#pragma once
// nxperf: deterministic-replay benchmark rows for the Switch build (pure logic, unit-tested on the Mac).
// Enabled by NWIIU_BENCH=<tag> (env.txt): the run is a scripted replay (NWIIU_PAD_SCRIPT + NWIIU_EXIT_SWAP, set by the
// kit's env.txt). Every NWIIU_BENCH_EVERY swaps (default 300) one CSV row goes to sdmc:/nxport/bench.csv:
//   tag,swap_end,frames,wall_ms_f,guest_ms_f,present_ms_f,draw_ms_f,minstr_f,dispatch_k_f,fallback_f,fp
// nxcount appends (after fp): wait_ms_f busy_ms_f (guest time minus pacing/idle sleeps), arrivals by cause per frame
// (blr/bctr/direct/import in k, slice_end/nofit/interp per frame), dk commands/uniform bytes/pushes/binds per draw,
// pipeline binds skipped, draws, top guest threads "addr:Minstr_f;..".
// guest = machine.run() (recompiled code, interpreter, HLE incl. GX2 command intake on the guest thread),
// present = renderer pump + deko3d submit/present wait, draw = the framecost "draw" bucket inside it (needs
// NWIIU_FRAME_COST=1; 0 otherwise). All per frame. fp = FNV-1a over the integer counters of every window so far
// (swap, instructions, native dispatches, fallbacks): two variants/orderings of the same replay must print the
// same fp, otherwise the runs are not comparable (A/B gate). Ordering for several builds: A B B A, fresh start each.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace nwii::nx::bench {

constexpr uint64_t kFnvOffset = 1469598103934665603ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

inline uint64_t fnv_u64(uint64_t h, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        h ^= (v >> (i * 8)) & 0xFF;
        h *= kFnvPrime;
    }
    return h;
}

struct Window {
    uint64_t swap_end{};
    uint64_t frames{};
    double wall_ms{}, guest_ms{}, present_ms{}, draw_ms{};  // totals over the window
    uint64_t instructions{}, dispatches{}, fallbacks{};
    // nxcount (all outside the fingerprint except where the base counters already are):
    double wait_ms{};                       // total pacing/idle sleep on the guest side in the window
    uint64_t exits[7]{};                    // arrivals by cause: blr, bctr, direct, import, slice_end, nofit, interp
    uint64_t dk_cmds{}, uniform_bytes{}, uniform_pushes{}, ubo_binds{}, draws{}, pipeline_skips{};
    std::string threads;                    // top guest threads "addr:minstr_f;..." (precomputed by the caller)
    // nxpktcache: draw-packet slot lookups / hits in the window (shader, tex, geom, pipe), NWIIU_NX_DRAW_PACKET
    uint64_t pkt_look[4]{}, pkt_hit[4]{};
    uint64_t nochain{};  // nxctxkeep: arrivals with chaining off by a stale endpoint (execcount stale)
    // nxsync28 NWIIU_NX_THREAD_CPU: ready-made trailing columns (thr_columns), empty when the word is off
    std::string thr;
};

inline const char* csv_thr_header() { return ",thr_main_ms,thr_render_ms,thr_cafe0_ms,thr_audio_ms,thr_pool_ms"; }
// Totals of the window in ms -> the columns above, per frame.
inline std::string thr_columns(double main_ms, double render_ms, double cafe0_ms, double audio_ms, double pool_ms,
                               uint64_t frames) {
    const double f = frames ? static_cast<double>(frames) : 1.0;
    char b[96];
    std::snprintf(b, sizeof b, ",%.3f,%.3f,%.3f,%.3f,%.3f", main_ms / f, render_ms / f, cafe0_ms / f, audio_ms / f,
                  pool_ms / f);
    return b;
}

// Guest threads as "addr:minstr_f;addr:minstr_f" from (thread, instructions) pairs, largest first, at most `top`.
inline std::string format_threads(const std::vector<std::pair<uint32_t, uint64_t>>& v, uint64_t frames, size_t top = 4) {
    std::string out;
    char b[48];
    const double f = frames ? static_cast<double>(frames) : 1.0;
    for (size_t i = 0; i < v.size() && i < top; ++i) {
        std::snprintf(b, sizeof b, "%s%08X:%.3f", i ? ";" : "", v[i].first, static_cast<double>(v[i].second) / f / 1e6);
        out += b;
    }
    return out;
}

inline const char* csv_header() {
    return "tag,swap_end,frames,wall_ms_f,guest_ms_f,present_ms_f,draw_ms_f,minstr_f,dispatch_k_f,fallback_f,fp"
           ",wait_ms_f,busy_ms_f,blr_k_f,bctr_k_f,direct_k_f,import_k_f,sliceend_f,nofit_f,interp_f,"
           "dkcmd_draw,ubytes_draw,upush_draw,ubind_draw,pipeskip_f,draws_f,thr,"
           "pkt_sh_pct,pkt_tex_pct,pkt_geom_pct,pkt_pipe_pct,nochain_k_f";
}

// Folds a window into the running fingerprint and formats the CSV row. Empty windows (no frames) give "".
inline std::string row(const std::string& tag, const Window& w, uint64_t& fp) {
    if (w.frames == 0) return {};
    fp = fnv_u64(fp, w.swap_end);
    fp = fnv_u64(fp, w.instructions);
    fp = fnv_u64(fp, w.dispatches);
    fp = fnv_u64(fp, w.fallbacks);
    const double f = static_cast<double>(w.frames);
    char buf[768];
    const double draws = static_cast<double>(w.draws);
    const auto per = [&](uint64_t v) { return draws > 0 ? static_cast<double>(v) / draws : 0.0; };
    const double wait_f = w.wait_ms / f;
    const double busy_f = std::max(0.0, w.guest_ms / f - wait_f);
    auto k = [&](unsigned i) { return static_cast<double>(w.exits[i]) / f / 1e3; };
    const auto pct = [&](int i) {
        return w.pkt_look[i] ? 100.0 * static_cast<double>(w.pkt_hit[i]) / static_cast<double>(w.pkt_look[i]) : 0.0;
    };
    std::snprintf(buf, sizeof buf, "%s,%llu,%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f,%.1f,%016llx,%.3f,%.3f,%.2f,%.2f,%.2f,%.2f,%.1f,%.1f,%.1f,%.1f,%.1f,%.2f,%.2f,%.1f,%.1f,%s,%.1f,%.1f,%.1f,%.1f,%.2f", tag.c_str(),
                  static_cast<unsigned long long>(w.swap_end), static_cast<unsigned long long>(w.frames),
                  w.wall_ms / f, w.guest_ms / f, w.present_ms / f, w.draw_ms / f,
                  static_cast<double>(w.instructions) / f / 1e6, static_cast<double>(w.dispatches) / f / 1e3,
                  static_cast<double>(w.fallbacks) / f, static_cast<unsigned long long>(fp), wait_f, busy_f, k(0), k(1), k(2), k(3),
                  static_cast<double>(w.exits[4]) / f, static_cast<double>(w.exits[5]) / f,
                  static_cast<double>(w.exits[6]) / f, per(w.dk_cmds), per(w.uniform_bytes), per(w.uniform_pushes),
                  per(w.ubo_binds), static_cast<double>(w.pipeline_skips) / f, draws / f, w.threads.c_str(), pct(0),
                  pct(1), pct(2), pct(3), static_cast<double>(w.nochain) / f / 1e3);
    return buf + w.thr;
}

}  // namespace nwii::nx::bench

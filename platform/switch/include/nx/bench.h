#pragma once
// nxperf: deterministic-replay benchmark rows for the Switch build (pure logic, unit-tested on the Mac).
// Enabled by NWIIU_BENCH=<tag> (env.txt): the run is a scripted replay (NWIIU_PAD_SCRIPT + NWIIU_EXIT_SWAP, set by the
// kit's env.txt). Every NWIIU_BENCH_EVERY swaps (default 300) one CSV row goes to sdmc:/nxport/bench.csv:
//   tag,swap_end,frames,wall_ms_f,guest_ms_f,present_ms_f,draw_ms_f,minstr_f,dispatch_k_f,fallback_f,fp
// guest = machine.run() (recompiled code, interpreter, HLE incl. GX2 command intake on the guest thread),
// present = renderer pump + deko3d submit/present wait, draw = the framecost "draw" bucket inside it (needs
// NWIIU_FRAME_COST=1; 0 otherwise). All per frame. fp = FNV-1a over the integer counters of every window so far
// (swap, instructions, native dispatches, fallbacks): two variants/orderings of the same replay must print the
// same fp, otherwise the runs are not comparable (A/B gate). Ordering for several builds: A B B A, fresh start each.
#include <cstdint>
#include <cstdio>
#include <string>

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
};

inline const char* csv_header() {
    return "tag,swap_end,frames,wall_ms_f,guest_ms_f,present_ms_f,draw_ms_f,minstr_f,dispatch_k_f,fallback_f,fp";
}

// Folds a window into the running fingerprint and formats the CSV row. Empty windows (no frames) give "".
inline std::string row(const std::string& tag, const Window& w, uint64_t& fp) {
    if (w.frames == 0) return {};
    fp = fnv_u64(fp, w.swap_end);
    fp = fnv_u64(fp, w.instructions);
    fp = fnv_u64(fp, w.dispatches);
    fp = fnv_u64(fp, w.fallbacks);
    const double f = static_cast<double>(w.frames);
    char buf[320];
    std::snprintf(buf, sizeof buf, "%s,%llu,%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f,%.1f,%016llx", tag.c_str(),
                  static_cast<unsigned long long>(w.swap_end), static_cast<unsigned long long>(w.frames),
                  w.wall_ms / f, w.guest_ms / f, w.present_ms / f, w.draw_ms / f,
                  static_cast<double>(w.instructions) / f / 1e6, static_cast<double>(w.dispatches) / f / 1e3,
                  static_cast<double>(w.fallbacks) / f, static_cast<unsigned long long>(fp));
    return buf;
}

}  // namespace nwii::nx::bench

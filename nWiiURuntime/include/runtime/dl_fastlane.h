#pragma once

// nxcapdiet commit 3, step 0: NWIIU_NX_DL_FASTLANE=profile (default off; counters only).
//
// fablecapture: 728 list calls per frame on the Switch play stack, 93 % of them
// NWIIU_NX_DL_XFER fast hits, cost 1.95 ms/f of replay_display_list self time
// (~2.7 us each). A fast lane would give a memo-hit list a precomputed entry
// (coalesced patch runs, the residual commands, counters to add) and skip the
// generic preamble. Before building it, this counts what the preamble does on a
// hit and times one call in 64 with the raw tick (fast_clock.h):
//   pre   = entry of replay_display_list .. the first patch of the fast path
//   patch = the fast path itself (patch runs applied + residual commands run,
//           nested list calls included)
//   post  = after the fast path .. return (stats, memo bookkeeping, RAII restores)
// est_saved_ms/f = hits/f x mean(pre + post) of the sampled hits: what a lane
// that keeps today's patch + residual work could remove (an upper bound).
// Go for step 1: est_saved >= 0.8 ms/f at the level on the card.
//
// "1" and "verify" (the lane itself, step 1) are not built yet: they are refused
// with a log line and the word stays off.

#include "runtime/fast_clock.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace nwii::runtime::dlfast {

enum class Mode : uint8_t { off, profile };

// Returns the mode; `refused` is set when the value names a step not built yet.
inline Mode parse_mode(const char* v, bool* refused = nullptr) {
    if (refused) *refused = false;
    if (v == nullptr || *v == '\0') return Mode::off;
    const std::string_view s(v);
    if (s == "profile") return Mode::profile;
    if (refused && (s == "1" || s == "verify")) *refused = true;
    return Mode::off;
}

struct Profile {
    uint64_t calls{};      // every replay_display_list call (the sampler's counter)
    uint64_t lists{};      // calls seen while the word is on
    uint64_t hits{};       // xfer fast hits (the walk was skipped)
    uint64_t runs{};       // patch runs applied on hits
    uint64_t ran{};        // residual commands run on hits
    // preamble steps that did work on a hit
    uint64_t on_rbr{}, on_site{}, on_scratch{}, on_barrier{}, on_seg{};
    // sampled hits (1 call in sample_mask + 1)
    uint64_t sampled{}, pre_ticks{}, patch_ticks{}, post_ticks{};
    uint64_t last_swap{};
};

inline uint64_t mean_ns(uint64_t ticks, uint64_t n) { return n == 0 ? 0 : fastclock::tick_ns(ticks) / n; }

// est_saved_ms/f from the counters of `frames` swaps
inline double est_saved_ms_per_frame(const Profile& p, double frames) {
    if (frames <= 0 || p.sampled == 0) return 0.0;
    const double per_hit_ns =
        static_cast<double>(fastclock::tick_ns(p.pre_ticks + p.post_ticks)) / static_cast<double>(p.sampled);
    return p.hits / frames * per_hit_ns / 1e6;
}

inline std::string line(const Profile& p, uint64_t swap, double frames) {
    if (frames <= 0) frames = 1;
    char text[512];
    std::snprintf(text, sizeof text,
                  "dlfast: swap=%llu mode=profile lists/f=%.1f hit/f=%.1f runs/f=%.1f ran/f=%.1f sampled=%llu "
                  "pre_ns=%llu patch_ns=%llu post_ns=%llu est_saved_ms/f=%.3f on_hits(rbr=%.1f site=%.1f scratch=%.1f "
                  "barrier=%.1f seg=%.1f)/f raw_tick=%d\n",
                  static_cast<unsigned long long>(swap), p.lists / frames, p.hits / frames, p.runs / frames,
                  p.ran / frames, static_cast<unsigned long long>(p.sampled),
                  static_cast<unsigned long long>(mean_ns(p.pre_ticks, p.sampled)),
                  static_cast<unsigned long long>(mean_ns(p.patch_ticks, p.sampled)),
                  static_cast<unsigned long long>(mean_ns(p.post_ticks, p.sampled)),
                  est_saved_ms_per_frame(p, frames), p.on_rbr / frames, p.on_site / frames, p.on_scratch / frames,
                  p.on_barrier / frames, p.on_seg / frames, fastclock::kRaw ? 1 : 0);
    return text;
}

}  // namespace nwii::runtime::dlfast

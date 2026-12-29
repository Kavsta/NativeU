#pragma once
#include <atomic>
#include <cstdint>
#include "../audio_meter.h"
// (swhd-base shared1) The recorder (lab_frames.cpp) is Color Splash's: it links only into the pmcs build (its title
// folder). Shared code that still calls it (deko present, fs reads, exit, route) sees kOn = false in other titles' builds
// and the inline no-ops below, so a Yoshi build has no 48,000-row table, no 10 s [sound]/[health] clock reads and no
// pmcs-frames.csv. (Next step of the shared-backend plan: those call sites become title hooks too.)
namespace labframes {
#if defined(YEXP_TITLE_PMCS) && YEXP_DEV_TOOLS
inline constexpr bool kOn = true;
#else
inline constexpr bool kOn = false;
#endif
inline std::atomic<uint64_t> swap{0},port{0},videos{0};
// Per-frame totals are sampled on the render thread. Filter ID is render-only.
inline int filterId=-1;
inline std::atomic<uint64_t> codecUs{0},resumeUs{0},callbackUs{0},readUs{0},movieBytes{0},otherBytes{0};
inline std::atomic<uint32_t> readsPending{0},decodePending{0};
// The codec owns this lifetime, independent of script marks and replay length.
inline std::atomic<unsigned> movies{0};
inline bool opening() {
    return movies.load(std::memory_order_relaxed) && videos.load(std::memory_order_relaxed)<240;
}
#if defined(YEXP_TITLE_PMCS) && YEXP_DEV_TOOLS
void push(uint64_t ns, uint64_t draws, bool picture, float scale, double busy, uint64_t samples,
          uint64_t t0, uint64_t t1, uint64_t t2, uint64_t t3);
void slow(char kind, uint32_t guest, uint32_t key, uint32_t lr, uint64_t ns);
void finish();
void health();
#else
inline void push(uint64_t, uint64_t, bool, float, double, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {}
inline void slow(char, uint32_t, uint32_t, uint32_t, uint64_t) {}
inline void finish() {}
inline void health() {}
#endif
// the audio counters (audio_meter.h; audio_out.cpp / ax.cpp feed them)
using audio_meter::pcm;
using audio_meter::active;
using audio_meter::pulled;
using audio_meter::audible;
using audio_meter::decoded;
using audio_meter::unsupported;
}

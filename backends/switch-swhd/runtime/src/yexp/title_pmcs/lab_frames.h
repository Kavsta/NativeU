#pragma once
#include <atomic>
#include <cstdint>
namespace labframes {
inline std::atomic<uint64_t> swap{0},port{0},videos{0};
void push(uint64_t ns, uint64_t draws, bool picture, float scale, double busy, uint64_t samples,
          uint64_t t0, uint64_t t1, uint64_t t2, uint64_t t3);
// Per-frame totals are sampled on the render thread. Filter ID is render-only.
inline int filterId=-1;
inline std::atomic<uint64_t> codecUs{0},resumeUs{0},callbackUs{0},readUs{0},movieBytes{0},otherBytes{0};
inline std::atomic<uint32_t> readsPending{0},decodePending{0};
// The codec owns this lifetime, independent of script marks and replay length.
inline std::atomic<unsigned> movies{0};
inline bool opening() {
    return movies.load(std::memory_order_relaxed) && videos.load(std::memory_order_relaxed)<240;
}
void slow(char kind, uint32_t guest, uint32_t key, uint32_t lr, uint64_t ns);
void finish();
}

namespace labframes {inline std::atomic<uint64_t> pcm{0},active{0},pulled{0},audible{0},decoded{0},unsupported{0}; void health();}

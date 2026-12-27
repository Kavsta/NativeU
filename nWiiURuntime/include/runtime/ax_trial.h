#pragma once
#include "runtime/audio_pace.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cstdint>

namespace nwii::runtime::axtrial {
enum class Policy : unsigned { boot, adaptive, cap12, swap, budget };
inline Policy parse(const char* p) {
    if (p && !std::strcmp(p,"adaptive")) return Policy::adaptive;
    if (p && !std::strcmp(p,"cap12")) return Policy::cap12;
    if (p && !std::strcmp(p,"swap")) return Policy::swap;
    if (p && !std::strcmp(p,"budget")) return Policy::budget;
    return Policy::boot;
}
// Guest-owner only. Count samples once, including the submitted but unpublished
// commands. Credit follows guest cadence, not the previous frame's wall time.
// Restore a low FIFO by at most one extra AX callback group per swap. Never
// accumulate missed device time as future guest work.
struct Budget {
    uint32_t remainder{};
    uint32_t request(uint32_t interval, uint32_t have) {
        const uint32_t nominal = 800u * std::clamp(interval, 1u, 4u);
        const uint32_t credit = remainder + nominal;
        const uint32_t frames = credit / audiopace::kAxFrameSamples;
        remainder = credit % audiopace::kAxFrameSamples;
        // Two periods in hardware and one output quantum leave ~64 ms unusable.
        const uint32_t reserve = 64u*48 + 2*nominal;
        if (have >= reserve + nominal) return 0;
        const uint32_t headroom = (reserve + nominal - have) / audiopace::kAxFrameSamples;
        return std::min(frames + (have + 144u < reserve), headroom);
    }
};
struct Metrics {
    std::atomic<uint64_t> requested{},completed{},overflow{},policy_changes{};
    std::atomic<unsigned> active{},pending{},in_transit{},ready{},device{},last{};
};
inline Metrics& stats(){static Metrics s;return s;}
}

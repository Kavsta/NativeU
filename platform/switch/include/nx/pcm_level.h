#pragma once
// best7 nxpcm: is the audio we hand to audout actually sound? The pump's underrun/silent counters only see the ring;
// a mixer that produces all-zero PCM (best6 / rcpu HW 12-23: "no sound" with a healthy pump) looks fine there.
// Each released buffer is scanned once (2048 samples, trivial next to the 21 ms it plays): its peak |sample|, and a
// buffer counts as "loud" when the peak reaches kLoudPeak (~-54 dBFS).
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace nwii::nx::pcm {

constexpr int kLoudPeak = 64;

inline int peak_abs(const int16_t* s, size_t n) {
    int p = 0;
    for (size_t i = 0; i < n; ++i) {
        const int v = s[i] < 0 ? -int(s[i]) : int(s[i]);
        if (v > p) p = v;
    }
    return p;
}

struct Level {
    std::atomic<uint64_t> buffers{0}, loud{0};
    std::atomic<int> peak_since_line{0};
    void add(const int16_t* s, size_t n) {
        const int p = peak_abs(s, n);
        buffers.fetch_add(1, std::memory_order_relaxed);
        if (p >= kLoudPeak) loud.fetch_add(1, std::memory_order_relaxed);
        int cur = peak_since_line.load(std::memory_order_relaxed);
        while (p > cur && !peak_since_line.compare_exchange_weak(cur, p, std::memory_order_relaxed)) {}
    }
    int take_peak() { return peak_since_line.exchange(0, std::memory_order_relaxed); }
};

}  // namespace nwii::nx::pcm

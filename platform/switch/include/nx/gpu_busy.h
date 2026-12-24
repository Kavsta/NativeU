#pragma once
// nxsync NWIIU_NX_GPU_BUSY=1 (default off, diag): GPU busy time from command-buffer timestamps (Fractal's
// method, cemudroid-learn item 11). Each submitted command buffer carries a top-of-pipe timestamp at its start
// and an end-of-pipe timestamp at its end (dkCmdBufReportCounter). Submits execute in order but may overlap
// (the next one's top-of-pipe can come before the previous one's end), so busy time is the length of the
// union of the [begin, end] intervals, fed in submit order. busy % = busy / wall of the bench window:
// ~100 % = GPU-bound, low = the frame is CPU-bound (render thread / guest). Pure logic: tests/nx_gpu_busy_test.cpp.
#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace nwii::nx::gpubusy {

inline bool enabled_from_env(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

// Union length of intervals given in submit order (begins non-decreasing up to GPU clock jitter).
class Merge {
public:
    // begin/end in ns. Ignores empty/inverted pairs (a report not written yet reads 0).
    void add(uint64_t begin, uint64_t end) {
        if (begin == 0 || end == 0 || end < begin) { ++bad_; return; }
        ++spans_;
        if (end <= cover_end_) return;  // fully inside what is already counted
        const uint64_t from = std::max(begin, cover_end_);
        busy_ns_ += end - from;
        cover_end_ = end;
        span_ns_ += end - begin;
    }
    uint64_t busy_ns() const { return busy_ns_; }
    uint64_t span_ns() const { return span_ns_; }  // sum of per-submit spans (overlap counted twice)
    uint64_t spans() const { return spans_; }
    uint64_t bad() const { return bad_; }

private:
    uint64_t cover_end_{0}, busy_ns_{0}, span_ns_{0}, spans_{0}, bad_{0};
};

// busy percentage of a window (0 when the window is empty); clamped to 100.
inline double busy_pct(uint64_t busy_ns, double wall_ms) {
    if (wall_ms <= 0.0) return 0.0;
    return std::min(100.0, static_cast<double>(busy_ns) / 1e6 / wall_ms * 100.0);
}

}  // namespace nwii::nx::gpubusy

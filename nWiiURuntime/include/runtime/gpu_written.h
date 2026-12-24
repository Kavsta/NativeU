#pragma once

// yoshiroll2 NWIIU_STREAM_OUT_LIVE (default off; yoshi row 1): guest ranges the GPU writes
// (stream-out buffers) are never copied by value when a draw is queued.
//
// The render thread (NWIIU_RENDER_THREAD_SNAP >= 1) and the async renderer copy a queued
// draw's inputs on the guest thread, at queue time. For CPU-written data that is the
// synchronous renderer's point of view. For stream-out output it is not: the stream-out
// draw that produces the bytes is itself still queued, so the copy holds the previous
// frame's output. A chain of stream-out passes (each reading the last pass's buffer) then
// lags one frame per hop; when the active pass of the chain moves, a frame mixes zeroed
// and current passes and the final buffer collapses (Yoshi's Woolly World paper roll: the
// whole sheet vanished for 1-2 frames every ~13 frames). Reads of these ranges must be
// live at execute time, after the producing draw ran on the render thread, in order.
//
// GpuWrittenRanges is the guest-thread registry: note() every stream-out target a queued
// draw writes, overlaps() before planning a copy. Ranges not written for `keep` swaps are
// dropped (buffers are re-noted every frame they are used). Pure logic, no SDL.

#include <algorithm>
#include <cstdint>
#include <vector>

namespace nwii::runtime::gpuwritten {

class GpuWrittenRanges {
public:
    struct Range {
        uint64_t begin{}, end{};  // [begin, end)
        uint64_t swap{};          // last swap it was written in
    };

    explicit GpuWrittenRanges(size_t max_ranges = 64, uint64_t keep = 600)
        : max_ranges_(max_ranges), keep_(keep) {}

    void note(uint32_t address, uint64_t bytes, uint64_t swap) {
        if (bytes == 0) return;
        const uint64_t b = address, e = uint64_t{address} + bytes;
        for (auto& r : ranges_) {
            if (r.begin == b && r.end == e) {
                r.swap = swap;
                return;
            }
        }
        age(swap);
        if (ranges_.size() >= max_ranges_) {
            // drop the stalest
            auto oldest = std::min_element(ranges_.begin(), ranges_.end(),
                                           [](const Range& x, const Range& y) { return x.swap < y.swap; });
            ranges_.erase(oldest);
        }
        ranges_.push_back({b, e, swap});
        ++noted_;
        rebound();
    }

    bool overlaps(uint32_t address, uint64_t bytes) const {
        if (ranges_.empty() || bytes == 0) return false;
        const uint64_t b = address, e = uint64_t{address} + bytes;
        if (e <= lo_ || b >= hi_) return false;
        for (const auto& r : ranges_)
            if (b < r.end && r.begin < e) return true;
        return false;
    }

    void age(uint64_t swap) {
        const size_t before = ranges_.size();
        ranges_.erase(std::remove_if(ranges_.begin(), ranges_.end(),
                                     [&](const Range& r) { return r.swap + keep_ < swap; }),
                      ranges_.end());
        if (ranges_.size() != before) rebound();
    }

    size_t size() const { return ranges_.size(); }
    uint64_t noted() const { return noted_; }

private:
    void rebound() {
        lo_ = ~uint64_t{0};
        hi_ = 0;
        for (const auto& r : ranges_) {
            lo_ = std::min(lo_, r.begin);
            hi_ = std::max(hi_, r.end);
        }
    }

    std::vector<Range> ranges_;
    size_t max_ranges_;
    uint64_t keep_;
    uint64_t lo_{~uint64_t{0}}, hi_{};
    uint64_t noted_{};
};

}  // namespace nwii::runtime::gpuwritten

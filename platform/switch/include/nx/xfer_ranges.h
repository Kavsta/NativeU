#pragma once
// nxxfer (2026-12-23): CPU-cached SDL transfer buffers for the Switch shim, pure (host-testable).
//  NWIIU_NX_XFER_CACHED=1: upload transfer buffers live in CpuCached memory (writes at cache speed, ~10x the uncached
//  memmove); every range a copy command reads is recorded here and cleaned to memory (dkMemBlockFlushCpuCache)
//  once before the submit that carries the copy. Ranges are by (block, absolute offset), not by transfer buffer, so a
//  buffer that cycled to new memory between the copy command and the submit is still flushed at the right address.
//  Ranges are widened to whole 64-byte cache lines (a flush of a line the CPU never wrote is harmless).
#include <algorithm>
#include <cstdint>
#include <vector>

namespace nwii::nx::xfer {

constexpr uint32_t kLine = 64;

struct Range {
    uintptr_t key;  // identifies the memory block (pointer value)
    uint32_t off;   // absolute byte offset in the block, line aligned
    uint32_t len;   // bytes, multiple of kLine
};

class RangeTracker {
public:
    // Record that [off, off+len) of block `key` (size `block_size`) was written by the CPU and is read by a copy.
    void add(uintptr_t key, uint64_t off, uint64_t len, uint32_t block_size) {
        if (len == 0 || off >= block_size) return;
        const uint64_t end = std::min<uint64_t>(off + len, block_size);
        const uint64_t a = off & ~uint64_t(kLine - 1);
        uint64_t b = (end + kLine - 1) & ~uint64_t(kLine - 1);
        if (b > block_size) b = block_size;  // blocks are page sized, so this only trims
        ranges_.push_back({key, uint32_t(a), uint32_t(b - a)});
        ++added_;
    }
    // Calls f(key, off, len) once per merged (overlapping or touching) range, then clears. Returns bytes flushed.
    template <class F>
    uint64_t flush(F&& f) {
        if (ranges_.empty()) return 0;
        std::sort(ranges_.begin(), ranges_.end(), [](const Range& x, const Range& y) {
            return x.key != y.key ? x.key < y.key : x.off < y.off;
        });
        uint64_t bytes = 0;
        Range cur = ranges_[0];
        for (size_t i = 1; i < ranges_.size(); ++i) {
            const Range& r = ranges_[i];
            if (r.key == cur.key && r.off <= cur.off + cur.len) {
                const uint32_t end = std::max(cur.off + cur.len, r.off + r.len);
                cur.len = end - cur.off;
            } else {
                f(cur.key, cur.off, cur.len);
                bytes += cur.len;
                ++flushes_;
                cur = r;
            }
        }
        f(cur.key, cur.off, cur.len);
        bytes += cur.len;
        ++flushes_;
        ranges_.clear();
        return bytes;
    }
    void clear() { ranges_.clear(); }
    size_t pending() const { return ranges_.size(); }
    uint64_t added() const { return added_; }
    uint64_t flushes() const { return flushes_; }

private:
    std::vector<Range> ranges_;
    uint64_t added_{0}, flushes_{0};
};

// MB/s of a copy of `bytes` taking `ns` nanoseconds (HW microbenchmark word NWIIU_NX_XFER_BENCH).
inline double mbps(uint64_t bytes, uint64_t ns) {
    return ns == 0 ? 0.0 : double(bytes) * 1000.0 / double(ns);
}

}  // namespace nwii::nx::xfer

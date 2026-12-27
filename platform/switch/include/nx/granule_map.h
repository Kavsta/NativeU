// nxm1: commit bookkeeping for the Horizon guest window. Platform-neutral (unit-tested on the Mac build).
// Horizon has no overcommit: a reserved virtual range must be backed explicitly (svcMapPhysicalMemory) before
// it is touched. The window is split into fixed granules (2 MiB, the kernel's large-page size); this map
// records which ones are committed and turns a byte range into the granule runs still to commit.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace nwii::nx {

struct GranuleRun {
    uint64_t first{};  // granule index
    uint64_t count{};
    bool operator==(const GranuleRun&) const = default;
};

class GranuleMap {
public:
    GranuleMap(uint64_t window_bytes, uint64_t granule_bytes)
        : granule_(granule_bytes),
          count_(granule_bytes == 0 ? 0 : (window_bytes + granule_bytes - 1) / granule_bytes),
          bits_(new std::atomic<uint8_t>[count_ == 0 ? 1 : count_]()) {}

    uint64_t granule_bytes() const { return granule_; }
    uint64_t granule_count() const { return count_; }
    uint64_t granule_of(uint64_t offset) const { return offset / granule_; }
    bool committed(uint64_t granule) const {
        return granule < count_ && bits_[granule].load(std::memory_order_acquire) != 0;
    }
    uint64_t committed_granules() const { return committed_.load(std::memory_order_relaxed); }
    uint64_t committed_bytes() const { return committed_granules() * granule_; }

    // Uncommitted runs that cover [offset, offset + size), clipped to the window. Does not change the map.
    std::vector<GranuleRun> missing(uint64_t offset, uint64_t size) const {
        std::vector<GranuleRun> runs;
        if (size == 0 || granule_ == 0 || offset >= count_ * granule_) return runs;
        const uint64_t end = offset + size < offset ? count_ * granule_ : offset + size;
        const uint64_t first = offset / granule_;
        const uint64_t last = std::min<uint64_t>((end - 1) / granule_, count_ - 1);
        for (uint64_t g = first; g <= last; ++g) {
            if (committed(g)) continue;
            if (!runs.empty() && runs.back().first + runs.back().count == g) {
                ++runs.back().count;
            } else {
                runs.push_back({g, 1});
            }
        }
        return runs;
    }

    // nxfaultheap: committed bytes of the granules that overlap [offset, offset + size) (whole granules).
    uint64_t committed_in(uint64_t offset, uint64_t size) const {
        if (size == 0 || granule_ == 0 || offset >= count_ * granule_) return 0;
        const uint64_t last = std::min<uint64_t>((offset + size - 1) / granule_, count_ - 1);
        uint64_t n = 0;
        for (uint64_t g = offset / granule_; g <= last; ++g) n += committed(g) ? 1 : 0;
        return n * granule_;
    }

    // Marks a run committed; returns how many granules were newly set (0 if another thread won).
    uint64_t mark(GranuleRun run) {
        uint64_t fresh = 0;
        for (uint64_t g = run.first; g < run.first + run.count && g < count_; ++g) {
            if (bits_[g].exchange(1, std::memory_order_acq_rel) == 0) ++fresh;
        }
        committed_.fetch_add(fresh, std::memory_order_relaxed);
        return fresh;
    }
    void clear(GranuleRun run) {
        uint64_t gone = 0;
        for (uint64_t g = run.first; g < run.first + run.count && g < count_; ++g) {
            if (bits_[g].exchange(0, std::memory_order_acq_rel) != 0) ++gone;
        }
        committed_.fetch_sub(gone, std::memory_order_relaxed);
    }

private:
    uint64_t granule_;
    uint64_t count_;
    std::unique_ptr<std::atomic<uint8_t>[]> bits_;
    std::atomic<uint64_t> committed_{0};
};

// Commits every missing granule of [offset, offset + size) through `commit(first_byte_offset, bytes)`;
// returns false at the first failed commit (the granules before it stay committed and marked).
template <typename CommitFn>
bool commit_range(GranuleMap& map, uint64_t offset, uint64_t size, CommitFn&& commit) {
    for (const GranuleRun& run : map.missing(offset, size)) {
        if (!commit(run.first * map.granule_bytes(), run.count * map.granule_bytes())) return false;
        map.mark(run);
    }
    return true;
}

}  // namespace nwii::nx

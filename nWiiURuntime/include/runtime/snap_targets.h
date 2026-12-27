// NWIIU_NX_SNAP_TARGETS=1|verify (default off; needs NWIIU_RENDER_THREAD_SNAP>=1). Guest thread.
//
// Every queued event carries the descriptors of the targets it may touch (8 colour buffers, depth, the two
// last-clear surfaces, the last scan copy: live_snap_descriptors), so a later read by the render thread sees
// the bytes of queue time. Copying them per command cost ~900 KB and ~5800 ranges a frame (Yoshi hub).
// Here they live in content-checked slots (rthread::DescCache) and a command carries a short list of
// references; while the addresses are the same and every slot still equals the live bytes, the previous
// command's list is used again.
//
// Correctness:
//  1. a command's list is checked when the command is queued: same (address, size) set as a fresh capture,
//     and memcmp(slot, live) for every entry (pin), or a fresh get() which checks the same;
//  2. a slot is written only when free, and free only after the last ticket that referenced it completed
//     (pin records the ticket like get()), so the render thread reads exactly the queue-time bytes;
//  3. anything not servable (no slot, unmapped) returns false and the caller copies as without the word.
// verify: after choosing the list, compare it with a fresh read of every target descriptor (`bad`).
#pragma once
#include "runtime/render_thread.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace nwii::runtime {
class SnapTargets {
public:
    static constexpr size_t kMax = 12;
    static constexpr uint32_t kSlots = 1024;
    struct Want {
        uint32_t address{}, size{};
    };
    // The deduplicated (address, size) set of one command, in capture order.
    struct Wants {
        std::array<Want, kMax> item{};
        uint32_t count{};
        void add(uint32_t address, uint32_t size) {
            if (address == 0 || size == 0) return;
            for (uint32_t i = 0; i < count; ++i)
                if (item[i].address == address && item[i].size >= size) return;
            if (count < kMax) item[count++] = {address, size};
        }
    };
    struct Stats {
        uint64_t reused{}, built{}, fallback{}, bytes{};  // bytes = descriptor bytes not copied
        uint64_t checked{}, bad{};                        // verify
    };

    // Negative controls of snap_targets_test only.
    static constexpr uint32_t kFaultNoCompare = 1, kFaultNoPin = 2;
    static uint32_t& fault_for_test() {
        static uint32_t fault = 0;
        return fault;
    }

    SnapTargets(uint8_t* storage, uint64_t base_offset, uint32_t slots = kSlots)
        : cache_(storage, base_offset, slots) {}

    // `live(address, size, scratch)` -> the live bytes (may copy into scratch), nullptr if unmapped.
    // true: out[0, count) holds the command's target ranges.
    template <class Live>
    bool capture(const Wants& wants, Live&& live, uint64_t ticket, uint64_t completed,
                 rthread::SnapRange* out, uint32_t& count) {
        count = 0;
        uint8_t scratch[rthread::DescCache::kStride];
        const uint32_t fault = fault_for_test();
        if (valid_ && wants.count == count_) {
            uint32_t i = 0;
            for (; i < count_; ++i) {
                const auto& w = wants.item[i];
                if (ranges_[i].address != w.address || ranges_[i].size != w.size) break;
                if (fault == kFaultNoCompare) continue;
                const uint8_t* p = live(w.address, w.size, scratch);
                if (p == nullptr || !cache_.pin(ranges_[i].offset, p, w.size, fault == kFaultNoPin ? 0 : ticket))
                    break;
            }
            if (i == count_) {
                ++stats_.reused;
                return emit(out, count);
            }
        }
        valid_ = false;
        count_ = 0;
        for (uint32_t i = 0; i < wants.count; ++i) {
            const auto& w = wants.item[i];
            const uint8_t* p = w.size <= rthread::DescCache::kStride ? live(w.address, w.size, scratch) : nullptr;
            const uint64_t offset =
                p == nullptr ? rthread::DescCache::kMiss : cache_.get(w.address, w.size, p, ticket, completed);
            if (offset == rthread::DescCache::kMiss) {
                ++stats_.fallback;
                return false;
            }
            ranges_[i] = {w.address, w.size, offset};
        }
        count_ = wants.count;
        valid_ = true;
        ++stats_.built;
        return emit(out, count);
    }

    // verify: `out` against a fresh read of every wanted descriptor.
    template <class Live>
    void verify(const Wants& wants, Live&& live, const rthread::SnapRange* out, uint32_t count) {
        uint8_t scratch[rthread::DescCache::kStride];
        ++stats_.checked;
        bool bad = count != wants.count;
        for (uint32_t i = 0; !bad && i < count; ++i) {
            const auto& w = wants.item[i];
            const uint8_t* p = live(w.address, w.size, scratch);
            bad = out[i].address != w.address || out[i].size != w.size || p == nullptr ||
                  std::memcmp(cache_.slot_bytes_at(out[i].offset), p, w.size) != 0;
        }
        stats_.bad += bad;
    }

    void end_frame() { cache_.end_frame(); }
    Stats take_stats() {
        const Stats s = stats_;
        stats_ = {};
        cache_.take_stats();
        return s;
    }

private:
    bool emit(rthread::SnapRange* out, uint32_t& count) {
        std::copy_n(ranges_.begin(), count_, out);
        count = count_;
        for (uint32_t i = 0; i < count_; ++i) stats_.bytes += ranges_[i].size;
        return true;
    }
    rthread::DescCache cache_;
    std::array<rthread::SnapRange, kMax> ranges_{};
    uint32_t count_{};
    bool valid_{};
    Stats stats_;
};
}

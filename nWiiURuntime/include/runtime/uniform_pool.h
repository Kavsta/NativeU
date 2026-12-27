#pragma once

// nxL1A (2026-12-23) NWIIU_NX_UNIFORM_INPLACE=1 (default off; needs
// NWIIU_UNIFORM_DIRECT=1 and the stream batch path NWIIU_GPU_BATCH=2).
// The renderer assembles each stage image straight into a pooled buffer that
// the batch then keeps as the staged copy: no second copy of the image into
// the batch word store (fable-L1 brief A step 3: ~3.9 ms/f of staging memmove
// at the hub on the console). A pooled image is stored whole, the sparse zero
// hole included (it is zero because assemble()/assemble_reuse() made it so),
// so a push reads head + tail straight out of it.
//
// Life of a buffer: scratch(stage) hands the renderer the buffer to build the
// next image of that stage into; adopt(stage, image) takes it into the batch
// when `image` is exactly that buffer (the draw was recorded); recycle() at
// batch flush turns the batch's buffers into the free list in adoption order,
// so draw k of the next batch reuses the buffer of draw k of this one (same
// layout in a repeated scene: assemble_reuse() then clears nothing). A buffer
// that was not adopted (draw skipped, dedupe hit, legacy path) stays the
// scratch. Each buffer carries its own ZeroTails (what its last image left
// zero), valid for any image built into it since.
//
// Budget: once the pool holds `budget_bytes` of capacity and the free list is
// empty, scratch() returns nullptr and the caller uses its own scratch (the
// staging-copy path) for the rest of the batch. Pure: no SDL, no renderer.

#include "runtime/uniform_direct.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

namespace nwii::runtime::unipool {

inline constexpr uint32_t kNone = UINT32_MAX;

struct Buf {
    std::vector<uint32_t> words;
    unidirect::ZeroTails zero;
    size_t counted = 0;  // capacity bytes already in Pool::bytes()
};

struct Stats {
    uint64_t adopted = 0;     // images kept without a staging copy
    uint64_t refused = 0;     // adopt() calls that were not the scratch (copy path)
    uint64_t over_budget = 0; // scratch() calls answered nullptr
};

class Pool {
public:
    explicit Pool(size_t budget_bytes = size_t{32} << 20) : budget_(budget_bytes) {}

    // Buffer to assemble the next image of `stage` (0 vertex, 1 fragment) into.
    Buf* scratch(int stage) {
        if (stage < 0 || stage > 1) return nullptr;
        if (cur_[stage] != nullptr) return cur_[stage].get();  // not adopted: reuse
        adopted_[stage] = nullptr;
        adopted_owner_[stage] = kNone;
        if (free_at_ < free_.size()) {
            cur_[stage] = std::move(free_[free_at_++]);
            return cur_[stage].get();
        }
        if (bytes_ >= budget_) {
            ++stats_.over_budget;
            return nullptr;
        }
        cur_[stage] = std::make_unique<Buf>();
        return cur_[stage].get();
    }

    // `image` staged for `stage`: the slot owner index when it is the whole of
    // that stage's scratch (now owned by the batch), else kNone (copy it).
    uint32_t adopt(int stage, std::span<const uint32_t> image) {
        if (stage < 0 || stage > 1) return kNone;
        if (adopted_[stage] != nullptr && is_whole(*adopted_[stage], image))
            return adopted_owner_[stage];  // the same image staged twice in one draw
        if (cur_[stage] == nullptr || !is_whole(*cur_[stage], image)) {
            ++stats_.refused;
            return kNone;
        }
        Buf& b = *cur_[stage];
        const size_t cap = b.words.capacity() * sizeof(uint32_t);
        bytes_ += cap - b.counted;  // capacity only grows (never shrink_to_fit)
        b.counted = cap;
        adopted_[stage] = cur_[stage].get();
        adopted_owner_[stage] = static_cast<uint32_t>(owned_.size());
        owned_.push_back(std::move(cur_[stage]));
        ++stats_.adopted;
        return adopted_owner_[stage];
    }

    const Buf& owned(uint32_t i) const { return *owned_[i]; }
    size_t owned_count() const { return owned_.size(); }

    // The batch was encoded: every owned image is dead. Owned buffers become
    // the free list in adoption order, unused free buffers after them.
    void recycle() {
        std::vector<std::unique_ptr<Buf>> next;
        next.reserve(owned_.size() + (free_.size() - free_at_));
        for (auto& b : owned_) next.push_back(std::move(b));
        for (size_t i = free_at_; i < free_.size(); ++i) next.push_back(std::move(free_[i]));
        owned_.clear();
        free_.swap(next);
        free_at_ = 0;
        for (int s = 0; s < 2; ++s) {
            adopted_[s] = nullptr;
            adopted_owner_[s] = kNone;
        }
    }

    size_t bytes() const { return bytes_; }
    size_t budget() const { return budget_; }
    Stats& stats() { return stats_; }

private:
    static bool is_whole(const Buf& b, std::span<const uint32_t> image) {
        return image.data() == b.words.data() && image.size() == b.words.size() && !image.empty();
    }

    size_t budget_;
    size_t bytes_ = 0;
    std::vector<std::unique_ptr<Buf>> owned_, free_;
    size_t free_at_ = 0;
    std::unique_ptr<Buf> cur_[2];
    Buf* adopted_[2] = {nullptr, nullptr};
    uint32_t adopted_owner_[2] = {kNone, kNone};
    Stats stats_;
};

// NWIIU_NX_UNIFORM_INPLACE=1 (default off); NWIIU_NX_UNIFORM_INPLACE_MB=<n> budget (default 32).
inline bool env_on() {
    const char* v = std::getenv("NWIIU_NX_UNIFORM_INPLACE");
    return v != nullptr && v[0] == '1' && v[1] == '\0';
}
inline size_t env_budget_bytes() {
    const char* v = std::getenv("NWIIU_NX_UNIFORM_INPLACE_MB");
    if (v == nullptr || *v == '\0') return size_t{32} << 20;
    const unsigned long mb = std::strtoul(v, nullptr, 10);
    return size_t{mb} << 20;
}

// Where a push reads a staged slot's tail: a staged compact copy stores the
// tail right after the head; a pooled whole image keeps the hole in between.
inline const uint32_t* tail_of(const uint32_t* base, uint32_t hole_at, uint32_t hole_words, bool whole) {
    return whole ? base + hole_at + hole_words : base + hole_at;
}

// Bytes of a staged slot: in the pool when it owns one, else in the batch word store.
// Slot = WiiUGpu::UniformSlot {first, bytes, hole_at, hole_words, owner}.
template <typename Slot>
const uint32_t* slot_data(const Pool* pool, const std::vector<Slot>& slots,
                          const std::vector<uint32_t>& store, uint32_t slot) {
    const auto& u = slots[slot];
    if (u.owner != kNone) return pool->owned(u.owner).words.data();
    return store.data() + u.first;
}

// WiiUGpu::stage_uniform_direct (stream path): one stage image into the batch.
//  - sparse (hole given and inside the image): pooled whole when it is the
//    stage's scratch, else stored compact (head + tail); never a dedupe candidate;
//  - !direct: stored whole;
//  - direct: byte-equal to the stage's previous slot = that slot (StageDedupe),
//    else pooled whole or stored whole.
// With pool == nullptr this is exactly the pre-nxL1A staging.
template <typename Slot>
uint32_t stage_image(Pool* pool, int stage, std::span<const uint32_t> words, unidirect::Hole hole,
                     bool sparse_on, bool direct, unidirect::StageDedupe& d, std::vector<Slot>& slots,
                     std::vector<uint32_t>& store, uint64_t& sparse_saved_bytes) {
    const auto adopt = [&]() { return pool != nullptr && stage >= 0 ? pool->adopt(stage, words) : kNone; };
    const auto store_whole = [&]() {
        const uint32_t first = static_cast<uint32_t>(store.size());
        store.insert(store.end(), words.begin(), words.end());
        slots.push_back(Slot{first, static_cast<uint32_t>(words.size_bytes())});
        return static_cast<uint32_t>(slots.size() - 1);
    };
    const uint32_t bytes = static_cast<uint32_t>(words.size_bytes());
    if (sparse_on && hole.words != 0 && size_t{hole.at} + hole.words <= words.size()) {
        d.reset();
        sparse_saved_bytes += uint64_t{hole.words} * 4;
        if (const uint32_t own = adopt(); own != kNone) {
            slots.push_back(Slot{0, bytes, hole.at, hole.words, own});
        } else {
            const uint32_t first = static_cast<uint32_t>(store.size());
            unidirect::append_compact(store, words, hole);
            slots.push_back(Slot{first, bytes, hole.at, hole.words});
        }
        return static_cast<uint32_t>(slots.size() - 1);
    }
    if (!direct) return store_whole();
    if (d.last >= 0 && static_cast<size_t>(d.last) < slots.size()) {
        const auto& s = slots[static_cast<size_t>(d.last)];
        if (s.hole_words == 0 && s.bytes == bytes &&
            (words.empty() ||
             std::memcmp(slot_data(pool, slots, store, static_cast<uint32_t>(d.last)), words.data(), bytes) == 0)) {
            ++d.hits;
            return static_cast<uint32_t>(d.last);
        }
    }
    uint32_t slot;
    if (const uint32_t own = adopt(); own != kNone) {
        slots.push_back(Slot{0, bytes, 0, 0, own});
        slot = static_cast<uint32_t>(slots.size() - 1);
    } else {
        slot = store_whole();
    }
    d.last = slot;
    return slot;
}

}  // namespace nwii::runtime::unipool

#pragma once

// nucp S1 (2026-12-21) NWIIU_PREP_INDEX_MEMO=1|verify (default off).
// The PREP-DRAW key hashes a draw's index bytes on every draw (hit or not).
// The memo keeps that 128-bit digest per (address, byte size) for the rest of
// the swap; it is dropped at every swap and whenever an attribute-buffer
// invalidate (GX2Invalidate mode bit 0x1) overlaps it, or an unbounded one
// arrives. `verify` hashes every draw, compares with the memo and counts
// mismatches (a mismatch means the game rewrote indices without an event
// inside one frame; the word must then stay off for that title).

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <unordered_map>

namespace nwii::runtime::prepdraw {

enum class MemoMode : uint8_t { Off, On, Verify };

inline MemoMode parse_memo_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return MemoMode::Off;
    if (std::strcmp(v, "verify") == 0) return MemoMode::Verify;
    return v[0] == '1' ? MemoMode::On : MemoMode::Off;
}

struct IndexDigest {
    uint64_t low{}, high{};
    bool operator==(const IndexDigest&) const = default;
};

class IndexMemo {
public:
    struct Stats {
        uint64_t hits{}, misses{}, drops{}, verified{}, mismatched{};
    };

    // New swap: everything recorded so far is dropped.
    void swap(uint64_t swap_count) {
        if (swap_count != swap_) {
            swap_ = swap_count;
            clear();
        }
    }
    const IndexDigest* find(uint32_t address, uint64_t size) {
        const auto it = map_.find(key(address, size));
        if (it == map_.end()) {
            ++stats_.misses;
            return nullptr;
        }
        ++stats_.hits;
        return &it->second;
    }
    void put(uint32_t address, uint64_t size, IndexDigest d) {
        if (map_.size() >= kMaxEntries) clear();
        map_[key(address, size)] = d;
        lo_ = std::min<uint64_t>(lo_, address);
        hi_ = std::max<uint64_t>(hi_, uint64_t{address} + size);
    }
    // [begin, end) was invalidated: drop the memo when it overlaps what we hold.
    void invalidate_range(uint32_t begin, uint32_t end) {
        if (map_.empty() || end <= lo_ || begin >= hi_) return;
        for (auto it = map_.begin(); it != map_.end();) {
            const uint32_t a = static_cast<uint32_t>(it->first >> 32);
            const uint64_t e = uint64_t{a} + static_cast<uint32_t>(it->first);
            if (begin < e && end > a) {
                it = map_.erase(it);
                ++stats_.drops;
            } else {
                ++it;
            }
        }
    }
    void invalidate_all() {
        stats_.drops += map_.size();
        clear();
    }
    void note_verify(bool same) {
        ++stats_.verified;
        stats_.mismatched += same ? 0 : 1;
    }
    size_t size() const { return map_.size(); }
    Stats& stats() { return stats_; }

private:
    static constexpr size_t kMaxEntries = 8192;
    static uint64_t key(uint32_t address, uint64_t size) {
        return (uint64_t{address} << 32) | static_cast<uint32_t>(size);
    }
    void clear() {
        map_.clear();
        lo_ = UINT64_MAX;
        hi_ = 0;
    }
    std::unordered_map<uint64_t, IndexDigest> map_;
    uint64_t swap_ = UINT64_MAX;
    uint64_t lo_ = UINT64_MAX, hi_ = 0;
    Stats stats_;
};

}  // namespace nwii::runtime::prepdraw

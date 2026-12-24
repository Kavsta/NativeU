#pragma once

// nxmalloc (NWIIU_NX_MALLOC=1): open-addressing hash map / set that keep their capacity across clear().
// std::unordered_set / std::map free every node on clear() and allocate one per insert; on the Switch each of
// those is a trip through newlib's global malloc lock. clear() here is O(1) (generation stamp); memory grows
// only when the live count passes half the capacity, so a per-batch / per-swap table stops allocating after
// the first few frames. Not thread-safe (same contract as the std containers it replaces).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace nwii::runtime::flat {

inline uint64_t mix64(uint64_t x) {  // splitmix64 finaliser: pointers / addresses are aligned, spread the low bits
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

struct Hash {
    template <class T>
    uint64_t operator()(T* p) const { return mix64(reinterpret_cast<uintptr_t>(p)); }
    uint64_t operator()(uint64_t v) const { return mix64(v); }
    uint64_t operator()(const std::pair<uint64_t, uint64_t>& v) const {
        return mix64(v.first ^ mix64(v.second + 0x9e3779b97f4a7c15ull));
    }
};

template <class K, class V, class H = Hash>
class FlatMap {
public:
    // nullptr when absent.
    V* find(const K& k) {
        if (size_ == 0) return nullptr;
        for (size_t i = slot0(k);; i = (i + 1) & mask_) {
            if (stamp_[i] != gen_) return nullptr;
            if (keys_[i] == k) return &vals_[i];
        }
    }
    const V* find(const K& k) const { return const_cast<FlatMap*>(this)->find(k); }
    bool contains(const K& k) const { return find(k) != nullptr; }

    // map[k] = v. Returns true when k was new.
    bool insert_or_assign(const K& k, const V& v) {
        if ((size_ + 1) * 2 > stamp_.size()) grow();
        for (size_t i = slot0(k);; i = (i + 1) & mask_) {
            if (stamp_[i] != gen_) {
                stamp_[i] = gen_;
                keys_[i] = k;
                vals_[i] = v;
                ++size_;
                return true;
            }
            if (keys_[i] == k) {
                vals_[i] = v;
                return false;
            }
        }
    }

    void clear() {
        if (size_ == 0) return;
        size_ = 0;
        if (++gen_ == 0) {  // 2^32 clears: restamp once
            std::fill(stamp_.begin(), stamp_.end(), 0u);
            gen_ = 1;
        }
    }
    size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    size_t capacity() const { return stamp_.size(); }

private:
    size_t slot0(const K& k) const { return static_cast<size_t>(H{}(k)) & mask_; }
    void grow() {
        const size_t cap = stamp_.empty() ? 16 : stamp_.size() * 2;
        std::vector<uint32_t> os(cap, 0u);
        std::vector<K> ok(cap);
        std::vector<V> ov(cap);
        os.swap(stamp_);
        ok.swap(keys_);
        ov.swap(vals_);
        const uint32_t old_gen = gen_;
        mask_ = cap - 1;
        gen_ = 1;
        size_ = 0;
        for (size_t i = 0; i < os.size(); ++i)
            if (os[i] == old_gen) insert_or_assign(ok[i], ov[i]);
    }

    std::vector<uint32_t> stamp_;
    std::vector<K> keys_;
    std::vector<V> vals_;
    uint32_t gen_{1};
    size_t size_{};
    size_t mask_{};
};

template <class K, class H = Hash>
class FlatSet {
public:
    bool insert(const K& k) { return m_.insert_or_assign(k, 1); }
    size_t count(const K& k) const { return m_.contains(k) ? 1 : 0; }
    void clear() { m_.clear(); }
    size_t size() const { return m_.size(); }
    bool empty() const { return m_.empty(); }
    size_t capacity() const { return m_.capacity(); }

private:
    FlatMap<K, uint8_t, H> m_;
};

}  // namespace nwii::runtime::flat

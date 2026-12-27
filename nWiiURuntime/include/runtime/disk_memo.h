#pragma once

// nxshcache (2026-12-24): in-memory memo in front of the shader disk cache, for the render thread.
//
// Why: the renderer's translation map is keyed by descriptor ADDRESS triple (vs, ps, fs) + content. A title that
// places the same shader programs at new descriptor addresses (per-instance copies, objects spawned in a level)
// misses that map for every new address, and the async disk-hit path (NWIIU_SHADER_ASYNC_DISK_HIT) then read the
// translation back from the disk cache (file read + zstd + checksum + deserialise + allocations) on the render
// thread for every such miss: Yoshi on Switch hardware (hw51), steady level, ~12-14 ms per frame. The disk entry is
// keyed by the 128-bit content key of the translator input, so identical input = identical bytes: this memo keeps
// what was loaded (or translated and adopted) under that same key and answers repeated lookups from memory, and it
// remembers keys the disk does not have (negative entries) so a repeated miss does not probe the disk again.
//
// Pure cache: a hit returns the very object the first load produced (shared, immutable), so the draws are the same
// as with the memo off. Word NWIIU_SHADER_DISK_MEMO (default ON; =0 opts out). Single-threaded (render thread).
// Bounded: at `cap` positive entries new loads are returned without being stored; negative entries are dropped as a
// whole at `neg_cap` and by forget_negatives() (the renderer calls it every report period, in case a worker stored
// the entry meanwhile).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace nwii::runtime::diskmemo {

struct Key {
    uint64_t lo{}, hi{};
    bool operator==(const Key&) const = default;
    bool empty() const { return lo == 0 && hi == 0; }
};
struct KeyHash {
    size_t operator()(const Key& k) const noexcept {
        return static_cast<size_t>(k.lo ^ (k.hi * 0x9E3779B97F4A7C15ull));
    }
};

// NWIIU_SHADER_DISK_MEMO: unset / empty = on (pure cache fix), leading '0' = off.
inline bool enabled_from(const char* v) { return v == nullptr || v[0] == '\0' || v[0] != '0'; }

struct Stats {
    uint64_t lookups = 0;   // get_or_load calls
    uint64_t hits = 0;      // answered from a positive entry
    uint64_t neg_hits = 0;  // answered "not on disk" from a negative entry (no disk probe)
    uint64_t loads = 0;     // loader calls (disk probes)
    uint64_t loaded = 0;    // loader returned a value
    uint64_t stored = 0;    // positive entries added (load or remember)
    uint64_t full = 0;      // values not stored because the memo was at cap
};

template <class T>
class Memo {
public:
    using Value = std::shared_ptr<const T>;
    explicit Memo(size_t cap = 8192, size_t neg_cap = 4096) : cap_(cap), neg_cap_(neg_cap) {}

    // Positive entry -> it. Negative entry -> nullptr without calling `load`. Else `load(key)` (returns Value,
    // nullptr = not on disk / damaged): a value is stored (below cap) and returned; nullptr is remembered.
    template <class Load>
    Value get_or_load(const Key& key, Load&& load) {
        ++stats_.lookups;
        if (const auto it = map_.find(key); it != map_.end()) {
            ++stats_.hits;
            return it->second;
        }
        if (neg_.count(key) != 0) {
            ++stats_.neg_hits;
            return nullptr;
        }
        ++stats_.loads;
        Value v = load(key);
        if (v != nullptr) {
            ++stats_.loaded;
            put(key, v);
        } else {
            if (neg_.size() >= neg_cap_) neg_.clear();
            neg_.insert(key);
        }
        return v;
    }
    // A value obtained another way (async translate adopted, sync translate) under its disk key.
    void remember(const Key& key, const Value& v) {
        if (key.empty() || v == nullptr) return;
        neg_.erase(key);
        if (map_.count(key) == 0) put(key, v);
    }
    Value find(const Key& key) const {
        const auto it = map_.find(key);
        return it == map_.end() ? nullptr : it->second;
    }
    void forget_negatives() { neg_.clear(); }
    size_t size() const { return map_.size(); }
    size_t negatives() const { return neg_.size(); }
    const Stats& stats() const { return stats_; }

private:
    void put(const Key& key, const Value& v) {
        if (map_.size() >= cap_) {
            ++stats_.full;
            return;
        }
        map_.emplace(key, v);
        ++stats_.stored;
    }
    size_t cap_, neg_cap_;
    std::unordered_map<Key, Value, KeyHash> map_;
    std::unordered_set<Key, KeyHash> neg_;
    Stats stats_;
};

// Per-period census of disk-cache reads on one thread (the counter line "shdisk:"). `top` = the most repeated keys
// in the period (a key loaded more than once = a memo miss that should not happen).
class Census {
public:
    void note_load(const Key& k) {
        if (counts_.size() < 4096 || counts_.count(k) != 0) ++counts_[k];
    }
    // Up to n (key, count) pairs, highest count first.
    template <class Out>
    void top(size_t n, Out&& out) const {
        std::pair<Key, uint64_t> best[8]{};
        n = n > 8 ? 8 : n;
        for (const auto& [k, c] : counts_) {
            for (size_t i = 0; i < n; ++i) {
                if (c > best[i].second) {
                    for (size_t j = n - 1; j > i; --j) best[j] = best[j - 1];
                    best[i] = {k, c};
                    break;
                }
            }
        }
        for (size_t i = 0; i < n && best[i].second != 0; ++i) out(best[i].first, best[i].second);
    }
    uint64_t repeated() const {  // loads of keys already loaded earlier in the period
        uint64_t r = 0;
        for (const auto& kv : counts_) r += kv.second - 1;
        return r;
    }
    void reset() { counts_.clear(); }

private:
    std::unordered_map<Key, uint64_t, KeyHash> counts_;
};

}  // namespace nwii::runtime::diskmemo

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace nativeu::replay {

// Cache immutable copies of checked source ranges. The caller supplies the
// permission/watch check, the byte comparison, and the copy operation because
// each memory system has different mapping and invalidation rules. Keep those
// callbacks synchronized with mapping changes for the whole capture call.
class SnapshotCache {
public:
    using Bytes = std::vector<std::uint8_t>;
    using Snapshot = std::shared_ptr<const Bytes>;

    struct Key {
        std::uint64_t address{};
        std::size_t size{};
        friend bool operator==(const Key&, const Key&) = default;
    };

    struct Counts {
        std::size_t live_bytes{};
        std::uint64_t hit_bytes{};
        std::uint64_t filled_bytes{};
        std::uint64_t changed_bytes{};
        std::uint64_t bypassed_bytes{};
    };

    explicit SnapshotCache(std::size_t sets, std::size_t byte_limit)
        : sets_(sets), byte_limit_(byte_limit) {
        if (!sets || !byte_limit) throw std::invalid_argument("empty snapshot cache");
    }

    SnapshotCache(const SnapshotCache&) = delete;
    SnapshotCache& operator=(const SnapshotCache&) = delete;

    // Return true for a verified hit or a newly captured snapshot. A stale hit
    // is retired and returns false so the caller can use its scalar path. New
    // entries are published only after a complete successful copy. Copy runs
    // synchronously, writes the requested bytes, and must not retain a mutable
    // pointer or reference to its destination after returning.
    template<class RangeIsSafe, class IsUnchanged, class Copy>
    bool capture(Key key, Snapshot& result, RangeIsSafe&& range_is_safe,
                 IsUnchanged&& is_unchanged, Copy&& copy) {
        result.reset();
        if (!key.size || key.size > byte_limit_) {
            counts_.bypassed_bytes += key.size;
            return false;
        }

        auto& set = sets_[index(key)];
        for (auto& entry : set) {
            if (!entry.bytes || !(entry.key == key)) continue;
            if (range_is_safe() && is_unchanged(*entry.bytes)) {
                counts_.hit_bytes += key.size;
                result = entry.bytes;
                return true;
            }
            counts_.live_bytes -= entry.bytes->size();
            counts_.changed_bytes += key.size;
            entry = {};
            return false;
        }

        Entry* free = nullptr;
        for (auto& entry : set) {
            if (!entry.bytes) { free = &entry; break; }
        }
        if (!free || key.size > byte_limit_ - counts_.live_bytes || !range_is_safe()) {
            counts_.bypassed_bytes += key.size;
            return false;
        }

        auto mutable_bytes = std::make_shared<Bytes>(key.size);
        if (!copy(*mutable_bytes) || mutable_bytes->size() != key.size) {
            counts_.bypassed_bytes += key.size;
            return false;
        }
        Snapshot immutable = std::move(mutable_bytes);
        free->key = key;
        free->bytes = immutable;
        counts_.live_bytes += key.size;
        counts_.filled_bytes += key.size;
        result = std::move(immutable);
        return true;
    }

    Counts counts() const { return counts_; }

    void clear() {
        for (auto& set : sets_) for (auto& entry : set) entry = {};
        counts_ = {};
    }

private:
    struct Entry {
        Key key{};
        Snapshot bytes;
    };
    using Set = std::array<Entry, 2>;

    std::size_t index(Key key) const {
        std::uint64_t x = key.address ^ (key.address >> 23) ^
                          (std::uint64_t(key.size) * 0x9e3779b97f4a7c15ULL);
        x ^= x >> 30;
        x *= 0xbf58476d1ce4e5b9ULL;
        x ^= x >> 27;
        return static_cast<std::size_t>(x % sets_.size());
    }

    std::vector<Set> sets_;
    std::size_t byte_limit_;
    Counts counts_{};
};

} // namespace nativeu::replay

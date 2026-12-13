#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <list>
#include <map>
#include <memory>
#include <span>
#include <tuple>
#include <vector>

namespace nwii::runtime {

inline bool mp10_fast_indices() {
    static const auto enabled = [] {
        const char* value = std::getenv("NWIIU_MP10_INDICES");
        return !value || *value != '0';
    }();
    return enabled;
}

using Mp10IndexOwner = std::shared_ptr<const std::vector<uint32_t>>;

// One renderer owns the cache. A view is valid until the next draw. Re-read
// every byte even for two draws in the same swap using the same guest address.
class Mp10IndexCache {
    using Key = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>;
    struct Entry {
        std::vector<uint8_t> raw;
        Mp10IndexOwner indices;
        uint32_t minimum, maximum;
        std::list<Key>::iterator position;
    };
    std::map<Key, Entry> entries_;
    std::list<Key> recent_;
    size_t bytes_{};
public:
    template<class Decode>
    const std::vector<uint32_t>& get(uint32_t address, uint32_t type, uint32_t offset,
                                     uint32_t count, std::span<const uint8_t> bytes,
                                     uint32_t& maximum, Decode decode, Mp10IndexOwner* owner = nullptr,
                                     uint32_t* minimum = nullptr) {
        const Key key{address, type, offset, count};
        auto [it, inserted] = entries_.try_emplace(key);
        auto& entry = it->second;
        if (inserted) {
            entry.position = recent_.insert(recent_.end(), key);
            bytes_ += bytes.size() + size_t{count} * 4;
        } else {
            recent_.splice(recent_.end(), recent_, entry.position);
        }
        if (inserted || entry.raw.size() != bytes.size() ||
            std::memcmp(bytes.data(), entry.raw.data(), bytes.size()) != 0) {
            // Never mutate a vector retained by the GPU after a guest write.
            auto next = std::make_shared<std::vector<uint32_t>>(count);
            decode(*next);
            entry.indices = std::move(next);
            entry.raw.assign(bytes.begin(), bytes.end());
            const auto [lo, hi] = std::minmax_element(entry.indices->begin(), entry.indices->end());
            entry.minimum = count ? *lo : 0;
            entry.maximum = count ? *hi : 0;
        }
        maximum = entry.maximum;
        if (minimum) *minimum = entry.minimum;
        while (recent_.size() > 1 && (bytes_ > (8u << 20) || recent_.size() > 1024)) {
            const auto victim = entries_.find(recent_.front());
            bytes_ -= victim->second.raw.size() + victim->second.indices->size() * 4;
            entries_.erase(victim);
            recent_.pop_front();
        }
        if (owner) *owner = entry.indices;
        return *entry.indices;
    }
};
} // namespace nwii::runtime

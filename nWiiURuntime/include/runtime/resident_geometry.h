#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <list>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nwii::runtime {

// csperf NWIIU_RESIDENT_GEOMETRY=1: synchronous renderer keeps immutable decoded
// vertex vectors resident in GPU buffers (the "resident-geometry" capture
// experiment) without that experiment's stage-profile timing. Exactly "1".
inline bool resident_geometry_gate(const char* text) {
    return text != nullptr && text[0] == '1' && text[1] == '\0';
}

// A live capture control must be able to turn off a profile-enabled cache for
// an actual baseline comparison, including when its current text is invalid.
inline bool resident_geometry_enabled(bool env_enabled, bool control_present,
                                      bool experiment_resident) {
    return control_present ? experiment_resident : env_enabled;
}

// Keys are owned immutable decoded vectors, never live guest addresses. A
// changed vector gets a different resource. Pending commands retain EntryPtr
// until submission, so LRU eviction cannot destroy a buffer they still bind.
// nxrender R3: Elem = uint32_t keys resident index buffers by their PREP-DRAW index vector.
template<class Resource, class Elem = uint8_t>
class ResidentGeometryCache {
public:
    using Owner = std::shared_ptr<const std::vector<Elem>>;
    struct Entry { Owner owner; Resource resource; };
    using EntryPtr = std::shared_ptr<const Entry>;
    struct Stats {
        uint64_t requested{}, saved{}, hits{}, misses{}, bypasses{}, evictions{};
    } stats;

    explicit ResidentGeometryCache(size_t max_bytes = 64u << 20,
                                   size_t max_entries = 2048)
        : max_bytes_(max_bytes), max_entries_(max_entries) {}
    ResidentGeometryCache(const ResidentGeometryCache&) = delete;
    ResidentGeometryCache& operator=(const ResidentGeometryCache&) = delete;

    // create() returns an independently owned resource or an empty value. Its
    // upload must precede the first draw. Unadmitted data uses normal staging.
    template<class Create>
    EntryPtr get(const Owner& owner, Create&& create) {
        if (!owner || owner->empty()) return {};
        stats.requested += bytes_of(*owner);
        if (const auto found = index_.find(owner.get()); found != index_.end()) {
            auto entry = *found->second;
            lru_.splice(lru_.end(), lru_, found->second);
            ++stats.hits;
            stats.saved += bytes_of(*owner);
            return entry;
        }
        ++stats.misses;
        if (bytes_of(*owner) > max_bytes_ || max_entries_ == 0) {
            ++stats.bypasses;
            return {};
        }
        for (auto it = lru_.begin(); it != lru_.end() &&
             (bytes_ > max_bytes_ - bytes_of(*owner) || lru_.size() >= max_entries_);) {
            if (it->use_count() != 1) { ++it; continue; }
            bytes_ -= bytes_of(*(*it)->owner);
            index_.erase((*it)->owner.get());
            it = lru_.erase(it);
            ++stats.evictions;
        }
        if (bytes_ > max_bytes_ - bytes_of(*owner) || lru_.size() >= max_entries_) {
            ++stats.bypasses;
            return {};
        }
        auto resource = create();
        if (!resource) { ++stats.bypasses; return {}; }
        auto entry = std::make_shared<const Entry>(Entry{owner, std::move(resource)});
        lru_.push_back(entry);
        try {
            index_.emplace(owner.get(), std::prev(lru_.end()));
        } catch (...) {
            lru_.pop_back();
            throw;
        }
        bytes_ += bytes_of(*owner);
        return entry;
    }

    // nxrendergrow NWIIU_NX_RENDER_BOUND: entries nobody can reach any more.
    // get() finds an entry by its owner pointer, so once the cache holds the
    // only reference to the owner (its PREP-DRAW record / stream-cache entry
    // is gone) the entry can never hit again. An entry a pending command
    // still holds (EntryPtr use_count > 1) is kept. dry_run counts only.
    struct SweepResult { size_t entries{}, bytes{}; };
    SweepResult sweep_orphans(bool dry_run = false) {
        SweepResult r;
        for (auto it = lru_.begin(); it != lru_.end();) {
            if (it->use_count() == 1 && (*it)->owner.use_count() == 1) {
                const size_t n = bytes_of(*(*it)->owner);
                ++r.entries;
                r.bytes += n;
                if (!dry_run) {
                    bytes_ -= n;
                    index_.erase((*it)->owner.get());
                    it = lru_.erase(it);
                    continue;
                }
            }
            ++it;
        }
        return r;
    }

    void clear() { index_.clear(); lru_.clear(); bytes_ = 0; }
    static size_t bytes_of(const std::vector<Elem>& v) { return v.size() * sizeof(Elem); }
    size_t bytes() const { return bytes_; }
    size_t size() const { return lru_.size(); }

private:
    using List = std::list<EntryPtr>;
    size_t max_bytes_, max_entries_, bytes_{};
    List lru_;
    std::unordered_map<const std::vector<Elem>*, typename List::iterator> index_;
};

} // namespace nwii::runtime

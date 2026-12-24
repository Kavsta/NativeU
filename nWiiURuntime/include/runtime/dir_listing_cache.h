#pragma once
// nxboot3 (2026-12-23): per-directory listing cache for the read-only content tree.
// A missing path component makes the resolver look for a case-insensitive match. Without this cache every miss
// re-reads the whole directory (on the Switch SD each entry is a FAT readdir via fsp: run pxC2 counted 97k entry
// reads on the guest thread, ~19 s modelled). With it each content directory is listed once; later misses,
// including definitive "no such name" answers, are served from memory.
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nwii::runtime {

class DirListingCache {
public:
    // Lists the names in a directory; nullopt = not listable (missing / not a directory / error).
    using Lister = std::function<std::optional<std::vector<std::string>>(const std::string& dir)>;

    struct Stats {
        uint64_t listings{};   // directories actually read
        uint64_t hits{};       // lookups served from memory
        uint64_t negative{};   // lookups answered "no such name"
    };

    explicit DirListingCache(size_t max_dirs = 1024) : max_dirs_(max_dirs) {}

    static std::string lower(std::string_view s) {
        std::string out(s);
        for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    }

    // Actual on-disk name in `dir` that matches `name` ignoring ASCII case; nullopt if none (or dir unlistable).
    // An exact-case match wins over other case variants.
    std::optional<std::string> find_ci(const std::string& dir, std::string_view name, const Lister& list) {
        auto it = dirs_.find(dir);
        if (it == dirs_.end()) {
            if (dirs_.size() >= max_dirs_) dirs_.clear();
            Entry e;
            if (auto names = list(dir)) {
                e.listable = true;
                for (auto& n : *names) {
                    auto key = lower(n);
                    auto at = e.by_lower.find(key);
                    if (at == e.by_lower.end()) e.by_lower.emplace(std::move(key), n);
                    e.exact.emplace(n, true);
                }
            }
            ++stats_.listings;
            it = dirs_.emplace(dir, std::move(e)).first;
        } else {
            ++stats_.hits;
        }
        const Entry& e = it->second;
        if (e.listable) {
            if (e.exact.count(std::string(name))) return std::string(name);
            auto at = e.by_lower.find(lower(name));
            if (at != e.by_lower.end()) return at->second;
        }
        ++stats_.negative;
        return std::nullopt;
    }

    // True once `dir` was listed successfully (false: never asked, or not listable: the caller keeps its own error path).
    bool listable(const std::string& dir) const {
        const auto it = dirs_.find(dir);
        return it != dirs_.end() && it->second.listable;
    }

    void clear() { dirs_.clear(); }
    size_t size() const { return dirs_.size(); }
    const Stats& stats() const { return stats_; }

private:
    struct Entry {
        bool listable = false;
        std::unordered_map<std::string, std::string> by_lower;
        std::unordered_map<std::string, bool> exact;
    };
    size_t max_dirs_;
    std::unordered_map<std::string, Entry> dirs_;
    Stats stats_;
};

}  // namespace nwii::runtime

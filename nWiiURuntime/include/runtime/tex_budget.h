#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace nwii::runtime::texbudget {

// nxm4 NWIIU_TEX_BUDGET_MB=<n> (0/unset = off): byte budget for the renderer's decoded static textures. On the
// Switch a texture is process heap (deko3d memory blocks), and nothing ever dropped one until the guest
// overwrote its texels. Victims are the least recently used entries, never one used in the last `min_age` swaps.
inline uint64_t budget_bytes_from_env() {
    const char* v = std::getenv("NWIIU_TEX_BUDGET_MB");
    if (v == nullptr || v[0] == '\0') return 0;
    return static_cast<uint64_t>(std::strtoull(v, nullptr, 10)) << 20;
}

struct Entry {
    uint64_t used_swap{};
    uint64_t bytes{};
    uint64_t id{};  // caller's handle (index into its own table)
};

// Returns the ids to release so the remaining total is <= budget (or nothing evictable is left).
inline std::vector<uint64_t> pick_victims(std::vector<Entry> entries, uint64_t budget, uint64_t now,
                                          uint64_t min_age) {
    std::vector<uint64_t> out;
    uint64_t total = 0;
    for (const auto& e : entries) total += e.bytes;
    if (budget == 0 || total <= budget) return out;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.used_swap != b.used_swap ? a.used_swap < b.used_swap : a.id < b.id;
    });
    for (const auto& e : entries) {
        if (total <= budget) break;
        if (now < e.used_swap + min_age) break;  // sorted by age: the rest are younger
        out.push_back(e.id);
        total -= std::min(total, e.bytes);
    }
    return out;
}

}  // namespace nwii::runtime::texbudget

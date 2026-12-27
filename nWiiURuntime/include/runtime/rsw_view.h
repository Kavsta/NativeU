// nxrswview (fableshader2 brief 2): the GX2 component map of a GPU-backed pixel texture as an image-view swizzle, for
// packs built with `nx_dksh_build --rsw-fold` (latte_rsw() returns its texel). Word NWIIU_NX_RSW_VIEW=1|verify.
// A view swizzle also reaches textureGather / depth compare, which the uniform path never swizzled: they read
// component X, so they only differ when the map's X selector is not R (counted as rsw_xr).
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nwii::runtime::rsw {

inline constexpr uint32_t kIdentity = 0x00010203u;

// X in the top byte; 0-3 = R G B A, 4 = zero, 5 = one, anything else = zero (latte_rsw_sel).
inline std::array<uint8_t, 4> selectors(uint32_t map) {
    std::array<uint8_t, 4> out{};
    for (int i = 0; i < 4; ++i) {
        const uint32_t s = (map >> (24 - 8 * i)) & 0xFFu;
        out[i] = static_cast<uint8_t>(s <= 5 ? s : 4);
    }
    return out;
}

struct Choice {
    bool apply{};   // bind swizzled views and leave rsw[] identity
    bool count{};   // per-window counters
    bool verify{};
    const char* note{};  // one log line at start, or null
};

inline Choice decide(const char* word, bool pack_record) {
    const bool set = word != nullptr && word[0] != '\0';
    const bool off = set && std::strcmp(word, "0") == 0;
    const bool verify = set && std::strcmp(word, "verify") == 0;
    Choice c;
    c.count = set && !off;
    c.verify = verify && pack_record;
    c.apply = pack_record && !off;
    if (c.count && !pack_record)
        c.note = "word set but the pack has no meta/rsw_fold: uniform path kept, counters only";
    else if (pack_record && !set)
        c.note = "pack has meta/rsw_fold (no uniform path in its shaders): view swizzle on without the word";
    else if (pack_record && off)
        c.note = "pack has meta/rsw_fold but the word is 0: component maps are NOT applied";
    return c;
}

// Swizzled views of a texture, one per map. H = a texture handle.
template <class H>
class Views {
public:
    using List = std::vector<std::pair<uint32_t, H>>;
    // identity -> base; else the cached view or create(base, selectors). Null from create is returned and not kept.
    template <class Create>
    H get(H base, uint32_t map, Create&& create) {
        if (map == kIdentity) return base;
        const auto found = views_.find(base);
        if (found != views_.end())
            for (const auto& [m, view] : found->second)
                if (m == map) return view;
        H view = create(base, selectors(map));
        if (view) views_[base].emplace_back(map, view);
        return view;
    }
    const List* of(H base) const {
        if (views_.empty()) return nullptr;
        const auto found = views_.find(base);
        return found == views_.end() ? nullptr : &found->second;
    }
    template <class Destroy>
    void release(H base, Destroy&& destroy) {
        const auto found = views_.find(base);
        if (found == views_.end()) return;
        for (const auto& [m, view] : found->second) destroy(view);
        views_.erase(found);
    }

private:
    std::unordered_map<H, List> views_;
};

struct Stats {
    uint64_t binds{}, nonid{}, xr{}, bad{};
    void bind(uint32_t map) {
        ++binds;
        if (map == kIdentity) return;
        ++nonid;
        if ((map >> 24) != 0) ++xr;
    }
    std::string take_line(uint64_t swaps, uint32_t window) {
        char line[192];
        std::snprintf(line, sizeof line, "nxrsw: swaps=%llu binds_f=%.1f rsw_nonid=%llu rsw_xr=%llu rsw_bad=%llu",
                      static_cast<unsigned long long>(swaps), double(binds) / (window ? window : 1),
                      static_cast<unsigned long long>(nonid), static_cast<unsigned long long>(xr),
                      static_cast<unsigned long long>(bad));
        *this = {};
        return line;
    }
};

}  // namespace nwii::runtime::rsw

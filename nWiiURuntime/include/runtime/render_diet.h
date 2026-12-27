#pragma once
// nxrdiet NWIIU_NX_RENDER_DIET=<list> (default off): render-thread residue cuts that change no drawn byte. The list
// is comma separated, or "all" (= "1"):
//   hash   uniform "same bytes as last push" hash by XXH3 (NEON) instead of the four-lane 64-bit multiply hash
//   maps   last-hit hints in front of the texture / target / depth std::maps (hinted_map.h)
//   use    last-hit cache in front of the per-draw live-use lookup
//   flags  the latte feature flags read once per renderer instead of a call per texture unit
#include <cstring>

namespace nwii::runtime::renderdiet {

enum : unsigned { kHash = 1, kMaps = 2, kUse = 4, kFlags = 8, kAll = 15 };

inline unsigned parse(const char* v) {
    if (v == nullptr) return 0;
    unsigned bits = 0;
    while (*v != '\0') {
        const char* e = std::strchr(v, ',');
        const size_t n = e != nullptr ? size_t(e - v) : std::strlen(v);
        const auto is = [&](const char* w) { return std::strlen(w) == n && std::memcmp(v, w, n) == 0; };
        if (is("all") || is("1")) bits |= kAll;
        else if (is("hash")) bits |= kHash;
        else if (is("maps")) bits |= kMaps;
        else if (is("use")) bits |= kUse;
        else if (is("flags")) bits |= kFlags;
        v += n;
        if (*v == ',') ++v;
    }
    return bits;
}

}  // namespace nwii::runtime::renderdiet

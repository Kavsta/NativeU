// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-hitchfix-1231) The micro-tile detiling of surfaces.cpp's decode_level (round 45, WWHD_DK_FAST_DETILE), as
// header code the host test runs against the real address library (runtime/tools/detile_fast_test.cpp).
// In a tiled mode every element of an 8x8 micro tile sits at a fixed offset from the micro tile's first element (the
// micro tile is contiguous; its pipe, bank and macro tile are the same for all of it), so the address function runs
// once per micro tile instead of once per element. The 64 offsets come from the address function itself.
// Thick modes (micro tile 8x8x4: 1D / 2D / 2B / 3D / 3B thick, the volume textures) have one such pattern per slice of
// the 4-slice group, so their check covers every slice of the level, and a level of fewer than 4 slices does not
// settle the combination. Thick modes go through this path only with WWHD_DK_FAST_DETILE_THICK=1 (a built-in Yoshi default, kYoshiD1): before,
// a thick level always went element by element (W1-4's three 65-75 ms render-thread hitches, HW job 741).
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace detilefast {

inline bool word_on(const char* v) { return v && !strcmp(v, "1"); }

// hardware tile modes (Latte::E_HWTILEMODE)
inline bool thin_mode(uint32_t tm) {
    switch (tm) {
    case 2: case 4: case 5: case 6: case 8: case 9: case 10: case 12: case 14: return true;  // 1D/2D/2B/3D/3B thin
    default: return false;
    }
}
inline bool thick_mode(uint32_t tm) {
    switch (tm) {
    case 3: case 7: case 11: case 13: case 15: return true;  // 1D/2D/2B/3D/3B thick
    default: return false;
    }
}
inline bool fast_mode(uint32_t tm, bool thick) { return thin_mode(tm) || (thick && thick_mode(tm)); }

// slices with their own micro-tile pattern: a thick micro tile holds 4 slices (z % 4)
inline uint32_t pattern_slices(uint32_t tm) { return thick_mode(tm) ? 4 : 1; }
inline uint8_t full_mask(uint32_t tm) { return uint8_t((1u << pattern_slices(tm)) - 1); }

// per (tile mode, element size, depth layout): the slice patterns already checked element by element, or bad. Each
// pattern is checked once, on the first level that has a slice of it (review 12-31: not every slice of a big 3D level;
// and a thick level of 1-3 slices checks only its own patterns, once, instead of never settling)
struct Combo {
    uint8_t bad = 0, mask = 0;
};
inline bool settled(uint32_t tm, const Combo& c) { return c.bad || (c.mask & full_mask(tm)) == full_mask(tm); }
inline bool use_fast(uint32_t tm, bool thick, const Combo& c) { return !c.bad && fast_mode(tm, thick); }
// is slice z of a level checked element by element (its pattern not checked yet; thin: slice 0 only)
inline bool check_this_slice(uint32_t tm, const Combo& c, uint32_t z) {
    return z < pattern_slices(tm) && !((c.mask >> z) & 1);
}
inline void after_slice(Combo& c, uint32_t z, bool good) {
    if (!good) c.bad = 1;
    else c.mask |= uint8_t(1u << z);
}

// rel[i] = offset of element (i & 7, i >> 3) of the micro tile at (0, 0) from that micro tile's first element
template <class Ref>
inline void micro_rel(Ref&& ref, uint32_t rel[64]) {
    const uint32_t base0 = ref(0u, 0u);
    for (uint32_t i = 0; i < 64; i++) rel[i] = ref(i & 7, i >> 3) - base0;
}

// every element of a bw x bh slice against the address function
template <class Ref>
inline bool check_slice(Ref&& ref, const uint32_t rel[64], uint32_t bw, uint32_t bh) {
    for (uint32_t y = 0; y < bh; y++)
        for (uint32_t x = 0; x < bw; x++)
            if (ref(x, y) != ref(x & ~7u, y & ~7u) + rel[(y & 7) * 8 + (x & 7)]) return false;
    return true;
}

inline void copy_element(uint8_t* dst, const uint8_t* src, uint32_t bytes) {
    switch (bytes) {
    case 1: *dst = *src; break;
    case 2: memcpy(dst, src, 2); break;
    case 4: memcpy(dst, src, 4); break;
    case 8: memcpy(dst, src, 8); break;
    case 16: memcpy(dst, src, 16); break;
    default: memcpy(dst, src, bytes); break;
    }
}

// one slice, 8 rows at a time into band (8 rows of bw * bpb bytes), then emit(row y, its raw elements) per row
template <class Ref, class Emit>
inline void decode_slice(Ref&& ref, const uint32_t rel[64], const uint8_t* src, uint32_t bw, uint32_t bh, uint32_t bpb,
                         uint8_t* band, Emit&& emit) {
    const size_t rawRow = size_t(bw) * bpb;
    for (uint32_t ty = 0; ty < bh; ty += 8) {
        const uint32_t rows = std::min<uint32_t>(8, bh - ty);
        for (uint32_t tx = 0; tx < bw; tx += 8) {
            const uint32_t cols = std::min<uint32_t>(8, bw - tx);
            const uint8_t* tile = src + ref(tx, ty);
            for (uint32_t ry = 0; ry < rows; ry++) {
                uint8_t* o = band + ry * rawRow + size_t(tx) * bpb;
                const uint32_t* r = rel + ry * 8;
                for (uint32_t rx = 0; rx < cols; rx++) copy_element(o + rx * bpb, tile + r[rx], bpb);
            }
        }
        for (uint32_t ry = 0; ry < rows; ry++) emit(ty + ry, band + ry * rawRow);
    }
}

}  // namespace detilefast

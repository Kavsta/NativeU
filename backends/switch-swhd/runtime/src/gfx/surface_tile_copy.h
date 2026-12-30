// SPDX-License-Identifier: MPL-2.0
// (swhd-base yoshihub) MPL-2.0. GX2CopySurface on the CPU (a source the GPU did not write) by micro tile.
//
// The deko3d renderer copies a surface whose source no GPU image holds element by element, each element's tiled
// address computed twice (gfx/deko/surfaces.cpp copy_surface). A 1280x720 two-byte surface took ~107 ms on the
// Switch's render thread (Yoshi's world map with the map unlocked copies one every frame: 7 fps, HW 12-30).
//
// A thin tiled surface (1D, 2D, 2B, 3D, 3B tiled thin; not thick, not linear) stores each 8x8 block of elements of
// one slice in one run of 64 x element-size bytes. With elements of at most 4 bytes that run is at most 256 bytes,
// and it starts on a multiple of its size, so the pipe and bank bits (address bits 8 and up) never fall inside it.
// The order of the elements inside the run depends only on the element size and on depth vs colour. So when both
// sides have the same element size, the same depth/colour order and no multisampling, a whole micro tile is one
// memcpy from the source's run to the destination's run, whatever the two tile modes, pitches and swizzles. Elements
// in partial micro tiles at the right and bottom edges are copied one by one, as before.
//
// YEXP_CPU_COPY_TILES=1 turns it on (default off until a HW A/B; any other value is off). Tests:
// tools/swhdbase/test_tile_copy.sh (synthetic surfaces, against the element-by-element copy), mutants
// tools/swhdbase/mutate_tile_copy.py.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.h"

namespace gfx::tilecopy {

// the byte offset of element (x, y) of a slice in a level (the copy's element-by-element path uses the same)
inline uint32_t element_offset(const LatteAddrLib::AddrSurfaceInfo_OUT& info, Latte::E_HWTILEMODE tm, uint32_t x,
                               uint32_t y, uint32_t slice, uint32_t bpp, LatteAddrLib::CachedSurfaceAddrInfo* ci,
                               bool depth) {
    if (tm == Latte::E_HWTILEMODE::TM_LINEAR_GENERAL || tm == Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED)
        return LatteAddrLib::ComputeSurfaceAddrFromCoordLinear(x, y, slice, 0, bpp, info.pitch, info.height, info.depth);
    if (!Latte::TM_IsMacroTiled(tm))
        return LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, slice, bpp, info.pitch, info.height, tm, depth);
    return LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, ci);
}

// one side of a copy: its level's layout, the slice, the cached macro-tile setup (macro-tiled modes) and the
// multisample mode of the surface (GX2Surface aa)
struct Side {
    const LatteAddrLib::AddrSurfaceInfo_OUT* info;
    Latte::E_HWTILEMODE tm;
    uint32_t slice;
    LatteAddrLib::CachedSurfaceAddrInfo* ci;
    bool depth;
    uint32_t aa;
};

inline uint32_t offset(const Side& s, uint32_t x, uint32_t y, uint32_t bpp) {
    return element_offset(*s.info, s.tm, x, y, s.slice, bpp, s.ci, s.depth);
}

// tiled with micro tiles one slice thick
inline bool thin_tiled(Latte::E_HWTILEMODE tm) {
    switch (uint32_t(tm)) {
    case 2: case 4: case 5: case 6: case 8: case 9: case 10: case 12: case 14: return true;
    default: return false;
    }
}

// the micro-tile path applies to this pair (bytesPerElement: of one element; compressed formats are excluded by size)
inline bool eligible(uint32_t bytesPerElement, const Side& s, const Side& d) {
    const bool size = bytesPerElement == 1 || bytesPerElement == 2 || bytesPerElement == 4;
    return size && s.depth == d.depth && s.aa == 0 && d.aa == 0 && thin_tiled(s.tm) && thin_tiled(d.tm);
}

// copies w x h elements at (0, 0) of src's slice to (0, 0) of dst's slice (level base pointers); eligible() first, and
// the two levels must not overlap. Returns the micro tiles copied whole.
inline uint64_t copy(uint8_t* dst, const Side& d, const uint8_t* src, const Side& s, uint32_t w, uint32_t h,
                     uint32_t bytesPerElement) {
    const uint32_t bpp = bytesPerElement * 8, run = 64 * bytesPerElement;
    const uint32_t tw = w & ~7u, th = h & ~7u;
    uint64_t tiles = 0;
    for (uint32_t y = 0; y < th; y += 8)
        for (uint32_t x = 0; x < tw; x += 8) {
            memcpy(dst + offset(d, x, y, bpp), src + offset(s, x, y, bpp), run);
            tiles++;
        }
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = y < th ? tw : 0; x < w; x++)
            memcpy(dst + offset(d, x, y, bpp), src + offset(s, x, y, bpp), bytesPerElement);
    return tiles;
}

// YEXP_CPU_COPY_TILES: "1" on, anything else (or unset) off
inline bool word_parse(const char* v) { return v && v[0] == '1' && v[1] == '\0'; }
inline bool word_on() {
    static const bool on = word_parse(getenv("YEXP_CPU_COPY_TILES"));
    return on;
}

}  // namespace gfx::tilecopy

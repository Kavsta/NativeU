// nxpic: GOB block height (log2 GOBs) for a block-linear deko3d image, Switch SDL_GPU shim.
// deko3d picks the level-0 block height from 1.5 x the height in GOB rows (dk_image.cpp pickTileSize), which can
// be twice what the height needs: 6-8 rows of blocks get TWO GOBs. The Maxwell layout rule (applied per level,
// and by Ryujinx also at level 0: SizeCalculator / LayoutConverter "while (h <= (gobs/2)*8) gobs /= 2") then
// reads level 0 with ONE GOB while the copy engine wrote it with two: every second GOB column samples empty
// memory. BC textures hit this often (24-32 texel tall BC = 6-8 block rows): the menu panel edges in stripes and
// square teeth with NWIIU_TEX_BC_NATIVE=1. Picking a block height that the rule leaves unchanged makes writer and
// reader agree on any reader (console or emulator); it is never larger than deko3d's own pick.
// Pure logic, host-tested by tests/nx_tile_pick_test.cpp.
#pragma once

#include <cstdint>
#include <cstdlib>

namespace nwii::nx::tile {

// deko3d's default for `rows` rows of blocks (texel rows for plain formats, 4-texel block rows for BCn).
constexpr uint32_t deko_default_log2(uint32_t rows) {
    const uint32_t gobs = (rows + rows / 2 + 7) / 8;
    if (gobs >= 16) return 4;
    if (gobs >= 8) return 3;
    if (gobs >= 4) return 2;
    if (gobs >= 2) return 1;
    return 0;
}

// The Maxwell per-level rule: halve the block height while the level fits in half of it.
constexpr uint32_t clamp_log2(uint32_t rows, uint32_t log2) {
    while (log2 > 0 && rows <= (4u << log2)) --log2;  // (gobs / 2) * 8 rows = 4 << log2
    return log2;
}

// The block height to request (DkImageFlags_CustomTileSize, DkTileSize = log2 GOBs).
constexpr uint32_t pick_log2(uint32_t rows) { return clamp_log2(rows, deko_default_log2(rows)); }

// NWIIU_NX_TILE_CLAMP=0 keeps deko3d's own pick (A/B); anything else (default) uses pick_log2.
inline bool enabled_from_env(const char* v) { return v == nullptr || v[0] != '0'; }

}  // namespace nwii::nx::tile

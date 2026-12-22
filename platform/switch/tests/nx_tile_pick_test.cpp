// nxpic: GOB block height pick (nx/tile_pick.h) against the Maxwell/Ryujinx per-level rule, synthetic sizes.
// Also checks the failure mode on a synthetic block-linear layout: a BC image 8 block rows tall and 4 GOBs wide,
// written with deko3d's default (2 GOBs) and read with the rule's 1 GOB, sees empty GOBs in every second column.
#undef NDEBUG
#include "nx/tile_pick.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace nwii::nx::tile;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

// Ryujinx SizeCalculator / LayoutConverter: block height a reader uses at level 0.
static uint32_t reader_log2(uint32_t rows, uint32_t log2) {
    uint32_t gobs = 1u << log2;
    while (rows <= (gobs >> 1) * 8 && gobs != 1) gobs >>= 1;
    uint32_t l = 0;
    while ((1u << l) < gobs) ++l;
    return l;
}

// Byte offset of GOB (gx, gy) in a block-linear surface `width_gobs` wide with 2^log2 GOBs per block.
static uint32_t gob_offset(uint32_t gx, uint32_t gy, uint32_t width_gobs, uint32_t log2) {
    const uint32_t bh = 1u << log2;
    return ((gy / bh) * width_gobs * bh + gx * bh + gy % bh) * 512u;
}

int main() {
    // deko3d defaults (dk_image.cpp): 1.5 x rows in GOBs, floor to a power of two, max 16
    require(deko_default_log2(1) == 0 && deko_default_log2(5) == 0, "small -> 1 GOB");
    require(deko_default_log2(6) == 1 && deko_default_log2(8) == 1, "6-8 rows -> 2 GOBs (the bad case)");
    require(deko_default_log2(32) == 2 && deko_default_log2(4096) == 4, "large");

    // the pick is a fixed point of the reader rule, never above deko3d's pick, and only differs where they disagree
    uint32_t changed = 0;
    for (uint32_t rows = 1; rows <= 8192; ++rows) {
        const uint32_t d = deko_default_log2(rows), p = pick_log2(rows);
        require(reader_log2(rows, p) == p, "pick is stable under the reader rule");
        require(p <= d, "pick never exceeds deko3d's");
        if (p != d) {
            ++changed;
            require(reader_log2(rows, d) != d, "changed only where the default would be misread");
        } else {
            require(reader_log2(rows, d) == d, "kept defaults are read back as written");
        }
    }
    require(pick_log2(8) == 0 && pick_log2(6) == 0 && pick_log2(9) == 1 && pick_log2(17) == 2, "examples");
    require(changed == 3, "exactly rows 6, 7, 8 differ");

    // failure mode on a synthetic layout: 4 GOBs wide, 8 rows (one GOB row), written with 2 GOBs per block
    {
        const uint32_t width_gobs = 4, write = deko_default_log2(8), read = reader_log2(8, write);
        require(write == 1 && read == 0, "writer 2 GOBs, reader 1 GOB");
        std::vector<int> mem(width_gobs * 2 * 512 / 512, -1);  // GOB slots, -1 = never written
        for (uint32_t gx = 0; gx < width_gobs; ++gx) mem[gob_offset(gx, 0, width_gobs, write) / 512] = int(gx);
        uint32_t empty = 0, wrong = 0;
        for (uint32_t gx = 0; gx < width_gobs; ++gx) {
            const int got = mem[gob_offset(gx, 0, width_gobs, read) / 512];
            empty += got < 0;
            wrong += got >= 0 && got != int(gx);
        }
        require(empty == 2 && wrong == 1, "default: every second GOB column empty, others misplaced");
        // with the pick both sides use the same height
        const uint32_t p = pick_log2(8);
        std::vector<int> mem2(width_gobs, -1);
        for (uint32_t gx = 0; gx < width_gobs; ++gx) mem2[gob_offset(gx, 0, width_gobs, p) / 512] = int(gx);
        for (uint32_t gx = 0; gx < width_gobs; ++gx)
            require(mem2[gob_offset(gx, 0, width_gobs, reader_log2(8, p)) / 512] == int(gx), "pick: exact");
    }

    require(enabled_from_env(nullptr) && enabled_from_env("1") && !enabled_from_env("0"), "env");
    std::printf("nx_tile_pick_test: PASS (%u heights changed)\n", changed);
    return 0;
}

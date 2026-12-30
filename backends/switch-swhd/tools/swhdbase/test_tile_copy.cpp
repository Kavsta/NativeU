// SPDX-License-Identifier: MPL-2.0
// (swhd-base yoshihub) MPL-2.0. Host tests of runtime/src/gfx/surface_tile_copy.h (YEXP_CPU_COPY_TILES): the copy
// by micro tile leaves the destination byte for byte as the element-by-element copy of gfx/deko/surfaces.cpp does,
// for every thin tile mode pair, element sizes 1/2/4, colour and depth order, swizzles, whole and partial micro
// tiles, multisampled (aa 1-3) sides; the pairs it must refuse are refused; the word parses; the log's pair and
// per-second bookkeeping. Synthetic data only.
#include "gfx/surface_tile_copy.h"

#include <cstdio>
#include <random>
#include <vector>

namespace tc = gfx::tilecopy;

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

struct Surf {
    LatteAddrLib::AddrSurfaceInfo_OUT info{};
    LatteAddrLib::CachedSurfaceAddrInfo ci{};
    tc::Side side{};
    uint32_t swizzle = 0;
};

// as copy_surface sets up one side (level 0, slice 0)
static void make(Surf& s, uint32_t fmt, uint32_t w, uint32_t h, uint32_t tile, uint32_t swizzle, bool depth, uint32_t bpe,
                 uint32_t slice = 0, uint32_t aa = 0) {
    const uint32_t layers = slice ? 4 : 1;
    LatteAddrLib::GX2CalculateSurfaceInfo((Latte::E_GX2SURFFMT)fmt, w, h, layers,
                                          slice ? Latte::E_DIM::DIM_2D_ARRAY : Latte::E_DIM::DIM_2D,
                                          (Latte::E_GX2TILEMODE)tile, aa, 0, &s.info);
    const auto tm = (Latte::E_HWTILEMODE)s.info.hwTileMode;
    if (Latte::TM_IsMacroTiled(tm))
        LatteAddrLib::SetupCachedSurfaceAddrInfo(&s.ci, slice, 0, bpe * 8, s.info.pitch, s.info.height, s.info.depth, 1, tm,
                                                 depth, (swizzle >> 8) & 1, (swizzle >> 9) & 3);
    // (copy_surface: the layout for aa's samples, addressed as one sample: numSamples 1 above)
    s.side = {&s.info, tm, slice, &s.ci, depth, aa};
    s.swizzle = swizzle;
}

// an element's offset straight from Cemu's address functions; for macro-tiled modes the uncached one (independent of
// tc::element_offset's cached path), for micro-tiled and linear the same function element_offset calls
static uint32_t ref_offset(const Surf& s, uint32_t x, uint32_t y, uint32_t bpp) {
    const auto tm = s.side.tm;
    if (tm == Latte::E_HWTILEMODE::TM_LINEAR_GENERAL || tm == Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED)
        return LatteAddrLib::ComputeSurfaceAddrFromCoordLinear(x, y, s.side.slice, 0, bpp, s.info.pitch, s.info.height, s.info.depth);
    if (!Latte::TM_IsMacroTiled(tm))
        return LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, s.side.slice, bpp, s.info.pitch, s.info.height, tm, s.side.depth);
    return LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiled(x, y, s.side.slice, 0, bpp, s.info.pitch, s.info.height, 1, tm,
                                                               s.side.depth, (s.swizzle >> 8) & 1, (s.swizzle >> 9) & 3);
}

static uint32_t fmt_of(uint32_t bpe) { return bpe == 1 ? 0x01 : bpe == 2 ? 0x07 : 0x1A; }  // R8, RG8, RGBA8

// the element-by-element copy (surfaces.cpp's path), on Cemu's uncached address functions
static void reference(uint8_t* dst, const Surf& d, const uint8_t* src, const Surf& s, uint32_t w, uint32_t h, uint32_t bpe) {
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            memcpy(dst + ref_offset(d, x, y, bpe * 8), src + ref_offset(s, x, y, bpe * 8), bpe);
}

static std::mt19937 g_rng(12345);
static void fill(std::vector<uint8_t>& v) {
    for (auto& b : v) b = uint8_t(g_rng());
}

// one copy: w x h elements from a (sw x sh, tile st, swizzle sz) surface into a (dw x dh, dt, dz) one
static bool same_as_reference(uint32_t bpe, bool depth, uint32_t sw, uint32_t sh, uint32_t st, uint32_t sz, uint32_t dw,
                              uint32_t dh, uint32_t dt, uint32_t dz, uint32_t w, uint32_t h, uint64_t* tilesOut = nullptr,
                              uint32_t sslice = 0, uint32_t dslice = 0, uint32_t saa = 0, uint32_t daa = 0) {
    Surf s, d;
    make(s, fmt_of(bpe), sw, sh, st, sz, depth, bpe, sslice, saa);
    make(d, fmt_of(bpe), dw, dh, dt, dz, depth, bpe, dslice, daa);
    if (!tc::eligible(bpe, s.side, d.side)) {
        printf("  not eligible: bpe %u tiles %u -> %u (hw %u -> %u)\n", bpe, st, dt, uint32_t(s.side.tm), uint32_t(d.side.tm));
        return false;
    }
    std::vector<uint8_t> src(size_t(s.info.surfSize)), a(size_t(d.info.surfSize)), b;
    fill(src);
    fill(a);
    b = a;
    reference(a.data(), d, src.data(), s, w, h, bpe);
    const uint64_t tiles = tc::copy(b.data(), d.side, src.data(), s.side, w, h, bpe);
    if (tilesOut) *tilesOut = tiles;
    if (a != b) {
        size_t i = 0;
        while (a[i] == b[i]) i++;
        printf("  differs: bpe %u depth %d %ux%u t%u z%X aa%u -> %ux%u t%u z%X aa%u copy %ux%u: first byte %zu\n", bpe,
               int(depth), sw, sh, st, sz, saa, dw, dh, dt, dz, daa, w, h, i);
        return false;
    }
    return true;
}

int main() {
    const uint32_t thin[] = {2, 4, 5, 6, 8, 9, 10, 12, 14};
    const uint32_t swz[] = {0x000, 0x100, 0x500, 0x700, 0xD0300};
    // every thin pair, every element size, colour and depth order, at a size with edge tiles both ways
    int combos = 0;
    for (uint32_t bpe : {1u, 2u, 4u})
        for (bool depth : {false, true})
            for (uint32_t st : thin)
                for (uint32_t dt : thin) {
                    const uint32_t sz = swz[(st + dt) % 5], dz = swz[(st * 3 + dt + bpe) % 5];
                    CHECK(same_as_reference(bpe, depth, 100, 52, st, sz, 100, 52, dt, dz, 100, 52));
                    combos++;
                }
    CHECK(combos == 3 * 2 * 9 * 9);
    // multisampled sides (aa 1-3 = 2x/4x/8x) on either or both sides: every thin pair, every element size, colour and
    // depth order; the hardware tile mode the AA layout picks may differ from the requested one
    int aaCombos = 0;
    for (uint32_t saa = 0; saa <= 3; saa++)
        for (uint32_t daa = 0; daa <= 3; daa++) {
            if (!saa && !daa) continue;
            for (uint32_t bpe : {1u, 2u, 4u})
                for (bool depth : {false, true})
                    for (uint32_t st : thin)
                        for (uint32_t dt : thin) {
                            const uint32_t sz = swz[(st + dt + saa) % 5], dz = swz[(st * 3 + dt + bpe + daa) % 5];
                            CHECK(same_as_reference(bpe, depth, 100, 52, st, sz, 100, 52, dt, dz, 100, 52, nullptr, 0, 0, saa,
                                                    daa));
                            aaCombos++;
                        }
        }
    CHECK(aaCombos == 15 * 3 * 2 * 9 * 9);
    uint64_t aaTiles = 0;
    // the HW case of Yoshi's hub: 1280x720 RG8, 2D thin1, swizzle D0000, source 2x AA (aa 1/0), the whole level
    {
        Surf s;
        make(s, 0x07, 1280, 720, 4, 0xD0000, false, 2, 0, 1);
        CHECK(s.info.surfSize == 3686400);  // as the HW log's "size 3686400/1843200 aa 1/0"
        CHECK(uint32_t(s.side.tm) == 4);
    }
    CHECK(same_as_reference(2, false, 1280, 720, 4, 0xD0000, 1280, 720, 4, 0xD0000, 1280, 720, &aaTiles, 0, 0, 1, 0));
    CHECK(aaTiles == (1280 / 8) * (720 / 8));
    // the boot TV copy (RGBA8, aa 1/0), a part of an AA source, AA slices of an array
    CHECK(same_as_reference(4, false, 1280, 720, 4, 0xD0000, 1280, 720, 4, 0xD0000, 1280, 720, nullptr, 0, 0, 1, 0));
    CHECK(same_as_reference(2, false, 256, 256, 4, 0x100, 512, 300, 4, 0x600, 200, 130, nullptr, 0, 0, 2, 0));
    for (uint32_t a = 1; a <= 3; a++)
        CHECK(same_as_reference(2, false, 72, 40, 4, 0x300, 72, 40, 4, 0x500, 70, 37, nullptr, 2, 3, a, 3 - a));
    // random sizes, tile modes, swizzles, aa, element sizes, depth order and copy rectangles
    {
        std::mt19937 r(777);
        int bad = 0;
        for (int i = 0; i < 400; i++) {
            const uint32_t bpe = (uint32_t[]){1, 2, 4}[r() % 3];
            const bool depth = r() & 1;
            const uint32_t sw = 1 + r() % 300, sh = 1 + r() % 200, dw = 1 + r() % 300, dh = 1 + r() % 200;
            const uint32_t w = 1 + r() % std::min(sw, dw), h = 1 + r() % std::min(sh, dh);
            if (!same_as_reference(bpe, depth, sw, sh, thin[r() % 9], swz[r() % 5], dw, dh, thin[r() % 9], swz[r() % 5], w, h,
                                   nullptr, 0, 0, r() % 4, r() % 4))
                bad++;
        }
        CHECK(bad == 0);
    }
    // the HW case: 1280x720 RG8, 2D tiled thin1, swizzle D0000 both sides, the whole level: all whole micro tiles
    uint64_t tiles = 0;
    CHECK(same_as_reference(2, false, 1280, 720, 4, 0xD0000, 1280, 720, 4, 0xD0000, 1280, 720, &tiles));
    CHECK(tiles == (1280 / 8) * (720 / 8));
    // the boot copy (RGBA8 TV buffer) and a retile 2D -> 1D
    CHECK(same_as_reference(4, false, 1280, 720, 4, 0xD0000, 1280, 720, 4, 0xD0000, 1280, 720));
    CHECK(same_as_reference(4, false, 640, 360, 4, 0x300, 640, 360, 2, 0, 640, 360));
    // a part of the source into a larger destination (the rest of the destination untouched), different swizzles
    CHECK(same_as_reference(2, false, 256, 256, 4, 0x100, 512, 300, 4, 0x600, 200, 130, &tiles));
    CHECK(tiles == (200 / 8) * (128 / 8));
    // slices of 2D arrays (slice 2 -> slice 3, slice 1 -> a plain 2D surface), with edges
    for (uint32_t st : thin)
        CHECK(same_as_reference(2, false, 72, 40, st, 0x300, 72, 40, 4, 0x500, 70, 37, nullptr, 2, 3));
    CHECK(same_as_reference(4, true, 64, 64, 4, 0x700, 64, 64, 12, 0x100, 64, 64, nullptr, 1, 0));
    // tiny and edge-only copies
    CHECK(same_as_reference(1, false, 7, 5, 4, 0, 9, 9, 4, 0x100, 7, 5, &tiles));
    CHECK(tiles == 0);
    CHECK(same_as_reference(4, false, 8, 8, 2, 0, 8, 8, 4, 0x200, 8, 8, &tiles));
    CHECK(tiles == 1);
    CHECK(same_as_reference(2, true, 1, 1, 4, 0, 1, 1, 4, 0, 1, 1));
    CHECK(same_as_reference(2, false, 33, 17, 5, 0x500, 41, 23, 6, 0x100, 33, 17));

    // refused: thick, linear, multisampled, 8- and 16-byte elements, a 3-byte one, depth vs colour
    Surf a, b;
    make(a, 0x07, 64, 64, 4, 0, false, 2);
    make(b, 0x07, 64, 64, 4, 0, false, 2);
    CHECK(tc::eligible(2, a.side, b.side));
    CHECK(!tc::eligible(8, a.side, b.side));
    CHECK(!tc::eligible(16, a.side, b.side));
    CHECK(!tc::eligible(3, a.side, b.side));
    CHECK(!tc::eligible(0, a.side, b.side));
    for (uint32_t t : {0u, 1u, 3u, 7u, 11u, 13u, 15u}) {
        tc::Side x = b.side;
        x.tm = (Latte::E_HWTILEMODE)t;
        CHECK(!tc::eligible(2, a.side, x));
        CHECK(!tc::eligible(2, x, a.side));
    }
    for (uint32_t t : thin) {
        tc::Side x = b.side;
        x.tm = (Latte::E_HWTILEMODE)t;
        CHECK(tc::eligible(1, a.side, x) && tc::eligible(4, x, a.side));
    }
    tc::Side aa = b.side;
    for (uint32_t m = 1; m <= 3; m++) {
        aa.aa = m;
        CHECK(tc::eligible(2, a.side, aa));
        CHECK(tc::eligible(2, aa, a.side));
    }
    aa.aa = 4;  // not a GX2 AA mode: not proven
    CHECK(!tc::eligible(2, a.side, aa));
    CHECK(!tc::eligible(2, aa, a.side));
    tc::Side dep = b.side;
    dep.depth = true;
    CHECK(!tc::eligible(2, a.side, dep));
    CHECK(!tc::eligible(2, dep, a.side));

    // the word
    CHECK(tc::word_parse(nullptr));  // unset = on (the default)
    CHECK(tc::word_parse(""));
    CHECK(tc::word_parse("1"));
    CHECK(!tc::word_parse("0"));  // the opt-out
    CHECK(tc::word_parse("2"));
    CHECK(tc::word_parse("00"));
    CHECK(tc::word_parse("0 "));
    setenv("YEXP_CPU_COPY_TILES", "0", 1);
    CHECK(!tc::word_on());
    setenv("YEXP_CPU_COPY_TILES", "1", 1);
    CHECK(!tc::word_on());  // read once

    // the log: once per pair, a bounded pair list, the per-second sum
    {
        static tc::Log l;
        CHECK(l.first(0x2742B800, 0x277B0000));
        CHECK(!l.first(0x2742B800, 0x277B0000));
        CHECK(l.first(0x277B0000, 0x2742B800));  // the other direction is another pair
        CHECK(l.first(0x2742B800, 0x277C0000));
        CHECK(!l.first(0x277B0000, 0x2742B800));
        CHECK(!l.full);
        for (uint32_t i = 3; i < tc::Log::kPairs; i++) CHECK(l.first(i, 1));
        CHECK(!l.full);
        CHECK(!l.first(0x1000, 0x2000));  // full: not logged
        CHECK(l.full);
        CHECK(!l.first(0x2742B800, 0x277B0000));
        const uint64_t t0 = 5000000000ull;
        CHECK(!l.add(t0, 14400, 1.5));
        CHECK(!l.add(t0 + 500000000ull, 14400, 2.5));
        CHECK(!l.add(t0 + 999999999ull, 0, 0.5));
        CHECK(l.add(t0 + 1000000000ull, 14400, 1.0));
        CHECK(l.copies == 4 && l.tiles == 3 * 14400ull && l.ms == 5.5 && l.maxMs == 2.5 && l.windowNs == 1000000000ull);
        l.reset();
        CHECK(l.copies == 0 && l.tiles == 0 && l.ms == 0 && l.maxMs == 0);
        CHECK(!l.add(t0 + 3000000000ull, 7, 0.25));  // a new window starts at its first copy
        CHECK(l.copies == 1 && l.tiles == 7 && l.maxMs == 0.25);
        CHECK(!l.add(t0 + 3900000000ull, 7, 0.25));
        CHECK(l.add(t0 + 4000000000ull, 7, 0.25));
        CHECK(l.windowNs == 1000000000ull);
        l.reset();
        CHECK(!l.add(t0 + 9000000000ull, 1, 0.1));
        CHECK(l.add(t0 + 69000000000ull, 1, 0.1));  // copies a minute apart: one window, its real length
        CHECK(l.windowNs == 60000000000ull);
    }

    if (g_fail) {
        printf("test_tile_copy: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("test_tile_copy: all passed (%d tile mode pairs, %d with multisampled sides)\n", combos, aaCombos);
    return 0;
}

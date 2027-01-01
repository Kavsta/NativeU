// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Host unit test of gfx/deko/detile_fast.h (yoshi-hitchfix-1231): the mode tables and the check rule, then the micro-tile
// decode against element-by-element decoding through the real address library (vendored Cemu LatteAddrLib) for every
// thin and thick tile mode, element sizes 1-16 bytes, colour and depth layouts, 2D / 3D / array surfaces with sizes
// that are not multiples of 8, both swizzles. Synthetic random data only.
//   tools/swhdbase/test_detile_fast.sh   (builds with the address library sources and runs it)
#include "Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <set>
#include <vector>

#include "../src/gfx/deko/detile_fast.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

using namespace detilefast;

struct Surf {
    LatteAddrLib::AddrSurfaceInfo_OUT info{};
    Latte::E_HWTILEMODE tm;
    uint32_t bpb, bw, bh, slices;
    bool depth;
    uint32_t pipeSwizzle, bankSwizzle;
};

static uint32_t ref_addr(const Surf& s, LatteAddrLib::CachedSurfaceAddrInfo& ci, uint32_t x, uint32_t y, uint32_t z) {
    if (Latte::TM_IsMacroTiled(s.tm)) return LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, &ci);
    return LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, z, s.bpb * 8, s.info.pitch, s.info.height, s.tm, s.depth);
}
static void setup(const Surf& s, LatteAddrLib::CachedSurfaceAddrInfo& ci, uint32_t z) {
    if (Latte::TM_IsMacroTiled(s.tm))
        LatteAddrLib::SetupCachedSurfaceAddrInfo(&ci, z, 0, s.bpb * 8, s.info.pitch, s.info.height, s.slices, 1, s.tm,
                                                 s.depth, s.pipeSwizzle, s.bankSwizzle);
}

// element by element (decode_level's slow path)
static std::vector<uint8_t> slow(const Surf& s, const std::vector<uint8_t>& src) {
    std::vector<uint8_t> out(size_t(s.bw) * s.bh * s.slices * s.bpb);
    for (uint32_t z = 0; z < s.slices; z++) {
        LatteAddrLib::CachedSurfaceAddrInfo ci;
        setup(s, ci, z);
        for (uint32_t y = 0; y < s.bh; y++)
            for (uint32_t x = 0; x < s.bw; x++)
                memcpy(&out[((size_t(z) * s.bh + y) * s.bw + x) * s.bpb], &src[ref_addr(s, ci, x, y, z)], s.bpb);
    }
    return out;
}

// decode_level's fast path, as surfaces.cpp runs it, with the combination's state c. -> all checked slices ok
static bool fast(const Surf& s, const std::vector<uint8_t>& src, std::vector<uint8_t>& out, Combo& c, uint32_t& checked) {
    out.assign(size_t(s.bw) * s.bh * s.slices * s.bpb, 0xEE);
    std::vector<uint8_t> band(size_t(s.bw) * s.bpb * 8);
    checked = 0;
    if (!use_fast(uint32_t(s.tm), true, c)) return false;
    for (uint32_t z = 0; z < s.slices; z++) {
        LatteAddrLib::CachedSurfaceAddrInfo ci;
        setup(s, ci, z);
        auto ref = [&](uint32_t x, uint32_t y) { return ref_addr(s, ci, x, y, z); };
        uint32_t rel[64];
        micro_rel(ref, rel);
        if (check_this_slice(uint32_t(s.tm), c, z)) {
            checked++;
            const bool good = check_slice(ref, rel, s.bw, s.bh);
            after_slice(c, z, good);
            if (!good) return false;
        }
        decode_slice(ref, rel, src.data(), s.bw, s.bh, s.bpb, band.data(), [&](uint32_t y, const uint8_t* raw) {
            memcpy(&out[(size_t(z) * s.bh + y) * s.bw * s.bpb], raw, size_t(s.bw) * s.bpb);
        });
    }
    return true;
}

static Latte::E_GX2SURFFMT fmt_of(uint32_t bpb) {
    switch (bpb) {
    case 1: return Latte::E_GX2SURFFMT::R8_UNORM;
    case 2: return Latte::E_GX2SURFFMT::R5_G6_B5_UNORM;
    case 4: return Latte::E_GX2SURFFMT::R8_G8_B8_A8_UNORM;
    case 8: return Latte::E_GX2SURFFMT::R16_G16_B16_A16_FLOAT;
    default: return Latte::E_GX2SURFFMT::R32_G32_B32_A32_FLOAT;
    }
}

int main() {
    // ---- words and tables
    CHECK(word_on("1"));
    CHECK(!word_on(nullptr) && !word_on("") && !word_on("0") && !word_on("2") && !word_on("10") && !word_on("1 "));
    const std::set<uint32_t> thin = {2, 4, 5, 6, 8, 9, 10, 12, 14}, thick = {3, 7, 11, 13, 15};
    for (uint32_t tm = 0; tm < 32; tm++) {
        CHECK(thin_mode(tm) == (thin.count(tm) == 1));
        CHECK(thick_mode(tm) == (thick.count(tm) == 1));
        CHECK(fast_mode(tm, false) == (thin.count(tm) == 1));  // word off: the thin modes only (as before)
        CHECK(fast_mode(tm, true) == (thin.count(tm) + thick.count(tm) == 1));
        CHECK(pattern_slices(tm) == (thick.count(tm) ? 4u : 1u));
        CHECK(full_mask(tm) == (thick.count(tm) ? 0xF : 0x1));
        // check_this_slice: only an unchecked pattern, thin slice 0, thick slices 0-3
        for (uint32_t m = 0; m < 16; m++) {
            Combo c;
            c.mask = uint8_t(m);
            for (uint32_t z = 0; z < 9; z++)
                CHECK(check_this_slice(tm, c, z) == (z < (thick.count(tm) ? 4u : 1u) && !((m >> z) & 1)));
            CHECK(settled(tm, c) == ((m & full_mask(tm)) == full_mask(tm)));
            c.bad = 1;
            CHECK(settled(tm, c));
        }
        for (bool w : {false, true}) {  // use_fast: never when bad; word off = the thin modes (as before)
            Combo c;
            CHECK(use_fast(tm, w, c) == fast_mode(tm, w));
            c.mask = 0xF;
            CHECK(use_fast(tm, w, c) == fast_mode(tm, w));
            c.bad = 1;
            CHECK(!use_fast(tm, w, c));
        }
    }
    {  // after_slice: a match records its pattern only; a mismatch = bad, pattern not recorded
        Combo c;
        after_slice(c, 2, true);
        CHECK(c.mask == 4 && !c.bad);
        after_slice(c, 0, true);
        CHECK(c.mask == 5 && !c.bad && !settled(7, c) && settled(4, c));
        after_slice(c, 1, false);
        CHECK(c.mask == 5 && c.bad && settled(7, c));
        Combo t;
        for (uint32_t z = 0; z < 4; z++) after_slice(t, z, true);
        CHECK(settled(7, t) && settled(3, t) && t.mask == 0xF);
    }

    // ---- copy_element: each size copies exactly its bytes
    for (uint32_t b : {1u, 2u, 3u, 4u, 6u, 8u, 12u, 16u}) {
        uint8_t src[16], dst[17];
        for (int i = 0; i < 16; i++) src[i] = uint8_t(i + 1);
        memset(dst, 0, sizeof dst);
        copy_element(dst, src, b);
        CHECK(!memcmp(dst, src, b));
        for (uint32_t i = b; i < 17; i++) CHECK(dst[i] == 0);
    }

    // ---- micro tile decode = element by element, every mode the address library gives us
    std::mt19937 rng(1231);
    std::set<uint32_t> seenThick, seenThin;
    uint32_t cases = 0;
    struct Dims { uint32_t w, h, d; Latte::E_DIM dim; };
    const Dims dims[] = {{64, 64, 1, Latte::E_DIM::DIM_2D},   {13, 9, 1, Latte::E_DIM::DIM_2D},
                         {100, 37, 1, Latte::E_DIM::DIM_2D},  {32, 32, 8, Latte::E_DIM::DIM_3D},
                         {20, 12, 6, Latte::E_DIM::DIM_3D},   {64, 16, 3, Latte::E_DIM::DIM_3D},
                         {128, 64, 16, Latte::E_DIM::DIM_3D}, {24, 40, 5, Latte::E_DIM::DIM_2D_ARRAY}};
    for (uint32_t gtm = 2; gtm <= 15; gtm++)
        for (uint32_t bpb : {1u, 2u, 4u, 8u, 16u})
            for (const Dims& d : dims)
                for (int depth = 0; depth < 2; depth++)
                    for (uint32_t sw : {0u, 0x300u}) {
                        Surf s;
                        LatteAddrLib::GX2CalculateSurfaceInfo(fmt_of(bpb), d.w, d.h, d.d, d.dim, (Latte::E_GX2TILEMODE)gtm,
                                                              0, 0, &s.info);
                        s.tm = s.info.hwTileMode;
                        if (!thin_mode(uint32_t(s.tm)) && !thick_mode(uint32_t(s.tm))) continue;
                        if (s.info.bpp != bpb * 8) continue;
                        s.bpb = bpb;
                        s.bw = d.w;
                        s.bh = d.h;
                        s.slices = d.d;
                        s.depth = depth != 0;
                        s.pipeSwizzle = (sw >> 8) & 1;
                        s.bankSwizzle = (sw >> 9) & 3;
                        std::vector<uint8_t> src(size_t(s.info.surfSize) + 64);
                        for (auto& b : src) b = uint8_t(rng());
                        const std::vector<uint8_t> want = slow(s, src);
                        std::vector<uint8_t> got;
                        uint32_t checked = 0;
                        Combo c;
                        const bool ok = fast(s, src, got, c, checked);
                        const uint32_t pats = thick_mode(uint32_t(s.tm)) ? std::min(s.slices, 4u) : 1u;
                        CHECK(ok);
                        CHECK(got == want);
                        CHECK(checked == pats && c.mask == (1u << pats) - 1 && !c.bad);
                        CHECK(settled(uint32_t(s.tm), c) == (!thick_mode(uint32_t(s.tm)) || s.slices >= 4));
                        std::vector<uint8_t> got2;
                        uint32_t checked2 = 9;
                        CHECK(fast(s, src, got2, c, checked2) && checked2 == 0 && got2 == want);  // checked once only
                        if (s.slices > 1) {  // a later level with more slices checks only the patterns still open
                            Combo half;
                            half.mask = 1;
                            uint32_t checked3 = 0;
                            std::vector<uint8_t> got3;
                            CHECK(fast(s, src, got3, half, checked3) && got3 == want);
                            CHECK(checked3 == pats - 1u || !thick_mode(uint32_t(s.tm)));
                        }
                        {  // a bad combination is not used
                            Combo bad;
                            bad.bad = 1;
                            uint32_t c4 = 0;
                            std::vector<uint8_t> g4;
                            CHECK(!fast(s, src, g4, bad, c4) && c4 == 0);
                        }
                        if (got != want && cases < 400)
                            printf("  mismatch: tm %u bpb %u %ux%ux%u depth %d swizzle %x\n", uint32_t(s.tm), bpb, d.w, d.h,
                                   d.d, depth, sw);
                        (thick_mode(uint32_t(s.tm)) ? seenThick : seenThin).insert(uint32_t(s.tm));
                        cases++;
                    }
    printf("  %u surfaces; thin modes seen:", cases);
    for (uint32_t t : seenThin) printf(" %u", t);
    printf("; thick:");
    for (uint32_t t : seenThick) printf(" %u", t);
    printf("\n");
    CHECK(cases > 300);
    CHECK(seenThick.count(7) && seenThick.count(3));  // the 2D thick mode of W1-4's hitch, and the 1D one
    CHECK(seenThin.count(4) && seenThin.count(2));

    // ---- the check catches a wrong pattern: an address function whose micro tiles differ
    {
        uint32_t rel[64];
        auto good = [](uint32_t x, uint32_t y) { return ((y >> 3) * 4 + (x >> 3)) * 256 + ((y & 7) * 8 + (x & 7)) * 4; };
        micro_rel(good, rel);
        CHECK(check_slice(good, rel, 32, 16));
        CHECK(check_slice(good, rel, 13, 9));
        auto bad = [&](uint32_t x, uint32_t y) { return good(x, y) + ((x >> 3) == 1 && (x & 7) == 5 && (y & 7) == 2 ? 4u : 0u); };
        micro_rel(bad, rel);
        CHECK(!check_slice(bad, rel, 32, 16));
        CHECK(check_slice(bad, rel, 8, 16));  // the odd micro tile is outside an 8-wide slice
        auto badLast = [&](uint32_t x, uint32_t y) { return good(x, y) + (x == 12 && y == 8 ? 4u : 0u); };
        micro_rel(badLast, rel);
        CHECK(!check_slice(badLast, rel, 13, 9));  // the last element of a ragged slice is checked too
        auto badRow = [&](uint32_t x, uint32_t y) { return good(x, y) + (y == 15 && x == 0 ? 4u : 0u); };
        micro_rel(badRow, rel);
        CHECK(!check_slice(badRow, rel, 32, 16));
    }
    // decode_slice: ragged edges written exactly, rows in order
    {
        auto lin = [](uint32_t x, uint32_t y) { return ((y >> 3) * 2 + (x >> 3)) * 64 + (y & 7) * 8 + (x & 7); };
        uint32_t rel[64];
        micro_rel(lin, rel);
        std::vector<uint8_t> src(256);
        for (size_t i = 0; i < src.size(); i++) src[i] = uint8_t(i);
        std::vector<uint8_t> band(13 * 8), out(13 * 11, 0xEE);
        std::vector<uint32_t> order;
        decode_slice(lin, rel, src.data(), 13, 11, 1, band.data(), [&](uint32_t y, const uint8_t* raw) {
            order.push_back(y);
            memcpy(&out[y * 13], raw, 13);
        });
        bool rowsOk = order.size() == 11;
        for (uint32_t i = 0; rowsOk && i < 11; i++) rowsOk = order[i] == i;
        CHECK(rowsOk);
        bool same = true;
        for (uint32_t y = 0; y < 11; y++)
            for (uint32_t x = 0; x < 13; x++) same = same && out[y * 13 + x] == src[lin(x, y)];
        CHECK(same);
    }

    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "ok", g_n, g_fail);
    return g_fail ? 1 : 0;
}

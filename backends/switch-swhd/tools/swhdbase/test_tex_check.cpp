// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base cpupkg) licence TBD by USER. Host tests of runtime/src/gfx/deko/tex_check.h (upload_surface's texture
// check schedule + YEXP_TEX_FIRST_N), synthetic data only.
#include "tex_check.h"

#include <cstdio>
#include <initializer_list>

using namespace gfxdk;
static int fails = 0, checks = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            fails++;                                                     \
            if (fails < 30) printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                                \
    } while (0)

// upload_surface's inline rule before tex_check.h (base/canon 18073e8 surfaces.cpp), verbatim but for the names:
// the reference for N = 32
static TexCheck old_rule(const TexCheckIn& s) {
    const uint64_t phase = s.phase;
    bool full = s.dirty || !s.dataSize || (phase & 255) == 0;
    if (!full && s.reuploads && s.dataSize && s.dataSize <= (4u << 20)) {
        if (s.frame - s.changedFrame < 120 || (phase & 3) == 0) full = true;
    }
    if (!full && s.dataSize && s.dataSize <= (4u << 20) && (phase & 31) == 0) full = true;
    if (!full && s.frame - s.changedFrame >= 64 && (phase & 3) != 0) return TexCheck::Skip;
    return full ? TexCheck::Full : TexCheck::Sparse;
}

int main() {
    // the process word (read once): the name is YEXP_TEX_FIRST_N
    setenv("YEXP_TEX_FIRST_N", "256", 1);
    CHECK(tex_first_n() == 256);
    setenv("YEXP_TEX_FIRST_N", "64", 1);
    CHECK(tex_first_n() == 256);  // read once
    // parse
    CHECK(tex_first_n_parse(nullptr) == 32);
    CHECK(tex_first_n_parse("") == 32);
    CHECK(tex_first_n_parse("256") == 256);
    CHECK(tex_first_n_parse("64") == 64);
    CHECK(tex_first_n_parse("4") == 4);
    CHECK(tex_first_n_parse("2") == 32);    // below 4
    CHECK(tex_first_n_parse("512") == 32);  // above 256
    CHECK(tex_first_n_parse("100") == 32);  // not a power of two
    CHECK(tex_first_n_parse("0") == 32);
    CHECK(tex_first_n_parse("abc") == 32);
    CHECK(tex_first_n_parse("128x") == 32);
    CHECK(tex_first_n_parse("-256") == 32);

    // N = 32 is the old rule, over every combination of the inputs that matter
    const uint32_t sizes[] = {0, 1, 4096, 4u << 20, (4u << 20) + 1, 64u << 20};
    const uint32_t reups[] = {0, 1, 7};
    const uint64_t ages[] = {0, 1, 63, 64, 65, 119, 120, 121, 5000};
    long same = 0, total = 0;
    for (int dirty = 0; dirty < 2; dirty++)
        for (uint32_t size : sizes)
            for (uint32_t re : reups)
                for (uint64_t age : ages)
                    for (uint64_t frame = 6000; frame < 6000 + 520; frame++)
                        for (uint64_t stagger : {0ull, 3ull, 1000ull}) {
                            const TexCheckIn in{frame, frame + stagger, dirty != 0, size, re, frame - age};
                            total++;
                            same += tex_check(in, 32) == old_rule(in);
                        }
    checks++;
    if (same != total) {
        fails++;
        printf("FAIL N=32 differs from the old rule in %ld of %ld cases\n", total - same, total);
    }

    // N = 256: a never-changed small texture, long idle: full only when phase % 256 == 0, sparse never (skipped
    // 3 frames of 4, sampled the 4th)
    {
        int full = 0, sparse = 0, skip = 0;
        for (uint64_t f = 10000; f < 10000 + 1024; f++) {
            const TexCheck c = tex_check({f, f, false, 65536, 0, 1}, 256);
            full += c == TexCheck::Full;
            sparse += c == TexCheck::Sparse;
            skip += c == TexCheck::Skip;
        }
        CHECK(full == 4);
        CHECK(sparse == 252);
        CHECK(skip == 768);
        // the same at N = 32: 32 full checks in 1024 frames
        int full32 = 0;
        for (uint64_t f = 10000; f < 10000 + 1024; f++) full32 += tex_check({f, f, false, 65536, 0, 1}, 32) == TexCheck::Full;
        CHECK(full32 == 32);
        int full64 = 0;
        for (uint64_t f = 10000; f < 10000 + 1024; f++) full64 += tex_check({f, f, false, 65536, 0, 1}, 64) == TexCheck::Full;
        CHECK(full64 == 16);
    }
    // N = 256 keeps every other rule
    CHECK(tex_check({1001, 1001, true, 65536, 0, 1}, 256) == TexCheck::Full);         // dirty
    CHECK(tex_check({1001, 1001, false, 0, 0, 0}, 256) == TexCheck::Full);            // never uploaded
    CHECK(tex_check({1024, 1024, false, 64u << 20, 0, 1}, 256) == TexCheck::Full);    // every 256 frames, any size
    CHECK(tex_check({1001, 1001, false, 65536, 1, 1000}, 256) == TexCheck::Full);     // changed before, recently
    CHECK(tex_check({5004, 5004, false, 65536, 1, 10}, 256) == TexCheck::Full);       // changed before, 4th frame
    CHECK(tex_check({5005, 5005, false, 65536, 1, 10}, 256) == TexCheck::Skip);       // changed before, old, not 4th
    CHECK(tex_check({5005, 5005, false, (4u << 20) + 1, 1, 10}, 256) == TexCheck::Skip);  // big: no 4th-frame full
    CHECK(tex_check({5004, 5004, false, (4u << 20) + 1, 1, 10}, 256) == TexCheck::Sparse);
    // N = 256: a never-changed texture at phase 32 / 128 is not full any more (it was at N = 32)
    CHECK(tex_check({5024, 5024, false, 65536, 0, 10}, 256) == TexCheck::Sparse);
    CHECK(tex_check({5024, 5024, false, 65536, 0, 10}, 32) == TexCheck::Full);
    CHECK(tex_check({5248, 5248, false, 65536, 0, 10}, 128) == TexCheck::Full);
    CHECK(tex_check({5248, 5248, false, 65536, 0, 10}, 256) == TexCheck::Sparse);
    // a recent upload (age < 64): sampled every frame, sparse
    CHECK(tex_check({5001, 5001, false, 65536, 0, 5000}, 256) == TexCheck::Sparse);
    CHECK(tex_check({5063, 5063, false, 65536, 0, 5000}, 256) == TexCheck::Sparse);
    CHECK(tex_check({5065, 5065, false, 65536, 0, 5000}, 256) == TexCheck::Skip);
    // the 4 MiB edge: exactly 4 MiB counts as small
    CHECK(tex_check({5024, 5024, false, 4u << 20, 0, 10}, 32) == TexCheck::Full);
    CHECK(tex_check({5024, 5024, false, (4u << 20) + 1, 0, 10}, 32) == TexCheck::Sparse);

    // Every phase of double, triple and multi-buffer rotation must be
    // covered after a static interval, including the two video planes.
    for (uint32_t n : {2u,3u,4u,8u,16u}) {
        for (uint32_t b=0; b<n; ++b) {
            for (unsigned change : {0u,1u,2u,1000u}) {
                unsigned full=0;
                for (unsigned i=0; i<256; ++i) {
                    const auto phase=texture_phase(0x12340000u+b*0x4000u,i);
                    const auto check=tex_check({1000+n*i+b,phase,false,921600,change,10,true},32);
                    full += (check==TexCheck::Full);
                    if (change>1) CHECK(check!=TexCheck::Skip);
                }
                CHECK(full==(change ? 64u : 8u));
            }
        }
    }
    // (swhd-base shared1) YEXP_TEX_PER_USE: exactly "1" is on, read once; off = package 8's per-frame phase
    CHECK(!tex_per_use_parse(nullptr) && !tex_per_use_parse("") && !tex_per_use_parse("0") && !tex_per_use_parse("10") &&
          !tex_per_use_parse("yes") && tex_per_use_parse("1"));
    setenv("YEXP_TEX_PER_USE", "1", 1);
    CHECK(tex_per_use());
    setenv("YEXP_TEX_PER_USE", "0", 1);
    CHECK(tex_per_use());  // read once
    for (uint32_t addr : {0u, 0x10000000u, 0x12345678u, 0xFFFFF000u})
        for (uint64_t f : {0ull, 1ull, 255ull, 6001ull, 1ull << 40})
            for (uint32_t v : {0u, 1u, 77u}) {
                // off: base/p8 surfaces.cpp upload_surface verbatim, the visit count plays no part
                CHECK(tex_phase(false, f, addr, v) == f + ((uint32_t(addr) * 0x9E3779B1u) >> 20));
                CHECK(tex_phase(true, f, addr, v) == texture_phase(addr, v));  // on: per use, the frame plays no part
            }
    {   // off, as upload_surface calls it (intermittent = false): the package-8 schedule over a long sweep, any N
        long same = 0, total = 0;
        for (uint32_t n : {32u, 256u})
            for (uint32_t re : {0u, 1u, 7u})
                for (uint64_t f = 7000; f < 7000 + 600; f++) {
                    const uint64_t ph = tex_phase(false, f, 0x2468A000u, 0);
                    // what upload_surface passes with the word off, a texture last checked long ago (a gap)
                    const TexCheckIn off{f, ph, false, 65536, re, 6900, tex_intermittent(false, f - 5, f)};
                    total++;
                    same += !off.intermittent;
                    if (n == 32) same -= tex_check(off, n) != old_rule(off);  // = the rule before the word (N = 32)
                    CHECK(ph == f + ((0x2468A000u * 0x9E3779B1u) >> 20));
                }
        CHECK(same == total);
        // tex_intermittent: never without the word; with it, only after a gap
        CHECK(!tex_intermittent(false, 10, 12) && !tex_intermittent(false, 11, 12));
        CHECK(tex_intermittent(true, 10, 12) && !tex_intermittent(true, 11, 12) && tex_intermittent(true, 12, 12));
        // the intermittent probe only fires with the word on: a texture changed twice before, seen after a gap
        CHECK(tex_check({6005, 6005 + 1, false, 65536, 2, 10, true}, 256) == TexCheck::Sparse);
        CHECK(tex_check({6005, 6005 + 1, false, 65536, 2, 10, false}, 256) == TexCheck::Skip);
    }
    printf("test_tex_check: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}

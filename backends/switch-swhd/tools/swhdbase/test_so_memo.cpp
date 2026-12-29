// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p8) licence TBD by USER. Host unit tests of runtime/src/yexp/yexp_so_memo.h (the stream-out kernel memo, p7 rule
// and YEXP_SO_MEMO_INVAL's rule), synthetic programs in fake guest memory.
#include "yexp/yexp_so_memo.h"

#include <cstdio>
#include <memory>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define REQ(c, ...)                             \
    do {                                        \
        if (c) {                                \
            g_pass++;                           \
        } else {                                \
            g_fail++;                           \
            printf("FAIL line %d: ", __LINE__); \
            printf(__VA_ARGS__);                \
            printf("\n");                       \
        }                                       \
    } while (0)

using yexp_so::ProgMemo;

struct World {
    std::vector<uint8_t> mem = std::vector<uint8_t>(1 << 20, 0);
    uint32_t sem[32] = {};
    std::unique_ptr<idxkeep::PageSeq> pages = std::make_unique<idxkeep::PageSeq>();
    std::unique_ptr<ProgMemo> memo = std::make_unique<ProgMemo>();
    uint64_t hashes = 0;
    static constexpr uint32_t kVs = 0x40000, kVsSize = 256, kFs = 0x80000, kFsSize = 64;
    // the full key: FNV over both programs and the table (as the glue's full_key)
    uint64_t full(uint32_t vs, uint32_t vsn, uint32_t fs, uint32_t fsn) {
        hashes++;
        uint64_t h = 0xcbf29ce484222325ull;
        auto mix = [&](const uint8_t* p, size_t n) { for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull; };
        mix(&mem[vs], vsn);
        mix(&mem[fs], fsn);
        mix(reinterpret_cast<const uint8_t*>(sem), sizeof sem);
        return h;
    }
    uint64_t key(bool byInval, bool verify = false, uint32_t vs = kVs, uint32_t vsn = kVsSize, uint32_t fs = kFs,
                 uint32_t fsn = kFsSize) {
        return memo->key(&mem[vs], vs, vsn, &mem[fs], fs, fsn, sem, *pages, byInval, verify,
                         [&] { return full(vs, vsn, fs, fsn); });
    }
    void prog(uint32_t at, uint32_t n, uint8_t seed) { for (uint32_t i = 0; i < n; i++) mem[at + i] = uint8_t(seed + i * 7); }
};

static void t_p7_rule() {  // compare every use: exact, no invalidates needed
    World w;
    w.prog(World::kVs, World::kVsSize, 1);
    w.prog(World::kFs, World::kFsSize, 2);
    const uint64_t k1 = w.key(false);
    REQ(w.hashes == 1 && w.key(false) == k1 && w.hashes == 1, "hit: no hash");
    REQ(w.memo->n.cmp == 1 && w.memo->n.skipped == 0, "p7: compared (%llu)", (unsigned long long)w.memo->n.cmp);
    w.mem[World::kVs + 100] ^= 1;  // rebuilt in place, no invalidate
    const uint64_t k2 = w.key(false);
    REQ(k2 != k1 && w.hashes == 2 && w.memo->n.stale == 1 && w.memo->n.noinval == 1, "rebuilt: seen at once");
    w.mem[World::kFs + 3] ^= 1;  // the fetch shader too
    REQ(w.key(false) != k2 && w.memo->n.stale == 2, "fetch shader change seen");
    w.sem[5] = 9;  // the semantic table
    const uint64_t k3 = w.key(false);
    REQ(w.hashes == 4 && w.key(false) == k3 && w.hashes == 4, "semantic table change: new key, then a hit");
}

static void t_inval_rule() {
    World w;
    w.prog(World::kVs, World::kVsSize, 1);
    w.prog(World::kFs, World::kFsSize, 2);
    const uint64_t k1 = w.key(true);
    const uint64_t cmp0 = w.memo->n.cmp;
    for (int i = 0; i < 100; i++) REQ(w.key(true) == k1, "hit %d", i);
    REQ(w.memo->n.cmp == cmp0 && w.memo->n.skipped == 100 && w.hashes == 1, "no compare while untouched");
    // an invalidate elsewhere does not matter
    w.pages->invalidate(0x10000, 0x1000);
    REQ(w.key(true) == k1 && w.memo->n.cmp == cmp0, "other pages");
    // the program rebuilt in place WITH an invalidate: compared, new key
    w.mem[World::kVs + 10] ^= 0x40;
    w.pages->invalidate(World::kVs, World::kVsSize);
    const uint64_t k2 = w.key(true);
    REQ(k2 != k1 && w.memo->n.cmp == cmp0 + 1 && w.memo->n.stale == 1 && w.memo->n.noinval == 0, "announced rebuild");
    REQ(w.key(true) == k2 && w.memo->n.cmp == cmp0 + 1, "then untouched again");
    // an invalidate of the fetch shader's page with the same bytes: one compare, the same key, no hash
    w.pages->invalidate(World::kFs + 8, 4);
    const uint64_t h0 = w.hashes;
    REQ(w.key(true) == k2 && w.memo->n.cmp == cmp0 + 2 && w.hashes == h0, "touched, same bytes");
    REQ(w.key(true) == k2 && w.memo->n.cmp == cmp0 + 2, "valid again after the compare");
    // a size-0 invalidate / a wipe marks every page
    w.pages->invalidate(0, 0);
    REQ(w.key(true) == k2 && w.memo->n.cmp == cmp0 + 3, "whole-range invalidate: compared");
    w.pages->wipe();
    REQ(w.key(true) == k2 && w.memo->n.cmp == cmp0 + 4, "state load: compared");
    // rebuilt WITHOUT an invalidate: seen at the recheck at the latest (kRecheck uses), counted as noinval
    w.mem[World::kVs + 20] ^= 0x11;
    uint32_t seenAt = 0;
    for (uint32_t i = 1; i <= ProgMemo::kRecheck && !seenAt; i++)
        if (w.key(true) != k2) seenAt = i;
    REQ(seenAt > 0 && seenAt <= ProgMemo::kRecheck, "unannounced rebuild found at use %u", seenAt);
    REQ(w.memo->n.noinval == 1 && w.memo->n.stale == 2, "noinval %llu stale %llu", (unsigned long long)w.memo->n.noinval,
        (unsigned long long)w.memo->n.stale);
}

static void t_recheck_period() {  // exactly every kRecheck-th use of an untouched slot compares
    World w;
    w.prog(World::kVs, World::kVsSize, 3);
    w.prog(World::kFs, World::kFsSize, 4);
    w.key(true);
    const uint64_t c0 = w.memo->n.cmp;
    for (uint32_t i = 1; i <= 3 * ProgMemo::kRecheck; i++) w.key(true);
    REQ(w.memo->n.cmp == c0 + 3, "3 rechecks in %u uses (%llu)", 3 * ProgMemo::kRecheck, (unsigned long long)(w.memo->n.cmp - c0));
    REQ(ProgMemo::kRecheck == 256, "the period");
    // a refill (announced rebuild) starts the count again
    for (uint32_t i = 0; i < 200; i++) w.key(true);
    w.mem[World::kVs + 1] ^= 2;
    w.pages->invalidate(World::kVs, 4);
    w.key(true);
    const uint64_t c1 = w.memo->n.cmp;
    uint32_t next = 0;
    for (uint32_t i = 1; i <= ProgMemo::kRecheck && !next; i++) {
        w.key(true);
        if (w.memo->n.cmp != c1) next = i;
    }
    REQ(next == ProgMemo::kRecheck, "after a refill the recheck comes at use %u", next);
}

static void t_verify() {  // YEXP_SO_WHOLE=2: every use compares, noinval counted at once
    World w;
    w.prog(World::kVs, World::kVsSize, 5);
    w.prog(World::kFs, World::kFsSize, 6);
    const uint64_t k = w.key(true, true);
    for (int i = 0; i < 10; i++) w.key(true, true);
    REQ(w.memo->n.cmp == 10 && w.memo->n.skipped == 0, "verify compares every use");
    w.mem[World::kVs] ^= 1;
    REQ(w.key(true, true) != k && w.memo->n.noinval == 1, "verify: unannounced change at once");
}

static void t_slots() {  // other programs: own slots / replace, never a wrong key
    World w;
    w.prog(World::kVs, World::kVsSize, 7);
    w.prog(World::kFs, World::kFsSize, 8);
    w.prog(World::kVs + 0x1000, 128, 9);
    const uint64_t a = w.key(true);
    const uint64_t b = w.key(true, false, World::kVs + 0x1000, 128);
    REQ(a != b, "two programs, two keys");
    for (int i = 0; i < 5; i++) {
        REQ(w.key(true) == a, "a again");
        REQ(w.key(true, false, World::kVs + 0x1000, 128) == b, "b again");
    }
    // same slot index, other size: not taken for the old one
    const uint32_t vs2 = World::kVs, n2 = World::kVsSize + ProgMemo::kSlots;  // ((vs>>8)^(fs>>4)^size) % slots equal
    w.prog(vs2, n2, 7);
    const uint64_t c = w.key(true, false, vs2, n2);
    REQ(c != a && c == w.full(vs2, n2, World::kFs, World::kFsSize), "other size: its own key");
    REQ(w.key(true) == a, "the first again (slot replaced back)");
}

int main() {
    t_p7_rule();
    t_inval_rule();
    t_recheck_period();
    t_verify();
    t_slots();
    printf("so_memo tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

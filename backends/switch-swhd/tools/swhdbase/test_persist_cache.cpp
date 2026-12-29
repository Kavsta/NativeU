// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base drawcpu) licence TBD by USER. Host unit tests of runtime/src/gfx/deko/persist_cache.h (synthetic data).
// Usage: tools/swhdbase/test_persist_cache.sh
#include "persist_cache.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
#include <vector>

static int g_checks = 0, g_fail = 0;
#define CHECK(c)                                                                \
    do {                                                                        \
        g_checks++;                                                             \
        if (!(c)) {                                                             \
            g_fail++;                                                           \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
        }                                                                       \
    } while (0)

using persist::Cache;
using persist::Hit;
using persist::Ident;
using persist::kNone;

static Ident ident(uint32_t a, uint32_t b = 0) {
    Ident i;
    i.w[0] = a;
    i.w[1] = b;
    return i;
}
static const uint32_t kOut[4] = {11, 22, 33, 44};

// every record inside the arena, aligned, and no two overlapping
static bool disjoint(const Cache& c, uint32_t align) {
    std::vector<std::pair<uint32_t, uint32_t>> v;
    bool ok = true;
    c.each([&](uint32_t off, uint32_t size, uint64_t, bool) {
        const uint32_t sz = (size + align - 1) / align * align;
        if (off % align || uint64_t(off) + sz > c.capacity()) ok = false;
        v.push_back({off, off + sz});
    });
    std::sort(v.begin(), v.end());
    for (size_t i = 1; i < v.size(); i++)
        if (v[i].first < v[i - 1].second) ok = false;
    return ok;
}

static void test_basic() {
    Cache c;
    c.reset(1024, 16);
    auto all = [](uint64_t) { return true; };
    Hit h;
    CHECK(!c.find(1, ident(100), 0xAB, 5, h));
    CHECK(c.stats.missNew == 1);
    const uint32_t at = c.insert(1, ident(100), 0xAB, 40, kOut, 5, all);
    CHECK(at == 0);
    CHECK(c.find(1, ident(100), 0xAB, 6, h));
    CHECK(h.offset == 0 && h.size == 40 && h.out[0] == 11 && h.out[3] == 44);
    CHECK(c.stats.hits == 1 && c.stats.hitBytes == 40);
    // identity or hash different: a miss (changed)
    CHECK(!c.find(1, ident(100, 1), 0xAB, 6, h));
    CHECK(!c.find(1, ident(100), 0xAC, 6, h));
    Ident last = ident(100);
    last.w[5] = 7;  // (every identity word counts, the last too)
    CHECK(!c.find(1, last, 0xAB, 6, h));
    CHECK(c.stats.missChanged == 3);
    // the next insert goes after the first, aligned
    const uint32_t at2 = c.insert(2, ident(200), 1, 1, kOut, 6, all);
    CHECK(at2 == 48);
    const uint32_t at3 = c.insert(3, ident(300), 1, 16, nullptr, 6, all);
    CHECK(at3 == 64);
    CHECK(c.find(3, ident(300), 1, 6, h) && h.out[0] == 0);  // (no out words: zeros)
    CHECK(disjoint(c, 16));
    // too big, zero bytes
    CHECK(c.insert(9, ident(9), 1, 1025, kOut, 6, all) == kNone);
    CHECK(c.insert(9, ident(9), 1, 0, kOut, 6, all) == kNone);
    CHECK(c.stats.insertTooBig == 2);
    // exactly the arena: drops everything (retired)
    CHECK(c.insert(9, ident(9), 1, 1024, kOut, 7, all) == 0);
    CHECK(c.records() == 1 && c.liveKeys() == 1);
    CHECK(!c.find(1, ident(100), 0xAB, 7, h));
    CHECK(c.find(9, ident(9), 1, 7, h));
}

static void test_replace() {
    Cache c;
    c.reset(4096, 64);
    auto all = [](uint64_t) { return true; };
    Hit h;
    c.insert(7, ident(1), 0x10, 100, kOut, 1, all);
    CHECK(!c.find(7, ident(1), 0x11, 2, h));
    const uint32_t at = c.insert(7, ident(1), 0x11, 100, kOut, 2, all);
    CHECK(at == 128);
    CHECK(c.find(7, ident(1), 0x11, 2, h) && h.offset == 128);
    CHECK(!c.find(7, ident(1), 0x10, 2, h));  // the old content is not found any more
    CHECK(c.records() == 2 && c.liveKeys() == 1);
    // dropping the dead record keeps the key's live one
    CHECK(c.insert(8, ident(2), 1, 4096 - 256, kOut, 3, all) == 256);  // (fits exactly after the live copy)
    CHECK(c.insert(9, ident(3), 1, 64, kOut, 3, all) == 0);            // wraps: drops the dead copy at 0 only
    CHECK(c.find(7, ident(1), 0x11, 3, h) && h.offset == 128);
    CHECK(c.liveKeys() == 3 && c.records() == 3);
    CHECK(disjoint(c, 64));
}

// an insert whose way is blocked by a copy still in use changes nothing
static void test_blocked() {
    Cache c;
    c.reset(1000, 100);
    uint64_t retiredUpTo = 0;
    auto retired = [&](uint64_t f) { return f <= retiredUpTo; };
    Hit h;
    for (uint32_t k = 0; k < 10; k++) CHECK(c.insert(k, ident(k), k, 100, kOut, 1 + k, retired) == k * 100);
    CHECK(c.records() == 10);
    // full; frame 1 (key 0) not retired: blocked
    CHECK(c.insert(50, ident(50), 1, 100, kOut, 20, retired) == kNone);
    CHECK(c.stats.insertBlocked == 1 && c.records() == 10);
    // the copy in the way (key 0) stops being found, so it is not renewed; the others stay
    CHECK(!c.find(0, ident(0), 0, 20, h));
    for (uint32_t k = 1; k < 10; k++) CHECK(c.find(k, ident(k), k, 20, h));  // (now used by 20)
    retiredUpTo = 1;
    CHECK(c.insert(50, ident(50), 1, 100, kOut, 21, retired) == 0);  // key 0's frame retired: its range is free
    CHECK(c.records() == 10);
    CHECK(c.find(50, ident(50), 1, 21, h) && h.offset == 0);
    // a 250-byte copy (300 aligned) at 100 needs keys 1, 2, 3 gone
    retiredUpTo = 20;
    CHECK(c.insert(51, ident(51), 1, 250, kOut, 22, retired) == 100);
    CHECK(!c.find(1, ident(1), 1, 22, h) && !c.find(3, ident(3), 3, 22, h));
    CHECK(c.find(4, ident(4), 4, 22, h) && h.offset == 400);
    CHECK(disjoint(c, 100));
    // a dead record (replaced) still protects its range while in use
    Cache d;
    d.reset(300, 100);
    uint64_t done = 0;
    auto ret2 = [&](uint64_t f) { return f <= done; };
    d.insert(1, ident(1), 0xA, 100, kOut, 5, ret2);   // 0
    d.insert(1, ident(1), 0xB, 100, kOut, 5, ret2);   // 100 (0 is dead, used by 5)
    d.insert(2, ident(2), 1, 100, kOut, 5, ret2);     // 200
    CHECK(d.insert(3, ident(3), 1, 100, kOut, 6, ret2) == kNone);
    done = 5;
    CHECK(d.insert(3, ident(3), 1, 100, kOut, 6, ret2) == 0);
    CHECK(d.find(1, ident(1), 0xB, 6, h) && h.offset == 100);  // the live one kept
    // a blocked insert drops nothing, not even the retired copies before the one in use
    Cache e;
    e.reset(400, 100);
    uint64_t upTo = 0;
    auto ret3 = [&](uint64_t f) { return f <= upTo; };
    for (uint32_t k = 0; k < 4; k++) e.insert(k, ident(k), 1, 100, kOut, 1 + k, ret3);
    upTo = 1;  // key 0 (frame 1) retired, key 1 (frame 2) not
    CHECK(e.insert(9, ident(9), 1, 200, kOut, 5, ret3) == kNone);
    CHECK(e.records() == 4 && e.find(0, ident(0), 1, 5, h) && h.offset == 0);
    CHECK(!e.find(1, ident(1), 1, 5, h) && e.find(2, ident(2), 1, 5, h));  // (only the blocking copy made dead)
    // forget: not found again, its range kept until it retires
    e.forget(2);
    CHECK(!e.find(2, ident(2), 1, 5, h) && e.records() == 4 && e.stats.forgotten == 1);
    e.forget(77);  // (unknown key: nothing)
    CHECK(e.stats.forgotten == 1 && e.find(3, ident(3), 1, 5, h));
}

static void test_wrap() {
    Cache c;
    c.reset(1000, 1);
    auto all = [](uint64_t) { return true; };
    Hit h;
    CHECK(c.insert(1, ident(1), 1, 400, kOut, 1, all) == 0);
    CHECK(c.insert(2, ident(2), 1, 400, kOut, 1, all) == 400);
    // 300 does not fit at 800: wrap; key 1 (0..400) dropped
    CHECK(c.insert(3, ident(3), 1, 300, kOut, 2, all) == 0);
    CHECK(!c.find(1, ident(1), 1, 2, h) && c.find(2, ident(2), 1, 2, h));
    // wrapped: [400,800) live and [0,300): 100 more fits at 300
    CHECK(c.insert(4, ident(4), 1, 100, kOut, 2, all) == 300);
    // 50 at 400 would hit key 2: dropped
    CHECK(c.insert(5, ident(5), 1, 50, kOut, 2, all) == 400);
    CHECK(!c.find(2, ident(2), 1, 2, h));
    CHECK(c.find(3, ident(3), 1, 2, h) && c.find(4, ident(4), 1, 2, h) && c.find(5, ident(5), 1, 2, h));
    // unwrapped again: [0,450) live; 550 fits at 450 exactly
    CHECK(c.insert(6, ident(6), 1, 550, kOut, 2, all) == 450);
    CHECK(disjoint(c, 1));
    // 10 more: wraps, drops key 3 only
    CHECK(c.insert(7, ident(7), 1, 10, kOut, 3, all) == 0);
    CHECK(!c.find(3, ident(3), 1, 3, h) && c.find(4, ident(4), 1, 3, h));
    CHECK(disjoint(c, 1));
}

static void test_volatile() {
    Cache c;
    c.reset(100000, 16);
    auto all = [](uint64_t) { return true; };
    Hit h;
    CHECK(!c.skipped(5, 1));
    c.insert(5, ident(5), 1, 64, kOut, 1, all);
    CHECK(!c.find(5, ident(5), 2, 2, h));  // changed once
    c.insert(5, ident(5), 2, 64, kOut, 2, all);
    CHECK(!c.skipped(5, 3));
    CHECK(!c.find(5, ident(5), 3, 3, h));  // twice in a row: left to the stream
    CHECK(c.insert(5, ident(5), 3, 64, kOut, 3, all) == kNone);  // (no copy that would sit unused)
    CHECK(c.stats.skipped == 1);
    CHECK(c.skipped(5, 3) && c.skipped(5, 3 + persist::kSkipFrames - 1));
    CHECK(!c.skipped(5, 3 + persist::kSkipFrames));
    CHECK(c.stats.skipped == 3);
    // a hit clears the streak
    c.insert(5, ident(5), 3, 64, kOut, 70, all);
    CHECK(c.find(5, ident(5), 3, 71, h));
    CHECK(!c.find(5, ident(5), 4, 72, h));
    CHECK(!c.skipped(5, 72));
    // other keys unaffected
    CHECK(!c.skipped(6, 3));
}

// Random workload against a simulated GPU: frames retire `lag` frames after they are recorded. The arena's bytes are
// modelled: an insert writes the copy's tag over its range; every use (find hit or insert) of a copy in frame F is
// checked again when F retires: its range must still hold its tag (nothing overwrote a range in flight). Every hit
// must return the content last inserted for that key.
static void test_random(uint32_t seed, uint32_t cap, uint32_t align, int lag) {
    std::mt19937 rng(seed);
    Cache c;
    c.reset(cap, align);
    std::vector<uint32_t> mem(cap, 0);
    uint64_t retiredUpTo = 0;
    auto retired = [&](uint64_t f) { return f <= retiredUpTo; };
    struct Use {
        uint32_t off, size, tag;
    };
    std::map<uint64_t, std::vector<Use>> inflight;
    std::map<uint64_t, uint64_t> content;    // key -> current content hash
    std::map<uint64_t, uint32_t> sizeOf;     // key -> size
    std::map<uint64_t, uint32_t> tagOf;      // key -> tag of its inserted copy (by hash)
    uint32_t nextTag = 1;
    bool bad = false;
    for (uint64_t frame = 1; frame < 400; frame++) {
        const int draws = 50 + int(rng() % 100);
        for (int d = 0; d < draws; d++) {
            const uint64_t key = rng() % 120;
            if (!sizeOf.count(key)) sizeOf[key] = 1 + rng() % (cap / 8);
            if (!content.count(key) || rng() % 20 == 0 || (key < 6 && rng() % 2)) content[key] = rng();
            const uint64_t hsh = content[key];
            if (c.skipped(key, frame)) continue;
            Hit h;
            const Ident id = ident(uint32_t(key), sizeOf[key]);
            if (c.find(key, id, hsh, frame, h)) {
                const auto t = tagOf.find(key ^ (hsh << 8));
                if (t == tagOf.end() || mem[h.offset] != t->second || h.size != sizeOf[key]) bad = true;
                inflight[frame].push_back({h.offset, h.size, mem[h.offset]});
                continue;
            }
            const uint32_t at = c.insert(key, id, hsh, sizeOf[key], kOut, frame, retired);
            if (at == kNone) continue;
            const uint32_t tag = nextTag++;
            for (uint32_t i = at; i < at + sizeOf[key]; i++) mem[i] = tag;
            tagOf[key ^ (hsh << 8)] = tag;
            inflight[frame].push_back({at, sizeOf[key], tag});
        }
        if (!disjoint(c, align)) bad = true;
        // the GPU finishes frame - lag
        if (frame > uint64_t(lag)) {
            retiredUpTo = frame - lag;
            for (auto it = inflight.begin(); it != inflight.end() && it->first <= retiredUpTo;) {
                for (const Use& u : it->second)
                    for (uint32_t i = u.off; i < u.off + u.size; i++)
                        if (mem[i] != u.tag) bad = true;
                it = inflight.erase(it);
            }
        }
    }
    CHECK(!bad);
    CHECK(c.stats.hits > 0 && c.stats.inserts > 0);
    if (bad) fprintf(stderr, "random seed %u cap %u align %u lag %d failed\n", seed, cap, align, lag);
}

int main() {
    test_basic();
    test_replace();
    test_blocked();
    test_wrap();
    test_volatile();
    for (uint32_t s = 1; s <= 12; s++) {
        test_random(s, 4096, 16, 3);
        test_random(s * 7, 20000, 256, 1);
        test_random(s * 13, 3000, 1, 4);
    }
    printf("test_persist_cache: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

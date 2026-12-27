// nxrcpu (2026-12-23): render-thread CPU per draw.
// 1. StreamCache NWIIU_RCPU_INVAL indexed invalidation: same entries dropped as the
//    legacy whole-map walk, on random synthetic key sets (narrow, empty, stride-0,
//    wide > 1 MiB and address-space-wrapping source ranges), interleaved with
//    finds (stale drops), inserts, replaces, evictions and invalidate_all.
#include "runtime/gx2_draw_prep.h"
#include "test_support.h"

#include <random>
#include <vector>

using namespace nwii::runtime;
using namespace nwii::runtime::drawprep;

namespace {

StreamKey random_key(std::mt19937& rng) {
    StreamKey k{};
    switch (rng() % 6) {
    case 0:  // address-space wrap
        k.address = 0xFFFFF000u + rng() % 0x800;
        break;
    case 1:  // sparse, far apart
        k.address = rng();
        break;
    default:  // dense cluster, overlapping buffers
        k.address = 0x10000000u + (rng() % 256) * 0x40;
        break;
    }
    k.stride = (rng() % 5 == 0) ? 0 : 4 * (1 + rng() % 16);
    k.offset = 4 * (rng() % 8);
    k.data_format = (rng() % 2) ? 34 : 13;
    k.endian = 2;
    k.first = rng() % 64;
    k.count = rng() % 200;
    k.available = (rng() % 8 == 0) ? 0 : k.first + rng() % 300;
    if (rng() % 10 == 0) {  // wide: > 1 MiB of source bytes
        k.stride = 64;
        k.count = 40000;
        k.available = 40000;
    }
    return k;
}

void run_inval_equivalence(uint32_t seed, int ops, size_t max_entries, size_t max_bytes) {
    std::mt19937 rng(seed);
    std::vector<StreamKey> keys;
    for (int i = 0; i < 120; ++i) keys.push_back(random_key(rng));
    StreamCache legacy(max_entries, max_bytes), indexed(max_entries, max_bytes);
    legacy.set_indexed(false);
    indexed.set_indexed(true);
    std::vector<uint64_t> sig(keys.size());
    uint64_t swap = 1;
    uint64_t invalidates = 0;
    for (int op = 0; op < ops; ++op) {
        if (rng() % 9 == 0) ++swap;
        const size_t k = rng() % keys.size();
        const uint32_t what = rng() % 10;
        if (what < 3) {
            const uint64_t cur = (rng() % 8 == 0) ? sig[k] + 1 : sig[k];
            const bool a = legacy.find(keys[k], swap, [&] { return cur; }) != nullptr;
            const bool b = indexed.find(keys[k], swap, [&] { return cur; }) != nullptr;
            test::require(a == b, "find identical");
        } else if (what < 7) {
            sig[k] = rng();
            const size_t size = 1 + rng() % 4000;
            legacy.insert(keys[k], std::vector<uint8_t>(size), sig[k], swap);
            indexed.insert(keys[k], std::vector<uint8_t>(size), sig[k], swap);
        } else if (what < 9 || rng() % 20 != 0) {
            uint32_t b, e;
            if (rng() % 3 == 0) {  // around a known key's source range
                const ByteRange r = StreamCache::source_range(keys[rng() % keys.size()]);
                b = r.begin + (rng() % 64) - 32;
                e = b + 1 + rng() % 0x400;
            } else {
                b = (rng() % 2) ? rng() : 0x10000000u + rng() % 0x5000;
                e = b + 1 + rng() % 0x2000;
                if (e < b) e = 0xFFFFFFFFu;
            }
            legacy.invalidate_range(b, e);
            indexed.invalidate_range(b, e);
            ++invalidates;
        } else {
            legacy.invalidate_all();
            indexed.invalidate_all();
        }
        test::require(legacy.size() == indexed.size(), "size identical");
        test::require(legacy.bytes() == indexed.bytes(), "bytes identical");
        test::require(legacy.stats().invalidated == indexed.stats().invalidated, "invalidated count identical");
        test::require(legacy.stats().evicted == indexed.stats().evicted, "evicted count identical");
        for (const auto& key : keys)
            test::require(legacy.contains(key) == indexed.contains(key), "contents identical");
    }
    test::require(invalidates > 0 && legacy.stats().invalidated > 0, "sequence invalidated entries");
}

void test_inval_index_matches_walk() {
    for (uint32_t seed = 1; seed <= 25; ++seed) {
        run_inval_equivalence(seed, 4000, 4096, 96u << 20);  // no cap
        run_inval_equivalence(seed + 100, 3000, 24, 96u << 20);  // entry cap evicts
        run_inval_equivalence(seed + 200, 3000, 4096, 40000);  // byte cap evicts
    }
}

void test_inval_index_edges() {
    StreamCache c;
    c.set_indexed(true);
    const StreamKey a{0x1000, 16, 0, 34, 2, 0, 0, 0, 4, 100};
    const StreamKey empty{0x2000, 16, 0, 34, 2, 0, 0, 5, 4, 5};  // limit <= first: {0x2000, 0x2000}
    const StreamKey wrap{0xFFFFFFF8u, 16, 0, 34, 2, 0, 0, 0, 4, 100};
    c.insert(a, std::vector<uint8_t>(8), 1, 1);
    c.insert(empty, std::vector<uint8_t>(8), 1, 1);
    c.insert(wrap, std::vector<uint8_t>(8), 1, 1);
    const ByteRange ra = StreamCache::source_range(a);
    test::require(ra.begin == 0x1000 && ra.end > ra.begin, "narrow range");
    c.invalidate_range(ra.end, ra.end + 0x10);
    test::require(c.contains(a), "touching end is not an overlap");
    c.invalidate_range(0x1fff, 0x2001);
    test::require(!c.contains(empty), "empty range inside the invalidate is dropped (legacy rule)");
    const ByteRange rw = StreamCache::source_range(wrap);
    test::require(rw.end < rw.begin, "wrapping range");
    c.invalidate_range(0x0, 0x10);
    test::require(c.contains(wrap), "legacy rule: a wrapped range only overlaps an invalidate holding both ends");
    c.invalidate_range(0x0, 0xFFFFFFFFu);
    test::require(!c.contains(wrap) && !c.contains(a), "wrapped range found through the wide set");
    c.insert(a, std::vector<uint8_t>(8), 1, 1);
    c.invalidate_range(ra.end - 1, ra.end);
    test::require(c.size() == 0, "last byte overlaps");
}

}  // namespace

int main() {
    test_inval_index_matches_walk();
    test_inval_index_edges();
    std::puts("nxrcpu_test: ok");
    return 0;
}

// nxscanmemo NWIIU_NX_SCAN_MEMO=2 (write_gen.h ScanMemo): 4096 sets x 2 ways, misses counted by reason.
#include "test_support.h"
#include "runtime/write_gen.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <random>
#include <tuple>
#include <vector>

namespace {
namespace wgen = nwii::runtime::wgen;
struct Range {
    uint32_t lo{}, hi{};
};
using Memo = wgen::ScanMemo<Range>;

struct Key {
    uint32_t indices, count;
};
// 600 distinct index ranges (the title scene), address + count as a game lays them out.
std::vector<Key> title_keys(uint32_t layout) {
    std::mt19937 rng(layout);
    std::vector<Key> keys;
    uint32_t a = 0x30000000u;
    for (int i = 0; i < 600; ++i) {
        const uint32_t count = 3 * (2 + rng() % 1200);
        keys.push_back({a, count});
        a += (count * 2 + 0x100) & ~0xFFu;
    }
    return keys;
}
double hit_rate(uint32_t layout, bool two_way, Memo::Why* why) {
    Memo memo;
    memo.set_two_way(two_way);
    const auto keys = title_keys(layout);
    uint64_t hits = 0, looks = 0;
    for (int frame = 0; frame < 101; ++frame) {
        for (const auto& k : keys) {
            Range r;
            const bool hit = memo.find(k.indices, k.count, 0, 0, 7, r);
            if (hit) test::require(r.lo == k.indices && r.hi == k.count, "a hit returns that key's range");
            else memo.put(k.indices, k.count, 0, 0, 7, Range{k.indices, k.count});
            if (frame != 0) hits += hit, ++looks;  // frame 0 fills
        }
        if (frame == 0) memo.take_why();
    }
    *why = memo.take_why();
    return double(hits) / double(looks);
}

// 20 address layouts, so the figure is not one lucky hash placement. 600 ranges in 4096 sets leave about two sets
// with three of them (which then miss every frame), so 2 ways give ~99 %, not 100 %.
void test_title_shape() {
    double off_sum = 0, on_sum = 0, on_min = 1;
    constexpr int kLayouts = 20;
    for (int i = 0; i < kLayouts; ++i) {
        Memo::Why off{}, on{};
        const double r_off = hit_rate(1000 + i, false, &off), r_on = hit_rate(1000 + i, true, &on);
        off_sum += r_off, on_sum += r_on, on_min = std::min(on_min, r_on);
        test::require(off.collide > 0 && off.fresh == 0 && off.gen == 0 && off.base == 0,
                      "word off: every repeat miss is a collision");
        test::require(on.gen == 0 && on.base == 0, "word 2: no other miss reason appears");
    }
    std::printf("hit rate over %d layouts: off %.4f on %.4f (on min %.4f)\n", kLayouts, off_sum / kLayouts,
                on_sum / kLayouts, on_min);
    test::require(off_sum / kLayouts > 0.45 && off_sum / kLayouts < 0.65,
                  "word off: the direct-mapped table loses over a third to collisions");
    test::require(on_sum / kLayouts >= 0.985 && on_min >= 0.965, "word 2: ~99 % hits for 600 keys");
}

void test_reasons(bool two_way) {
    Memo memo;
    memo.set_two_way(two_way);
    Range r;
    const auto expect = [&](uint64_t fresh, uint64_t collide, uint64_t gen, uint64_t base, const char* what) {
        const auto w = memo.take_why();
        test::require(w.fresh == fresh && w.collide == collide && w.gen == gen && w.base == base, what);
    };
    test::require(!memo.find(0x1000, 30, 0, 0, 1, r), "empty: miss");
    expect(1, 0, 0, 0, "empty set: new");
    memo.put(0x1000, 30, 0, 0, 1, {1, 2});
    test::require(memo.find(0x1000, 30, 0, 0, 1, r) && r.lo == 1 && r.hi == 2, "hit");
    expect(0, 0, 0, 0, "a hit counts no reason");
    test::require(!memo.find(0x1000, 30, 0, 0, 2, r), "generation bump misses");
    expect(0, 0, 1, 0, "same indices + count, other generation: gen");
    test::require(!memo.find(0x1000, 30, 0, 4, 1, r), "base change misses");
    expect(0, 0, 0, 1, "other base: base");
    test::require(!memo.find(0x1000, 30, 4, 0, 1, r), "type change misses");
    expect(0, 0, 0, 1, "other type: base");
    test::require(!memo.find(0x1000, 33, 0, 0, 1, r), "count change misses");
    memo.take_why();  // (new or collide: depends on where the count hashes)
    memo.put(0x1000, 30, 0, 0, 2, {3, 4});
    test::require(memo.find(0x1000, 30, 0, 0, 2, r) && r.lo == 3, "the new generation replaced the entry");
    test::require(!memo.find(0x1000, 30, 0, 0, 1, r), "the old generation is gone");
}

// Three keys of one set: the two used last stay.
void test_eviction() {
    Memo memo;
    memo.set_two_way(true);
    std::vector<uint32_t> same;
    for (uint32_t a = 0x1000; same.size() < 3; a += 2)
        if (Memo::set_of(a, 6) == Memo::set_of(0x1000, 6)) same.push_back(a);
    Range r;
    memo.put(same[0], 6, 0, 0, 1, {10, 10});
    memo.put(same[1], 6, 0, 0, 1, {11, 11});
    test::require(memo.find(same[0], 6, 0, 0, 1, r), "way 0 hit: now the most recent");
    memo.put(same[2], 6, 0, 0, 1, {12, 12});
    test::require(memo.find(same[0], 6, 0, 0, 1, r) && r.lo == 10, "the most recently hit way stays");
    test::require(memo.find(same[2], 6, 0, 0, 1, r) && r.lo == 12, "the new key is in");
    test::require(!memo.find(same[1], 6, 0, 0, 1, r), "the other way was replaced");
    memo.take_why();
    test::require(!memo.find(same[1], 6, 0, 0, 1, r), "still out");
    test::require(memo.take_why().collide == 1, "both ways hold other keys: collide");
}

// Any hit equals what the last put of exactly that key stored.
void test_model(bool two_way) {
    Memo memo;
    memo.set_two_way(two_way);
    std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>, uint32_t> model;
    std::mt19937 rng(two_way ? 7 : 3);
    uint64_t hits = 0;
    for (uint32_t i = 0; i < 400000; ++i) {
        const uint32_t indices = 0x2000 + (rng() % 6000) * 4, count = 3 * (1 + rng() % 3), type = rng() % 2,
                       base = rng() % 2, gen = 1 + rng() % 2;
        const auto key = std::make_tuple(indices, count, type, base, gen);
        Range r;
        if (memo.find(indices, count, type, base, gen, r)) {
            const auto it = model.find(key);
            test::require(it != model.end() && it->second == r.lo, "model: a hit is the stored range of that key");
            ++hits;
        } else {
            memo.put(indices, count, type, base, gen, {i, i});
            model[key] = i;
        }
    }
    test::require(hits > 1000, "model: the stream hits");
}
}  // namespace

int main() {
    test_title_shape();
    test_reasons(false);
    test_reasons(true);
    test_eviction();
    test_model(false);
    test_model(true);
    std::puts("scan_memo_test ok");
    return 0;
}

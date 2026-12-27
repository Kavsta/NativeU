// nxrendergrow NWIIU_NX_RENDER_BOUND=1|verify (render_bound.h): bounded
// render-side containers. Synthetic data only.
#include "runtime/gx2_draw_prep.h"
#include "runtime/render_bound.h"
#include "runtime/resident_geometry.h"
#include "test_support.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>

using namespace nwii::runtime;
using drawprep::StreamCache;
using drawprep::StreamKey;

namespace {

using Owner = std::shared_ptr<const std::vector<uint8_t>>;
struct Res {
    int id{};
    explicit operator bool() const { return id != 0; }
};

Owner owner(size_t n, uint8_t v) { return std::make_shared<const std::vector<uint8_t>>(n, v); }

void test_parse() {
    test::require(rbound::parse(nullptr) == rbound::Mode::Off && rbound::parse("") == rbound::Mode::Off &&
                      rbound::parse("0") == rbound::Mode::Off && rbound::parse("2") == rbound::Mode::Off &&
                      rbound::parse("1 ") == rbound::Mode::Off,
                  "unset / empty / 0 / junk = off");
    test::require(rbound::parse("1") == rbound::Mode::On, "1 = on");
    test::require(rbound::parse("verify") == rbound::Mode::Verify, "verify = verify");
}

void test_sweep_orphans_basic() {
    ResidentGeometryCache<Res> cache(1u << 20, 1024);
    std::vector<Owner> keep;
    std::vector<ResidentGeometryCache<Res>::EntryPtr> pending;
    int next = 1;
    for (int i = 0; i < 100; ++i) {
        auto o = owner(64, static_cast<uint8_t>(i));
        auto e = cache.get(o, [&] { return Res{next++}; });
        test::require(e != nullptr, "admitted");
        if (i < 30) keep.push_back(o);          // still referenced by a record
        else if (i < 40) pending.push_back(e);  // a pending command holds the entry
    }
    test::require(cache.size() == 100 && cache.bytes() == 100 * 64, "100 entries before the sweep");
    const auto dry = cache.sweep_orphans(true);
    test::require(dry.entries == 60 && dry.bytes == 60 * 64 && cache.size() == 100,
                  "dry run counts the 60 orphans and keeps them");
    const auto r = cache.sweep_orphans();
    test::require(r.entries == 60 && r.bytes == 60 * 64, "sweep drops the 60 orphans");
    test::require(cache.size() == 40 && cache.bytes() == 40 * 64, "bytes follow the sweep");
    for (const auto& o : keep) {
        bool created = false;
        auto e = cache.get(o, [&] { created = true; return Res{next++}; });
        test::require(e != nullptr && !created, "a referenced owner still hits");
    }
    pending.clear();  // commands submitted: their entries are orphans now
    test::require(cache.sweep_orphans().entries == 10 && cache.size() == 30,
                  "entries freed by their commands go on the next sweep");
    keep.clear();
    test::require(cache.sweep_orphans().entries == 30 && cache.size() == 0 && cache.bytes() == 0,
                  "everything goes once nobody references it");
}

// A record table that keeps the last `live` owners (like PREP-DRAW's idle
// eviction) and a resident cache that sees every owner. 10 000 frames.
size_t feed_resident(bool sweep, size_t& max_size) {
    ResidentGeometryCache<Res> cache(64u << 20, 8192);
    std::deque<Owner> live;
    int next = 1;
    max_size = 0;
    for (uint32_t frame = 1; frame <= 10000; ++frame) {
        for (int k = 0; k < 5; ++k) {
            live.push_back(owner(32, static_cast<uint8_t>(frame)));
            if (live.size() > 50) live.pop_front();
        }
        for (const auto& o : live) cache.get(o, [&] { return Res{next++}; });
        if (sweep && frame % rbound::kSweepFrames == 0) cache.sweep_orphans();
        max_size = std::max(max_size, cache.size());
    }
    return cache.size();
}

void test_resident_flat_over_10000_frames() {
    size_t max_legacy = 0, max_bound = 0;
    const size_t legacy = feed_resident(false, max_legacy);
    const size_t bound = feed_resident(true, max_bound);
    test::require(legacy == 8192, "control: without the sweep the cache fills to its 8192-entry cap");
    test::require(max_bound <= 50 + 5 * rbound::kSweepFrames && bound <= max_bound,
                  "with the sweep the live count stays flat (<= live + one sweep period of new owners)");
}

void test_cap_reset() {
    std::unordered_map<uint64_t, uint8_t> m;
    for (uint64_t i = 0; i < 9; ++i) m[i] = 1;
    test::require(!rbound::cap_reset(m, 10, false) && m.size() == 9, "below the cap: kept");
    m[9] = 1;
    test::require(rbound::cap_reset(m, 10, true) && m.size() == 10, "dry: reports, keeps");
    test::require(rbound::cap_reset(m, 10, false) && m.empty(), "at the cap: reset");
    // the renderer feed: one new stale tag per swap for 10 000 swaps
    size_t max_size = 0;
    for (uint64_t t = 0; t < 10000; ++t) {
        rbound::cap_reset(m, rbound::kStaleCountCap, false);
        ++m[t * 0x9E3779B97F4A7C15ull];
        max_size = std::max(max_size, m.size());
    }
    test::require(max_size <= rbound::kStaleCountCap, "stale counters stay under their cap");
}

StreamKey key_n(uint32_t n) { return StreamKey{0x100000u + n * 64, 16, 0, 34, 2, 0, 0, 0, 4, 4}; }

// One ring-buffer key goes stale per frame (new address each time).
void stale_once(StreamCache& c, const StreamKey& k, uint64_t swap) {
    c.insert(k, std::vector<uint8_t>(64, 1), 111, swap);
    test::require(c.find(k, swap + 1, [] { return uint64_t{222}; }) == nullptr, "rewritten bytes go stale");
}

void test_dynamic_bound() {
    StreamCache legacy;
    StreamCache bound;
    bound.set_dynamic_bound(rbound::kDynamicCap, false);
    size_t max_bound = 0;
    for (uint32_t f = 0; f < 10000; ++f) {
        stale_once(legacy, key_n(f), 2 * f);
        stale_once(bound, key_n(f), 2 * f);
        max_bound = std::max(max_bound, bound.dynamic_size());
    }
    test::require(legacy.dynamic_size() == 10000, "control: the legacy set keeps every key ever stale");
    test::require(max_bound <= rbound::kDynamicCap, "bounded: never more than the cap");
    test::require(bound.dynamic_rotations() > 0, "and it rotated");
    test::require(bound.is_dynamic(key_n(9999)) && bound.is_dynamic(key_n(9999 - 1000)),
                  "recent stale keys stay dynamic");
    test::require(!bound.is_dynamic(key_n(0)), "the oldest key has aged out");
    // a key still in use is refreshed (moves to the current generation)
    StreamCache hot;
    hot.set_dynamic_bound(8, false);
    stale_once(hot, key_n(0), 0);
    for (uint32_t f = 1; f < 100; ++f) {
        stale_once(hot, key_n(f), 2 * f);
        test::require(hot.is_dynamic(key_n(0)), "a key that is checked keeps its dynamic mark");
    }
    test::require(hot.dynamic_size() <= 8, "the small cap holds too");
}

void test_dynamic_verify() {
    StreamCache v;
    v.set_dynamic_bound(4, true);
    stale_once(v, key_n(0), 0);
    for (uint32_t f = 1; f < 10; ++f) stale_once(v, key_n(f), 2 * f);  // key 0 ages out of the bounded set
    test::require(v.dynamic_size() == 10 && v.is_dynamic(key_n(0)), "verify: the legacy set decides");
    // key 0 cached again, verified this swap, then reused in the same swap
    v.insert(key_n(0), std::vector<uint8_t>(64, 1), 333, 100);
    int sigs = 0;
    test::require(v.find(key_n(0), 100, [&] { ++sigs; return uint64_t{333}; }) != nullptr && sigs == 1,
                  "legacy: dynamic key re-verified on every use");
    test::require(v.stats().dyn_disagree == 1 && v.stats().dyn_unsafe == 0,
                  "verify: the bounded set would have skipped it, bytes unchanged");
    test::require(v.find(key_n(0), 100, [&] { ++sigs; return uint64_t{444}; }) == nullptr && sigs == 2,
                  "legacy: same-swap rewrite caught");
    test::require(v.stats().dyn_unsafe == 1, "verify: that one would have been a stale reuse");
}

}  // namespace

int main() {
    test_parse();
    test_sweep_orphans_basic();
    test_resident_flat_over_10000_frames();
    test_cap_reset();
    test_dynamic_bound();
    test_dynamic_verify();
    std::puts("PASS: render_bound_test");
    return 0;
}

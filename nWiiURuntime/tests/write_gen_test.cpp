// nxgen (write_gen.h): generation map, retained-copy store, signature memo,
// generation-keyed texture validation and the snapshot equivalence model, on
// synthetic data. The hook side (every write path bumps) is write_gen_hooks_test.
#undef NDEBUG
#include "runtime/write_gen.h"
#include "runtime/gx2_texture_signature.h"
#include "runtime/render_thread.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <thread>
#include <vector>

namespace {
using namespace nwii::runtime;
namespace rt = nwii::runtime::rthread;

void test_parse() {
    auto c = wgen::parse(nullptr, nullptr, nullptr, nullptr, nullptr);
    test::require(!c.on() && !c.has(wgen::kIndex), "both words unset = off");
    c = wgen::parse("1", nullptr, nullptr, nullptr, nullptr);
    test::require(c.fast && !c.verify && c.kinds == wgen::kDefaultFastKinds && c.store_mb == 16 &&
                      c.min_bytes == 256,
                  "fast default kinds index,vertex,tex,span; 16 MiB; 256 B");
    test::require(!c.has(wgen::kUblock), "ublock is opt-in in fast mode");
    c = wgen::parse(nullptr, "1", nullptr, nullptr, nullptr);
    test::require(!c.fast && c.verify && c.kinds == wgen::kAllKinds, "verify default = all kinds");
    c = wgen::parse("1", "1", "ublock,tex", "4", "1024");
    test::require(c.fast && c.verify && c.kinds == (wgen::bit(wgen::kUblock) | wgen::bit(wgen::kTexture)) &&
                      c.store_mb == 4 && c.min_bytes == 1024,
                  "explicit kinds / MiB / min");
    test::require(wgen::parse("1", nullptr, "all", nullptr, nullptr).kinds == wgen::kAllKinds, "all");
    test::require(wgen::parse("1", nullptr, "", nullptr, nullptr).kinds == 0, "empty list = nothing");
    test::require(!wgen::parse("2", "x", nullptr, nullptr, nullptr).on() &&
                      !wgen::parse("10", "", nullptr, nullptr, nullptr).on(),
                  "only exactly 1 enables");
    test::require(wgen::parse("1", nullptr, nullptr, "0", "1").store_mb == 1 &&
                      wgen::parse("1", nullptr, nullptr, "9999", "x").store_mb == 256 &&
                      wgen::parse("1", nullptr, nullptr, nullptr, "x").min_bytes == 256,
                  "MiB clamped, junk = default");
}

void test_map_basic() {
    wgen::Map m;
    const uint32_t g0 = m.range_gen(0x10000000, 0x3000);
    test::require(g0 == 0, "never written = 0");
    const uint32_t g1 = m.bump(0x10001000, 0x10, wgen::kSrcDcFlush);
    test::require(g1 > 0 && m.range_gen(0x10000000, 0x3000) == g1, "a bump inside the range moves it");
    test::require(m.range_gen(0x10000000, 0x1000) == 0 && m.range_gen(0x10002000, 0x1000) == 0,
                  "neighbour pages untouched");
    // straddling a page boundary: both pages
    const uint32_t g2 = m.bump(0x10002FFF, 2, wgen::kSrcGx2Inval);
    test::require(m.range_gen(0x10002000, 1) == g2 && m.range_gen(0x10003000, 1) == g2,
                  "straddling write bumps both pages");
    test::require(m.range_gen(0x10003FFF, 1) == g2 && m.range_gen(0x10004000, 4) == 0, "only those two");
    // size 0 is not a write
    const uint32_t before = m.now();
    m.bump(0x20000000, 0, wgen::kSrcDcFlush);
    test::require(m.now() == before && m.range_gen(0x20000000, 4) == 0, "size 0 = no bump");
    // top of the address space does not wrap
    const uint32_t g3 = m.bump(0xFFFFF000, 0x2000, wgen::kSrcMemWrite);
    test::require(m.range_gen(0xFFFFFFF0, 0x10) == g3 && m.range_gen(0, 0x1000) == 0,
                  "a range past 2^32 is clipped, page 0 untouched");
    // bump_all moves every range, including never-written ones
    const uint32_t ga = m.bump_all(wgen::kSrcGx2InvalAll);
    test::require(m.range_gen(0x30000000, 0x100) == ga && m.range_gen(0x10001000, 4) == ga,
                  "GX2Invalidate without a range moves everything");
    const uint32_t g4 = m.bump(0x10001000, 4, wgen::kSrcDcFlush);
    test::require(m.range_gen(0x10001000, 4) == g4 && m.range_gen(0x30000000, 4) == ga,
                  "later page bumps still order after bump_all");
    test::require(m.bumps(wgen::kSrcDcFlush) == 2 && m.bumps(wgen::kSrcGx2InvalAll) == 1,
                  "bump counts per source");
    test::require(m.usable(), "fresh clock usable");
    m.set_clock_for_test(wgen::Map::kLimit);
    test::require(!m.usable(), "worn-out clock disables reuse");
}

void test_map_clock_never_wraps() {
    // A worn clock stays worn: without the stop at kLimit, 2^28 more bumps wrap the u32 clock,
    // usable() turns true again and pages keep generations no new bump can raise (stale reuse).
    wgen::Map m;
    m.set_clock_for_test(wgen::Map::kLimit - 2);
    const uint32_t g1 = m.bump(0x10001000, 4, wgen::kSrcDcFlush);
    test::require(g1 == wgen::Map::kLimit - 1 && m.usable(), "last usable generation");
    for (int i = 0; i < 1000; ++i) {
        const uint32_t g = (i & 1) ? m.bump_all(wgen::kSrcGx2InvalAll) : m.bump(0x10001000, 4, wgen::kSrcDcFlush);
        test::require(g == wgen::Map::kLimit, "bumps past the limit return the limit");
    }
    test::require(m.now() == wgen::Map::kLimit && !m.usable(), "clock stops at the limit");
    test::require(m.range_gen(0x10001000, 4) >= wgen::Map::kLimit, "pages hold the worn generation");
    // concurrent bumps at the limit stay worn
    wgen::Map c;
    c.set_clock_for_test(wgen::Map::kLimit - 100);
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; ++t)
        ts.emplace_back([&c] { for (int i = 0; i < 50000; ++i) c.bump(0x10003000, 4, wgen::kSrcDcFlush); });
    for (auto& t : ts) t.join();
    test::require(!c.usable() && c.now() >= wgen::Map::kLimit && c.now() < wgen::Map::kLimit + 64,
                  "concurrent bumps cannot push a worn clock toward the wrap");
}

void test_map_concurrent() {
    // concurrent bumps and readers: a page generation never goes backwards
    // and every reader sees a value <= the clock (TSan-clean: atomics only)
    wgen::Map m;
    std::atomic<bool> stop{false};
    std::atomic<int> backwards{0};
    std::vector<std::thread> writers;
    for (int t = 0; t < 3; ++t) {
        writers.emplace_back([&, t] {
            std::mt19937 rng(t + 1);
            for (int i = 0; i < 20000; ++i)
                m.bump(0x10000000 + (rng() % 64) * 0x800, 0x1000, wgen::kSrcDcFlush);
        });
    }
    std::thread reader([&] {
        std::array<uint32_t, 33> last{};
        while (!stop.load()) {
            for (uint32_t p = 0; p < 33; ++p) {
                const uint32_t g = m.range_gen(0x10000000 + p * 0x1000, 1);
                if (g < last[p]) backwards.fetch_add(1);
                if (g > m.now()) backwards.fetch_add(1);
                last[p] = g;
            }
        }
    });
    for (auto& w : writers) w.join();
    stop = true;
    reader.join();
    test::require(backwards.load() == 0, "page generations are monotonic under concurrent bumps");
    test::require(m.bumps(wgen::kSrcDcFlush) == 60000, "every concurrent bump counted");
}

// The store on one thread: hit on an unchanged generation, a NEW block when it
// moves (queued commands keep the old bytes), recycling only after completion.
void test_store_rules() {
    std::vector<uint8_t> guest(1 << 16);
    for (size_t i = 0; i < guest.size(); ++i) guest[i] = static_cast<uint8_t>(i * 7);
    std::vector<uint8_t> storage(64 * 1024);
    wgen::Store store(storage.data(), storage.size(), 1000);
    const auto copy_at = [&](uint32_t addr, uint32_t size) {
        return [&, addr, size](uint8_t* d) { std::memcpy(d, guest.data() + (addr - 0x10000000), size); };
    };
    bool hit = false, bad = false;
    const uint32_t a = 0x10000100;
    uint64_t o1 = store.get(a, 600, 5, /*ticket*/ 1, /*completed*/ 0, false, copy_at(a, 600), &hit, &bad);
    test::require(o1 != wgen::Store::kMiss && !hit && o1 >= 1000, "first use fills (offset from the view base)");
    test::require(std::memcmp(store.bytes_at(o1), guest.data() + 0x100, 600) == 0, "block holds the bytes");
    uint64_t o2 = store.get(a, 600, 5, 2, 0, false, copy_at(a, 600), &hit, &bad);
    test::require(o2 == o1 && hit, "same generation = same block, no copy");
    // generation moved: new block; the old one stays intact for ticket 2
    guest[0x100] ^= 0xFF;
    uint64_t o3 = store.get(a, 600, 6, 3, 0, false, copy_at(a, 600), &hit, &bad);
    test::require(o3 != o1 && !hit && store.bytes_at(o3)[0] == guest[0x100] &&
                      store.bytes_at(o1)[0] != guest[0x100],
                  "changed generation: new block, the queued command's block untouched");
    // the old block (last ticket 2) is reusable only once ticket 2 completed
    const uint32_t b = 0x10001000;
    uint64_t o4 = store.get(b, 1000, 1, 4, /*completed*/ 1, false, copy_at(b, 1000), &hit, &bad);
    test::require(o4 != o1, "retired block not reused while its last command is queued");
    const uint32_t c = 0x10002000;
    uint64_t o5 = store.get(c, 1000, 1, 5, /*completed*/ 2, false, copy_at(c, 1000), &hit, &bad);
    test::require(o5 == o1, "retired block recycled after its last ticket completed");
    // sizes: < 256 ok (class 0), > 1 MiB miss, address 0 miss
    test::require(wgen::Store::size_class(1) == 0 && wgen::Store::size_class(256) == 0 &&
                      wgen::Store::size_class(257) == 1 && wgen::Store::size_class(1u << 20) == 12 &&
                      wgen::Store::size_class((1u << 20) + 1) == -1,
                  "size classes 256 B .. 1 MiB");
    test::require(store.get(0, 300, 1, 6, 5, false, copy_at(0x10000000, 300), &hit, &bad) ==
                      wgen::Store::kMiss,
                  "address 0 never cached");
    // a faulting copy: miss, nothing mapped for that key
    const size_t mapped = store.mapped();
    const uint64_t f = store.get(0x10003000, 512, 1, 7, 5, false,
                                 [](uint8_t*) { throw std::runtime_error("fault"); }, &hit, &bad);
    test::require(f == wgen::Store::kMiss && store.mapped() == mapped && store.stats().faults == 1,
                  "a fault is a miss and maps nothing");
}

void test_store_verify() {
    std::vector<uint8_t> guest(4096, 0x11);
    std::vector<uint8_t> storage(16 * 1024);
    wgen::Store store(storage.data(), storage.size(), 0);
    const auto copy = [&](uint8_t* d) { std::memcpy(d, guest.data(), 512); };
    bool hit = false, bad = false;
    store.get(0x20000000, 512, 9, 1, 0, true, copy, &hit, &bad);
    store.get(0x20000000, 512, 9, 2, 0, true, copy, &hit, &bad);
    test::require(hit && !bad && store.stats().checked == 1 && store.stats().bad == 0,
                  "verify: an equal reuse is checked and served");
    guest[17] = 0x22;  // a write with NO notification (generation unchanged)
    const uint64_t o = store.get(0x20000000, 512, 9, 3, 0, true, copy, &hit, &bad);
    test::require(!hit && bad && store.stats().bad == 1 && store.bytes_at(o)[17] == 0x22,
                  "verify catches a write without a flush and serves the fresh bytes");
    // without verify the same unnotified write is served stale (why verify exists)
    guest[18] = 0x33;
    const uint64_t o2 = store.get(0x20000000, 512, 9, 4, 0, false, copy, &hit, &bad);
    test::require(hit && store.bytes_at(o2)[18] == 0x11, "fast without verify trusts the generation");
}

void test_store_drain_and_idle() {
    std::vector<uint8_t> guest(1 << 20, 1);
    std::vector<uint8_t> storage(8 * 1024);  // room for 8 x 1 KiB
    wgen::Store store(storage.data(), storage.size(), 0);
    bool hit = false, bad = false;
    const auto copy = [&](uint8_t* d) { std::memcpy(d, guest.data(), 1024); };
    for (uint32_t i = 0; i < 8; ++i)
        test::require(store.get(0x10000000 + i * 0x1000, 1024, 1, 10 + i, 0, false, copy, &hit, &bad) !=
                          wgen::Store::kMiss,
                      "fills while there is room");
    test::require(store.get(0x10100000, 1024, 1, 20, 0, false, copy, &hit, &bad) == wgen::Store::kMiss &&
                      store.draining(),
                  "full: miss and start draining");
    test::require(store.get(0x10000000, 1024, 1, 21, 0, false, copy, &hit, &bad) != wgen::Store::kMiss && hit,
                  "hits still served while draining");
    test::require(store.get(0x10200000, 1024, 1, 22, 0, false, copy, &hit, &bad) == wgen::Store::kMiss,
                  "no new fills while draining");
    store.end_frame(/*completed*/ 5);
    test::require(store.draining() && store.mapped() == 0, "keys unmapped, waits for in-flight tickets");
    store.end_frame(/*completed*/ 22);
    test::require(!store.draining() && store.used_bytes() == 0 && store.stats().resets == 1,
                  "reset once every referencing command completed");
    // idle keys are unmapped after kIdleFrames swaps
    store.get(0x10000000, 1024, 1, 30, 22, false, copy, &hit, &bad);
    store.end_frame(30);
    test::require(store.mapped() == 1, "a key used this frame stays mapped");
    for (uint32_t f = 0; f < wgen::Store::kIdleFrames; ++f) store.end_frame(30);
    test::require(store.mapped() == 0, "unused keys unmapped");
}

// nximport NWIIU_NX_GEN_SHIFT: in-place (backward-shift) deletion against the
// rebuilding table. Random gets over a small, collision-heavy key set with
// generation moves, faulting copies, drains and idle sweeps (small table: many
// wrapped clusters). After every step: same hit / miss / bad, same served
// bytes, same mapped count and stats, and every key reachable (no broken probe
// chain). Offsets may differ (retire order follows slot order).
void test_store_shift_erase() {
    std::vector<uint8_t> guest(1 << 18);
    for (size_t i = 0; i < guest.size(); ++i) guest[i] = static_cast<uint8_t>(i * 13 + (i >> 9));
    uint64_t rng = 0x9E3779B97F4A7C15ull;
    const auto next = [&] {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return rng;
    };
    size_t steps = 0, sweeps = 0, erased_mid = 0;
    for (int round = 0; round < 12; ++round) {
        std::vector<uint8_t> sa(96 * 1024), sb(96 * 1024);
        wgen::Store rebuild(sa.data(), sa.size(), 0, 64), shift(sb.data(), sb.size(), 0, 64);
        shift.set_shift_erase(true);
        std::vector<uint32_t> gens(48, 1);
        uint64_t ticket = 1, completed = 0;
        for (int i = 0; i < 3000; ++i, ++steps) {
            const uint64_t r = next();
            const uint32_t k = static_cast<uint32_t>(r % gens.size());
            if ((r >> 8) % 23 == 0) {
                completed = ticket - (r >> 16) % 4;
                rebuild.end_frame(completed);
                shift.end_frame(completed);
                ++sweeps;
            } else if ((r >> 8) % 11 == 0) {
                ++gens[k];
                guest[k * 0x1000 + 5] ^= 0x5A;
            } else {
                const uint32_t addr = 0x10000000 + k * 0x1000;
                const uint32_t size = 200u << ((r >> 20) % 4);
                const bool fault = (r >> 24) % 29 == 0;
                const bool verify = (r >> 28) % 5 == 0;
                const auto copy = [&](uint8_t* d) {
                    if (fault) throw std::runtime_error("fault");
                    std::memcpy(d, guest.data() + k * 0x1000, size);
                };
                bool h1 = false, b1 = false, h2 = false, b2 = false;
                const uint64_t o1 = rebuild.get(addr, size, gens[k], ticket, completed, verify, copy, &h1, &b1);
                const uint64_t o2 = shift.get(addr, size, gens[k], ticket, completed, verify, copy, &h2, &b2);
                ++ticket;
                test::require((o1 == wgen::Store::kMiss) == (o2 == wgen::Store::kMiss) && h1 == h2 && b1 == b2,
                              "shift erase: same hit / miss / bad as the rebuilding table");
                if (o1 != wgen::Store::kMiss)
                    test::require(std::memcmp(rebuild.bytes_at(o1), shift.bytes_at(o2), size) == 0,
                                  "shift erase: same served bytes");
                if (fault) ++erased_mid;
            }
            test::require(rebuild.mapped() == shift.mapped() && rebuild.draining() == shift.draining() &&
                              shift.table_consistent() && rebuild.table_consistent(),
                          "shift erase: same mapped keys, every key reachable");
            const auto& x = rebuild.stats();
            const auto& y = shift.stats();
            test::require(x.hits == y.hits && x.fills == y.fills && x.misses == y.misses && x.faults == y.faults &&
                              x.refills == y.refills && x.resets == y.resets && x.bad == y.bad,
                          "shift erase: same stats");
        }
    }
    test::require(sweeps > 100 && erased_mid > 50, "shift erase: sweeps and mid-frame erases exercised");
    test::require(wgen::parse(nullptr, nullptr, nullptr, nullptr, nullptr).shift_erase == false,
                  "NWIIU_NX_GEN_SHIFT default off");
    std::printf("write_gen shift erase: %zu steps, %zu sweeps, %zu faulting fills\n", steps, sweeps, erased_mid);
}

// The render thread reads block bytes through its SnapView exactly like
// arena copies (blocks in the arena's unmanaged tail).
void test_store_through_snapview() {
    rt::SnapArena arena(4096, 8192);
    wgen::Store store(arena.extra(), arena.extra_size(), arena.extra_offset());
    std::vector<uint8_t> guest(1024);
    for (size_t i = 0; i < guest.size(); ++i) guest[i] = static_cast<uint8_t>(i);
    bool hit = false, bad = false;
    const uint64_t off = store.get(0x30000000, 1024, 3, 1, 0, false,
                                   [&](uint8_t* d) { std::memcpy(d, guest.data(), 1024); }, &hit, &bad);
    const rt::SnapRange r{0x30000000, 1024, off};
    const rt::SnapView view(&r, 1, arena.base());
    const uint8_t* p = view.find(0x30000010, 16);
    test::require(p != nullptr && std::memcmp(p, guest.data() + 0x10, 16) == 0,
                  "SnapView serves store bytes through the arena base");
}

void test_sig_memo_and_gen_signature() {
    wgen::SigMemo memo(64);
    wgen::KindCounters c;
    uint64_t computed = 0;
    uint64_t value = 42;
    const auto compute = [&] {
        ++computed;
        return value;
    };
    // fast: first computes, second reuses
    test::require(wgen::gen_signature(memo, 0x1000, 64, 7, true, true, false, wgen::kSpan, c, compute) == 42 &&
                      computed == 1,
                  "first signature computed");
    test::require(wgen::gen_signature(memo, 0x1000, 64, 7, true, true, false, wgen::kSpan, c, compute) == 42 &&
                      computed == 1 && c.reuse[wgen::kSpan] == 1,
                  "unchanged generation reuses without hashing");
    value = 43;
    test::require(wgen::gen_signature(memo, 0x1000, 64, 8, true, true, false, wgen::kSpan, c, compute) == 43 &&
                      computed == 2,
                  "moved generation re-hashes");
    // unknown (bumped after the command's capture): hashed, not memoised
    value = 44;
    test::require(wgen::gen_signature(memo, 0x1000, 64, 9, false, true, false, wgen::kSpan, c, compute) == 44 &&
                      computed == 3,
                  "unknown generation hashes");
    test::require(wgen::gen_signature(memo, 0x1000, 64, 9, true, true, false, wgen::kSpan, c, compute) == 44 &&
                      computed == 4,
                  "an unknown result was not memoised");
    // verify: hashes even when reusable; a different hash is a mismatch and the fresh one wins
    value = 45;  // bytes changed, generation did not (unnotified write)
    bool bad = false;
    test::require(wgen::gen_signature(memo, 0x1000, 64, 9, true, true, true, wgen::kSpan, c, compute, &bad) == 45 &&
                      bad && c.bad[wgen::kSpan] == 1 && c.checked[wgen::kSpan] == 1,
                  "verify catches the stale signature and returns the fresh one");
    // other sizes / addresses are other keys
    uint64_t sig = 0;
    test::require(!memo.find(0x1000, 32, 9, sig) && !memo.find(0x2000, 64, 9, sig) &&
                      memo.find(0x1000, 64, 9, sig) && sig == 45,
                  "memo keyed by (address, size, generation)");
    memo.clear();
    test::require(!memo.find(0x1000, 64, 9, sig), "clear");
    // two-way sets: many keys evict, never return a wrong signature
    for (uint32_t i = 0; i < 1000; ++i) memo.put(0x4000 + i * 64, 64, i, i * 3);
    for (uint32_t i = 0; i < 1000; ++i)
        if (memo.find(0x4000 + i * 64, 64, i, sig)) test::require(sig == i * 3, "never a wrong signature");
}

void test_texture_gen_validation() {
    TextureSignatureState st;
    wgen::KindCounters c;
    uint64_t sig = 100, computed = 0;
    const auto compute = [&] {
        ++computed;
        return sig;
    };
    test::require(validate_texture_signature_gen(st, 1, 5, true, false, c, compute) == TextureValidation::first,
                  "first check records");
    test::require(validate_texture_signature_gen(st, 1, 5, true, false, c, compute) == TextureValidation::skip,
                  "once-per-swap gate kept");
    test::require(validate_texture_signature_gen(st, 2, 5, true, false, c, compute) ==
                          TextureValidation::unchanged &&
                      computed == 1,
                  "unchanged generation: unchanged without hashing");
    sig = 101;
    test::require(validate_texture_signature_gen(st, 3, 6, true, false, c, compute) == TextureValidation::changed &&
                      computed == 2,
                  "moved generation + new content = changed");
    texture_signature_invalidate(st);
    test::require(validate_texture_signature_gen(st, 3, 6, true, false, c, compute) ==
                          TextureValidation::unchanged &&
                      computed == 2,
                  "a forced check with the same generation is still a reuse");
    // verify: an unnotified rewrite is caught and reported changed
    sig = 102;
    bool bad = false;
    test::require(validate_texture_signature_gen(st, 4, 6, true, true, c, compute, &bad) ==
                          TextureValidation::changed &&
                      bad && c.bad[wgen::kTexture] == 1,
                  "verify: stale reuse caught, texture refreshed");
    // verify-only (not fast): never reuses, still counts
    TextureSignatureState s2;
    wgen::KindCounters c2;
    computed = 0;
    validate_texture_signature_gen(s2, 1, 3, false, true, c2, compute);
    validate_texture_signature_gen(s2, 2, 3, false, true, c2, compute);
    test::require(computed == 2 && c2.checked[wgen::kTexture] == 1 && c2.bad[wgen::kTexture] == 0 &&
                      c2.reuse[wgen::kTexture] == 0,
                  "verify-only hashes every time and compares");
}

// Snapshot equivalence model: random guest writes, notifications and draws.
// Skip mode (store, fast) equals copy mode whenever every write is followed by
// a notification before the next draw; verify catches a draw after a write
// with no notification.
void test_snapshot_equivalence() {
    constexpr uint32_t kBase = 0x10000000, kBytes = 64 * 1024;
    for (int seed = 1; seed <= 40; ++seed) {
        std::mt19937 rng(seed);
        std::vector<uint8_t> guest(kBytes);
        for (auto& b : guest) b = static_cast<uint8_t>(rng());
        wgen::Map map;
        std::vector<uint8_t> storage(256 * 1024);
        wgen::Store fast(storage.data(), storage.size(), 0);
        std::vector<uint8_t> vstorage(256 * 1024);
        wgen::Store verify(vstorage.data(), vstorage.size(), 0);
        const bool drop_notes = seed % 4 == 0;  // some seeds forget flushes
        uint64_t ticket = 0, stale_served = 0, caught = 0, pending_unnotified = 0;
        for (int step = 0; step < 3000; ++step) {
            const uint32_t r = rng() % 10;
            if (r < 4) {  // guest write + (usually) a flush
                const uint32_t at = rng() % (kBytes - 512), n = 1 + rng() % 512;
                for (uint32_t i = 0; i < n; ++i) guest[at + i] = static_cast<uint8_t>(rng());
                if (drop_notes && rng() % 3 == 0) {
                    ++pending_unnotified;
                } else {
                    map.bump(kBase + at, n, wgen::kSrcDcFlush);
                }
            } else {  // a draw reads one of 16 ranges
                const uint32_t which = rng() % 16;
                const uint32_t at = which * 4096, n = 256 + (which * 97) % 3000;
                ++ticket;
                const uint32_t gen = map.range_gen(kBase + at, n);
                const auto copy = [&](uint8_t* d) { std::memcpy(d, guest.data() + at, n); };
                bool hit = false, bad = false;
                const uint64_t off = fast.get(kBase + at, n, gen, ticket, ticket - 1, false, copy, &hit, &bad);
                test::require(off != wgen::Store::kMiss, "store big enough for the model");
                const bool equal = std::memcmp(fast.bytes_at(off), guest.data() + at, n) == 0;
                if (!equal) ++stale_served;
                bool vhit = false, vbad = false;
                const uint64_t voff = verify.get(kBase + at, n, gen, ticket, ticket - 1, true, copy, &vhit, &vbad);
                test::require(std::memcmp(verify.bytes_at(voff), guest.data() + at, n) == 0,
                              "fast+verify always serves the current bytes");
                if (vbad) ++caught;
                if (!drop_notes) test::require(equal, "with every write notified, skip mode == copy mode");
            }
            if (step % 200 == 199) {
                fast.end_frame(ticket);
                verify.end_frame(ticket);
            }
        }
        if (drop_notes) {
            test::require(pending_unnotified > 0, "model dropped some notifications");
            test::require(stale_served == 0 || caught > 0, "a stale reuse is always visible to verify");
        }
    }
}
}  // namespace

int main() {
    test_parse();
    test_map_basic();
    test_map_clock_never_wraps();
    test_map_concurrent();
    test_store_rules();
    test_store_verify();
    test_store_drain_and_idle();
    test_store_shift_erase();
    test_store_through_snapview();
    test_sig_memo_and_gen_signature();
    test_texture_gen_validation();
    test_snapshot_equivalence();
    std::puts("write_gen_test ok");
    return 0;
}

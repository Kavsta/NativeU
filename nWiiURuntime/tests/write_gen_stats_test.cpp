// nxcapdiet commit 2: wgen::Map bump statistics as per-thread plain counters
// (default) vs the old atomic read-modify-write counters (NWIIU_NX_GEN_STATS=atomic).
// The "nxgen:" counters (bumps per source, pages bumped) of a 3-thread synthetic
// run are equal in both modes and equal the expected totals; generations, the
// clock and page raises are unchanged. Run under TSan too (concurrent readers).
#include "runtime/write_gen.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <memory>
#include <thread>
#include <vector>

namespace wgen = nwii::runtime::wgen;

namespace {
struct Totals {
    std::array<uint64_t, wgen::kSources> bumps{};
    uint64_t pages{};
    uint32_t clock{};
    std::vector<uint32_t> gens;  // range_gen of a probe grid
    bool operator==(const Totals&) const = default;
};

// Deterministic per-thread work (seeded by the thread index); returns the expected
// per-source bump count and pages of that thread into `want`.
void work(wgen::Map& m, uint32_t t, Totals& want) {
    uint32_t s = 0x9e3779b9u * (t + 1);
    const auto rng = [&] { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; };
    for (int i = 0; i < 20000; ++i) {
        const uint32_t pick = rng() % 10;
        const auto src = static_cast<wgen::Source>(rng() % wgen::kSources);
        if (pick < 7) {
            const uint32_t addr = 0x10000000u + (rng() % 512) * 0x400;
            const uint32_t size = 1 + rng() % 0x3000;
            m.bump(addr, size, src);
            ++want.bumps[src];
            want.pages += ((uint64_t{addr} + size - 1) >> 12) - (addr >> 12) + 1;
        } else if (pick < 8) {
            m.bump_all(src);
            ++want.bumps[src];
        } else if (pick < 9) {
            m.count_only(src);
            ++want.bumps[src];
        } else {
            m.bump(0x20000000u, 0, src);  // size 0: nothing counted
        }
    }
}

Totals run(bool atomic_stats, bool with_reader) {
    wgen::Map m;
    m.set_stats_mode_for_test(atomic_stats ? wgen::StatsMode::atomic : wgen::StatsMode::per_thread);
    std::array<Totals, 3> want{};
    std::atomic<bool> stop{false};
    std::thread reader;
    if (with_reader) {  // the swap-side reader runs while bumps land (TSan: no race)
        reader = std::thread([&] {
            uint64_t sink = 0;
            while (!stop.load()) {
                for (uint32_t i = 0; i < wgen::kSources; ++i) sink += m.bumps(static_cast<wgen::Source>(i));
                sink += m.pages_bumped();
            }
            if (sink == 1) std::puts("");
        });
    }
    std::vector<std::thread> threads;
    for (uint32_t t = 0; t < 3; ++t) threads.emplace_back([&, t] { work(m, t, want[t]); });
    for (auto& th : threads) th.join();
    stop = true;
    if (reader.joinable()) reader.join();
    Totals expect;
    for (const auto& w : want) {
        for (uint32_t i = 0; i < wgen::kSources; ++i) expect.bumps[i] += w.bumps[i];
        expect.pages += w.pages;
    }
    Totals got;
    for (uint32_t i = 0; i < wgen::kSources; ++i) got.bumps[i] = m.bumps(static_cast<wgen::Source>(i));
    got.pages = m.pages_bumped();
    test::require(got.bumps == expect.bumps && got.pages == expect.pages, "counters equal the expected totals");
    got.clock = m.now();
    for (uint32_t p = 0; p < 1024; p += 7) got.gens.push_back(m.range_gen(0x10000000u + p * 0x1000, 1) != 0);
    return got;
}
}  // namespace

// nxswhd49: the fast TLS slot path (NWIIU_NX_FAST_TLS=1) gives the same totals; enabled last (process-wide).
static void test_fast_slot_equal() {
    const Totals plain = run(false, false);
    test::require(wgen::enable_fast_stats(), "fast stat slot allocated");
    test::require(wgen::fast_stat_slot().load() >= 0, "slot armed");
    const Totals fast = run(false, true);
    test::require(plain.bumps == fast.bumps && plain.pages == fast.pages, "fast slot: same totals (3 threads + reader)");
    test::require(plain.gens == fast.gens, "fast slot: same pages raised");
    wgen::Map m;
    m.set_stats_mode_for_test(wgen::StatsMode::per_thread);
    m.bump(0x1000, 1, wgen::kSrcDcFlush);
    test::require(m.bumps(wgen::kSrcDcFlush) == 1, "fast slot: own bump visible at once");
}

static void test_modes_equal() {
    const Totals a = run(true, false), b = run(false, false);
    test::require(a.bumps == b.bumps && a.pages == b.pages, "per-thread counters equal the atomic ones (3 threads)");
    test::require(a.clock == b.clock, "same clock (every bump still takes one generation)");
    test::require(a.gens == b.gens, "same pages raised");
    run(false, true);  // concurrent reader: TSan-clean, totals still exact after join
}

static void test_same_thread_exact() {
    wgen::Map m;
    m.set_stats_mode_for_test(wgen::StatsMode::per_thread);
    for (int i = 0; i < 5; ++i) {
        m.bump(0x1000, 0x2000, wgen::kSrcDcFlush);
        test::require(m.bumps(wgen::kSrcDcFlush) == uint64_t(i + 1), "a bump is visible to its own thread at once");
    }
    test::require(m.pages_bumped() == 10, "pages counted");
}

static void test_two_maps_one_thread() {
    // a thread alternating between maps, and a map re-created at the same address
    auto a = std::make_unique<wgen::Map>(), b = std::make_unique<wgen::Map>();
    for (int i = 0; i < 100; ++i) {
        a->bump(0, 1, wgen::kSrcMemWrite);
        b->bump(0, 1, wgen::kSrcFs);
        b->bump(0, 1, wgen::kSrcFs);
    }
    test::require(a->bumps(wgen::kSrcMemWrite) == 100 && a->bumps(wgen::kSrcFs) == 0, "map A counts its own bumps");
    test::require(b->bumps(wgen::kSrcFs) == 200 && b->bumps(wgen::kSrcMemWrite) == 0, "map B counts its own bumps");
    a.reset();
    a = std::make_unique<wgen::Map>();  // may reuse the address: must start at zero
    test::require(a->bumps(wgen::kSrcMemWrite) == 0, "a new map starts at zero");
    a->bump(0, 1, wgen::kSrcMemWrite);
    test::require(a->bumps(wgen::kSrcMemWrite) == 1, "a new map counts from one");
}

static void test_threads_exit() {
    // counts of threads that have exited stay in the sums
    wgen::Map m;
    m.set_stats_mode_for_test(wgen::StatsMode::per_thread);
    for (int r = 0; r < 8; ++r) std::thread([&] { m.bump(0x5000, 4, wgen::kSrcDma); }).join();
    test::require(m.bumps(wgen::kSrcDma) == 8 && m.pages_bumped() == 8, "exited threads' counts kept");
}

static void test_parse() {
    test::require(wgen::parse_stats_mode(nullptr) == wgen::StatsMode::per_thread, "default: per-thread");
    test::require(wgen::parse_stats_mode("atomic") == wgen::StatsMode::atomic, "atomic = the way back");
    test::require(wgen::parse_stats_mode("x") == wgen::StatsMode::per_thread, "unknown = default");
}

int main() {
    test_parse();
    test_modes_equal();
    test_same_thread_exact();
    test_two_maps_one_thread();
    test_threads_exit();
    test_fast_slot_equal();
    std::puts("write_gen_stats_test: ok");
    return 0;
}

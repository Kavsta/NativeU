// nxdrawalloc NWIIU_NX_RENDER_ARENA=1 (runtime/render_arena.h), synthetic data:
//  - mode parse ("1" only);
//  - BufPool: a taken buffer is empty and keeps the capacity it was given with (growth survives a round trip),
//    LIFO reuse, the per-buffer capacity cap and the pool size cap free the buffer (fallback), a take from an
//    empty pool is a fallback, trim() at a frame boundary, counters (hits, bytes, fallbacks) and their reset by
//    the report line; buffer storage stays aligned for the element type;
//  - steady state: a frame loop of take / fill / give allocates nothing after warm-up;
//  - the "ralloc:" line with and without a platform probe (per-frame deltas).
// Allocation counting: this binary replaces the global operator new and counts calls per thread.
#include "runtime/render_arena.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

namespace {
thread_local uint64_t t_news = 0;
}

void* operator new(std::size_t n) {
    ++t_news;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {
using namespace nwii::runtime;

void modes() {
    test::require(rarena::parse_mode("1") == 1 && rarena::parse_mode("0") == 0 && rarena::parse_mode(nullptr) == 0 &&
                      rarena::parse_mode("") == 0 && rarena::parse_mode("10") == 0 && rarena::parse_mode("on") == 0,
                  "mode parse: only \"1\"");
    rarena::set_mode_for_test(1);
    test::require(rarena::on(), "set on");
    rarena::set_mode_for_test(0);
    test::require(!rarena::on(), "set off");
}

void pool_basics() {
    rarena::counters() = {};
    rarena::BufPool<uint8_t> pool(4, 1024);
    // empty pool: a fresh (empty, capacity 0) vector, counted as a fallback
    auto a = pool.take();
    test::require(a.empty() && a.capacity() == 0 && rarena::counters().fallbacks == 1, "empty take = fallback");
    a.resize(300, 7);
    const size_t cap_a = a.capacity();
    pool.give(std::move(a));
    test::require(pool.size() == 1, "given");
    // growth survives: the next take has the capacity, no element
    auto b = pool.take();
    test::require(b.empty() && b.capacity() == cap_a && rarena::counters().pool_hits == 1 &&
                      rarena::counters().pool_bytes == cap_a,
                  "reuse keeps capacity, counts hit + bytes");
    // LIFO: the last given is taken first
    std::vector<uint8_t> small(16), mid(64);
    const auto* small_p = small.data();
    pool.give(std::move(b));
    pool.give(std::move(small));
    auto c = pool.take();
    test::require(c.capacity() == 16 && c.data() == small_p, "LIFO");
    // a buffer above the cap is freed (fallback), a zero-capacity buffer is ignored
    const uint64_t fb = rarena::counters().fallbacks;
    pool.give(std::vector<uint8_t>(4096));
    test::require(pool.size() == 1 && rarena::counters().fallbacks == fb + 1 && pool.stats().dropped == 1,
                  "over the capacity cap: dropped");
    pool.give(std::vector<uint8_t>());
    test::require(pool.size() == 1, "capacity 0: not kept");
    // pool size cap
    pool.give(std::move(c));
    pool.give(std::move(mid));
    pool.give(std::vector<uint8_t>(8));
    test::require(pool.size() == 4, "up to max_n");
    pool.give(std::vector<uint8_t>(8));
    test::require(pool.size() == 4 && pool.stats().dropped == 2, "pool full: dropped");
    // frame boundary trim
    test::require(pool.held_bytes() > 0, "held bytes");
    pool.trim(1);
    test::require(pool.size() == 1, "trim");
    pool.trim(0);
    test::require(pool.size() == 0 && pool.held_bytes() == 0, "trim to empty");
}

void pool_alignment() {
    struct alignas(32) Wide {
        uint8_t b[32];
    };
    rarena::BufPool<Wide> pool(8, 1024);
    for (int round = 0; round < 3; ++round) {
        std::vector<std::vector<Wide>> held;
        for (size_t n : {1u, 3u, 17u, 64u}) {
            auto v = pool.take();
            v.resize(n);
            test::require(reinterpret_cast<uintptr_t>(v.data()) % alignof(Wide) == 0, "element alignment");
            held.push_back(std::move(v));
        }
        for (auto& v : held) pool.give(std::move(v));
    }
}

// A renderer-like frame: N draws, each takes K stream buffers of varying size, fills them, the next draw gives
// the previous draw's buffers back. After warm-up nothing is allocated.
void steady_state() {
    rarena::counters() = {};
    rarena::BufPool<uint8_t> pool(64, size_t{256} << 10);
    std::vector<std::vector<uint8_t>> streams;
    uint64_t per_frame[6]{};
    for (int frame = 0; frame < 6; ++frame) {
        const uint64_t n0 = t_news;
        for (int draw = 0; draw < 200; ++draw) {
            for (auto& s : streams) pool.give(std::move(s));
            streams.clear();
            for (int k = 0; k < 3; ++k) {
                auto v = pool.take();
                v.assign(static_cast<size_t>(64 + ((draw * 7 + k * 13) % 9) * 512), static_cast<uint8_t>(draw + k));
                streams.push_back(std::move(v));
            }
        }
        per_frame[frame] = t_news - n0;
    }
    std::printf("pool steady state: news per frame %llu %llu %llu %llu %llu %llu\n",
                static_cast<unsigned long long>(per_frame[0]), static_cast<unsigned long long>(per_frame[1]),
                static_cast<unsigned long long>(per_frame[2]), static_cast<unsigned long long>(per_frame[3]),
                static_cast<unsigned long long>(per_frame[4]), static_cast<unsigned long long>(per_frame[5]));
    test::require(per_frame[0] > 0, "warm-up allocates");
    test::require(per_frame[4] == 0 && per_frame[5] == 0, "steady state: no allocation per frame");
    // the same loop without the pool allocates every draw
    std::vector<std::vector<uint8_t>> plain;
    const uint64_t n0 = t_news;
    for (int draw = 0; draw < 200; ++draw) {
        plain.clear();
        for (int k = 0; k < 3; ++k)
            plain.emplace_back(static_cast<size_t>(64 + ((draw * 7 + k * 13) % 9) * 512), static_cast<uint8_t>(draw));
    }
    test::require(t_news - n0 >= 600, "without the pool: one allocation per stream per draw");
}

uint64_t g_locks = 0, g_news = 0;
bool fake_probe(uint64_t& locks, uint64_t& news) {
    locks = g_locks;
    news = g_news;
    return true;
}

void report_line() {
    rarena::set_malloc_probe(nullptr);
    rarena::counters() = {};
    rarena::counters().pool_hits = 600;
    rarena::counters().pool_bytes = 300 * 1024;
    rarena::counters().fallbacks = 30;
    rarena::counters().recycled = 150;
    uint64_t ll = 0, ln = 0;
    std::string line = rarena::report(300, 300, ll, ln);
    test::require(line.find("ralloc: swap=300 render_mlock/f=- render_new/f=- pool_hits/f=2.0 pool_kb/f=1.0 "
                            "fallbacks/f=0.1 recycled/f=0.5 recycle_drop/f=0.0") == 0,
                  "line without a probe: " + line);
    test::require(rarena::counters().pool_hits == 0 && rarena::counters().fallbacks == 0, "counters reset");
    rarena::set_malloc_probe(&fake_probe);
    g_locks = 3000, g_news = 900;
    line = rarena::report(600, 300, ll, ln);
    test::require(line.find("render_mlock/f=10 render_new/f=3 ") != std::string::npos, "probe deltas: " + line);
    g_locks = 3600, g_news = 1200;
    line = rarena::report(900, 300, ll, ln);
    test::require(line.find("render_mlock/f=2 render_new/f=1 ") != std::string::npos, "per-line deltas: " + line);
    rarena::set_malloc_probe(nullptr);
}
}  // namespace

int main() {
    modes();
    pool_basics();
    pool_alignment();
    steady_state();
    report_line();
    std::printf("render_arena_test: ok\n");
    return 0;
}

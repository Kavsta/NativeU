#include "dependencies.hpp"
#include "powerpc.hpp"
#include "snapshot_cache.hpp"
#include "surfaces.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <limits>
#include <random>
#include <thread>

#ifdef NDEBUG
#error Enable assertions for this fixture
#endif
using namespace nativeu::replay;

template<class F> void reject(F f) {
    try { f(); assert(false); } catch (const std::logic_error&) {}
}

void surfaces() {
    reject([]{ SurfacePair empty(0); });
    SurfacePair pair(1001);
    reject([&]{ pair.submit(true); });
    reject([&]{ pair.verified(); });
    reject([&]{ pair.pending(); });
    for (unsigned i = 0; i < 100; ++i) {
        auto dst = pair.acquire();
        reject([&]{ pair.acquire(); });
        reject([&]{ pair.complete(); });
        std::fill(dst.begin(), dst.end(), i);
        if (i && (i - 1) % 4) {
            reject([&]{ pair.submit(true); });
            assert(pair.pending().data() != dst.data());
            for (auto x : pair.pending()) assert(x == i - 1);
            pair.verified();
            reject([&]{ pair.verified(); });
        }
        pair.submit(i % 4 != 0);
    }
    reject([&]{ pair.complete(); });
    pair.verified();
    pair.complete();
    int calls = 0;
    reject([&]{ while_in_flight([]{ throw std::logic_error("work"); }, [&]{ ++calls; }); });
    reject([&]{ while_in_flight([]{}, [&]{ ++calls; throw std::logic_error("finish"); }); });
    assert(calls == 2);
    int readback = 0;
    std::thread worker([&]{ readback = 42; });
    while_in_flight([&]{ ++calls; }, [&]{ worker.join(); });
    assert(readback == 42 && calls == 3);
}

void access_trace() {
    using R = Dependencies::Role;
    using A = Dependencies::Access;
    Dependencies d;
    d.observe(R::main, A::write, 63, 66);
    d.observe(R::event, A::read, 129, 1);
    assert(!d.counts().raw);
    d.observe(R::event, A::read, 63, 66);
    assert(d.counts().raw == 3 && d.counts().first_conflict == 3);
    d.observe(R::main, A::write, 127, 2);
    d.observe(R::event, A::write, 63, 2);
    assert(d.counts().war == 2 && d.counts().waw == 2);
    d.reset();
    d.observe(R::event, A::write, UINT32_MAX, 2);
    d.observe(R::main, A::read, 0, 1);
    assert(d.counts().raw == 1 && d.counts().accesses == 2 && !d.counts().war);
}

void snapshots() {
    SnapshotCache cache(1, 8); // one two-way set, eight-byte budget
    SnapshotCache::Snapshot a, again, rejected;
    std::array<std::uint8_t, 4> memory{1, 2, 3, 4};
    unsigned copies = 0;
    auto safe = [] { return true; };
    auto unchanged = [&](const auto& bytes) {
        return std::equal(bytes.begin(), bytes.end(), memory.begin(), memory.end());
    };
    auto copy = [&](auto& bytes) { ++copies; std::copy(memory.begin(), memory.end(), bytes.begin()); return true; };
    assert(cache.capture({0x1000, 4}, a, safe, unchanged, copy));
    assert(a && *a == std::vector<std::uint8_t>({1, 2, 3, 4}) && copies == 1);
    assert(cache.capture({0x1000, 4}, again, safe, unchanged, copy));
    assert(again == a && copies == 1);

    memory[0] = 9;
    assert(!cache.capture({0x1000, 4}, rejected, safe, unchanged, copy));
    assert(!rejected && *a == std::vector<std::uint8_t>({1, 2, 3, 4}));
    assert(cache.capture({0x1000, 4}, a, safe, unchanged, copy));
    assert(*a == std::vector<std::uint8_t>({9, 2, 3, 4}) && copies == 2);

    unsigned comparisons = 0;
    assert(!cache.capture({0x1000, 4}, rejected, [] { return false; },
                          [&](const auto&) { ++comparisons; return true; }, copy));
    assert(!rejected && comparisons == 0 && cache.counts().live_bytes == 0);

    auto incomplete = [](auto& bytes) { bytes[0] = 7; return false; };
    assert(!cache.capture({0x2000, 4}, rejected, safe, [](const auto&) { return false; }, incomplete));
    assert(!rejected);
    assert(!cache.capture({0x3000, 5}, rejected, [] { return false; },
                          [](const auto&) { return false; }, copy));
    assert(!rejected);
    const auto before = cache.counts();
    assert(before.live_bytes == 0 && before.hit_bytes == 4 && before.filled_bytes == 8 &&
           before.changed_bytes == 8 && before.bypassed_bytes == 9);
    cache.clear();
    assert(cache.counts().live_bytes == 0);

    SnapshotCache collision(1, 16);
    SnapshotCache::Snapshot x, y;
    auto four = [](auto& bytes) { std::fill(bytes.begin(), bytes.end(), 4); return true; };
    auto any = [](const auto&) { return true; };
    assert(collision.capture({1, 4}, x, safe, any, four));
    assert(collision.capture({2, 4}, y, safe, any, four));
    assert(!collision.capture({3, 4}, rejected, safe, any, four));
    assert(collision.counts().live_bytes == 8 && collision.counts().bypassed_bytes == 4);
}

void cpu() {
    struct State {
        std::uint32_t pc{}, ctr{}, xer{};
        std::uint8_t cr[8]{};
        std::array<std::uint32_t, 32> gpr{};
    } cpu;
    std::mt19937 rng(23);
    for (unsigned i = 0; i < 10000; ++i) {
        const std::uint32_t a = rng(), b = (i % 3 ? rng() : a);
        cpu.xer = rng();
        const auto so = cpu.xer >> 31;
        compare<3>(cpu, a, b);
        assert(cpu.cr[3] == (a < b ? 8 : a > b ? 4 : 2) + so);
        compare<4>(cpu, std::int32_t(a), std::int32_t(b));
        cpu.pc = 44;
        branch<12,16>(cpu, 97);
        assert(cpu.pc == (std::int32_t(a) < std::int32_t(b) ? 96u : 48u));
        cpu.pc = 44;
        branch<4,14>(cpu, 96);
        assert(cpu.pc == (a == b ? 48u : 96u));
        cpu.ctr = i;
        branch<16,0>(cpu, 64);
        assert(cpu.ctr == i - 1 && (cpu.pc == 64) == (i != 1));
        branch<20,0>(cpu, a);
        assert(cpu.pc == (a & ~3u));
        for (auto& r : cpu.gpr) r = rng();
        const auto regs = cpu.gpr;
        std::array<std::uint8_t, 50> bytes{};
        auto view = std::span(bytes).subspan(1, 48);
        assert((!register_span<false,20>(cpu, view.first(47))));
        for (auto x : bytes) assert(x == 0);
        assert((register_span<false,20>(cpu, view)));
        for (unsigned k = 0; k < 48; ++k)
            assert(view[k] == ((regs[20 + k / 4] >> (24 - 8 * (k % 4))) & 255));
        cpu.gpr[31] = 0;
        assert((!register_span<true,20>(cpu, view.first(47))) && !cpu.gpr[31]);
        assert((register_span<true,20>(cpu, view)));
        assert(cpu.gpr == regs && !bytes.front() && !bytes.back());
    }
}

int main() {
    cpu();
    access_trace();
    snapshots();
    surfaces();
    std::puts("PASS CPU state, access history, snapshot cache, surface ownership and fences");
}

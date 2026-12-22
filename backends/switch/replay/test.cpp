#include "dependencies.hpp"
#include "powerpc.hpp"
#include "surfaces.hpp"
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
    surfaces();
    std::puts("PASS CPU state, access history, surface ownership and fences");
}

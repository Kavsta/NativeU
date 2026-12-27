// nxcapdiet NWIIU_NX_FAST_CLOCK: raw tick clock (fast_clock.h). Scale exact for the Switch's 19.2 MHz;
// with the word on, mono_ns is monotonic per thread, on steady_clock's base (|delta| < 1000 ns, after the
// offset) and advances like steady_clock over a sleep (within 10 %); the routed helpers (gate hand-off,
// idle spin, sched_phase, thr_census) follow the word.
#include "runtime/fast_clock.h"
#include "runtime/gate_handoff.h"
#include "runtime/idle_spin.h"
#include "runtime/sched_phase.h"
#include "runtime/thr_census.h"
#include "test_support.h"

#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace fc = nwii::runtime::fastclock;

static void test_scale() {
    test::require(fc::scale_ns(19200000ull, 19200000ull) == 1000000000ull, "19.2 MHz: 1 s");
    test::require(fc::scale_ns(12, 19200000ull) == 625, "12 ticks = 625 ns");
    for (uint64_t t : {0ull, 1ull, 11ull, 13ull, 123456789ull, 0x00FFFFFFFFFFFFFFull})
        test::require(fc::scale_ns(t, 19200000ull) ==
                          static_cast<uint64_t>(static_cast<unsigned __int128>(t) * 625 / 12),
                      "Switch scale = floor(t * 625 / 12), no overflow");
    test::require(fc::scale_ns(24000000ull, 24000000ull) == 1000000000ull, "24 MHz: 1 s");
    test::require(fc::scale_ns(777, 1000000000ull) == 777, "1 GHz: identity");
    test::require(fc::scale_ns(3, 3000000ull) == 1000, "other: 128-bit path");
}

static void test_word_on() {
    fc::set_mode(true);
    test::require(fc::on(), "word on");
    // on steady_clock's base
    int64_t worst = 0;
    for (int i = 0; i < 1000; ++i) worst = std::max<int64_t>(worst, std::llabs(fc::delta_ns()));
    std::printf("fast_clock_test: freq=%llu raw=%d offset=%lld worst |delta|=%lld ns\n",
                static_cast<unsigned long long>(fc::frequency()), fc::kRaw ? 1 : 0,
                static_cast<long long>(fc::state().offset.load()), static_cast<long long>(worst));
    test::require(worst < 1000, "fast - steady < 1000 ns");
    // monotonic, 3 threads x 10^6 reads
    std::vector<std::thread> threads;
    std::atomic<int> backwards{0};
    for (int t = 0; t < 3; ++t)
        threads.emplace_back([&] {
            uint64_t last = 0;
            for (int i = 0; i < 1000000; ++i) {
                const uint64_t v = fc::mono_ns();
                if (v < last) backwards.fetch_add(1);
                last = v;
            }
        });
    for (auto& th : threads) th.join();
    test::require(backwards.load() == 0, "monotonic over 3 x 10^6 reads");
    // advances like steady_clock (spin budgets honoured)
    const uint64_t a0 = fc::mono_ns(), s0 = fc::steady_ns();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const double da = static_cast<double>(fc::mono_ns() - a0), ds = static_cast<double>(fc::steady_ns() - s0);
    test::require(da > ds * 0.9 && da < ds * 1.1, "20 ms sleep: same length within 10 %");
    // the routed helpers read it
    const uint64_t h = nwii::runtime::gatehandoff::mono_ns();
    const uint64_t i = nwii::runtime::idlespin::now_ns();
    const uint64_t j = nwii::runtime::schedphase::steady_ns();
    const uint64_t k = nwii::runtime::thrcensus::wall_ns();
    test::require(h <= i && i <= j && j <= k && k - h < 1000000, "helpers on one clock, in order");
}

static void test_word_off() {
    fc::set_mode(false);
    test::require(!fc::on(), "word off");
    const uint64_t a = fc::steady_ns(), b = fc::mono_ns(), c = fc::steady_ns();
    test::require(a <= b && b <= c, "off: mono_ns is steady_clock");
}

int main() {
    test_scale();
    test_word_off();
    test_word_on();
    test_word_off();
    std::puts("fast_clock_test: ok");
    return 0;
}

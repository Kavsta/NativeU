// nxaudio: host mix-path time counter (runtime/audio_cost.h).
#include "runtime/audio_cost.h"
#include "test_support.h"

#include <thread>

int main() {
    using namespace nwii::runtime::audiocost;
    const Totals t0 = read();
    test::require(t0.ns == 0 && t0.calls == 0, "starts at zero");
    add(2'000'000);
    add(1'000'000);
    const Totals t1 = read();
    test::require(t1.ns == 3'000'000 && t1.calls == 2, "add accumulates ns and calls");
    const Rate r = rate(t0, t1, 2);
    test::require(r.ms_per_swap > 1.49 && r.ms_per_swap < 1.51, "3 ms over 2 swaps = 1.5 ms/swap");
    test::require(r.calls_per_swap == 1.0 && r.us_per_call > 1499.0 && r.us_per_call < 1501.0, "per call");
    const Rate z = rate(t1, t1, 0);
    test::require(z.ms_per_swap == 0 && z.calls_per_swap == 0 && z.us_per_call == 0, "no swaps / no calls: zeros");
    test::require(rate(t1, t0, 5).ms_per_swap == 0, "counter going back (never): no negative figures");
    {
        Scope s;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const Totals t2 = read();
    test::require(t2.calls == 3 && t2.ns - t1.ns >= 2'000'000, "Scope times its lifetime");
    return 0;
}

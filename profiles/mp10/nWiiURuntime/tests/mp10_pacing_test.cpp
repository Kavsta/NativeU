#include "runtime/mp10_pacing.h"
#include "test_support.h"

int main() {
    using nwii::runtime::Mp10Pacing;
    Mp10Pacing limiter;
    constexpr auto step = Mp10Pacing::period_ns;
    static_assert(step * 60 >= 1'000'000'000ull && step * 60 < 1'000'000'060ull);
    uint64_t time = 0;
    unsigned calls = 0;
    const auto pace = [&] {
        return limiter.pace([&] { return time; }, [&](uint64_t delay) {
            ++calls;
            time += calls == 1 ? delay / 2 : delay;
        });
    };
    test::require(pace().swap_ns == 0 && !calls, "first frame starts immediately");
    time += 1000;
    const auto early = pace();
    test::require(early.swap_ns == step && early.work_ns == 1000 && calls == 2 &&
                  early.waited_ns == step - 1000, "retry an early wakeup");
    time += 31'400'000;
    const auto late = pace();
    test::require(!late.waited_ns && late.work_ns == 31'400'000, "no extra wait after stall");
    test::require(pace().swap_ns == late.swap_ns + step, "no catch-up burst");
    time += step;
    test::require(!pace().waited_ns, "on-time frame");
}

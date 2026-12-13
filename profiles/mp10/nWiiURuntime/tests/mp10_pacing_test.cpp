#include "runtime/flip_poll.h"
#include "runtime/flip_budget.h"
#include "runtime/mp10_pacing.h"
#include "test_support.h"

int main() {
    using nwii::runtime::Mp10Pacing;
    using nwii::runtime::remaining_flip_ticks;
    constexpr uint32_t hz = 62156250;
    constexpr uint64_t frame = hz / 60;
    static_assert(remaining_flip_ticks(0, 1, 1, hz) == 0);
    static_assert(remaining_flip_ticks(120, 119, 1, hz) == 0);
    static_assert(remaining_flip_ticks(120, 121, 0, hz) == 0);
    static_assert(remaining_flip_ticks(120, 121, 2, hz) == 0);
    static_assert(remaining_flip_ticks(120, 120, 1, hz) == frame);
    static_assert(remaining_flip_ticks(120, 130, 1, hz) == frame - 10);
    static_assert(remaining_flip_ticks(120, 120 + frame, 1, hz) == 0);
    static_assert(remaining_flip_ticks(120, UINT64_MAX, 1, hz) == 0);
    using nwii::runtime::FlipPoll;
    static_assert(FlipPoll::deadline(100, 80, hz) == 100);
    static_assert(FlipPoll::deadline(100, 110, hz) == 100);
    static_assert(FlipPoll::deadline(100, hz, hz) == 100 + hz / 2500);
    static_assert(FlipPoll::deadline(100, 15000, hz) == 15000 - hz / 10000);
    FlipPoll poll(true);
    FlipPoll::waiting(1);
    for (int i = 0; i < 31; ++i) {
        FlipPoll::yielded();
        test::require(!poll.record(2, 1), "one short streak must not back off");
    }
    test::require(!poll.record(2, 1), "non-yield interrupts poll detection");
    for (int i = 0; i < 32; ++i) {
        FlipPoll::yielded();
        test::require(poll.record(2 + i % 2, 3) == (i == 31), "poll threshold");
    }
    test::require(poll.sampled(2) && poll.sampled(3) && !poll.sampled(4),
                  "an unsampled runnable thread must prevent backoff");
    {
        FlipPoll disabled(false);
        FlipPoll::waiting(8);
        test::require(!disabled.presenter(), "nested disable");
    }
    test::require(poll.presenter() == 1, "scope restores the presenter");
    poll.begin_slice(1);
    test::require(!poll.presenter(), "presenter resume ends poll tracking");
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

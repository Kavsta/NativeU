// yoshistall: NWIIU_IDLE_SKIP jump policy under the wall-clock tie
// (runtime/idle_skip.h), synthetic schedules.
#include "runtime/idle_skip.h"
#include "test_support.h"

#include <optional>

namespace is = nwii::runtime::idleskip;

int main() {
    constexpr uint64_t kTicksPerMs = 62'156;  // ~bus/4 per ms
    const std::optional<uint64_t> none;

    // Env parse: unset/invalid = legacy (-1), digits within 0..100000 us.
    test::require(is::parse_tied_us(nullptr) == -1 && is::parse_tied_us("") == -1 &&
                      is::parse_tied_us("x") == -1 && is::parse_tied_us("-5") == -1 &&
                      is::parse_tied_us("12a") == -1 && is::parse_tied_us("100001") == -1,
                  "invalid values keep the legacy behaviour");
    test::require(is::parse_tied_us("0") == 0 && is::parse_tied_us("500") == 500 &&
                      is::parse_tied_us("100000") == 100000,
                  "valid values parse");

    // Legacy / untied: jump to the earliest sleeper (or an earlier alarm).
    const uint64_t now = 1'000 * kTicksPerMs;
    const uint64_t poller = now + 12 * kTicksPerMs;  // NFP tag poller ~12 ms away
    test::require(is::jump_target(now, poller, none, false, 0) == poller,
                  "untied jump ignores the tied cap");
    test::require(is::jump_target(now, poller, none, true, -1) == poller,
                  "tied without the word = legacy unbounded jump");
    test::require(is::jump_target(now, poller, now + kTicksPerMs, false, -1) == now + kTicksPerMs,
                  "an earlier alarm wins");
    test::require(is::jump_target(now, 0, none, false, -1) == 0, "nothing to wake: no jump");
    test::require(is::jump_target(now, now - 5, none, false, -1) == 0, "past sleeper: no jump");
    test::require(is::jump_target(now, poller, now - 1, false, -1) == 0,
                  "an alarm already due: no jump (fire_due_alarms handles it)");

    // Tied with the word: runnable threads never wait a whole poller period.
    test::require(is::jump_target(now, poller, none, true, 0) == 0, "tied cap 0: never sleep");
    const int64_t cap = 500 * kTicksPerMs / 1000;  // 500 us
    test::require(is::jump_target(now, poller, none, true, cap) == now + cap,
                  "tied cap bounds the jump");
    test::require(is::jump_target(now, now + 100, none, true, cap) == now + 100,
                  "a sleeper inside the cap keeps its own tick");

    // Synthetic Yoshi 1-4 frame: a runnable main thread needs 20 ms of work
    // split by short yield slices; the streak fires every 2 ms of work and the
    // only sleepers are 8-16 ms pollers. Host time per frame: work + jumps.
    auto frame_ms = [&](int64_t cap_ticks) {
        uint64_t t = 0, work = 0;
        uint64_t next_poll = 12 * kTicksPerMs;
        while (work < 20 * kTicksPerMs) {
            t += 2 * kTicksPerMs;
            work += 2 * kTicksPerMs;
            if (t >= next_poll) next_poll = t + 12 * kTicksPerMs;
            const uint64_t j = is::jump_target(t, next_poll, none, true, cap_ticks);
            if (j != 0) t = j;
            if (t >= next_poll) next_poll = t + 12 * kTicksPerMs;
        }
        return t / kTicksPerMs;
    };
    const uint64_t legacy = frame_ms(-1), fixed = frame_ms(0);
    test::require(legacy >= 60, "legacy tied skip turns a 20 ms frame into >= 60 ms");
    test::require(fixed == 20, "cap 0: frame time = work");
    test::require(frame_ms(cap) <= 25 && frame_ms(cap) < legacy, "cap 500 us: bounded overhead (+0.5 ms per skip)");
    return 0;
}

// nxpadref: stall watchdog decisions (nx/watchdog.h), synthetic clock.
#include "nx/watchdog.h"

#include <atomic>
#include <cstdio>

using namespace nwii::nx::watchdog;
using E = Detector::Event;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

int main() {
    Detector d;  // 3000 ms, repeat 5000, max 4
    CHECK(d.step(1000, 1) == E::none);
    CHECK(d.step(1250, 2) == E::none);
    CHECK(d.step(4000, 2) == E::none);   // 2750 ms without a present
    CHECK(d.step(4250, 2) == E::dump);   // 3000 ms: first dump, episode 1
    CHECK(d.stalled && d.episodes == 1);
    CHECK(d.step(4500, 2) == E::none);   // repeat interval
    CHECK(d.step(9250, 2) == E::dump);   // +5000
    CHECK(d.step(14250, 2) == E::dump);
    CHECK(d.step(19250, 2) == E::dump);
    CHECK(d.step(24250, 2) == E::none);  // max 4 per episode
    CHECK(d.step(24500, 3) == E::recovered);
    CHECK(!d.stalled && d.dumps == 0);
    CHECK(d.step(27500, 3) == E::dump && d.episodes == 2);  // a new stall is a new episode
    Detector off;
    off.stall_ms = 0;
    CHECK(off.step(1, 0) == E::none && off.step(100000, 0) == E::none);
    CHECK(stall_ms_from(nullptr) == 3000 && stall_ms_from("0") == 0 && stall_ms_from("1500") == 1500);
    {   // nxfix2: stoppable sleep returns within one slice of the stop request
        std::atomic<bool> stop{false};
        int64_t slept = 0, calls = 0;
        auto sl = [&](int64_t n) { slept += n; if (++calls == 3) stop = true; };
        CHECK(!sleep_unless_stopped(stop, 1000, 10, sl));
        CHECK(calls == 3 && slept == 30);               // stop seen before the 4th slice
        stop = false; slept = calls = 0;
        CHECK(sleep_unless_stopped(stop, 25, 10, [&](int64_t n) { slept += n; ++calls; }));
        CHECK(slept == 25 && calls == 3);                // 10 + 10 + 5
        stop = true;
        CHECK(!sleep_unless_stopped(stop, 25, 10, [&](int64_t) { ++calls; }) && calls == 3);
    }
    std::printf(g_fail ? "nx_watchdog_test FAILED\n" : "nx_watchdog_test ok\n");
    return g_fail ? 1 : 0;
}

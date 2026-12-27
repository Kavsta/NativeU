// nxsched NWIIU_NX_SCHED=hostthreads, stage 1 (runtime/sched_shape.h): word parse, the ROUND_FAST umbrella rule, the
// RunGate mirror against a mutex-guarded reference (single thread + a publisher / reader stress), the census line.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#include "runtime/sched_shape.h"

namespace ss = nwii::runtime::schedshape;

static void require(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "sched_shape_test FAILED: %s\n", what);
        std::exit(1);
    }
}

int main() {
    // word
    require(ss::mode_from(nullptr) == ss::kOff && ss::mode_from("") == ss::kOff, "unset = off");
    require(ss::mode_from("hostthreads") == ss::kHostThreads && ss::mode_from("1") == ss::kHostThreads, "on values");
    require(ss::mode_from("0") == ss::kOff && ss::mode_from("off") == ss::kOff, "off values");
    require(ss::mode_from("hostthread") == ss::kOff && ss::mode_from("HOSTTHREADS") == ss::kOff &&
                ss::mode_from("2") == ss::kOff, "unknown values never half-apply");
    // umbrella: explicit ROUND_FAST wins (also 0); unset follows the shape word
    require(ss::implied_round_fast(nullptr, ss::kHostThreads) == 1, "unset + shape = fast round");
    require(ss::implied_round_fast("", ss::kHostThreads) == 1, "empty + shape = fast round");
    require(ss::implied_round_fast(nullptr, ss::kOff) == 0, "unset + off = old round");
    require(ss::implied_round_fast("0", ss::kHostThreads) == -1 && ss::implied_round_fast("verify", ss::kOff) == -1,
            "explicit word is left to its own parser");

    // RunGate: starts stopped (workers parked), every combination of the four fields
    ss::RunGate g;
    require(!g.running(), "a new gate is stopped");
    for (int m = 0; m < 16; ++m) {
        g.publish(m & 1, m & 2, m & 4, m & 8);
        require(g.running() == (m == 0), "running only when none of the four is set");
    }
    // budget window: same boundary as `total - run_start >= budget` on the mutex path
    g.arm(1000, 500);
    require(g.within(1000) && g.within(1499) && !g.within(1500) && !g.within(9999), "budget boundary");
    g.arm(7, UINT64_MAX);
    require(g.within(7) && g.within(UINT64_MAX - 1), "unlimited budget");
    g.arm(5, 0);
    require(!g.within(5), "zero budget is reached at once");

    // stress: a writer flips "paused" under a mutex and publishes (epoch odd while it changes, even when stable);
    // a reader whose read sits inside one stable epoch must see exactly the published state.
    {
        ss::RunGate gate;
        std::mutex ctl;
        std::atomic<bool> paused{true};
        std::atomic<uint64_t> epoch{0};
        std::atomic<bool> quit{false};
        std::atomic<uint64_t> bad{0}, seen_running{0}, checked{0};
        auto reader = [&] {
            while (!quit.load(std::memory_order_relaxed)) {
                const uint64_t e0 = epoch.load(std::memory_order_seq_cst);
                const bool run = gate.running();
                const bool want_paused = paused.load(std::memory_order_seq_cst);
                const uint64_t e1 = epoch.load(std::memory_order_seq_cst);
                if (run) seen_running.fetch_add(1, std::memory_order_relaxed);
                if (e0 != e1 || (e0 & 1) != 0) continue;
                checked.fetch_add(1, std::memory_order_relaxed);
                if (run == want_paused) bad.fetch_add(1, std::memory_order_relaxed);
            }
        };
        std::thread r1(reader), r2(reader);
        for (int i = 0; i < 400000; ++i) {
            std::lock_guard l(ctl);
            epoch.fetch_add(1, std::memory_order_seq_cst);
            paused.store((i & 1) != 0, std::memory_order_seq_cst);
            gate.publish(false, (i & 1) != 0, false, false);
            epoch.fetch_add(1, std::memory_order_seq_cst);
        }
        quit.store(true);
        r1.join();
        r2.join();
        require(bad.load() == 0, "readers never saw a stale gate inside a stable epoch");
        require(!gate.running(), "ends paused");
        std::printf("stress: 400000 flips, %llu stable reads checked, running seen %llu times, 0 stale\n",
                    static_cast<unsigned long long>(checked.load()),
                    static_cast<unsigned long long>(seen_running.load()));
    }

    // census line
    ss::bump(ss::counters().top_fast);
    ss::bump(ss::counters().top_fast);
    ss::bump(ss::counters().bot_lock);
    const std::string line = ss::take_line(2);
    require(line == " nxsched=top:1.0/0.0,bot:0.0/0.5,inline:0.0/0.0", line.c_str());
    require(ss::take_line(1) == " nxsched=top:0.0/0.0,bot:0.0/0.0,inline:0.0/0.0", "line resets the window");
    std::printf("sched_shape_test ok\n");
    return 0;
}

// nxgate (2026-12-23): gatehandoff::HandoffLock (runtime/gate_handoff.h), the NWIIU_GATE_HANDOFF HLE gate.
// Stress: mutual exclusion with 3-4 threads, no lost wakeup (no timeouts anywhere: a lost wakeup hangs and the
// watchdog fails the test), FIFO / starvation bound against a barging hog, condition_variable_any, try_lock.
// Run under TSan too (gate_handoff_tsan_test when the compiler supports it).
#undef NDEBUG
#include "runtime/gate_handoff.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gh = nwii::runtime::gatehandoff;

namespace {
int g_failures = 0;
void require(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

// Fails the process if `progress` stops moving for `limit` (a lost wakeup = every thread asleep, lock free).
struct Watchdog {
    std::atomic<uint64_t>& progress;
    std::atomic<bool> stop{false};
    std::thread t;
    Watchdog(std::atomic<uint64_t>& p, std::chrono::seconds limit, const char* what) : progress(p) {
        t = std::thread([this, limit, what] {
            uint64_t last = progress.load();
            auto since = std::chrono::steady_clock::now();
            while (!stop.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                const uint64_t now = progress.load();
                if (now != last) {
                    last = now;
                    since = std::chrono::steady_clock::now();
                } else if (std::chrono::steady_clock::now() - since > limit) {
                    std::printf("FAIL %s: no progress for %llds (lost wakeup?) at %llu\n", what,
                                static_cast<long long>(limit.count()), static_cast<unsigned long long>(now));
                    std::fflush(stdout);
                    std::_Exit(2);
                }
            }
        });
    }
    ~Watchdog() {
        stop.store(true);
        t.join();
    }
};

void busy_ns(uint64_t ns) {
    const uint64_t t0 = gh::mono_ns();
    while (gh::mono_ns() - t0 < ns) {}
}

// Mutual exclusion: N threads x iterations of a non-atomic read-modify-write with a hold window.
void test_exclusion(uint32_t threads, uint32_t iters, gh::Config cfg, const char* what) {
    gh::HandoffLock lock(cfg);
    uint64_t counter = 0;
    std::atomic<int> inside{0};
    std::atomic<bool> overlap{false};
    std::atomic<uint64_t> progress{0};
    Watchdog dog(progress, std::chrono::seconds(20), what);
    std::vector<std::thread> ts;
    for (uint32_t t = 0; t < threads; ++t) {
        ts.emplace_back([&, t] {
            for (uint32_t i = 0; i < iters; ++i) {
                lock.lock();
                if (inside.fetch_add(1) != 0) overlap.store(true);
                const uint64_t v = counter;
                if ((i + t) % 8 == 0) busy_ns(2000);  // some holds outlast the spin budget -> blocking
                counter = v + 1;
                inside.fetch_sub(1);
                lock.unlock();
                progress.fetch_add(1, std::memory_order_relaxed);
                if (i % 16 == 0) std::this_thread::yield();
            }
        });
    }
    for (auto& t : ts) t.join();
    auto& s = lock.stats();
    std::printf("  %s: fast=%llu spun=%llu blocked=%llu handoffs=%llu wakeups=%llu lost=%llu\n", what,
                static_cast<unsigned long long>(s.fast.load()), static_cast<unsigned long long>(s.spun.load()),
                static_cast<unsigned long long>(s.blocked.load()), static_cast<unsigned long long>(s.handoffs.load()),
                static_cast<unsigned long long>(s.wakeups.load()), static_cast<unsigned long long>(s.lost.load()));
    require(counter == uint64_t{threads} * iters, std::string(what) + ": every increment exact");
    require(!overlap.load(), std::string(what) + ": never two holders");
    require(lock.blocked_waiters() == 0, std::string(what) + ": no waiter left behind");
}

// No lost wakeup: tiny spin budget, no starvation timer, no safety timeout -> every contended acquire blocks on
// the condvar with an unbounded wait. Many short rounds; a lost wakeup hangs -> watchdog exit 2.
void test_no_lost_wakeup() {
    gh::Config cfg;
    cfg.spin_ns = 200;
    cfg.starve_ns = 0;
    cfg.safety_ms = 0;
    test_exclusion(3, 40000, cfg, "no lost wakeup, 3 threads, pure blocking");
    test_exclusion(4, 20000, cfg, "no lost wakeup, 4 threads, pure blocking");
}

// Fairness: a hog re-takes the lock immediately after each release (barging); two waiters must still get it,
// within the starvation bound plus slack, and the hand-off path must have been used.
void test_fairness(uint32_t wake_spin_ns = 0, uint64_t hog_hold_ns = 20'000) {
    gh::Config cfg;
    cfg.spin_ns = 1000;
    cfg.starve_ns = 200'000;  // 200 us
    cfg.safety_ms = 0;
    cfg.wake_spin_ns = wake_spin_ns;
    gh::HandoffLock lock(cfg);
    uint64_t guarded = 0;  // plain counter: exact only under mutual exclusion
    std::atomic<uint64_t> expected{0};
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> progress{0};
    Watchdog dog(progress, std::chrono::seconds(20), "fairness");
    std::thread hog([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            lock.lock();
            ++guarded;
            busy_ns(hog_hold_ns);  // 20 us holds (default), back to back
            lock.unlock();
            expected.fetch_add(1, std::memory_order_relaxed);
            progress.fetch_add(1, std::memory_order_relaxed);
        }
    });
    std::vector<uint64_t> worst(2, 0), count(2, 0);
    std::vector<std::thread> waiters;
    for (int w = 0; w < 2; ++w) {
        waiters.emplace_back([&, w] {
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(600);
            while (std::chrono::steady_clock::now() < end) {
                const uint64_t t0 = gh::mono_ns();
                lock.lock();
                worst[w] = std::max(worst[w], gh::mono_ns() - t0);
                ++count[w];
                ++guarded;
                lock.unlock();
                expected.fetch_add(1, std::memory_order_relaxed);
                progress.fetch_add(1, std::memory_order_relaxed);
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
        });
    }
    for (auto& t : waiters) t.join();
    stop.store(true);
    hog.join();
    const auto& s = lock.stats();
    std::printf("  fairness: waiter acquisitions %llu / %llu, worst wait %.2f / %.2f ms, handoffs %llu\n",
                static_cast<unsigned long long>(count[0]), static_cast<unsigned long long>(count[1]),
                worst[0] / 1e6, worst[1] / 1e6, static_cast<unsigned long long>(s.handoffs.load()));
    const std::string tag = wake_spin_ns ? "fairness + wake spin shorter than the hog's hold" : "fairness";
    require(count[0] > 50 && count[1] > 50, tag + ": both waiters keep acquiring against a barging hog");
    // Bound: starvation 0.2 ms + the hog's hold + the other waiter's turn; 50 ms leaves room for a loaded host.
    require(worst[0] < 50'000'000 && worst[1] < 50'000'000, tag + ": worst wait stays bounded (< 50 ms)");
    require(guarded == expected.load(), tag + ": every guarded increment exact");
    // Long holds: the wake spin runs out, the starvation flag goes up and the hand-off arrives while (or right
    // after) the head waiter spins outside the mutex.
    if (wake_spin_ns != 0) require(s.handoffs.load() > 0, tag + ": direct hand-offs still happen");
}

// Blocked waiters are served in arrival (ticket) order when nobody barges (also with the wake spin on: only
// the head spins).
void test_fifo_order(uint32_t wake_spin_ns) {
    gh::Config cfg;
    cfg.spin_ns = 100;
    cfg.starve_ns = 0;
    cfg.safety_ms = 0;
    cfg.wake_spin_ns = wake_spin_ns;
    gh::HandoffLock lock(cfg);
    lock.lock();
    std::mutex om;
    std::vector<int> order;
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; ++i) {
        ts.emplace_back([&, i] {
            lock.lock();
            {
                std::lock_guard<std::mutex> g(om);
                order.push_back(i);
            }
            lock.unlock();
        });
        // wait until thread i is blocked before starting the next one
        while (lock.blocked_waiters() != static_cast<uint32_t>(i + 1)) std::this_thread::yield();
    }
    lock.unlock();
    for (auto& t : ts) t.join();
    require(order == std::vector<int>({0, 1, 2, 3}),
            wake_spin_ns ? "FIFO with wake spin: blocked waiters acquire in arrival order"
                         : "FIFO: blocked waiters acquire in arrival order");
}

// The starvation flag must never wedge a free lock: the head takes it even with its own flag raised.
void test_flag_never_wedges() {
    gh::Config cfg;
    cfg.spin_ns = 100;
    cfg.starve_ns = 50'000;  // 50 us: the flag goes up all the time
    cfg.safety_ms = 0;
    test_exclusion(3, 20000, cfg, "starvation flag churn");
}

// fable-L4 NWIIU_GATE_WAKE_SPIN_US: same safety properties with the wake spin on. Pure blocking (no starvation
// timer, no safety timeout: a lost wakeup hangs -> watchdog), then with the starvation flag going up all the
// time, so direct hand-offs land while the head waiter spins outside the mutex.
void test_wake_spin_safety() {
    gh::Config cfg;
    cfg.spin_ns = 200;
    cfg.starve_ns = 0;
    cfg.safety_ms = 0;
    cfg.wake_spin_ns = 20'000;
    test_exclusion(3, 40000, cfg, "wake spin, 3 threads, pure blocking");
    test_exclusion(4, 20000, cfg, "wake spin, 4 threads, pure blocking");
    cfg.wake_spin_ns = 300;  // shorter than most holds: the spin fails and the waiter must re-check before it waits
    test_exclusion(3, 40000, cfg, "wake spin shorter than the hold, 3 threads");
    cfg.spin_ns = 100;
    cfg.starve_ns = 50'000;
    cfg.wake_spin_ns = 100'000;
    test_exclusion(3, 20000, cfg, "wake spin + starvation flag churn (hand-off during the spin)");
}

// The hw40 pattern: one thread takes the gate back to back (short holds, tiny gaps: the guest main worker, 4400
// acquisitions per frame), a second thread needs it now and then and has to block. Without the wake spin the
// woken waiter mostly finds the gate taken again and sleeps again (rewaits) until the starvation hand-off; with
// it the waiter takes the next release. Returns {mean waiter wait ns, rewaits per block}.
struct BargeResult {
    double mean_wait_ns, rewaits_per_block;
    uint64_t blocked, wake_spun, handoffs, acquisitions;
};
BargeResult run_barging(uint32_t wake_spin_ns) {
    gh::Config cfg;
    cfg.spin_ns = 2'000;           // the waiter gives up spinning quickly, as after a long hold
    cfg.starve_ns = 1'000'000;     // console default
    cfg.safety_ms = 0;
    cfg.wake_spin_ns = wake_spin_ns;
    gh::HandoffLock lock(cfg);
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> progress{0};
    Watchdog dog(progress, std::chrono::seconds(20), "barging");
    uint64_t shared = 0;
    std::thread hog([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            lock.lock();
            ++shared;
            busy_ns(8'000);  // 8 us hold
            lock.unlock();
            busy_ns(1'000);  // 1 us gap: re-takes the gate long before a sleeper is back on a core
            progress.fetch_add(1, std::memory_order_relaxed);
        }
    });
    uint64_t wait_ns = 0, n = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(700);
    while (std::chrono::steady_clock::now() < end) {
        const uint64_t t0 = gh::mono_ns();
        lock.lock();
        wait_ns += gh::mono_ns() - t0;
        ++shared;
        ++n;
        lock.unlock();
        progress.fetch_add(1, std::memory_order_relaxed);
        busy_ns(30'000);  // guest code between HLE calls
    }
    stop.store(true);
    hog.join();
    const auto& s = lock.stats();
    const uint64_t blocked = s.blocked.load();
    return {n ? static_cast<double>(wait_ns) / n : 0.0,
            blocked ? static_cast<double>(s.rewaits.load()) / blocked : 0.0, blocked, s.wake_spun.load(),
            s.handoffs.load(), n};
}
void test_wake_spin_barging() {
    const BargeResult off = run_barging(0);
    const BargeResult on = run_barging(100'000);
    std::printf("  barging off: waiter acq %llu mean wait %.1f us, blocked %llu, rewaits/block %.2f, handoffs %llu\n",
                static_cast<unsigned long long>(off.acquisitions), off.mean_wait_ns / 1e3,
                static_cast<unsigned long long>(off.blocked), off.rewaits_per_block,
                static_cast<unsigned long long>(off.handoffs));
    std::printf("  barging on : waiter acq %llu mean wait %.1f us, blocked %llu, rewaits/block %.2f, handoffs %llu, "
                "wake_spun %llu\n",
                static_cast<unsigned long long>(on.acquisitions), on.mean_wait_ns / 1e3,
                static_cast<unsigned long long>(on.blocked), on.rewaits_per_block,
                static_cast<unsigned long long>(on.handoffs), static_cast<unsigned long long>(on.wake_spun));
    require(off.wake_spun == 0, "wake spin off: no wake-spin acquisition (old behaviour)");
    require(on.blocked == 0 || on.wake_spun > 0, "wake spin on: woken waiters take the next release");
    require(on.acquisitions > 100 && off.acquisitions > 100, "barging: the waiter keeps acquiring in both modes");
}

void test_try_lock() {
    gh::HandoffLock lock;
    require(lock.try_lock(), "try_lock on a free lock");
    require(!lock.try_lock(), "try_lock on a held lock fails");
    lock.unlock();
    require(lock.try_lock(), "try_lock after unlock");
    lock.unlock();
}

// Lockable: condition_variable_any waits release and re-take the lock (the scheduler's sched_cv / worker_cv).
void test_condition_variable_any() {
    gh::HandoffLock lock;
    std::condition_variable_any cv;
    bool ready = false;
    int seen = 0;
    std::thread consumer([&] {
        std::unique_lock<gh::HandoffLock> g(lock);
        cv.wait(g, [&] { return ready; });
        seen = 1;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    {
        std::unique_lock<gh::HandoffLock> g(lock);
        ready = true;
    }
    cv.notify_all();
    consumer.join();
    require(seen == 1, "condition_variable_any over HandoffLock");
}

void test_config_env() {
    setenv("NWIIU_GATE_SPIN_US", "45", 1);
    setenv("NWIIU_GATE_STARVE_US", "7", 1);  // out of range -> default
    setenv("NWIIU_GATE_SAFETY_MS", "0", 1);
    const auto c = gh::config_from_env();
    require(c.spin_ns == 45'000 && c.starve_ns == 1'000'000 && c.safety_ms == 0, "env config + range check");
    require(c.wake_spin_ns == 0, "wake spin is off unless NWIIU_GATE_WAKE_SPIN_US is set");
    setenv("NWIIU_GATE_WAKE_SPIN_US", "60", 1);
    require(gh::config_from_env().wake_spin_ns == 60'000, "NWIIU_GATE_WAKE_SPIN_US read");
    setenv("NWIIU_GATE_WAKE_SPIN_US", "5000", 1);  // out of range -> off
    require(gh::config_from_env().wake_spin_ns == 0, "NWIIU_GATE_WAKE_SPIN_US out of range = off");
    unsetenv("NWIIU_GATE_WAKE_SPIN_US");
    unsetenv("NWIIU_GATE_SPIN_US");
    unsetenv("NWIIU_GATE_STARVE_US");
    unsetenv("NWIIU_GATE_SAFETY_MS");
    const auto d = gh::config_from_env();
    require(d.spin_ns == 30'000 && d.starve_ns == 1'000'000 && d.safety_ms == 20 && d.wake_spin_ns == 0,
            "env defaults");
}
}  // namespace

// nxsync28 NWIIU_GATE_SPIN_MAIN_US: the thread that set its own spin budget gets a lock held 5 ms by spinning;
// a thread without it blocks as before; the GX2-tagged lock ignores the budget.
void test_main_spin() {
    gh::Config cfg;
    cfg.spin_ns = 30'000;
    cfg.starve_ns = 0;
    const auto waits = [&](uint32_t spin_ns, nwii::runtime::thrcensus::Cause cause) {
        gh::HandoffLock lock(cfg);
        lock.set_cause(cause);
        std::atomic<bool> ready{false};
        lock.lock();
        std::thread t([&] {
            gh::t_gate_spin_ns = spin_ns;
            ready = true;
            lock.lock();
            lock.unlock();
        });
        while (!ready) std::this_thread::yield();
        busy_ns(5'000'000);
        lock.unlock();
        t.join();
        return lock.stats().blocked.load();
    };
    namespace tc = nwii::runtime::thrcensus;
    require(waits(0, tc::kGate) == 1, "main spin off: blocks");
    require(waits(2'000'000'000u, tc::kGate) == 0, "main spin on: taken while spinning");
    require(waits(2'000'000'000u, tc::kGx2) == 1, "main spin ignored by the GX2 lock");
}

int main() {
    test_main_spin();
    test_try_lock();
    test_config_env();
    test_condition_variable_any();
    test_fifo_order(0);
    test_fifo_order(50'000);
    test_exclusion(3, 50000, gh::Config{}, "default config, 3 threads");
    test_no_lost_wakeup();
    test_flag_never_wedges();
    test_fairness();
    test_fairness(100'000, 400'000);  // 0.4 ms hog holds > 0.1 ms wake spin, 0.2 ms starvation bound
    test_wake_spin_safety();
    test_wake_spin_barging();
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}

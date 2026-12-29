// SPDX-License-Identifier: MPL-2.0
// (yoshi-exp) runtime/src/hle/yexp_mp_quiet.h: the MP task queues' lock, change notification and waiter count, plain
// and YEXP_MP_QUIET=1. Synthetic: a counter stands in for the queue state. Build: tools/swhdbase/test_rdvfast.sh
// (ASan+UBSan and TSan).
#include "hle/yexp_mp_quiet.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
using namespace std::chrono_literals;

#define CHECK(x)                                                              \
    do {                                                                      \
        if (!(x)) {                                                           \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {
// waits as MPWaitTaskQ does (lock, count, wait on the predicate) but with a long deadline: a lost wake shows up as a
// timeout, never as a hang
bool wait_until(yexp_mp::Sync& s, const uint64_t& state, uint64_t want, std::chrono::milliseconds limit = 5000ms) {
    yexp_mp::lock(s);
    std::unique_lock<std::mutex> lk(s.m, std::adopt_lock);
    yexp_mp::Waiter w(s);
    return s.cv.wait_for(lk, limit, [&] { return state >= want; });
}

void counting(bool quiet) {
    yexp_mp::Sync s;
    s.quiet = quiet;
    {
        yexp_mp::lock(s);
        std::unique_lock<std::mutex> lk(s.m, std::adopt_lock);
        CHECK(s.waiters == 0);
        {
            yexp_mp::Waiter a(s), b(s);
            CHECK(s.waiters == 2);
        }
        CHECK(s.waiters == 0);
    }
    // the guard holds the lock for its lifetime and releases it (also with a change and no waiter)
    {
        yexp_mp::Guard g(s);
        CHECK(!s.m.try_lock());
        g.changed();
    }
    CHECK(s.m.try_lock());
    s.m.unlock();
    yexp_mp::changed_locked(s);  // (no waiter: nothing to do, must not block)
    // notifications: plain = one per change (with or without waiters); quiet = none without a waiter, one per guard
    // (not per change) with one
    const uint64_t n0 = s.notifies.load();
    {
        yexp_mp::Guard g(s);
        g.changed();
        g.changed();
    }
    CHECK(s.notifies.load() - n0 == (quiet ? 0u : 2u));
    {
        yexp_mp::Guard g(s);  // no change: never a notify
    }
    CHECK(s.notifies.load() - n0 == (quiet ? 0u : 2u));
    {
        std::lock_guard<std::mutex> lk(s.m);
        s.waiters = 1;  // (as if one waited)
    }
    {
        yexp_mp::Guard g(s);
        g.changed();
        g.changed();
        CHECK(s.notifies.load() - n0 == (quiet ? 0u : 4u));  // quiet: not while the lock is held
    }
    CHECK(s.notifies.load() - n0 == (quiet ? 1u : 4u));
    {
        yexp_mp::Guard g(s);
    }
    CHECK(s.notifies.load() - n0 == (quiet ? 1u : 4u));
    {
        std::lock_guard<std::mutex> lk(s.m);
        yexp_mp::changed_locked(s);
        s.waiters = 0;
        yexp_mp::changed_locked(s);
    }
    CHECK(s.notifies.load() - n0 == (quiet ? 2u : 6u));
}

// one waiter, one change after it parked: woken in both modes, with the count back to 0 afterwards
void single_wake(bool quiet) {
    yexp_mp::Sync s;
    s.quiet = quiet;
    uint64_t state = 0;
    std::atomic<int> ok{0};
    std::thread t([&] { ok = wait_until(s, state, 1) ? 1 : 2; });
    for (;;) {  // until it is counted (it is then inside the wait or about to check under the lock)
        {
            std::lock_guard<std::mutex> lk(s.m);
            if (s.waiters == 1) break;
        }
        std::this_thread::sleep_for(1ms);
    }
    {
        yexp_mp::Guard g(s);
        state = 1;
        g.changed();
    }
    t.join();
    CHECK(ok.load() == 1);
    std::lock_guard<std::mutex> lk(s.m);
    CHECK(s.waiters == 0);
}

// a change in the unique_lock form (MPTermTaskQ) wakes a waiter too
void locked_change(bool quiet) {
    yexp_mp::Sync s;
    s.quiet = quiet;
    uint64_t state = 0;
    std::atomic<int> ok{0};
    std::thread t([&] { ok = wait_until(s, state, 1) ? 1 : 2; });
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(s.m);
            if (s.waiters == 1) break;
        }
        std::this_thread::sleep_for(1ms);
    }
    {
        yexp_mp::lock(s);
        std::unique_lock<std::mutex> lk(s.m, std::adopt_lock);
        state = 1;
        yexp_mp::changed_locked(s);
    }
    t.join();
    CHECK(ok.load() == 1);
}

// stress: producers change the state step by step (each under the guard), waiters wait for random targets; every wait
// must end before its deadline (no lost wake with the notify outside the lock and only for counted waiters)
void stress(bool quiet, int rounds) {
    for (int r = 0; r < rounds; r++) {
        yexp_mp::Sync s;
        s.quiet = quiet;
        uint64_t state = 0;
        constexpr int kSteps = 200, kWaiters = 4, kProducers = 2;
        std::atomic<int> bad{0};
        std::vector<std::thread> t;
        for (int w = 0; w < kWaiters; w++)
            t.emplace_back([&, w] {
                for (uint64_t want = 1 + w; want <= kSteps; want += 7 + w)
                    if (!wait_until(s, state, want)) bad++;
            });
        for (int p = 0; p < kProducers; p++)
            t.emplace_back([&] {
                for (int i = 0; i < kSteps / kProducers; i++) {
                    yexp_mp::Guard g(s);
                    state++;
                    g.changed();
                    if (i % 16 == 0) std::this_thread::yield();
                }
            });
        for (auto& x : t) x.join();
        CHECK(bad.load() == 0);
        CHECK(state == kSteps);
        CHECK(s.waiters == 0);
    }
    printf("yexp_mp_quiet: %s stress %d rounds ok\n", quiet ? "quiet" : "plain", rounds);
}
}  // namespace

int main(int argc, char** argv) {
    const int scale = argc > 1 ? atoi(argv[1]) : 1;
    for (bool q : {false, true}) {
        counting(q);
        single_wake(q);
        locked_change(q);
        stress(q, 50 * scale);
    }
    puts("yexp_mp_quiet: ok");
    return 0;
}

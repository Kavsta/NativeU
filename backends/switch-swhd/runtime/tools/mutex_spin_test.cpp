// SPDX-License-Identifier: MPL-2.0
// (base/p7) YEXP_MUTEX_SPIN_US (runtime/src/mutex_spin.h): the core-1 spinner on a held guest mutex. The harness locks
// the way threads.cpp's mutex_lock does (the spin, then the host mutex, the owner claimed or a park on the condition
// variable; the owner's atomic copy written under the mutex at every change), so the claim rules are the same.
// Build: tools/swhdbase/test_rdvfast.sh (ASan+UBSan and TSan).
#include "mutex_spin.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>
using namespace std::chrono_literals;

#define CHECK(x)                                                                  \
    do {                                                                          \
        if (!(x)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); \
            std::abort();                                                         \
        }                                                                         \
    } while (0)

namespace {
struct Hooks {
    int before = 0;
    uint64_t now_ns() {
        return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    void relax() { std::this_thread::yield(); }
    void before_spin() { before++; }
};
// threads.cpp's HMutex and its lock / unlock, minus the scheduler
struct Mutex {
    std::mutex m;
    std::condition_variable cv;
    const void* owner = nullptr;
    int count = 0;
    uint32_t waiters = 0;
    threads::MutexFast fast;
    threads::MutexSpinCounters ctr;
    void lock(const void* self, uint64_t spin_ns, Hooks& h) {
        if (spin_ns) threads::mutex_spin(fast, self, spin_ns, ctr, h);
        std::unique_lock<std::mutex> lk(m);
        if (owner == self) {
            count++;
            return;
        }
        if (owner) {
            waiters++;
            cv.wait(lk, [&] { return owner == nullptr; });
            waiters--;
        }
        owner = self;
        fast.set_owner(self);
        count = 1;
    }
    void unlock() {
        bool wake;
        {
            std::lock_guard<std::mutex> lk(m);
            if (--count > 0) return;
            owner = nullptr;
            fast.set_owner(nullptr);
            count = 0;
            wake = waiters != 0;
        }
        if (wake) cv.notify_one();
    }
};
int g_a, g_b;  // owners
}  // namespace

int main(int argc, char** argv) {
    const int scale = argc > 1 ? atoi(argv[1]) : 1;
    // no spin: free, own (recursive), budget 0
    {
        Mutex mx;
        Hooks h;
        CHECK(!threads::mutex_spin(mx.fast, &g_a, 1'000'000, mx.ctr, h));  // free
        mx.lock(&g_a, 1'000'000, h);
        CHECK(mx.fast.owner.load() == &g_a);
        CHECK(!threads::mutex_spin(mx.fast, &g_a, 1'000'000, mx.ctr, h));  // the caller's own
        mx.lock(&g_a, 1'000'000, h);                                        // recursive
        CHECK(mx.count == 2);
        CHECK(!threads::mutex_spin(mx.fast, &g_b, 0, mx.ctr, h));          // no budget
        CHECK(mx.ctr.spin_hit == 0 && mx.ctr.spin_miss == 0 && mx.ctr.spin_skip == 0 && h.before == 0);
        mx.unlock();
        CHECK(mx.fast.owner.load() == &g_a);  // still held once
        mx.unlock();
        CHECK(mx.fast.owner.load() == nullptr && mx.count == 0);
    }
    // a miss (held past the budget), then the gate: skipped until the 16th lock, which probes
    {
        Mutex mx;
        Hooks h;
        mx.lock(&g_a, 0, h);
        const auto t0 = std::chrono::steady_clock::now();
        CHECK(!threads::mutex_spin(mx.fast, &g_b, 2'000'000, mx.ctr, h));
        CHECK(std::chrono::steady_clock::now() - t0 >= 2ms);  // the whole budget spun
        CHECK(mx.ctr.spin_miss == 1 && h.before == 1);
        for (int i = 1; i < 16; i++) CHECK(!threads::mutex_spin(mx.fast, &g_b, 2'000'000, mx.ctr, h));
        CHECK(mx.ctr.spin_skip == 15 && mx.ctr.spin_miss == 1);
        // the 16th: a probe; the owner lets go meanwhile -> hit, the gate open again
        std::thread rel([&] {
            std::this_thread::sleep_for(1ms);
            mx.unlock();
        });
        CHECK(threads::mutex_spin(mx.fast, &g_b, 2'000'000'000ull, mx.ctr, h));
        rel.join();
        CHECK(mx.ctr.spin_hit == 1 && mx.fast.skip.load() == 0);
        // open gate, free mutex: no spin, no counters
        CHECK(!threads::mutex_spin(mx.fast, &g_b, 2'000'000, mx.ctr, h));
        CHECK(mx.ctr.spin_hit == 1 && mx.ctr.spin_miss == 1 && mx.ctr.spin_skip == 15);
    }
    // the release with a waiter parked: the spinner and the woken waiter race for the claim (as the plain path's barging
    // locker); whoever loses waits, never two owners, and both get it
    {
        Mutex mx;
        Hooks h;
        mx.lock(&g_a, 0, h);
        std::atomic<bool> bHas{false};
        std::thread b([&] {
            Hooks hb;
            mx.lock(&g_b, 0, hb);  // parks on the condition variable: claims at the unlock's wake
            bHas = true;
            std::this_thread::sleep_for(2ms);
            mx.unlock();
        });
        for (;;) {  // until b waits
            std::lock_guard<std::mutex> lk(mx.m);
            if (mx.waiters == 1) break;
        }
        mx.unlock();
        int c = 0;
        mx.lock(&c, 1'000'000'000ull, h);  // the spinner: the owner copy may show b or nobody; it ends up the owner
        {
            std::lock_guard<std::mutex> lk(mx.m);
            CHECK(mx.owner == &c && mx.count == 1);
        }
        const bool bFirst = bHas;
        mx.unlock();
        b.join();
        CHECK(bHas);
        printf("mutex_spin: claim race won by %s\n", bFirst ? "the woken waiter" : "the spinner");
    }
    // mutual exclusion under load: 3 threads, one spinning, a plain counter under the guest mutex
    {
        Mutex mx;
        long counter = 0;
        const int rounds = 2000 * scale;
        auto worker = [&](const void* self, uint64_t spin) {
            Hooks h;
            for (int i = 0; i < rounds; i++) {
                mx.lock(self, spin, h);
                const long v = counter;
                if (i % 64 == 0) std::this_thread::yield();
                counter = v + 1;
                mx.unlock();
            }
        };
        int s0 = 0, s1 = 1, s2 = 2;
        std::thread t1(worker, &s1, 0), t2(worker, &s2, 0);
        worker(&s0, 50'000);
        t1.join();
        t2.join();
        CHECK(counter == 3L * rounds);
        CHECK(mx.owner == nullptr && mx.fast.owner.load() == nullptr);
        printf("mutex_spin: load test hits %llu, misses %llu, skips %llu\n", (unsigned long long)mx.ctr.spin_hit.load(),
               (unsigned long long)mx.ctr.spin_miss.load(), (unsigned long long)mx.ctr.spin_skip.load());
    }
    printf("mutex_spin tests: ok\n");
    return 0;
}

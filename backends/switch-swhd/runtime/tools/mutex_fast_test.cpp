// SPDX-License-Identifier: MPL-2.0
// (yoshispikes2) YEXP_MUTEX_FAST (runtime/src/mutex_fast.h): the guest mutex on an atomic owner word. Synthetic tests:
//   - the old path (threads.cpp mutex_lock / mutex_trylock / mutex_unlock before the word, copied here as OldMutex) and
//     the word give the same results, owner and count on random single-thread sequences of lock / trylock / unlock by
//     several callers (cross-thread unlocks, unlocks of a free mutex, recursion), init and state loads between;
//   - contention: a waiter parks with kWait set, the unlock hands over, init and a state load wake waiters, a thread
//     coming by the fast path after an unlock (barging) does not strand a waiter;
//   - stress: threads x rounds of lock (recursive) / trylock / unlock on a few mutexes, mutual exclusion checked with
//     a plain counter, no lost wake (a watchdog), word and waiters 0 at the end.
// (yoshi-heap-1231) every test also with Lean = true (YEXP_MUTEX_LEAN: the spin copy written relaxed), a step-by-step
// comparison of lean and plain (word, count, copy after every operation) and a stress with lean and plain threads mixed.
// Build: tools/swhdbase/test_rdvfast.sh (ASan+UBSan and TSan; argument = stress scale).
#include "mutex_fast.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <cstdio>
#include <cstdlib>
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
using threads::MutexWord;

struct Mutex {  // threads.cpp's HMutex
    std::mutex m;
    std::condition_variable cv;
    const void* owner = nullptr;
    int count = 0;
    uint32_t waiters = 0;
    threads::MutexFast fast;
    MutexWord mw;
};
std::atomic<uint32_t> g_park_seed{1};
auto park = [](std::unique_lock<std::mutex>& l, auto pred) {
    // the test's park, shaped like threads.cpp park_wait: the host mutex is let go and taken again around the wait
    // (block_begin / park_gate / block_end), with a random delay there. The condition variable is found through the
    // lock's mutex.
    Mutex* mx = reinterpret_cast<Mutex*>(reinterpret_cast<char*>(l.mutex()) - offsetof(Mutex, m));
    while (!pred()) {
        l.unlock();
        if (g_park_seed.fetch_add(0x9E3779B9u, std::memory_order_relaxed) % 3 == 0) std::this_thread::yield();
        l.lock();
        mx->cv.wait(l, pred);
        l.unlock();
        if (g_park_seed.fetch_add(0x9E3779B9u, std::memory_order_relaxed) % 5 == 0) std::this_thread::sleep_for(20us);
        l.lock();
    }
};

// the old path (threads.cpp before YEXP_MUTEX_FAST), minus the spin and the scheduler
struct OldMutex {
    std::mutex m;
    const void* owner = nullptr;
    int count = 0;
    bool trylock(const void* self) {
        std::lock_guard<std::mutex> lk(m);
        if (owner == self) { count++; return true; }
        if (owner) return false;
        owner = self;
        count = 1;
        return true;
    }
    bool unlock() {  // true: freed (threads.cpp then notifies the yield park)
        std::lock_guard<std::mutex> lk(m);
        if (--count > 0) return false;
        owner = nullptr;
        count = 0;
        return true;
    }
};

int g_selves[4];
const void* self_of(int i) { return &g_selves[i]; }

uint64_t s_ = 0x243F6A8885A308D3ull;
uint64_t rnd() { s_ ^= s_ << 13; s_ ^= s_ >> 7; s_ ^= s_ << 17; return s_; }

template <bool L>
void same_as_old() {
    uint64_t ops = 0;
    for (int seq = 0; seq < 2000; seq++) {
        OldMutex o;
        Mutex n;
        for (int i = 0; i < 200; i++, ops++) {
            const int who = int(rnd() % 4);
            const void* self = self_of(who);
            const uint32_t k = uint32_t(rnd() % 100);
            if (k < 35) {  // lock: only when it would not block (free or ours): then lock == trylock in both
                if (o.owner && o.owner != self) continue;
                CHECK(o.trylock(self));
                threads::mw_lock<L>(n, self, uint32_t(who), park);
            } else if (k < 55) {
                CHECK(o.trylock(self) == threads::mw_trylock<L>(n, self, uint32_t(who)));
            } else if (k < 97) {  // unlock by anyone (the owner mostly)
                const void* by = rnd() % 4 ? (o.owner ? o.owner : self) : self;
                CHECK(o.unlock() == threads::mw_unlock<L>(n, by));
            } else if (k < 98) {  // OSInitMutex
                o.owner = nullptr; o.count = 0;
                threads::mw_set(n, nullptr, 0, ~0u);
            } else {  // a state load
                o.owner = rnd() % 2 ? self : nullptr;
                o.count = o.owner ? 1 + int(rnd() % 3) : 0;
                threads::mw_set(n, o.owner, o.count, ~0u);
            }
            CHECK(threads::mw_owner(n.mw) == o.owner);
            CHECK(n.mw.count.load() == o.count);
            CHECK(n.fast.owner.load() == o.owner);
            CHECK(!(n.mw.word.load() & MutexWord::kWait));  // nobody waits here
        }
    }
    printf("same_as_old%s: %llu ops ok\n", L ? " (lean)" : "", (unsigned long long)ops);
}

void wait_until(const std::function<bool()>& f) {
    const auto t0 = std::chrono::steady_clock::now();
    while (!f()) {
        CHECK(std::chrono::steady_clock::now() - t0 < 10s);
        std::this_thread::sleep_for(100us);
    }
}
uint32_t waiters_of(Mutex& mx) {
    std::lock_guard<std::mutex> lk(mx.m);
    return mx.waiters;
}

template <bool L>
void contention() {
    const void* A = self_of(0);
    const void* B = self_of(1);
    const void* C = self_of(2);
    {   // a waiter parks with kWait; the owner's unlock (recursion first) hands over
        Mutex mx;
        threads::mw_lock<L>(mx, A, 0, park);
        threads::mw_lock<L>(mx, A, 0, park);
        CHECK(mx.mw.count.load() == 2 && mx.mw.word.load() == threads::mw_self(A));
        std::atomic<bool> got{false};
        std::thread tb([&] { threads::mw_lock<L>(mx, B, 1, park); got = true; });
        wait_until([&] { return waiters_of(mx) == 1 && (mx.mw.word.load() & MutexWord::kWait); });
        CHECK(!threads::mw_trylock<L>(mx, C, 2));
        CHECK(!threads::mw_unlock<L>(mx, A));  // count 2 -> 1
        std::this_thread::sleep_for(2ms);
        CHECK(!got && threads::mw_owner(mx.mw) == A);
        CHECK(threads::mw_unlock<L>(mx, A));
        tb.join();
        CHECK(got && threads::mw_owner(mx.mw) == B && mx.mw.count.load() == 1 && waiters_of(mx) == 0);
        CHECK(mx.mw.word.load() == threads::mw_self(B));  // the only waiter: no kWait kept
        CHECK(mx.fast.owner.load() == B);
        CHECK(threads::mw_unlock<L>(mx, B) && mx.mw.word.load() == 0 && mx.fast.owner.load() == nullptr);
    }
    {   // two waiters: the first to claim keeps kWait for the other; both get it in turn
        Mutex mx;
        threads::mw_lock<L>(mx, A, 0, park);
        std::atomic<int> done{0};
        std::thread tb([&] { threads::mw_lock<L>(mx, B, 1, park); done++; threads::mw_unlock<L>(mx, B); });
        std::thread tc([&] { threads::mw_lock<L>(mx, C, 2, park); done++; threads::mw_unlock<L>(mx, C); });
        wait_until([&] { return waiters_of(mx) == 2; });
        threads::mw_unlock<L>(mx, A);
        tb.join();
        tc.join();
        CHECK(done == 2 && mx.mw.word.load() == 0 && waiters_of(mx) == 0);
    }
    {   // a cross-thread unlock (the old rule): count - 1, at 0 free and a waiter woken
        Mutex mx;
        threads::mw_lock<L>(mx, A, 0, park);
        threads::mw_lock<L>(mx, A, 0, park);
        std::atomic<bool> got{false};
        std::thread tb([&] { threads::mw_lock<L>(mx, B, 1, park); got = true; });
        wait_until([&] { return waiters_of(mx) == 1; });
        CHECK(!threads::mw_unlock<L>(mx, C));
        CHECK(threads::mw_owner(mx.mw) == A && mx.mw.count.load() == 1);
        CHECK(threads::mw_unlock<L>(mx, C));
        tb.join();
        CHECK(got && threads::mw_owner(mx.mw) == B);
        threads::mw_unlock<L>(mx, B);
    }
    {   // OSInitMutex while held with a waiter: free, the waiter claims it
        Mutex mx;
        threads::mw_lock<L>(mx, A, 0, park);
        std::atomic<bool> got{false};
        std::thread tb([&] { threads::mw_lock<L>(mx, B, 1, park); got = true; });
        wait_until([&] { return waiters_of(mx) == 1; });
        threads::mw_set(mx, nullptr, 0, ~0u);
        tb.join();
        CHECK(got && threads::mw_owner(mx.mw) == B);
        threads::mw_unlock<L>(mx, B);
    }
    {   // a state load gives it to C while B waits: B parks again (kWait set again), C's unlock wakes B
        Mutex mx;
        threads::mw_lock<L>(mx, A, 0, park);
        std::atomic<bool> got{false};
        std::thread tb([&] { threads::mw_lock<L>(mx, B, 1, park); got = true; });
        wait_until([&] { return waiters_of(mx) == 1; });
        threads::mw_set(mx, C, 3, 2);
        wait_until([&] { return (mx.mw.word.load() & MutexWord::kWait) != 0; });
        CHECK(!got && threads::mw_owner(mx.mw) == C && mx.mw.count.load() == 3);
        CHECK(!threads::mw_unlock<L>(mx, C) && !threads::mw_unlock<L>(mx, C) && threads::mw_unlock<L>(mx, C));
        tb.join();
        CHECK(got && threads::mw_owner(mx.mw) == B);
        threads::mw_unlock<L>(mx, B);
    }
    {   // a state load that hands the mutex to the waiter itself
        Mutex mx;
        threads::mw_lock<L>(mx, A, 0, park);
        std::atomic<bool> got{false};
        std::thread tb([&] { threads::mw_lock<L>(mx, B, 1, park); got = true; });
        wait_until([&] { return waiters_of(mx) == 1; });
        threads::mw_set(mx, B, 2, 1);
        tb.join();
        CHECK(got && threads::mw_owner(mx.mw) == B && mx.mw.count.load() == 2 && waiters_of(mx) == 0);  // the saved count
        CHECK(!threads::mw_unlock<L>(mx, B) && threads::mw_unlock<L>(mx, B));
        CHECK(mx.mw.word.load() == 0);
    }
    {   // two waiters, a state load hands the mutex to the second one: both are woken (the first parks again)
        Mutex mx;
        threads::mw_lock<L>(mx, A, 0, park);
        std::atomic<bool> gotb{false}, gotc{false};
        std::thread tb([&] { threads::mw_lock<L>(mx, B, 1, park); gotb = true; });
        wait_until([&] { return waiters_of(mx) == 1; });
        std::thread tc([&] { threads::mw_lock<L>(mx, C, 2, park); gotc = true; });
        wait_until([&] { return waiters_of(mx) == 2; });
        threads::mw_set(mx, C, 1, 2);
        tc.join();
        CHECK(gotc && !gotb && threads::mw_owner(mx.mw) == C);
        CHECK(threads::mw_unlock<L>(mx, C));
        tb.join();
        CHECK(gotb && threads::mw_owner(mx.mw) == B);
        threads::mw_unlock<L>(mx, B);
        CHECK(mx.mw.word.load() == 0 && waiters_of(mx) == 0);
    }
    {   // barging: after the unlock a third thread takes the free word by the fast path before the woken waiter; the
        // waiter sets kWait again, so the barger's unlock goes the slow way and wakes it
        int barges = 0;
        for (int round = 0; round < 200; round++) {
            Mutex mx;
            threads::mw_lock<L>(mx, A, 0, park);
            std::atomic<bool> got{false};
            std::thread tb([&] { threads::mw_lock<L>(mx, B, 1, park); got = true; });
            wait_until([&] { return waiters_of(mx) == 1; });
            std::atomic<bool> barged{false};
            std::thread tc([&] {  // until it has barged in, or B got there first (B keeps it: no barging this round)
                while (!got) {
                    if (threads::mw_trylock<L>(mx, C, 2)) {
                        barged = true;
                        std::this_thread::sleep_for(50us);
                        threads::mw_unlock<L>(mx, C);
                        break;
                    }
                    std::this_thread::yield();
                }
            });
            threads::mw_unlock<L>(mx, A);
            tc.join();
            tb.join();
            CHECK(got && threads::mw_owner(mx.mw) == B);
            threads::mw_unlock<L>(mx, B);
            CHECK(mx.mw.word.load() == 0 && waiters_of(mx) == 0);
            barges += barged;
        }
        printf("barging: C took the mutex before the woken waiter in %d of 200 rounds\n", barges);
    }
    printf("contention%s: ok\n", L ? " (lean)" : "");
}

template <bool L>
void stress(int scale) {
    constexpr int kThreads = 6, kMutexes = 3;
    Mutex mx[kMutexes];
    long counter[kMutexes] = {};
    std::atomic<int> inside[kMutexes] = {};
    std::atomic<long> ops{0}, try_ok{0}, try_fail{0};  // (only read after the joins / by the watchdog)
    const int rounds = 20000 * scale;
    std::vector<std::thread> ts;
    for (int t = 0; t < kThreads; t++)
        ts.emplace_back([&, t] {
            uint64_t r = 0x9E3779B97F4A7C15ull * uint64_t(t + 1);
            static int selves[kThreads];
            const void* self = &selves[t];
            for (int i = 0; i < rounds; i++) {
                r ^= r << 13; r ^= r >> 7; r ^= r << 17;
                const int k = int(r % kMutexes);
                const bool use_try = (r >> 8) % 4 == 0, recurse = (r >> 12) % 3 == 0;
                if (use_try) {
                    if (!threads::mw_trylock<L>(mx[k], self, uint32_t(t))) { try_fail.fetch_add(1, std::memory_order_relaxed); continue; }
                    try_ok.fetch_add(1, std::memory_order_relaxed);
                } else {
                    threads::mw_lock<L>(mx[k], self, uint32_t(t), park);
                }
                CHECK(inside[k].fetch_add(1, std::memory_order_relaxed) == 0);  // relaxed: the order must come from the mutex word (TSan)
                if (recurse) {
                    threads::mw_lock<L>(mx[k], self, uint32_t(t), park);
                    CHECK(mx[k].mw.count.load() == 2);
                    CHECK(!threads::mw_unlock<L>(mx[k], self));
                }
                counter[k]++;
                if ((r >> 20) % 64 == 0) std::this_thread::yield();
                CHECK(inside[k].fetch_sub(1, std::memory_order_relaxed) == 1);
                CHECK(threads::mw_unlock<L>(mx[k], self));
                ops.fetch_add(1, std::memory_order_relaxed);
            }
        });
    std::atomic<bool> finished{false};
    std::thread dog([&] {  // a lost wake shows as no progress
        long last = -1;
        int still = 0;
        while (!finished) {
            std::this_thread::sleep_for(500ms);
            const long now = ops.load();
            still = now == last ? still + 1 : 0;
            if (still >= 40) { fprintf(stderr, "stress: no progress for 20 s (lost wake?)\n"); std::abort(); }
            last = now;
        }
    });
    for (auto& t : ts) t.join();
    finished = true;
    dog.join();
    long total = 0;
    for (int k = 0; k < kMutexes; k++) {
        total += counter[k];
        CHECK(mx[k].mw.word.load() == 0 && waiters_of(mx[k]) == 0 && mx[k].fast.owner.load() == nullptr);
    }
    CHECK(total == ops.load());
    printf("stress%s: %d threads x %d rounds on %d mutexes: %ld critical sections (%ld trylock ok, %ld refused) ok\n", L ? " (lean)" : "", kThreads,
           rounds, kMutexes, total, try_ok.load(), try_fail.load());
}

// (yoshi-heap-1231) the same random single-thread sequence on two mutexes, one through the plain fast paths and one
// through the lean ones: the word, the count, the spin copy and every return value agree after every operation
void lean_vs_plain() {
    uint64_t ops = 0;
    for (int seq = 0; seq < 2000; seq++) {
        Mutex p, l;
        for (int i = 0; i < 200; i++, ops++) {
            const int who = int(rnd() % 4);
            const void* self = self_of(who);
            const uint32_t k = uint32_t(rnd() % 100);
            const void* own = threads::mw_owner(p.mw);
            if (k < 35) {
                if (own && own != self) continue;
                threads::mw_lock<false>(p, self, uint32_t(who), park);
                threads::mw_lock<true>(l, self, uint32_t(who), park);
            } else if (k < 55) {
                CHECK(threads::mw_trylock<false>(p, self, uint32_t(who)) == threads::mw_trylock<true>(l, self, uint32_t(who)));
            } else if (k < 97) {
                const void* by = rnd() % 4 ? (own ? own : self) : self;
                CHECK(threads::mw_unlock<false>(p, by) == threads::mw_unlock<true>(l, by));
            } else {
                const void* o = rnd() % 2 ? self : nullptr;
                const int n = o ? 1 + int(rnd() % 3) : 0;
                threads::mw_set(p, o, n, uint32_t(who));
                threads::mw_set(l, o, n, uint32_t(who));
            }
            CHECK(p.mw.word.load() == l.mw.word.load());
            CHECK(p.mw.count.load() == l.mw.count.load());
            CHECK(p.fast.owner.load() == l.fast.owner.load());
            CHECK(p.fast.owner_core.load() == l.fast.owner_core.load());
        }
    }
    {   // the lean clear leaves another owner's copy alone (A's late clear after B claimed)
        Mutex mx;
        mx.fast.set_owner(self_of(1), 1);
        threads::mw_clear_copy<true>(mx, self_of(0));
        CHECK(mx.fast.owner.load() == self_of(1));
        threads::mw_clear_copy<true>(mx, self_of(1));
        CHECK(mx.fast.owner.load() == nullptr);
    }
    printf("lean_vs_plain: %llu ops ok\n", (unsigned long long)ops);
}

// (yoshi-heap-1231) lean and plain threads on the same mutexes (the build uses one mode for the whole run; this checks
// that the two share the word protocol): mutual exclusion, no lost wake, all free at the end
void mixed_stress(int scale) {
    constexpr int kThreads = 6, kMutexes = 2;
    Mutex mx[kMutexes];
    long counter[kMutexes] = {};
    std::atomic<int> inside[kMutexes] = {};
    std::atomic<long> ops{0};
    const int rounds = 15000 * scale;
    std::vector<std::thread> ts;
    for (int t = 0; t < kThreads; t++)
        ts.emplace_back([&, t] {
            uint64_t r = 0xD1B54A32D192ED03ull * uint64_t(t + 1);
            static int selves[kThreads];
            const void* self = &selves[t];
            const bool lean = t % 2 == 0;
            for (int i = 0; i < rounds; i++) {
                r ^= r << 13; r ^= r >> 7; r ^= r << 17;
                const int k = int(r % kMutexes);
                if (lean) threads::mw_lock<true>(mx[k], self, uint32_t(t), park);
                else threads::mw_lock<false>(mx[k], self, uint32_t(t), park);
                CHECK(inside[k].fetch_add(1, std::memory_order_relaxed) == 0);
                counter[k]++;
                if ((r >> 20) % 64 == 0) std::this_thread::yield();
                CHECK(inside[k].fetch_sub(1, std::memory_order_relaxed) == 1);
                CHECK(lean ? threads::mw_unlock<true>(mx[k], self) : threads::mw_unlock<false>(mx[k], self));
                ops.fetch_add(1, std::memory_order_relaxed);
            }
        });
    for (auto& t : ts) t.join();
    long total = 0;
    for (int k = 0; k < kMutexes; k++) {
        total += counter[k];
        CHECK(mx[k].mw.word.load() == 0 && waiters_of(mx[k]) == 0 && mx[k].fast.owner.load() == nullptr);
    }
    CHECK(total == ops.load() && total == long(kThreads) * rounds);
    printf("mixed_stress: %d threads (half lean) x %d rounds: ok\n", kThreads, rounds);
}
}  // namespace

int main(int argc, char** argv) {
    const int scale = argc > 1 ? atoi(argv[1]) : 1;
    same_as_old<false>();
    contention<false>();
    stress<false>(scale > 0 ? scale : 1);
    // (yoshi-heap-1231) YEXP_MUTEX_LEAN: the same tests on the lean fast paths (spin copy relaxed), plus lean and plain
    // callers mixed on one mutex (the slow paths are shared)
    same_as_old<true>();
    contention<true>();
    stress<true>(scale > 0 ? scale : 1);
    lean_vs_plain();
    mixed_stress(scale > 0 ? scale : 1);
    printf("mutex_fast_test: ok\n");
    return 0;
}

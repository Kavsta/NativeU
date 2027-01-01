// SPDX-License-Identifier: MPL-2.0
// (yoshi-heap-1231) YEXP_MUTEX_LEAN (runtime/src/yield_watch.h): the watched buckets of the idle yield park. Synthetic:
//   - maybe() is true for every address while it is watched (any number of watchers, shared buckets), false for every
//     address once all watchers have left; bucket() spreads real-looking mutex addresses;
//   - yield_should_notify: never without a freed mutex or without a parked thread; without lean always (the old rule);
//     with lean exactly when the address may be watched;
//   - the park protocol of threads.cpp (watchers register under the park mutex and wait for the unlock generation;
//     unlockers notify through the filter): every unlock made after a watcher registered wakes it (no wait reaches its
//     time limit when the unlocks keep coming), unwatched mutexes never take the park mutex.
// Build: tools/swhdbase/test_rdvfast.sh (ASan+UBSan and TSan; argument = scale).
#include "yield_watch.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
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
using threads::YieldWatch;

uint64_t s_ = 0x9E3779B97F4A7C15ull;
uint64_t rnd() { s_ ^= s_ << 13; s_ ^= s_ >> 7; s_ ^= s_ << 17; return s_; }

void buckets() {
    YieldWatch w;
    for (uint32_t a = 0x10000000u; a < 0x10100000u; a += 4) CHECK(!w.maybe(a));
    // random add / remove sequences against a multiset model
    std::unordered_map<uint32_t, int> model;
    std::vector<uint32_t> addrs;
    for (int i = 0; i < 40; i++) addrs.push_back(0x10200000u + uint32_t(rnd() % 0x100000u) * 4u);
    uint64_t checks = 0;
    for (int step = 0; step < 200000; step++) {
        const uint32_t a = addrs[rnd() % addrs.size()];
        if (rnd() % 2 || model[a] == 0) { w.add(a); model[a]++; }
        else { w.remove(a); model[a]--; }
        for (uint32_t b : addrs) {
            if (model[b] > 0) CHECK(w.maybe(b));  // watched: never skipped
            checks++;
        }
    }
    for (auto& [a, n] : model) while (n-- > 0) w.remove(a);
    for (uint32_t b : addrs) CHECK(!w.maybe(b));  // all left: every bucket 0 again
    for (uint32_t i = 0; i < YieldWatch::kBuckets; i++) CHECK(w.n[i].load() == 0);
    // spread: 4-byte aligned addresses of one area land in many buckets (a hash, not the low bits)
    std::set<uint32_t> used;
    for (uint32_t a = 0x102C1C00u; a < 0x102C1C00u + 64 * 0x40; a += 0x40) used.insert(YieldWatch::bucket(a));
    CHECK(used.size() >= YieldWatch::kBuckets / 2);
    for (uint32_t a = 0; a < 4096; a += 4) CHECK(YieldWatch::bucket(a) < YieldWatch::kBuckets);
    printf("buckets: %llu checks ok, %zu of %u buckets for 64 nearby mutexes\n", (unsigned long long)checks, used.size(),
           YieldWatch::kBuckets);
}

void decision() {
    YieldWatch w;
    const uint32_t a = 0x102C1CB8u, b = 0x10400000u;
    CHECK(YieldWatch::bucket(a) != YieldWatch::bucket(b));
    for (int lean = 0; lean < 2; lean++) {
        CHECK(!threads::yield_should_notify(false, 1, lean, w, a));
        CHECK(!threads::yield_should_notify(true, 0, lean, w, a));
        CHECK(!threads::yield_should_notify(false, 0, lean, w, a));
    }
    CHECK(threads::yield_should_notify(true, 1, false, w, a));   // old rule: any parked thread
    CHECK(!threads::yield_should_notify(true, 1, true, w, a));   // lean: nobody watches a
    w.add(b);
    CHECK(!threads::yield_should_notify(true, 1, true, w, a));
    CHECK(threads::yield_should_notify(true, 1, true, w, b));
    w.add(a);
    CHECK(threads::yield_should_notify(true, 3, true, w, a));
    w.remove(a);
    w.remove(b);
    CHECK(!threads::yield_should_notify(true, 1, true, w, b));
    // the mode and the register helpers threads.cpp calls
    CHECK(threads::lean_mode(true, true) && !threads::lean_mode(true, false) && !threads::lean_mode(false, true));
    YieldWatch f;
    threads::watch_begin(f, true, a);
    CHECK(f.maybe(a));
    threads::watch_begin(f, true, 0);   // nothing watched: no count
    threads::watch_begin(f, false, b);  // not lean: no count
    CHECK(!f.maybe(b));
    threads::watch_end(f, false, b);
    threads::watch_end(f, true, 0);
    threads::watch_end(f, true, a);
    for (uint32_t i = 0; i < YieldWatch::kBuckets; i++) CHECK(f.n[i].load() == 0);
    printf("decision: ok\n");
}

// threads.cpp's park, reduced: watchers wait (with a time limit) for the generation of the mutex they watch; an unlocker
// bumps it through the filter. A watcher that registered before an unlock started is woken by it.
struct Park {
    std::mutex m;
    std::condition_variable cv;
    std::unordered_map<uint32_t, std::pair<int, uint64_t>> watch;
    std::atomic<int> parked{0};
    YieldWatch filter;
    std::atomic<uint64_t> notifies{0}, skipped{0};
    void notify(uint32_t a) {
        notifies.fetch_add(1, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(m);
            auto it = watch.find(a);
            if (it == watch.end()) return;
            it->second.second++;
        }
        cv.notify_all();
    }
    void unlocked(uint32_t a) {  // threads.cpp mutex_unlock, lean
        if (threads::yield_should_notify(true, parked.load(std::memory_order_relaxed), true, filter, a)) notify(a);
        else skipped.fetch_add(1, std::memory_order_relaxed);
    }
    // registers, signals `ready` (under the park mutex), waits; true = woken by an unlock (not the time limit)
    bool wait(uint32_t a, std::atomic<int>& ready, std::chrono::milliseconds limit) {
        std::unique_lock<std::mutex> lk(m);
        auto& e = watch[a];
        e.first++;
        const uint64_t gen0 = e.second;
        threads::watch_begin(filter, true, a);
        parked.fetch_add(1, std::memory_order_relaxed);
        ready.fetch_add(1, std::memory_order_release);
        const bool woken = cv.wait_for(lk, limit, [&] { return watch[a].second != gen0; });
        parked.fetch_sub(1, std::memory_order_relaxed);
        threads::watch_end(filter, true, a);
        if (--watch[a].first == 0) watch.erase(a);
        return woken;
    }
};

void protocol(int scale) {
    Park pk;
    const uint32_t watched = 0x10400000u, busy = 0x102C1CB8u;  // a polled queue's mutex, the heap's mutex
    CHECK(YieldWatch::bucket(watched) != YieldWatch::bucket(busy));
    const int rounds = 300 * scale;
    int woken = 0;
    for (int r = 0; r < rounds; r++) {
        std::atomic<int> ready{0};
        std::atomic<bool> stop{false};
        // the heap's mutex unlocked all the time by another thread: never watched, never takes the park mutex
        std::thread heap([&] { while (!stop.load(std::memory_order_relaxed)) pk.unlocked(busy); });
        bool got = false;
        std::thread w([&] { got = pk.wait(watched, ready, 5s); });
        while (ready.load(std::memory_order_acquire) == 0) std::this_thread::yield();
        pk.unlocked(watched);  // after the registration: must wake it
        w.join();
        stop = true;
        heap.join();
        CHECK(got);
        woken += got;
    }
    CHECK(pk.parked.load() == 0 && pk.watch.empty());
    for (uint32_t i = 0; i < YieldWatch::kBuckets; i++) CHECK(pk.filter.n[i].load() == 0);
    // every notify was for the watched mutex (busy's bucket never had a watcher)
    CHECK(pk.notifies.load() == uint64_t(rounds));
    CHECK(pk.skipped.load() > 0);
    printf("protocol: %d of %d parks woken by the unlock, %llu heap unlocks skipped the park mutex\n", woken, rounds,
           (unsigned long long)pk.skipped.load());
}
}  // namespace

int main(int argc, char** argv) {
    const int scale = argc > 1 ? atoi(argv[1]) : 1;
    buckets();
    decision();
    protocol(scale > 0 ? scale : 1);
    printf("yield_watch_test: ok\n");
    return 0;
}

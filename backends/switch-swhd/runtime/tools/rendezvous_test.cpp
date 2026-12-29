// OSRendezvous semantics (runtime/src/rendezvous.h): arrivals are per core, a waiter passes once
// every core in its mask has arrived. The harness below waits the way the HLE in threads.cpp does:
// the plain path (the shared state behind one mutex, waiters on a condition variable, the caller's
// core marked before the wait; also every wait with a timeout) and (yoshi-exp) the YEXP_RDV_FAST path
// (threads::rdv_fast_wait: notify after the unlock, the core-1 spinner, no re-lock after a wake).
// Every semantic scenario runs in three modes: plain, fast without spin, fast with the core-1 spinner.
// Build: tools/swhdbase/test_rdvfast.sh (ASan+UBSan and TSan).
#include "rendezvous.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <future>
#include <mutex>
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
enum class Mode { Plain, Fast, FastSpin };
const char* mode_name(Mode m) { return m == Mode::Plain ? "plain" : m == Mode::Fast ? "fast" : "fast+spin"; }

struct Rendezvous;
// threads.cpp's hooks, minus the scheduler: park_begin opens the same unlock/lock window threads.cpp has around
// block_begin; park_end can run a test action (a reset while a woken waiter is outside the lock)
struct Hooks {
    Rendezvous* r;
    void lock(std::mutex& m) { m.lock(); }
    void arrived(uint32_t) {}
    uint64_t now_ns() {
        return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    void relax() { std::this_thread::yield(); }
    void before_spin();
    void park_begin(std::unique_lock<std::mutex>& lk) {
        lk.unlock();
        std::this_thread::yield();
        lk.lock();
    }
    void park_end();
};

struct Rendezvous {
    std::mutex m;
    std::condition_variable cv;
    threads::RendezvousCores cores;
    threads::RdvFast fast;
    threads::RdvFastCounters ctr;
    Mode mode = Mode::Plain;
    uint64_t spin_ns = 20'000'000;      // a generous budget: the spin tests decide hit/miss by timing
    std::function<void()> on_park_end;  // (once) test action after a wake, without the lock
    std::atomic<int> parks_ended{0};
    std::atomic<int> spins_begun{0};

    explicit Rendezvous(Mode md = Mode::Plain) : mode(md) {}
    void init() {
        std::lock_guard<std::mutex> lk(m);
        threads::rdv_set(cores, fast, 0);
    }
    void set(uint32_t arrived) {
        std::lock_guard<std::mutex> lk(m);
        threads::rdv_set(cores, fast, arrived);
    }
    // timeout < 0: forever (the fast path in the fast modes); a timeout always takes the plain path (as threads.cpp)
    bool wait(uint32_t core, uint32_t mask, std::chrono::milliseconds timeout = -1ms) {
        if (timeout < 0ms && mode != Mode::Plain) {
            Hooks h{this};
            const uint64_t spin = mode == Mode::FastSpin && core == 1 ? spin_ns : 0;  // the main thread's core only
            threads::rdv_fast_wait(m, cv, cores, fast, core, mask, spin, ctr, h);
            return true;
        }
        std::unique_lock<std::mutex> lk(m);
        cores.arrive(core);
        fast.arrived.store(cores.arrived, std::memory_order_release);
        cv.notify_all();
        auto done = [&] { return cores.complete(mask); };
        fast.parked++;
        bool ok;
        if (timeout < 0ms) {
            cv.wait(lk, done);
            ok = true;
        } else ok = cv.wait_for(lk, timeout, done);
        fast.parked--;
        return ok;
    }
};
void Hooks::before_spin() { r->spins_begun.fetch_add(1); }
void Hooks::park_end() {
    r->parks_ended.fetch_add(1);
    if (r->on_park_end) {
        auto f = std::move(r->on_park_end);
        r->on_park_end = nullptr;
        f();
    }
}

std::future<bool> wait_async(Rendezvous& r, uint32_t core, uint32_t mask, std::chrono::milliseconds timeout = -1ms) {
    return std::async(std::launch::async, [&r, core, mask, timeout] { return r.wait(core, mask, timeout); });
}
// until `n` waiters are parked on the condition variable / core `core` has arrived (the scenario's order made sure)
void until_parked(Rendezvous& r, uint32_t n) {
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(r.m);
            if (r.fast.parked == n) return;
        }
        std::this_thread::sleep_for(1ms);
    }
}
void until_arrived(Rendezvous& r, uint32_t core) {
    while (!(r.fast.arrived.load() & (1u << core))) std::this_thread::yield();
}
bool blocked(std::future<bool>& f) { return f.wait_for(50ms) == std::future_status::timeout; }
bool passes(std::future<bool>& f) { return f.wait_for(5s) == std::future_status::ready && f.get(); }

// ---------------------------------------------------------------- semantics, every mode
void semantics(Mode mode) {
    // one-core mask, the caller on another core: must wait (the WWHD sound start-up: the main
    // thread on core 1 waits with mask 1 for the thread it started on core 0)
    {
        Rendezvous r(mode);
        r.init();
        auto main_wait = wait_async(r, 1, 1);
        CHECK(blocked(main_wait));
        auto worker = wait_async(r, 0, 1 | 2);
        CHECK(passes(worker) && passes(main_wait));
    }
    // the same pair, worker first: the worker waits for core 1, the main thread then passes at once
    {
        Rendezvous r(mode);
        r.init();
        auto worker = wait_async(r, 0, 1 | 2);
        CHECK(blocked(worker));
        CHECK(r.wait(1, 1));
        CHECK(passes(worker));
    }
    // two threads on the same core are one arrival
    {
        Rendezvous r(mode);
        r.init();
        auto a = wait_async(r, 1, 3), b = wait_async(r, 1, 3);
        CHECK(blocked(a) && blocked(b));
        CHECK(r.wait(0, 3));
        CHECK(passes(a) && passes(b));
    }
    // three-core mask, arrivals in every order
    for (int order = 0; order < 6; order++) {
        static const uint32_t perms[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
        Rendezvous r(mode);
        r.init();
        auto first = wait_async(r, perms[order][0], 7);
        auto second = wait_async(r, perms[order][1], 7);
        CHECK(blocked(first) && blocked(second));
        auto third = wait_async(r, perms[order][2], 7);
        CHECK(passes(first) && passes(second) && passes(third));
    }
    // mask subsets: a waiter passes on its own mask while another (wider) one keeps waiting
    {
        Rendezvous r(mode);
        r.init();
        auto narrow = wait_async(r, 1, 1 | 2);  // cores 0+1
        auto wide = wait_async(r, 2, 7);         // cores 0+1+2 (core 2 itself has arrived)
        CHECK(blocked(narrow) && blocked(wide));
        auto w0 = wait_async(r, 0, 1);
        CHECK(passes(w0) && passes(narrow) && passes(wide));  // core 2 arrived with `wide`
        r.init();
        auto a = wait_async(r, 1, 1 | 2 | 4);
        auto b = wait_async(r, 0, 1 | 2);
        CHECK(passes(b));   // 0 and 1 are there
        CHECK(blocked(a));  // 2 is not
        CHECK(r.wait(2, 4));
        CHECK(passes(a));
    }
    // a mask without the caller's core still marks the caller's core
    {
        Rendezvous r(mode);
        r.init();
        auto core2 = wait_async(r, 2, 1);  // waits for core 0 only
        CHECK(blocked(core2));
        CHECK(r.wait(0, 4));               // core 2 has arrived already
        CHECK(passes(core2));
    }
    // own core only / empty mask: no wait
    {
        Rendezvous r(mode);
        r.init();
        CHECK(r.wait(1, 2));
        CHECK(r.wait(2, 0));
    }
    // timeout (always the plain path): false, and the caller's flag stays set; mixed with fast arrivals and waiters
    {
        Rendezvous r(mode);
        r.init();
        auto start = std::chrono::steady_clock::now();
        CHECK(!r.wait(1, 1, 20ms));
        CHECK(std::chrono::steady_clock::now() - start >= 20ms);
        CHECK(r.wait(0, 2, 0ms));          // core 1 arrived (and timed out) earlier
        CHECK(r.wait(1, 1, 0ms));          // core 0 has arrived now
        r.init();
        auto timed = wait_async(r, 2, 7, 5000ms);  // a plain timed waiter is woken by a fast arrival, early
        auto fast1 = wait_async(r, 1, 7);
        CHECK(blocked(timed) && blocked(fast1));
        start = std::chrono::steady_clock::now();
        CHECK(r.wait(0, 7));
        CHECK(passes(timed) && passes(fast1));
        CHECK(std::chrono::steady_clock::now() - start < 2s);
    }
    // reuse: OSInitRendezvous clears the flags of the previous round
    {
        Rendezvous r(mode);
        r.init();
        auto worker = wait_async(r, 0, 3);
        CHECK(r.wait(1, 1) && passes(worker));
        CHECK(r.wait(1, 1, 0ms));          // without a reset the old flags still satisfy it
        r.init();
        auto main_wait = wait_async(r, 1, 1);
        CHECK(blocked(main_wait));         // a new round waits again
        auto worker2 = wait_async(r, 0, 3);
        CHECK(passes(worker2) && passes(main_wait));
    }
    // the start-up pair, many rounds with racing order: both always pass, the main thread never
    // passes before the worker has arrived
    for (int i = 0; i < 200; i++) {
        Rendezvous r(mode);
        r.init();
        std::atomic<bool> worker_arrived{false};
        auto worker = std::async(std::launch::async, [&] {
            if (i & 1) std::this_thread::yield();
            worker_arrived = true;  // before the arrival
            return r.wait(0, 3);
        });
        CHECK(r.wait(1, 1));
        CHECK(worker_arrived);
        CHECK(passes(worker));
    }
    // the atomic copy follows the flags in every mode
    {
        Rendezvous r(mode);
        r.init();
        CHECK(r.wait(2, 4));
        CHECK(r.fast.arrived.load() == 4 && r.cores.arrived == 4);
        r.set(0xFF);
        CHECK(r.fast.arrived.load() == 7 && r.cores.arrived == 7);
    }
    printf("rendezvous: %s semantics ok\n", mode_name(mode));
}

// ---------------------------------------------------------------- fast protocol specifics
void fast_specifics() {
    // the skip gate: after a miss, waits 1..15 do not spin, the 16th probes; a hit re-opens it
    {
        threads::RdvFast f;
        CHECK(f.may_spin() && f.may_spin());
        f.spin_result(false);
        int spins = 0;
        for (int i = 0; i < 15; i++) spins += f.may_spin();
        CHECK(spins == 0);
        CHECK(f.may_spin());  // probe
        f.spin_result(false);  // the probe missed: 15 more skips
        spins = 0;
        for (int i = 0; i < 15; i++) spins += f.may_spin();
        CHECK(spins == 0 && f.may_spin());
        f.spin_result(true);
        CHECK(f.may_spin() && f.may_spin() && f.may_spin());
        CHECK(f.complete(0));
        f.arrived.store(3);
        CHECK(f.complete(3) && f.complete(1) && !f.complete(4) && f.complete(8 | 2));
    }
    // spin hit: the spinner (core 1) passes without parking when the last core arrives inside its budget
    {
        Rendezvous r(Mode::FastSpin);
        r.init();
        r.spin_ns = 2'000'000'000;  // (the budget cannot run out under a sanitizer)
        auto main_wait = wait_async(r, 1, 3);
        until_arrived(r, 1);
        std::this_thread::sleep_for(2ms);
        CHECK(r.wait(0, 1));
        CHECK(passes(main_wait));
        CHECK(r.ctr.spin_hit.load() == 1 && r.ctr.spin_miss.load() == 0 && r.ctr.park.load() == 0);
        CHECK(r.parks_ended.load() == 0);
        CHECK(r.spins_begun.load() == 1);  // deferred wakes delivered before the spin
    }
    // a spinner whose own arrival completes the mask neither spins nor parks
    {
        Rendezvous r(Mode::FastSpin);
        r.init();
        auto w = wait_async(r, 0, 3);
        until_parked(r, 1);
        CHECK(r.wait(1, 3));
        CHECK(passes(w));
        CHECK(r.ctr.spin_hit.load() == 0 && r.ctr.spin_miss.load() == 0 && r.ctr.park.load() == 1);
    }
    // workers (cores 0/2) never spin
    {
        Rendezvous r(Mode::FastSpin);
        r.init();
        auto w = wait_async(r, 0, 3);
        CHECK(blocked(w));
        CHECK(r.wait(1, 2));
        CHECK(passes(w));
        CHECK(r.ctr.spin_hit.load() == 0 && r.ctr.spin_miss.load() == 0 && r.ctr.park.load() == 1);
    }
    // spin miss -> park, then the skip gate: the next 15 waits park at once, the 16th spins again
    {
        Rendezvous r(Mode::FastSpin);
        r.spin_ns = 1'000'000;  // 1 ms
        for (int round = 0; round < 17; round++) {
            r.init();
            auto main_wait = wait_async(r, 1, 3);
            until_parked(r, 1);  // past the budget (or skipped)
            CHECK(r.wait(0, 1));
            CHECK(passes(main_wait));
        }
        // round 0 missed, rounds 1..15 skipped (parked), round 16 probed and missed
        CHECK(r.ctr.spin_miss.load() == 2);
        CHECK(r.ctr.spin_hit.load() == 0);
        CHECK(r.ctr.park.load() == 17 + 0);  // every main wait parked (the worker passes without waiting)
    }
    // a waiter woken by completion does not take the mutex again; a reset between its wake and its re-check (a save
    // state load restoring an older arrival state) makes it wait again until the mask completes anew
    {
        Rendezvous r(Mode::Fast);
        r.init();
        std::atomic<bool> core0_again{false};
        r.on_park_end = [&] { r.set(2); };  // back to "only core 1 arrived"
        auto w = std::async(std::launch::async, [&] {
            r.wait(1, 3);
            return core0_again.load();
        });
        until_parked(r, 1);
        CHECK(r.wait(0, 1));  // completes: the waiter wakes, then finds the reset
        until_parked(r, 1);   // waits again (parked a second time)
        CHECK(w.wait_for(20ms) == std::future_status::timeout);
        core0_again = true;
        CHECK(r.wait(0, 1));
        CHECK(w.wait_for(5s) == std::future_status::ready && w.get());
        CHECK(r.parks_ended.load() == 2);
    }
    // the parked count is exact after every wait (a stale count would make later arrivals notify for nothing, a lost
    // one would lose wakes)
    {
        Rendezvous r(Mode::FastSpin);
        for (int i = 0; i < 100; i++) {
            r.init();
            auto a = wait_async(r, 0, 7), b = wait_async(r, 2, 7);
            if (i & 1) std::this_thread::yield();
            CHECK(r.wait(1, 7) && passes(a) && passes(b));
            std::lock_guard<std::mutex> lk(r.m);
            CHECK(r.fast.parked == 0);
        }
    }
    printf("rendezvous: fast protocol specifics ok\n");
}

// ---------------------------------------------------------------- no lost wake under races
// many rounds of three threads with random arrival order and masks that include every core: each wait must return
void no_lost_wake(Mode mode, int rounds) {
    Rendezvous r(mode);
    r.spin_ns = 20'000;  // short: both the hit and the miss path run
    for (int i = 0; i < rounds; i++) {
        r.init();
        std::atomic<int> passed{0};
        std::vector<std::thread> t;
        for (uint32_t core = 0; core < 3; core++)
            t.emplace_back([&, core] {
                if ((i + core) % 3 == 0) std::this_thread::yield();
                r.wait(core, 7);
                passed.fetch_add(1);
            });
        for (auto& x : t) x.join();
        CHECK(passed.load() == 3);
    }
    printf("rendezvous: %s no lost wake over %d rounds (spin hit %llu miss %llu park %llu)\n", mode_name(mode), rounds,
           (unsigned long long)r.ctr.spin_hit.load(), (unsigned long long)r.ctr.spin_miss.load(),
           (unsigned long long)r.ctr.park.load());
}

// ---------------------------------------------------------------- the job batch protocol (A / B / C + a shared queue)
// Yoshi's job helper (f_02BE69A8): every thread waits at A, then B, runs tasks from one shared queue, waits at C. The
// main thread (core 1) fills the queue before A and reads the results after C. Two sets of rendezvous objects
// alternate; main re-initialises the set of the next round after passing B (every thread has arrived at B, so it has
// left the previous round's set, and none can reach the next set before main arrives at C).
// Checks: no task runs before every thread passed A... (B is the start barrier), every task runs exactly once, main
// sees every result after C (TSan: the rendezvous orders the plain task writes before main's reads).
void batch_protocol(Mode mode, int rounds) {
    struct Set {
        Rendezvous a, b, c;
        explicit Set(Mode m) : a(m), b(m), c(m) {}
    };
    Set sets[2] = {Set(mode), Set(mode)};
    for (auto& s : sets) {
        s.a.spin_ns = s.b.spin_ns = s.c.spin_ns = 50'000;
        s.a.init();
        s.b.init();
        s.c.init();
    }
    constexpr int kTasks = 24;
    std::mutex qm;
    int next = 0, end = 0;   // the queue (qm)
    int results[kTasks];     // plain: written by whichever thread runs the task, read by main after C
    int ran_by[3] = {0, 0, 0};
    std::atomic<int> at_b{0};
    std::atomic<bool> stop{false};
    auto run_tasks = [&](int core) {
        for (;;) {
            int i;
            {
                std::lock_guard<std::mutex> lk(qm);
                if (next == end) return;
                i = next++;
            }
            results[i] += 1;  // each task exactly once a round
            ran_by[core]++;   // (only this thread's slot)
        }
    };
    auto worker = [&](uint32_t core) {
        for (int round = 0;; round++) {
            Set& s = sets[round & 1];
            s.a.wait(core, 7);
            if (stop.load()) return;
            at_b.fetch_add(1);
            s.b.wait(core, 7);
            CHECK(at_b.load() >= 3);  // nobody passes B before all three arrived
            run_tasks(int(core));
            s.c.wait(core, 7);
        }
    };
    std::thread w0(worker, 0u), w2(worker, 2u);
    for (int round = 0; round < rounds; round++) {
        Set& s = sets[round & 1];
        for (int& x : results) x = 0;
        {
            std::lock_guard<std::mutex> lk(qm);
            next = 0;
            end = kTasks;
        }
        at_b.store(0);
        s.a.wait(1, 7);
        at_b.fetch_add(1);
        s.b.wait(1, 7);
        CHECK(at_b.load() >= 3);
        Set& n = sets[(round + 1) & 1];
        n.a.init();
        n.b.init();
        n.c.init();
        run_tasks(1);
        s.c.wait(1, 7);
        for (int x : results) CHECK(x == 1);
    }
    stop = true;
    sets[rounds & 1].a.wait(1, 7);  // let the workers out of the next A
    w0.join();
    w2.join();
    const auto& ca = sets[0].b.ctr;
    printf("rendezvous: %s A/B/C batch protocol %d rounds ok (tasks main/w0/w2 %d/%d/%d; set0 B: spin hit %llu miss %llu park %llu)\n",
           mode_name(mode), rounds, ran_by[1], ran_by[0], ran_by[2], (unsigned long long)ca.spin_hit.load(),
           (unsigned long long)ca.spin_miss.load(), (unsigned long long)ca.park.load());
}
}  // namespace

int main(int argc, char** argv) {
    const int scale = argc > 1 ? atoi(argv[1]) : 1;  // (TSan runs use a smaller scale: it is ~10x slower)
    // pure state
    {
        threads::RendezvousCores s;
        CHECK(s.complete(0));          // empty mask: nothing to wait for
        CHECK(!s.complete(1));
        s.arrive(1);
        CHECK(s.complete(2));
        CHECK(!s.complete(1));         // core 1's arrival does not stand in for core 0
        CHECK(!s.complete(3));
        s.arrive(1);                   // a second arrival on the same core is still one core
        CHECK(!s.complete(3));
        s.arrive(0);
        CHECK(s.complete(3) && s.complete(1) && !s.complete(7));
        CHECK(s.complete(0x8 | 3));    // bits above core 2 are ignored
        s.arrive(5);                   // no such core
        CHECK(s.arrived == 3);
        s.reset();
        CHECK(s.arrived == 0 && !s.complete(1));
    }
    for (Mode m : {Mode::Plain, Mode::Fast, Mode::FastSpin}) semantics(m);
    fast_specifics();
    for (Mode m : {Mode::Plain, Mode::Fast, Mode::FastSpin}) no_lost_wake(m, 300 * scale);
    for (Mode m : {Mode::Plain, Mode::Fast, Mode::FastSpin}) batch_protocol(m, 1000 * scale);
    puts("rendezvous: ok");
    return 0;
}

// nxtaskwait (2026-12-23): TaskWait rows (runtime/task_wait.h). Synthetic data
// only: row parsing, guest-memory expressions (the Yoshi and Color Splash row
// shapes), the NWIIU_REWRITES gate, and the park/wake protocol driven by real
// host threads standing in for guest threads: producers push under a queue
// mutex and "unlock" through the HLE gate, consumers check, park in the
// registry and sleep. No lost wakeups (every item consumed, no consumer left
// asleep with work queued), FIFO order kept with one consumer, and a shutdown
// flag set without the queue mutex is delivered by a signal / release_all.
// The Cafe-scheduler half (Machine + coreinit) is in machine_test.
#undef NDEBUG
#include "runtime/task_wait.h"
#include "runtime/memory.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <future>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

// nxtsantri: the host threads of the protocol test stand in for guest threads, so their queue-word and shutdown-flag
// accesses stand in for guest lwz / stw. They live in nwii::runtime::ppc so the tree-wide TSan suppression of guest
// instruction semantics (memory.cpp __tsan_default_suppressions) covers them like the real instructions.
namespace nwii::runtime::ppc::sim {
__attribute__((noinline)) uint32_t guest_lwz(GuestMemory& m, uint32_t address) { return m.read32(address, 0); }
__attribute__((noinline)) void guest_stw(GuestMemory& m, uint32_t address, uint32_t value) {
    m.write32(address, value, 0);
}
}  // namespace nwii::runtime::ppc::sim

namespace {
namespace tw = nwii::runtime::taskwait;
using nwii::runtime::CPUContext;
using nwii::runtime::GuestMemory;

int g_failures = 0;
void require(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
template <class F>
void require_throws(F&& f, const char* needle, const char* what) {
    try {
        f();
    } catch (const std::exception& e) {
        require(std::string(e.what()).find(needle) != std::string::npos, what);
        return;
    }
    require(false, what);
}

constexpr uint32_t kBase = 0x10000000;

void test_parse_and_eval() {
    GuestMemory m;
    m.map(kBase, 0x1000, {true, true, false});
    // Color Splash shape: r31 = worker ctx, [r31] = manager, [mgr+14] = list, [list] = head; flag byte mgr+77
    const uint32_t ctx = kBase, mgr = kBase + 0x100, list = kBase + 0x300;
    m.write32(ctx, mgr, 0);
    m.write32(mgr + 0x14, list, 0);
    m.write32(list, 0, 0);
    m.write8(mgr + 0x77, 0, 0);
    CPUContext cpu{};
    cpu.gpr[31] = ctx;
    const auto row = tw::parse_wait(
        "TaskWait(rewrite=taskmgr_wait,idle=[[[r31]+14]]&b[[r31]+77],key=[r31]+3C,timeout_us=2000,expect=4BFFFFF8)");
    require(row.rewrite == "taskmgr_wait" && row.idle.size() == 2 && row.timeout_us == 2000 && row.has_expect &&
                row.expect == 0x4BFFFFF8u,
            "parse: Color Splash row (nested loads, byte load, two idle terms, timeout, expect)");
    require(tw::eval(row.key, cpu, m) == mgr + 0x3C, "eval: key = [r31]+3C (address, no load)");
    require(tw::check(row, cpu, m) == tw::State::idle, "check: empty queue + no shutdown = idle");
    m.write32(list, 0x12345678, 0);
    require(tw::check(row, cpu, m) == tw::State::busy, "check: queue head set = busy");
    m.write32(list, 0, 0);
    m.write8(mgr + 0x77, 1, 0);
    require(tw::check(row, cpu, m) == tw::State::busy, "check: shutdown flag byte = busy");
    m.write8(mgr + 0x77, 0, 0);
    m.write32(ctx, 0x7FFF0000, 0);  // manager pointer into unmapped memory
    require(tw::check(row, cpu, m) == tw::State::fault, "check: a faulting load = fault (guest code runs)");

    // Yoshi shape: absolute queue count word, absolute mutex key
    const auto y = tw::parse_wait("TaskWait(rewrite=taskmgr_wait,idle=[10000850],key=1000081C)");
    m.write32(kBase + 0x850, 0, 0);
    require(tw::check(y, cpu, m) == tw::State::idle && tw::eval(y.key, cpu, m) == 0x1000081Cu,
            "Yoshi shape: absolute count word, constant key");
    m.write32(kBase + 0x850, 3, 0);
    require(tw::check(y, cpu, m) == tw::State::busy, "Yoshi shape: count 3 = busy");
    const auto neg = tw::parse_expr("[r1-8]+10");
    cpu.gpr[1] = kBase + 0x408;
    m.write32(kBase + 0x400, 0x20, 0);
    require(tw::eval(neg, cpu, m) == 0x30u, "eval: negative offset inside a load, offset after it");
    const auto h = tw::parse_expr("h[r1-6]");
    require(tw::eval(h, cpu, m) == 0x0020u && tw::eval(tw::parse_expr("h[r1-6]+1"), cpu, m) == 0x21u,
            "eval: 16-bit load");

    const auto sig = tw::parse_signal("TaskSignal(rewrite=taskmgr_wait,key=r29+3C)");
    cpu.gpr[29] = mgr;
    require(tw::eval(sig.key, cpu, m) == mgr + 0x3C && !sig.has_expect, "parse: TaskSignal row");
    require(tw::is_wait_hook("TaskWait(x)") && tw::is_signal_hook("TaskSignal") && !tw::is_wait_hook("TaskSignal"),
            "hook names");
    require_throws([] { tw::parse_wait("TaskWait(rewrite=a,idle=[r32],key=r1)"); }, "r0..r31", "bad register");
    require_throws([] { tw::parse_wait("TaskWait(rewrite=a,idle=[r1,key=r1)"); }, "missing ']'", "unbalanced bracket");
    require_throws([] { tw::parse_wait("TaskWait(rewrite=a,idle=[r1],key=r1,bogus=1)"); }, "unknown parameter bogus",
                   "unknown parameter");
    require_throws([] { tw::parse_wait("TaskWait(idle=[r1],key=r1)"); }, "missing parameter rewrite",
                   "rewrite= is required (rows are opt-in by name)");
    require_throws([] { tw::parse_wait("TaskWait(rewrite=a,idle=[r1]x,key=r1)"); }, "unexpected", "trailing junk");
    require_throws([] { tw::parse_wait("TaskWait(rewrite=a,idle=[r1],key=r1,expect=G)"); }, "bad hex", "bad expect");
}

void test_gate() {
    unsetenv("NWIIU_REWRITES");
    unsetenv("NWIIU_TASK_WAIT");
    require(!tw::enabled("taskmgr_wait"), "gate: off by default");
    setenv("NWIIU_REWRITES", "foo, taskmgr_wait ,bar", 1);
    require(tw::enabled("taskmgr_wait") && !tw::enabled("taskmgr"), "gate: comma list (spaces ok), exact names");
    setenv("NWIIU_REWRITES", "all", 1);
    require(tw::enabled("anything"), "gate: all");
    setenv("NWIIU_TASK_WAIT", "0", 1);
    require(!tw::enabled("taskmgr_wait"), "gate: NWIIU_TASK_WAIT=0 kill switch");
    unsetenv("NWIIU_TASK_WAIT");
    unsetenv("NWIIU_REWRITES");
}

void test_registry() {
    tw::Registry r;
    r.park(1, 0xA);
    r.park(2, 0xA);
    r.park(3, 0xB);
    r.park(1, 0xA);  // re-park: still one entry
    require(r.parked_count() == 3, "registry: a thread parks once");
    const auto a = r.wake(0xA);
    require(a.size() == 2 && a[0] == 2 && a[1] == 1 && r.parked_count() == 1,
            "registry: wake(key) returns that key's threads in park order and removes them");
    require(r.wake(0xA).empty(), "registry: a second wake finds nobody (no double wake)");
    r.forget(3);
    require(r.parked_count() == 0 && !r.parked(3), "registry: forget");
    r.park(4, 0xC);
    r.park(5, 0xD);
    const auto all = r.wake_all();
    require(all.size() == 2 && r.parked_count() == 0 && r.stats().releases == 2, "registry: wake_all (shutdown)");
}

// ---- protocol with host threads standing in for guest threads ----
struct Rig {
    GuestMemory m;
    std::mutex gate;                     // the HLE gate
    std::mutex queue_mutex;              // the game's queue mutex (key)
    std::deque<uint32_t> queue;          // guarded by queue_mutex; size mirrored at kBase
    tw::Registry registry;               // guarded by gate
    std::vector<std::condition_variable> cv;
    std::vector<int> woken;              // guarded by gate
    tw::WaitRow row = tw::parse_wait("TaskWait(rewrite=t,idle=[10000000]&[10000004],key=1000081C)");
    CPUContext cpu{};
    explicit Rig(int consumers) : cv(consumers), woken(consumers, 0) {
        m.map(kBase, 0x1000, {true, true, false});
        m.write32(kBase, 0, 0);
        m.write32(kBase + 4, 0, 0);
    }
    void wake_key(uint32_t key) {  // under gate
        for (const uint32_t t : registry.wake(key)) {
            woken[t] = 1;
            cv[t].notify_one();
        }
    }
    void unlock_queue() {  // OSUnlockMutex: release, then the HLE (gate) wakes
        queue_mutex.unlock();
        std::lock_guard g(gate);
        wake_key(0x1000081C);
    }
    void push(uint32_t item) {
        queue_mutex.lock();
        queue.push_back(item);
        nwii::runtime::ppc::sim::guest_stw(m, kBase, static_cast<uint32_t>(queue.size()));
        unlock_queue();
    }
    bool pop(uint32_t& item) {
        queue_mutex.lock();
        const bool got = !queue.empty();
        if (got) {
            item = queue.front();
            queue.pop_front();
            nwii::runtime::ppc::sim::guest_stw(m, kBase, static_cast<uint32_t>(queue.size()));
        }
        unlock_queue();
        return got;
    }
    // The hook + trampoline: advisory check, then the authoritative re-check under the gate.
    void idle_path(int me) {
        if (tw::check(row, cpu, m) != tw::State::idle) return;
        std::unique_lock g(gate);
        if (tw::check(row, cpu, m) != tw::State::idle) return;
        registry.park(static_cast<uint32_t>(me), 0x1000081C);
        woken[me] = 0;
        cv[me].wait(g, [&] { return woken[me] != 0; });
    }
};

void run_protocol(int consumers, int producers, int per_producer) {
    Rig rig(consumers);
    std::mutex out_mutex;
    std::vector<uint32_t> consumed;
    std::vector<std::thread> threads;
    for (int c = 0; c < consumers; ++c) {
        threads.emplace_back([&, c] {
            for (;;) {
                uint32_t item = 0;
                if (rig.pop(item)) {
                    std::lock_guard l(out_mutex);
                    consumed.push_back(item);
                    continue;
                }
                if (nwii::runtime::ppc::sim::guest_lwz(rig.m, kBase + 4) != 0) return;  // shutdown seen
                rig.idle_path(c);
            }
        });
    }
    std::vector<std::thread> prods;
    for (int p = 0; p < producers; ++p) {
        prods.emplace_back([&, p] {
            for (int i = 0; i < per_producer; ++i) {
                rig.push(static_cast<uint32_t>(p) << 24 | static_cast<uint32_t>(i));
                // Bursts with gaps: consumers drain and park between bursts.
                if ((i & 63) == 0) std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
        });
    }
    for (auto& t : prods) t.join();
    // Every pushed item must be consumed with the consumers parked or busy, never
    // asleep on a non-empty queue: wait (bounded) for the queue to drain.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    bool drained = false;
    while (std::chrono::steady_clock::now() < deadline) {
        {
            std::lock_guard l(out_mutex);
            if (consumed.size() == static_cast<size_t>(producers * per_producer)) {
                drained = true;
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    // Shutdown: flag without the queue mutex, then a signal of the key (TaskSignal) / release.
    nwii::runtime::ppc::sim::guest_stw(rig.m, kBase + 4, 1);
    {
        std::lock_guard g(rig.gate);
        for (const uint32_t t : rig.registry.wake_all()) {
            rig.woken[t] = 1;
            rig.cv[t].notify_one();
        }
    }
    auto joined = std::async(std::launch::async, [&] {
        for (auto& t : threads) t.join();
    });
    const bool released = joined.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    char what[160];
    std::snprintf(what, sizeof what, "protocol %d consumer(s) x %d producer(s) x %d: no lost wakeup (all consumed)",
                  consumers, producers, per_producer);
    require(drained, what);
    std::snprintf(what, sizeof what, "protocol %d consumer(s): shutdown releases every parked worker", consumers);
    require(released, what);
    if (!released) {
        std::fprintf(stderr, "consumers stuck; aborting\n");
        std::_Exit(1);
    }
    std::vector<int> seen(static_cast<size_t>(producers * per_producer), 0);
    bool once = true;
    for (const uint32_t v : consumed) {
        const size_t idx = (v >> 24) * static_cast<size_t>(per_producer) + (v & 0xFFFFFF);
        if (idx >= seen.size() || seen[idx]++ != 0) once = false;
    }
    require(once && consumed.size() == seen.size(), "every item consumed exactly once");
    if (consumers == 1) {
        // One consumer: per-producer FIFO order is kept.
        std::vector<int> next(static_cast<size_t>(producers), 0);
        bool ordered = true;
        for (const uint32_t v : consumed) {
            const int p = static_cast<int>(v >> 24), i = static_cast<int>(v & 0xFFFFFF);
            if (i != next[p]++) ordered = false;
        }
        require(ordered, "one consumer: per-producer FIFO order kept");
    }
    std::printf("     parks=%llu wakes=%llu\n", static_cast<unsigned long long>(rig.registry.stats().parks),
                static_cast<unsigned long long>(rig.registry.stats().wakes));
}

}  // namespace

int main() {
    test_parse_and_eval();
    test_gate();
    test_registry();
    run_protocol(1, 1, 20000);
    run_protocol(1, 3, 5000);
    run_protocol(3, 2, 10000);
    run_protocol(4, 4, 3000);
    if (g_failures != 0) {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("all task_wait tests passed\n");
    return 0;
}

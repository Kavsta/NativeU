// nxwakeprecise (2026-12-25): NWIIU_NX_WAKE_PRECISE (runtime/host_notify.h) on the parallel scheduler.
//   wake_precise_test unit    word parsing and precise_mask
//   wake_precise_test yield   2 and 3 workers: X (Cafe core 1) leaves 10 000 slices with itself ready; the idle
//                             workers' parks grow with the slices (word off) and stay put (word on / verify)
//   wake_precise_test order   2 and 3 workers: X runs on cores 0+1 and must be taken over by the core-0 worker each
//                             pass (a higher-priority blocker holds the core X is on until X ran again: H on core 1,
//                             Z on core 0); per-thread events identical off /
//                             on / verify, late_wake 0
//   wake_precise_test lost    the same with a 10 s idle timeout: a missed wake stalls; 0 idle timeouts. Negative
//                             control: precise_mask wakes nobody for a foreign core -> must stall
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/host_notify.h"
#include "runtime/idle_spin.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;
namespace is = nwii::runtime::idlespin;
namespace hn = nwii::runtime::hostnotify;

// The interpreter is very slow under TSan: fewer passes there (the assertions scale with the count).
#if defined(__SANITIZE_THREAD__)
constexpr uint32_t kScale = 10;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
constexpr uint32_t kScale = 10;
#else
constexpr uint32_t kScale = 1;
#endif
#else
constexpr uint32_t kScale = 1;
#endif

constexpr uint32_t kProg = 0x02000000;
constexpr uint32_t kApi = 0x02100000;
constexpr uint32_t kExit = kApi, kOpA = kApi + 4, kOpB = kApi + 8, kCore = kApi + 12;
constexpr uint32_t kThreads = 0x10100000;
constexpr uint32_t kStacks = 0x10200000;
constexpr uint32_t kObj = 0x10003000;
constexpr uint32_t kMainPark = 0x10003F00;
constexpr uint32_t kX = kThreads + 0x800 * 4, kH = kThreads + 0x800 * 5, kZ = kThreads + 0x800 * 6;
constexpr uint32_t kObjX = kObj + 0x100, kObjH = kObj + 0x104, kObjDone = kObj + 0x108, kObjZ = kObj + 0x10C;

void build_image(ExecutionImage& image) {
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(kThreads, 0x80000, {true, true, false});
    image.memory.map(kStacks, 0x40000, {true, true, false});
    image.memory.map(kObj, 0x1000, {true, true, false});
    const auto bl = [](uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC) | 1; };
    std::vector<uint32_t> w;
    const auto at = [&] { return kProg + static_cast<uint32_t>(w.size()) * 4; };
    w.push_back(bl(at(), kOpA));
    w.push_back(0x7F0903A6u);  // mtctr r24
    w.push_back(0x42000000u);  // bdnz . (guest work, gate free)
    w.push_back(bl(at(), kCore));  // r3 = Cafe core
    w.push_back(bl(at(), kOpB));
    w.push_back(18u << 26 | ((kProg - at()) & 0x03FFFFFC));  // b kProg
    w.resize(16, 0);
    std::vector<uint8_t> bytes;
    for (const uint32_t v : w)
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(v >> s));
    image.memory.map(kProg, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
    image.imports.emplace(kExit, nwii::runtime::ImportTarget{"coreinit", "OSExitThread"});
    image.imports.emplace(kOpA, nwii::runtime::ImportTarget{"test", "A"});
    image.imports.emplace(kOpB, nwii::runtime::ImportTarget{"test", "B"});
    image.imports.emplace(kCore, nwii::runtime::ImportTarget{"coreinit", "OSGetCoreId"});
}

// X: A = make itself ready while still running (block + wake), guest work, B = end the slice.
// takeover: B also wakes the blocker of the core X is on (priority above X), which keeps that core until X ran again;
// X must therefore move to the other worker, which only the slice-end wake can tell.
struct World {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    bool takeover = false;
    uint32_t passes = 0;
    uint32_t work = 20000;          // guest loop between A and B (outside the gate)
    uint32_t x = 0;                 // passes done (gate)
    std::vector<uint32_t> events;   // X = pass * 2, blockers = run * 2 + 1
    uint32_t h = 0;
    std::array<uint32_t, 2> wait_from{};

    void make(uint32_t workers) {
        setenv("NWIIU_GUEST_CORES", std::to_string(workers).c_str(), 1);
        unsetenv("NWIIU_HOST_THREADS");
        build_image(image);
        machine = std::make_unique<Machine>(image);
        auto& m = *machine;
        m.executor().register_hle(kOpA, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            auto& m = *machine;
            if ((cpu.gpr[29] & 1) == 0) {  // X
                if (x >= passes) {
                    m.block_current(kObjDone);
                    return HleAction::reschedule;
                }
                events.push_back(x * 2);
                ++x;
                m.block_current(kObjX);
                m.wake_waiters(kObjX);
                return HleAction::return_to_lr;
            }
            // Blocker b (0 = H on core 1, 1 = Z on core 0): hold the core (yield) until X did a pass, then block.
            const uint32_t b = (cpu.gpr[29] & 2) != 0 ? 1 : 0;
            if (x == wait_from[b] && x < passes) return HleAction::reschedule;
            events.push_back(h * 2 + 1);
            ++h;
            m.block_current(b != 0 ? kObjZ : kObjH);
            return HleAction::reschedule;
        });
        m.executor().register_hle(kOpB, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            if ((cpu.gpr[29] & 1) != 0) return HleAction::return_to_lr;
            if (takeover) {
                // wait_from is taken at the wake, not when the blocker first runs: X may be a pass ahead by then.
                const uint32_t b = cpu.gpr[3] == 0 ? 1 : 0;
                const uint32_t obj = b != 0 ? kObjZ : kObjH;
                if (machine->is_waiting_on(b != 0 ? kZ : kH, obj)) {
                    wait_from[b] = x;
                    machine->wake_waiters(obj);
                }
            }
            return HleAction::reschedule;
        });
        m.block_thread(m.main_thread_address(), kMainPark);
        const auto add = [&](uint32_t addr, uint32_t tag, int priority, uint8_t aff, uint32_t i) {
            CPUContext c{};
            c.pc = kProg;
            c.lr = kProg;
            c.gpr[1] = kStacks + 0x1000 * (i + 1) - 0x100;
            c.gpr[29] = tag;
            c.gpr[24] = tag == 0 ? work : 16;
            m.add_suspended_thread(addr, c, priority, aff);
        };
        add(kX, 0, 16, takeover ? 3 : 2, 0);
        if (takeover) {
            add(kH, 1, 8, 2, 1);
            add(kZ, 3, 8, 1, 2);
        }
        m.resume_thread(kX);
        if (takeover) {
            m.resume_thread(kH);
            m.block_thread(kH, kObjH);
            m.resume_thread(kZ);
            m.block_thread(kZ, kObjZ);
        }
    }
    bool done() const { return x >= passes; }
    // Returns seconds; gives up after max_s.
    double run_to_end(double max_s) {
        const auto t0 = std::chrono::steady_clock::now();
        double s = 0;
        while (!done() && s < max_s) {
            const auto stop = machine->run(2'000'000'000ull, 1'000'000);  // one slice holds A..B, so X ends it ready
            s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (stop.category != StopCategory::instruction_budget) break;
        }
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
};

struct Result {
    std::vector<uint32_t> x_events, h_events;
    uint64_t parks{}, timeouts{}, skip{}, late{}, sig{};
    double s{};
    bool done{};
};
Result run(uint32_t workers, int word, bool takeover, uint32_t passes, double max_s, uint32_t work = 20000) {
    hn::precise() = word;
    auto& c = is::counters();
    auto& p = hn::precise_counters();
    const auto parks = [&] { return c.w[0].park.load() + c.w[1].park.load() + c.w[2].park.load(); };
    const auto timeouts = [&] { return c.w[0].timeout.load() + c.w[1].timeout.load() + c.w[2].timeout.load(); };
    const uint64_t pa = parks(), to = timeouts(), sk = p.skip.load(), la = p.late.load(), sg = c.sig.load();
    Result r;
    {
        World w;
        w.takeover = takeover;
        w.passes = passes;
        w.work = work;
        w.make(workers);
        r.s = w.run_to_end(max_s);
        r.done = w.done();
        for (const uint32_t e : w.events) ((e & 1) != 0 ? r.h_events : r.x_events).push_back(e);
        r.parks = parks() - pa;
        r.timeouts = timeouts() - to;
        r.skip = p.skip.load() - sk;
        r.late = p.late.load() - la;
        r.sig = c.sig.load() - sg;
    }
    hn::precise() = 0;
    return r;
}
void print(const char* name, uint32_t workers, const Result& r) {
    std::printf("  %-8s w%u x=%zu h=%zu %.3f s parks %llu sig %llu timeouts %llu psk %llu late %llu\n", name, workers,
                r.x_events.size(), r.h_events.size(), r.s, static_cast<unsigned long long>(r.parks),
                static_cast<unsigned long long>(r.sig), static_cast<unsigned long long>(r.timeouts),
                static_cast<unsigned long long>(r.skip), static_cast<unsigned long long>(r.late));
}

void test_unit() {
    test::require(hn::precise_from(nullptr, nullptr) == 0 && hn::precise_from("0", "1") == 0 &&
                      hn::precise_from("1", nullptr) == 1 && hn::precise_from(nullptr, "verify") == 2 &&
                      hn::precise_from("", "1") == 1 && hn::precise_from("x", nullptr) == 0,
                  "unit: word and generic alias");
    const uint8_t cores[3] = {1, 2, 4};  // 3 workers, one Cafe core each
    const bool idle[3] = {true, false, true};
    auto r = hn::precise_mask(2, 2, false, cores, idle, 3, 0);
    test::require(r.wake == 0 && !r.one, "unit: own-core thread wakes nobody");
    r = hn::precise_mask(3, 2, false, cores, idle, 3, 0);
    test::require(r.wake == 1 && !r.one, "unit: foreign core 0 wakes worker 0 only");
    r = hn::precise_mask(7, 2, false, cores, idle, 3, 0);
    test::require(r.wake == 5, "unit: both foreign workers");
    r = hn::precise_mask(2, 2, true, cores, idle, 3, 0);
    test::require(r.wake == 1 && r.one, "unit: callback = one idle worker");
    r = hn::precise_mask(2, 2, true, cores, idle, 3, 1);
    test::require(r.wake == 4 && r.one, "unit: callback skips a worker whose core has a ready thread");
    r = hn::precise_mask(3, 2, true, cores, idle, 3, 1);
    test::require(r.wake == 1 && !r.one, "unit: the thread's foreign worker serves the callback too");
    const bool none[3] = {false, false, false};
    test::require(hn::precise_mask(2, 2, true, cores, none, 3, 0).wake == 0, "unit: callback, none idle = none");
    const uint8_t two[2] = {5, 2};  // 2 workers: {0,2} and {1}
    const bool idle2[2] = {true, true};
    test::require(hn::precise_mask(4, 5, false, two, idle2, 2, 0).wake == 0, "unit: 2 workers, own core 2");
    test::require(hn::precise_mask(6, 5, false, two, idle2, 2, 0).wake == 2, "unit: 2 workers, foreign core 1");
    std::printf("wake_precise_test unit ok\n");
}

void test_yield() {
    const uint32_t kPasses = 10000 / kScale;
    is::idle_wait_ms() = 10000;  // parks then count wake-ups only
    for (const uint32_t workers : {2u, 3u}) {
        const Result off = run(workers, 0, false, kPasses, 120);
        const Result on = run(workers, 1, false, kPasses, 120);
        const Result verify = run(workers, 2, false, kPasses, 120);
        print("off", workers, off);
        print("on", workers, on);
        print("verify", workers, verify);
        test::require(off.done && on.done && verify.done, "yield: all passes");
        test::require(off.parks > kPasses / 4, "yield: word off, idle parks grow with the slices");
        test::require(on.parks < 50 && verify.parks < 50, "yield: word on, idle parks do not grow (" +
                                                              std::to_string(on.parks) + ")");
        test::require(on.skip > kPasses / 2, "yield: skipped wakes counted");
        test::require(on.x_events == off.x_events && verify.x_events == off.x_events, "yield: same events");
        test::require(verify.late == 0, "yield: late_wake 0");
    }
    is::idle_wait_ms() = 2;
    std::printf("wake_precise_test yield ok\n");
}

void test_order() {
    const uint32_t kPasses = 2000 / kScale;
    for (const uint32_t workers : {2u, 3u}) {
        const Result off = run(workers, 0, true, kPasses, 120);
        const Result on = run(workers, 1, true, kPasses, 120);
        const Result verify = run(workers, 2, true, kPasses, 120);
        print("off", workers, off);
        print("on", workers, on);
        print("verify", workers, verify);
        test::require(off.done && on.done && verify.done, "order: all passes");
        test::require(off.x_events.size() == kPasses && off.h_events.size() > kPasses / 10, "order: both threads ran");
        test::require(on.x_events == off.x_events && verify.x_events == off.x_events, "order: X's events identical");
        // How often H ran depends on how the two host threads overlap (in every arm), so it is only counted.
        test::require(on.h_events.size() > kPasses / 10 && verify.h_events.size() > kPasses / 10, "order: H ran");
        test::require(verify.late == 0, "order: late_wake 0 (" + std::to_string(verify.late) + ")");
    }
    std::printf("wake_precise_test order ok\n");
}

void test_lost() {
    const uint32_t kPasses = 300 / kScale;
    constexpr uint32_t kWork = 200000;  // long enough that the other worker parked again before the slice ends
    is::idle_wait_ms() = 10000;
    for (const uint32_t workers : {2u, 3u}) {
        for (const int word : {0, 1, 2}) {
            const Result r = run(workers, word, true, kPasses, 120, kWork);
            print(word == 0 ? "off" : word == 1 ? "on" : "verify", workers, r);
            test::require(r.done, "lost: finished (" + std::to_string(r.s) + " s)");  // a miss shows as a timeout
            test::require(r.timeouts == 0, "lost: no idle park ended by its timeout");
            test::require(r.late == 0, "lost: late_wake 0");
        }
    }
    hn::precise_fault_for_test() = 1;
    is::idle_wait_ms() = 200;
    for (const uint32_t workers : {2u, 3u}) {
        hn::precise_fault_for_test() = 0;
        const Result good = run(workers, 1, true, 100, 120, kWork);
        hn::precise_fault_for_test() = 1;
        const Result r = run(workers, 1, true, 100, 120, kWork);
        print("good", workers, good);
        print("fault", workers, r);
        test::require(r.s > good.s + 2.0, "negative control: no wake for a foreign core must stall (" +
                                              std::to_string(r.s) + " s against " + std::to_string(good.s) + " s)");
    }
    hn::precise_fault_for_test() = 0;
    is::idle_wait_ms() = 2;
    std::printf("wake_precise_test lost ok\n");
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    setenv("NWIIU_NX_MALLOC", "1", 1);
    setenv("NWIIU_NX_LOCK_CENSUS", "1", 1);  // park / signal counters count only with the census
    if (mode == "unit") test_unit();
    else if (mode == "yield") test_yield();
    else if (mode == "order") test_order();
    else if (mode == "lost") test_lost();
    else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    return 0;
}

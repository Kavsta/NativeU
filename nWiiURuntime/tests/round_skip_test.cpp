// yoshirounds (2026-12-26): NWIIU_NX_ROUND_SKIP (runtime/round_skip.h) on the parallel scheduler.
//   round_skip_test unit     word parsing, census line
//   round_skip_test skip     2 and 3 workers: X alone on Cafe core 1 runs quantum after quantum; word off = no skip,
//                            on = nearly every quantum end skipped, X's passes identical
//   round_skip_test preempt  X (core 1, prio 16) + W (core 1, prio 8, woken by Y on core 0 every few passes): W must
//                            run within one quantum of X after its wake (X's iteration counter in guest memory), in
//                            every arm. Negative control: enqueue bumps no generation -> X keeps skipping, W starves
//   round_skip_test sleeper  X + S (core 1, prio 8, sleeps T ticks), the other worker parked for 10 s: S must wake
//                            within one quantum of its tick. Negative control: deadline ignored -> S oversleeps
//   round_skip_test verify   preempt + sleeper with the word = verify: rounds checked, 0 mismatches
//   round_skip_test stress   preempt + sleeper + priority flips of W by Y, 3 workers, word on (TSan target)
//   round_skip_test rules    NWIIU_THREAD_CORE address rule for another thread (the Yoshi card sets one): X still
//                            skips; rules_named: a rule naming X itself -> no snapshot, no skip (own process each:
//                            enqueue reads the rules once per process)
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/idle_spin.h"
#include "runtime/machine.h"
#include "runtime/round_skip.h"
#include "test_support.h"

#include <algorithm>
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
namespace rs = nwii::runtime::roundskip;
namespace is = nwii::runtime::idlespin;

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
constexpr uint32_t kOpA = kApi + 4;
constexpr uint32_t kThreads = 0x10100000;
constexpr uint32_t kStacks = 0x10200000;
constexpr uint32_t kObj = 0x10003000;
constexpr uint32_t kMainPark = 0x10003F00;
constexpr uint32_t kX = kThreads + 0x800 * 4, kY = kThreads + 0x800 * 5, kW = kThreads + 0x800 * 6,
                   kS = kThreads + 0x800 * 7;
constexpr uint32_t kObjW = kObj + 0x104, kObjDone = kObj + 0x108;
constexpr uint32_t kCntX = kObj + 0x200, kCntY = kObj + 0x204, kCntW = kObj + 0x208, kCntS = kObj + 0x20C;
constexpr uint64_t kQuantum = 3000;
constexpr uint32_t kInsnPerIter = 3;  // addi / stw / bdnz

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
    w.push_back(0x3B390001u);  // addi r25,r25,1
    w.push_back(0x933A0000u);  // stw r25,0(r26): the thread's iteration counter in guest memory
    w.push_back(0x4200FFF8u);  // bdnz -8
    w.push_back(18u << 26 | ((kProg - at()) & 0x03FFFFFC));  // b kProg
    w.resize(16, 0);
    std::vector<uint8_t> bytes;
    for (const uint32_t v : w)
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(v >> s));
    image.memory.map(kProg, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
    image.imports.emplace(kOpA, nwii::runtime::ImportTarget{"test", "A"});
}

struct Config {
    uint32_t workers = 2;
    uint32_t passes = 200;
    uint32_t x_work = 40000;  // X iterations per pass (13 quanta)
    bool waker = false;       // Y on core 0 wakes W (core 1) every `every` of its passes
    bool sleeper = false;     // S on core 1 sleeps sleep_ticks per pass
    bool flips = false;       // Y also flips W's priority 8 <-> 20 (stress)
    uint32_t every = 3;
    uint64_t sleep_ticks = 20000;
};

struct World {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    Config cfg;
    uint32_t x = 0, y = 0, w = 0, s = 0;  // passes (gate)
    std::vector<uint32_t> x_events;
    uint32_t wake_at = 0;                // X's counter when W was woken (gate)
    bool woke = false;
    uint32_t w_lat_max = 0, w_runs = 0;  // X iterations between W's wake and W running
    uint64_t s_wake = 0;
    bool s_armed = false;
    uint64_t s_late_max = 0;
    uint32_t s_runs = 0;
    bool flip = false;

    uint32_t read_cnt(uint32_t a) { return image.memory.read32(a, 0); }

    void make() {
        setenv("NWIIU_GUEST_CORES", std::to_string(cfg.workers).c_str(), 1);
        unsetenv("NWIIU_HOST_THREADS");
        build_image(image);
        machine = std::make_unique<Machine>(image);
        auto& m = *machine;
        m.executor().register_hle(kOpA, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            auto& m = *machine;
            switch (cpu.gpr[29]) {
            case 0:  // X: pass after pass, slices end by quantum only
                if (x >= cfg.passes) {
                    m.block_current(kObjDone);
                    return HleAction::reschedule;
                }
                x_events.push_back(x);
                ++x;
                return HleAction::return_to_lr;
            case 1:  // Y (core 0): wakes W
                if (x >= cfg.passes) {
                    m.block_current(kObjDone);
                    return HleAction::reschedule;
                }
                ++y;
                if (cfg.flips && (y % 5) == 0) {
                    flip = !flip;
                    m.set_thread_priority(kW, flip ? 20 : 8);
                }
                if (y % cfg.every == 0 && m.is_waiting_on(kW, kObjW)) {
                    wake_at = read_cnt(kCntX);
                    woke = true;
                    m.wake_waiters(kObjW);
                }
                return HleAction::return_to_lr;
            case 2: {  // W (core 1, above X)
                if (woke) {
                    const uint32_t lat = read_cnt(kCntX) - wake_at;
                    w_lat_max = std::max(w_lat_max, lat);
                    ++w_runs;
                    woke = false;
                }
                ++w;
                if (x >= cfg.passes) {
                    m.block_current(kObjDone);
                    return HleAction::reschedule;
                }
                m.block_current(kObjW);
                return HleAction::reschedule;
            }
            default: {  // S (core 1, above X): timed sleep
                if (s_armed) {
                    const uint64_t now = m.current_time_ticks();
                    s_late_max = std::max(s_late_max, now > s_wake ? now - s_wake : 0);
                    ++s_runs;
                }
                ++s;
                if (x >= cfg.passes) {
                    m.block_current(kObjDone);
                    return HleAction::reschedule;
                }
                s_wake = m.current_time_ticks() + cfg.sleep_ticks;
                s_armed = true;
                m.sleep_current(cfg.sleep_ticks);
                return HleAction::reschedule;
            }
            }
        });
        m.block_thread(m.main_thread_address(), kMainPark);
        const auto add = [&](uint32_t addr, uint32_t tag, int priority, uint8_t aff, uint32_t i, uint32_t work,
                             uint32_t cnt) {
            CPUContext c{};
            c.pc = kProg;
            c.lr = kProg;
            c.gpr[1] = kStacks + 0x1000 * (i + 1) - 0x100;
            c.gpr[29] = tag;
            c.gpr[24] = work;
            c.gpr[26] = cnt;
            m.add_suspended_thread(addr, c, priority, aff);
        };
        add(kX, 0, 16, 2, 0, cfg.x_work, kCntX);
        m.resume_thread(kX);
        if (cfg.waker) {
            add(kY, 1, 16, 1, 1, 3000, kCntY);
            add(kW, 2, 8, 2, 2, 16, kCntW);
            m.resume_thread(kY);
            m.resume_thread(kW);
            m.block_thread(kW, kObjW);
        }
        if (cfg.sleeper) {
            add(kS, 3, 8, 2, 3, 16, kCntS);
            m.resume_thread(kS);
        }
    }
    bool done() const { return x >= cfg.passes; }
    double run_to_end(double max_s) {
        const auto t0 = std::chrono::steady_clock::now();
        double sec = 0;
        while (!done() && sec < max_s) {
            const auto stop = machine->run(4'000'000'000ull, kQuantum);
            sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (stop.category != StopCategory::instruction_budget) break;
        }
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
};

struct Result {
    std::vector<uint32_t> x_events;
    uint32_t w_lat_max{}, w_runs{}, s_runs{};
    uint64_t s_late_max{};
    uint64_t skip{}, budget{}, verify{}, mismatch{}, gen{}, due{};
    double sec{};
    bool done{};
};

Result run(const Config& cfg, int word, int fault = 0, double max_s = 120) {
    rs::word() = word;
    rs::fault_for_test() = fault;
    auto& c = rs::counters();
    for (auto& v : c.c) v.store(0);
    const uint64_t mm0 = c.mismatch.load();
    Result r;
    {
        World w;
        w.cfg = cfg;
        w.make();
        r.sec = w.run_to_end(max_s);
        r.done = w.done();
        r.x_events = w.x_events;
        r.w_lat_max = w.w_lat_max;
        r.w_runs = w.w_runs;
        r.s_runs = w.s_runs;
        r.s_late_max = w.s_late_max;
    }
    r.skip = c.c[rs::kSkip].load();
    r.budget = c.c[rs::kBudget].load();
    r.verify = c.c[rs::kVerify].load();
    r.gen = c.c[rs::kRefGen].load();
    r.due = c.c[rs::kRefDue].load();
    r.mismatch = c.mismatch.load() - mm0;
    rs::word() = 0;
    rs::fault_for_test() = 0;
    return r;
}

void print(const char* name, const Config& cfg, const Result& r) {
    std::printf("  %-7s w%u x=%zu %.2f s skip %llu budget %llu gen %llu due %llu vchk %llu vbad %llu | W runs %u lat %u"
                " | S runs %u late %llu\n",
                name, cfg.workers, r.x_events.size(), r.sec, static_cast<unsigned long long>(r.skip),
                static_cast<unsigned long long>(r.budget), static_cast<unsigned long long>(r.gen),
                static_cast<unsigned long long>(r.due), static_cast<unsigned long long>(r.verify),
                static_cast<unsigned long long>(r.mismatch), r.w_runs, r.w_lat_max, r.s_runs,
                static_cast<unsigned long long>(r.s_late_max));
}

// W runs within one quantum of X after its wake (+ one block of slack for the slice-end check granularity).
constexpr uint32_t kLatBound = static_cast<uint32_t>(kQuantum / kInsnPerIter) + 16;
// S wakes within one quantum of X's guest ticks after its tick (+ the import / round slack).
constexpr uint64_t kLateBound = kQuantum + 256;

void test_unit() {
    test::require(rs::word_from(nullptr) == 0 && rs::word_from("") == 0 && rs::word_from("0") == 0 &&
                      rs::word_from("1") == 1 && rs::word_from("verify") == 2 && rs::word_from("x") == 0,
                  "unit: word parsing");
    rs::count(rs::kSkip);
    const std::string line = rs::take_line(1);
    test::require(line.find(" rskip=snap:0.0") == 0 && line.find("skip:1.0") != std::string::npos &&
                      line.find(",vbad:") != std::string::npos,
                  "unit: census line (" + line + ")");
    test::require(rs::take_line(1).find("skip:0.0") != std::string::npos, "unit: line resets the counters");
    std::printf("round_skip_test unit ok\n");
}

void test_skip() {
    for (const uint32_t workers : {2u, 3u}) {
        Config cfg;
        cfg.workers = workers;
        cfg.passes = 300 / kScale;
        const Result off = run(cfg, 0);
        const Result on = run(cfg, 1);
        print("off", cfg, off);
        print("on", cfg, on);
        test::require(off.done && on.done, "skip: all passes");
        test::require(off.skip == 0 && off.budget == 0, "skip: word off, no snapshot / skip");
        const uint64_t quanta = uint64_t{cfg.passes} * cfg.x_work * kInsnPerIter / kQuantum;
        test::require(on.skip > quanta / 2, "skip: word on, most quantum ends skipped (" + std::to_string(on.skip) +
                                                " of ~" + std::to_string(quanta) + ")");
        test::require(on.x_events == off.x_events, "skip: X's passes identical");
    }
    std::printf("round_skip_test skip ok\n");
}

Config preempt_cfg(uint32_t workers) {
    Config cfg;
    cfg.workers = workers;
    cfg.passes = 150 / kScale;
    cfg.waker = true;
    return cfg;
}
Config sleeper_cfg(uint32_t workers) {
    Config cfg;
    cfg.workers = workers;
    cfg.passes = 150 / kScale;
    cfg.sleeper = true;
    return cfg;
}

void test_preempt() {
    for (const uint32_t workers : {2u, 3u}) {
        const Config cfg = preempt_cfg(workers);
        const Result off = run(cfg, 0);
        const Result on = run(cfg, 1);
        print("off", cfg, off);
        print("on", cfg, on);
        test::require(off.done && on.done, "preempt: all passes");
        test::require(off.w_runs > 10 && on.w_runs > 10, "preempt: W woken and ran");
        test::require(off.w_lat_max <= kLatBound, "preempt: word off, W within one quantum (" +
                                                      std::to_string(off.w_lat_max) + ")");
        test::require(on.w_lat_max <= kLatBound, "preempt: word on, W within one quantum (" +
                                                     std::to_string(on.w_lat_max) + " > " +
                                                     std::to_string(kLatBound) + ")");
        test::require(on.skip > 0 && on.gen > 0, "preempt: skips and generation refusals both seen");
        test::require(on.x_events == off.x_events, "preempt: X's passes identical");
    }
    // Negative control: an enqueue that bumps no generation lets X skip past W's wake.
    const Config cfg = preempt_cfg(2);
    const Result bad = run(cfg, 1, 1);
    print("fault1", cfg, bad);
    test::require(bad.w_lat_max > 4 * kLatBound, "negative control: no enqueue bump must delay W (" +
                                                     std::to_string(bad.w_lat_max) + ")");
    std::printf("round_skip_test preempt ok\n");
}

void test_sleeper() {
    is::idle_wait_ms() = 10000;  // the other worker parks: only X's quantum ends can wake S
    for (const uint32_t workers : {2u, 3u}) {
        const Config cfg = sleeper_cfg(workers);
        const Result off = run(cfg, 0);
        const Result on = run(cfg, 1);
        print("off", cfg, off);
        print("on", cfg, on);
        test::require(off.done && on.done, "sleeper: all passes");
        test::require(off.s_runs > 10 && on.s_runs > 10, "sleeper: S slept and woke");
        test::require(off.s_late_max <= kLateBound, "sleeper: word off, S on time (" +
                                                        std::to_string(off.s_late_max) + ")");
        test::require(on.s_late_max <= kLateBound, "sleeper: word on, S on time (" + std::to_string(on.s_late_max) +
                                                       " > " + std::to_string(kLateBound) + ")");
        test::require(on.skip > 0 && on.due > 0, "sleeper: skips and deadline refusals both seen");
        test::require(on.x_events == off.x_events, "sleeper: X's passes identical");
    }
    const Config cfg = sleeper_cfg(2);
    const Result bad = run(cfg, 1, 2);
    print("fault2", cfg, bad);
    test::require(bad.s_late_max > 4 * kLateBound, "negative control: ignoring the deadline must make S oversleep (" +
                                                       std::to_string(bad.s_late_max) + ")");
    is::idle_wait_ms() = 2;
    std::printf("round_skip_test sleeper ok\n");
}

void test_verify() {
    for (const uint32_t workers : {2u, 3u}) {
        for (const bool sleeper : {false, true}) {
            const Config cfg = sleeper ? sleeper_cfg(workers) : preempt_cfg(workers);
            const Result v = run(cfg, 2);
            print(sleeper ? "vsleep" : "vpreempt", cfg, v);
            test::require(v.done, "verify: all passes");
            test::require(v.skip == 0, "verify: no round skipped");
            test::require(v.verify > 100 / kScale, "verify: rounds checked (" + std::to_string(v.verify) + ")");
            test::require(v.mismatch == 0, "verify: 0 mismatches");
        }
    }
    std::printf("round_skip_test verify ok\n");
}

void test_rules(bool named) {
    char rule[32];
    std::snprintf(rule, sizeof rule, "%08X:%u", named ? kX : kY, named ? 1u : 0u);
    setenv("NWIIU_THREAD_CORE", rule, 1);
    Config cfg;
    cfg.passes = 100 / kScale;
    const Result on = run(cfg, 1);
    print(named ? "named" : "other", cfg, on);
    test::require(on.done, "rules: all passes");
    if (named) {
        test::require(on.skip == 0 && on.budget == 0, "rules: a rule naming the thread disables its skips");
        test::require(rs::counters().c[rs::kNoSnap].load() > 0, "rules: dispatches counted without snapshot");
    } else {
        const uint64_t quanta = uint64_t{cfg.passes} * cfg.x_work * kInsnPerIter / kQuantum;
        test::require(on.skip > quanta / 2, "rules: an address rule for another thread keeps the skips");
    }
    unsetenv("NWIIU_THREAD_CORE");
    std::printf("round_skip_test %s ok\n", named ? "rules_named" : "rules");
}

void test_stress() {
    for (const uint32_t workers : {2u, 3u}) {
        Config cfg = preempt_cfg(workers);
        cfg.sleeper = true;
        cfg.flips = true;
        cfg.every = 2;
        cfg.passes = 300 / kScale;
        const Result off = run(cfg, 0);
        const Result on = run(cfg, 1);
        print("off", cfg, off);
        print("on", cfg, on);
        test::require(off.done && on.done, "stress: all passes");
        test::require(on.x_events == off.x_events, "stress: X's passes identical");
        test::require(on.skip > 0, "stress: skips seen");
        // W and S share priority 8 on core 1 (FIFO between them), so S's lateness has no one-quantum bound here;
        // both must keep running.
        test::require(on.s_runs > 10 && on.w_runs > 10, "stress: S and W ran");
    }
    std::printf("round_skip_test stress ok\n");
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    setenv("NWIIU_NX_MALLOC", "1", 1);
    if (mode == "unit") test_unit();
    else if (mode == "skip") test_skip();
    else if (mode == "preempt") test_preempt();
    else if (mode == "sleeper") test_sleeper();
    else if (mode == "verify") test_verify();
    else if (mode == "stress") test_stress();
    else if (mode == "rules") test_rules(false);
    else if (mode == "rules_named") test_rules(true);
    else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    return 0;
}

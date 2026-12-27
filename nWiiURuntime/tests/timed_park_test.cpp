// nxtimedpark (2026-12-25): NWIIU_NX_TIMED_PARK=mpq|deadline|sleep|1|verify (runtime/timed_park.h) on a real Machine
// with the real coreinit MP handlers and synthetic guest code.
//   timed_park_test unit       word parsing, helpers (next_due, ns_until, wait_met), the Dekker pair, the tpark fields
//   timed_park_test join       cooperative (deterministic). Main forks one 18 000-instruction task to a core-0 worker
//                              that waits for RUN, then MPWaitTaskQ(DONE). Join overshoot (task end -> main past the
//                              wait) and fork lateness in guest ticks. Word off: the 0.05 ms poll overshoots (failing
//                              first number); mpq: within two quanta. Per-thread event values identical off / on.
//   timed_park_test join_nowake negative control: kQState writers skip the wake (test hook): only the 2 ms re-poll ends
//                              the waits, mpq_late > 0 and the overshoot is the re-poll.
//   timed_park_test states     cooperative: three waiters (RUN / STOP / DONE); MPStartTaskQ, MPStopTaskQ and a run to
//                              DONE each wake exactly the waiter whose mask the new state meets (mpq), same global
//                              event order off / on; MPWaitTaskQWithTimeout(200 us) expires at the same tick off / on.
//   timed_park_test stress <2|3> parallel cores, EXIT_FAST + SYNC_DIRECT on: 2 000 fork-joins on one queue of 6 tasks,
//                              main joins with MPWaitTaskQ(DONE), the other cores wait for RUN. Every task ran once per
//                              fork, no hang, mpq_late 0 (word off / mpq / verify).
//   timed_park_test deadline   parallel cores 2 + a wall-clock tie: main naps 300 us while core 0 runs long slices.
//                              Word off: the parked core-1 worker wakes at its 2 ms time-out; deadline: at ~300 us.
//   timed_park_test sleep      parallel cores 2 + tie: main naps 8 ms, nothing else runs; a 1 ms DIRECT audio point
//                              is installed. Word off: the idle worker sleeps under the gate (gate_held_sleep ~ all,
//                              audio points stall ~8 ms); sleep: parks without the gate (gate_held ~0), audio points
//                              keep their period, the naps keep their length (guest time unchanged).
//   timed_park_test parkword   ParkWord (park_word.h) on the native backend and the fallback: wait returns at once on
//                              a changed word, times out on an unchanged one, wake reaches the waiter, 200 000
//                              ping-pong hand-offs between two threads lose no wake (negative control: a wake sent
//                              without changing the word first is not seen = the protocol, not luck). Then the
//                              scheduler with the word: stress 2 / 3 and deadline / sleep pass with ParkWord parks.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/exit_fast.h"
#include "runtime/machine.h"
#include "runtime/park_word.h"
#include "runtime/slice_inline.h"
#include "runtime/swap_pacer.h"
#include "runtime/timed_park.h"
#include "test_support.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <map>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestClockTie;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;
namespace tp = nwii::runtime::timedpark;
namespace xf = nwii::runtime::exitfast;
namespace si = nwii::runtime::sliceinline;

constexpr uint64_t kTicksPerUs = abi::kBusClockSpeed / 4 / 1'000'000;  // 62
constexpr uint64_t kPollTicks = abi::kBusClockSpeed / 4 / 20000;      // the Cemu 0.05 ms poll

constexpr uint32_t kProg = 0x02000000;  // programs, 0x200 each
constexpr uint32_t kTaskLong = 0x02001000, kTaskShort = 0x02001100;
constexpr uint32_t kApi = 0x02100000;   // unmapped import stubs
constexpr uint32_t kLog = kApi, kNap = kApi + 4, kPark = kApi + 8, kHold = kApi + 12, kReset = kApi + 16,
                   kStart = kApi + 20, kRun = kApi + 24, kWait = kApi + 28, kWaitTo = kApi + 32, kStop = kApi + 36;
constexpr uint32_t kParkObject = 0x10003000, kHoldObject = 0x10003040, kStepFlag = 0x10003080;
constexpr uint32_t kStacks = 0x10010000;  // 0x60000
constexpr uint32_t kData = 0x10100000;    // 0x40000
constexpr uint32_t kQBytes = 0x50, kTaskBytes = 0x2C;
constexpr uint32_t kRunSt = 2, kStopSt = 8, kDoneSt = 0x10;

constexpr uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return op << 26 | rt << 21 | ra << 16 | (static_cast<uint32_t>(d) & 0xFFFF);
}
constexpr uint32_t li(uint32_t rt, int32_t v) { return d_form(14, rt, 0, v); }
constexpr uint32_t lis(uint32_t rt, int32_t v) { return d_form(15, rt, 0, v); }
constexpr uint32_t ori(uint32_t ra, uint32_t rs, uint32_t v) { return 24u << 26 | rs << 21 | ra << 16 | (v & 0xFFFF); }
constexpr uint32_t addi(uint32_t rt, uint32_t ra, int32_t v) { return d_form(14, rt, ra, v); }
constexpr uint32_t lwz(uint32_t rt, uint32_t ra, int32_t d) { return d_form(32, rt, ra, d); }
constexpr uint32_t stw(uint32_t rs, uint32_t ra, int32_t d) { return d_form(36, rs, ra, d); }
constexpr uint32_t mr(uint32_t ra, uint32_t rs) { return 31u << 26 | rs << 21 | ra << 16 | rs << 11 | 444u << 1; }
constexpr uint32_t mflr(uint32_t rt) { return 0x7C0802A6u | rt << 21; }
constexpr uint32_t mtlr(uint32_t rs) { return 0x7C0803A6u | rs << 21; }
constexpr uint32_t mtctr(uint32_t rs) { return 0x7C0903A6u | rs << 21; }
constexpr uint32_t kBdnzSelf = 0x42000000u, kBlr = 0x4E800020u, kSelfLoop = 0x48000000u;

struct Asm {
    uint32_t base;
    std::vector<uint32_t> w;
    uint32_t here() const { return base + static_cast<uint32_t>(w.size()) * 4; }
    Asm& op(uint32_t x) {
        w.push_back(x);
        return *this;
    }
    Asm& bl(uint32_t to) { return op(18u << 26 | ((to - here()) & 0x03FFFFFC) | 1); }
    Asm& b(uint32_t to) { return op(18u << 26 | ((to - here()) & 0x03FFFFFC)); }
    Asm& load(uint32_t rt, uint32_t v) {  // rt = 32-bit constant
        op(lis(rt, static_cast<int32_t>(v >> 16)));
        return op(ori(rt, rt, v & 0xFFFF));
    }
    Asm& log(uint32_t v) {
        load(3, v);
        return bl(kLog);
    }
    void map(ExecutionImage& image) const {
        std::vector<uint8_t> bytes;
        for (const uint32_t x : w)
            for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(x >> s));
        bytes.resize((bytes.size() + 63) / 64 * 64, 0);
        image.memory.map(base, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
    }
};

struct Event {
    uint32_t thread, value;
    uint64_t ticks;
    int64_t wall_ns;
};

int64_t wall_now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void set_cores(uint32_t cores) {
    if (cores == 0) unsetenv("NWIIU_GUEST_CORES");
    else setenv("NWIIU_GUEST_CORES", std::to_string(cores).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
}

struct World {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    std::mutex m;
    std::vector<Event> events;
    uint32_t next_data = kData;
    uint32_t next_prog = kProg;

    World() {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kStacks, 0x60000, {true, true, false});
        image.memory.map(kData, 0x40000, {true, true, false});
        image.memory.map(kParkObject, 0x100, {true, true, false});
        {   // long task(data, size): Log(0x100000 | size); ++*data; 18 000 turns; Log(0x200000 | size); return data
            Asm a{kTaskLong, {}};
            a.op(mflr(30)).op(mr(28, 3)).op(mr(26, 4));
            a.op(d_form(15, 3, 26, 0x10)).bl(kLog);  // addis r3, r26, 0x10
            a.op(lwz(5, 28, 0)).op(addi(5, 5, 1)).op(stw(5, 28, 0));
            a.op(li(27, 18000)).op(mtctr(27)).op(kBdnzSelf);
            a.op(d_form(15, 3, 26, 0x20)).bl(kLog);
            a.op(mr(3, 28)).op(mtlr(30)).op(kBlr);
            a.map(image);
        }
        {   // short task: ++*data; 40 turns; return data
            Asm a{kTaskShort, {}};
            a.op(lwz(5, 3, 0)).op(addi(5, 5, 1)).op(stw(5, 3, 0));
            a.op(li(27, 40)).op(mtctr(27)).op(kBdnzSelf).op(kBlr);
            a.map(image);
        }
        const std::pair<uint32_t, const char*> imports[] = {
            {kReset, "MPResetTaskQ"}, {kStart, "MPStartTaskQ"},           {kRun, "MPRunTasksFromTaskQ"},
            {kWait, "MPWaitTaskQ"},   {kWaitTo, "MPWaitTaskQWithTimeout"}, {kStop, "MPStopTaskQ"}};
        for (const auto& [a, n] : imports) image.imports.emplace(a, ImportTarget{"coreinit", n});
        image.imports.emplace(kLog, ImportTarget{"test", "Log"});
        image.imports.emplace(kNap, ImportTarget{"test", "Nap"});
        image.imports.emplace(kPark, ImportTarget{"test", "Park"});
        image.imports.emplace(kHold, ImportTarget{"test", "Hold"});
    }
    uint32_t alloc(uint32_t bytes) {
        const uint32_t a = next_data;
        next_data += (bytes + 15) & ~15u;
        return a;
    }
    // A queue of n READY tasks (Cemu layout, counters in slot 1), state INIT. Task i: data = its counter word.
    uint32_t make_queue(uint32_t n, uint32_t func, uint32_t* counters_out = nullptr) {
        auto& mem = image.memory;
        const uint32_t q = alloc(kQBytes), tasks = alloc(n * 4), objs = alloc(n * 0x30), counters = alloc(n * 4);
        for (uint32_t o = 0; o < kQBytes; o += 4) mem.write32(q + o, 0, 0);
        mem.write32(q + 0x00, q, 0);
        mem.write32(q + 0x04, 1, 0);
        mem.write32(q + 0x08, n, 0);
        mem.write32(q + 0x0C, n, 0);
        mem.write32(q + 0x2C + 4, n, 0);  // end[1]
        mem.write32(q + 0x38, tasks, 0);
        mem.write32(q + 0x3C, n, 0);
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t t = objs + i * 0x30;
            for (uint32_t o = 0; o < kTaskBytes; o += 4) mem.write32(t + o, 0, 0);
            mem.write32(t + 0x00, t, 0);
            mem.write32(t + 0x04, q, 0);
            mem.write32(t + 0x08, 2, 0);  // READY
            mem.write32(t + 0x0C, func, 0);
            mem.write32(t + 0x10, counters + i * 4, 0);
            mem.write32(t + 0x14, i, 0);
            mem.write32(t + 0x1C, 3, 0);
            mem.write32(counters + i * 4, 0, 0);
            mem.write32(tasks + i * 4, t, 0);
        }
        if (counters_out != nullptr) *counters_out = counters;
        return q;
    }
    uint32_t prog(const std::function<void(Asm&)>& body) {
        Asm a{next_prog, {}};
        body(a);
        a.map(image);
        const uint32_t at = next_prog;
        next_prog += 0x200;
        return at;
    }
    void make_machine() {
        machine = std::make_unique<Machine>(image);
        auto& mc = *machine;
        mc.executor().register_hle(kLog, [this](CPUContext& cpu, GuestMemory&) {
            std::lock_guard g(m);  // under the gate anyway
            events.push_back({machine->current_thread_address(), cpu.gpr[3], machine->current_time_ticks(), wall_now()});
            return HleAction::return_to_lr;
        });
        mc.executor().register_hle(kNap, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            machine->sleep_current(cpu.gpr[3]);
            return HleAction::reschedule;
        });
        mc.executor().register_hle(kPark, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            machine->block_current(kParkObject);
            return HleAction::reschedule;
        });
        mc.executor().register_hle(kHold, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            machine->block_current(kHoldObject);
            return HleAction::reschedule;
        });
    }
    // Thread t: program pc on `core`, r31 = q, r30 / r29 = extra arguments.
    void setup(uint32_t t, uint32_t core, uint32_t pc, uint32_t q, uint32_t r30 = 0, uint32_t r29 = 0,
               uint32_t stack_slot = 0) {
        auto& c = machine->context(t);
        c.pc = pc;
        c.gpr[1] = kStacks + 0x10000 * (stack_slot + 1) - 0x100;
        c.gpr[31] = q;
        c.gpr[30] = r30;
        c.gpr[29] = r29;
        machine->set_thread_affinity(t, static_cast<uint8_t>(1u << core));
    }
    uint32_t add(uint32_t core, uint32_t pc, int32_t priority, uint32_t q, uint32_t r30, uint32_t r29,
                 uint32_t stack_slot) {
        CPUContext ctx;
        const uint32_t t = machine->add_thread(ctx, priority);
        setup(t, core, pc, q, r30, r29, stack_slot);
        return t;
    }
    std::vector<Event> take() {
        std::lock_guard g(m);
        return events;
    }
    size_t count(uint32_t thread, uint32_t value) {
        std::lock_guard g(m);
        return static_cast<size_t>(std::count_if(events.begin(), events.end(), [&](const Event& e) {
            return e.thread == thread && e.value == value;
        }));
    }
};

void run_ok(Machine& m, uint64_t budget, uint64_t quantum) {
    const auto stop = m.run(budget, quantum);
    if (stop.category != StopCategory::instruction_budget)
        std::fprintf(stderr, "stop %d %s pc=%08X\n", static_cast<int>(stop.category), stop.reason.c_str(), stop.pc);
    test::require(stop.category == StopCategory::instruction_budget, "run ends on the budget (" + stop.reason + ")");
}

struct WordScope {
    explicit WordScope(int w, int exit_fast = 0, int direct = 0) {
        tp::word() = w;
        xf::word() = exit_fast;
        si::direct() = direct;
        si::level() = 0;
        tp::reset_counters();
        tp::waiters() = 0;  // the registry is per machine; threads left blocked by an earlier machine are gone
        tp::drain_pending() = false;
    }
    ~WordScope() {
        tp::word() = 0;
        xf::word() = 0;
        si::direct() = 0;
        tp::no_wake_for_test() = false;
    }
};

// ---- unit ----
void test_unit() {
    test::require(tp::word_from(nullptr) == 0 && tp::word_from("") == 0 && tp::word_from("0") == 0, "off");
    test::require(tp::word_from("1") == tp::kAll && tp::word_from("all") == tp::kAll, "1 = all three");
    test::require(tp::word_from("verify") == (tp::kAll | tp::kVerify), "verify");
    test::require(tp::word_from("mpq") == tp::kMpq && tp::word_from("deadline") == tp::kDeadline &&
                      tp::word_from("sleep") == tp::kSleep,
                  "single parts");
    test::require(tp::word_from("mpq,deadline") == (tp::kMpq | tp::kDeadline) &&
                      tp::word_from("mpq+sleep") == (tp::kMpq | tp::kSleep),
                  "combined parts");
    test::require(tp::word_from("mpq,bogus") == 0 && tp::word_from("yes") == 0, "unknown token = off");
    test::require(tp::describe(tp::kMpq | tp::kSleep) == "mpq,sleep" && tp::describe(0) == "off", "describe");
    test::require(tp::rdv_direct_refuses("1") && !tp::rdv_direct_refuses("0") && !tp::rdv_direct_refuses(nullptr),
                  "rdv refusal");
    // wait_met = the handler's wait_satisfied (Cemu)
    test::require(tp::wait_met(kRunSt, kRunSt) && !tp::wait_met(1, kRunSt) && tp::wait_met(kDoneSt, kDoneSt | kRunSt) &&
                      !tp::wait_met(kStopSt, kDoneSt) && tp::wait_met(1, 0x1) && tp::wait_met(4, 0),
                  "wait_met");
    // next_due: own cores only, waiting sleepers only
    struct T {
        bool sleeping;
        uint64_t tick;
        uint8_t cores;
    };
    const std::vector<T> ts = {{true, 500, 1}, {true, 300, 2}, {false, 100, 2}, {true, 700, 7}};
    const auto each = [&](auto&& fn) {
        for (const auto& t : ts) fn(t.sleeping, t.tick, t.cores);
    };
    test::require(tp::next_due(each, 1) == 500 && tp::next_due(each, 2) == 300 && tp::next_due(each, 4) == 700 &&
                      tp::next_due(each, 7) == 300,
                  "next_due");
    const auto none = [](auto&&) {};
    test::require(tp::next_due(none, 7) == tp::kNone, "next_due none");
    // ns_until: rounded up, capped, 0 when due
    const double tpn = 62.15625e6 / 1e9;
    test::require(tp::ns_until(1000, 1000, tpn, 2'000'000) == 0 && tp::ns_until(1000, 900, tpn, 2'000'000) == 0,
                  "due = 0");
    const uint64_t ns300 = tp::ns_until(0, 18647, tpn, 2'000'000);
    test::require(ns300 >= 300'000 && ns300 <= 300'020, "300 us (" + std::to_string(ns300) + ")");
    test::require(tp::ns_until(0, 1'000'000'000, tpn, 2'000'000) == 2'000'000 &&
                      tp::ns_until(0, tp::kNone, tpn, 2'000'000) == 2'000'000,
                  "capped");
    test::require(tp::min3(5, 3, 9) == 3 && tp::min3(1, 3, 2) == 1 && tp::min3(4, 4, 2) == 2, "min3");
    // Dekker pair
    tp::waiters() = 0;
    tp::drain_pending() = false;
    tp::offgate_begin();
    test::require(tp::t_offgate(), "ungated step marked");
    test::require(!tp::offgate_done() && !tp::t_offgate() && !tp::drain_pending(), "no waiter: no hand-off");
    test::require(!tp::take_drain(), "nothing to drain");
    tp::waiters() = 1;
    tp::offgate_begin();
    test::require(tp::offgate_done() && tp::drain_pending(), "waiter: hand-off raised, caller kicks");
    tp::offgate_begin();
    test::require(!tp::offgate_done() && tp::drain_pending(), "second completion: already raised, no second kick");
    test::require(tp::take_drain() && !tp::take_drain() && !tp::drain_pending(), "drained once");
    tp::waiters() = 0;
    // line
    tp::reset_counters();
    tp::counters().mpq_wait = 30;
    tp::counters().mpq_wake = 27;
    tp::counters().mpq_late = 2;
    tp::counters().dl_timeouts = 2;
    tp::counters().dl_late_ns = 30'000;
    tp::counters().sleep_off_ns = 6'000'000;
    const std::string line = tp::take_line(3);
    test::require(line.find(" mpq_wait/f=10.0 mpq_wake/f=9.0 ") != std::string::npos &&
                      line.find(" mpq_late=2 ") != std::string::npos &&
                      line.find(" dl_late_us=15.0 ") != std::string::npos &&
                      line.find(" sleep_off_ms/f=2.000 ") != std::string::npos,
                  "line: " + line);
    test::require(tp::take_line(3).find(" mpq_wait/f=0.0 ") != std::string::npos &&
                      tp::take_line(3).find(" mpq_late=2 ") != std::string::npos,
                  "per-frame fields reset, totals kept");
    tp::reset_counters();
    std::printf("timed_park_test unit ok\n");
}

// ---- join (cooperative) ----
struct JoinResult {
    std::vector<uint32_t> main_seq, worker_seq;
    uint64_t overshoot = 0, lateness = 0;
    uint32_t joins = 0;
    uint64_t late = 0, repoll = 0, wake = 0, waits = 0;
};

JoinResult run_join(int word, bool nowake, uint32_t joins) {
    WordScope scope(word);
    tp::no_wake_for_test() = nowake;
    set_cores(0);
    World w;
    const uint32_t q = w.make_queue(1, kTaskLong);
    // main: Log(4); Reset; Start; Wait(DONE); Log(3); loop
    const uint32_t main_pc = w.prog([](Asm& a) {
        const uint32_t top = a.here();
        a.log(4);
        a.op(mr(3, 31)).bl(kReset);
        a.op(mr(3, 31)).bl(kStart);
        a.op(mr(3, 31)).op(li(4, kDoneSt)).bl(kWait);
        a.log(3);
        a.b(top);
    });
    // worker: Wait(RUN); Run(q, 1); loop
    const uint32_t worker_pc = w.prog([](Asm& a) {
        const uint32_t top = a.here();
        a.op(mr(3, 31)).op(li(4, kRunSt)).bl(kWait);
        a.op(mr(3, 31)).op(li(4, 1)).bl(kRun);
        a.b(top);
    });
    const uint32_t spin_pc = w.prog([](Asm& a) { a.op(kSelfLoop); });
    w.make_machine();
    auto& m = *w.machine;
    test::require(m.host_thread_count() == 0, "cooperative");
    const uint32_t main = m.main_thread_address();
    w.setup(main, 1, main_pc, q, 0, 0, 0);
    w.setup(abi::kDefaultThreadCore0, 0, worker_pc, q, 0, 0, 1);
    m.resume_thread(abi::kDefaultThreadCore0);
    w.add(2, spin_pc, 31, 0, 0, 0, 2);  // keeps the budget moving; never outranks the others
    constexpr uint64_t kQuantum = 200;
    for (int chunk = 0; chunk < 400 && w.count(main, 3) < joins; ++chunk) run_ok(m, 400'000, kQuantum);
    JoinResult r;
    uint64_t task_end = 0, fork_start = 0;
    for (const auto& e : w.take()) {
        if (e.thread == main) {
            r.main_seq.push_back(e.value);
            if (e.value == 4) fork_start = e.ticks;
            if (e.value == 3 && task_end != 0 && r.joins < joins) {
                r.overshoot += e.ticks - task_end;
                ++r.joins;
                task_end = 0;
            }
        } else if (e.thread == abi::kDefaultThreadCore0) {
            r.worker_seq.push_back(e.value);
            if (e.value == 0x100000 && fork_start != 0 && r.joins < joins) r.lateness += e.ticks - fork_start;
            if (e.value == 0x200000) task_end = e.ticks;
        }
    }
    r.late = tp::counters().mpq_late.load();
    r.repoll = tp::counters().mpq_repoll.load();
    r.wake = tp::counters().mpq_wake.load();
    r.waits = tp::counters().mpq_wait.load();
    return r;
}

void test_join() {
    constexpr uint32_t kJoins = 30;
    const JoinResult off = run_join(0, false, kJoins), on = run_join(tp::kMpq, false, kJoins);
    test::require(off.joins == kJoins && on.joins == kJoins, "all joins seen");
    std::printf("join off: overshoot %.0f ticks/join, fork lateness %.0f ticks/fork (poll %llu ticks)\n",
                off.overshoot / double(kJoins), off.lateness / double(kJoins),
                static_cast<unsigned long long>(kPollTicks));
    std::printf("join mpq: overshoot %.0f ticks/join, fork lateness %.0f ticks/fork, waits %llu wakes %llu repoll "
                "%llu late %llu\n",
                on.overshoot / double(kJoins), on.lateness / double(kJoins),
                static_cast<unsigned long long>(on.waits), static_cast<unsigned long long>(on.wake),
                static_cast<unsigned long long>(on.repoll), static_cast<unsigned long long>(on.late));
    // failing-first: the poll overshoots by a fraction of the 0.05 ms period on average
    test::require(off.overshoot >= kJoins * 400, "word off: the poll overshoots the join");
    test::require(on.overshoot <= kJoins * 2 * 200 + kJoins * 64, "mpq: the join wakes within two quanta");
    test::require(on.overshoot * 3 < off.overshoot, "mpq: join overshoot well below the poll");
    test::require(on.lateness * 3 < off.lateness, "mpq: fork lateness (worker waiting for RUN) well below the poll");
    // (a worker that reaches Wait(RUN) after main's next Start does not block: waits < 2 per join)
    test::require(on.late == 0 && on.repoll == 0 && on.wake >= kJoins && on.wake + 2 >= on.waits,
                  "mpq: every blocked wait ended by a wake, none late");
    const size_t n = std::min(off.main_seq.size(), on.main_seq.size());
    const size_t k = std::min(off.worker_seq.size(), on.worker_seq.size());
    test::require(n >= 2 * kJoins && k >= 2 * kJoins, "event sequences long enough");
    test::require(std::equal(off.main_seq.begin(), off.main_seq.begin() + n, on.main_seq.begin()) &&
                      std::equal(off.worker_seq.begin(), off.worker_seq.begin() + k, on.worker_seq.begin()),
                  "per-thread event values identical off / on");
    std::printf("timed_park_test join ok\n");
}

void test_join_nowake() {
    constexpr uint32_t kJoins = 6;
    const JoinResult on = run_join(tp::kMpq, false, kJoins), bad = run_join(tp::kMpq, true, kJoins);
    std::printf("join_nowake: overshoot %.0f ticks/join (mpq %.0f), repoll %llu, late %llu\n",
                bad.overshoot / double(kJoins), on.overshoot / double(kJoins),
                static_cast<unsigned long long>(bad.repoll), static_cast<unsigned long long>(bad.late));
    test::require(bad.joins == kJoins, "the re-poll alone still ends every wait (no soft lock)");
    test::require(bad.late > 0 && bad.repoll > 0, "negative control: missing wakes show as mpq_late");
    test::require(bad.overshoot > on.overshoot * 10, "negative control: the overshoot becomes the re-poll");
    std::printf("timed_park_test join_nowake ok\n");
}

// ---- states (cooperative) ----
struct StatesResult {
    std::vector<std::pair<uint32_t, uint32_t>> order;  // (thread, value)
    uint64_t timeout_ticks = 0;
    uint32_t timeout_r3 = 99;
};

StatesResult run_states(int word) {
    WordScope scope(word);
    set_cores(0);
    World w;
    const uint32_t q = w.make_queue(1, kTaskShort);
    const uint32_t q_never = w.make_queue(0, kTaskShort);
    // waiter: Wait(q, r30); Log(r29); Hold (forever)
    const uint32_t waiter_pc = w.prog([](Asm& a) {
        a.op(mr(3, 31)).op(mr(4, 30)).bl(kWait);
        a.op(mr(3, 29)).bl(kLog);
        a.bl(kHold);
        a.op(kSelfLoop);
    });
    // main: Gate; Start; Log(0x51); Gate; Stop; Log(0x52); Gate; Reset; Start; Run(q, 1); Log(0x53); Gate;
    //       Log(0x60); WaitTo(q_never, DONE, 200 us); Log(0x61 + (r3 << 8)); spin
    // Gate = spin until the harness sets the step flag, clear it (main also keeps the instruction budget moving;
    // the one extra thread slot goes to the third waiter).
    const auto gate = [](Asm& a) {
        const uint32_t top = a.here();
        a.op(lwz(5, 27, 0)).op(d_form(11, 0, 5, 0));                                 // cmpwi r5, 0
        a.op(16u << 26 | 12u << 21 | 2u << 16 | ((top - a.here()) & 0xFFFC));        // beq top
        a.op(li(5, 0)).op(stw(5, 27, 0));
    };
    const uint32_t main_pc = w.prog([q_never, gate](Asm& a) {
        a.load(27, kStepFlag);
        gate(a);
        a.op(mr(3, 31)).bl(kStart);
        a.log(0x51);
        gate(a);
        a.op(mr(3, 31)).bl(kStop);
        a.log(0x52);
        gate(a);
        a.op(mr(3, 31)).bl(kReset);
        a.op(mr(3, 31)).bl(kStart);
        a.op(mr(3, 31)).op(li(4, 1)).bl(kRun);
        a.log(0x53);
        gate(a);
        a.log(0x60);
        a.load(3, q_never).op(li(4, kDoneSt)).op(li(5, 0)).load(6, 200'000).bl(kWaitTo);
        a.op(d_form(21, 3, 3, (8 << 11) | (0 << 6) | (23 << 1)));  // rlwinm r3, r3, 8, 0, 23
        a.op(addi(3, 3, 0x61)).bl(kLog);
        a.op(kSelfLoop);
    });
    w.make_machine();
    auto& m = *w.machine;
    const uint32_t main = m.main_thread_address();
    w.setup(main, 1, main_pc, q, 0, 0, 0);
    const uint32_t w_run = abi::kDefaultThreadCore0, w_stop = abi::kDefaultThreadCore2;
    w.setup(w_run, 0, waiter_pc, q, kRunSt, 0xA1, 1);
    w.setup(w_stop, 2, waiter_pc, q, kStopSt, 0xA2, 2);
    m.context(w_run).gpr[29] = 0xA1;
    m.context(w_stop).gpr[29] = 0xA2;
    m.resume_thread(w_run);
    m.resume_thread(w_stop);
    const uint32_t w_done = w.add(2, waiter_pc, 16, q, kDoneSt, 0xA3, 3);
    const auto next_step = [&] { w.image.memory.write32(kStepFlag, 1, 0); };
    const bool event = (word & tp::kMpq) != 0;
    const auto waiting = [&](uint32_t t) { return m.is_waiting_on(t, q); };
    // 4 steps x 25 000 instructions stay below the 2 ms re-poll (124 000 ticks): a blocked waiter is never caught
    // between its time-out and its re-check.
    const auto step = [&] { run_ok(m, 25'000, 100); };
    step();
    if (event) test::require(waiting(w_run) && waiting(w_stop) && waiting(w_done), "mpq: all three blocked on q");
    uint64_t wake0 = tp::counters().mpq_wake.load();
    next_step();  // -> Start (RUN)
    step();
    test::require(w.count(w_run, 0xA1) == 1 && w.count(w_stop, 0xA2) == 0 && w.count(w_done, 0xA3) == 0,
                  "RUN reached the RUN waiter only");
    if (event) {
        test::require(waiting(w_stop) && waiting(w_done), "mpq: STOP / DONE waiters still blocked");
        test::require(tp::counters().mpq_wake.load() - wake0 == 1, "mpq: exactly one wake for RUN");
    }
    wake0 = tp::counters().mpq_wake.load();
    next_step();  // -> Stop (STOP)
    step();
    test::require(w.count(w_stop, 0xA2) == 1 && w.count(w_done, 0xA3) == 0, "STOP reached the STOP waiter only");
    if (event) {
        test::require(waiting(w_done), "mpq: DONE waiter still blocked");
        test::require(tp::counters().mpq_wake.load() - wake0 == 1, "mpq: exactly one wake for STOP");
    }
    wake0 = tp::counters().mpq_wake.load();
    next_step();  // -> Reset, Start, Run (DONE)
    step();
    test::require(w.count(w_done, 0xA3) == 1, "DONE reached the DONE waiter");
    if (event) test::require(tp::counters().mpq_wake.load() - wake0 == 1, "mpq: exactly one wake for DONE");
    if (event) test::require(tp::counters().mpq_late.load() == 0, "mpq: no late wait");
    next_step();  // -> WaitTo
    step();
    StatesResult r;
    uint64_t t60 = 0;
    for (const auto& e : w.take()) {
        r.order.push_back({e.thread, e.value});
        if (e.thread == main && e.value == 0x60) t60 = e.ticks;
        if (e.thread == main && (e.value & 0xFF) == 0x61) {
            r.timeout_ticks = e.ticks - t60;
            r.timeout_r3 = e.value >> 8;
        }
    }
    return r;
}

void test_states() {
    const StatesResult off = run_states(0), on = run_states(tp::kMpq);
    if (off.order != on.order) {
        for (const auto* r : {&off, &on}) {
            std::fprintf(stderr, "%s:", r == &off ? "off" : "mpq");
            for (const auto& [t, v] : r->order) std::fprintf(stderr, " %08X:%X", t, v);
            std::fprintf(stderr, "\n");
        }
    }
    // The event wake may run a waiter before main logs its next step (the poll needed 50 us), so the
    // global interleave may differ; each thread's own sequence must not, and every waiter must log only
    // after the transition it waits for (A1 after 0x51, A2 after 0x52, A3 after 0x52 + Run).
    const auto per_thread = [](const StatesResult& r) {
        std::map<uint32_t, std::vector<uint32_t>> m;
        for (const auto& [t, v] : r.order) m[t].push_back(v);
        return m;
    };
    test::require(per_thread(off) == per_thread(on), "per-thread event sequences identical off / on");
    const auto pos = [](const StatesResult& r, uint32_t v) {
        for (size_t i = 0; i < r.order.size(); ++i)
            if (r.order[i].second == v) return static_cast<int>(i);
        return -1;
    };
    for (const auto* r : {&off, &on}) {
        test::require(pos(*r, 0xA1) > pos(*r, 0x51) && pos(*r, 0xA2) > pos(*r, 0x52) &&
                          pos(*r, 0xA3) > pos(*r, 0x52) && pos(*r, 0x60) > pos(*r, 0xA3),
                      "each waiter wakes only after its transition");
    }
    test::require(off.timeout_r3 == 0 && on.timeout_r3 == 0, "WithTimeout returns FALSE on expiry");
    const uint64_t deadline = 200 * kTicksPerUs;
    std::printf("states: timeout off %llu ticks, mpq %llu ticks (deadline %llu)\n",
                static_cast<unsigned long long>(off.timeout_ticks), static_cast<unsigned long long>(on.timeout_ticks),
                static_cast<unsigned long long>(deadline));
    test::require(off.timeout_ticks >= deadline && on.timeout_ticks >= deadline, "no early expiry");
    const uint64_t diff =
        off.timeout_ticks > on.timeout_ticks ? off.timeout_ticks - on.timeout_ticks : on.timeout_ticks - off.timeout_ticks;
    test::require(diff <= kPollTicks + 400, "WithTimeout expires at the same tick off / on (within one poll)");
    std::printf("timed_park_test states ok\n");
}

// ---- stress (parallel cores) ----
bool g_nodrain = false;  // negative control of the ungated hand-off: the gated drain is skipped
uint64_t run_stress(uint32_t cores, int word, uint32_t forks) {
    WordScope scope(word, 1, 1);
    set_cores(cores);
    World w;
    uint32_t counters = 0;
    constexpr uint32_t kTasks = 6;
    const uint32_t q = w.make_queue(kTasks, kTaskShort, &counters);
    const uint32_t main_pc = w.prog([](Asm& a) {
        const uint32_t top = a.here();
        a.op(mr(3, 31)).bl(kReset);
        a.op(mr(3, 31)).bl(kStart);
        a.op(mr(3, 31)).op(li(4, 1)).bl(kRun);
        a.op(mr(3, 31)).op(li(4, kDoneSt)).bl(kWait);
        a.log(3);
        a.b(top);
    });
    const uint32_t worker_pc = w.prog([](Asm& a) {
        const uint32_t top = a.here();
        a.op(mr(3, 31)).op(li(4, kRunSt)).bl(kWait);
        a.op(mr(3, 31)).op(li(4, 1)).bl(kRun);
        a.b(top);
    });
    w.make_machine();
    auto& m = *w.machine;
    test::require(m.host_thread_count() == cores, "host workers as configured");
    const uint32_t main = m.main_thread_address();
    w.setup(main, 1, main_pc, q, 0, 0, 0);
    w.setup(abi::kDefaultThreadCore0, 0, worker_pc, q, 0, 0, 1);
    m.resume_thread(abi::kDefaultThreadCore0);
    w.setup(abi::kDefaultThreadCore2, 2, worker_pc, q, 0, 0, 2);
    m.resume_thread(abi::kDefaultThreadCore2);
    const uint64_t xfast0 = xf::counters().fast.load();
    const auto t0 = std::chrono::steady_clock::now();
    while (w.count(main, 3) < forks) {
        run_ok(m, 2'000'000, 2000);
        test::require(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(240),
                      "stress: no hang (" + std::to_string(w.count(main, 3)) + " forks)");
    }
    const uint32_t joined = static_cast<uint32_t>(w.count(main, 3));
    for (uint32_t i = 0; i < kTasks; ++i) {
        const uint32_t c = w.image.memory.read32(counters + i * 4, 0);
        test::require(c == joined || c == joined + 1,
                      "every task ran once per fork (task " + std::to_string(i) + ": " + std::to_string(c) + " runs, " +
                          std::to_string(joined) + " joins)");
    }
    const auto& c = tp::counters();
    const uint64_t xfast = xf::counters().fast.load() - xfast0;
    std::printf("stress cores=%u word=%s: %u joins in %.2f s, waits %llu wakes %llu repoll %llu late %llu recheck %llu "
                "defer %llu drain %llu xfast %llu\n",
                cores, tp::describe(word).c_str(), joined,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
                static_cast<unsigned long long>(c.mpq_wait.load()), static_cast<unsigned long long>(c.mpq_wake.load()),
                static_cast<unsigned long long>(c.mpq_repoll.load()), static_cast<unsigned long long>(c.mpq_late.load()),
                static_cast<unsigned long long>(c.mpq_recheck.load()),
                static_cast<unsigned long long>(c.mpq_defer.load()), static_cast<unsigned long long>(c.mpq_drain.load()),
                static_cast<unsigned long long>(xfast));
    if (word & tp::kMpq) {
        if (g_nodrain) {
            test::require(c.mpq_defer.load() > 0 && c.mpq_late.load() > 0,
                          "stress nodrain: handed-over wakes are lost without the drain (control)");
            return xfast * 1000 / joined;
        }
        test::require(c.mpq_late.load() == 0, "stress: no late wait (a lost wake would show here)");
        test::require(c.mpq_wake.load() + c.mpq_drain.load() > 0, "stress: waits ended by wakes");
    }
    if ((word & tp::kMpq) == 0) test::require(tp::waiters().load() == 0, "no waiter registry without the word");
    return xfast * 1000 / (joined == 0 ? 1 : joined);  // ungated completions per 1000 joins
}

void test_stress(uint32_t cores) {
    const uint64_t off = run_stress(cores, 0, 2000);
    const uint64_t mpq = run_stress(cores, tp::kMpq, 2000);
    run_stress(cores, tp::kAll | tp::kVerify, 2000);
    if (cores == 2) {
        tp::no_drain_for_test() = true;
        g_nodrain = true;
        run_stress(cores, tp::kMpq, 300);
        g_nodrain = false;
        tp::no_drain_for_test() = false;
    }
    // The word must not cost the EXIT_FAST path: completions stay ungated (the wake is handed to the gate).
    test::require(off == 0 || mpq * 10 >= off * 9, "stress: mpq keeps >= 90 % of the ungated completions per join");
    std::printf("timed_park_test stress %u ok\n", cores);
}

// ---- deadline / sleep (parallel cores 2, wall-clock tie) ----
struct Tie {
    GuestClockTie tie{[] { return wall_now(); },
                      [](int64_t ns) { std::this_thread::sleep_until(std::chrono::steady_clock::time_point(
                                           std::chrono::nanoseconds(ns))); }};
};

std::vector<int64_t> nap_lengths(World& w, uint32_t thread) {
    std::vector<int64_t> out;
    int64_t t1 = 0;
    for (const auto& e : w.take()) {
        if (e.thread != thread) continue;
        if (e.value == 1) t1 = e.wall_ns;
        if (e.value == 2 && t1 != 0) {
            out.push_back(e.wall_ns - t1);
            t1 = 0;
        }
    }
    return out;
}
int64_t median(std::vector<int64_t> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}
int64_t pct(std::vector<int64_t> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, static_cast<size_t>(p * static_cast<double>(v.size())))];
}

int64_t run_deadline(int word) {
    WordScope scope(word);
    set_cores(2);
    World w;
    constexpr uint32_t kNaps = 40;
    const uint32_t main_pc = w.prog([](Asm& a) {
        a.op(li(29, kNaps));
        const uint32_t top = a.here();
        a.op(addi(29, 29, -1));
        a.log(1);
        a.load(3, static_cast<uint32_t>(300 * kTicksPerUs)).bl(kNap);
        a.log(2);
        a.op(d_form(11, 0, 29, 0));  // cmpwi r29, 0
        a.op(16u << 26 | 4u << 21 | 2u << 16 | ((top - a.here()) & 0xFFFC));  // bne top
        a.op(kSelfLoop);
    });
    const uint32_t busy_pc = w.prog([](Asm& a) { a.op(kSelfLoop); });
    w.make_machine();
    auto& m = *w.machine;
    Tie tie;
    tie.tie.start(m.coreinit().ticks());
    m.set_clock_tie(&tie.tie);
    const uint32_t main = m.main_thread_address();
    w.setup(main, 1, main_pc, 0, 0, 0, 0);
    w.setup(abi::kDefaultThreadCore0, 0, busy_pc, 0, 0, 0, 1);
    m.resume_thread(abi::kDefaultThreadCore0);
    const auto t0 = std::chrono::steady_clock::now();
    while (w.count(main, 2) < kNaps && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(60))
        run_ok(m, 400'000'000, 40'000'000);
    m.set_clock_tie(nullptr);
    const auto naps = nap_lengths(w, main);
    test::require(naps.size() >= kNaps / 2, "deadline: naps seen (" + std::to_string(naps.size()) + ")");
    const int64_t med = median(naps);
    std::printf("deadline word=%s: %zu naps of 300 us, median %.0f us, p90 %.0f us, dl_park %llu late %.1f us\n",
                tp::describe(word).c_str(), naps.size(), med / 1e3, pct(naps, 0.9) / 1e3,
                static_cast<unsigned long long>(tp::counters().dl_park.load()),
                tp::counters().dl_timeouts.load() == 0
                    ? 0.0
                    : tp::counters().dl_late_ns.load() / 1e3 / static_cast<double>(tp::counters().dl_timeouts.load()));
    for (const int64_t n : naps) test::require(n >= 290'000, "a nap never ends early (guest time = wall)");
    return med;
}

void test_deadline() {
    const int64_t off = run_deadline(0), on = run_deadline(tp::kDeadline);
    test::require(off >= 1'200'000, "word off: the parked worker wakes at its 2 ms time-out (failing first)");
    test::require(on <= 900'000, "deadline: the parked worker wakes at the sleeper's deadline");
    std::printf("timed_park_test deadline ok\n");
}

struct SleepResult {
    int64_t nap_median = 0, nap_max = 0, audio_p90 = 0;
    uint64_t gate_held_ns = 0, sleep_off = 0;
    size_t points = 0;
};
std::vector<int64_t>* g_points = nullptr;

SleepResult run_sleep(int word) {
    WordScope scope(word);
    set_cores(2);
    World w;
    constexpr uint32_t kNaps = 25;
    const uint32_t main_pc = w.prog([](Asm& a) {
        a.op(li(29, kNaps));
        const uint32_t top = a.here();
        a.op(addi(29, 29, -1));
        a.log(1);
        a.load(3, static_cast<uint32_t>(8000 * kTicksPerUs)).bl(kNap);
        a.log(2);
        a.op(d_form(11, 0, 29, 0));
        a.op(16u << 26 | 4u << 21 | 2u << 16 | ((top - a.here()) & 0xFFFC));
        a.log(9);
        a.op(kSelfLoop);
    });
    w.make_machine();
    auto& m = *w.machine;
    std::vector<int64_t> points;
    g_points = &points;
    m.cafe_runtime().set_audio_point([](void*, uint64_t now_ns) { g_points->push_back(static_cast<int64_t>(now_ns)); },
                                     nullptr, 1'000'000);
    Tie tie;
    tie.tie.start(m.coreinit().ticks());
    m.set_clock_tie(&tie.tie);
    const uint32_t main = m.main_thread_address();
    w.setup(main, 1, main_pc, 0, 0, 0, 0);
    const auto t0 = std::chrono::steady_clock::now();
    while (w.count(main, 9) == 0 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(60))
        run_ok(m, 2'000'000, 100'000);
    m.set_clock_tie(nullptr);
    m.cafe_runtime().set_audio_point(nullptr, nullptr, 0);
    g_points = nullptr;
    const auto naps = nap_lengths(w, main);
    test::require(naps.size() == kNaps, "sleep: all naps seen (" + std::to_string(naps.size()) + ")");
    // audio gaps inside the nap window only (first Log(1) .. last Log(2))
    int64_t first = 0, last = 0;
    for (const auto& e : w.take()) {
        if (e.thread == main && e.value == 1 && first == 0) first = e.wall_ns;
        if (e.thread == main && e.value == 2) last = e.wall_ns;
    }
    std::vector<int64_t> gaps;
    int64_t prev = 0;
    for (const int64_t p : points) {
        if (p < first || p > last) continue;
        if (prev != 0) gaps.push_back(p - prev);
        prev = p;
    }
    SleepResult r;
    r.nap_median = median(naps);
    r.nap_max = *std::max_element(naps.begin(), naps.end());
    r.audio_p90 = gaps.empty() ? (last - first) : pct(gaps, 0.9);
    r.points = gaps.size() + 1;
    r.gate_held_ns = tp::counters().gate_held_sleep_ns.load();
    r.sleep_off = tp::counters().sleep_off.load();
    // 8000 us x 62 ticks (integer ticks per us) = 7.979 ms of tied wall time
    for (const int64_t n : naps) test::require(n >= 7'970'000, "a nap never ends early (guest time = wall)");
    std::printf("sleep word=%s: nap median %.2f ms max %.2f ms, audio points %zu p90 gap %.2f ms, gate_held_sleep "
                "%.1f ms, sleep_off parks %llu\n",
                tp::describe(word).c_str(), r.nap_median / 1e6, r.nap_max / 1e6, r.points, r.audio_p90 / 1e6,
                r.gate_held_ns / 1e6, static_cast<unsigned long long>(r.sleep_off));
    return r;
}

void test_sleep() {
    // The worker word reads (word / gate_held) need a tied clock; counters are read with the word on only, so the off
    // arm runs with the word set to an unrelated part (mpq): the idle path is then today's.
    const SleepResult off = run_sleep(tp::kMpq), on = run_sleep(tp::kSleep | tp::kDeadline);
    test::require(off.gate_held_ns >= 100'000'000, "word off: the idle worker sleeps holding the gate (failing first)");
    test::require(off.audio_p90 >= 5'000'000, "word off: DIRECT audio points stall during the gated sleep");
    test::require(on.gate_held_ns <= 5'000'000, "sleep: no sleep under the gate");
    test::require(on.sleep_off >= 25, "sleep: the idle worker parks to the deadline");
    test::require(on.audio_p90 <= 2'500'000, "sleep: DIRECT audio points keep their 1 ms period during the naps");
    test::require(on.nap_median <= 9'500'000, "sleep: naps keep their length");
    std::printf("timed_park_test sleep ok\n");
}

// ---- vsync (nxcore2free) ----
// parallel cores 2 + tie + a 1 ms DIRECT audio point. Main: Log(1); nap <work> (OSSleepTicks-like, "other" sleeper);
// GX2WaitForVsync on the guest-sleeper path (NWIIU_PACE_VSYNC_SLEEP=1 shape: the pacer's vsync_wait, a guest sleep to
// the deadline unless the wait took NWIIU_PACE_LATE_SKIP, then the sleeper mark gx2_runtime.cpp sets); swap(1).
// Checks the tpark split (vsync_sleep_ms vs the rest of sleep_off), late_skip, frame lengths (never shorter than the
// interval: game time not sped up) and that DIRECT audio points keep their period whether or not the vsync sleeper
// exists.
struct VsyncResult {
    int64_t frame_median = 0, frame_min = 0, audio_p90 = 0;
    uint64_t late = 0, vsync_ns = 0, flip_ns = 0, sleep_off_ns = 0;
    std::string line;
};
constexpr uint32_t kVsync = kApi + 40, kSwapImp = kApi + 44;
VsyncResult run_vsync(bool late_skip, int64_t work_ms) {
    WordScope scope(tp::kSleep | tp::kDeadline);
    tp::clear_sleeper_marks();
    set_cores(2);
    World w;
    constexpr uint32_t kFrames = 14;
    w.image.imports.emplace(kVsync, ImportTarget{"test", "Vsync"});
    w.image.imports.emplace(kSwapImp, ImportTarget{"test", "Swap"});
    const uint32_t main_pc = w.prog([work_ms](Asm& a) {
        a.op(li(29, kFrames));
        const uint32_t top = a.here();
        a.op(addi(29, 29, -1));
        a.log(1);
        a.load(3, static_cast<uint32_t>(work_ms * 1000 * kTicksPerUs)).bl(kNap);
        a.bl(kVsync);
        a.bl(kSwapImp);
        a.op(d_form(11, 0, 29, 0));
        a.op(16u << 26 | 4u << 21 | 2u << 16 | ((top - a.here()) & 0xFFFC));
        a.log(1);
        a.log(9);
        a.op(kSelfLoop);
    });
    w.make_machine();
    auto& m = *w.machine;
    Tie tie;
    nwii::runtime::SwapPacer pacer([] { return wall_now(); },
                                   [](int64_t ns) {
                                       std::this_thread::sleep_until(
                                           std::chrono::steady_clock::time_point(std::chrono::nanoseconds(ns)));
                                   });
    pacer.set_late_skip(late_skip);
    m.executor().register_hle(kVsync, [&](CPUContext& cpu, GuestMemory&) {
        cpu.pc = cpu.lr;
        const auto wait = pacer.vsync_wait();
        if (wait.late) {
            tp::counters().late_skip.fetch_add(1);
        } else {
            const uint64_t tick = tie.tie.deadline_ticks(wait.deadline_ns);
            m.sleep_current_until(tick);
            tp::mark_sleeper(tp::kSleeperVsync, m.current_thread_address(), tick);
        }
        return HleAction::reschedule;
    });
    m.executor().register_hle(kSwapImp, [&](CPUContext& cpu, GuestMemory&) {
        pacer.swap(1);
        cpu.pc = cpu.lr;
        return HleAction::return_to_lr;
    });
    std::vector<int64_t> points;
    g_points = &points;
    m.cafe_runtime().set_audio_point([](void*, uint64_t now_ns) { g_points->push_back(static_cast<int64_t>(now_ns)); },
                                     nullptr, 1'000'000);
    tie.tie.start(m.coreinit().ticks());
    m.set_clock_tie(&tie.tie);
    const uint32_t main = m.main_thread_address();
    w.setup(main, 1, main_pc, 0, 0, 0, 0);
    const auto t0 = std::chrono::steady_clock::now();
    while (w.count(main, 9) == 0 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(60))
        run_ok(m, 2'000'000, 100'000);
    m.set_clock_tie(nullptr);
    m.cafe_runtime().set_audio_point(nullptr, nullptr, 0);
    g_points = nullptr;
    std::vector<int64_t> starts;
    for (const auto& e : w.take())
        if (e.thread == main && e.value == 1) starts.push_back(e.wall_ns);
    test::require(starts.size() == kFrames + 1, "vsync: all frames seen");
    std::vector<int64_t> frames;
    for (size_t i = 3; i < starts.size(); ++i) frames.push_back(starts[i] - starts[i - 1]);  // skip warm-up frames
    std::vector<int64_t> gaps;
    int64_t prev = 0;
    for (const int64_t p : points) {
        if (p < starts[3] || p > starts.back()) continue;
        if (prev != 0) gaps.push_back(p - prev);
        prev = p;
    }
    VsyncResult r;
    r.frame_median = median(frames);
    r.frame_min = *std::min_element(frames.begin(), frames.end());
    r.audio_p90 = pct(gaps, 0.9);
    auto& c = tp::counters();
    r.late = c.late_skip.load();
    r.vsync_ns = c.vsync_sleep_ns.load();
    r.flip_ns = c.flip_sleep_ns.load();
    r.sleep_off_ns = c.sleep_off_ns.load();
    r.line = tp::take_line(kFrames);
    std::printf("vsync late_skip=%d work=%lld ms: frame median %.2f min %.2f ms, late %llu, vsync_sleep %.1f ms, "
                "sleep_off %.1f ms, audio p90 %.2f ms\n",
                late_skip ? 1 : 0, static_cast<long long>(work_ms), r.frame_median / 1e6, r.frame_min / 1e6,
                static_cast<unsigned long long>(r.late), r.vsync_ns / 1e6, r.sleep_off_ns / 1e6, r.audio_p90 / 1e6);
    return r;
}

void test_vsync() {
    constexpr double kP = 16.683350;
    // word off: a 20 ms frame waits for the next vblank (33.4 ms): ~13 ms per frame belongs to the vsync sleeper
    const VsyncResult off = run_vsync(false, 20);
    test::require(off.late == 0, "off: no late skip");
    test::require(off.frame_median > 32'500'000, "off: 20 ms frames are rounded up to 2 vblanks (failing first)");
    test::require(off.vsync_ns >= 14 * 9'000'000ull, "off: the vsync sleeper owns ~13 ms of sleep_off per frame");
    test::require(off.sleep_off_ns >= off.vsync_ns + 14 * 15'000'000ull, "off: the nap (other sleeper) is the rest");
    // late skip: no sleeper armed, the frame is the work time, the nap's share of sleep_off is unchanged
    const VsyncResult on = run_vsync(true, 20);
    test::require(on.late >= 12, "late skip: every late frame skips (late_skip/f > 0)");
    // (sleep_off and its split are summed over the idle workers, 2 here; only the warm-up waits before the first
    // flip / first late frame may still sleep)
    test::require(on.vsync_ns <= 4 * 17'500'000ull && on.vsync_ns * 5 < off.vsync_ns,
                  "late skip: no vsync sleep after the warm-up");
    test::require(on.frame_median < 23'000'000, "late skip: 20 ms frames stay ~20 ms");
    test::require(on.frame_min >= static_cast<int64_t>(kP * 1e6) - 200'000, "late skip: never shorter than the interval");
    test::require(on.sleep_off_ns >= 14 * 15'000'000ull, "late skip: the nap still parks (other sleeper)");
    test::require(on.line.find(" late_skip/f=") != std::string::npos &&
                      on.line.find(" vsync_sleep_ms/f=") != std::string::npos &&
                      on.line.find(" flip_sleep_ms/f=") != std::string::npos,
                  "tpark line carries the split");
    // short frame: still waits for its vblank with the word on
    const VsyncResult shortf = run_vsync(true, 5);
    test::require(shortf.late == 0, "short frames never skip");
    test::require(shortf.frame_median > 15'800'000 && shortf.vsync_ns >= 14 * 8'000'000ull,
                  "a 5 ms frame still waits for its vblank (vsync sleeper)");
    // DIRECT audio points keep their 1 ms period with and without the vsync sleeper
    for (const auto* r : {&off, &on, &shortf})
        test::require(r->audio_p90 <= 2'500'000, "audio points do not depend on the vsync sleep");
    std::printf("timed_park_test vsync ok\n");
}
// ---- parkword ----
namespace pw = nwii::runtime::parkword;
void parkword_backend(pw::Backend b) {
    pw::backend() = b;
    std::atomic<uint32_t> w{5};
    auto t0 = std::chrono::steady_clock::now();
    test::require(pw::wait(w, 4, 50'000'000), "changed word: returns at once");
    test::require(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(20), "no sleep on a changed word");
    t0 = std::chrono::steady_clock::now();
    test::require(!pw::wait(w, 5, 3'000'000), "unchanged word: times out");
    const auto slept = std::chrono::steady_clock::now() - t0;
    test::require(slept >= std::chrono::microseconds(2500) && slept < std::chrono::milliseconds(200),
                  "timeout length");
    // wake reaches a waiter
    std::atomic<bool> done{false};
    std::thread waiter([&] {
        while (w.load() == 5) pw::wait(w, 5, 1'000'000'000);
        done = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    w.store(6, std::memory_order_release);
    pw::wake(w, 1);
    waiter.join();
    test::require(done.load(), "wake ends the wait");
    // ping-pong: no lost wake (each side waits up to 5 s; a lost wake would show as a long run)
    std::atomic<uint32_t> a{0}, c{0};
    constexpr uint32_t kRounds = 200'000;
    const auto p0 = std::chrono::steady_clock::now();
    std::thread pong([&] {
        for (uint32_t i = 0; i < kRounds; ++i) {
            while (a.load(std::memory_order_acquire) == i) pw::wait(a, i, 5'000'000'000ull);
            c.store(i + 1, std::memory_order_release);
            pw::wake(c, 1);
        }
    });
    for (uint32_t i = 0; i < kRounds; ++i) {
        a.store(i + 1, std::memory_order_release);
        pw::wake(a, 1);
        while (c.load(std::memory_order_acquire) == i) pw::wait(c, i, 5'000'000'000ull);
    }
    pong.join();
    const double s_pp = std::chrono::duration<double>(std::chrono::steady_clock::now() - p0).count();
    test::require(s_pp < 60.0, "ping-pong finished without a lost wake");
    std::printf("parkword %s: wait/timeout/wake ok, %u ping-pong rounds in %.2f s (%.1f us/round)\n", pw::name(b),
                kRounds, s_pp, s_pp * 1e6 / kRounds);
}

void test_parkword() {
    const pw::Backend native = pw::detect();
    parkword_backend(native);
    if (native != pw::Backend::fallback) parkword_backend(pw::Backend::fallback);
    pw::backend() = native;
    // Negative control: a wake without a word change is not a wake (the waiter re-checks the word and times out).
    {
        std::atomic<uint32_t> w{1};
        std::thread late([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            pw::wake(w, 1);
        });
        const bool changed = pw::wait(w, 1, 20'000'000);
        late.join();
        test::require(!changed && w.load() == 1, "negative control: an unannounced wake does not count");
    }
    // The scheduler with ParkWord parks.
    pw::word() = true;
    run_stress(2, tp::kMpq, 1000);
    run_stress(3, 0, 1000);
#if defined(NWII_PARKWORD_TSAN)
    std::printf("parkword: wall-clock deadline/sleep phases skipped under TSan (timing, not races)\n");
#else
    const int64_t dl = run_deadline(tp::kDeadline);
    test::require(dl <= 900'000, "parkword + deadline: the parked worker wakes at the sleeper's deadline");
    const SleepResult sl = run_sleep(tp::kSleep | tp::kDeadline);
    test::require(sl.gate_held_ns <= 5'000'000 && sl.audio_p90 <= 2'500'000, "parkword + sleep");
#endif
    pw::word() = false;
    std::printf("timed_park_test parkword ok (%s)\n", pw::name(native));
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    setenv("NWIIU_ALARM_FIRE", "1", 1);
    if (mode == "unit") test_unit();
    else if (mode == "join") test_join();
    else if (mode == "join_nowake") test_join_nowake();
    else if (mode == "states") test_states();
    else if (mode == "stress") test_stress(argc > 2 ? static_cast<uint32_t>(std::atoi(argv[2])) : 2);
    else if (mode == "deadline") test_deadline();
    else if (mode == "sleep") test_sleep();
    else if (mode == "parkword") test_parkword();
    else if (mode == "vsync") test_vsync();
    else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    return 0;
}

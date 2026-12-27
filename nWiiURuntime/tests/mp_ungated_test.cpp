// yoshigate (2026-12-26): NWIIU_NX_MP_UNGATED (runtime/mp_ungated.h), MP task-queue imports without the big gate, with
// the real coreinit MP handlers, native blocks on the lean import path (as the NRO's generated code) and synthetic
// fork-join schedules shaped like Yoshi's (main forks ~N tasks, all cores claim with granularity 1, main waits DONE).
//   mp_ungated_test unit     word parsing, the mpug= field
//   mp_ungated_test diff     one thread runs a fixed script over every MP import and state (INIT / RUN / DONE / STOP
//                            queues, full queue, wrong task state, satisfied and unsatisfied waits, claimable and empty
//                            claims): r3 after every call and the guest bytes are identical word off / on; with the
//                            word, exactly the calls that need no scheduler went ungated, the others declined. Again
//                            with NWIIU_NX_TIMED_PARK=mpq: the state writers that may wake a waiter decline too.
//   mp_ungated_test order    NWIIU_GUEST_CORES=2: core 1 and core 0 each fork-join on their own queue (InitTaskQ,
//                            InitTask/EnqueueTask x n, StartTaskQ, GetTaskQInfo, RunTasksFromTaskQ, WaitTaskQ,
//                            TermTaskQ); each worker's event sequence (task order, every r3) is identical off / on, in
//                            plain and rig words (EXIT_FAST + SYNC_DIRECT).
//   mp_ungated_test stress   NWIIU_GUEST_CORES=3, one shared queue: main forks 24 tasks per round for 300 rounds while
//                            core 0 + core 2 claim / poll (RunTasksFromTaskQ, GetTaskQInfo) without pause; every task
//                            runs exactly once per round, result / state / done words exact; ungated calls race with
//                            gated claims and ungated task ends (EXIT_FAST arm). TSan build: clean.
//   mp_ungated_test stress_nolock  negative control: the ungated path skips the MP lock. TSan must report.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/exit_fast.h"
#include "runtime/gx2_lean.h"
#include "runtime/lean_import.h"
#include "runtime/machine.h"
#include "runtime/mp_ungated.h"
#include "runtime/slice_inline.h"
#include "runtime/timed_park.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;
namespace mu = nwii::runtime::mpungated;
namespace xf = nwii::runtime::exitfast;
namespace si = nwii::runtime::sliceinline;
namespace tp = nwii::runtime::timedpark;

constexpr uint32_t kDrive = 0x02000000;  // native block per script (id 0..2)
constexpr uint32_t kTask = 0x02000100;   // task body (native block)
constexpr uint32_t kImp = 0xC0000000;
constexpr uint32_t kData = 0x10000000;   // 0x40000
constexpr uint32_t kStacks = 0x10100000; // 0x60000
constexpr uint32_t kBlockObj = 0x10000F00;

constexpr std::array<const char*, 18> kImports{
    "MPInitTask",       "MPTermTask",       "MPGetTaskInfo",  "MPGetTaskUserData",   "MPSetTaskUserData",
    "MPInitTaskQ",      "MPEnqueTask",      "MPStartTaskQ",   "MPStopTaskQ",         "MPTermTaskQ",
    "MPGetTaskQInfo",   "MPResetTaskQ",     "MPDequeTask",    "MPDequeTasks",        "MPWaitTaskQ",
    "MPWaitTaskQWithTimeout", "MPRunTasksFromTaskQ", "Done"};
uint32_t imp(const char* name) {
    for (uint32_t i = 0; i < kImports.size(); ++i)
        if (std::strcmp(kImports[i], name) == 0) return kImp + 4 * i;
    std::abort();
}

struct Op {
    uint32_t import = 0;
    std::array<uint32_t, 4> args{};
};

// A script yields the thread's next op from the r3 of the previous one (first call: prev_valid = false). An op with
// import 0 ends the script (the thread blocks for good).
using Script = std::function<Op(bool prev_valid, uint32_t prev_r3, GuestMemory& m)>;
std::array<Script, 3> g_script;
std::array<std::vector<uint32_t>, 3> g_events;  // per script id: r3 of every op, task bodies (0x8xxxxxxx)
std::atomic<uint32_t> g_done{0};
Machine* g_machine = nullptr;
std::array<bool, 3> g_started{};

void drive(CPUContext& cpu, GuestMemory& m) {
    const uint32_t id = (cpu.pc - kDrive) / 4;
    cpu.instruction_count += 4;
    const bool prev = g_started[id];
    if (prev) g_events[id].push_back(cpu.gpr[3]);
    g_started[id] = true;
    const Op op = g_script[id](prev, cpu.gpr[3], m);
    if (op.import == 0) {
        cpu.pc = imp("Done");
        cpu.lr = kDrive + 4 * id;
        return;
    }
    for (uint32_t i = 0; i < 4; ++i) cpu.gpr[3 + i] = op.args[i];
    cpu.lr = kDrive + 4 * id;
    cpu.pc = op.import;
}
// task(data, size): ++*data; log 0x80000000 | size on the running script; return data.
void task_body(CPUContext& cpu, GuestMemory& m) {
    const uint32_t data = cpu.gpr[3];
    m.write32(data, m.read32(data, cpu.pc) + 1, cpu.pc);
    const uint32_t id = cpu.gpr[29];
    if (id < 3) g_events[id].push_back(0x80000000u | cpu.gpr[4]);
    cpu.instruction_count += 6;
    cpu.pc = cpu.lr;
}

struct World {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    uint32_t next = kData + 0x1000;
    uint32_t alloc(uint32_t bytes) {
        const uint32_t a = next;
        next += (bytes + 15) & ~15u;
        return a;
    }
    World() {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kDrive, 0x1000, {true, false, true});
        image.memory.map(kData, 0x40000, {true, true, false});
        image.memory.map(kStacks, 0x60000, {true, true, false});
        image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
        for (uint32_t i = 0; i < kImports.size(); ++i)
            image.imports.emplace(kImp + 4 * i,
                                  ImportTarget{i + 1 == kImports.size() ? "test" : "coreinit", kImports[i]});
    }
    void make_machine() {
        machine = std::make_unique<Machine>(image);
        g_machine = machine.get();
        auto& ex = machine->executor();
        ex.set_native_chain(1);
        for (uint32_t id = 0; id < 3; ++id) ex.register_native(kDrive + 4 * id, 1, drive);
        ex.register_native(kTask, 1, task_body);
        ex.register_hle(imp("Done"), [](CPUContext& cpu, GuestMemory&) {
            const uint32_t id = (cpu.lr - kDrive) / 4;
            g_machine->block_current(kBlockObj + 4 * id);
            g_done.fetch_add(1);
            return HleAction::reschedule;
        });
    }
    // Script `id` on the thread for `core` (r29 = id: the task body logs on it).
    void start(uint32_t id, uint32_t core) {
        auto& m = *machine;
        const uint32_t t = core == 1 ? m.main_thread_address()
                           : core == 0 ? abi::kDefaultThreadCore0
                                       : abi::kDefaultThreadCore2;
        auto& c = m.context(t);
        c.pc = kDrive + 4 * id;
        c.gpr[1] = kStacks + 0x20000 * core + 0x1F000;
        c.gpr[29] = id;
        m.set_thread_affinity(t, static_cast<uint8_t>(1u << core));
        if (core != 1) m.resume_thread(t);
    }
    void run_to_end(uint32_t scripts, uint64_t budget) {
        const auto stop = machine->run(budget, 1000);
        if (!(stop.category == StopCategory::deadlock && g_done.load() == scripts)) {
            std::fprintf(stderr, "stop=%s pc=%08X done=%u\n", stop.reason.c_str(), stop.pc, g_done.load());
            machine->dump_threads(std::cerr);
        }
        test::require(stop.category == StopCategory::deadlock && g_done.load() == scripts, "every script ends");
    }
    std::vector<uint32_t> words() {
        std::vector<uint32_t> out;
        for (uint32_t a = kData; a < next; a += 4) out.push_back(image.memory.read32(a, 0));
        return out;
    }
};

struct Words {
    int mp_ungated = 0, exit_fast = 0, direct = 0, timed_park = 0;
    bool nolock = false;
};
struct Scope {
    explicit Scope(const Words& w) {
        mu::word() = w.mp_ungated;
        xf::word() = w.exit_fast;
        si::direct() = w.direct;
        si::level() = 0;
        tp::word() = w.timed_park;
        mu::no_mp_lock_for_test() = w.nolock;
        nwii::runtime::set_lean_import_override(1);
        nwii::runtime::gx2lean::set_mask_for_test(nwii::runtime::gx2lean::kImport);
        for (auto& e : g_events) e.clear();
        g_started = {};
        g_done = 0;
        mu::counters().ungated = 0;
        mu::counters().declined = 0;
    }
    ~Scope() {
        mu::no_mp_lock_for_test() = false;
        tp::word() = 0;
        for (auto& s : g_script) s = nullptr;
    }
};
void set_cores(uint32_t cores) {
    setenv("NWIIU_GUEST_CORES", std::to_string(cores).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
}

void test_unit() {
    test::require(mu::word_from(nullptr) == 0 && mu::word_from("") == 0 && mu::word_from("0") == 0 &&
                      mu::word_from("1") == 1 && mu::word_from("2") == 1 && mu::word_from("-1") == 0,
                  "word");
    mu::counters().ungated = 60;
    mu::counters().declined = 3;
    test::require(mu::take_line(3) == " mpug=20.0,decl:1.0", "mpug= field: " + mu::take_line(0));
    test::require(mu::take_line(3) == " mpug=0.0,decl:0.0", "mpug= reset");
    std::printf("mp_ungated_test unit ok\n");
}

// ---- diff: one thread, every import and state ----
constexpr uint32_t kRun = 2, kStop = 8, kDoneQ = 16;
struct DiffResult {
    std::vector<uint32_t> events, words;
    uint64_t ungated{}, declined{};
};
DiffResult run_diff(const Words& w) {
    Scope scope(w);
    set_cores(1);
    World world;
    const uint32_t q = world.alloc(0x50), arr = world.alloc(4 * 4), q2 = world.alloc(0x50), arr2 = world.alloc(2 * 4);
    uint32_t t[6], c[6];
    for (int i = 0; i < 6; ++i) t[i] = world.alloc(0x2C), c[i] = world.alloc(4);
    const uint32_t info = world.alloc(0x14), info2 = world.alloc(0x14), out = world.alloc(16);
    const auto I = [](const char* n) { return imp(n); };
    std::vector<Op> ops = {
        {I("MPInitTaskQ"), {q, arr, 4}},
        {I("MPInitTask"), {t[0], kTask, c[0], 0x10}},
        {I("MPInitTask"), {t[1], kTask, c[1], 0x11}},
        {I("MPInitTask"), {t[2], kTask, c[2], 0x12}},
        {I("MPInitTask"), {t[3], kTask, c[3], 0x13}},
        {I("MPEnqueTask"), {q, t[0]}},
        {I("MPEnqueTask"), {q, t[1]}},
        {I("MPEnqueTask"), {q, t[2]}},
        {I("MPEnqueTask"), {q, t[0]}},                // task not INIT: 0
        {I("MPGetTaskQInfo"), {q, info}},
        {I("MPRunTasksFromTaskQ"), {q, 1}},           // INIT queue: nothing to claim, 0
        {I("MPWaitTaskQ"), {q, 0}},                   // no state bit asked: met
        {I("MPWaitTaskQWithTimeout"), {q, kDoneQ, 0, 0}},  // not met, timeout 0: gated, 0
        {I("MPStartTaskQ"), {q}},
        {I("MPStartTaskQ"), {q}},                     // already running: 0
        {I("MPRunTasksFromTaskQ"), {q, 1}},           // claimable: gated, runs 3 tasks, 1
        {I("MPRunTasksFromTaskQ"), {q, 1}},           // DONE: 1
        {I("MPWaitTaskQ"), {q, kDoneQ}},              // met
        {I("MPWaitTaskQWithTimeout"), {q, kDoneQ | kRun, 0, 100000}},  // met
        {I("MPGetTaskInfo"), {t[1], info2}},
        {I("MPSetTaskUserData"), {t[1], 0xABCD}},
        {I("MPGetTaskUserData"), {t[1]}},
        {I("MPGetTaskQInfo"), {q, info}},
        {I("MPEnqueTask"), {q, t[3]}},                // DONE queue -> RUN (a waiter wake under mpq)
        {I("MPStopTaskQ"), {q}},                      // RUN, nothing running -> STOP
        {I("MPTermTaskQ"), {q}},                      // STOP, run 0: 1
        {I("MPResetTaskQ"), {q}},                     // STOP -> INIT, 4 READY
        {I("MPResetTaskQ"), {q}},                     // INIT: 0
        {I("MPTermTask"), {t[0]}},
        {I("MPInitTaskQ"), {q2, arr2, 2}},
        {I("MPInitTask"), {t[4], kTask, c[4], 0x20}},
        {I("MPInitTask"), {t[5], kTask, c[5], 0x21}},
        {I("MPEnqueTask"), {q2, t[4]}},
        {I("MPEnqueTask"), {q2, t[5]}},
        {I("MPEnqueTask"), {q2, t[4]}},               // full + not INIT: 0
        {I("MPStartTaskQ"), {q2}},
        {I("MPDequeTask"), {q2}},
        {I("MPDequeTasks"), {q2, out, 4}},
        {I("MPDequeTasks"), {q2, out + 8, 4}},        // empty: 0
        {I("MPTermTaskQ"), {q2}},                     // RUN, run 0 -> STOP, 1
        {I("MPGetTaskQInfo"), {q2, info2}},
    };
    world.make_machine();
    size_t step = 0;
    g_script[0] = [&](bool, uint32_t, GuestMemory&) { return step < ops.size() ? ops[step++] : Op{}; };
    world.start(0, 1);
    world.run_to_end(1, 1'000'000);
    test::require(step == ops.size(), "the whole script ran");
    return {g_events[0], world.words(), mu::counters().ungated.load(), mu::counters().declined.load()};
}

void test_diff() {
    for (const int mpq : {0, 1}) {
        const DiffResult off = run_diff({0, 0, 0, mpq ? tp::kMpq : 0});
        const DiffResult on = run_diff({1, 0, 0, mpq ? tp::kMpq : 0});
        test::require(off.ungated == 0 && off.declined == 0, "word off: no fast handler bound");
        test::require(off.events == on.events, "r3 after every call (and task runs) identical");
        test::require(off.words == on.words, "guest words identical");
        // 41 calls. Gated (declined): the unmet timed wait and the claimable run; with mpq also the 5 Enqueue on
        // INIT/RUN... (every Enqueue / Start / Stop: 9 + 3 + 1), both satisfied waits (2), both TermTaskQ (2).
        const uint64_t want_declined = mpq ? 2 + 8 + 3 + 1 + 3 + 2 : 2;
        test::require(on.declined == want_declined && on.ungated + on.declined == 41,
                      "mpq " + std::to_string(mpq) + ": ungated " + std::to_string(on.ungated) + ", declined " +
                          std::to_string(on.declined) + " (want " + std::to_string(41 - want_declined) + " / " +
                          std::to_string(want_declined) + ")");
        size_t tasks = 0;
        for (const uint32_t e : on.events) tasks += (e & 0x80000000u) != 0;
        test::require(tasks == 3, "the claimable run ran the three tasks");
        std::printf("diff mpq=%d: %zu events identical, ungated %llu, declined %llu\n", mpq, on.events.size(),
                    static_cast<unsigned long long>(on.ungated), static_cast<unsigned long long>(on.declined));
    }
    std::printf("mp_ungated_test diff ok\n");
}

// ---- fork-join scripts ----
// Fork-join on queue q with n tasks per round for `rounds` rounds; `run` = the forking thread claims too.
struct Fork {
    uint32_t q{}, arr{}, info{};
    std::vector<uint32_t> tasks, counters;
    uint32_t rounds{}, n{};
    uint32_t round = 0, phase = 0, i = 0;
    uint32_t bad = 0;  // counter words that were not `round` after a round (checked in the script)
    Op next(uint32_t prev_r3, GuestMemory& m) {
        const auto I = [](const char* s) { return imp(s); };
        for (;;) {
            switch (phase) {
            case 0:
                if (round == rounds) return {};
                ++round;
                phase = 1;
                i = 0;
                return {I("MPInitTaskQ"), {q, arr, n}};
            case 1:
                if (i < n) {
                    const uint32_t k = i;
                    phase = 2;
                    return {I("MPInitTask"), {tasks[k], kTask, counters[k], round << 8 | k}};
                }
                phase = 3;
                return {I("MPStartTaskQ"), {q}};
            case 2:
                phase = 1;
                return {I("MPEnqueTask"), {q, tasks[i++]}};
            case 3:
                phase = 4;
                return {I("MPGetTaskQInfo"), {q, info}};
            case 4:
                phase = 5;
                return {I("MPRunTasksFromTaskQ"), {q, 1}};
            case 5:
                phase = 6;
                return {I("MPWaitTaskQ"), {q, kDoneQ}};
            case 6:
                phase = 7;
                return {I("MPTermTaskQ"), {q}};
            case 7:
                for (uint32_t k = 0; k < n; ++k) {
                    const uint32_t t = tasks[k];
                    if (m.read32(counters[k], 0) != round || m.read32(t + 0x08, 0) != 8 ||
                        m.read32(t + 0x18, 0) != counters[k])
                        ++bad;
                }
                if (m.read32(q + 0x04, 0) != kDoneQ || m.read32(q + 0x18, 0) != n || m.read32(q + 0x10, 0) != 0) ++bad;
                phase = 0;
                continue;
            }
        }
        (void)prev_r3;
    }
};
Fork make_fork(World& w, uint32_t n, uint32_t rounds) {
    Fork f;
    f.q = w.alloc(0x50);
    f.arr = w.alloc(n * 4);
    f.info = w.alloc(0x14);
    for (uint32_t k = 0; k < n; ++k) f.tasks.push_back(w.alloc(0x2C)), f.counters.push_back(w.alloc(4));
    f.n = n;
    f.rounds = rounds;
    return f;
}

struct OrderResult {
    std::array<std::vector<uint32_t>, 3> ev;
    uint64_t ungated{};
    uint32_t bad{};
};
OrderResult run_order(const Words& w) {
    Scope scope(w);
    set_cores(2);
    World world;
    Fork a = make_fork(world, 7, 40), b = make_fork(world, 5, 50);
    world.make_machine();
    test::require(world.machine->host_thread_count() == 2, "two host workers");
    g_script[0] = [&a](bool, uint32_t r3, GuestMemory& m) { return a.next(r3, m); };
    g_script[1] = [&b](bool, uint32_t r3, GuestMemory& m) { return b.next(r3, m); };
    world.start(0, 1);
    world.start(1, 0);
    world.run_to_end(2, 400'000'000);
    return {{g_events[0], g_events[1], {}}, mu::counters().ungated.load(), a.bad + b.bad};
}

void test_order() {
    for (const int rig : {0, 1}) {
        const OrderResult off = run_order({0, rig, rig});
        const OrderResult on = run_order({1, rig, rig});
        test::require(off.bad == 0 && on.bad == 0, "every task once per round, queue words exact");
        test::require(off.ev[0] == on.ev[0] && off.ev[1] == on.ev[1], "per-thread event sequences identical");
        test::require(off.ungated == 0 && on.ungated > (40 * 7 + 50 * 5) * 2,
                      "init + enqueue (at least) went ungated: " + std::to_string(on.ungated));
        std::printf("order rig=%d: %zu/%zu events identical, ungated %llu\n", rig, on.ev[0].size(), on.ev[1].size(),
                    static_cast<unsigned long long>(on.ungated));
    }
    std::printf("mp_ungated_test order ok\n");
}

// ---- stress: one shared queue, three cores ----
void test_stress(bool nolock) {
    constexpr uint32_t kN = 24, kRounds = 300;
    for (const int xfast : {0, 1}) {
        Scope scope({1, xfast, xfast, 0, nolock});
        set_cores(3);
        World world;
        Fork f = make_fork(world, kN, kRounds);
        // The end flag is host-side (atomic): a guest word polled without a lock is a guest-level race of its own.
        std::atomic<bool> stop_flag{false};
        const uint32_t info0 = world.alloc(0x14), info2 = world.alloc(0x14);
        world.make_machine();
        test::require(world.machine->host_thread_count() == 3, "three host workers");
        g_script[0] = [&f, &stop_flag](bool, uint32_t r3, GuestMemory& m) {
            Op op = f.next(r3, m);
            if (op.import == 0) stop_flag.store(true, std::memory_order_release);
            return op;
        };
        // Workers: claim / look, back to back, until main is through.
        const auto worker = [&f, &stop_flag](uint32_t info) {
            return [&f, &stop_flag, info, flip = false](bool, uint32_t, GuestMemory&) mutable {
                if (stop_flag.load(std::memory_order_acquire)) return Op{};
                flip = !flip;
                return flip ? Op{imp("MPRunTasksFromTaskQ"), {f.q, 1}} : Op{imp("MPGetTaskQInfo"), {f.q, info}};
            };
        };
        g_script[1] = worker(info0);
        g_script[2] = worker(info2);
        world.start(0, 1);
        world.start(1, 0);
        world.start(2, 2);
        world.run_to_end(3, 4'000'000'000ull);
        size_t per[3] = {};
        for (int s = 0; s < 3; ++s)
            for (const uint32_t e : g_events[s]) per[s] += (e & 0x80000000u) != 0;
        if (!nolock) {
            test::require(f.round == kRounds && f.bad == 0, "every task once per round: bad " + std::to_string(f.bad));
            test::require(per[0] + per[1] + per[2] == size_t{kN} * kRounds, "task count");
        }
        test::require(mu::counters().ungated.load() > size_t{kN} * kRounds * 2, "ungated calls");
        std::printf("stress xfast=%d: tasks main/c0/c2 %zu/%zu/%zu, ungated %llu, declined %llu\n", xfast, per[0],
                    per[1], per[2], static_cast<unsigned long long>(mu::counters().ungated.load()),
                    static_cast<unsigned long long>(mu::counters().declined.load()));
    }
    std::printf("mp_ungated_test %s ok\n", nolock ? "stress_nolock" : "stress");
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    setenv("NWIIU_NX_MALLOC", "1", 1);
    if (mode == "unit") test_unit();
    else if (mode == "diff") test_diff();
    else if (mode == "order") test_order();
    else if (mode == "stress") test_stress(false);
    else if (mode == "stress_nolock") test_stress(true);
    else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    return 0;
}

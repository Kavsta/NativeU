// nxmpcensus NWIIU_NX_MP_CENSUS (runtime/mp_census.h).
//   mp_census_test unit      synthetic 3-core fork-join with known times: counts and us exact; wait kinds; line format;
//                            negative controls (fault 1 drops lateness, fault 2 mislabels the wait).
//   mp_census_test sched N   real scheduler, N = 2 / 3 host workers, real coreinit handlers: a fork-join over one MP
//                            task queue, then main waits in OSWaitRendezvous / OSSleepTicks / MPWaitTaskQ while core 0
//                            works. both_us > 0 only with 2 workers. Word off: nothing is counted.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/idle_spin.h"
#include "runtime/machine.h"
#include "runtime/mp_census.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace mp = nwii::runtime::mpcensus;

constexpr uint64_t kUs = 1000;

void test_unit() {
    test::require(mp::kind_of("OSWaitRendezvous") == mp::kRdv && mp::kind_of("MPWaitTaskQ") == mp::kTaskQ &&
                      mp::kind_of("MPWaitTaskQWithTimeout") == mp::kTaskQ && mp::kind_of("OSJoinThread") == mp::kJoin &&
                      mp::kind_of("OSReceiveMessage") == mp::kMsg && mp::kind_of("OSWaitEvent") == mp::kEvent &&
                      mp::kind_of("OSSleepTicks") == mp::kSleep && mp::kind_of("OSLockMutex") == mp::kMutex &&
                      mp::kind_of("OSWaitCond") == mp::kCond && mp::kind_of("OSWaitSemaphore") == mp::kSema &&
                      mp::kind_of("GX2DrawDone") == mp::kGx2 && mp::kind_of("FSReadFile") == mp::kOther,
                  "unit: wait kinds");
    mp::on_ref() = true;
    mp::reset_for_test();
    const uint64_t t = 1'000'000'000;
    constexpr uint32_t q = 0x10000000, main_thread = 0x01000000, w0 = 0x01002000, w2 = 0x010026A0;
    // Fork at t: main claims at +1 us, core 0 at +30 us, core 2 at +50 us (a second claim of core 0 is not late).
    mp::fork_start(q, t);
    mp::claim(q, 1, t + 1 * kUs);
    mp::claim(q, 0, t + 30 * kUs);
    mp::claim(q, 2, t + 50 * kUs);
    mp::claim(q, 0, t + 400 * kUs);
    mp::claim(q + 0x100, 0, t);  // a queue with no fork: ignored
    mp::task_done(1, t + 1 * kUs, t + 101 * kUs);
    mp::task_done(0, t + 30 * kUs, t + 230 * kUs);
    mp::task_done(0, t + 400 * kUs, t + 500 * kUs);
    mp::task_done(2, t + 50 * kUs, t + 950 * kUs);
    // Main blocks in the rendezvous; worker 1 parks 900 us while worker 0 runs core 2's thread (finished slice)
    // and then core 0's (still running at wake).
    mp::note_block(main_thread, mp::kRdv, 0x10A00000);
    mp::slice_begin(0, w2, t);
    mp::park_begin(1, main_thread, true, t + 100 * kUs);
    mp::slice_end(0, t + 700 * kUs);
    mp::slice_begin(0, w0, t + 700 * kUs);
    mp::park_end(1, t + 1000 * kUs);
    // A short park (< 250 us) is not booked, nor is what ran in it.
    mp::park_begin(1, main_thread, true, t + 1100 * kUs);
    mp::park_end(1, t + 1200 * kUs);
    // A long park with main not waiting.
    mp::slice_end(0, t + 1200 * kUs);
    mp::park_begin(1, main_thread, false, t + 2000 * kUs);
    mp::park_end(1, t + 2300 * kUs);
    mp::both(0, true, t);
    mp::both(0, true, t + 10 * kUs);
    mp::both(0, false, t + 40 * kUs);
    mp::both(0, false, t + 90 * kUs);
    const mp::Totals s = mp::snapshot();
    test::require(s.forks == 1, "unit: one fork");
    test::require(s.tasks[0] == 2 && s.tasks[1] == 1 && s.tasks[2] == 1, "unit: tasks per core");
    test::require(s.task_ns[0] == 300 * kUs && s.task_ns[1] == 100 * kUs && s.task_ns[2] == 900 * kUs, "unit: task ns");
    test::require(s.late_n[0] == 1 && s.late_ns[0] == 30 * kUs && s.late_n[2] == 1 && s.late_ns[2] == 50 * kUs,
                  "unit: lateness of the first claim");
    test::require(s.join_n[mp::kRdv] == 1 && s.join_ns[mp::kRdv] == 900 * kUs && s.join_n[mp::kNone] == 1 &&
                      s.join_ns[mp::kNone] == 300 * kUs,
                  "unit: long parks by wait kind");
    test::require(s.wait_n[mp::kRdv] == 2 && s.wait_ns[mp::kRdv] == 1000 * kUs && s.wait_n[mp::kNone] == 1,
                  "unit: every park by wait kind, short ones too");
    test::require(s.run_ns.at(w2) == 600 * kUs && s.run_ns.at(w0) == 300 * kUs && s.run_ns.size() == 2,
                  "unit: what ran during the long parks");
    test::require(s.both_ns == 40 * kUs, "unit: both");
    const std::string line = mp::take_line(2);
    const std::string want =
        " forks/f=0.5 tasks/f=2.0 t1=0.5/50 t0=1.0/150 t2=0.5/450 late0_us=30.0 late2_us=50.0 both_us=20"
        " join=rdv:0.50/450@10A00000,none:0.50/150@00000000"
        " wait=rdv:1.00/500@10A00000,none:0.50/150@00000000 run=010026A0:300,01002000:150";
    test::require(line == want, "unit: line (" + line + ")");
    test::require(mp::take_line(1).find("tasks/f=0.0") != std::string::npos, "unit: take_line resets the window");
    // Negative controls: the checks above do see a broken census.
    mp::fault_for_test() = 1;
    mp::fork_start(q, t);
    mp::claim(q, 0, t + 30 * kUs);
    test::require(mp::snapshot().late_n[0] == 0, "negative control: fault 1 drops lateness");
    mp::fault_for_test() = 2;
    mp::note_block(main_thread, mp::kRdv, 0x10A00000);
    mp::park_begin(1, main_thread, true, t);
    mp::park_end(1, t + 500 * kUs);
    test::require(mp::snapshot().join_n[mp::kRdv] == 0 && mp::snapshot().join_n[mp::kOther] == 1,
                  "negative control: fault 2 mislabels the wait");
    mp::fault_for_test() = 0;
    mp::reset_for_test();
    std::printf("mp_census_test unit ok\n");
}

// ---- real scheduler
constexpr uint32_t kMainCode = 0x02000000, kQ0Code = 0x02001000, kQ2Code = 0x02002000, kTaskFn = 0x02003000;
constexpr uint32_t kApi = 0x02100000;
constexpr uint32_t kData = 0x10000000, kQueue = kData, kTaskArray = kData + 0x100, kTasks = kData + 0x200;
constexpr uint32_t kRdvObj = kData + 0x600;
constexpr uint32_t kThreads = 0x10100000, kStacks = 0x10200000;
constexpr uint32_t kQ0 = kThreads + 0x2000, kQ2 = kThreads + 0x2800;
constexpr std::array<std::string_view, 8> kImports{"MPInitTaskQ",  "MPInitTask",  "MPEnqueTask",      "MPStartTaskQ",
                                                   "MPRunTasksFromTaskQ", "MPWaitTaskQ", "OSWaitRendezvous",
                                                   "OSSleepTicks"};
uint32_t import(std::string_view name) {
    for (size_t i = 0; i < kImports.size(); ++i)
        if (kImports[i] == name) return kApi + static_cast<uint32_t>(i) * 4;
    test::require(false, "import");
    return 0;
}

struct Asm {
    uint32_t base;
    std::vector<uint32_t> w;
    uint32_t at() const { return base + static_cast<uint32_t>(w.size()) * 4; }
    void li32(uint32_t r, uint32_t v) {
        w.push_back(15u << 26 | r << 21 | v >> 16);                  // lis
        w.push_back(24u << 26 | r << 21 | r << 16 | (v & 0xFFFF));  // ori
    }
    void spin(uint32_t n) {
        li32(12, n);
        w.push_back(0x7C0903A6u | 12u << 21);  // mtctr r12
        w.push_back(0x42000000u);              // bdnz .
    }
    void call(std::string_view name, std::vector<uint32_t> args) {
        for (size_t i = 0; i < args.size(); ++i) li32(3 + static_cast<uint32_t>(i), args[i]);
        w.push_back(18u << 26 | ((import(name) - at()) & 0x03FFFFFC) | 1);  // bl
    }
    void park() { w.push_back(0x48000000u); }  // b .
    void map(ExecutionImage& image) {
        w.resize((w.size() + 15) / 16 * 16, 0);
        std::vector<uint8_t> bytes;
        for (const uint32_t x : w)
            for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(x >> s));
        image.memory.map(base, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
    }
};

enum class Wait { rdv, sleep, taskq };
struct Result {
    mp::Totals t;
};
constexpr uint32_t kTaskCount = 6;

// fork-join: main enqueues kTaskCount tasks of `body` loop turns and runs them with the two other cores.
// wait arms: main blocks on `how` while core 0 works.
Result run_world(uint32_t workers, bool forkjoin, Wait how) {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    image.memory.map(kData, 0x1000, {true, true, false});
    image.memory.map(kThreads, 0x10000, {true, true, false});
    image.memory.map(kStacks, 0x40000, {true, true, false});
    for (size_t i = 0; i < kImports.size(); ++i)
        image.imports.emplace(kApi + static_cast<uint32_t>(i) * 4,
                              nwii::runtime::ImportTarget{"coreinit", std::string(kImports[i])});
    {
        Asm a{kTaskFn, {}};  // task(data = turns, size)
        a.w.push_back(0x7C0903A6u | 3u << 21);
        a.w.push_back(0x42000000u);
        a.w.push_back(0x4E800020u);
        a.map(image);
    }
    Asm m{kMainCode, {}}, q0{kQ0Code, {}}, q2{kQ2Code, {}};
    if (forkjoin) {
        m.call("MPInitTaskQ", {kQueue, kTaskArray, 16});
        for (uint32_t i = 0; i < kTaskCount; ++i) {
            m.call("MPInitTask", {kTasks + i * 0x30, kTaskFn, 300'000, 0});
            m.call("MPEnqueTask", {kQueue, kTasks + i * 0x30});
        }
        m.call("MPStartTaskQ", {kQueue});
        m.call("MPRunTasksFromTaskQ", {kQueue, 1});
        m.call("MPWaitTaskQ", {kQueue, 0x10});
        for (Asm* q : {&q0, &q2}) {
            q->spin(100'000);
            q->call("MPRunTasksFromTaskQ", {kQueue, 1});
        }
    } else if (how == Wait::rdv) {
        m.call("OSWaitRendezvous", {kRdvObj, 3});
        q0.spin(3'000'000);
        q0.call("OSWaitRendezvous", {kRdvObj, 3});
    } else if (how == Wait::sleep) {
        m.call("OSSleepTicks", {0, 2'000'000});
        q0.spin(3'000'000);
    } else {
        m.call("MPInitTaskQ", {kQueue, kTaskArray, 4});
        m.call("MPInitTask", {kTasks, kTaskFn, 3'000'000, 0});
        m.call("MPEnqueTask", {kQueue, kTasks});
        m.call("MPStartTaskQ", {kQueue});
        m.call("MPWaitTaskQ", {kQueue, 0x10});
        q0.spin(3'000'000);  // after main has started the queue
        q0.call("MPRunTasksFromTaskQ", {kQueue, 1});
    }
    m.park();
    q0.park();
    q2.park();
    m.map(image);
    q0.map(image);
    q2.map(image);

    setenv("NWIIU_GUEST_CORES", std::to_string(workers).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
    Machine machine(image);
    auto& cpu = machine.main_context();
    cpu.running = true;
    cpu.pc = kMainCode;
    cpu.lr = kMainCode;
    uint32_t i = 0;
    const auto add = [&](uint32_t thread, uint32_t pc, uint8_t affinity) {
        CPUContext c{};
        c.pc = pc;
        c.lr = pc;
        c.gpr[1] = kStacks + 0x1000 * ++i - 0x100;
        machine.add_suspended_thread(thread, c, 16, affinity);
        machine.resume_thread(thread);
    };
    add(kQ0, kQ0Code, 1);
    if (forkjoin) add(kQ2, kQ2Code, 4);
    for (int chunk = 0; chunk < 40; ++chunk) {
        const auto stop = machine.run(400'000, 1000);
        test::require(stop.category == StopCategory::instruction_budget, "sched: run (" + stop.reason + ")");
    }
    if (forkjoin)
        test::require(image.memory.read32(kQueue + 0x04, 0) == 0x10, "sched: every task ran");
    return {mp::snapshot()};
}

void test_sched(uint32_t workers) {
    namespace is = nwii::runtime::idlespin;
    is::idle_wait_ms() = 50;  // one long park per wait instead of many 2 ms ones
    mp::on_ref() = true;

    mp::reset_for_test();
    Result r = run_world(workers, true, Wait::rdv);
    const uint64_t n = r.t.tasks[0] + r.t.tasks[1] + r.t.tasks[2];
    test::require(n == kTaskCount, "sched: task count exact (" + std::to_string(n) + ")");
    test::require(r.t.forks == 1, "sched: one fork (" + std::to_string(r.t.forks) + ")");
    test::require(r.t.tasks[1] >= 1 && r.t.tasks[0] + r.t.tasks[2] >= 1, "sched: main and a worker core ran tasks");
    for (uint32_t c = 0; c < 3; ++c)
        test::require((r.t.tasks[c] == 0) == (r.t.task_ns[c] == 0) && r.t.task_ns[c] < 30'000'000'000ull,
                      "sched: task wall time only where tasks ran");
    test::require((r.t.tasks[0] == 0) == (r.t.late_n[0] == 0) && (r.t.tasks[2] == 0) == (r.t.late_n[2] == 0),
                  "sched: lateness once per claiming core");
    if (workers == 2) test::require(r.t.both_ns > 0, "sched: 2 workers, core 0 and 2 wait for one another");
    else test::require(r.t.both_ns == 0, "sched: 3 workers, both_us stays 0");

    const struct {
        Wait how;
        mp::Kind kind;
        uint32_t object;
    } arms[] = {{Wait::rdv, mp::kRdv, kRdvObj}, {Wait::sleep, mp::kSleep, 0}, {Wait::taskq, mp::kTaskQ, kQueue}};
    for (const auto& a : arms) {
        mp::reset_for_test();
        r = run_world(workers, false, a.how);
        const std::string tag = mp::kKindName[a.kind];
        // MPWaitTaskQ sleep-polls every 0.05 ms: its parks are short, so it shows in wait= and need not in join=.
        const bool polls = a.how == Wait::taskq;
        test::require(r.t.wait_n[a.kind] > 0 && r.t.wait_obj.count({a.kind, a.object}) == 1,
                      "sched: " + tag + " wait booked with its object");
        test::require(polls || (r.t.join_n[a.kind] > 0 && r.t.join_obj.count({a.kind, a.object}) == 1),
                      "sched: " + tag + " long park booked with its object");
        for (uint32_t k = 0; k < mp::kKinds; ++k)
            if (k != a.kind && k != mp::kNone)
                test::require(r.t.join_n[k] == 0 && r.t.wait_n[k] == 0, "sched: " + tag + " arm books no " + mp::kKindName[k]);
        test::require(polls || r.t.run_ns.count(kQ0) == 1, "sched: " + tag + " core 0's thread ran meanwhile");
    }

    mp::on_ref() = false;
    mp::reset_for_test();
    r = run_world(workers, true, Wait::rdv);
    test::require(r.t.forks == 0 && r.t.tasks[0] + r.t.tasks[1] + r.t.tasks[2] == 0 && r.t.both_ns == 0 &&
                      r.t.join_obj.empty() && r.t.wait_obj.empty() && r.t.run_ns.empty() && mp::state().blocks.empty() &&
                      mp::state().forks.empty(),
                  "sched: word off touches no counter");
    std::printf("mp_census_test sched %u ok\n", workers);
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    if (mode == "unit") test_unit();
    else test_sched(argc > 2 ? static_cast<uint32_t>(std::atoi(argv[2])) : 2);
    return 0;
}

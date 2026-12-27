// nxmpexit (2026-12-24): NWIIU_NX_EXIT_FAST (runtime/exit_fast.h), MP task ends without the big gate, on the parallel
// scheduler with the real coreinit MP handlers and synthetic guest code (task bodies return through the OSExitThread
// stub, as in the game).
//   exit_fast_test unit     word parsing, the xfast= field
//   exit_fast_test order    NWIIU_GUEST_CORES=2 (worker 0 = Cafe cores 0 + 2, worker 1 = core 1); every thread loops
//                           MPResetTaskQ / MPStartTaskQ / MPRunTasksFromTaskQ(q, 1) on its own queue. Each worker's
//                           event sequence (task order, results) is identical with the word off / on:
//                             alone   one thread on core 1: task ends go ungated (xfast > 0, = most task ends)
//                             both    + a thread on core 0 (other worker)
//                             higher  + H (priority 10, core 1) woken by every 4th core-1 task: H still preempts at the task
//                                     end (the enqueue bumps the core gen, the fast path refuses)
//                             nodirect  SYNC_DIRECT off: the word changes nothing (xfast = 0)
//                           negative control: higher with the gen check skipped (test hook) must differ.
//   exit_fast_test stress   NWIIU_GUEST_CORES=3, one shared queue of 3000 tasks drained by three threads with
//                           granularity 1, 3 machines: every task ran exactly once (its counter word = 1, state DONE,
//                           result = its data), queue DONE with done = count, run = 0; xfast > 0. TSan build: clean.
//   exit_fast_test stress_nolock  negative control: MP completions skip the queue lock (test hook). TSan must report.
//   exit_fast_test join     two worker threads drain a shared queue, then exit through OSExitThread for real (same
//                           stub address as the task return, no batch: gated); core 1 joins both: exit values,
//                           OSIsThreadTerminated, single collection, all tasks once; word off == on.
//   exit_fast_test save     a run boundary inside a task refuses the save (sync batch pending); a boundary between
//                           task runs saves; the restored machine (new Thread objects, no cached verdicts / batch
//                           pointers) goes on taking task ends ungated, counters stay consistent.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/exit_fast.h"
#include "runtime/machine.h"
#include "runtime/savestate.h"
#include "runtime/slice_inline.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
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
namespace si = nwii::runtime::sliceinline;
namespace xf = nwii::runtime::exitfast;

constexpr uint32_t kProg = 0x02000000;   // runner loops, 0x100 each
constexpr uint32_t kTask = 0x02000800;   // task body
constexpr uint32_t kHigh = 0x02000900;   // H = log, park, repeat
constexpr uint32_t kApi = 0x02100000;    // imports (unmapped stubs)
constexpr uint32_t kExit = kApi, kLog = kApi + 4, kPark = kApi + 8, kReset = kApi + 12, kStart = kApi + 16,
                   kRun = kApi + 20, kJoin = kApi + 24, kTerm = kApi + 28;
constexpr uint32_t kParkObject = 0x10003000;
constexpr uint32_t kStacks = 0x10010000;  // 0x60000
constexpr uint32_t kData = 0x10100000;    // queues, task arrays, tasks, counters (0x40000)
constexpr uint32_t kQBytes = 0x50, kTaskBytes = 0x2C;

void map_words(ExecutionImage& image, uint32_t address, std::vector<uint32_t> words) {
    words.resize((words.size() + 15) / 16 * 16, 0);
    std::vector<uint8_t> bytes;
    for (const uint32_t w : words)
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
    image.memory.map(address, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
}
constexpr uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return op << 26 | rt << 21 | ra << 16 | (static_cast<uint32_t>(d) & 0xFFFF);
}
constexpr uint32_t li(uint32_t rt, int32_t v) { return d_form(14, rt, 0, v); }
constexpr uint32_t addi(uint32_t rt, uint32_t ra, int32_t v) { return d_form(14, rt, ra, v); }
constexpr uint32_t lwz(uint32_t rt, uint32_t ra, int32_t d) { return d_form(32, rt, ra, d); }
constexpr uint32_t stw(uint32_t rs, uint32_t ra, int32_t d) { return d_form(36, rs, ra, d); }
constexpr uint32_t mr(uint32_t ra, uint32_t rs) { return 31u << 26 | rs << 21 | ra << 16 | rs << 11 | 444u << 1; }
constexpr uint32_t mflr(uint32_t rt) { return 0x7C0802A6u | rt << 21; }
constexpr uint32_t mtlr(uint32_t rs) { return 0x7C0803A6u | rs << 21; }
constexpr uint32_t mtctr(uint32_t rs) { return 0x7C0903A6u | rs << 21; }
constexpr uint32_t kBdnzSelf = 0x42000000u;
constexpr uint32_t kBlr = 0x4E800020u;
constexpr uint32_t kSelfLoop = 0x48000000u;
uint32_t bl(uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC) | 1; }
uint32_t b(uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC); }

void set_cores(uint32_t cores) {
    setenv("NWIIU_GUEST_CORES", std::to_string(cores).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
}

struct Result {
    std::array<std::vector<uint32_t>, 3> seq;  // per host worker: (core << 28) | value
    uint64_t fast{}, gated{}, direct{};
};

// Runner kinds.
enum class Kind { loop, drain, join_worker, joiner };

struct World {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    Result r;
    std::mutex log_m;
    bool high = false;
    uint32_t workers = 2;
    uint32_t next_data = kData;

    uint32_t alloc(uint32_t bytes) {
        const uint32_t a = next_data;
        next_data += (bytes + 15) & ~15u;
        return a;
    }
    // A queue of n READY tasks (Cemu layout, counters in slot 1); task i: func kTask, data = its counter word, size =
    // tag << 12 | i. State INIT (the runner starts it) or RUN.
    uint32_t make_queue(uint32_t n, uint32_t tag, bool running) {
        auto& m = image.memory;
        const uint32_t q = alloc(kQBytes), tasks = alloc(n * 4), objs = alloc(n * 0x30), counters = alloc(n * 4);
        for (uint32_t o = 0; o < kQBytes; o += 4) m.write32(q + o, 0, 0);
        m.write32(q + 0x00, q, 0);
        m.write32(q + 0x04, running ? 2u : 1u, 0);
        m.write32(q + 0x08, n, 0);
        m.write32(q + 0x0C, n, 0);
        m.write32(q + 0x2C + 4, n, 0);  // end[1]
        m.write32(q + 0x38, tasks, 0);
        m.write32(q + 0x3C, n, 0);
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t t = objs + i * 0x30;
            for (uint32_t o = 0; o < kTaskBytes; o += 4) m.write32(t + o, 0, 0);
            m.write32(t + 0x00, t, 0);
            m.write32(t + 0x04, q, 0);
            m.write32(t + 0x08, 2, 0);  // READY
            m.write32(t + 0x0C, kTask, 0);
            m.write32(t + 0x10, counters + i * 4, 0);
            m.write32(t + 0x14, tag << 12 | i, 0);
            m.write32(t + 0x1C, 3, 0);
            m.write32(counters + i * 4, 0, 0);
            m.write32(tasks + i * 4, t, 0);
        }
        return q;
    }
    uint32_t task_obj(uint32_t q, uint32_t i) { return image.memory.read32(image.memory.read32(q + 0x38, 0) + i * 4, 0); }

    void build_code() {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kStacks, 0x60000, {true, true, false});
        image.memory.map(kData, 0x40000, {true, true, false});
        image.memory.map(kParkObject, 0x100, {true, true, false});
        {   // task(data, size): Log(0x100000 | size); ++*data; work; return data
            std::vector<uint32_t> w;
            const auto at = [&] { return kTask + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(mflr(30));
            w.push_back(mr(28, 3));
            w.push_back(d_form(15, 3, 4, 0x10));  // addis r3, r4, 0x10
            w.push_back(bl(at(), kLog));
            w.push_back(lwz(5, 28, 0));
            w.push_back(addi(5, 5, 1));
            w.push_back(stw(5, 28, 0));
            w.push_back(li(27, 9));
            w.push_back(mtctr(27));
            w.push_back(kBdnzSelf);
            w.push_back(mr(3, 28));
            w.push_back(mtlr(30));
            w.push_back(kBlr);
            map_words(image, kTask, w);
        }
        {   // H: log, park, repeat
            std::vector<uint32_t> w;
            const auto at = [&] { return kHigh + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(mr(3, 29));
            w.push_back(bl(at(), kLog));
            w.push_back(bl(at(), kPark));
            w.push_back(b(at(), kHigh));
            map_words(image, kHigh, w);
        }
        // Runner programs (r29 = tag, r31 = queue, r24 = work between rounds, r25 = join target, r23 = join release flag).
        for (uint32_t k = 0; k < 4; ++k) {
            std::vector<uint32_t> w;
            const uint32_t base = kProg + k * 0x100;
            const auto at = [&] { return base + static_cast<uint32_t>(w.size()) * 4; };
            const Kind kind = static_cast<Kind>(k);
            if (kind == Kind::loop) {
                w.push_back(mr(3, 29));
                w.push_back(bl(at(), kLog));
                w.push_back(mr(3, 31));
                w.push_back(bl(at(), kReset));
                w.push_back(mr(3, 31));
                w.push_back(bl(at(), kStart));
                w.push_back(mr(3, 31));
                w.push_back(li(4, 1));
                w.push_back(bl(at(), kRun));
                w.push_back(addi(3, 3, 0x800));
                w.push_back(bl(at(), kLog));
                w.push_back(mr(27, 24));
                w.push_back(mtctr(27));
                w.push_back(kBdnzSelf);
                w.push_back(b(at(), base));
            } else if (kind == Kind::drain || kind == Kind::join_worker) {
                if (kind == Kind::join_worker) {
                    // Wait for the joiner's first OSIsThreadTerminated (flag word at r23): without it a starved core 1
                    // (loaded host) could see the worker already gone, which is a test-timing outcome, not a bug.
                    const uint32_t wait = at();
                    w.push_back(lwz(5, 23, 0));
                    w.push_back(0x2C050000u);  // cmpwi r5, 0
                    w.push_back(0x41820000u | ((wait - at()) & 0xFFFC));  // beq wait
                }
                w.push_back(mr(3, 31));
                w.push_back(li(4, 1));
                w.push_back(bl(at(), kRun));
                w.push_back(addi(3, 3, 0x800));
                w.push_back(bl(at(), kLog));
                if (kind == Kind::join_worker) {
                    w.push_back(addi(3, 29, 0x1000));
                    w.push_back(b(at(), kExit));  // OSExitThread(0x1000 + tag), a real exit at the stub address
                } else {
                    w.push_back(kSelfLoop);
                }
            } else {  // joiner: terminated(r25), join r25 -> [r31], terminated(r25), second join, exit value
                w.push_back(mr(3, 25));
                w.push_back(bl(at(), kTerm));
                w.push_back(addi(3, 3, 0xB00));
                w.push_back(bl(at(), kLog));
                w.push_back(li(5, 1));
                w.push_back(stw(5, 23, 0));  // release the worker (flag word at r23)
                w.push_back(mr(3, 25));
                w.push_back(mr(4, 31));
                w.push_back(bl(at(), kJoin));
                w.push_back(addi(3, 3, 0xA00));
                w.push_back(bl(at(), kLog));
                w.push_back(mr(3, 25));
                w.push_back(bl(at(), kTerm));
                w.push_back(addi(3, 3, 0xB00));
                w.push_back(bl(at(), kLog));
                w.push_back(mr(3, 25));
                w.push_back(addi(4, 31, 4));
                w.push_back(bl(at(), kJoin));
                w.push_back(addi(3, 3, 0xA00));
                w.push_back(bl(at(), kLog));
                w.push_back(lwz(3, 31, 0));
                w.push_back(bl(at(), kLog));
                w.push_back(kSelfLoop);
            }
            map_words(image, base, w);
        }
        image.imports.emplace(kExit, nwii::runtime::ImportTarget{"coreinit", "OSExitThread"});
        image.imports.emplace(kLog, nwii::runtime::ImportTarget{"test", "Log"});
        image.imports.emplace(kPark, nwii::runtime::ImportTarget{"test", "Park"});
        image.imports.emplace(kReset, nwii::runtime::ImportTarget{"coreinit", "MPResetTaskQ"});
        image.imports.emplace(kStart, nwii::runtime::ImportTarget{"coreinit", "MPStartTaskQ"});
        image.imports.emplace(kRun, nwii::runtime::ImportTarget{"coreinit", "MPRunTasksFromTaskQ"});
        image.imports.emplace(kJoin, nwii::runtime::ImportTarget{"coreinit", "OSJoinThread"});
        image.imports.emplace(kTerm, nwii::runtime::ImportTarget{"coreinit", "OSIsThreadTerminated"});
    }
    void make_machine() {
        machine = std::make_unique<Machine>(image);
        auto& m = *machine;
        test::require(m.host_thread_count() == workers, "host workers as configured");
        m.executor().register_hle(kLog, [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t core = machine->current_core_id();
            const uint32_t worker = workers == 3 ? core : core == 1 ? 1 : 0;
            {
                std::lock_guard g(log_m);  // under the gate anyway; keeps the test honest without it
                r.seq[worker].push_back(core << 28 | (cpu.gpr[3] & 0x0FFFFFFF));
            }
            // H (core 1, priority 10) is woken by every 4th core-1 task: it outranks the task's thread.
            if (high && core == 1 && (cpu.gpr[3] & 0x0FFFFFFF) >= 0x100000 && (cpu.gpr[3] & 3) == 0)
                machine->wake_waiters(kParkObject);
            return HleAction::return_to_lr;
        });
        m.executor().register_hle(kPark, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            machine->block_current(kParkObject);
            return HleAction::reschedule;
        });
    }
    void setup(uint32_t t, uint32_t core, Kind kind, uint32_t tag, uint32_t queue, uint32_t work) {
        auto& c = machine->context(t);
        c.pc = kProg + static_cast<uint32_t>(kind) * 0x100;
        c.gpr[1] = kStacks + 0x10000 * (core + 1) + (tag & 0x7) * 0x1000 - 0x100;
        c.gpr[29] = tag;
        c.gpr[31] = queue;
        c.gpr[24] = work;
        machine->set_thread_affinity(t, static_cast<uint8_t>(1u << core));
    }
    void run(uint64_t budget, uint64_t quantum) {
        auto& c = xf::counters();
        const uint64_t f0 = c.fast.load(), g0 = c.gated.load(), d0 = si::counters().direct.load();
        const auto stop = machine->run(budget, quantum);
        test::require(stop.category == StopCategory::instruction_budget || stop.category == StopCategory::deadlock,
                      "run ends on the budget (" + stop.reason + ")");
        r.fast += c.fast.load() - f0;
        r.gated += c.gated.load() - g0;
        r.direct += si::counters().direct.load() - d0;
    }
};

struct Words {
    int exit_fast = 1, direct = 1;
    bool ignore_gen = false, no_lock = false;
};
struct Scope {
    explicit Scope(const Words& w) {
        xf::word() = w.exit_fast;
        si::direct() = w.direct;
        si::level() = 0;
        xf::ignore_gen_for_test() = w.ignore_gen;
        xf::no_mp_lock_for_test() = w.no_lock;
    }
    ~Scope() {
        xf::ignore_gen_for_test() = false;
        xf::no_mp_lock_for_test() = false;
    }
};

bool same_prefix(const Result& a, const Result& b, size_t min_len, std::string* why) {
    for (int w = 0; w < 3; ++w) {
        const size_t n = std::min(a.seq[w].size(), b.seq[w].size());
        if (n < min_len && !(a.seq[w].empty() && b.seq[w].empty())) {
            *why = "worker " + std::to_string(w) + " too short: " + std::to_string(n);
            return false;
        }
        for (size_t i = 0; i < n; ++i)
            if (a.seq[w][i] != b.seq[w][i]) {
                char buf[128];
                std::snprintf(buf, sizeof buf, "worker %d differs at %zu: %08X vs %08X", w, i, a.seq[w][i],
                              b.seq[w][i]);
                *why = buf;
                return false;
            }
    }
    return true;
}
size_t task_ends(const Result& r) {
    size_t n = 0;
    for (const auto& s : r.seq)
        for (const uint32_t e : s) n += (e & 0x0FFFFFFF) >= 0x100000;
    return n;
}

void test_unit() {
    test::require(xf::word_from(nullptr) == 0 && xf::word_from("") == 0 && xf::word_from("0") == 0 &&
                      xf::word_from("1") == 1 && xf::word_from("5") == 1 && xf::word_from("-1") == 0,
                  "word");
    xf::counters().fast = 30;
    xf::counters().gated = 6;
    test::require(xf::take_line(3) == " xfast=10.0,gated:2.0", "xfast= field");
    test::require(xf::take_line(3) == " xfast=0.0,gated:0.0", "xfast= reset");
    std::printf("exit_fast_test unit ok\n");
}

// ---- order ----
constexpr size_t kMinEvents = 300;
Result run_order(const Words& words, bool c0, bool high) {
    Result r;
    for (uint64_t budget = 400'000; budget <= (400'000ull << 9); budget *= 2) {
        Scope scope(words);
        set_cores(2);
        World w;
        w.high = high;
        w.build_code();
        const uint32_t q1 = w.make_queue(5, 1, false), q0 = w.make_queue(4, 2, false);
        w.make_machine();
        auto& m = *w.machine;
        w.setup(m.main_thread_address(), 1, Kind::loop, 1, q1, 60);
        if (c0) {
            w.setup(abi::kDefaultThreadCore0, 0, Kind::loop, 2, q0, 90);
            m.resume_thread(abi::kDefaultThreadCore0);
        }
        if (high) {
            CPUContext ctx;
            ctx.pc = kHigh;
            ctx.gpr[1] = kStacks + 0x58000 - 0x100;
            ctx.gpr[29] = 5;
            const uint32_t t = m.add_thread(ctx, 10);
            m.set_thread_affinity(t, 2u);
        }
        w.run(budget, 1000);
        r = std::move(w.r);
        if ((!c0 || r.seq[0].size() >= kMinEvents) && r.seq[1].size() >= kMinEvents) break;
    }
    return r;
}

void test_order() {
    struct Case {
        const char* name;
        bool c0, high;
    } cases[] = {{"alone", false, false}, {"both", true, false}, {"higher", false, true}};
    for (const auto& k : cases) {
        const Result off = run_order({0, 1}, k.c0, k.high);
        const Result on = run_order({1, 1}, k.c0, k.high);
        std::string why;
        test::require(off.fast == 0, std::string(k.name) + ": word off takes no fast step");
        test::require(same_prefix(off, on, kMinEvents, &why), std::string(k.name) + ": " + why);
        const size_t ends = task_ends(on);
        test::require(on.fast > 0, std::string(k.name) + ": " + std::to_string(on.fast) + " fast for " +
                                       std::to_string(ends) + " task ends");
        if (!k.high)
            test::require(on.fast * 2 >= ends, std::string(k.name) + ": most task ends go ungated (" +
                                                   std::to_string(on.fast) + " of " + std::to_string(ends) + ")");
        std::printf("order %s: identical over %zu/%zu events, task ends %zu, xfast %llu, gated %llu, sdirect %llu\n",
                    k.name, on.seq[0].size(), on.seq[1].size(), ends, static_cast<unsigned long long>(on.fast),
                    static_cast<unsigned long long>(on.gated), static_cast<unsigned long long>(on.direct));
        if (k.high) {
            const Result bad = run_order({1, 1, true}, k.c0, k.high);
            test::require(!same_prefix(off, bad, kMinEvents, &why),
                          "negative control: the gen check skipped must change the order");
            std::printf("order negative control (gen ignored): %s\n", why.c_str());
        }
    }
    const Result noff = run_order({0, 0}, true, false), non = run_order({1, 0}, true, false);
    std::string why;
    test::require(same_prefix(noff, non, kMinEvents, &why), "nodirect: " + why);
    test::require(non.fast == 0, "nodirect: SYNC_DIRECT off -> the word takes no step");
    std::printf("order nodirect: identical, xfast 0\nexit_fast_test order ok\n");
}

// ---- stress ----
void check_queue(World& w, uint32_t q, uint32_t n, const char* what) {
    auto& m = w.image.memory;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t t = w.task_obj(q, i), data = m.read32(t + 0x10, 0);
        test::require(m.read32(data, 0) == 1, std::string(what) + ": task " + std::to_string(i) + " ran " +
                                                 std::to_string(m.read32(data, 0)) + " times");
        test::require(m.read32(t + 0x08, 0) == 8 && m.read32(t + 0x18, 0) == data && m.read32(t + 0x1C, 0) < 3,
                      std::string(what) + ": task DONE, result = data, core recorded");
    }
    test::require(m.read32(q + 0x04, 0) == 0x10 && m.read32(q + 0x18, 0) == n && m.read32(q + 0x10, 0) == 0 &&
                      m.read32(q + 0x0C, 0) == 0,
                  std::string(what) + ": queue DONE, done = count, run = 0, ready = 0");
}

void test_stress(bool nolock) {
    constexpr uint32_t kN = 3000;
    uint64_t fast = 0;
    // nxtsantri: the nolock control runs all 3 rounds too (it stops at the first report): one round raced unseen
    // now and then on a loaded box, where the scheduler's own locks ordered the completions.
    for (int round = 0; round < 3; ++round) {
        Scope scope({1, 1, false, nolock});
        set_cores(3);
        World w;
        w.workers = 3;
        w.build_code();
        const uint32_t q = w.make_queue(kN, 3, true);
        w.make_machine();
        auto& m = *w.machine;
        w.setup(m.main_thread_address(), 1, Kind::drain, 1, q, 0);
        w.setup(abi::kDefaultThreadCore0, 0, Kind::drain, 2, q, 0);
        w.setup(abi::kDefaultThreadCore2, 2, Kind::drain, 3, q, 0);
        m.resume_thread(abi::kDefaultThreadCore0);
        m.resume_thread(abi::kDefaultThreadCore2);
        for (int i = 0; i < 64 && w.image.memory.read32(q + 0x04, 0) != 0x10; ++i) w.run(400'000, 1000);
        size_t per[3] = {};
        for (int c = 0; c < 3; ++c)
            for (const uint32_t e : w.r.seq[c]) per[c] += (e & 0x0FFFFFFF) >= 0x100000;
        if (!nolock) check_queue(w, q, kN, "stress");
        fast += w.r.fast;
        std::printf("stress round %d: tasks per core %zu/%zu/%zu, xfast %llu, gated %llu\n", round, per[0], per[1],
                    per[2], static_cast<unsigned long long>(w.r.fast), static_cast<unsigned long long>(w.r.gated));
    }
    test::require(fast > 0, "stress: task ends went ungated");
    std::printf("exit_fast_test %s ok\n", nolock ? "stress_nolock" : "stress");
}

// ---- join ----
Result run_join(const Words& words, World& w, uint32_t& q, uint32_t& res, uint32_t& t0, uint32_t& t2) {
    Scope scope(words);
    set_cores(3);
    w.workers = 3;
    w.build_code();
    q = w.make_queue(400, 4, true);
    res = w.alloc(16);
    w.make_machine();
    auto& m = *w.machine;
    CPUContext c0{};
    t0 = m.add_thread(c0, 16);  // the one joinable extra thread (kSecondThread)
    t2 = abi::kDefaultThreadCore2;
    w.setup(t0, 0, Kind::join_worker, 2, q, 0);
    w.setup(t2, 2, Kind::drain, 3, q, 0);
    w.setup(m.main_thread_address(), 1, Kind::joiner, 1, res, 0);
    m.context(m.main_thread_address()).gpr[25] = t0;
    w.image.memory.write32(res + 8, 0, 0);  // the release flag
    m.context(m.main_thread_address()).gpr[23] = res + 8;
    m.context(t0).gpr[23] = res + 8;
    m.resume_thread(t2);
    for (int i = 0; i < 64 && w.r.seq[1].size() < 5; ++i) w.run(400'000, 1000);
    return w.r;
}

void test_join() {
    for (int on = 0; on < 2; ++on) {
        World w;
        uint32_t q = 0, res = 0, t0 = 0, t2 = 0;
        const Result r = run_join({on, 1}, w, q, res, t0, t2);
        check_queue(w, q, 400, "join");
        // core 1 (worker 1): not terminated while it drains, join ok, terminated, second join fails, exit value.
        std::vector<uint32_t> main_events;
        for (const uint32_t e : r.seq[1]) {
            const uint32_t v = e & 0x0FFFFFFF;
            if (v < 0x100000) main_events.push_back(v);
        }
        std::string seen;
        for (const uint32_t v : main_events) {
            char buf[16];
            std::snprintf(buf, sizeof buf, " %X", v);
            seen += buf;
        }
        test::require(main_events.size() >= 5 && main_events[0] == 0xB00 && main_events[1] == 0xA01 &&
                          main_events[2] == 0xB01 && main_events[3] == 0xA00 && main_events[4] == 0x1002,
                      std::string("join word ") + std::to_string(on) +
                          ": running worker not terminated, join succeeds once, terminated after, exit value (core-1 events:" + seen +
                          ")");
        test::require(!w.machine->has_thread(t0) && w.machine->has_thread(t2), "joined thread collected once");
        if (on) test::require(r.fast > 0, "join: task ends went ungated before the real exits");
        std::printf("join word %d: join ok, exit value 0x%X, xfast %llu\n", on, main_events[4],
                    static_cast<unsigned long long>(r.fast));
    }
    std::printf("exit_fast_test join ok\n");
}

// ---- save ----
void test_save() {
    Scope scope({1, 1});
    set_cores(2);
    World a;
    a.build_code();
    const uint32_t q = a.make_queue(5, 1, false);
    a.make_machine();
    a.setup(a.machine->main_thread_address(), 1, Kind::loop, 1, q, 400);
    bool refused = false, saved = false;
    std::vector<uint8_t> payload;
    for (int i = 0; i < 400 && !(refused && saved); ++i) {
        a.run(1500 + 37 * (i % 13), 1000);
        const auto why = a.machine->state_refusal();
        if (why) {
            test::require(why->find("synchronous guest callback") != std::string::npos, "refusal names the batch");
            refused = true;
        } else if (!saved) {
            payload = nwii::runtime::savestate::capture(*a.machine);
            saved = true;
        }
    }
    test::require(refused, "a run boundary inside a task refuses the save");
    test::require(saved, "a run boundary between task runs saves");
    World b;
    b.build_code();
    b.make_queue(5, 1, false);
    b.make_machine();
    nwii::runtime::savestate::restore(*b.machine, payload);
    b.r = {};
    for (int i = 0; i < 8; ++i) b.run(400'000, 1000);
    test::require(b.r.fast > 0, "restored machine takes task ends ungated again");
    // Every task ran the same number of times, give or take the round in flight.
    auto& mem = b.image.memory;
    uint32_t lo = ~0u, hi = 0;
    for (uint32_t i = 0; i < 5; ++i) {
        const uint32_t v = mem.read32(mem.read32(b.task_obj(q, i) + 0x10, 0), 0);
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    test::require(hi > 0 && hi - lo <= 1, "task counters consistent after load");
    std::printf("save: refused inside a task, saved between, restored runs %u..%u rounds, xfast %llu\n"
                "exit_fast_test save ok\n",
                lo, hi, static_cast<unsigned long long>(b.r.fast));
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    setenv("NWIIU_NX_MALLOC", "1", 1);
    if (mode == "unit") test_unit();
    else if (mode == "order") test_order();
    else if (mode == "stress") test_stress(false);
    else if (mode == "stress_nolock") test_stress(true);
    else if (mode == "join") test_join();
    else if (mode == "save") test_save();
    else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    return 0;
}

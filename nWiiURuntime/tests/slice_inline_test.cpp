// nxslice (2026-12-24): NWIIU_NX_SYNC_CB_INLINE / NWIIU_NX_RENDEZVOUS_SPIN (runtime/slice_inline.h) on the parallel
// scheduler (NWIIU_GUEST_CORES=2: worker 0 serves Cafe cores 0 + 2, worker 1 core 1), synthetic guest code.
//   slice_inline_test unit     word parsing, the inline= field
//   slice_inline_test order    guest threads that run synchronous callback batches (a "Sync" import that chains
//                              module-entry tasks like MPRunTasksFromTaskQ; tasks return through OSExitThread):
//                              the event sequence of each host worker (its Cafe cores, in order) is identical with
//                              the word off / 1 / 2 (common prefix; the run budget cuts at a host-timing point):
//                                alone    one thread per core: core 1 continues in place (inline count > 0)
//                                lower    + a lower-priority thread on core 1: still continues, never runs it
//                                peers    + an equal-priority thread on core 1: FIFO wins, no inline at all
//                                rotate   cores 0 + 2 on one worker: the rotation decides, same interleaving
//                              negative control: peers with the pick ignored (test hook) must differ.
//   slice_inline_test rdv      two threads on cores 0 / 1 meet at 400 rendezvous: all passes complete in order with
//                              spin off / 50 us / level 2; spin catches releases (spin ok > 0).
//   slice_inline_test stress   three workers: core 0 / 1 meet at 2000 rendezvous (spin) while core 2 runs sync
//                              batches, level 2 + spin, 3 rounds (TSan build: no report).
//   slice_inline_test direct   nxsyncdirect NWIIU_NX_SYNC_DIRECT=1 (alone with and without level 2; a higher-priority
//                              thread H on core 1 woken by every task; equal-priority peers; cores 0 + 2 rotating):
//                                alone / higher: each worker's event sequence identical to the word off, sync steps
//                                  go on with no round (sdirect count), H still preempts at the task end (fallback)
//                                peers / rotate: every thread's own event sequence identical (the interleaving at
//                                  task boundaries may change: that is the point), every thread still runs
//                              negative control: higher with the priority check skipped (test hook) must differ.
//   slice_inline_test stress_racy  negative control: the spin polls the thread state without the gate (test
//                              hook). Under a TSan build the race must be reported (ctest sanitizer control).
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/machine.h"
#include "runtime/slice_inline.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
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
namespace si = nwii::runtime::sliceinline;

constexpr uint32_t kProg = 0x02000000;   // sync loop
constexpr uint32_t kTask = 0x02000100;   // task body
constexpr uint32_t kRdv = 0x02000200;    // rendezvous loop
constexpr uint32_t kApi = 0x02100000;    // imports (unmapped stubs)
constexpr uint32_t kHigh = 0x02000300;   // nxsyncdirect: H = log, park, repeat
constexpr uint32_t kExit = kApi, kLog = kApi + 4, kSync = kApi + 8, kWait = kApi + 12, kPark = kApi + 16;
constexpr uint32_t kParkObject = 0x10003000;
constexpr uint32_t kStacks = 0x10010000, kRdvMem = 0x10002000;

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
constexpr uint32_t mr(uint32_t ra, uint32_t rs) { return 31u << 26 | rs << 21 | ra << 16 | rs << 11 | 444u << 1; }
constexpr uint32_t mflr(uint32_t rt) { return 0x7C0802A6u | rt << 21; }
constexpr uint32_t mtlr(uint32_t rs) { return 0x7C0803A6u | rs << 21; }
constexpr uint32_t mtctr(uint32_t rs) { return 0x7C0903A6u | rs << 21; }
constexpr uint32_t kBdnzSelf = 0x42000000u;
constexpr uint32_t kBlr = 0x4E800020u;
constexpr uint32_t kSelfLoop = 0x48000000u;
uint32_t bl(uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC) | 1; }
uint32_t b(uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC); }

uint32_t g_cores = 2;
void set_cores(uint32_t cores) {
    g_cores = cores;
    setenv("NWIIU_GUEST_CORES", std::to_string(cores).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
}

struct Result {
    std::array<std::vector<uint32_t>, 2> seq;  // per host worker: (core << 28) | value, in order
    uint64_t sync_inlined{}, cb_inlined{}, rdv_inlined{}, refused{}, spin_ok{}, spin_timeout{}, spin_skip{};
    uint64_t steps{};
    uint64_t direct{}, fallback{};  // nxsyncdirect
};

struct World {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    Result r;
    uint32_t tasks_per_sync = 3;
    bool high = false;  // nxsyncdirect: H (priority 10, core 1) parks; every core-1 task wakes it

    // one thread program per core; `extra` = (core, priority) of further sync threads on core 1
    void build(bool sync_c0, bool sync_c2, bool rdv, int peer_priority, uint32_t rdv_passes, uint32_t spin) {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        {
            std::vector<uint32_t> w;
            const auto at = [&] { return kProg + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(mr(3, 29));
            w.push_back(bl(at(), kLog));
            w.push_back(mr(3, 29));
            w.push_back(bl(at(), kSync));
            w.push_back(mr(27, 24));  // r24 = per-thread work between batches
            w.push_back(mtctr(27));
            w.push_back(kBdnzSelf);
            w.push_back(b(at(), kProg));
            map_words(image, kProg, w);
        }
        {
            std::vector<uint32_t> w;
            const auto at = [&] { return kTask + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(mflr(30));
            w.push_back(bl(at(), kLog));
            w.push_back(li(27, 7));
            w.push_back(mtctr(27));
            w.push_back(kBdnzSelf);
            w.push_back(mtlr(30));
            w.push_back(kBlr);
            map_words(image, kTask, w);
        }
        {
            std::vector<uint32_t> w;
            const auto at = [&] { return kRdv + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(mr(3, 28));          // 0
            w.push_back(li(4, 3));           // 1  cores 0 + 1
            w.push_back(bl(at(), kWait));    // 2
            w.push_back(mr(3, 26));          // 3
            w.push_back(bl(at(), kLog));     // 4
            w.push_back(addi(28, 28, 16));   // 5
            w.push_back(addi(26, 26, 1));    // 6
            w.push_back(mr(27, 24));         // 7  some work, different per thread
            w.push_back(mtctr(27));          // 8
            w.push_back(kBdnzSelf);          // 9
            w.push_back(0x7C1AC800u);        // 10 cmpw r26, r25
            w.push_back(0x41800000u | ((static_cast<uint32_t>(-44)) & 0xFFFC));  // 11 blt -> 0
            w.push_back(kSelfLoop);          // 12
            map_words(image, kRdv, w);
        }
        {
            std::vector<uint32_t> w;
            const auto at = [&] { return kHigh + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(mr(3, 29));
            w.push_back(bl(at(), kLog));
            w.push_back(bl(at(), kPark));
            w.push_back(b(at(), kHigh));
            map_words(image, kHigh, w);
        }
        image.memory.map(kStacks, 0x60000, {true, true, false});
        image.memory.map(kRdvMem, 0x4000 * 2, {true, true, false});
        image.imports.emplace(kExit, nwii::runtime::ImportTarget{"coreinit", "OSExitThread"});
        image.imports.emplace(kWait, nwii::runtime::ImportTarget{"coreinit", "OSWaitRendezvous"});
        image.imports.emplace(kLog, nwii::runtime::ImportTarget{"test", "Log"});
        image.imports.emplace(kSync, nwii::runtime::ImportTarget{"test", "Sync"});
        image.imports.emplace(kPark, nwii::runtime::ImportTarget{"test", "Park"});
        si::spin_us() = spin;
        machine = std::make_unique<Machine>(image);
        auto& m = *machine;
        test::require(m.host_thread_count() == g_cores, "host workers as configured");
        m.executor().register_hle(kLog, [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t core = machine->current_core_id();
            r.seq[core == 1 ? 1 : 0].push_back(core << 28 | (cpu.gpr[3] & 0x0FFFFFFF));
            // nxsyncdirect: a core-1 task (event >= 0x100) makes H ready; H outranks the task's thread.
            if (high && core == 1 && (cpu.gpr[3] & 0x0FFFFFFF) >= 0x100) machine->wake_waiters(kParkObject);
            return HleAction::return_to_lr;
        });
        m.executor().register_hle(kPark, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            machine->block_current(kParkObject);
            return HleAction::reschedule;
        });
        m.executor().register_hle(kSync, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            start_task(cpu, std::make_shared<Job>(Job{cpu.gpr[29], 0}));
            return machine->resume_or_reschedule();
        });
        const auto setup = [&](uint32_t t, uint32_t core, uint32_t pc, uint32_t tag, uint32_t work) {
            auto& c = m.context(t);
            c.pc = pc;
            c.gpr[1] = kStacks + 0x10000 * (core + 1) + (tag & 0xF) * 0x2000 - 0x100;
            c.gpr[29] = tag;
            c.gpr[24] = work;
            m.set_thread_affinity(t, static_cast<uint8_t>(1u << core));
        };
        const uint32_t main = m.main_thread_address();
        const uint32_t c0 = abi::kDefaultThreadCore0, c2 = abi::kDefaultThreadCore2;
        if (rdv) {
            setup(main, 1, kRdv, 1, 37);
            auto& c = m.context(main);
            c.gpr[28] = kRdvMem;
            c.gpr[26] = 0;
            c.gpr[25] = rdv_passes;
            setup(c0, 0, kRdv, 2, 91);
            auto& d = m.context(c0);
            d.gpr[28] = kRdvMem;
            d.gpr[26] = 0;
            d.gpr[25] = rdv_passes;
            m.resume_thread(c0);
            if (sync_c2) {
                setup(c2, 2, kProg, 3, 150);
                m.resume_thread(c2);
            }
        } else {
            setup(main, 1, kProg, 1, 120);
            if (sync_c0) {
                setup(c0, 0, kProg, 2, 200);
                m.resume_thread(c0);
            }
            if (sync_c2) {
                setup(c2, 2, kProg, 3, 260);
                m.resume_thread(c2);
            }
            if (peer_priority >= 0) {
                CPUContext ctx;
                ctx.pc = kProg;
                ctx.gpr[1] = kStacks + 0x50000 - 0x100;
                ctx.gpr[29] = 4;
                ctx.gpr[24] = 90;
                const uint32_t t = m.add_thread(ctx, peer_priority);
                m.set_thread_affinity(t, 2u);
            }
            if (high) {
                CPUContext ctx;
                ctx.pc = kHigh;
                ctx.gpr[1] = kStacks + 0x58000 - 0x100;
                ctx.gpr[29] = 5;
                const uint32_t t = m.add_thread(ctx, 10);
                m.set_thread_affinity(t, 2u);
            }
        }
    }
    struct Job {
        uint32_t tag, i;
    };
    void start_task(CPUContext& cpu, std::shared_ptr<Job> job) {
        ++r.steps;
        machine->call_module_entry(cpu, kTask, job->tag << 8 | job->i, 0, [this, job](CPUContext& caller, uint32_t) {
            if (++job->i < tasks_per_sync) start_task(caller, job);
        });
    }
    void run(uint64_t budget, uint64_t quantum) {
        auto& c = si::counters();
        const uint64_t s0 = c.inlined[si::kSync].load(), cb0 = c.inlined[si::kCallback].load(),
                       rd0 = c.inlined[si::kRendezvous].load(), rf0 = c.refused.load(), ok0 = c.spin_ok.load(),
                       to0 = c.spin_timeout.load(), sk0 = c.spin_skip.load(), di0 = c.direct.load(),
                       fb0 = c.direct_fallback.load();
        const auto stop = machine->run(budget, quantum);
        test::require(stop.category == StopCategory::instruction_budget, "run ends on the budget (" + stop.reason + ")");
        r.sync_inlined = c.inlined[si::kSync].load() - s0;
        r.cb_inlined = c.inlined[si::kCallback].load() - cb0;
        r.rdv_inlined = c.inlined[si::kRendezvous].load() - rd0;
        r.refused = c.refused.load() - rf0;
        r.spin_ok = c.spin_ok.load() - ok0;
        r.spin_timeout = c.spin_timeout.load() - to0;
        r.spin_skip = c.spin_skip.load() - sk0;
        r.direct = c.direct.load() - di0;
        r.fallback = c.direct_fallback.load() - fb0;
    }
};

// Same events in the same order on each worker, over the common prefix (the global budget is reached at a host-
// timing-dependent point of the other worker).
bool same_prefix(const Result& a, const Result& b, size_t min_len, std::string* why) {
    for (int w = 0; w < 2; ++w) {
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

constexpr size_t kMinEvents = 200;

// The instruction budget is global, so how it splits between the workers depends on host timing (under load one
// worker can get very little). Run again with twice the budget until every worker that has threads logged
// kMinEvents.
Result run_sync(int level, bool c0, bool c2, int peer, bool ignore_pick = false) {
    Result r;
    for (uint64_t budget = 400'000; budget <= (400'000ull << 10); budget *= 2) {
        si::level() = level;
        si::direct() = 0;  // nxsyncdirect would take these steps first (word in the env)
        si::ignore_pick_for_test() = ignore_pick;
        World w;
        w.build(c0, c2, false, peer, 0, 0);
        w.run(budget, 1000);
        si::level() = 0;
        si::ignore_pick_for_test() = false;
        r = std::move(w.r);
        if ((!(c0 || c2) || r.seq[0].size() >= kMinEvents) && r.seq[1].size() >= kMinEvents) break;
    }
    return r;
}

void test_unit() {
    test::require(si::level_from(nullptr) == 0 && si::level_from("") == 0 && si::level_from("0") == 0 &&
                      si::level_from("x") == 0 && si::level_from("1") == 1 && si::level_from("2") == 2 &&
                      si::level_from("9") == 2 && si::level_from("-1") == 0,
                  "level word");
    test::require(si::spin_from(nullptr) == 0 && si::spin_from("50") == 50 && si::spin_from("5000") == 200 &&
                      si::spin_from("-3") == 0,
                  "spin word, capped at 200 us");
    test::require(si::quantum_from(nullptr, 10000) == 10000 && si::quantum_from("", 10000) == 10000 &&
                      si::quantum_from("0", 10000) == 10000 && si::quantum_from("40000", 10000) == 40000 &&
                      si::quantum_from("100", 10000) == 2500 && si::quantum_from("9999999", 10000) == 200000,
                  "quantum word, clamped 2500..200000");
    si::counters().inlined[si::kSync] = 30;
    si::counters().refused = 3;
    si::counters().spin_ok = 6;
    const std::string line = si::take_line(3);
    test::require(line == " inline=sync:10.0,cb:0.0,rdv:0.0,refused:1.0,spin:2.0/0.0/0.0", "inline= field: " + line);
    test::require(si::take_line(3) == " inline=sync:0.0,cb:0.0,rdv:0.0,refused:0.0,spin:0.0/0.0/0.0", "reset");
    std::printf("unit: ok\n");
}

void test_order() {
    struct Case {
        const char* name;
        bool c0, c2;
        int peer;
        bool expect_inline;
    };
    const Case cases[] = {{"alone", true, false, -1, true},
                          {"lower", true, false, 20, true},
                          {"peers", false, false, 16, false},
                          {"rotate", true, true, -1, true}};
    for (const auto& k : cases) {
        const Result off = run_sync(0, k.c0, k.c2, k.peer);
        test::require(off.sync_inlined == 0 && off.refused == 0, std::string(k.name) + ": word off does nothing");
        for (const int level : {1, 2}) {
            const Result on = run_sync(level, k.c0, k.c2, k.peer);
            std::string why;
            test::require(same_prefix(off, on, kMinEvents, &why),
                          std::string(k.name) + " level " + std::to_string(level) + ": " + why);
            if (k.expect_inline) {
                // Compare against worker 1's steps only (its thread has no equal peer). on.steps spans both workers,
                // whose split of the global budget is host timing, and rotate's worker 0 never inlines: a ratio over
                // the total failed under load.
                size_t steps1 = 0;
                for (const uint32_t e : on.seq[1]) steps1 += (e & 0x0FFFFFFF) >= 0x100;  // task events
                test::require(steps1 > 0 && on.sync_inlined * 4 >= steps1,
                              std::string(k.name) + ": sync steps continue in place (" +
                                  std::to_string(on.sync_inlined) + " of " + std::to_string(steps1) + ")");
            } else {
                size_t peer_on = 0, peer_off = 0;
                for (const uint32_t e : on.seq[1]) peer_on += (e & 0xFFFF) == 4 || ((e >> 8) & 0xFF) == 4;
                for (const uint32_t e : off.seq[1]) peer_off += (e & 0xFFFF) == 4 || ((e >> 8) & 0xFF) == 4;
                std::printf("peers: peer events off %zu on %zu, inlined %llu refused %llu\n", peer_off, peer_on,
                            static_cast<unsigned long long>(on.sync_inlined),
                            static_cast<unsigned long long>(on.refused));
                test::require(on.sync_inlined == 0, std::string(k.name) + ": an equal-priority peer = no inline");
            }
            std::printf("order %s level %d: %zu/%zu events identical, inlined %llu of %llu steps, refused %llu\n",
                        k.name, level, std::min(off.seq[0].size(), on.seq[0].size()),
                        std::min(off.seq[1].size(), on.seq[1].size()),
                        static_cast<unsigned long long>(on.sync_inlined),
                        static_cast<unsigned long long>(on.steps), static_cast<unsigned long long>(on.refused));
        }
    }
    // Negative control: going on regardless of the pick starves the equal-priority peer at batch ends.
    const Result off = run_sync(0, false, false, 16);
    const Result bad = run_sync(1, false, false, 16, true);
    std::string why;
    test::require(!same_prefix(off, bad, kMinEvents, &why) && why.find("differs") != std::string::npos, "negative control: ignoring the pick changes the order (" + why + ")");
    std::printf("order negative control: %s\n", why.c_str());
}

// ---- nxsyncdirect ----
Result run_direct(int level, int direct, bool c0, bool c2, int peer, bool high, bool ignore_priority = false) {
    Result r;
    for (uint64_t budget = 400'000; budget <= (400'000ull << 10); budget *= 2) {
        si::level() = level;
        si::direct() = direct;
        si::direct_ignore_priority_for_test() = ignore_priority;
        World w;
        w.high = high;
        w.build(c0, c2, false, peer, 0, 0);
        w.run(budget, 1000);
        si::level() = 0;
        si::direct() = 0;
        si::direct_ignore_priority_for_test() = false;
        r = std::move(w.r);
        if ((!(c0 || c2) || r.seq[0].size() >= kMinEvents) && r.seq[1].size() >= kMinEvents) break;
    }
    return r;
}

// Events of one guest thread (tag: prog event = tag, task event = tag << 8 | i), in that thread's order.
std::vector<uint32_t> thread_events(const Result& r, uint32_t tag) {
    std::vector<uint32_t> out;
    for (const auto& seq : r.seq)
        for (const uint32_t e : seq) {
            const uint32_t v = e & 0x0FFFFFFF;
            if ((v < 0x100 ? v : v >> 8) == tag) out.push_back(v);
        }
    return out;
}

bool same_thread_prefix(const Result& a, const Result& b, uint32_t tag, size_t min_len, std::string* why) {
    const auto x = thread_events(a, tag), y = thread_events(b, tag);
    const size_t n = std::min(x.size(), y.size());
    if (n < min_len) {
        *why = "thread " + std::to_string(tag) + " too short: " + std::to_string(n);
        return false;
    }
    for (size_t i = 0; i < n; ++i)
        if (x[i] != y[i]) {
            *why = "thread " + std::to_string(tag) + " differs at " + std::to_string(i);
            return false;
        }
    return true;
}

size_t task_events(const Result& r, int worker) {
    size_t n = 0;
    for (const uint32_t e : r.seq[worker]) n += (e & 0x0FFFFFFF) >= 0x100;
    return n;
}

void test_direct() {
    test::require(si::direct_from(nullptr) == 0 && si::direct_from("") == 0 && si::direct_from("0") == 0 &&
                      si::direct_from("1") == 1 && si::direct_from("7") == 1 && si::direct_from("-1") == 0,
                  "direct word");
    si::counters().direct = 30;
    si::counters().direct_fallback = 6;
    test::require(si::take_direct_line(3) == " sdirect=10.0,fallback:2.0", "sdirect= field");
    test::require(si::take_direct_line(3) == " sdirect=0.0,fallback:0.0", "sdirect= reset");

    // alone (+ level 2, the rig's setting): same sequence per worker, sync steps with no round.
    const Result off = run_direct(0, 0, true, false, -1, false);
    test::require(off.direct == 0 && off.fallback == 0, "word off: no direct step");
    for (const int level : {0, 2}) {
        const Result on = run_direct(level, 1, true, false, -1, false);
        std::string why;
        test::require(same_prefix(off, on, kMinEvents, &why), "direct alone level " + std::to_string(level) + ": " + why);
        const size_t steps1 = task_events(on, 1);
        test::require(steps1 > 0 && on.direct >= steps1,
                      "direct alone: every task step goes on in place (" + std::to_string(on.direct) + " direct for " +
                          std::to_string(steps1) + " core-1 tasks)");
        test::require(on.sync_inlined == 0, "direct alone: no in-place round left");
        std::printf("direct alone level %d: %zu/%zu events identical, direct %llu, fallback %llu, inlined %llu\n",
                    level, std::min(off.seq[0].size(), on.seq[0].size()), std::min(off.seq[1].size(), on.seq[1].size()),
                    static_cast<unsigned long long>(on.direct), static_cast<unsigned long long>(on.fallback),
                    static_cast<unsigned long long>(on.sync_inlined));
    }

    // higher: H (priority 10) is made ready by every core-1 task and must run at that task's end, as today.
    const Result hoff = run_direct(0, 0, true, false, -1, true);
    const size_t h_events = thread_events(hoff, 5).size();
    test::require(h_events * 4 >= task_events(hoff, 1), "higher: H runs after the tasks (word off)");
    {
        const Result on = run_direct(0, 1, true, false, -1, true);
        std::string why;
        test::require(same_prefix(hoff, on, kMinEvents, &why), "direct higher: " + why);
        test::require(on.fallback > 0, "direct higher: ready higher-priority thread = today's path");
        std::printf("direct higher: identical, H events %zu, direct %llu, fallback %llu\n", thread_events(on, 5).size(),
                    static_cast<unsigned long long>(on.direct), static_cast<unsigned long long>(on.fallback));
        const Result bad = run_direct(0, 1, true, false, -1, true, true);
        test::require(!same_prefix(hoff, bad, kMinEvents, &why) && why.find("differs") != std::string::npos,
                      "negative control: ignoring the higher-priority thread changes the order (" + why + ")");
        std::printf("direct negative control: %s\n", why.c_str());
    }

    // peers / rotate: each thread's own events identical; nobody starves (the quantum still ends slices).
    struct Case {
        const char* name;
        bool c0, c2;
        int peer;
        std::vector<uint32_t> tags;
    };
    const Case cases[] = {{"peers", false, false, 16, {1, 4}}, {"rotate", true, true, -1, {1, 2, 3}}};
    for (const auto& k : cases) {
        const Result koff = run_direct(0, 0, k.c0, k.c2, k.peer, false);
        const Result kon = run_direct(2, 1, k.c0, k.c2, k.peer, false);
        for (const uint32_t tag : k.tags) {
            std::string why;
            test::require(same_thread_prefix(koff, kon, tag, 50, &why), std::string("direct ") + k.name + ": " + why);
        }
        test::require(kon.direct > 0, std::string("direct ") + k.name + ": steps go on in place");
        std::printf("direct %s: per-thread sequences identical, direct %llu, fallback %llu\n", k.name,
                    static_cast<unsigned long long>(kon.direct), static_cast<unsigned long long>(kon.fallback));
    }
}

Result run_rdv(int level, uint32_t spin, uint32_t passes, bool sync_c2, uint64_t budget) {
    si::level() = level;
    World w;
    w.build(false, sync_c2, true, -1, passes, spin);
    w.run(budget, 1000);
    si::level() = 0;
    si::spin_us() = 0;
    return w.r;
}

void check_rdv(const Result& r, uint32_t passes, const char* what) {
    std::vector<uint32_t> c0, c1;
    for (const uint32_t e : r.seq[0])
        if ((e >> 28) == 0) c0.push_back(e & 0x0FFFFFFF);
    for (const uint32_t e : r.seq[1]) c1.push_back(e & 0x0FFFFFFF);
    test::require(c0.size() == passes && c1.size() == passes,
                  std::string(what) + ": every pass completes on both cores (" + std::to_string(c0.size()) + "/" +
                      std::to_string(c1.size()) + ")");
    for (uint32_t i = 0; i < passes; ++i)
        test::require(c0[i] == i && c1[i] == i, std::string(what) + ": passes in order");
}

void test_rdv() {
    constexpr uint32_t kPasses = 400;
    const Result off = run_rdv(0, 0, kPasses, false, 3'000'000);
    check_rdv(off, kPasses, "rdv off");
    // Catching a release while spinning needs both host workers on CPUs at once; a loaded host can miss every pass
    // of one run, so try again. Every attempt must still complete in order.
    Result spin;
    for (int attempt = 0; attempt < 50 && spin.spin_ok == 0; ++attempt) {
        spin = run_rdv(0, 50, kPasses, false, 3'000'000);
        check_rdv(spin, kPasses, "rdv spin 50");
    }
    test::require(spin.spin_ok > 0, "rdv spin: releases caught while spinning (" + std::to_string(spin.spin_ok) +
                                        ", timeout " + std::to_string(spin.spin_timeout) + ")");
    const Result both = run_rdv(2, 50, kPasses, false, 3'000'000);
    check_rdv(both, kPasses, "rdv level 2 + spin");
    std::printf("rdv: off ok; spin ok=%llu timeout=%llu skip=%llu inlined=%llu; level 2 rdv inlined=%llu ok=%llu\n",
                static_cast<unsigned long long>(spin.spin_ok), static_cast<unsigned long long>(spin.spin_timeout),
                static_cast<unsigned long long>(spin.spin_skip), static_cast<unsigned long long>(spin.rdv_inlined),
                static_cast<unsigned long long>(both.rdv_inlined), static_cast<unsigned long long>(both.spin_ok));
}

void test_stress(bool racy) {
    si::spin_state_unlocked_for_test() = racy;
    constexpr uint32_t kPasses = 2000;
    for (int round = 0; round < (racy ? 1 : 3); ++round) {
        const Result r = run_rdv(2, 100, kPasses, true, 40'000'000);
        check_rdv(r, kPasses, "stress");
        std::printf("stress round %d: spin ok=%llu timeout=%llu, inlined sync=%llu rdv=%llu\n", round,
                    static_cast<unsigned long long>(r.spin_ok), static_cast<unsigned long long>(r.spin_timeout),
                    static_cast<unsigned long long>(r.sync_inlined), static_cast<unsigned long long>(r.rdv_inlined));
    }
    si::spin_state_unlocked_for_test() = false;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    // stress: three workers (one per Cafe core), so sync steps on core 2 continue in place while cores 0 / 1 meet.
    set_cores(mode.rfind("stress", 0) == 0 ? 3 : 2);
    if (mode == "unit") test_unit();
    else if (mode == "order") test_order();
    else if (mode == "rdv") test_rdv();
    else if (mode == "stress") test_stress(false);
    else if (mode == "direct") test_direct();
    else if (mode == "stress_racy") test_stress(true);
    else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    std::printf("slice_inline_test %s ok\n", mode.c_str());
}

// nxround2 (2026-12-24): NWIIU_NX_IDLE_SPIN / NWIIU_NX_WAKE_LEAN (runtime/idle_spin.h), the parallel scheduler's
// idle path: spin-then-park on a kick counter instead of a condition variable, and wake-all signals only to idle
// workers.
//   idle_spin_test unit    word parsing, buckets, wake_one / spin_for_kick handshake on one thread
//   idle_spin_test order   real scheduler, 2 workers: P (Cafe core 1, worker 1) and Q (core 0, worker 0) ping-pong
//                          through two guest semaphores, so each worker idles once per pass; plus a queued callback
//                          every 8th pass (the wake-all path). The global event sequence is identical with the words
//                          off / spin / spin + all / spin + lean / lean, the spinning arms take kicks (spin hits) and
//                          skip svcs. Negative control: a waker that ignores the spinning worker (fault 1) stalls.
//   idle_spin_test lost    idle park timeout raised to 10 s (a lost wake-up = a 10 s stall): ping-pong with spin
//                          1 us (always runs out, so every idle ends in the park handshake), 50 us and off; each arm
//                          must finish within 3 s with 0 idle timeouts. TSan.
//   idle_spin_test stress  3 workers, 30 threads, yield / sleep / block / wake / callbacks (round_fast's mix), every
//                          worker spinning, lean: progress, run boundaries keep working. TSan.
//   idle_spin_test save    save state at a run boundary in the middle of the ping-pong (spin + lean on), load into two
//                          fresh machines (words on / off): identical continuation.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/idle_spin.h"
#include "runtime/machine.h"
#include "runtime/savestate.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <chrono>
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
namespace is = nwii::runtime::idlespin;
namespace savestate = nwii::runtime::savestate;

constexpr uint32_t kProg = 0x02000000;
constexpr uint32_t kCbFn = 0x02000400;
constexpr uint32_t kApi = 0x02100000;
constexpr uint32_t kExit = kApi, kLog = kApi + 4, kOp = kApi + 8;
constexpr uint32_t kThreads = 0x10100000;
constexpr uint32_t kStacks = 0x10200000;
constexpr uint32_t kObj = 0x10003000;
constexpr uint32_t kMainPark = 0x10003F00;
constexpr uint32_t kCbMark = 0x80000000u;  // callback Log events (P / Q events never set bit 31)
constexpr uint32_t kSemA = kObj + 0x100, kSemB = kObj + 0x104;

void map_words(ExecutionImage& image, uint32_t address, std::vector<uint32_t> words) {
    words.resize((words.size() + 15) / 16 * 16, 0);
    std::vector<uint8_t> bytes;
    for (const uint32_t w : words)
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
    image.memory.map(address, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
}
constexpr uint32_t mr(uint32_t ra, uint32_t rs) { return 31u << 26 | rs << 21 | ra << 16 | rs << 11 | 444u << 1; }
constexpr uint32_t mflr(uint32_t rt) { return 0x7C0802A6u | rt << 21; }
constexpr uint32_t mtlr(uint32_t rs) { return 0x7C0803A6u | rs << 21; }
constexpr uint32_t mtctr(uint32_t rs) { return 0x7C0903A6u | rs << 21; }
constexpr uint32_t kBdnzSelf = 0x42000000u;
constexpr uint32_t kBlr = 0x4E800020u;
uint32_t bl(uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC) | 1; }
uint32_t b(uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC); }

void build_image(ExecutionImage& image) {
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(kThreads, 0x80000, {true, true, false});
    image.memory.map(kStacks, 0x40000, {true, true, false});
    image.memory.map(kObj, 0x1000, {true, true, false});
    {   // runner: Log(tag); work; Op(tag); repeat
        std::vector<uint32_t> w;
        const auto at = [&] { return kProg + static_cast<uint32_t>(w.size()) * 4; };
        w.push_back(mr(3, 29));
        w.push_back(bl(at(), kLog));
        w.push_back(mr(27, 24));
        w.push_back(mtctr(27));
        w.push_back(kBdnzSelf);
        w.push_back(mr(3, 29));
        w.push_back(bl(at(), kOp));
        w.push_back(b(at(), kProg));
        map_words(image, kProg, w);
    }
    {   // callback: Log(r3); return (to the OSExitThread stub)
        std::vector<uint32_t> w;
        const auto at = [&] { return kCbFn + static_cast<uint32_t>(w.size()) * 4; };
        w.push_back(mflr(30));
        w.push_back(bl(at(), kLog));
        w.push_back(mtlr(30));
        w.push_back(kBlr);
        map_words(image, kCbFn, w);
    }
    image.imports.emplace(kExit, nwii::runtime::ImportTarget{"coreinit", "OSExitThread"});
    image.imports.emplace(kLog, nwii::runtime::ImportTarget{"test", "Log"});
    image.imports.emplace(kOp, nwii::runtime::ImportTarget{"test", "Op"});
}

struct Words {
    uint32_t spin = 0;
    bool all = false, lean = false;
    uint32_t w0 = 0;  // NWIIU_NX_IDLE_SPIN_W0 (the workers that do not serve Cafe core 1)
};
void apply(const Words& w) {
    is::spin_us() = w.spin;
    is::spin_all() = w.all;
    is::wake_lean() = w.lean;
    is::w0() = {};
    is::w0_us() = w.w0;
}
void reset_words() {
    apply({});
    is::idle_wait_ms() = 2;
    is::fault_for_test() = 0;
}

struct Snap {
    uint64_t hit{}, miss{}, kick{}, timeout{}, sig{}, skip{}, wait{};
    static Snap now() {
        Snap s;
        auto& c = is::counters();
        for (auto& w : c.w) {
            s.hit += w.spin_hit.load();
            s.miss += w.spin_miss.load();
            s.kick += w.kick.load();
            s.timeout += w.timeout.load();
        }
        s.sig = c.sig.load();
        s.skip = c.skip.load();
        s.wait = c.wait.load();
        return s;
    }
    Snap operator-(const Snap& o) const {
        return {hit - o.hit, miss - o.miss, kick - o.kick, timeout - o.timeout, sig - o.sig, skip - o.skip,
                wait - o.wait};
    }
};

// ---- ping-pong: P on Cafe core 1 (worker 1), Q on core 0 (worker 0). Guest semaphores under the gate.
struct PingPong {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    std::mutex log_m;
    std::vector<uint32_t> all;  // global Log order (P / Q strictly alternate; callbacks interleave)
    std::array<uint32_t, 2> sem{};
    std::array<uint32_t, 2> pass{};
    uint32_t passes = 2000;
    uint32_t cb_n = 0;
    static constexpr uint32_t kP = kThreads + 0x800 * 4, kQ = kThreads + 0x800 * 5;

    void signal(uint32_t i) {
        const uint32_t obj = i == 0 ? kSemA : kSemB;
        const uint32_t waiter = i == 0 ? kQ : kP;
        if (machine->is_waiting_on(waiter, obj)) machine->wake_waiters(obj);
        else ++sem[i];
    }
    // true: the caller blocked (reschedule)
    bool wait(uint32_t i) {
        if (sem[i] > 0) {
            --sem[i];
            return false;
        }
        machine->block_current(i == 0 ? kSemA : kSemB);
        return true;
    }
    void make(uint32_t workers = 2) {
        setenv("NWIIU_GUEST_CORES", std::to_string(workers).c_str(), 1);
        unsetenv("NWIIU_HOST_THREADS");
        build_image(image);
        machine = std::make_unique<Machine>(image);
        auto& m = *machine;
        m.executor().register_hle(kLog, [this](CPUContext& cpu, GuestMemory&) {
            std::lock_guard g(log_m);
            all.push_back(cpu.gpr[3]);
            return HleAction::return_to_lr;
        });
        m.executor().register_hle(kOp, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            const bool is_p = (cpu.gpr[29] & 0xFF) == 1;
            const uint32_t me = is_p ? 0 : 1;
            const uint32_t n = pass[me]++;
            cpu.gpr[29] = (cpu.gpr[29] & 0xFFFFu) | ((n + 1) << 16);  // next Log tag carries the pass
            if (n + 1 >= passes) {  // last pass: hand over, then park forever
                signal(is_p ? 0 : 1);
                machine->block_current(kObj + 0x200 + me * 4);
                return HleAction::reschedule;
            }
            if (!is_p && n % 8 == 3) machine->queue_callback(kCbFn, kCbMark | (cb_n++ & 0xFFFF), true);
            // P signals A (Q's) and waits on B; Q signals B and waits on A.
            signal(is_p ? 0 : 1);
            return wait(is_p ? 1 : 0) ? HleAction::reschedule : HleAction::return_to_lr;
        });
        m.block_thread(m.main_thread_address(), kMainPark);
        const auto add = [&](uint32_t addr, uint32_t tag, uint8_t aff, uint32_t i) {
            CPUContext c{};
            c.pc = kProg;
            c.lr = kProg;
            c.gpr[1] = kStacks + 0x1000 * (i + 1) - 0x100;
            c.gpr[29] = tag;
            c.gpr[24] = 40;
            m.add_suspended_thread(addr, c, 16, aff);
        };
        add(kP, 1, 2, 0);
        add(kQ, 2, 1, 1);
        // Q waits for P's first signal: Q starts blocked on A, P runs first. Strict alternation P0 Q0 P1 Q1 ...
        m.resume_thread(kP);
        m.resume_thread(kQ);
        m.block_thread(kQ, kSemA);
    }
    // Between run() calls only (workers parked at the run boundary): no race with the handlers.
    bool done() const { return pass[0] >= passes && pass[1] >= passes; }
    std::string last_reason;
    StopCategory run(uint64_t budget) {
        const auto stop = machine->run(budget, 1000);
        last_reason = stop.reason;
        return stop.category;
    }
    void run_to_end(double max_s) {
        const auto t0 = std::chrono::steady_clock::now();
        while (!done()) {
            const StopCategory cat = run(200'000);
            // Both threads park forever after the last pass: the run may end as a scheduler deadlock then.
            if (cat != StopCategory::instruction_budget && done()) break;
            test::require(cat == StopCategory::instruction_budget, "ping-pong: run ends on the budget (" + last_reason + ", passes " +
                                                                    std::to_string(pass[0]) + "/" +
                                                                    std::to_string(pass[1]) + ")");
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            test::require(s < max_s, "ping-pong: finished within " + std::to_string(max_s) + " s (passes " +
                                         std::to_string(pass[0]) + "/" + std::to_string(pass[1]) + ")");
        }
    }
};

bool alternates(const std::vector<uint32_t>& all, uint32_t passes, std::string& why) {
    // P and Q Log events; callbacks (kCbMark) in between are counted separately.
    uint32_t expect_p = 0, expect_q = 0;
    bool p_turn = true;
    for (size_t i = 0; i < all.size(); ++i) {
        const uint32_t e = all[i];
        if ((e & kCbMark) != 0) continue;
        const uint32_t who = e & 0xFF, n = e >> 16;
        if (who == 1) {
            if (!p_turn || n != expect_p) { why = "P out of turn at event " + std::to_string(i); return false; }
            ++expect_p;
            p_turn = false;
        } else if (who == 2) {
            if (p_turn || n != expect_q) { why = "Q out of turn at event " + std::to_string(i); return false; }
            ++expect_q;
            p_turn = true;
        } else {
            why = "unknown event";
            return false;
        }
    }
    if (expect_p < passes || expect_q < passes) {
        why = "not all passes logged";
        return false;
    }
    return true;
}

void test_unit() {
    test::require(is::us_from(nullptr) == 0 && is::us_from("") == 0 && is::us_from("x") == 0, "unit: off");
    test::require(is::us_from("50") == 50 && is::us_from("9999") == 500, "unit: budget clamp");
    test::require(is::flag_from("1") && !is::flag_from("0") && !is::flag_from("11"), "unit: flags");
    test::require(is::bucket(1'000) == 0 && is::bucket(30'000) == 1 && is::bucket(60'000) == 2 &&
                      is::bucket(200'000) == 3 && is::bucket(999'000) == 4 && is::bucket(5'000'000) == 5,
                  "unit: buckets");
    is::spin_us() = 40;
    is::spin_all() = false;
    test::require(is::budget_us(true) == 40 && is::budget_us(false) == 0, "unit: main worker only");
    is::spin_all() = true;
    test::require(is::budget_us(false) == 40, "unit: all workers");
    reset_words();
    // nxmpcensus NWIIU_NX_IDLE_SPIN_W0: parsing, refusal beside the resolve helper, and who gets which budget.
    test::require(is::w0_from(nullptr, nullptr) == 0 && is::w0_from("200", nullptr) == 200 &&
                      is::w0_from("5000", "0") == 1000 && is::w0_from("x", nullptr) == 0,
                  "unit: w0 word");
    test::require(is::w0_from("200", "1") == 0 && is::w0_from("200", "profile") == 200,
                  "unit: w0 refused with NWIIU_NX_RESOLVE_AHEAD=1");
    // nxreview1225: =verify starts the same helper thread on core 2 (render_resolve.h parse_mode)
    test::require(is::w0_from("200", "verify") == 0 && is::w0_refused("verify") && !is::w0_refused("off"),
                  "unit: w0 refused with NWIIU_NX_RESOLVE_AHEAD=verify");
    is::w0_us() = 300;
    test::require(is::budget_us(false) == 300 && is::budget_us(true) == 0, "unit: w0 alone leaves the main worker");
    is::spin_us() = 40;
    test::require(is::budget_us(false) == 300 && is::budget_us(true) == 40, "unit: w0 beside IDLE_SPIN");
    is::spin_all() = true;
    test::require(is::budget_us(false) == 300, "unit: w0 overrides _ALL for the other workers");
    reset_words();
    test::require(is::budget_us(false) == 0, "unit: w0 off");
    // nxcore2free: host-core list. 200 = every non-main worker; 200@2 = only the worker pinned to host core 2.
    {
        const auto w = is::w0_parse("200@2", nullptr);
        test::require(w.us == 200 && w.cores == 4u, "unit: w0 200@2 parses");
        const auto w2 = is::w0_parse("150@1,2", nullptr);
        test::require(w2.us == 150 && w2.cores == 6u, "unit: w0 core list 1,2");
        test::require(is::w0_parse("200", nullptr).cores == is::kAllHostCores, "unit: no list = all cores");
        for (const char* bad : {"200@", "200@x", "200@2,", "200@9", "200@2;1", "200#2"})
            test::require(is::w0_parse(bad, nullptr).us == 0, std::string("unit: malformed list = off: ") + bad);
        test::require(is::w0_parse("200@2", "1").us == 0, "unit: list still refused with RESOLVE_AHEAD=1");
        is::w0() = is::w0_parse("200@2", nullptr);
        test::require(is::budget_us(false, 2) == 200, "unit: worker on host core 2 spins");
        test::require(is::budget_us(false, 1) == 0, "unit: worker sharing render's core 1 never spins");
        test::require(is::budget_us(false, -1) == 0, "unit: unpinned worker does not spin with a list");
        test::require(is::budget_us(true, 2) == 0, "unit: main worker untouched by the list");
        is::w0() = is::w0_parse("200", nullptr);
        test::require(is::budget_us(false, 1) == 200 && is::budget_us(false, -1) == 200,
                      "unit: no list = today (any host core, unpinned too)");
        reset_words();
    }
    is::Shared s;
    test::require(is::wake_one(s, 1, false), "unit: a parked worker needs the signal");
    s.spinning[1] = true;
    const uint32_t k0 = s.kick[1].load();
    test::require(!is::wake_one(s, 1, false), "unit: a spinning worker is kicked, no signal");
    test::require(is::spin_for_kick(s, 1, k0, 1'000'000), "unit: the spinner sees the kick");
    test::require(!is::spin_for_kick(s, 1, s.kick[1].load(), 20'000), "unit: no kick -> budget runs out");
    // nxtsantri: a census line (take_line, every 2 s wall) must not reset the counters under a before/after reader
    // (the order arms broke whenever one fired inside an arm: unsigned deltas wrapped); it reports its own window.
    {
        auto& c = is::counters();
        const uint64_t sig0 = c.sig.load(), hit0 = c.w[0].spin_hit.load();
        c.sig.fetch_add(7);
        c.w[0].spin_hit.fetch_add(3);
        (void)is::take_line(1, 1);
        test::require(c.sig.load() == sig0 + 7 && c.w[0].spin_hit.load() == hit0 + 3,
                      "unit: take_line leaves the counters monotonic");
        c.sig.fetch_add(5);
        const std::string line = is::take_line(1, 1);
        test::require(line.find("svc=sig:5.0,") != std::string::npos, "unit: take_line reports its window (" + line + ")");
        test::require(line.find("spin_hit:0.0,") != std::string::npos, "unit: an unchanged counter reports 0 (" + line + ")");
    }
    std::printf("idle_spin_test unit ok\n");
}

struct PPResult {
    std::vector<uint32_t> all, pq;  // pq = the P / Q events alone
    Snap d;
    double s{};
    uint32_t callbacks{};
};
PPResult run_pp(const Words& w, uint32_t passes, double max_s) {
    apply(w);
    const Snap s0 = Snap::now();
    PingPong pp;
    pp.passes = passes;
    pp.make();
    const auto t0 = std::chrono::steady_clock::now();
    pp.run_to_end(max_s);
    PPResult r;
    r.s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    r.d = Snap::now() - s0;
    {
        std::lock_guard g(pp.log_m);
        r.all = pp.all;
    }
    for (const uint32_t e : r.all) {
        if ((e & kCbMark) != 0) ++r.callbacks;
        else r.pq.push_back(e);
    }
    reset_words();
    return r;
}

void print_arm(const char* name, const PPResult& r) {
    std::printf("  %-12s %6zu events %4u cb %.3f s  spin hit %llu miss %llu kick %llu  svc sig %llu skip %llu wait %llu "
                "timeout %llu\n",
                name, r.all.size(), r.callbacks, r.s, static_cast<unsigned long long>(r.d.hit),
                static_cast<unsigned long long>(r.d.miss), static_cast<unsigned long long>(r.d.kick),
                static_cast<unsigned long long>(r.d.sig), static_cast<unsigned long long>(r.d.skip),
                static_cast<unsigned long long>(r.d.wait), static_cast<unsigned long long>(r.d.timeout));
}

void test_order() {
    constexpr uint32_t kPasses = 3000;
    const PPResult off = run_pp({}, kPasses, 60);
    std::string why;
    test::require(alternates(off.all, kPasses, why), "order: word off alternates (" + why + ")");
    test::require(off.callbacks > 300, "order: callbacks ran (" + std::to_string(off.callbacks) + ")");
    const PPResult spin = run_pp({200, false, false}, kPasses, 60);
    const PPResult all = run_pp({200, true, false}, kPasses, 60);
    const PPResult lean = run_pp({0, false, true}, kPasses, 60);
    const PPResult both = run_pp({200, true, true}, kPasses, 60);
    std::printf("order (%u passes):\n", kPasses);
    print_arm("off", off);
    print_arm("spin200", spin);
    print_arm("spin200+all", all);
    print_arm("lean", lean);
    print_arm("all+lean", both);
    const PPResult w0 = run_pp({0, false, false, 200}, kPasses, 60);
    const PPResult w0both = run_pp({200, false, true, 200}, kPasses, 60);
    print_arm("w0:200", w0);
    print_arm("main+w0+lean", w0both);
    // P / Q events are strictly serialised by the ping-pong, so their order is the scheduler's order. Where a
    // queued callback borrows a context depends on host timing in every arm (word off included), so callbacks are
    // compared by count.
    for (const PPResult* r : {&spin, &all, &lean, &both, &w0, &w0both}) {
        test::require(r->pq == off.pq, "order: the P / Q event sequence is identical to word off");
        test::require(r->callbacks == off.callbacks, "order: every callback ran");
        test::require(alternates(r->all, kPasses, why), "order: alternation (" + why + ")");
    }
    test::require(spin.d.hit > kPasses / 4, "order: the main worker's idles end by a kick (" +
                                                std::to_string(spin.d.hit) + " spin hits)");
    test::require(all.d.hit > spin.d.hit, "order: with _ALL both workers spin");
    test::require(spin.d.sig < off.d.sig && all.d.sig < spin.d.sig, "order: fewer condition-variable signals");
    // NWIIU_NX_WAKE_PRECISE signals idle workers only in every arm, so lean has nothing left to drop there.
    test::require(nwii::runtime::hostnotify::precise() != 0 || lean.d.sig < off.d.sig,
                  "order: lean sends fewer signals than wake-all");
    test::require(all.d.skip > 0 && all.d.wait < off.d.wait, "order: spinning saves parks");
    test::require(w0.d.hit > kPasses / 4 && w0.d.wait < off.d.wait,
                  "order: the non-main worker's idles end by a kick (" + std::to_string(w0.d.hit) + " spin hits)");
    // Negative control for w0 alone: ignoring the spinner stalls (only worker 0 spins here).
    {
        is::fault_for_test() = 1;
        is::idle_wait_ms() = 200;
        apply({0, false, false, 200});
        PingPong pp;
        pp.passes = 50;
        pp.make();
        const auto t0 = std::chrono::steady_clock::now();
        while (!pp.done()) {
            if (pp.run(200'000) != StopCategory::instruction_budget) break;
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(20)) break;
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        reset_words();
        test::require(s > 2.0, "negative control: ignoring the w0 spinner must stall (" + std::to_string(s) + " s)");
    }
    // Negative control: a waker that sees the spinner but neither kicks nor signals loses the wake-up; with a long
    // park timeout the ping-pong stalls (each lost wake costs the spin budget + the 2 ms timeout normally, so make the
    // timeout long and expect the time bound to fail).
    {
        is::fault_for_test() = 1;
        is::idle_wait_ms() = 200;
        apply({200, true, false});
        PingPong pp;
        pp.passes = 50;
        pp.make();
        const auto t0 = std::chrono::steady_clock::now();
        while (!pp.done()) {
            if (pp.run(200'000) != StopCategory::instruction_budget) break;
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(20)) break;
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const Snap d = Snap::now();
        (void)d;
        reset_words();
        test::require(s > 2.0, "negative control: ignoring the spinner must stall the ping-pong (" +
                                   std::to_string(s) + " s)");
        std::printf("order negative control (waker ignores the spinner): 50 passes took %.1f s\n", s);
    }
    std::printf("idle_spin_test order ok\n");
}

void test_lost() {
    constexpr uint32_t kPasses = 1500;
    for (const Words w : {Words{1, true, true}, Words{50, true, false}, Words{50, false, true}, Words{0, false, false, 50}, Words{}}) {
        is::idle_wait_ms() = 10'000;
        const PPResult r = run_pp(w, kPasses, 3.0);
        std::string why;
        test::require(alternates(r.all, kPasses, why), "lost: alternation (" + why + ")");
        test::require(r.d.timeout == 0, "lost: no idle park ended by its timeout (" + std::to_string(r.d.timeout) + ")");
        if (w.spin == 1) test::require(r.d.miss > kPasses / 2, "lost: spin 1 us runs out, so the park path is used");
        char name[32];
        std::snprintf(name, sizeof name, "spin%u%s%s", w.spin, w.all ? "+all" : "", w.lean ? "+lean" : "");
        print_arm(name, r);
    }
    reset_words();
    std::printf("idle_spin_test lost ok\n");
}

// round_fast's random world on 3 workers.
void test_stress() {
    for (int round = 0; round < 3; ++round) {
        apply({round == 0 ? 1u : 80u, true, round != 1});
        setenv("NWIIU_GUEST_CORES", "3", 1);
        unsetenv("NWIIU_HOST_THREADS");
        ExecutionImage image;
        build_image(image);
        Machine m(image);
        std::array<uint32_t, 64> iter{};
        std::atomic<uint64_t> events{0};
        uint32_t cb_n = 0;
        m.executor().register_hle(kLog, [&](CPUContext&, GuestMemory&) {
            events.fetch_add(1, std::memory_order_relaxed);
            return HleAction::return_to_lr;
        });
        m.executor().register_hle(kOp, [&](CPUContext& cpu, GuestMemory&) {
            const uint32_t tag = cpu.gpr[3] & 63;
            uint32_t h = (tag * 0x9E3779B1u) ^ (iter[tag]++ * 0x85EBCA77u);
            h ^= h >> 13;
            h *= 0x2C1B3C6Du;
            h ^= h >> 15;
            cpu.pc = cpu.lr;
            const uint32_t k = h % 100;
            if (k < 30) return HleAction::reschedule;
            if (k < 45) {
                m.sleep_current(200 + (h >> 8) % 4000);
                return HleAction::reschedule;
            }
            if (k < 60) {
                m.block_current(kObj + 4 * (tag % 3));
                return HleAction::reschedule;
            }
            if (k < 85) {
                m.wake_waiters(kObj + 4 * ((h >> 8) % 3));
                return HleAction::return_to_lr;
            }
            if (k < 90) {
                m.queue_callback(kCbFn, 0x00C00000u | (cb_n++ & 0xFFFF), true);
                return HleAction::return_to_lr;
            }
            return HleAction::return_to_lr;
        });
        m.block_thread(m.main_thread_address(), kMainPark);
        for (uint32_t i = 0; i < 30; ++i) {
            CPUContext c{};
            c.pc = kProg;
            c.lr = kProg;
            c.gpr[1] = kStacks + 0x1000 * (i + 1) - 0x100;
            c.gpr[29] = (i + 1) | 0x10000u;
            c.gpr[24] = 3 + (i * 7) % 20;
            const uint32_t addr = kThreads + 0x800 * (i + 4);
            m.add_suspended_thread(addr, c, 10 + static_cast<int32_t>(i % 11), static_cast<uint8_t>(1u << (i % 3)));
            m.resume_thread(addr);
        }
        const Snap s0 = Snap::now();
        for (int i = 0; i < 12; ++i)
            test::require(m.run(400'000, 1000).category == StopCategory::instruction_budget, "stress: budget");
        const Snap d = Snap::now() - s0;
        test::require(events.load() > 5000, "stress: progress");
        std::printf("stress round %d: %llu events on 3 workers, spin hit %llu miss %llu, sig %llu skip %llu\n", round,
                    static_cast<unsigned long long>(events.load()), static_cast<unsigned long long>(d.hit),
                    static_cast<unsigned long long>(d.miss), static_cast<unsigned long long>(d.sig),
                    static_cast<unsigned long long>(d.skip));
    }
    reset_words();
    std::printf("idle_spin_test stress ok\n");
}

void test_save() {
    savestate::set_build_id_for_tests("uuid-idlespin-test");
    constexpr uint32_t kPasses = 1200;
    apply({200, true, true});
    PingPong a;
    a.passes = kPasses;
    a.make();
    std::vector<uint8_t> payload;
    uint32_t saved_p = 0;
    for (int chunk = 0; chunk < 2000 && payload.empty(); ++chunk) {
        test::require(a.run(3001 + 37ull * chunk) == StopCategory::instruction_budget, "save: chunk budget (" +
                                                                                    a.last_reason + ")");
        if (a.pass[0] > 200 && a.pass[0] < kPasses - 200) {
            const auto refusal = a.machine->state_refusal();
            if (refusal) continue;
            payload = savestate::capture(*a.machine);
            saved_p = a.pass[0];
        }
    }
    test::require(!payload.empty(), "save: a savable run boundary in the ping-pong");
    const auto sem = a.sem;
    const auto pass = a.pass;
    const uint32_t cb = a.cb_n;
    reset_words();
    const auto continue_from = [&](const Words& w) {
        apply(w);
        auto x = std::make_unique<PingPong>();
        x->passes = kPasses;
        x->make();
        savestate::restore(*x->machine, payload);
        x->sem = sem;  // host-side test state of the guest semaphores
        x->pass = pass;
        x->cb_n = cb;
        x->run_to_end(30);
        reset_words();
        return x;
    };
    const auto b = continue_from({200, true, true});
    const auto c = continue_from({});
    std::vector<uint32_t> pb, pc;
    for (const uint32_t e : b->all)
        if ((e & kCbMark) == 0) pb.push_back(e);
    for (const uint32_t e : c->all)
        if ((e & kCbMark) == 0) pc.push_back(e);
    test::require(!pb.empty() && pb == pc, "save: identical P / Q continuation with the words on / off");
    // The continuation still alternates from the saved pass on.
    uint32_t last_p = 0;
    bool any = false;
    for (const uint32_t e : b->all)
        if ((e & kCbMark) == 0 && (e & 0xFF) == 1) {
            const uint32_t n = e >> 16;
            if (any) test::require(n == last_p + 1, "save: P passes in order after the load");
            last_p = n;
            any = true;
        }
    test::require(any && last_p + 1 == kPasses, "save: every pass completes after the load");
    std::printf("save: saved at P pass %u, %zu events identical after the load (words on / off)\n", saved_p,
                b->all.size());
    std::printf("idle_spin_test save ok\n");
}
}  // namespace

// nxb3probe: the steal predicate over synthetic ready tables with a known answer, and the interval accounting.
void test_steal() {
    namespace idlespin = nwii::runtime::idlespin;
    struct T {
        uint32_t affinity;
        bool ready;
    };
    const auto ask = [](std::vector<T> table, uint32_t own, uint32_t running, bool callback, bool due) {
        return idlespin::stealable(own, running, callback, due, [&](uint32_t core) {
            for (const auto& t : table)
                if (t.ready && (t.affinity & (1u << core)) != 0) return true;
            return false;
        });
    };
    // Worker 1 (own = core 1), a ready core-0 thread, nothing running there.
    test::require(ask({{1u, true}}, 2u, 0u, false, false), "steal: ready core-0 thread");
    test::require(ask({{4u, true}}, 2u, 1u, false, false), "steal: ready core-2 thread while core 0 runs");
    test::require(!ask({{1u, false}}, 2u, 0u, false, false), "steal: nothing ready");
    test::require(!ask({{1u, true}}, 2u, 1u, false, false), "steal: rule 1, core 0 already running");
    test::require(!ask({{1u, true}, {4u, true}}, 2u, 5u, false, false), "steal: rule 1, both cores running");
    test::require(!ask({{1u, true}, {2u, true}}, 2u, 0u, false, false), "steal: rule 2, own thread ready");
    test::require(!ask({{3u, true}}, 2u, 0u, false, false), "steal: rule 2, affinity includes an own core");
    test::require(!ask({{1u, true}}, 2u, 0u, true, false), "steal: rule 2, callback queued");
    test::require(!ask({{1u, true}}, 2u, 0u, false, true), "steal: rule 2, own sleeper due");
    // Worker 0 (own = cores 0 and 2) may take core 1 only when nobody runs it.
    test::require(ask({{2u, true}}, 5u, 0u, false, false), "steal: worker 0 takes core 1");
    test::require(!ask({{2u, true}}, 5u, 2u, false, false), "steal: worker 0, core 1 running");

    std::atomic<uint64_t> total{};
    uint64_t since = 0;
    idlespin::steal_note(since, false, 100, total);
    idlespin::steal_note(since, true, 200, total);
    idlespin::steal_note(since, true, 250, total);  // stays open from 200
    idlespin::steal_note(since, false, 500, total);
    idlespin::steal_note(since, false, 900, total);
    test::require(total.load() == 300 && since == 0, "steal: interval accounting");
    auto& w = idlespin::counters().w[1];
    w.steal_ok = 6;
    w.steal_ns = 12'000'000;
    const std::string line = idlespin::take_line(2, 2);
    test::require(line.find(",steal_ok:3.0,steal_us:6000.0") != std::string::npos, "steal: census line, per frame");
    std::printf("idle_spin_test steal ok\n");
}

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    setenv("NWIIU_NX_MALLOC", "1", 1);
    setenv("NWIIU_NX_LOCK_CENSUS", "1", 1);  // the idle= / svc= counters count only with the census
    if (mode == "unit") test_unit();
    else if (mode == "order") test_order();
    else if (mode == "lost") test_lost();
    else if (mode == "stress") test_stress();
    else if (mode == "save") test_save();
    else if (mode == "steal") test_steal();
    else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    return 0;
}

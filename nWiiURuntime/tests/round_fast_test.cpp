// nxround (2026-12-24): NWIIU_NX_ROUND_FAST (runtime/round_fast.h), a cheaper parallel-scheduler round: ready hint
// instead of the threads_ scan, sleeper floor, hint-based sync_direct test. Pick order must be identical.
//   round_fast_test unit     word parsing, the roundfast= field
//   round_fast_test diff     lockstep differential: machine A (word 0, the old scan) and machine B (word 1, the hint)
//                            get the same long random sequence of thread operations (create / resume / suspend /
//                            block / wake / sleep / priority / affinity / pin / dispatch / requeue / exit / retire and
//                            re-create at the same address / queued callbacks / active callback / starve guard / clock
//                            / forced enqueue-sequence ties); after every step the whole thread table, every core's
//                            dry pick (thread, borrow, starve) and the sync_direct test must be equal, and inside B the
//                            old and the new pick must agree. 40 seeds x 4000 steps. Every 500 steps B is saved and
//                            restored into a fresh machine (hint rebuilt, floor reset) and the run goes on with it.
//                            Negative controls (fault hooks): wrong tie-break, no hint insert at enqueue, floor not
//                            lowered at a sleep: each must be caught.
//   round_fast_test order    the real parallel scheduler (NWIIU_GUEST_CORES=2): 24 guest threads on Cafe cores 0 + 2
//                            (worker 0), priorities 10..20, yield / sleep / park / wake / priority changes / queued
//                            external callbacks, NWIIU_STARVE_GUARD_MS=1; the worker-0 event sequence is identical with
//                            the word off / 1 / verify, verify counts 0 mismatches, the word takes fast picks and
//                            sleeper skips. Negative control: verify counts a hint that misses enqueued threads.
//   round_fast_test stress   NWIIU_GUEST_CORES=3, the same mix spread over 3 cores, word verify: 0 mismatches. TSan.
//   round_fast_test bench    ns per scheduler round (order world, no logging) word off vs on, and the pick / sleeper
//                            pass alone on a 21-thread table with 2 ready (the census shape).
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/machine.h"
#include "runtime/round_fast.h"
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
#include <random>
#include <string>
#include <vector>

namespace nwii::runtime {
// Friend of Machine (machine.h): drives the scheduler's private state for the differential test.
struct RoundFastTestAccess {
    using T = Machine::Thread;
    using S = Machine::ThreadState;
    static std::deque<T>& threads(Machine& m) { return m.threads_; }
    static T* pick(Machine& m, uint32_t core, bool fast, bool& borrow, bool& starved) {
        borrow = starved = false;
        return fast ? m.pick_impl<true>(core, nullptr, true, borrow, starved)
                    : m.pick_impl<false>(core, nullptr, true, borrow, starved);
    }
    static T* pick_word(Machine& m, uint32_t core, bool& borrow, bool& starved) {
        borrow = starved = false;
        return m.pick_for_core(core, nullptr, true, &borrow, &starved);
    }
    static bool higher(Machine& m, uint32_t core, int32_t prio, bool fast) {
        return m.higher_ready_may_take(core, prio, fast);
    }
    static void sleepers(Machine& m) { m.wake_elapsed_sleepers(); }
    static void enqueue(Machine& m, T& t) { m.enqueue(t); }
    static void finish(Machine& m, T& t) { m.finish_thread(t); }
    static void sleep_until(Machine& m, T& t, uint64_t tick) {
        Machine::current_ = &t;
        m.sleep_current_until(tick);
        Machine::current_ = nullptr;
    }
    static void sleep_on(Machine& m, T& t, uint32_t object, uint64_t delta) {
        Machine::current_ = &t;
        m.sleep_current_on(object, delta);
        Machine::current_ = nullptr;
    }
    static auto& pinned(Machine& m) { return m.pinned_threads_; }
    static auto& pending(Machine& m) { return m.pending_callbacks_; }
    static void push_pending(Machine& m, uint32_t owner) {
        Machine::PendingCallback cb{};
        cb.function = 0x02000400;
        cb.owner_thread = owner;
        m.pending_callbacks_.push_back(cb);
    }
    static void set_active_callback(Machine& m, uint32_t thread) {
        if (thread == 0) {
            m.callback_saved_context_.reset();
            m.callback_thread_address_ = 0;
        } else {
            m.callback_saved_context_ = CPUContext{};
            m.callback_thread_address_ = thread;
        }
    }
    static uint64_t& starve_ticks(Machine& m) { return m.starve_guard_ticks_; }
    static uint64_t grants(Machine& m) { return m.starve_guard_grants_; }
    static size_t hint_size(Machine& m) { return m.ready_hint_.size(); }
    static uint64_t floor(Machine& m) { return m.sleep_floor_; }
};
}  // namespace nwii::runtime

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::Machine;
using nwii::runtime::RoundFastTestAccess;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;
namespace rf = nwii::runtime::roundfast;
using A = RoundFastTestAccess;
using TS = A::S;

constexpr uint32_t kProg = 0x02000000;
constexpr uint32_t kCbFn = 0x02000400;
constexpr uint32_t kApi = 0x02100000;
constexpr uint32_t kExit = kApi, kLog = kApi + 4, kOp = kApi + 8;
constexpr uint32_t kThreads = 0x10100000;  // OSThread objects, 0x800 apart
constexpr uint32_t kStacks = 0x10200000;   // 0x1000 per thread
constexpr uint32_t kObj = 0x10003000;      // wait objects
constexpr uint32_t kMainPark = 0x10003F00;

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

void test_unit() {
    test::require(rf::word_from(nullptr) == 0 && rf::word_from("") == 0 && rf::word_from("0") == 0 &&
                      rf::word_from("1") == 1 && rf::word_from("verify") == 2 && rf::word_from("-3") == 0,
                  "word");
    rf::counters().sleep_skip = 30;
    rf::counters().sleep_scan = 3;
    rf::counters().picks = 6;
    test::require(rf::take_line(3) == " roundfast=skip:10.0,scan:1.0,picks:2.0,mismatch:0", "roundfast= field");
    test::require(rf::take_line(3) == " roundfast=skip:0.0,scan:0.0,picks:0.0,mismatch:0", "roundfast= reset");
    std::printf("round_fast_test unit ok\n");
}

// ---------------------------------------------------------------------------------------------------------------
// diff
struct Fresh {
    ExecutionImage image;
    std::unique_ptr<Machine> m;
    Fresh() {
        unsetenv("NWIIU_GUEST_CORES");
        unsetenv("NWIIU_HOST_THREADS");
        build_image(image);
        m = std::make_unique<Machine>(image);
    }
};

std::string table(Machine& m) {
    std::string s;
    char buf[160];
    for (auto& t : A::threads(m)) {
        std::snprintf(buf, sizeof buf, "%08X:%d:%d:%u:%u:%llu:%llu:%d:%llu:%08X|", t.address, static_cast<int>(t.state),
                      t.priority, t.affinity, t.pinned_core, static_cast<unsigned long long>(t.enqueue_sequence),
                      static_cast<unsigned long long>(t.ready_tick), t.sleeping,
                      static_cast<unsigned long long>(t.wake_tick), t.wait_object);
        s += buf;
    }
    std::snprintf(buf, sizeof buf, "g%llu p%zu t%llu", static_cast<unsigned long long>(A::grants(m)),
                  A::pending(m).size(), static_cast<unsigned long long>(m.coreinit().ticks()));
    return s + buf;
}

struct DiffStats {
    uint64_t steps{}, picks{}, borrow{}, starved{}, ties{}, saves{}, skips{};
};

// One step of the random driver. The op and its target come from rng + the table (identical in A and B).
void step(Machine& m, std::mt19937& rng, uint32_t& next_addr, std::vector<uint32_t>& free_addrs) {
    auto& th = A::threads(m);
    const auto pick_thread = [&](auto pred) -> A::T* {
        std::vector<A::T*> c;
        for (auto& t : th)
            if (m.has_thread(t.address) && pred(t)) c.push_back(&t);
        if (c.empty()) return nullptr;
        return c[rng() % c.size()];
    };
    const uint32_t op = rng() % 22;
    const uint32_t r1 = rng(), r2 = rng();
    switch (op) {
    case 0: case 1:  // create (suspended), maybe at a recycled address
        if (th.size() < 64) {
            uint32_t addr;
            if (!free_addrs.empty() && (r1 & 1)) {
                addr = free_addrs.back();
                free_addrs.pop_back();
            } else {
                addr = next_addr;
                next_addr += 0x800;
            }
            m.add_suspended_thread(addr, CPUContext{}, static_cast<int32_t>(r2 % 32), static_cast<uint8_t>(1 + r1 % 7));
        }
        break;
    case 2: case 3:
        if (auto* t = pick_thread([](auto& t) { return t.state == TS::suspended; })) m.resume_thread(t->address);
        break;
    case 4:
        if (auto* t = pick_thread([](auto& t) { return t.state == TS::ready || t.state == TS::running; }))
            m.suspend_thread(t->address);
        break;
    case 5:
        if (auto* t = pick_thread([](auto& t) { return t.state == TS::ready || t.state == TS::running; }))
            m.block_thread(t->address, kObj + 4 * (r1 % 3));
        break;
    case 6:
        m.wake_waiters(kObj + 4 * (r1 % 3));
        break;
    case 7:
        if (auto* t = pick_thread([](auto&) { return true; })) m.set_thread_priority(t->address, r1 % 32);
        break;
    case 8:
        if (auto* t = pick_thread([](auto&) { return true; }))
            m.set_thread_affinity(t->address, static_cast<uint8_t>(1 + r1 % 7));
        break;
    case 9: {  // pin / unpin
        const uint32_t c = r1 % 3;
        auto& pin = A::pinned(m);
        if (pin[c] != 0 && (r2 & 1)) {
            if (m.has_thread(pin[c])) {
                for (auto& t : th)
                    if (t.address == pin[c] && m.has_thread(t.address)) t.pinned_core = 0xFF;
            }
            pin[c] = 0;
        } else if (pin[c] == 0) {
            if (auto* t = pick_thread([](auto& t) { return t.pinned_core >= 3; })) {
                t->pinned_core = static_cast<uint8_t>(c);
                pin[c] = t->address;
            }
        }
        break;
    }
    case 10: case 11:  // timed sleep (OSSleepTicks / a wait with timeout)
        if (auto* t = pick_thread([](auto& t) { return t.state == TS::ready || t.state == TS::running; })) {
            if (r2 & 1) A::sleep_until(m, *t, m.coreinit().ticks() + r1 % 3000);
            else A::sleep_on(m, *t, kObj + 4 * (r1 % 3), r1 % 3000);
        }
        break;
    case 12: case 13:
        m.coreinit().advance_ticks(r1 % 1200);
        break;
    case 14: case 15:
        A::sleepers(m);
        break;
    case 16: {  // dispatch: a core's pick becomes running (no callback begun: the borrow is taken dry)
        bool borrow = false, starved = false;
        if (auto* t = A::pick_word(m, r1 % 3, borrow, starved)) t->state = TS::running;
        break;
    }
    case 17:  // requeue a running thread, or a ready one again
        if (auto* t = pick_thread([](auto& t) { return t.state == TS::running || t.state == TS::ready; }))
            A::enqueue(m, *t);
        break;
    case 18:  // exit, or retire a moribund thread (its address may be created again)
        if (r2 & 1) {
            if (auto* t = pick_thread([](auto& t) { return t.state != TS::moribund && t.address != 0; }))
                if (t->address != m.main_thread_address()) A::finish(m, *t);
        } else if (auto* t = pick_thread([](auto& t) { return t.state == TS::moribund; })) {
            const uint32_t a = t->address;
            auto& pin = A::pinned(m);
            if (pin[0] != a && pin[1] != a && pin[2] != a && m.retire_terminated_thread(a)) free_addrs.push_back(a);
        }
        break;
    case 19: {  // queued callbacks / the active borrowed callback
        auto& p = A::pending(m);
        const uint32_t k = r1 % 6;
        if (k < 2) {
            auto* t = pick_thread([](auto&) { return true; });
            A::push_pending(m, (r2 & 1) || t == nullptr ? 0 : t->address);
        } else if (k < 4) {
            if (!p.empty()) p.pop_front();
        } else if (k == 4) {
            auto* t = pick_thread([](auto& t) { return t.state == TS::ready || t.state == TS::running; });
            A::set_active_callback(m, t == nullptr ? 0 : t->address);
        } else {
            A::set_active_callback(m, 0);
        }
        break;
    }
    case 20: {  // equal keys: copy one ready thread's enqueue sequence / ready tick to another
        auto* a = pick_thread([](auto& t) { return t.state == TS::ready; });
        auto* b2 = pick_thread([](auto& t) { return t.state == TS::ready; });
        if (a != nullptr && b2 != nullptr && a != b2) {
            if (r1 & 1) b2->enqueue_sequence = a->enqueue_sequence;
            else b2->ready_tick = a->ready_tick;
        }
        break;
    }
    case 21: {
        static const uint64_t guards[] = {0, 400, 2500};
        A::starve_ticks(m) = guards[r1 % 3];
        break;
    }
    }
}

std::string compare(Machine& a, Machine& b, DiffStats& st) {
    const std::string ta = table(a), tb = table(b);
    if (ta != tb) return "tables differ:\nA " + ta + "\nB " + tb;
    for (uint32_t core = 0; core < 3; ++core) {
        bool ba, sa, bb, sb, b2, s2;
        rf::word() = 0;
        auto* pa = A::pick_word(a, core, ba, sa);
        rf::word() = 1;
        auto* pb = A::pick_word(b, core, bb, sb);
        auto* po = A::pick(b, core, false, b2, s2);  // inside B: the old scan
        const uint32_t xa = pa ? pa->address : 0, xb = pb ? pb->address : 0, xo = po ? po->address : 0;
        if (xa != xb || ba != bb || sa != sb || xo != xb || b2 != bb || s2 != sb) {
            char buf[200];
            std::snprintf(buf, sizeof buf, "core %u: A pick %08X b%d s%d, B pick %08X b%d s%d, B old %08X b%d s%d",
                          core, xa, ba, sa, xb, bb, sb, xo, b2, s2);
            return buf;
        }
        ++st.picks;
        st.borrow += bb;
        st.starved += sb;
        for (const int32_t prio : {0, 8, 16, 24, 31}) {
            const bool ha = A::higher(a, core, prio, false), hb = A::higher(b, core, prio, true);
            if (ha != hb) return "sync_direct test differs on core " + std::to_string(core);
        }
    }
    return {};
}

// Returns "" or the first difference. fault: roundfast fault hook for B's steps.
std::string run_diff(uint32_t seed, int steps, int fault, DiffStats& st, bool with_save) {
    auto fa = std::make_unique<Fresh>(), fb = std::make_unique<Fresh>();
    std::mt19937 ra(seed), rb(seed);
    uint32_t na = kThreads, nb = kThreads;
    std::vector<uint32_t> freea, freeb;
    for (int i = 0; i < steps; ++i) {
        rf::word() = 0;
        rf::fault_for_test() = 0;
        step(*fa->m, ra, na, freea);
        rf::word() = 1;
        rf::fault_for_test() = fault;
        const uint64_t skip0 = rf::counters().sleep_skip.load();
        step(*fb->m, rb, nb, freeb);
        st.skips += rf::counters().sleep_skip.load() - skip0;
        rf::fault_for_test() = 0;
        ++st.steps;
        if (std::string why = compare(*fa->m, *fb->m, st); !why.empty())
            return "seed " + std::to_string(seed) + " step " + std::to_string(i) + ": " + why;
        if (with_save && i % 500 == 499) {
            // Save B (stale hint entries, a live floor) and go on with a restored machine (word on).
            A::pending(*fa->m).clear();
            A::pending(*fb->m).clear();
            A::set_active_callback(*fa->m, 0);
            A::set_active_callback(*fb->m, 0);
            const auto refusal = fb->m->state_refusal();
            test::require(!refusal, "diff: save allowed (" + refusal.value_or("") + ")");
            // Both sides go through the same save / load (a load rebuilds live_threads_ from the deque, which a
            // machine that never loaded does not), A with the word off, B with it on.
            for (auto* side : {&fa, &fb}) {
                rf::word() = side == &fa ? 0 : 1;
                const auto payload = nwii::runtime::savestate::capture(*(*side)->m);
                auto fc = std::make_unique<Fresh>();
                nwii::runtime::savestate::restore(*fc->m, payload);
                A::starve_ticks(*fc->m) = A::starve_ticks(*(*side)->m);  // host config, not in the state
                *side = std::move(fc);
            }
            freea.clear();  // retired addresses are live again after a load (see above)
            freeb.clear();
            ++st.saves;
            if (std::string why = compare(*fa->m, *fb->m, st); !why.empty())
                return "seed " + std::to_string(seed) + " after restore at step " + std::to_string(i) + ": " + why;
        }
    }
    return {};
}

void test_diff() {
    DiffStats st;
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        const std::string why = run_diff(seed, 4000, 0, st, true);
        test::require(why.empty(), "diff: " + why);
    }
    std::printf("diff: 40 seeds x 4000 steps identical: %llu picks compared (%llu borrow, %llu starve grants), "
                "%llu sleeper skips, %llu save/restore\n",
                static_cast<unsigned long long>(st.picks), static_cast<unsigned long long>(st.borrow),
                static_cast<unsigned long long>(st.starved), static_cast<unsigned long long>(st.skips),
                static_cast<unsigned long long>(st.saves));
    test::require(st.borrow > 1000 && st.starved > 1000 && st.skips > 1000 && st.saves > 0,
                  "diff: borrow / starve / sleeper-skip / save paths exercised");
    const char* names[] = {"", "wrong tie-break", "no hint insert at enqueue", "floor not lowered at a sleep"};
    for (int fault = 1; fault <= 3; ++fault) {
        std::string why;
        for (uint32_t seed = 1; seed <= 40 && why.empty(); ++seed) {
            DiffStats junk;
            why = run_diff(seed, 4000, fault, junk, false);
        }
        test::require(!why.empty(), std::string("negative control must be caught: ") + names[fault]);
        std::printf("negative control (%s): %s\n", names[fault], why.substr(0, why.find('\n')).c_str());
    }
    rf::word() = 0;
    std::printf("round_fast_test diff ok\n");
}

// ---------------------------------------------------------------------------------------------------------------
// order / stress / bench: the real parallel scheduler.
struct World {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    std::array<std::vector<uint32_t>, 3> seq;
    std::array<uint32_t, 64> iter{};
    std::mutex log_m;
    bool log = true;
    uint32_t cores_mask = 5;  // cores the runner threads use
    uint64_t ops = 0, resched = 0;
    uint32_t cb_n = 0;

    static uint32_t hash(uint32_t a, uint32_t b) {
        uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
        h ^= h >> 15;
        h *= 0x2C1B3C6Du;
        h ^= h >> 12;
        return h;
    }
    void make(uint32_t workers, uint32_t nthreads) {
        setenv("NWIIU_GUEST_CORES", std::to_string(workers).c_str(), 1);
        unsetenv("NWIIU_HOST_THREADS");
        setenv("NWIIU_STARVE_GUARD_MS", "1", 1);
        build_image(image);
        machine = std::make_unique<Machine>(image);
        unsetenv("NWIIU_STARVE_GUARD_MS");
        auto& m = *machine;
        m.executor().register_hle(kLog, [this](CPUContext& cpu, GuestMemory&) {
            if (log) {
                const uint32_t core = machine->current_core_id();
                std::lock_guard g(log_m);
                seq[core].push_back(cpu.gpr[3]);
            }
            return HleAction::return_to_lr;
        });
        m.executor().register_hle(kOp, [this](CPUContext& cpu, GuestMemory&) {
            // Under the gate. The decision depends only on (tag, iteration): the same in every arm.
            const uint32_t tag = cpu.gpr[3] & 63;
            const uint32_t h = hash(tag, iter[tag]++);
            ++ops;
            cpu.pc = cpu.lr;
            const uint32_t k = h % 100;
            if (k < 40) {
                ++resched;
                return HleAction::reschedule;  // yield
            }
            if (k < 55) {
                ++resched;
                machine->sleep_current(200 + (h >> 8) % 4000);
                return HleAction::reschedule;
            }
            if (k < 63) {
                ++resched;
                machine->block_current(kObj + 4 * (tag % 3));
                return HleAction::reschedule;
            }
            if (k < 78) {
                machine->wake_waiters(kObj + 4 * ((h >> 8) % 3));
                return HleAction::return_to_lr;
            }
            if (k < 83) {
                machine->queue_callback(kCbFn, 0x00C00000u | (cb_n++ & 0xFFFF), true);
                return HleAction::return_to_lr;
            }
            if (k < 88) {
                ++resched;
                machine->set_thread_priority(machine->current_thread_address(), 10 + static_cast<int32_t>((h >> 8) % 11));
                return HleAction::reschedule;
            }
            return HleAction::return_to_lr;
        });
        // Main (core 1) stays parked: worker 1 runs nothing, so worker 0's sequence is deterministic.
        m.block_thread(m.main_thread_address(), kMainPark);
        uint32_t made = 0;
        for (uint32_t i = 0; i < nthreads; ++i) {
            const uint32_t addr = kThreads + 0x800 * (i + 4);
            CPUContext c{};
            c.pc = kProg;
            c.lr = kProg;
            c.gpr[1] = kStacks + 0x1000 * (i + 1) - 0x100;
            c.gpr[29] = (i + 1) | 0x10000u;
            c.gpr[24] = 3 + hash(i, 99) % 20;
            uint8_t aff;
            if (cores_mask == 5) aff = static_cast<uint8_t>((i % 3) == 0 ? 1 : (i % 3) == 1 ? 4 : 5);
            else aff = static_cast<uint8_t>(1u << (i % 3) | (i % 4 == 0 ? 7 : 0));
            m.add_suspended_thread(addr, c, 10 + static_cast<int32_t>(hash(i, 7) % 11), aff);
            m.resume_thread(addr);
            ++made;
        }
        test::require(made == nthreads, "threads made");
    }
    void run(uint64_t budget) {
        const auto stop = machine->run(budget, 1000);
        test::require(stop.category == StopCategory::instruction_budget,
                      "run ends on the budget (" + stop.reason + ")");
    }
};

struct OrderResult {
    std::vector<uint32_t> w0;  // cores 0 + 2 (worker 0), interleaved by the log order
    uint64_t picks{}, skips{}, mismatch{};
};

OrderResult run_order(int word, int fault, uint64_t budget) {
    rf::word() = word;
    rf::fault_for_test() = fault;
    const uint64_t p0 = rf::counters().picks.load(), s0 = rf::counters().sleep_skip.load(),
                   m0 = rf::counters().mismatch.load();
    World w;
    w.make(2, 24);
    for (uint64_t done = 0; done < budget; done += 400'000) w.run(400'000);
    OrderResult r;
    {
        std::lock_guard g(w.log_m);
        r.w0 = w.seq[0];
        r.w0.insert(r.w0.end(), w.seq[2].begin(), w.seq[2].end());
        test::require(w.seq[1].empty(), "core 1 ran nothing");
    }
    r.picks = rf::counters().picks.load() - p0;
    r.skips = rf::counters().sleep_skip.load() - s0;
    r.mismatch = rf::counters().mismatch.load() - m0;
    rf::word() = 0;
    rf::fault_for_test() = 0;
    return r;
}

size_t first_diff(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        if (a[i] != b[i]) return i;
    return a.size() == b.size() ? SIZE_MAX : n;
}

void test_order() {
    constexpr uint64_t kBudget = 6'000'000;
    const OrderResult off = run_order(0, 0, kBudget);
    const OrderResult off2 = run_order(0, 0, kBudget);
    test::require(first_diff(off.w0, off2.w0) == SIZE_MAX,
                  "order: the world is deterministic (two word-off runs differ at event " +
                      std::to_string(first_diff(off.w0, off2.w0)) + ")");
    const OrderResult on = run_order(1, 0, kBudget);
    const OrderResult ver = run_order(2, 0, kBudget);
    size_t cb = 0;
    for (const uint32_t e : off.w0) cb += (e & 0x00FF0000u) == 0x00C00000u;
    test::require(off.w0.size() > 20000 && cb > 200, "order: enough events (" + std::to_string(off.w0.size()) +
                                                         ", callbacks " + std::to_string(cb) + ")");
    test::require(first_diff(off.w0, on.w0) == SIZE_MAX,
                  "order: word 1 differs at event " + std::to_string(first_diff(off.w0, on.w0)));
    test::require(first_diff(off.w0, ver.w0) == SIZE_MAX, "order: verify differs");
    test::require(ver.mismatch == 0 && on.mismatch == 0, "order: verify counted mismatches");
    test::require(on.picks > 1000 && on.skips > 100, "order: the word took fast picks (" + std::to_string(on.picks) +
                                                         ") and sleeper skips (" + std::to_string(on.skips) + ")");
    std::printf("order: %zu events (%zu callback runs) identical off / 1 / verify; fast picks %llu, sleeper skips "
                "%llu, verify mismatches 0\n",
                off.w0.size(), cb, static_cast<unsigned long long>(on.picks),
                static_cast<unsigned long long>(on.skips));
    // Negative control: a hint that misses enqueued threads, in verify mode, must be counted (the old pick still
    // drives the run, so the sequence stays the same).
    const OrderResult bad = run_order(2, 2, kBudget);
    test::require(bad.mismatch > 0, "negative control: verify must count a hint that misses enqueued threads");
    std::printf("order negative control (no hint insert, verify): %llu mismatches counted\n",
                static_cast<unsigned long long>(bad.mismatch));
    std::printf("round_fast_test order ok\n");
}

void test_stress() {
    for (int round = 0; round < 3; ++round) {
        rf::word() = 2;
        const uint64_t m0 = rf::counters().mismatch.load();
        World w;
        w.cores_mask = 7;
        w.make(3, 30);
        for (int i = 0; i < 10; ++i) w.run(400'000);
        size_t n = 0;
        {
            std::lock_guard g(w.log_m);
            for (auto& s : w.seq) n += s.size();
        }
        const uint64_t mism = rf::counters().mismatch.load() - m0;
        test::require(mism == 0, "stress: verify mismatches " + std::to_string(mism));
        test::require(n > 5000, "stress: progress");
        std::printf("stress round %d: %zu events on 3 workers, verify mismatches 0\n", round, n);
    }
    rf::word() = 0;
    std::printf("round_fast_test stress ok\n");
}

void test_bench() {
    // (1) Whole rounds on the real scheduler: same event sequence in both arms, so the wall difference per op is the
    // round's cost difference. Main parked, worker 1 idle; worker 0 runs 24 threads (21 + main + 2 defaults in the
    // table ~ the census's 21).
    constexpr uint64_t kBudget = 20'000'000;
    double ns[2] = {};
    uint64_t ops[2] = {};
    for (int rep = 0; rep < 3; ++rep)
        for (int word = 0; word < 2; ++word) {
            rf::word() = word;
            World w;
            w.log = false;
            w.make(2, 18);
            const auto t0 = std::chrono::steady_clock::now();
            for (uint64_t done = 0; done < kBudget; done += 400'000) w.run(400'000);
            const double dt = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
            const double per = dt / static_cast<double>(w.resched);
            if (rep == 0 || per < ns[word]) ns[word] = per;
            ops[word] = w.resched;
        }
    rf::word() = 0;
    std::printf("bench rounds: rounds %llu / %llu, wall ns per round (round + slice + imports) off %.0f on %.0f, "
                "saved %.0f\n",
                static_cast<unsigned long long>(ops[0]), static_cast<unsigned long long>(ops[1]), ns[0], ns[1],
                ns[0] - ns[1]);
    // (2) The pick + sleeper pass alone on the census shape: 21 threads, ~2 ready, 3 timed sleepers, the rest waiting
    // / suspended / ended; starve guard on.
    Fresh f;
    auto& m = *f.m;
    A::starve_ticks(m) = 400;
    for (uint32_t i = 0; i < 18; ++i) m.add_suspended_thread(kThreads + 0x800 * (i + 4), CPUContext{}, 10 + i % 11,
                                                              static_cast<uint8_t>(i % 2 ? 1 : 5));
    auto& th = A::threads(m);
    int k = 0;
    for (auto& t : th) {
        if (t.address == m.main_thread_address()) continue;
        if (k < 2) m.resume_thread(t.address);
        else if (k < 5) { m.resume_thread(t.address); A::sleep_until(m, t, 1'000'000'000ull); }
        else if (k < 14) { m.resume_thread(t.address); m.block_thread(t.address, kObj); }
        else if (k < 16) { m.resume_thread(t.address); A::finish(m, t); }
        ++k;
    }
    m.block_thread(m.main_thread_address(), kMainPark);
    constexpr int kN = 2'000'000;
    double pick_ns[2], sleep_ns[2];
    for (int word = 0; word < 2; ++word) {
        rf::word() = word;
        A::sleepers(m);  // floor computed once
        bool b1, s1;
        uintptr_t sink = 0;
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kN; ++i) sink += reinterpret_cast<uintptr_t>(A::pick_word(m, i & 1 ? 0 : 2, b1, s1));
        pick_ns[word] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / kN;
        t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kN; ++i) A::sleepers(m);
        sleep_ns[word] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / kN;
        if (sink == 1) std::printf("-");
    }
    rf::word() = 0;
    std::printf("bench pick: threads %zu, hint %zu: pick %.1f -> %.1f ns, sleeper pass %.1f -> %.1f ns "
                "(a round runs 1 sleeper pass + 1-2 picks + 1 sync_direct test per MP step)\n",
                th.size(), A::hint_size(m), pick_ns[0], pick_ns[1], sleep_ns[0], sleep_ns[1]);
    std::printf("round_fast_test bench ok\n");
}
// nxsched NWIIU_NX_SCHED=hostthreads stage 1 (runtime/sched_shape.h): run control from the lock-free mirror. The order
// world pauses / resumes on a 400k budget, so every run boundary goes through the gate; the event sequence must stay
// the word-off one, with the old and with the fast round.
void test_shape() {
    namespace ss = nwii::runtime::schedshape;
    constexpr uint64_t kBudget = 6'000'000;
    const OrderResult off = run_order(0, 0, kBudget);
    auto& c = ss::counters();
    const uint64_t t0 = c.top_fast.load(), b0 = c.bot_fast.load(), tl0 = c.top_lock.load(), bl0 = c.bot_lock.load();
    test::require(t0 == 0 && b0 == 0 && tl0 == 0 && bl0 == 0, "shape: word off counts nothing");
    ss::mode() = ss::kHostThreads;
    const OrderResult on = run_order(0, 0, kBudget);
    const uint64_t tf = c.top_fast.load(), bf = c.bot_fast.load(), tl = c.top_lock.load(), bl = c.bot_lock.load();
    const OrderResult on_fast = run_order(1, 0, kBudget);
    const OrderResult on_ver = run_order(2, 0, kBudget);
    ss::mode() = ss::kOff;
    test::require(off.w0.size() > 5000, "shape: enough events (" + std::to_string(off.w0.size()) + ")");
    test::require(first_diff(off.w0, on.w0) == SIZE_MAX,
                  "shape: word on differs at event " + std::to_string(first_diff(off.w0, on.w0)));
    test::require(first_diff(off.w0, on_fast.w0) == SIZE_MAX, "shape: word on + round_fast differs");
    test::require(first_diff(off.w0, on_ver.w0) == SIZE_MAX && on_ver.mismatch == 0, "shape: verify differs");
    test::require(tf > 1000 && bf > 1000, "shape: rounds took the lock-free path (" + std::to_string(tf) + ")");
    // every run ends on its budget: the bottom check and the pause must still go through the mutex path
    test::require(bl >= kBudget / 400'000 && tl >= kBudget / 400'000,
                  "shape: budget ends + pauses on the mutex path (" + std::to_string(bl) + " / " + std::to_string(tl) + ")");
    std::printf("shape: %zu events identical off / hostthreads / +round_fast / +verify; top fast %llu lock %llu, "
                "bottom fast %llu lock %llu\n",
                off.w0.size(), static_cast<unsigned long long>(tf), static_cast<unsigned long long>(tl),
                static_cast<unsigned long long>(bf), static_cast<unsigned long long>(bl));
    std::printf("round_fast_test shape ok\n");
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    setenv("NWIIU_NX_MALLOC", "1", 1);
    if (mode == "unit") test_unit();
    else if (mode == "diff") test_diff();
    else if (mode == "order") test_order();
    else if (mode == "stress") test_stress();
    else if (mode == "shape") test_shape();
    else if (mode == "bench") test_bench();
    else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    return 0;
}

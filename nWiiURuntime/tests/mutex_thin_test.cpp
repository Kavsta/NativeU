// nxmutex NWIIU_NX_MUTEX_THIN (runtime/mutex_thin.h): thin guest mutexes, the uncontended lock / unlock / trylock
// off the big gate. Run as `mutex_thin_test <mode> [cores]`:
//   unit     word / fast-path / claim / table primitives, classify, single-thread M-bit and S-bit behaviour.
//   diff     random programs (nested + recursive locks in a global order, trylocks, GHS mutexes, yields, delays) on
//            the three Cafe cores of a real Machine, through the lean import loop and the real coreinit handlers,
//            cooperative scheduler: word off vs on must give byte-identical guest memory, trylock results, final
//            MutexStates (owner / recursion / granted / waiters) and stop. Also condition waits (recursion 2,
//            contended) and a thread that exits holding a thin mutex (owner kept, as gated). Control: a claim that
//            ignores the word (stale owner in the gated state) is caught.
//   stress   the same program shapes on 2 / 3 parallel guest cores (host threads, one real gate): counters exact,
//            every mutex free at the end with no waiters, both paths taken. Clean under TSan.
//   park     TaskWait (worker parked on the queue mutex key) and YieldPark event mode (NWIIU_YIELD_PARK_EVENT=1):
//            no lost wake-up with the word on (every pushed job consumed, scheduler never deadlocks), YieldPark
//            early wakes still happen (fast locks reach the wait set through the thread log).
//   lost     negative control: the pin disabled (a fast unlock skips the parked worker's wake) must be caught by
//            the deadlock watchdog (scheduler deadlock stop before the worker consumed every job).
// Every Machine run is also under a 90 s wall-clock watchdog (a hang aborts the process).
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/gx2_lean.h"
#include "runtime/lean_import.h"
#include "runtime/machine.h"
#include "runtime/mutex_thin.h"
#include "runtime/native_hooks.h"
#include "runtime/state_archive.h"
#include "runtime/task_wait.h"
#include "runtime/yield_park.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// TSan tree: no per-test suppressions since nxtsantri: g_table_pinned is a relaxed atomic, and the guest-level races
// (guest instructions, TaskWait's advisory check) are suppressed tree-wide in memory.cpp __tsan_default_suppressions.

namespace nwii::runtime {
YieldPark::Stats yield_park_global_stats();
struct CafeCoreinitTestAccess {
    // owner / recursion / granted / waiters of every mutex (thin words synced in first, as a save state does)
    static std::string mutexes(CafeCoreinit& c) {
        c.thin_save_sync();
        std::ostringstream o;
        for (const auto& [address, m] : c.mutexes_) {
            o << std::hex << address << ":" << m.owner << "/" << m.recursion << "/" << m.granted << "[";
            for (const auto& w : m.waiters) o << w.thread << ",";
            o << "] ";
        }
        return o.str();
    }
    static bool all_free(CafeCoreinit& c, std::string* why) {
        c.thin_save_sync();
        for (const auto& [address, m] : c.mutexes_) {
            if (m.owner != 0 || m.recursion != 0 || !m.waiters.empty() || m.granted != 0) {
                std::ostringstream o;
                o << std::hex << address << " owner=" << m.owner << " rec=" << m.recursion << " waiters="
                  << m.waiters.size() << " granted=" << m.granted;
                *why = o.str();
                return false;
            }
        }
        return true;
    }
    static void set_state(CafeCoreinit& c, uint32_t address, uint32_t owner, uint32_t recursion) {
        auto& m = c.mutexes_.at(address);
        m.owner = owner;
        m.recursion = recursion;
    }
    static void rebuild(CafeCoreinit& c) { c.thin_rebuild(); }
    static size_t claimed(CafeCoreinit& c) { return c.thin_claimed_.size(); }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
using Access = CafeCoreinitTestAccess;
namespace state = nwii::runtime::state;
namespace mt = mutexthin;

// ---- watchdog ----
struct Watchdog {
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    std::thread t;
    explicit Watchdog(const char* what, int seconds = 90) {
        t = std::thread([this, what, seconds] {
            std::unique_lock lock(m);
            if (!cv.wait_for(lock, std::chrono::seconds(seconds), [this] { return done; })) {
                std::fprintf(stderr, "WATCHDOG: %s hung for %d s (deadlock)\n", what, seconds);
                std::fflush(stderr);
                std::_Exit(3);
            }
        });
    }
    ~Watchdog() {
        {
            std::lock_guard lock(m);
            done = true;
        }
        cv.notify_all();
        t.join();
    }
};

// ---------------------------------------------------------------- unit
void test_unit() {
    test::require(mt::classify("coreinit", "OSLockMutex") == mt::kLock &&
                      mt::classify("coreinit", "OSUnlockMutex") == mt::kUnlock &&
                      mt::classify("coreinit", "OSTryLockMutex") == mt::kTryLock &&
                      mt::classify("coreinit", "__ghs_mtx_lock") == mt::kGhsLock &&
                      mt::classify("coreinit", "__ghs_mtx_unlock") == mt::kGhsUnlock,
                  "classify: the five thin imports");
    test::require(mt::classify("coreinit", "OSFastMutex_Lock") == mt::kNone &&
                      mt::classify("coreinit", "OSWaitCond") == mt::kNone &&
                      mt::classify("gx2", "OSLockMutex") == mt::kNone && mt::classify("coreinit", "memcpy") == mt::kNone,
                  "classify: others gated");
    test::require(mt::owner_of(mt::pack(0x1234, 7)) == 0x1234 && mt::rec_of(mt::pack(0x1234, 7)) == 7 &&
                      mt::rec_of(mt::pack(1, mt::kRecMax) | mt::kSlow | mt::kMirror) == mt::kRecMax,
                  "pack / owner_of / rec_of");

    std::atomic<uint64_t> w{0};
    std::vector<std::pair<uint32_t, uint32_t>> mirror;
    const auto m = [&](uint32_t o, uint32_t r) {
        test::require((w.load() & mt::kMirror) != 0, "mirror written with M held");
        mirror.emplace_back(o, r);
    };
    test::require(mt::fast_lock(w, 5, false, m) == mt::Fast::done && w.load() == mt::pack(5, 1), "lock free");
    test::require(mt::fast_lock(w, 5, false, m) == mt::Fast::done && w.load() == mt::pack(5, 2), "recursive lock");
    test::require(mt::fast_lock(w, 6, false, m) == mt::Fast::slow && w.load() == mt::pack(5, 2), "contended: slow");
    test::require(mt::fast_lock(w, 6, true, m) == mt::Fast::busy && w.load() == mt::pack(5, 2), "trylock busy");
    test::require(mt::fast_unlock(w, 6, m) == mt::Fast::slow, "non-owner unlock: slow (gated faults)");
    test::require(mt::fast_unlock(w, 5, m) == mt::Fast::done && w.load() == mt::pack(5, 1), "unlock rec 2->1");
    test::require(mt::fast_unlock(w, 5, m) == mt::Fast::done && w.load() == 0, "unlock -> free");
    test::require(mirror == std::vector<std::pair<uint32_t, uint32_t>>{{5, 1}, {5, 2}, {5, 1}, {0, 0}},
                  "mirror sequence");
    test::require(mt::fast_unlock(w, 5, m) == mt::Fast::slow, "unlock free: slow");
    // S set: nothing handled, nothing changed
    w = mt::pack(5, 1) | mt::kSlow;
    test::require(mt::fast_lock(w, 5, false, m) == mt::Fast::slow && mt::fast_unlock(w, 5, m) == mt::Fast::slow &&
                      mt::fast_lock(w, 9, true, m) == mt::Fast::slow && w.load() == (mt::pack(5, 1) | mt::kSlow),
                  "S set: every fast op declines");
    // claim returns the thin value and sets S; a second claim sees S
    w = mt::pack(5, 3);
    test::require(mt::claim(w) == mt::pack(5, 3) && w.load() == (mt::pack(5, 3) | mt::kSlow), "claim");
    test::require(mt::claim(w) == (mt::pack(5, 3) | mt::kSlow), "claim again: already gated");
    // count limit
    w = mt::pack(5, mt::kRecMax);
    test::require(mt::fast_lock(w, 5, false, m) == mt::Fast::slow, "recursion limit: slow");
    // M held: claim waits until it clears; a fast lock by another thread spins then (here) gets it
    {
        w = mt::pack(5, 1) | mt::kMirror;
        std::atomic<bool> claimed{false};
        std::thread c([&] {
            (void)mt::claim(w);
            claimed = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        test::require(!claimed.load(), "claim waits while a mirror write is in flight");
        w.store(mt::pack(5, 1));
        c.join();
        test::require(claimed.load() && w.load() == (mt::pack(5, 1) | mt::kSlow), "claim after M cleared");
    }
    // table
    mt::Table t;
    test::require(t.find(0x1000) == nullptr && t.insert(0) == nullptr, "empty table / address 0");
    // nxmtxfix: empty slots hold key 0, so address 0 must be rejected, never matched to one.
    test::require(t.find(0) == nullptr, "find(0) on an empty table");
    auto* a = t.insert(0x10001000);
    test::require(a != nullptr && a->load() == mt::kSlow && t.find(0x10001000) == a && t.insert(0x10001000) == a,
                  "insert / find / reinsert");
    uint32_t n = 0;
    for (uint32_t i = 1; i <= 3000; ++i)
        if (t.insert(0x20000000 + i * 0x40) != nullptr) ++n;
    test::require(n == 3000 && t.size() == 3001, "3000 more inserts fit");
    test::require(t.find(0) == nullptr, "find(0) on a filled table");
    for (uint32_t i = 1; i <= 3000; ++i)
        test::require(t.find(0x20000000 + i * 0x40) != nullptr, "all found");
    test::require(t.find(0x30000000) == nullptr, "absent");
    // a colliding run longer than the probe limit: the extra mutexes are simply not thin
    mt::Table full;
    uint32_t inserted = 0, refused = 0;
    for (uint32_t i = 0; i < mt::Table::kSlots; ++i) (full.insert(0x40000000 + i * 4) != nullptr ? inserted : refused)++;
    test::require(inserted > 0 && inserted + refused == mt::Table::kSlots, "a full table refuses (gated) cleanly");
    std::printf("unit ok (full table: %u in, %u gated)\n", inserted, refused);
}

// ---------------------------------------------------------------- the rig
constexpr uint32_t kImp = 0x02100000;  // unmapped import stubs
enum Imp : uint32_t { iLock, iUnlock, iTry, iGhsLock, iGhsUnlock, iWaitCond, iSignalCond, iYield, iExit, iDone, iPark,
                      iCount };
constexpr std::array<std::pair<const char*, const char*>, iCount> kImports{{
    {"coreinit", "OSLockMutex"}, {"coreinit", "OSUnlockMutex"}, {"coreinit", "OSTryLockMutex"},
    {"coreinit", "__ghs_mtx_lock"}, {"coreinit", "__ghs_mtx_unlock"}, {"coreinit", "OSWaitCond"},
    {"coreinit", "OSSignalCond"}, {"coreinit", "OSYieldThread"}, {"coreinit", "OSExitThread"}, {"test", "Done"},
    {"test", "Park"}}};
constexpr uint32_t imp(Imp i) { return kImp + 4 * i; }

constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kMutexes = 16, kGhs = 4, kConds = 32;
constexpr uint32_t mutex_at(uint32_t i) { return kData + 0x40 * i; }             // OSMutex (0x2C)
constexpr uint32_t ghs_mutex_at(uint32_t i) { return kData + 0x800 + 0x40 * i; }  // GHS mutex objects
constexpr uint32_t ghs_cell(uint32_t i) { return kData + 0xC00 + 4 * i; }         // pointer cells (r3 of __ghs_*)
constexpr uint32_t cond_at(uint32_t i) { return kData + 0x1000 + 0x20 * i; }
constexpr uint32_t flag_at(uint32_t i) { return kData + 0x2000 + 4 * i; }
constexpr uint32_t counter_at(uint32_t i) { return kData + 0x3000 + 4 * i; }      // [0, 16) mutexes, [16, 20) ghs
constexpr uint32_t kQueue = kData + 0x4000, kConsumed = kData + 0x4004;
constexpr uint32_t kProgBase = 0x03000000, kProgShift = 18;  // slot s: kProgBase + s << 18, op k at + 4k

enum class K : uint8_t {
    lock, unlock, trylock, log_r3, inc_if_tried, unlock_if_tried, ghs_lock, ghs_unlock, inc, delay, yield,
    wait_flag, set_flag, signal, exit, done, push, pop_if, park, loop_until
};
struct Op {
    K k;
    uint32_t a = 0, b = 0;
};
using Program = std::vector<Op>;

struct SlotState {
    std::vector<uint32_t> log;
    std::array<uint32_t, kMutexes> tried{};
};
std::array<Program, 3> g_prog;
std::array<SlotState, 3> g_slot;
uint32_t g_consume_target = 0;

uint32_t slot_of(uint32_t pc) { return (pc - kProgBase) >> kProgShift; }
uint32_t pc_of(uint32_t slot, uint32_t index) { return kProgBase + (slot << kProgShift) + 4 * index; }

void call(CPUContext& cpu, Imp i, uint32_t r3, uint32_t ret) {
    cpu.gpr[3] = r3;
    cpu.lr = ret;
    cpu.pc = imp(i);
}

void op_block(CPUContext& cpu, GuestMemory& mem) {
    cpu.instruction_count += 1;
    const uint32_t pc = cpu.pc, slot = slot_of(pc), index = (pc & ((1u << kProgShift) - 1)) / 4;
    const Op& op = g_prog[slot][index];
    auto& s = g_slot[slot];
    const uint32_t next = pc + 4;
    switch (op.k) {
    case K::lock: call(cpu, iLock, mutex_at(op.a), next); break;
    case K::unlock: call(cpu, iUnlock, mutex_at(op.a), next); break;
    case K::trylock: call(cpu, iTry, mutex_at(op.a), next); break;
    case K::log_r3:
        s.log.push_back(cpu.gpr[3]);
        if (cpu.gpr[3] != 0) ++s.tried[op.a];
        cpu.pc = next;
        break;
    case K::inc_if_tried:
        if (s.tried[op.a] != 0) mem.write32(counter_at(op.a), mem.read32(counter_at(op.a), pc) + 1, pc);
        cpu.pc = next;
        break;
    case K::unlock_if_tried:
        if (s.tried[op.a] != 0) {
            --s.tried[op.a];
            call(cpu, iUnlock, mutex_at(op.a), next);
        } else {
            cpu.pc = next;
        }
        break;
    case K::ghs_lock: call(cpu, iGhsLock, ghs_cell(op.a), next); break;
    case K::ghs_unlock: call(cpu, iGhsUnlock, ghs_cell(op.a), next); break;
    case K::inc:
        mem.write32(counter_at(op.a), mem.read32(counter_at(op.a), pc) + 1, pc);
        cpu.pc = next;
        break;
    case K::delay:
        cpu.instruction_count += op.a;
        cpu.pc = next;
        break;
    case K::yield: call(cpu, iYield, 0, next); break;
    case K::wait_flag:  // while (!flag[a]) OSWaitCond(cond[a], mutex[b]);
        if (mem.read32(flag_at(op.a), pc) == 0) {
            call(cpu, iWaitCond, cond_at(op.a), pc);
            cpu.gpr[4] = mutex_at(op.b);
        } else {
            cpu.pc = next;
        }
        break;
    case K::set_flag:
        mem.write32(flag_at(op.a), 1, pc);
        cpu.pc = next;
        break;
    case K::signal: call(cpu, iSignalCond, cond_at(op.a), next); break;
    case K::exit: call(cpu, iExit, 0, next); break;
    case K::done: call(cpu, iDone, 0, next); break;
    case K::push:
        mem.write32(kQueue, mem.read32(kQueue, pc) + 1, pc);
        cpu.pc = next;
        break;
    case K::pop_if:
        if (const uint32_t q = mem.read32(kQueue, pc); q != 0) {
            mem.write32(kQueue, q - 1, pc);
            mem.write32(kConsumed, mem.read32(kConsumed, pc) + 1, pc);
        }
        cpu.pc = next;
        break;
    case K::park:  // TaskWait(idle=[kQueue], key=mutex a) unless everything was consumed
        if (mem.read32(kConsumed, pc) < g_consume_target) call(cpu, iPark, 0, next);
        else cpu.pc = next;
        break;
    case K::loop_until:  // back to op a until consumed == target
        cpu.pc = mem.read32(kConsumed, pc) < g_consume_target ? pc_of(slot, op.a) : next;
        break;
    }
}

ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(kData, 0x10000, {true, true, false});
    for (uint32_t i = 0; i < iCount; ++i)
        image.imports.emplace(imp(static_cast<Imp>(i)), ImportTarget{kImports[i].first, kImports[i].second});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    return image;
}

constexpr uint32_t kThreadOfCore[3] = {abi::kDefaultThreadCore0, 0 /* main */, abi::kDefaultThreadCore2};

struct Result {
    std::vector<uint8_t> data;
    std::array<std::vector<uint32_t>, 3> logs;
    std::string mutexes, stop;
    uint32_t done = 0;
    uint64_t fast = 0, declined = 0;
    bool all_free = false;
    std::string why;
    std::array<uint32_t, 3> threads{};
};

std::string describe(const Result& r) {
    std::ostringstream o;
    o << "stop=" << r.stop << " done=" << r.done << " fast=" << r.fast << " declined=" << r.declined;
    return o.str();
}

taskwait::WaitRow g_wait_row;

Result run(const std::array<Program, 3>& progs, bool thin, uint32_t expect_done, const char* what,
           uint64_t budget = 400'000'000) {
    mt::set_override(thin ? 1 : 0);
    gx2lean::set_mask_for_test(gx2lean::kImport);
    set_lean_import_override(1);
    mt::stats().counting = true;
    const uint64_t fast0 = mt::stats().fast.load(), declined0 = mt::stats().declined.load();
    g_prog = progs;
    for (auto& s : g_slot) s = {};
    ExecutionImage image = make_image();
    auto machine = std::make_unique<Machine>(image);
    test::require(machine->coreinit().thin_enabled() == thin, "word state of the CafeCoreinit");
    auto& ex = machine->executor();
    for (uint32_t s = 0; s < 3; ++s)
        for (uint32_t k = 0; k < g_prog[s].size(); ++k) ex.register_native(pc_of(s, k), 1, op_block);
    ex.set_native_chain(1);
    std::atomic<uint32_t> done{0};
    ex.register_hle(imp(iDone), [&](CPUContext&, GuestMemory&) {
        machine->block_current(0x7F000000 + 4 * done.fetch_add(1));
        return HleAction::reschedule;
    });
    ex.register_hle(imp(iPark), [&](CPUContext& cpu, GuestMemory&) {
        TaskRow row;
        row.hook = cpu.lr;
        row.wait = g_wait_row;
        return machine->coreinit().task_wait_park(cpu, row);
    });
    auto& co = machine->coreinit();
    for (uint32_t i = 0; i < kMutexes; ++i) co.init_mutex(mutex_at(i), 0);
    for (uint32_t i = 0; i < kGhs; ++i) {
        co.init_mutex(ghs_mutex_at(i), 0);
        image.memory.write32(ghs_cell(i), ghs_mutex_at(i), 0);
    }
    const HleHandler* init_cond = machine->cafe_runtime().find_handler("coreinit", "OSInitCond");
    test::require(init_cond != nullptr, "OSInitCond handler");
    for (uint32_t i = 0; i < kConds; ++i) {
        CPUContext c;
        c.gpr[3] = cond_at(i);
        (*init_cond)(c, image.memory);
    }
    Result r;
    for (uint32_t core = 0; core < 3; ++core) {
        const uint32_t thread = core == 1 ? machine->main_thread_address() : kThreadOfCore[core];
        r.threads[core] = thread;
        auto& cpu = machine->context(thread);
        cpu.pc = pc_of(core, 0);
        machine->set_thread_affinity(thread, static_cast<uint8_t>(1u << core));
        if (core != 1) machine->resume_thread(thread);
    }
    const auto stop = [&] {
        Watchdog dog(what);
        return machine->run(budget, 64);
    }();
    r.stop = stop.reason;
    r.done = done.load();
    if (stop.category != StopCategory::deadlock || r.done != expect_done) {
        r.stop = "UNEXPECTED " + stop.reason;
    }
    r.data.resize(0x10000);
    image.memory.read_bytes(kData, std::span(r.data.data(), r.data.size()), 0);
    for (uint32_t s = 0; s < 3; ++s) r.logs[s] = g_slot[s].log;
    r.mutexes = Access::mutexes(co);
    r.all_free = Access::all_free(co, &r.why);
    r.fast = mt::stats().fast.load() - fast0;
    r.declined = mt::stats().declined.load() - declined0;
    mt::set_override(-1);
    return r;
}

// Random program for one core: rounds of nested / recursive critical sections in a global mutex order, trylocks
// of mutexes not held (logged; the increment and the unlock follow the result), GHS sections, yields, delays.
Program random_program(std::mt19937& rng, uint32_t rounds, uint32_t mutexes) {
    Program p;
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    for (uint32_t round = 0; round < rounds; ++round) {
        switch (pick(10)) {
        case 0: case 1: case 2: case 3: {  // nested critical section, ascending order, maybe recursive
            std::vector<uint32_t> held;
            uint32_t next = pick(mutexes);
            const uint32_t depth = 1 + pick(3);
            for (uint32_t d = 0; d < depth && next < mutexes; ++d) {
                p.push_back({K::lock, next});
                held.push_back(next);
                if (pick(4) == 0) {  // recursive
                    p.push_back({K::lock, next});
                    held.push_back(next);
                }
                p.push_back({K::inc, next});
                if (pick(3) == 0) p.push_back({K::delay, 1 + pick(400)});
                next += 1 + pick(4);
            }
            for (auto it = held.rbegin(); it != held.rend(); ++it) p.push_back({K::unlock, *it});
            break;
        }
        case 4: case 5: {  // trylock (not held), work only on success
            const uint32_t m = pick(mutexes);
            p.push_back({K::trylock, m});
            p.push_back({K::log_r3, m});
            p.push_back({K::inc_if_tried, m});
            if (pick(2) == 0) p.push_back({K::delay, 1 + pick(300)});
            p.push_back({K::unlock_if_tried, m});
            break;
        }
        case 6: case 7: {  // GHS mutex (malloc-style lock)
            const uint32_t g = pick(kGhs);
            p.push_back({K::ghs_lock, g});
            if (pick(3) == 0) {
                p.push_back({K::ghs_lock, g});
                p.push_back({K::inc, 16 + g});
                p.push_back({K::ghs_unlock, g});
            } else {
                p.push_back({K::inc, 16 + g});
            }
            if (pick(3) == 0) p.push_back({K::delay, 1 + pick(300)});
            p.push_back({K::ghs_unlock, g});
            break;
        }
        case 8: p.push_back({K::yield}); break;
        default: p.push_back({K::delay, 1 + pick(2000)}); break;
        }
    }
    p.push_back({K::done});
    return p;
}

// Condition waits: per round r a waiter (recursion 2 on mutex m) waits for flag r, a signaller sets it and
// signals under m; the third core hammers m. Roles rotate.
std::array<Program, 3> cond_programs(uint32_t rounds, std::mt19937& rng) {
    std::array<Program, 3> p;
    for (uint32_t r = 0; r < rounds && r < kConds; ++r) {
        const uint32_t m = r % 4, waiter = r % 3, signaller = (r + 1) % 3, other = (r + 2) % 3;
        p[waiter].push_back({K::lock, m});
        p[waiter].push_back({K::lock, m});
        p[waiter].push_back({K::wait_flag, r, m});
        p[waiter].push_back({K::inc, m});
        p[waiter].push_back({K::unlock, m});
        p[waiter].push_back({K::unlock, m});
        p[signaller].push_back({K::delay, 1 + static_cast<uint32_t>(rng() % 3000)});
        p[signaller].push_back({K::lock, m});
        p[signaller].push_back({K::set_flag, r});
        p[signaller].push_back({K::signal, r});
        p[signaller].push_back({K::unlock, m});
        for (uint32_t i = 0; i < 4; ++i) {
            p[other].push_back({K::lock, m});
            p[other].push_back({K::inc, m});
            p[other].push_back({K::delay, static_cast<uint32_t>(rng() % 500)});
            p[other].push_back({K::unlock, m});
        }
    }
    for (auto& q : p) q.push_back({K::done});
    return p;
}

std::string compare(const Result& off, const Result& on) {
    if (off.stop != on.stop) return "stop differs: off " + describe(off) + " / on " + describe(on);
    if (off.data != on.data) {
        for (size_t i = 0; i < off.data.size(); ++i)
            if (off.data[i] != on.data[i]) {
                char b[96];
                std::snprintf(b, sizeof b, "guest memory differs at %08zX: %02X vs %02X", kData + i, off.data[i],
                              on.data[i]);
                return b;
            }
    }
    if (off.logs != on.logs) return "trylock results differ";
    if (off.mutexes != on.mutexes) return "mutex states differ:\n off " + off.mutexes + "\n on  " + on.mutexes;
    return {};
}

void test_diff() {
    uint64_t fast = 0, declined = 0;
    for (uint32_t seed = 1; seed <= 24; ++seed) {
        std::mt19937 rng(seed);
        std::array<Program, 3> progs;
        for (auto& p : progs) p = random_program(rng, 120 + seed * 8, 4 + seed % 12);
        const Result off = run(progs, false, 3, "diff off");
        const Result on = run(progs, true, 3, "diff on");
        test::require(off.stop.rfind("UNEXPECTED", 0) != 0, "seed " + std::to_string(seed) + ": " + describe(off));
        const std::string d = compare(off, on);
        test::require(d.empty(), "seed " + std::to_string(seed) + ": " + d);
        test::require(on.all_free && off.all_free, "seed " + std::to_string(seed) + ": all free at the end " + on.why);
        test::require(off.fast == 0, "word off: no fast op");
        fast += on.fast;
        declined += on.declined;
    }
    test::require(fast > 5000 && declined > 50, "both paths taken: fast " + std::to_string(fast) + " declined " +
                                                    std::to_string(declined));
    std::printf("diff: 24 random schedules identical (word off vs on), fast %llu, gated %llu\n",
                static_cast<unsigned long long>(fast), static_cast<unsigned long long>(declined));

    // condition waits (recursion 2 restored after the wait; contended)
    for (uint32_t seed = 1; seed <= 8; ++seed) {
        std::mt19937 rng(100 + seed);
        const auto progs = cond_programs(24, rng);
        const Result off = run(progs, false, 3, "cond off");
        const Result on = run(progs, true, 3, "cond on");
        test::require(off.stop.rfind("UNEXPECTED", 0) != 0, "cond: " + describe(off));
        const std::string d = compare(off, on);
        test::require(d.empty(), "cond seed " + std::to_string(seed) + ": " + d);
        test::require(on.all_free, "cond: all free " + on.why);
        test::require(on.fast > 0, "cond: fast ops ran");
    }
    std::printf("diff: condition waits identical\n");

    // a thread exits holding a thin mutex: the owner stays (as gated); a later trylock by main fails
    {
        std::array<Program, 3> progs;
        progs[0] = {{K::lock, 3}, {K::lock, 3}, {K::inc, 3}, {K::exit}};
        progs[1] = {{K::delay, 200000}, {K::yield}, {K::delay, 200000}, {K::trylock, 3}, {K::log_r3, 3},
                    {K::lock, 4}, {K::unlock, 4}, {K::done}};
        progs[2] = {{K::done}};
        const Result off = run(progs, false, 2, "exit off");
        const Result on = run(progs, true, 2, "exit on");
        test::require(off.stop.rfind("UNEXPECTED", 0) != 0, "exit: " + describe(off));
        const std::string d = compare(off, on);
        test::require(d.empty(), "exit: " + d);
        test::require(on.logs[1] == std::vector<uint32_t>{0}, "exit: trylock of the dead owner's mutex fails");
        char want[64];
        std::snprintf(want, sizeof want, "%x:%x/2/0[]", mutex_at(3), on.threads[0]);
        test::require(on.mutexes.find(want) != std::string::npos, "exit: owner kept " + on.mutexes);
        test::require(on.fast >= 2, "exit: the locks were thin");
    }
    std::printf("diff: thread exit keeps the owner\n");

    // control: a claim that ignores the word (gated code sees a stale owner) must be caught
    {
        mt::stale_claim_for_test() = true;
        std::string caught;
        for (uint32_t seed = 1; seed <= 6 && caught.empty(); ++seed) {
            std::mt19937 rng(seed);
            std::array<Program, 3> progs;
            for (auto& p : progs) p = random_program(rng, 120, 4);
            const Result off = run(progs, false, 3, "stale off");
            Result on;
            try {
                on = run(progs, true, 3, "stale on");
            } catch (const std::exception& e) {
                caught = std::string("threw: ") + e.what();
                break;
            }
            caught = compare(off, on);
            if (caught.empty() && !on.all_free) caught = "not free: " + on.why;
        }
        mt::stale_claim_for_test() = false;
        test::require(!caught.empty(), "control stale_claim not caught");
        std::printf("control stale_claim caught: %s\n", caught.substr(0, 100).c_str());
    }
}

// Save-state path: thin words synced into the MutexStates on save, rebuilt from them on load.
void test_savestate() {
    mt::set_override(1);
    ExecutionImage image = make_image();
    auto machine = std::make_unique<Machine>(image);
    auto& co = machine->coreinit();
    co.init_mutex(mutex_at(1), 0);
    co.init_mutex(mutex_at(2), 0);
    test::require(co.thin_word(mutex_at(1)) == 0, "fresh mutex: thin, free");
    Access::set_state(co, mutex_at(1), 0x1234, 3);  // a loaded state: owned
    Access::rebuild(co);
    test::require(co.thin_word(mutex_at(1)) == mt::pack(0x1234, 3), "rebuild: word from the loaded state");
    test::require(co.thin_word(mutex_at(2)) == 0, "rebuild: free mutex thin");
    test::require(Access::mutexes(co).find("1234/3/0") != std::string::npos, "save sync: owner / count");
    mt::set_override(-1);
    std::printf("savestate ok\n");
}

// nxmtxfix: the per-thread thin lock log (YieldPark on_lock, host-only) does not outlive its thread's
// incarnation: a revived thread (same address, OSRunThread on a moribund thread) and a loaded state start empty.
void test_thread_log() {
    mt::set_override(1);
    ExecutionImage image = make_image();
    auto machine = std::make_unique<Machine>(image);
    const uint32_t main_thread = machine->main_thread_address(), worker = abi::kDefaultThreadCore0;
    machine->executor().register_hle(imp(iDone), [&](CPUContext&, GuestMemory&) {
        Machine::note_thin_lock(mutex_at(1));
        Machine::note_thin_lock(mutex_at(2));
        machine->block_current(0x7F000000);
        return HleAction::reschedule;
    });
    machine->context(main_thread).pc = imp(iDone);
    machine->context(worker).pc = imp(iDone);
    machine->resume_thread(worker);
    {
        Watchdog dog("thread log");
        (void)machine->run(1000, 64);
    }
    test::require(machine->thin_lock_count(worker) == 2 && machine->thin_lock_count(main_thread) == 2,
                  "both threads logged two thin locks");
    machine->terminate_thread(worker);
    test::require(machine->revive_thread(worker), "revive");
    test::require(machine->thin_lock_count(worker) == 0, "revived thread: empty thin lock log");
    state::Archive out;
    machine->state_io(out);
    state::Archive in(out.buffer());
    machine->state_io(in);
    test::require(machine->thin_lock_count(main_thread) == 0, "loaded state: empty thin lock log");
    mt::set_override(-1);
    std::printf("thread log ok\n");
}

// ---------------------------------------------------------------- stress (parallel cores; TSan)
void test_stress() {
    uint64_t fast = 0, declined = 0;
    for (uint32_t seed = 1; seed <= 12; ++seed) {
        std::mt19937 rng(1000 + seed);
        std::array<Program, 3> progs;
        for (auto& p : progs) p = random_program(rng, 1500, 2 + seed % 6);
        const Result on = run(progs, true, 3, "stress");
        test::require(on.stop.rfind("UNEXPECTED", 0) != 0, "stress seed " + std::to_string(seed) + ": " + describe(on));
        test::require(on.all_free, "stress: all free " + on.why);
        // expected counters: every inc of the program, inc_if_tried per successful trylock
        std::array<uint32_t, 20> want{};
        for (uint32_t s = 0; s < 3; ++s) {
            size_t t = 0;
            for (const Op& op : progs[s]) {
                if (op.k == K::inc) ++want[op.a];
                if (op.k == K::log_r3) {
                    if (on.logs[s].at(t++) != 0) ++want[op.a];
                }
            }
        }
        for (uint32_t i = 0; i < 20; ++i) {
            const uint32_t at = counter_at(i) - kData;
            const uint32_t got = uint32_t{on.data[at]} << 24 | uint32_t{on.data[at + 1]} << 16 |
                                 uint32_t{on.data[at + 2]} << 8 | on.data[at + 3];
            test::require(got == want[i], "stress seed " + std::to_string(seed) + ": counter " + std::to_string(i) +
                                              " " + std::to_string(got) + " != " + std::to_string(want[i]));
        }
        fast += on.fast;
        declined += on.declined;
    }
    for (uint32_t seed = 1; seed <= 4; ++seed) {
        std::mt19937 rng(2000 + seed);
        const Result on = run(cond_programs(24, rng), true, 3, "stress cond");
        test::require(on.stop.rfind("UNEXPECTED", 0) != 0 && on.all_free, "stress cond: " + describe(on) + on.why);
    }
    test::require(fast > 3000 && declined > 10, "stress: both paths taken: fast " + std::to_string(fast) +
                                                    " declined " + std::to_string(declined));
    std::printf("stress: counters exact, all free; fast %llu, gated %llu\n", static_cast<unsigned long long>(fast),
                static_cast<unsigned long long>(declined));
}

// ---------------------------------------------------------------- park: TaskWait / YieldPark
// Core 0: worker { lock q; pop if any; unlock q; park on key q while the queue is empty } until N consumed.
// Core 1 / 2: producers { delay; lock q; push; unlock q } N/2 times each.
std::array<Program, 3> taskwait_programs(uint32_t jobs, std::mt19937& rng, bool taskwait) {
    std::array<Program, 3> p;
    constexpr uint32_t q = 5;
    p[0] = {{K::lock, q}, {K::pop_if}, {K::unlock, q}, taskwait ? Op{K::park, q} : Op{K::yield}, {K::loop_until, 0},
            {K::done}};
    for (uint32_t s : {1u, 2u}) {
        for (uint32_t j = 0; j < jobs / 2; ++j) {
            p[s].push_back({K::delay, 2000 + static_cast<uint32_t>(rng() % 60000)});
            if (rng() % 4 == 0) p[s].push_back({K::yield});
            p[s].push_back({K::lock, q});
            p[s].push_back({K::push});
            p[s].push_back({K::unlock, q});
        }
        p[s].push_back({K::done});
    }
    return p;
}

void setup_taskwait(uint32_t jobs) {
    g_consume_target = jobs;
    char spec[160];
    std::snprintf(spec, sizeof spec, "TaskWait(rewrite=mutex_thin_test,idle=[%08X],key=%08X)", kQueue, mutex_at(5));
    g_wait_row = taskwait::parse_wait(spec);
}

uint32_t read_be(const Result& r, uint32_t address) {
    const uint32_t at = address - kData;
    return uint32_t{r.data[at]} << 24 | uint32_t{r.data[at + 1]} << 16 | uint32_t{r.data[at + 2]} << 8 | r.data[at + 3];
}

void test_park() {
    constexpr uint32_t kJobs = 200;
    setup_taskwait(kJobs);
    for (uint32_t seed = 1; seed <= 6; ++seed) {
        std::mt19937 rng(seed);
        const auto progs = taskwait_programs(kJobs, rng, true);
        for (bool thin : {false, true}) {
            const Result r = run(progs, thin, 3, thin ? "taskwait on" : "taskwait off", 4'000'000'000);
            test::require(r.stop.rfind("UNEXPECTED", 0) != 0,
                          std::string("taskwait ") + (thin ? "on" : "off") + " seed " + std::to_string(seed) + ": " +
                              describe(r) + " consumed " + std::to_string(read_be(r, kConsumed)));
            test::require(read_be(r, kConsumed) == kJobs && r.all_free, "taskwait: every job consumed, all free");
            if (thin) test::require(r.fast > 0, "taskwait: fast ops ran");
        }
    }
    std::printf("park: TaskWait no lost wake-up (6 schedules, off and on)\n");
    // YieldPark event mode (NWIIU_YIELD_PARK_EVENT=1 in the environment): a polling worker
    if (std::getenv("NWIIU_YIELD_PARK_EVENT") != nullptr) {
        uint64_t early_on = 0, early_off = 0;
        for (uint32_t seed = 1; seed <= 4; ++seed) {
            std::mt19937 rng(50 + seed);
            const auto progs = taskwait_programs(kJobs, rng, false);
            for (bool thin : {false, true}) {
                const uint64_t e0 = yield_park_global_stats().early_wakes;
                const Result r = run(progs, thin, 3, thin ? "yieldpark on" : "yieldpark off", 4'000'000'000);
                test::require(r.stop.rfind("UNEXPECTED", 0) != 0 && read_be(r, kConsumed) == kJobs && r.all_free,
                              std::string("yieldpark ") + (thin ? "on: " : "off: ") + describe(r));
                (thin ? early_on : early_off) += yield_park_global_stats().early_wakes - e0;
                if (thin) test::require(r.fast > 0, "yieldpark: fast ops ran");
            }
        }
        std::printf("park: YieldPark event mode ok, early wakes off %llu / on %llu\n",
                    static_cast<unsigned long long>(early_off), static_cast<unsigned long long>(early_on));
        test::require(early_on > 0, "yieldpark: fast locks reach the wait set (early wakes with the word on)");
    }
}

// Negative control: without the pin a fast unlock skips the parked worker's wake; the watchdog (scheduler
// deadlock with jobs left) must catch it on some schedule.
void test_lost() {
    constexpr uint32_t kJobs = 200;
    setup_taskwait(kJobs);
    mt::ignore_pin_for_test() = true;
    bool caught = false;
    for (uint32_t seed = 1; seed <= 6 && !caught; ++seed) {
        std::mt19937 rng(seed);
        const Result r = run(taskwait_programs(kJobs, rng, true), true, 3, "lost", 4'000'000'000);
        if (r.stop.rfind("UNEXPECTED", 0) == 0 || read_be(r, kConsumed) != kJobs) {
            caught = true;
            std::printf("control lost wake-up caught (seed %u): %s consumed %u of %u\n", seed, describe(r).c_str(),
                        read_be(r, kConsumed), kJobs);
        }
    }
    mt::ignore_pin_for_test() = false;
    test::require(caught, "negative control: a lost wake-up was not caught");
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    const std::string cores = argc > 2 ? argv[2] : (mode == "stress" ? "3" : "1");
    setenv("NWIIU_GUEST_CORES", cores.c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
    if (mode == "unit") test_unit();
    if (mode == "unit") test_savestate();
    if (mode == "unit") test_thread_log();
    if (mode == "diff") test_diff();
    if (mode == "stress") test_stress();
    if (mode == "park") test_park();
    if (mode == "lost") test_lost();
    std::printf("mutex_thin_test %s (cores %s) ok\n", mode.c_str(), cores.c_str());
    return 0;
}

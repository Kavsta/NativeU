// nxpark (2026-12-23): NWIIU_YIELD_PARK_EVENT (event-driven yield park) and NWIIU_SUSPEND_WAIT
// (OSIsThreadSuspended spin-join park) on a real Machine with synthetic guest threads on the three Cafe cores,
// through the real coreinit handlers. Run as `park_wait_test <mode>`: 1 = cooperative, 2 / 3 = parallel cores.
//   suspend join   : no lost wake-ups (every park ends by the target's change, never by the timeout), exact order;
//   suspend timeout: a target that never suspends cannot deadlock the poller (the timeout ends each park);
//   yield event    : a flag published with OSSignalEvent (no mutex) wakes the parked poller before its timeout;
//   shutdown       : park_release_all wakes every parked poller and nothing parks afterwards (ShutdownGuard).
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/machine.h"
#include "runtime/suspend_wait.h"
#include "runtime/yield_park.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
using nwii::runtime::CafeCoreinit;
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
using nwii::runtime::SuspendWait;
using nwii::runtime::YieldPark;
namespace abi = nwii::runtime::abi;

constexpr uint32_t kProg = 0x02000000;     // per-core programs at kProg + core * 0x100
constexpr uint32_t kImports = 0x02100000;  // unmapped import stubs (within bl range)
constexpr uint32_t kLock = kImports + 0x00, kUnlock = kImports + 0x04, kDone = kImports + 0x08,
                   kIsSusp = kImports + 0x0C, kSuspend = kImports + 0x10, kResume = kImports + 0x14,
                   kSignal = kImports + 0x18, kYield = kImports + 0x1C, kMark = kImports + 0x20,
                   kRelease = kImports + 0x24;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kMutex = kData + 0x000, kCounter = kData + 0x100, kFlag = kData + 0x180,
                   kEvent = kData + 0x200, kBlock = kData + 0x800, kLog = kData + 0x1000;
constexpr uint32_t kT0 = abi::kDefaultThreadCore0, kT2 = abi::kDefaultThreadCore2;
constexpr uint64_t kTicksPerMs = abi::kBusClockSpeed / 4 / 1000;

constexpr uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return op << 26 | rt << 21 | ra << 16 | (static_cast<uint32_t>(d) & 0xFFFF);
}
constexpr uint32_t lwz(uint32_t rt, int32_t d, uint32_t ra) { return d_form(32, rt, ra, d); }
constexpr uint32_t stw(uint32_t rs, int32_t d, uint32_t ra) { return d_form(36, rs, ra, d); }
constexpr uint32_t addi(uint32_t rt, uint32_t ra, int32_t v) { return d_form(14, rt, ra, v); }
constexpr uint32_t addis(uint32_t rt, uint32_t ra, int32_t v) { return d_form(15, rt, ra, v); }
constexpr uint32_t addic_dot(uint32_t rt, uint32_t ra, int32_t v) { return d_form(13, rt, ra, v); }
constexpr uint32_t cmpwi(uint32_t ra, int32_t v) { return d_form(11, 0, ra, v); }
constexpr uint32_t mr(uint32_t ra, uint32_t rs) { return 31u << 26 | rs << 21 | ra << 16 | rs << 11 | 444u << 1; }

struct Asm {
    uint32_t base;
    std::vector<uint32_t> words;
    uint32_t here() const { return base + static_cast<uint32_t>(words.size()) * 4; }
    void op(uint32_t w) { words.push_back(w); }
    void bl(uint32_t to) { op(18u << 26 | ((to - here()) & 0x03FFFFFC) | 1); }
    void b(uint32_t to) { op(18u << 26 | ((to - here()) & 0x03FFFFFC)); }
    void bne(uint32_t to) { op(16u << 26 | 4u << 21 | 2u << 16 | ((to - here()) & 0xFFFC)); }
    void beq(uint32_t to) { op(16u << 26 | 12u << 21 | 2u << 16 | ((to - here()) & 0xFFFC)); }
    // forward branch placeholder; patch(at, to, eq) fills it in
    uint32_t hole() { op(0); return here() - 4; }
    void patch(uint32_t at, uint32_t to, bool eq) {
        words[(at - base) / 4] = 16u << 26 | (eq ? 12u : 4u) << 21 | 2u << 16 | ((to - at) & 0xFFFC);
    }
    // r20 = n (<= 0x7FFF * 0x10000), count down to zero
    void delay(uint32_t n) {
        op(addis(20, 0, static_cast<int32_t>(n >> 16)));
        op(addi(20, 20, 0));
        if ((n & 0xFFFF) != 0) {
            // add the low half in two steps to stay inside a signed 16-bit immediate
            op(addi(20, 20, static_cast<int32_t>((n & 0xFFFF) / 2)));
            op(addi(20, 20, static_cast<int32_t>((n & 0xFFFF) - (n & 0xFFFF) / 2)));
        }
        const uint32_t loop = here();
        op(addic_dot(20, 20, -1));
        bne(loop);
    }
    void map(ExecutionImage& image) const {
        std::vector<uint8_t> bytes;
        for (uint32_t w : words)
            for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
        bytes.resize(0x100, 0);
        test::require(words.size() <= 0x40, "program fits its 256-byte slot");
        image.memory.map(base, 0x100, {true, false, true}, bytes);
    }
};

ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(kData, 0x10000, {true, true, false});
    image.imports.emplace(kLock, ImportTarget{"coreinit", "OSLockMutex"});
    image.imports.emplace(kUnlock, ImportTarget{"coreinit", "OSUnlockMutex"});
    image.imports.emplace(kIsSusp, ImportTarget{"coreinit", "OSIsThreadSuspended"});
    image.imports.emplace(kSuspend, ImportTarget{"coreinit", "OSSuspendThread"});
    image.imports.emplace(kResume, ImportTarget{"coreinit", "OSResumeThread"});
    image.imports.emplace(kSignal, ImportTarget{"coreinit", "OSSignalEvent"});
    image.imports.emplace(kYield, ImportTarget{"coreinit", "OSYieldThread"});
    image.imports.emplace(kDone, ImportTarget{"test", "Done"});
    image.imports.emplace(kMark, ImportTarget{"test", "Mark"});
    image.imports.emplace(kRelease, ImportTarget{"test", "Release"});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    return image;
}

constexpr uint32_t kThreadOfCore[3] = {kT0, 0 /* main */, kT2};

struct Rig {
    ExecutionImage image = make_image();
    std::unique_ptr<Machine> machine;
    std::atomic<uint32_t> done{0};
    std::vector<std::pair<uint32_t, uint64_t>> marks;  // (r3, guest ticks)

    void start(const std::array<Asm, 3>& programs, const std::array<std::array<uint32_t, 32>, 3>& regs) {
        for (const auto& p : programs) p.map(image);
        machine = std::make_unique<Machine>(image);
        machine->executor().register_hle(kDone, [this](CPUContext&, GuestMemory&) {
            machine->block_current(kBlock + 4 * done.fetch_add(1));
            return HleAction::reschedule;
        });
        machine->executor().register_hle(kMark, [this](CPUContext& cpu, GuestMemory&) {
            marks.emplace_back(cpu.gpr[3], machine->current_time_ticks());
            return HleAction::return_to_lr;
        });
        for (uint32_t core = 0; core < 3; ++core) {
            const uint32_t thread = core == 1 ? machine->main_thread_address() : kThreadOfCore[core];
            auto& cpu = machine->context(thread);
            cpu.pc = programs[core].base;
            for (uint32_t r = 3; r < 32; ++r)
                if (regs[core][r] != 0) cpu.gpr[r] = regs[core][r];
            machine->set_thread_affinity(thread, static_cast<uint8_t>(1u << core));
            if (core != 1) machine->resume_thread(thread);
        }
    }
    void run(const char* what) {
        const auto stop = machine->run(2'000'000'000, 64);
        if (stop.category != StopCategory::deadlock || done.load() != 3) {
            std::fprintf(stderr, "%s: stop=%s done=%u\n", what, stop.reason.c_str(), done.load());
            machine->dump_threads(std::cerr);
        }
        test::require(stop.category == StopCategory::deadlock && done.load() == 3,
                      std::string(what) + ": all three cores finish (stop: " + stop.reason + ")");
    }
    uint64_t mark(uint32_t id) const {
        for (const auto& [m, t] : marks)
            if (m == id) return t;
        test::require(false, "mark recorded");
        return 0;
    }
};

uint32_t g_mode = 1;

// Main (core 1) resumes T0 and spin-joins on OSIsThreadSuspended(T0) N times; T0 does a little work, counts, and
// suspends itself. Every park must end by the change wake (no timeouts = no lost wake-up) and main must see the
// counts in order 1..N.
void test_suspend_join() {
    constexpr uint32_t kRounds = 64;
    const SuspendWait::Stats before = CafeCoreinit::suspend_wait()->stats();
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    {
        auto& a = progs[0];  // T0: work, count, suspend self; after the last resume: done
        const uint32_t loop = a.here();
        a.delay(300);
        a.op(lwz(5, 0, 29));
        a.op(addi(5, 5, 1));
        a.op(stw(5, 0, 29));
        a.op(mr(3, 28));
        a.bl(kSuspend);
        a.op(addic_dot(31, 31, -1));
        a.bne(loop);
        a.b(kDone);
        regs[0][28] = kT0;
        regs[0][29] = kCounter;
        regs[0][31] = kRounds;
    }
    {
        auto& a = progs[1];  // main: join, log the count, resume
        const uint32_t loop = a.here();
        const uint32_t spin = a.here();
        a.op(mr(3, 28));
        a.bl(kIsSusp);
        a.op(cmpwi(3, 0));
        a.beq(spin);
        a.op(lwz(5, 0, 29));
        a.op(stw(5, 0, 23));
        a.op(addi(23, 23, 4));
        a.op(mr(3, 28));
        a.bl(kResume);
        a.op(addic_dot(31, 31, -1));
        a.bne(loop);
        a.b(kDone);
        regs[1][23] = kLog;
        regs[1][28] = kT0;
        regs[1][29] = kCounter;
        regs[1][31] = kRounds;
    }
    progs[2].b(kDone);
    rig.start(progs, regs);
    rig.image.memory.write32(kCounter, 0, 0);
    rig.run("suspend join");
    const SuspendWait::Stats after = CafeCoreinit::suspend_wait()->stats();
    std::printf("suspend join: polls %llu, parks %llu, change wakes %llu, timeouts %llu\n",
                static_cast<unsigned long long>(after.polls - before.polls),
                static_cast<unsigned long long>(after.parks - before.parks),
                static_cast<unsigned long long>(after.change_wakes - before.change_wakes),
                static_cast<unsigned long long>(after.timeouts - before.timeouts));
    test::require(rig.image.memory.read32(kCounter, 0) == kRounds, "suspend join: T0 ran every round");
    for (uint32_t i = 0; i < kRounds; ++i)
        test::require(rig.image.memory.read32(kLog + 4 * i, 0) == i + 1,
                      "suspend join: main sees round i's count exactly after join i (order)");
    if (g_mode == 1) {
        // cooperative: main spins until T0 gets the core, so it must park every round
        test::require(after.parks - before.parks >= kRounds, "suspend join: main parked each round");
        test::require(after.change_wakes - before.change_wakes >= kRounds, "suspend join: every park ended by a change");
    } else {
        test::require(after.parks >= before.parks, "suspend join: stats monotonic");
    }
    test::require(after.timeouts == before.timeouts, "suspend join: no park ended by the timeout (no lost wake-up)");
}

// Main polls OSIsThreadSuspended(T2) (never suspends) or a flag T2 sets after a long run of its own. The timeout
// must end each park; without it the run would stop with main asleep forever.
void test_suspend_timeout() {
    const SuspendWait::Stats before = CafeCoreinit::suspend_wait()->stats();
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    progs[0].b(kDone);
    {
        auto& a = progs[1];
        const uint32_t spin = a.here();
        a.op(mr(3, 28));
        a.bl(kIsSusp);
        a.op(cmpwi(3, 0));
        const uint32_t out1 = a.hole();
        a.op(lwz(5, 0, 24));
        a.op(cmpwi(5, 0));
        a.beq(spin);
        const uint32_t out = a.here();
        a.b(kDone);
        a.patch(out1, out, false);
        regs[1][24] = kFlag;
        regs[1][28] = kT2;
    }
    {
        auto& a = progs[2];  // ~40 ms of guest work at 1 tick / instruction, then the flag
        a.delay(1'300'000);
        a.op(addi(5, 0, 1));
        a.op(stw(5, 0, 24));
        a.b(kDone);
        regs[2][24] = kFlag;
    }
    rig.start(progs, regs);
    rig.image.memory.write32(kFlag, 0, 0);
    rig.run("suspend timeout");
    const SuspendWait::Stats after = CafeCoreinit::suspend_wait()->stats();
    std::printf("suspend timeout: parks %llu, timeouts %llu\n",
                static_cast<unsigned long long>(after.parks - before.parks),
                static_cast<unsigned long long>(after.timeouts - before.timeouts));
    test::require(rig.image.memory.read32(kFlag, 0) == 1, "suspend timeout: T2 finished");
    test::require(after.parks > before.parks, "suspend timeout: main parked on the unchanged answer");
    test::require(after.timeouts > before.timeouts, "suspend timeout: the fallback timeout ended parks");
}

// T0 polls a flag under a mutex and yields (the gfl::ResAsync shape); main publishes the flag WITHOUT the mutex,
// then OSSignalEvent on an event nobody waits for. Event mode must wake the parked poller then, well before its
// (long) timeout.
void test_yield_event() {
    const YieldPark::Stats before = nwii::runtime::yield_park_global_stats();
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    {
        auto& a = progs[0];
        const uint32_t loop = a.here();
        a.op(mr(3, 30));
        a.bl(kLock);
        a.op(lwz(26, 0, 24));
        a.op(mr(3, 30));
        a.bl(kUnlock);
        a.op(addi(25, 25, 1));
        a.op(cmpwi(26, 0));
        const uint32_t to_done = a.hole();
        a.bl(kYield);
        a.b(loop);
        const uint32_t done = a.here();
        a.op(stw(25, 0, 23));
        a.op(addi(3, 0, 2));
        a.bl(kMark);
        a.b(kDone);
        a.patch(to_done, done, false);
        regs[0][23] = kCounter;
        regs[0][24] = kFlag;
        regs[0][30] = kMutex;
    }
    {
        auto& a = progs[1];
        a.delay(200'000);  // let T0 reach its park
        a.op(addi(5, 0, 1));
        a.op(stw(5, 0, 24));
        a.op(addi(3, 0, 1));
        a.bl(kMark);
        a.op(mr(3, 27));
        a.bl(kSignal);
        a.b(kDone);
        regs[1][24] = kFlag;
        regs[1][27] = kEvent;
    }
    progs[2].b(kDone);
    rig.start(progs, regs);
    rig.machine->coreinit().init_mutex(kMutex, 0);
    rig.machine->coreinit().init_event(kEvent, 0, 0, 0);  // manual reset, nobody waits
    rig.image.memory.write32(kFlag, 0, 0);
    rig.run("yield event");
    const YieldPark::Stats after = nwii::runtime::yield_park_global_stats();
    const uint64_t published = rig.mark(1), seen = rig.mark(2);
    std::printf("yield event: polls %u, parks %llu, event wakes %llu, seen %llu ticks after the publish\n",
                rig.image.memory.read32(kCounter, 0), static_cast<unsigned long long>(after.parks - before.parks),
                static_cast<unsigned long long>(after.event_wakes - before.event_wakes),
                static_cast<unsigned long long>(seen > published ? seen - published : 0));
    test::require(after.parks > before.parks, "yield event: the poll thread parked");
    if (g_mode == 1) {
        test::require(after.event_wakes > before.event_wakes, "yield event: the signal woke the parked poller");
        test::require(seen - published < 100 * kTicksPerMs, "yield event: woken by the event, not the 1 s timeout");
    }
    test::require(rig.image.memory.read32(kCounter, 0) < 2000, "yield event: no busy polling while parked");
}

// Last (the release is for good): T0 yield-polls a flag, T2 spin-joins on OSIsThreadSuspended(T0) (never true)
// or the flag. Main lets both park, then calls park_release_all (Release): nobody may stay asleep on a park
// sentinel, and no park happens afterwards.
void test_shutdown_release() {
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    {
        auto& a = progs[0];
        const uint32_t loop = a.here();
        a.op(mr(3, 30));
        a.bl(kLock);
        a.op(lwz(26, 0, 24));
        a.op(mr(3, 30));
        a.bl(kUnlock);
        a.op(cmpwi(26, 0));
        const uint32_t to_done = a.hole();
        a.bl(kYield);
        a.b(loop);
        const uint32_t done = a.here();
        a.b(kDone);
        a.patch(to_done, done, false);
        regs[0][24] = kFlag;
        regs[0][30] = kMutex;
    }
    {
        auto& a = progs[2];
        const uint32_t spin = a.here();
        a.op(mr(3, 28));
        a.bl(kIsSusp);
        a.op(lwz(5, 0, 24));
        a.op(cmpwi(5, 0));
        a.beq(spin);
        a.b(kDone);
        regs[2][24] = kFlag;
        regs[2][28] = kT0;
    }
    {
        auto& a = progs[1];
        a.delay(300'000);
        a.bl(kRelease);
        a.delay(300'000);  // both keep polling, released: no new parks
        a.op(addi(5, 0, 1));
        a.op(stw(5, 0, 24));
        a.b(kDone);
        regs[1][24] = kFlag;
    }
    rig.start(progs, regs);
    bool asleep_after = true;
    uint64_t parks_at_release = 0, waits_at_release = 0;
    rig.machine->executor().register_hle(kRelease, [&](CPUContext&, GuestMemory&) {
        rig.machine->coreinit().park_release_all();
        asleep_after = rig.machine->is_waiting_on(kT0, YieldPark::kWaitObject) ||
                       rig.machine->is_waiting_on(kT2, SuspendWait::kWaitObject);
        parks_at_release = nwii::runtime::yield_park_global_stats().parks;
        waits_at_release = CafeCoreinit::suspend_wait()->stats().parks;
        return HleAction::return_to_lr;
    });
    rig.machine->coreinit().init_mutex(kMutex, 0);
    rig.image.memory.write32(kFlag, 0, 0);
    rig.run("shutdown release");
    std::printf("shutdown release: parks before release yield %llu / suspend %llu\n",
                static_cast<unsigned long long>(parks_at_release), static_cast<unsigned long long>(waits_at_release));
    test::require(!asleep_after, "shutdown release: no thread stays asleep on a park sentinel");
    test::require(nwii::runtime::yield_park_global_stats().parks == parks_at_release,
                  "shutdown release: no yield park after the release");
    test::require(CafeCoreinit::suspend_wait()->stats().parks == waits_at_release,
                  "shutdown release: no suspend-wait park after the release");
    test::require(CafeCoreinit::suspend_wait()->released(), "shutdown release: suspend wait released");
}
}  // namespace

int main(int argc, char** argv) {
    g_mode = argc >= 2 ? static_cast<uint32_t>(std::atoi(argv[1])) : 1;
    setenv("NWIIU_GUEST_CORES", std::to_string(g_mode).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
    unsetenv("NWIIU_YIELD_PARK");
    unsetenv("NWIIU_STARVE_GUARD_MS");
    // policies are read once per process, before any Machine exists
    setenv("NWIIU_YIELD_PARK_EVENT", "1", 1);
    setenv("NWIIU_YIELD_PARK_EVENT_MS", "1000", 1);
    setenv("NWIIU_SUSPEND_WAIT", "1", 1);
    setenv("NWIIU_SUSPEND_WAIT_MS", "2", 1);
    test::require(CafeCoreinit::park_events_wanted(), "words read");
    test::require(CafeCoreinit::suspend_wait() != nullptr, "suspend wait on");
    test_suspend_join();
    test_suspend_timeout();
    test_yield_event();
    test_shutdown_release();
    std::puts("park_wait_test: ok");
    return EXIT_SUCCESS;
}

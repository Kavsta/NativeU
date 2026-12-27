// multicore (2026-12-22): NWIIU_GUEST_CORES. Pure parsing / core-map checks, a host-thread lwarx/stwcx. stress, and
// synthetic guest programs on all three Cafe cores that use the real coreinit mutex / message queue / event handlers.
// Run as `guest_cores_test <mode>` with mode 1 (cooperative), 2 or 3 (parallel host threads): every program must
// give the exact same counts in each mode; the parallel modes must also have used more than one host thread.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/counted_copy.h"
#include "runtime/gate_cost.h"
#include "runtime/guest_cores.h"
#include "runtime/guest_cores_policy.h"
#include "runtime/host_notify.h"
#include "runtime/ppc_integer_region.h"
#include "runtime/yield_park.h"
#include "runtime/machine.h"
#include "runtime/ppc_semantics.h"
#include "runtime/sched_phase.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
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
namespace gc = nwii::runtime::guestcores;

// ---- pure parts ----
void test_parse() {
    test::require(gc::host_threads_from(nullptr, nullptr) == 0, "default: cooperative");
    test::require(gc::host_threads_from("1", nullptr) == 0, "GUEST_CORES=1: cooperative");
    test::require(gc::host_threads_from("0", nullptr) == 0, "GUEST_CORES=0: cooperative");
    test::require(gc::host_threads_from("2", nullptr) == 2, "GUEST_CORES=2");
    test::require(gc::host_threads_from("3", nullptr) == 3, "GUEST_CORES=3");
    test::require(gc::host_threads_from("8", nullptr) == 3, "more than 3 -> 3");
    test::require(gc::host_threads_from("3", "0") == 3, "GUEST_CORES wins over a profile's HOST_THREADS=0");
    test::require(gc::host_threads_from("1", "3") == 0, "GUEST_CORES=1 wins over HOST_THREADS=3");
    test::require(gc::host_threads_from(nullptr, "1") == 3, "legacy HOST_THREADS=1 -> 3");
    test::require(gc::host_threads_from(nullptr, "2") == 2, "legacy HOST_THREADS=2");
    test::require(gc::host_threads_from(nullptr, "0") == 0, "legacy HOST_THREADS=0");
    test::require(gc::host_threads_from("x", "2") == 2, "malformed GUEST_CORES falls back to the legacy word");
    test::require(gc::host_threads_from("", nullptr) == 0, "empty GUEST_CORES: default");
    test::require(gc::from_guest_cores_word("3") && !gc::from_guest_cores_word(nullptr) &&
                      !gc::from_guest_cores_word("x"),
                  "render-thread rule follows the new word only");
}

void test_core_map() {
    // default: Cafe core 1 (main) -> guest core, 0 and 2 -> worker core
    test::require(gc::host_core_for(1, nullptr, 0, 2, 2) == 0 && gc::host_core_for(0, nullptr, 0, 2, 2) == 2 &&
                      gc::host_core_for(2, "", 0, 2, 2) == 2,
                  "default map keeps the render core free");
    test::require(gc::host_core_for(0, "0,1,2", 0, 2, 2) == 0 && gc::host_core_for(1, "0,1,2", 0, 2, 2) == 1 &&
                      gc::host_core_for(2, "0,1,2", 0, 2, 2) == 2,
                  "explicit core n -> core n");
    test::require(gc::host_core_for(1, "2,0,1", 0, 2, 2) == 0, "explicit permutation");
    for (const char* bad : {"0,1", "0,1,2,", "0,1,3", "a,b,c", "0;1;2", "0,1,2x"})
        test::require(gc::host_core_for(0, bad, 0, 2, 2) == -1, std::string("malformed map refused: ") + bad);
    test::require(gc::host_core_for(3, nullptr, 0, 2, 2) == -1, "Cafe core > 2 refused");
}

// ---- lwarx / stwcx. from several host threads: every increment lands exactly once ----
void test_reservation_stress() {
    constexpr uint32_t kWord = 0x02001000;
    constexpr uint32_t kPerThread = 200000;
    GuestMemory memory;
    memory.map(0x02000000, 0x2000, {true, true, false});
    memory.write32(kWord, 0, 0);
    std::atomic<uint64_t> retries{0};
    std::atomic<bool> go{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 3; ++t) {
        threads.emplace_back([&] {
            CPUContext cpu;
            cpu.gpr[3] = kWord;
            uint64_t local_retries = 0;
            while (!go.load(std::memory_order_acquire)) {}
            for (uint32_t i = 0; i < kPerThread; ++i) {
                for (;;) {
                    nwii::runtime::ppc::lwarx(cpu, memory, 4, 0, 3);
                    cpu.gpr[5] = cpu.gpr[4] + 1;
                    nwii::runtime::ppc::stwcx(cpu, memory, 5, 0, 3);
                    if ((cpu.cr[0] & 2) != 0) break;
                    ++local_retries;
                }
            }
            retries += local_retries;
        });
    }
    go.store(true, std::memory_order_release);
    for (auto& t : threads) t.join();
    test::require(memory.read32(kWord, 0) == 3 * kPerThread, "3 host threads x lwarx/stwcx. increments are exact");
    std::printf("reservation stress: %u increments, %llu stwcx. retries\n", 3 * kPerThread,
                static_cast<unsigned long long>(retries.load()));
}

// ---- synthetic guest programs on three Cafe cores ----
constexpr uint32_t kProg = 0x02000000;     // per-core programs at kProg + core * 0x100
constexpr uint32_t kImports = 0x02100000;  // unmapped import stubs (within bl range)
constexpr uint32_t kLock = kImports + 0x00, kUnlock = kImports + 0x04, kDone = kImports + 0x08;
constexpr uint32_t kSend = kImports + 0x0C, kRecv = kImports + 0x10, kWait = kImports + 0x14,
                   kSignal = kImports + 0x18, kQInit = kImports + 0x1C, kMpInitTask = kImports + 0x20,
                   kMpInitQ = kImports + 0x24, kMpEnque = kImports + 0x28, kMpStart = kImports + 0x2C,
                   kMpRun = kImports + 0x30, kMpWait = kImports + 0x34, kMark = kImports + 0x38,
                   kYield = kImports + 0x3C, kMarkCore = kImports + 0x40;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kMutex = kData + 0x000, kCounter = kData + 0x100, kQueue = kData + 0x200,
                   kQueueBuf = kData + 0x300, kMsgOut = kData + 0x400, kMsgIn = kData + 0x480,
                   kEventA = kData + 0x500, kEventB = kData + 0x540, kFlag = kData + 0x600,
                   kBlock = kData + 0x800;

constexpr uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return op << 26 | rt << 21 | ra << 16 | (static_cast<uint32_t>(d) & 0xFFFF);
}
constexpr uint32_t lwz(uint32_t rt, int32_t d, uint32_t ra) { return d_form(32, rt, ra, d); }
constexpr uint32_t stw(uint32_t rs, int32_t d, uint32_t ra) { return d_form(36, rs, ra, d); }
constexpr uint32_t addi(uint32_t rt, uint32_t ra, int32_t v) { return d_form(14, rt, ra, v); }
constexpr uint32_t addic_dot(uint32_t rt, uint32_t ra, int32_t v) { return d_form(13, rt, ra, v); }
constexpr uint32_t mr(uint32_t ra, uint32_t rs) { return 31u << 26 | rs << 21 | ra << 16 | rs << 11 | 444u << 1; }
constexpr uint32_t add(uint32_t rt, uint32_t ra, uint32_t rb) {
    return 31u << 26 | rt << 21 | ra << 16 | rb << 11 | 266u << 1;
}

struct Asm {
    uint32_t base;
    std::vector<uint32_t> words;
    uint32_t here() const { return base + static_cast<uint32_t>(words.size()) * 4; }
    void op(uint32_t w) { words.push_back(w); }
    void bl(uint32_t to) { op(18u << 26 | ((to - here()) & 0x03FFFFFC) | 1); }
    void b(uint32_t to) { op(18u << 26 | ((to - here()) & 0x03FFFFFC)); }
    void bne(uint32_t to) { op(16u << 26 | 4u << 21 | 2u << 16 | ((to - here()) & 0xFFFC)); }
    void beq(uint32_t to) { op(16u << 26 | 12u << 21 | 2u << 16 | ((to - here()) & 0xFFFC)); }
    // spin until the word at (ra) is non-zero (lwz / cmpwi / beq)
    void wait_flag(uint32_t ra) {
        const uint32_t spin = here();
        op(lwz(5, 0, ra));
        op(11u << 26 | 5u << 16);  // cmpwi cr0, r5, 0
        beq(spin);
    }
    void map(ExecutionImage& image) const {
        std::vector<uint8_t> bytes;
        for (uint32_t w : words)
            for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
        bytes.resize(0x100, 0);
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
    image.imports.emplace(kSend, ImportTarget{"coreinit", "OSSendMessage"});
    image.imports.emplace(kRecv, ImportTarget{"coreinit", "OSReceiveMessage"});
    image.imports.emplace(kWait, ImportTarget{"coreinit", "OSWaitEvent"});
    image.imports.emplace(kSignal, ImportTarget{"coreinit", "OSSignalEvent"});
    image.imports.emplace(kDone, ImportTarget{"test", "Done"});
    image.imports.emplace(kQInit, ImportTarget{"coreinit", "OSInitMessageQueue"});
    image.imports.emplace(kMpInitTask, ImportTarget{"coreinit", "MPInitTask"});
    image.imports.emplace(kMpInitQ, ImportTarget{"coreinit", "MPInitTaskQ"});
    image.imports.emplace(kMpEnque, ImportTarget{"coreinit", "MPEnqueTask"});
    image.imports.emplace(kMpStart, ImportTarget{"coreinit", "MPStartTaskQ"});
    image.imports.emplace(kMpRun, ImportTarget{"coreinit", "MPRunTasksFromTaskQ"});
    image.imports.emplace(kMpWait, ImportTarget{"coreinit", "MPWaitTaskQ"});
    image.imports.emplace(kMark, ImportTarget{"test", "Mark"});
    image.imports.emplace(kYield, ImportTarget{"coreinit", "OSYieldThread"});
    image.imports.emplace(kMarkCore, ImportTarget{"test", "MarkCore"});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});  // callback frames below the main stack
    return image;
}

constexpr uint32_t kThreadOfCore[3] = {abi::kDefaultThreadCore0, 0 /* main */, abi::kDefaultThreadCore2};

// Sets up a machine whose three default threads (core 0, main on core 1, core 2) start at their program; "Done"
// parks the calling thread for good, so the run ends with a scheduler deadlock stop once all three finished.
struct Rig {
    ExecutionImage image = make_image();
    std::unique_ptr<Machine> machine;
    std::mutex m;
    std::set<std::thread::id> host_ids;  // host threads that ran guest HLE calls
    std::atomic<uint32_t> done{0};

    void create(const std::array<Asm, 3>& programs) {
        for (const auto& p : programs) p.map(image);
        machine = std::make_unique<Machine>(image);
    }
    void start(const std::array<Asm, 3>& programs, const std::array<std::array<uint32_t, 32>, 3>& regs) {
        if (!machine) create(programs);
        machine->executor().register_hle(kDone, [this](CPUContext&, GuestMemory&) {
            note();
            machine->block_current(kBlock + 4 * done.fetch_add(1));
            return HleAction::reschedule;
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
    void note() {
        std::lock_guard<std::mutex> lock(m);
        host_ids.insert(std::this_thread::get_id());
    }
    void run(const char* what) {
        const auto stop = machine->run(400'000'000, 64);
        if (stop.category != StopCategory::deadlock || done.load() != 3) {
            std::fprintf(stderr, "%s: stop=%s done=%u counter=%u\n", what, stop.reason.c_str(), done.load(),
                         image.memory.read32(kCounter, 0));
            machine->dump_threads(std::cerr);
        }
        test::require(stop.category == StopCategory::deadlock && done.load() == 3,
                      std::string(what) + ": all three cores finish (stop: " + stop.reason + ")");
    }
};

uint32_t g_mode = 1;

void check_hosts(Rig& rig, const char* what) {
    const size_t n = rig.host_ids.size();
    std::printf("%s: %zu host thread(s) ran the guest\n", what, n);
    if (g_mode == 1) test::require(n == 1, std::string(what) + ": cooperative mode uses one host thread");
    else test::require(n >= 2, std::string(what) + ": parallel mode spreads the cores over host threads");
}

// Mutex: each core does N locked read-modify-writes of one counter (non-atomic lwz/addi/stw inside the lock).
void test_mutex_counter() {
    constexpr uint32_t kIters = 4000;
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    for (uint32_t c = 0; c < 3; ++c) {
        auto& a = progs[c];
        const uint32_t loop = a.here();
        a.op(mr(3, 30));
        a.bl(kLock);
        a.op(lwz(5, 0, 29));
        a.op(addi(5, 5, 1));
        a.op(stw(5, 0, 29));
        a.op(mr(3, 30));
        a.bl(kUnlock);
        a.op(addic_dot(31, 31, -1));
        a.bne(loop);
        a.b(kDone);
        regs[c][29] = kCounter;
        regs[c][30] = kMutex;
        regs[c][31] = kIters;
    }
    rig.start(progs, regs);
    rig.machine->coreinit().init_mutex(kMutex, 0);
    rig.image.memory.write32(kCounter, 0, 0);
    // count host threads inside the lock handler too
    rig.run("mutex");
    test::require(rig.image.memory.read32(kCounter, 0) == 3 * kIters, "mutex: 3 cores x N locked increments exact");
    check_hosts(rig, "mutex");
}

// Message queue: core 0 sends N..1 (blocking, 4-slot queue), core 2 receives and sums, core 1 also sends N..1.
void test_message_queue() {
    constexpr uint32_t kIters = 3000;
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    // core 1 initialises the queue through OSInitMessageQueue and raises a flag; cores 0 and 2 wait for it
    progs[1].op(mr(3, 30));
    progs[1].op(addi(4, 0, 0));
    progs[1].op(addi(5, 0, 4));
    progs[1].op(d_form(15, 4, 0, static_cast<int32_t>(kQueueBuf >> 16)));  // lis r4, hi(kQueueBuf)
    progs[1].op(d_form(24, 4, 4, static_cast<int32_t>(kQueueBuf & 0xFFFF)));  // ori r4, r4, lo
    progs[1].bl(kQInit);
    progs[1].op(addi(5, 0, 1));
    progs[1].op(stw(5, 0, 24));
    progs[0].wait_flag(24);
    progs[2].wait_flag(24);
    for (uint32_t c = 0; c < 3; ++c) regs[c][24] = kFlag;
    for (uint32_t c : {0u, 1u}) {  // producers
        auto& a = progs[c];
        const uint32_t loop = a.here();
        a.op(stw(31, 0, 28));   // message word 0 = counter
        a.op(mr(3, 30));
        a.op(mr(4, 28));
        a.op(addi(5, 0, 1));    // OS_MESSAGE_FLAGS_BLOCKING
        a.bl(kSend);
        a.op(addic_dot(31, 31, -1));
        a.bne(loop);
        a.b(kDone);
        regs[c][28] = kMsgOut + c * 0x20;
        regs[c][30] = kQueue;
        regs[c][31] = kIters;
    }
    {
        auto& a = progs[2];  // consumer: 2N messages
        const uint32_t loop = a.here();
        a.op(mr(3, 30));
        a.op(mr(4, 28));
        a.op(addi(5, 0, 1));
        a.bl(kRecv);
        a.op(lwz(6, 0, 28));
        a.op(add(27, 27, 6));
        a.op(stw(27, 0, 29));
        a.op(addic_dot(31, 31, -1));
        a.bne(loop);
        a.b(kDone);
        regs[2][28] = kMsgIn;
        regs[2][29] = kCounter;
        regs[2][30] = kQueue;
        regs[2][31] = 2 * kIters;
    }
    rig.start(progs, regs);
    rig.image.memory.write32(kFlag, 0, 0);
    rig.image.memory.write32(kCounter, 0, 0);
    rig.run("message queue");
    const uint32_t expect = 2 * (kIters * (kIters + 1) / 2);
    test::require(rig.image.memory.read32(kCounter, 0) == expect, "message queue: every message received once");
    check_hosts(rig, "message queue");
}

// Events: core 0 waits A / counts / signals B; core 2 signals A / waits B (auto-reset ping-pong); core 1 idles.
void test_event_ping_pong() {
    constexpr uint32_t kIters = 3000;
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    {
        auto& a = progs[0];
        const uint32_t loop = a.here();
        a.op(mr(3, 26));
        a.bl(kWait);
        a.op(lwz(5, 0, 29));
        a.op(addi(5, 5, 1));
        a.op(stw(5, 0, 29));
        a.op(mr(3, 27));
        a.bl(kSignal);
        a.op(addic_dot(31, 31, -1));
        a.bne(loop);
        a.b(kDone);
    }
    progs[1].b(kDone);
    {
        auto& a = progs[2];
        const uint32_t loop = a.here();
        a.op(mr(3, 26));
        a.bl(kSignal);
        a.op(mr(3, 27));
        a.bl(kWait);
        a.op(addic_dot(31, 31, -1));
        a.bne(loop);
        a.b(kDone);
    }
    for (uint32_t c : {0u, 2u}) {
        regs[c][26] = kEventA;
        regs[c][27] = kEventB;
        regs[c][29] = kCounter;
        regs[c][31] = kIters;
    }
    rig.start(progs, regs);
    rig.machine->coreinit().init_event(kEventA, 0, 1, 0);  // auto-reset
    rig.machine->coreinit().init_event(kEventB, 0, 1, 0);
    rig.image.memory.write32(kCounter, 0, 0);
    rig.run("event");
    test::require(rig.image.memory.read32(kCounter, 0) == kIters, "event ping-pong: N strict alternations");
    check_hosts(rig, "event");
}
// MP task queue fork-join (the gfl / sead job pattern): core 1 builds and starts a queue of N tasks, then all three
// cores call MPRunTasksFromTaskQ(q, 1); core 1 joins with MPWaitTaskQ(DONE). Each task body is guest code (a busy loop
// + one increment of its own data word + a "Mark" import that records the host thread running it).
void test_mp_task_queue() {
    constexpr uint32_t kTasksN = 60;
    constexpr uint32_t kQ = kData + 0x700, kTaskArr = kData + 0x2000, kTaskObjs = kData + 0x1000,
                       kTaskData = kData + 0x3000, kFunc = kProg + 0x300;
    Rig rig;
    std::mutex mark_m;
    std::set<std::thread::id> task_hosts;
    std::atomic<uint32_t> marks{0};
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    Asm func{kFunc};
    func.op(0x7D6802A6);  // mflr r11
    func.bl(kMark);
    func.op(0x7D6803A6);  // mtlr r11
    func.op(addi(12, 0, 20000));  // long enough that one host thread cannot drain the queue alone
    {
        const uint32_t spin = func.here();
        func.op(addic_dot(12, 12, -1));
        func.bne(spin);
    }
    func.op(lwz(5, 0, 3));
    func.op(addi(5, 5, 1));
    func.op(stw(5, 0, 3));
    func.op(addi(3, 0, 0));
    func.op(0x4E800020);  // blr
    {
        auto& a = progs[1];
        a.op(mr(3, 30));
        a.op(mr(4, 19));
        a.op(addi(5, 0, kTasksN));
        a.bl(kMpInitQ);
        const uint32_t loop = a.here();
        a.op(mr(3, 20));
        a.op(mr(4, 23));
        a.op(mr(5, 21));
        a.op(addi(6, 0, 0));
        a.bl(kMpInitTask);
        a.op(mr(3, 30));
        a.op(mr(4, 20));
        a.bl(kMpEnque);
        a.op(addi(20, 20, 0x30));
        a.op(addi(21, 21, 4));
        a.op(addic_dot(22, 22, -1));
        a.bne(loop);
        a.op(mr(3, 30));
        a.bl(kMpStart);
        a.op(addi(5, 0, 1));
        a.op(stw(5, 0, 24));
        a.op(mr(3, 30));
        a.op(addi(4, 0, 1));
        a.bl(kMpRun);
        a.op(mr(3, 30));
        a.op(addi(4, 0, 16));  // DONE
        a.bl(kMpWait);
        a.b(kDone);
    }
    for (uint32_t c : {0u, 2u}) {
        auto& a = progs[c];
        a.wait_flag(24);
        a.op(mr(3, 30));
        a.op(addi(4, 0, 1));
        a.bl(kMpRun);
        a.b(kDone);
    }
    for (uint32_t c = 0; c < 3; ++c) {
        regs[c][24] = kFlag;
        regs[c][30] = kQ;
    }
    regs[1][19] = kTaskArr;
    regs[1][20] = kTaskObjs;
    regs[1][21] = kTaskData;
    regs[1][22] = kTasksN;
    regs[1][23] = kFunc;
    func.map(rig.image);
    rig.create(progs);
    rig.machine->executor().register_hle(kMark, [&](CPUContext&, GuestMemory&) {
        {
            std::lock_guard<std::mutex> lock(mark_m);
            task_hosts.insert(std::this_thread::get_id());
        }
        ++marks;
        return HleAction::return_to_lr;
    });
    rig.start(progs, regs);
    rig.image.memory.write32(kFlag, 0, 0);
    for (uint32_t i = 0; i < kTasksN; ++i) rig.image.memory.write32(kTaskData + 4 * i, 0, 0);
    rig.run("mp task queue");
    for (uint32_t i = 0; i < kTasksN; ++i)
        test::require(rig.image.memory.read32(kTaskData + 4 * i, 0) == 1, "mp: every task ran exactly once");
    test::require(marks.load() == kTasksN, "mp: N task bodies");
    std::printf("mp task queue: %u tasks on %zu host thread(s)\n", kTasksN, task_hosts.size());
    if (g_mode == 1) test::require(task_hosts.size() == 1, "mp: cooperative mode runs tasks on one host thread");
    else test::require(task_hosts.size() >= 2, "mp: parallel mode runs task bodies on several host threads");
}

// ---- multicore2: serial fast paths with parallel cores ----
void test_fast_path_policy() {
    test::require(gc::serial_fast_paths_ok(nullptr, nullptr, nullptr), "fast paths: on by default");
    test::require(!gc::serial_fast_paths_ok("0", nullptr, nullptr), "fast paths: NWIIU_GUEST_CORES_FAST=0 turns them off");
    test::require(gc::serial_fast_paths_ok("1", "0", ""), "fast paths: watch words 0 / empty do not count");
    test::require(!gc::serial_fast_paths_ok(nullptr, "1", nullptr), "fast paths: off with NWIIU_SO_GUEST_SYNC");
    test::require(!gc::serial_fast_paths_ok(nullptr, nullptr, "1"), "fast paths: off with NWIIU_SO_AUDIT");
    test::require(gc::shard_host_threads_word(3, true) == 0 && gc::shard_host_threads_word(2, true) == 0,
                  "shard word 0 = fast paths on");
    test::require(gc::shard_host_threads_word(3, false) == 3 && gc::shard_host_threads_word(0, false) == 0,
                  "shard word = host threads when the fast paths must stay off");
}

// Machine exports the shard word before any shard code runs; the shard headers then keep their fast paths.
void test_fast_path_export() {
    auto image = make_image();
    Machine machine(image);
    const char* word = std::getenv("NWIIU_HOST_THREADS");
    test::require(word != nullptr && std::strcmp(word, "0") == 0, "Machine exports NWIIU_HOST_THREADS=0 in every mode");
    test::require(machine.host_thread_count() == (g_mode == 1 ? 0u : g_mode), "scheduler threads follow the mode");
    test::require(nwii::runtime::ppc::integer_region::enabled(), "integer regions stay on");
}

// Integer-region stores/loads and counted copies from three host threads on their own pages, while a fourth
// thread maps new (partly shared) pages next door and touches fresh ones. A probe of an already touched, fully
// mapped page must never fail, and every byte must land exactly once.
void test_fast_paths_parallel_stress() {
    using nwii::runtime::GmemMode;
    namespace ir = nwii::runtime::ppc::integer_region;
    GuestMemory memory(GmemMode::fast);
    constexpr uint32_t kBase = 0x30000000, kPer = 0x10000;  // 64 KiB per worker
    memory.map(kBase, 3 * kPer, {true, true, false});
    for (uint32_t a = kBase; a < kBase + 3 * kPer; a += 0x1000) memory.write32(a, 0, 0);  // touch: fast bits
    std::atomic<bool> go{false}, stop{false};
    std::atomic<uint64_t> probe_miss{0}, bad{0}, copies{0};
    std::vector<std::thread> threads;
    for (uint32_t t = 0; t < 3; ++t) {
        threads.emplace_back([&, t] {
            CPUContext cpu;
            const uint32_t words = kBase + t * kPer;       // 0x1000 bytes of words
            const uint32_t src = words + 0x4000, dst = words + 0x8000;
            while (!go.load(std::memory_order_acquire)) {}
            for (uint32_t round = 0; round < 400; ++round) {
                for (uint32_t i = 0; i < 0x400; ++i) {
                    const uint32_t value = round * 0x10000u + i + t;
                    cpu.gpr[3] = words;
                    cpu.gpr[4] = value;
                    auto* w = ir::probe<false, true>(cpu, memory, cpu.gpr[3], static_cast<int32_t>(i * 4), 4);
                    if (w == nullptr) { ++probe_miss; continue; }
                    ir::transfer<36>(cpu, 4, w);
                    const auto* r = ir::probe<true, false>(cpu, memory, cpu.gpr[3], static_cast<int32_t>(i * 4), 4);
                    if (r == nullptr) { ++probe_miss; continue; }
                    ir::transfer<32>(cpu, 5, r);
                    if (cpu.gpr[5] != value) ++bad;
                }
                // counted copy: 256 bytes src -> dst after the first scalar iteration (lbzu/stbu/bdnz shape)
                for (uint32_t i = 0; i < 257; ++i) memory.write8(src + i, static_cast<uint8_t>(round + i + t), 0);
                cpu.gpr[6] = src;      // rS: last byte read (the scalar iteration copied src[0])
                cpu.gpr[7] = dst;      // rD
                memory.write8(dst, memory.read8(src, 0), 0);
                cpu.ctr = 256;
                cpu.instruction_count = 0;
                cpu.native_instruction_endpoint = 1u << 20;
                cpu.pc = 0x1000;
                if (nwii::runtime::counted_copy(cpu, memory, 5, 6, 7)) {
                    ++copies;
                    for (uint32_t i = 0; i < 257; ++i)
                        if (memory.read8(dst + i, 0) != static_cast<uint8_t>(round + i + t)) ++bad;
                    if (cpu.ctr != 0 || cpu.gpr[6] != src + 256 || cpu.gpr[7] != dst + 256) ++bad;
                } else {
                    ++probe_miss;
                }
            }
        });
    }
    std::thread mapper([&] {
        while (!go.load(std::memory_order_acquire)) {}
        uint32_t next = kBase + 3 * kPer;
        while (!stop.load(std::memory_order_acquire) && next < kBase + 3 * kPer + 0x200000) {
            // two half-page maps share an edge page (partial-page path + merge), then a full page; touch both
            memory.map(next, 0x800, {true, true, false});
            memory.map(next + 0x800, 0x800, {true, true, false});
            memory.map(next + 0x1000, 0x1000, {true, true, false});
            memory.write32(next + 0x1000, next, 0);
            if (memory.read32(next + 0x1000, 0) != next) ++bad;
            next += 0x2000;
        }
    });
    go.store(true, std::memory_order_release);
    for (auto& th : threads) th.join();
    stop.store(true, std::memory_order_release);
    mapper.join();
    std::printf("fast paths stress: probe misses %llu, bad %llu, counted copies %llu\n",
                static_cast<unsigned long long>(probe_miss.load()), static_cast<unsigned long long>(bad.load()),
                static_cast<unsigned long long>(copies.load()));
    test::require(bad.load() == 0, "fast paths stress: every region / copy byte exact");
    test::require(probe_miss.load() == 0, "fast paths stress: a touched full page never loses its fast bits");
    test::require(copies.load() == 3 * 400, "fast paths stress: every counted copy took the bulk path");
}

// ---- multicore2: YIELD_PARK with parallel cores ----
// Core 1 (main) polls a flag under a mutex and yields (Yoshi's 14753FA8 shape); core 0 does K locked increments
// with a delay loop between them, then raises the flag under the mutex; core 2 is idle. The poller must park
// (policy on in every mode) and still see the flag; the counter is exact.
void test_yield_park() {
    constexpr uint32_t kIters = 300;
    const auto before = nwii::runtime::yield_park_global_stats();
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    {
        auto& a = progs[1];  // poller
        const uint32_t loop = a.here();
        a.op(mr(3, 30));
        a.bl(kLock);
        a.op(lwz(26, 0, 24));
        a.op(mr(3, 30));
        a.bl(kUnlock);
        a.op(addi(25, 25, 1));
        a.op(11u << 26 | 26u << 16);  // cmpwi cr0, r26, 0
        const uint32_t to_done = a.here();
        a.op(0);  // patched: bne done
        a.bl(kYield);
        a.b(loop);
        const uint32_t done = a.here();
        a.op(stw(25, 0, 23));
        a.b(kDone);
        a.words[(to_done - a.base) / 4] = 16u << 26 | 4u << 21 | 2u << 16 | ((done - to_done) & 0xFFFC);
        regs[1][23] = kCounter + 4;
        regs[1][24] = kFlag;
        regs[1][25] = 0;
        regs[1][30] = kMutex;
    }
    {
        auto& a = progs[0];  // producer
        const uint32_t loop = a.here();
        a.op(mr(3, 30));
        a.bl(kLock);
        a.op(lwz(5, 0, 29));
        a.op(addi(5, 5, 1));
        a.op(stw(5, 0, 29));
        a.op(mr(3, 30));
        a.bl(kUnlock);
        a.op(addi(20, 0, 2000));  // delay loop
        const uint32_t delay = a.here();
        a.op(addic_dot(20, 20, -1));
        a.bne(delay);
        a.op(addic_dot(31, 31, -1));
        a.bne(loop);
        a.op(mr(3, 30));
        a.bl(kLock);
        a.op(addi(5, 0, 1));
        a.op(stw(5, 0, 24));
        a.op(mr(3, 30));
        a.bl(kUnlock);
        a.b(kDone);
        regs[0][24] = kFlag;
        regs[0][29] = kCounter;
        regs[0][30] = kMutex;
        regs[0][31] = kIters;
    }
    progs[2].b(kDone);
    rig.start(progs, regs);
    rig.machine->coreinit().init_mutex(kMutex, 0);
    rig.image.memory.write32(kCounter, 0, 0);
    rig.image.memory.write32(kCounter + 4, 0, 0);
    rig.image.memory.write32(kFlag, 0, 0);
    rig.run("yield park");
    const auto after = nwii::runtime::yield_park_global_stats();
    const uint32_t polls = rig.image.memory.read32(kCounter + 4, 0);
    std::printf("yield park: polls %u, parks %llu, early wakes %llu, yields %llu\n", polls,
                static_cast<unsigned long long>(after.parks - before.parks),
                static_cast<unsigned long long>(after.early_wakes - before.early_wakes),
                static_cast<unsigned long long>(after.yields - before.yields));
    test::require(rig.image.memory.read32(kCounter, 0) == kIters, "yield park: producer increments exact");
    test::require(polls > 0, "yield park: the poller saw the flag");
    test::require(after.parks > before.parks, "yield park: the poll thread parked");
    check_hosts(rig, "yield park");
}


// ---- multicore2: targeted wake-ups ----
void test_host_notify() {
    namespace hn = nwii::runtime::hostnotify;
    test::require(hn::cores_of(0x2, 0xFF) == 0x2 && hn::cores_of(0x7, 1) == 0x2 && hn::cores_of(0, 0xFF) == hn::kAll,
                  "notify: pinned core wins, else affinity, empty affinity = any");
    const uint8_t cores3[3] = {0x1, 0x2, 0x4};
    const bool idle_all[3] = {true, true, true};
    const bool idle_02[3] = {true, false, true};
    test::require(hn::workers_to_wake(cores3, idle_all, 3, 0x2) == 0x2, "notify: core-1 thread wakes worker 1 only");
    test::require(hn::workers_to_wake(cores3, idle_02, 3, 0x2) == 0, "notify: busy worker is not woken");
    test::require(hn::workers_to_wake(cores3, idle_all, 3, 0x5) == 0x5, "notify: core 0|2 thread wakes workers 0 and 2");
    const uint8_t cores2[2] = {0x5, 0x2};  // GUEST_CORES=2: worker 0 serves cores 0+2, worker 1 serves core 1
    test::require(hn::workers_to_wake(cores2, idle_all, 2, 0x4) == 0x1, "notify: 2 workers, core 2 -> worker 0");
    test::require(hn::workers_to_wake(cores3, idle_all, 3, hn::kAll) == 0x7, "notify: all");
}

// ---- nxbootmc: NWIIU_THREAD_CORE / NWIIU_NX_WORKER_CORE ----
void test_thread_core_parse() {
    const auto v = gc::parse_thread_cores("14753FA8:0,bad,01002000:2,0:1,12345678:3,ABCDEF00:1");
    test::require(v.size() == 3 && v[0].first == 0x14753FA8u && v[0].second == 0 && v[1].first == 0x01002000u &&
                      v[1].second == 2 && v[2].first == 0xABCDEF00u && v[2].second == 1,
                  "thread core: valid entries kept, malformed / core > 2 / thread 0 skipped");
    test::require(gc::parse_thread_cores(nullptr).empty() && gc::parse_thread_cores("").empty(), "thread core: off");
    const auto w = gc::worker_core_words("14753FA8:1", 0, 2);
    test::require(w.ok && w.thread_core == "14753FA8:0" && w.cafe_cores == "1,0,1", "worker core: words");
    test::require(!gc::worker_core_words("14753FA8:0", 0, 2).ok, "worker core: refuses the guest's own core");
    {   // pmload: @<entry>:<host core> -> an entry= THREAD_CORE rule
        const auto e = gc::worker_core_words("@02119EC8:2", 0, 2);
        test::require(e.ok && e.thread_core == "entry=02119EC8:0" && e.cafe_cores == "2,0,2", "worker core: @entry form");
        test::require(!gc::worker_core_words("@:2", 0, 2).ok && !gc::worker_core_words("@0:2", 0, 2).ok, "worker core: bad @entry");
        const auto rules = gc::parse_thread_core_rules(e.thread_core.c_str());
        test::require(rules.size() == 1 && gc::match_thread_core(rules, 0x4D965B28, 0x02119EC8, nullptr) == 0 &&
                          gc::match_thread_core(rules, 0x4D965B28, 0x02119EC4, nullptr) < 0,
                      "worker core: @entry rule matches by entry, any address");
    }
    test::require(!gc::worker_core_words("14753FA8:3", 0, 2).ok && !gc::worker_core_words("x:1", 0, 2).ok &&
                      !gc::worker_core_words("14753FA8", 0, 2).ok,
                  "worker core: malformed refused");
}

// The default core-2 thread is moved to Cafe core 0 by NWIIU_THREAD_CORE (set in main): its code must run there.
// nximport: the same word also holds name=nxi::TestThread:2; the core-0 default thread gets that name (OSThread
// +0x5C0) here only, so it must run on Cafe core 2.
void test_thread_core_override() {
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    progs[0].bl(kMarkCore);
    progs[0].b(kDone);
    progs[1].b(kDone);
    progs[2].bl(kMarkCore);
    progs[2].b(kDone);
    rig.create(progs);
    constexpr uint32_t kName = kData + 0xFF00;
    const char* name = "nxi::TestThread";
    for (uint32_t i = 0; i <= std::strlen(name); ++i) rig.image.memory.write8(kName + i, static_cast<uint8_t>(name[i]), 0);
    rig.image.memory.write32(abi::kDefaultThreadCore0 + abi::kOsThreadNameOffset, kName, 0);
    std::atomic<uint32_t> seen{99}, seen_named{99};
    rig.machine->executor().register_hle(kMarkCore, [&](CPUContext&, GuestMemory&) {
        (rig.machine->current_thread_address() == abi::kDefaultThreadCore0 ? seen_named : seen) =
            rig.machine->current_core_id();
        return HleAction::return_to_lr;
    });
    rig.start(progs, regs);
    rig.run("thread core");
    std::printf("thread core: core-2 thread ran on Cafe core %u, named core-0 thread on %u\n", seen.load(),
                seen_named.load());
    test::require(seen.load() == 0, "thread core: the overridden thread runs on its new Cafe core");
    test::require(seen_named.load() == 2, "thread core: the thread matched by name runs on its new Cafe core");
}

// nximport: name / entry rules, the merge with NWIIU_NX_WORKER_CORE.
// maccores NWIIU_WORKER_THREAD: generic worker-thread word -> THREAD_CORE rule (Cafe core 0), parsed back by the rules
void test_worker_thread_words() {
    auto w = gc::worker_thread_words("14753fa8");
    test::require(w.ok && w.thread_core == "14753FA8:0", "worker thread: address -> " + w.thread_core);
    w = gc::worker_thread_words("@02C30E84");
    test::require(w.ok && w.thread_core == "entry=02C30E84:0", "worker thread: entry");
    w = gc::worker_thread_words("name=nw::snd::SoundThread");
    test::require(w.ok && w.thread_core == "name=nw::snd::SoundThread:0", "worker thread: C++ name");
    for (const char* bad : {"", "0", "zz", "123456789", "14753FA8:2", "@", "name=", "name=a,b"})
        test::require(!gc::worker_thread_words(bad).ok, std::string{"worker thread malformed: "} + bad);
    test::require(!gc::worker_thread_words(nullptr).ok, "worker thread: unset");
    const auto rules = gc::parse_thread_core_rules(
        gc::merge_thread_core("name=nw::snd::SoundThread:2", gc::worker_thread_words("14753FA8").thread_core).c_str());
    test::require(rules.size() == 2 && gc::match_thread_core(rules, 0x14753FA8u, 0, nullptr) == 0,
                  "worker thread rule merges into an existing THREAD_CORE and matches");
    test::require(gc::merge_thread_core("14753FA8:2", "14753FA8:0") == "14753FA8:2", "existing rule wins");
}

void test_thread_core_rules() {
    const auto r = gc::parse_thread_core_rules(
        "14753FA8:0,name=nw::snd::SoundThread:2,entry=02C30E84:1,bad,name=:1,entry=zz:1,name=x:3,0:1,name=a,b:1");
    test::require(r.size() == 4, "rules: 3 valid + 'b:1' (the comma splits name=a,b) = " + std::to_string(r.size()));
    test::require(r[0].kind == gc::ThreadCoreRule::address && r[0].value == 0x14753FA8u && r[0].core == 0, "rule 0");
    test::require(r[1].kind == gc::ThreadCoreRule::name && r[1].text == "nw::snd::SoundThread" && r[1].core == 2,
                  "rule 1: last ':' separates the core");
    test::require(r[2].kind == gc::ThreadCoreRule::entry && r[2].value == 0x02C30E84u && r[2].core == 1, "rule 2");
    test::require(gc::match_thread_core(r, 0x14753FA8u, 0, nullptr) == 0, "match address");
    test::require(gc::match_thread_core(r, 0x102FFBC0u, 0x02CB0000u, "nw::snd::SoundThread") == 2, "match name");
    test::require(gc::match_thread_core(r, 0x102FFBC0u, 0x02CB0000u, "nw::snd::SoundThreadX") == -1, "name exact");
    test::require(gc::match_thread_core(r, 0x1u, 0x02C30E84u, "") == 1, "match entry");
    test::require(gc::match_thread_core(r, 0x1u, 0x2u, nullptr) == -1, "no match");
    test::require(gc::parse_thread_core_rules(nullptr).empty() && gc::parse_thread_core_rules("").empty(), "off");
    test::require(gc::merge_thread_core(nullptr, "14753FA8:0") == "14753FA8:0", "merge: empty");
    test::require(gc::merge_thread_core("name=nw::snd::SoundThread:2", "14753FA8:0") ==
                      "name=nw::snd::SoundThread:2,14753FA8:0",
                  "merge: appended");
    test::require(gc::merge_thread_core("14753FA8:1", "14753FA8:0") == "14753FA8:1", "merge: existing wins");
}

// nxbootmc: a priority-15 yield loop on Cafe core 1 (the core-0 default thread moved there) waits for a flag that only
// the priority-16 main thread sets. Strict priority never runs main; NWIIU_STARVE_GUARD_MS=1 must, in every mode.
void test_starve_guard() {
    setenv("NWIIU_STARVE_GUARD_MS", "1", 1);  // read per Machine
    Rig rig;
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    std::array<std::array<uint32_t, 32>, 3> regs{};
    {
        auto& a = progs[0];  // spinner
        const uint32_t loop = a.here();
        a.op(lwz(26, 0, 24));
        a.op(11u << 26 | 26u << 16);  // cmpwi cr0, r26, 0
        const uint32_t to_done = a.here();
        a.op(0);
        a.op(addi(25, 25, 1));
        a.op(addi(20, 0, 2500));  // > YIELD_PARK max_ins between yields: not an empty poll, never parked
        const uint32_t delay = a.here();
        a.op(addic_dot(20, 20, -1));
        a.bne(delay);
        a.bl(kYield);
        a.b(loop);
        const uint32_t done = a.here();
        a.b(kDone);
        a.words[(to_done - a.base) / 4] = 16u << 26 | 4u << 21 | 2u << 16 | ((done - to_done) & 0xFFFC);
        regs[0][24] = kFlag;
    }
    progs[1].op(addi(5, 0, 1));
    progs[1].op(stw(5, 0, 24));
    progs[1].b(kDone);
    regs[1][24] = kFlag;
    progs[2].b(kDone);
    rig.start(progs, regs);
    rig.image.memory.write32(kFlag, 0, 0);
    rig.machine->set_thread_priority(abi::kDefaultThreadCore0, 15);
    rig.machine->set_thread_affinity(abi::kDefaultThreadCore0, 0x2);
    rig.run("starve guard");
    unsetenv("NWIIU_STARVE_GUARD_MS");
    std::printf("starve guard: grants %llu\n", static_cast<unsigned long long>(rig.machine->starve_guard_grants()));
    test::require(rig.image.memory.read32(kFlag, 0) == 1, "starve guard: main ran under the priority-15 yield loop");
}

// ---- multicore2: GATE-COST accounting (parallel modes count real gate traffic) ----
void test_gate_cost() {
    namespace gcost = nwii::runtime::gatecost;
    test::require(gcost::on(), "gate cost: NWIIU_GATE_COST=1 read");
    gcost::take_line(1);  // reset
    gcost::t_slot = 3;
    gcost::note_acquired(2'000'000, true);
    gcost::note_released();
    const std::string line = gcost::take_line(2);
    test::require(line.find("o0=wait:1.000,") != std::string::npos, "gate cost: wait per frame in ms (" + line + ")");
    test::require(line.find("acq:0.5,cont:0.5") != std::string::npos, "gate cost: acquisitions counted (" + line + ")");
    test::require(gcost::take_line(1).find("o0=wait:0.000,hold:0.000,acq:0.0,cont:0.0") != std::string::npos,
                  "gate cost: totals reset after a line");
}
}  // namespace

int main(int argc, char** argv) {
    g_mode = argc >= 2 ? static_cast<uint32_t>(std::atoi(argv[1])) : 1;
    setenv("NWIIU_GUEST_CORES", std::to_string(g_mode).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
    // multicore2: policies read once per process, before any Machine exists
    setenv("NWIIU_YIELD_PARK", "200", 1);
    setenv("NWIIU_COPY_LOOPS", "1", 1);
    setenv("NWIIU_GATE_COST", "1", 1);
    unsetenv("NWIIU_SO_GUEST_SYNC");
    unsetenv("NWIIU_SO_AUDIT");
    unsetenv("NWIIU_GUEST_CORES_FAST");
    unsetenv("NWIIU_INTEGER_REGIONS");
    char tc[64];
    std::snprintf(tc, sizeof tc, "%08X:0,name=nxi::TestThread:2", abi::kDefaultThreadCore2);
    setenv("NWIIU_THREAD_CORE", tc, 1);
    test_parse();
    test_fast_path_policy();
    test_fast_path_export();
    test_fast_paths_parallel_stress();
    test_gate_cost();
    test_host_notify();
    test_thread_core_parse();
    test_thread_core_rules();
    test_worker_thread_words();
    test_core_map();
    test_reservation_stress();
    test_mutex_counter();
    test_message_queue();
    test_event_ping_pong();
    test_mp_task_queue();
    test_yield_park();
    test_thread_core_override();
    test_starve_guard();
    // fableF1 (the _schedphase ctest entry): the real scheduler's marks reached core 1's slot.
    namespace sp = nwii::runtime::schedphase;
    if (sp::enabled() && g_mode >= 2) {
        uint64_t ns = 0;
        for (const auto& v : sp::g_slots[1].ns) ns += v.load();
        const uint64_t slices = sp::g_slots[1].count[sp::kEndSlice].load();
        test::require(ns != 0 && slices != 0, "sched_phase: core 1 rounds were timed");
        std::printf("sched_phase c1: %.3f ms over %llu slices (census sched hold %.3f ms)\n", ns / 1e6,
                    static_cast<unsigned long long>(slices),
                    nwii::runtime::gatecost::totals().sched_hold_ns[1].load() / 1e6);
    }
    std::printf("guest_cores_test mode %u: ok\n", g_mode);
    return 0;
}

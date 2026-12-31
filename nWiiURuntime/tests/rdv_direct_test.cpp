// nxrdvdirect (2026-12-24): NWIIU_NX_RDV_DIRECT=1 (runtime/slice_inline.h) on the parallel scheduler, synthetic guest
// code. NWIIU_GUEST_CORES=2 (worker 0 serves Cafe cores 0 + 2, worker 1 core 1: the rig layout) unless noted.
//   rdv_direct_test unit    word parsing, the rdvdirect= field
//   rdv_direct_test order   T0 (core 0) and T2 (core 2) meet at OSWaitRendezvous (mask 5) on worker 0 while the main
//                           thread runs synchronous MP-task batches on core 1. Worker 0's decisions then depend only on
//                           its own threads, so each worker's event sequence must be IDENTICAL with the word off / on:
//                             alone      T0 + T2
//                             higher     + H (priority 10, core 2) woken by every T0 pass: H must win the hand-off
//                             lower      + L (priority 20, core 0, sync batches): the rotation decides L vs T2
//                             syncdirect lower with NWIIU_NX_SYNC_DIRECT=1 in both arms
//                             level2     alone with NWIIU_NX_SYNC_CB_INLINE=2 in both arms
//                             mutex      alone with NWIIU_NX_MUTEX_THIN=1 (the loop takes a mutex around its log)
//                             cb         T2 queues an external callback per pass (borrowed at the next pick on worker 0;
//                                        main parked), NWIIU_CB_UNGATED=all / off: a pick that begins a callback is refused
//                           hand-offs > 0 in every arm with the word; negative control: the hand-off pick ignoring
//                           the core rotation (test hook) must change the order.
//   rdv_direct_test rdv3    the rig shape: main (core 1), T0, T2 meet at mask 7 (400 passes), word off / on / on +
//                           level 2 + spin 50 / on + SYNC_DIRECT with lower sync threads on cores 0 and 2 / on +
//                           MUTEX_THIN: every pass completes on every core in order, OSWaitRendezvous returns 1, and
//                           no thread logs pass p before all three logged pass p-1 (global order under the gate).
//   rdv_direct_test save    save state at a run boundary while a rendezvous waiter is parked (word on), load into
//                           two fresh machines (word on / off): identical continuation, all passes complete in order.
//   rdv_direct_test stress  three workers, mask 7, 2000 passes, lower sync threads on cores 0 / 2, word + level 2 +
//                           spin 100 + SYNC_DIRECT, 3 rounds (TSan build: no report).
//   rdv_direct_test ctx     asa-gcctx: 400 short runs (word on); after each, every live rendezvous thread's guest
//                           OSContext holds its registers, also for a thread that last stopped at a hand-off.
//   rdv_direct_test native  yoshirdv: the rig freeze. The rendezvous loop's first six words run as pinned blocks in the
//                           --direct-imports form (P: r3 = r28, r4 = r23, bl OSWaitRendezvous; Q: r20 = r3 << 16,
//                           r3 = r22, bl OSLockMutex) and P is entered only through a generated-style shard
//                           dispatcher over P and Q, which runs while count < native_instruction_endpoint and never
//                           reads cpu.import_pending. A released rendezvous (pc = lr = Q) handed off inside P's import
//                           used to let the dispatcher run Q for the handing-over thread under the next thread's
//                           identity (the rig: the MP task started "on" the wrong thread, the queue never DONE).
//                           order shape (T0 + T2 on worker 0), word off / on, plain / level 2 / SYNC_DIRECT, both arms
//                           with NWIIU_NX_PENDING_STOP=1: identical per-worker sequences, hand-offs > 0, late 0
//                           (World::run), the pending stop used.
//                           Failing first: without the pending stop (Executor::direct_import) late > 0.
#undef NDEBUG
#include "runtime/block_chain.h"
#include "runtime/cafe_abi.h"
#include "runtime/direct_import.h"
#include "runtime/gx2_lean.h"
#include "runtime/lean_import.h"
#include "runtime/pinned_args.h"
#include "runtime/cb_ungated.h"
#include "runtime/machine.h"
#include "runtime/mutex_thin.h"
#include "runtime/savestate.h"
#include "runtime/slice_inline.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
namespace cb = nwii::runtime::cbungated;
namespace savestate = nwii::runtime::savestate;

constexpr uint32_t kProg = 0x02000000;  // sync loop (MP-task batches)
constexpr uint32_t kTask = 0x02000100;  // task body
constexpr uint32_t kRdv = 0x02000200;   // rendezvous loop (mask in r23)
constexpr uint32_t kHigh = 0x02000300;  // H: log, park, repeat
constexpr uint32_t kCb = 0x02000380;    // callback body: log 0x60
constexpr uint32_t kIdle = 0x020003C0;  // park forever
constexpr uint32_t kApi = 0x02100000;   // imports (unmapped stubs)
constexpr uint32_t kExit = kApi, kLog = kApi + 4, kSync = kApi + 8, kWait = kApi + 12, kPark = kApi + 16,
                   kLock = kApi + 20, kUnlock = kApi + 24, kParkForever = kApi + 28;
constexpr uint32_t kParkObject = 0x10003000, kForeverObject = 0x10003100;
constexpr uint32_t kMutex = 0x10004000;
constexpr uint32_t kStacks = 0x10010000, kRdvMem = 0x10006000;
constexpr uint32_t kThreads = 0x10080000;  // OSThread blocks of the extra threads
constexpr uint32_t kRdvFlag = 0x10000;  // rendezvous log event: (r3 << 16) | pass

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
constexpr uint32_t or_(uint32_t ra, uint32_t rs, uint32_t rb) {
    return 31u << 26 | rs << 21 | ra << 16 | rb << 11 | 444u << 1;
}
constexpr uint32_t slwi16(uint32_t ra, uint32_t rs) {  // rlwinm ra, rs, 16, 0, 15
    return 21u << 26 | rs << 21 | ra << 16 | 16u << 11 | 0u << 6 | 15u << 1;
}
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

struct Event {
    uint32_t core, value;
};
struct Result {
    std::array<std::vector<uint32_t>, 2> seq;  // per host worker of the 2-worker layout: (core << 28) | value
    std::vector<Event> all;                    // every log, in gate order
    uint64_t handoff{}, resume{}, refused{}, direct{}, rdv_inlined{}, spin_ok{};
};

// Arms of one run.
struct Words {
    int rdv = 0, level = 0, direct = 0;
    uint32_t spin = 0;
    bool mutex_thin = false;
    cb::Mode cb_mode = cb::Mode::off;
    bool ignore_rotation = false;
};
void apply(const Words& w) {
    si::rdv_direct() = w.rdv;
    si::level() = w.level;
    si::direct() = w.direct;
    si::spin_us() = w.spin;
    si::rdv_ignore_rotation_for_test() = w.ignore_rotation;
    nwii::runtime::mutexthin::set_override(w.mutex_thin ? 1 : 0);
    cb::mode() = w.cb_mode;
}
void reset_words() { apply(Words{}); }

// ---- yoshirdv native mode: pinned blocks in the generator's --direct-imports form ----
namespace pin = nwii::runtime::pin;
static_assert(NWII_PIN_G1 == 3 && NWII_PIN_G2 == 4, "r3 / r4 in pin slots 1 / 2");
inline void native_exit_flush(CPUContext& cpu, int64_t budget, uint32_t n, uint32_t g0, uint32_t g1, uint32_t g2,
                              uint32_t g3, uint32_t g4) {
    pin::store_gpr(cpu, 0, g0);
    pin::store_gpr(cpu, 1, g1);
    pin::store_gpr(cpu, 2, g2);
    pin::store_gpr(cpu, 3, g3);
    pin::store_gpr(cpu, 4, g4);
    if (budget >= pin::kNoChainLimit)
        cpu.instruction_count = cpu.native_instruction_endpoint - static_cast<uint64_t>(budget >> 1);
    else
        cpu.instruction_count += n;
}
// P = kRdv words 0..2: mr r3, r28; mr r4, r23; bl kWait.
extern "C" NWII_PIN_CC void rdvn_p_p(NWII_PIN_PARAMS) {
    CPUContext& cpu = nwii_pin_cpu;
    nwii_pin_g1 = cpu.gpr[28];
    nwii_pin_g2 = cpu.gpr[23];
    cpu.lr = kRdv + 12;
    cpu.pc = kWait;
    nwii_pin_budget -= 6;
    if (nwii_pin_budget >= 2)
        NWII_MUSTTAIL return pin::import_entry(cpu, nwii_pin_attr, nwii_pin_base, nwii_pin_budget, nwii_pin_g0,
                                               nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    native_exit_flush(cpu, nwii_pin_budget, 3, nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
}
// Q = kRdv words 3..5: r20 = r3 << 16; mr r3, r22; bl kLock.
extern "C" NWII_PIN_CC void rdvn_q_p(NWII_PIN_PARAMS) {
    CPUContext& cpu = nwii_pin_cpu;
    cpu.gpr[20] = nwii_pin_g1 << 16;
    nwii_pin_g1 = cpu.gpr[22];
    cpu.lr = kRdv + 24;
    cpu.pc = kLock;
    nwii_pin_budget -= 6;
    if (nwii_pin_budget >= 2)
        NWII_MUSTTAIL return pin::import_entry(cpu, nwii_pin_attr, nwii_pin_base, nwii_pin_budget, nwii_pin_g0,
                                               nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    native_exit_flush(cpu, nwii_pin_budget, 3, nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
}
void rdvn_p(CPUContext& cpu, GuestMemory& memory) { pin::enter(&rdvn_p_p, cpu, memory); }
void rdvn_q(CPUContext& cpu, GuestMemory& memory) { pin::enter(&rdvn_q_p, cpu, memory); }
// The generated shard dispatcher (project_generator.cpp) over P and Q.
void rdvn_dispatch(CPUContext& cpu, GuestMemory& memory) {
    while (cpu.instruction_count < cpu.native_instruction_endpoint) {
        switch (cpu.pc) {
        case kRdv:
            if (3 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            rdvn_p(cpu, memory);
            break;
        case kRdv + 12:
            if (3 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            rdvn_q(cpu, memory);
            break;
        default:
            return;
        }
    }
}
bool g_native = false;  // World::build registers P (dispatcher only) and Q (pinned) and arms the direct path

// Scenario of one world.
struct Shape {
    bool three = false;         // main joins the rendezvous (mask 7); else main runs sync batches (mask 5 on 0 + 2)
    bool high = false;          // H, priority 10, core 2, woken by every T0 pass
    bool lower0 = false;        // L0, priority 20, core 0, sync batches
    bool lower2 = false;        // L2, priority 20, core 2, sync batches
    bool callbacks = false;     // T2 queues a callback per pass; main parked forever
    bool main_idle = false;     // main parked forever (save: no synchronous MP batch in flight at a boundary)
    uint32_t passes = 400;
};

struct World {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    Result r;
    Shape shape;
    uint32_t tasks_per_sync = 3;

    void build(const Shape& s) {
        shape = s;
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        {
            std::vector<uint32_t> w;
            const auto at = [&] { return kProg + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(mr(3, 29));
            w.push_back(bl(at(), kLog));
            w.push_back(mr(3, 29));
            w.push_back(bl(at(), kSync));
            w.push_back(mr(27, 24));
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
            w.push_back(mr(4, 23));          // 1  core mask
            w.push_back(bl(at(), kWait));    // 2
            w.push_back(slwi16(20, 3));      // 3  r20 = return value << 16
            w.push_back(mr(3, 22));          // 4
            w.push_back(bl(at(), kLock));    // 5
            w.push_back(or_(3, 20, 26));     // 6
            w.push_back(bl(at(), kLog));     // 7
            w.push_back(mr(3, 22));          // 8
            w.push_back(bl(at(), kUnlock));  // 9
            w.push_back(addi(28, 28, 16));   // 10
            w.push_back(addi(26, 26, 1));    // 11
            w.push_back(mr(27, 24));         // 12 some work, different per thread
            w.push_back(mtctr(27));          // 13
            w.push_back(kBdnzSelf);          // 14
            w.push_back(0x7C1AC800u);        // 15 cmpw r26, r25
            w.push_back(0x41800000u | ((static_cast<uint32_t>(-64)) & 0xFFFC));  // 16 blt -> 0
            w.push_back(kSelfLoop);          // 17
            map_words(image, kRdv, w);
        }
        {
            std::vector<uint32_t> w;
            const auto at = [&] { return kHigh + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(li(3, 5));
            w.push_back(bl(at(), kLog));
            w.push_back(bl(at(), kPark));
            w.push_back(b(at(), kHigh));
            map_words(image, kHigh, w);
        }
        {
            std::vector<uint32_t> w;
            const auto at = [&] { return kCb + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(mflr(21));
            w.push_back(li(3, 0x60));
            w.push_back(bl(at(), kLog));
            w.push_back(mtlr(21));
            w.push_back(kBlr);
            map_words(image, kCb, w);
        }
        {
            std::vector<uint32_t> w;
            const auto at = [&] { return kIdle + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(bl(at(), kParkForever));
            w.push_back(b(at(), kIdle));
            map_words(image, kIdle, w);
        }
        image.memory.map(kStacks, 0x60000, {true, true, false});
        image.memory.map(kRdvMem, 0x8000, {true, true, false});
        image.memory.map(kMutex, 0x1000, {true, true, false});
        image.memory.map(kThreads, 0x4000, {true, true, false});
        image.imports.emplace(kExit, nwii::runtime::ImportTarget{"coreinit", "OSExitThread"});
        image.imports.emplace(kWait, nwii::runtime::ImportTarget{"coreinit", "OSWaitRendezvous"});
        image.imports.emplace(kLock, nwii::runtime::ImportTarget{"coreinit", "OSLockMutex"});
        image.imports.emplace(kUnlock, nwii::runtime::ImportTarget{"coreinit", "OSUnlockMutex"});
        image.imports.emplace(kLog, nwii::runtime::ImportTarget{"test", "Log"});
        image.imports.emplace(kSync, nwii::runtime::ImportTarget{"test", "Sync"});
        image.imports.emplace(kPark, nwii::runtime::ImportTarget{"test", "Park"});
        image.imports.emplace(kParkForever, nwii::runtime::ImportTarget{"test", "ParkForever"});
        machine = std::make_unique<Machine>(image);
        auto& m = *machine;
        if (g_native) {  // yoshirdv: before any native registration
            auto& e = m.executor();
            e.set_native_chain(2);
            e.set_indirect_chain(true);
            e.set_pinned_entry(true);
            e.register_native(kRdv, 3, rdvn_dispatch);  // thunk only: every entry of P goes through the loop
            e.register_native(kRdv + 12, 3, rdvn_q, rdvn_q, &rdvn_q_p);
        }
        test::require(m.host_thread_count() == g_cores, "host workers as configured");
        m.coreinit().init_mutex(kMutex, 0);
        m.executor().register_hle(kLog, [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t core = machine->current_core_id();
            const uint32_t value = cpu.gpr[3] & 0x0FFFFFFF;
            r.seq[core == 1 ? 1 : 0].push_back(core << 28 | value);
            r.all.push_back({core, value});
            const bool rdv_event = (value & kRdvFlag) != 0;
            if (shape.high && core == 0 && rdv_event) machine->wake_waiters(kParkObject);
            if (shape.callbacks && core == 2 && rdv_event) machine->queue_callback(kCb, value & 0xFFFF, true);  // external: borrowed at the next pick
            return HleAction::return_to_lr;
        });
        m.executor().register_hle(kPark, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            machine->block_current(kParkObject);
            return HleAction::reschedule;
        });
        m.executor().register_hle(kParkForever, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            machine->block_current(kForeverObject);
            return HleAction::reschedule;
        });
        m.executor().register_hle(kSync, [this](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            start_task(cpu, std::make_shared<Job>(Job{cpu.gpr[29], 0}));
            return machine->resume_or_reschedule();
        });
        const uint32_t mask = s.three ? 7u : 5u;
        const auto rdv_thread = [&](uint32_t t, uint32_t core, uint32_t work) {
            auto& c = m.context(t);
            c.pc = kRdv;
            c.gpr[1] = kStacks + 0x10000 * (core + 1) - 0x100;
            c.gpr[28] = kRdvMem;
            c.gpr[26] = 0;
            c.gpr[25] = s.passes;
            c.gpr[24] = work;
            c.gpr[23] = mask;
            c.gpr[22] = kMutex;
            m.set_thread_affinity(t, static_cast<uint8_t>(1u << core));
        };
        const uint32_t main = m.main_thread_address();
        const uint32_t c0 = abi::kDefaultThreadCore0, c2 = abi::kDefaultThreadCore2;
        rdv_thread(c0, 0, 91);
        m.resume_thread(c0);
        rdv_thread(c2, 2, 53);
        m.resume_thread(c2);
        auto& mc = m.context(main);
        mc.gpr[1] = kStacks + 0x20000 - 0x100;
        if (s.three) {
            rdv_thread(main, 1, 37);
        } else if (s.callbacks || s.main_idle) {
            mc.pc = kIdle;
            m.set_thread_affinity(main, 2u);
        } else {
            mc.pc = kProg;
            mc.gpr[29] = 1;
            mc.gpr[24] = 120;
            m.set_thread_affinity(main, 2u);
        }
        const auto sync_thread = [&](uint32_t core, uint32_t tag, int32_t priority, uint32_t work) {
            CPUContext ctx;
            ctx.pc = kProg;
            ctx.gpr[1] = kStacks + 0x40000 + tag * 0x2000 - 0x100;
            ctx.gpr[29] = tag;
            ctx.gpr[24] = work;
            const uint32_t t = kThreads + tag * abi::kOsThreadSize;
            m.add_suspended_thread(t, ctx, priority, static_cast<uint8_t>(1u << core));
            m.resume_thread(t);
        };
        if (s.lower0) sync_thread(0, 4, 20, 70);
        if (s.lower2) sync_thread(2, 6, 20, 110);
        if (s.high) {
            CPUContext ctx;
            ctx.pc = kHigh;
            ctx.gpr[1] = kStacks + 0x58000 - 0x100;
            const uint32_t t = kThreads + 5 * abi::kOsThreadSize;
            m.add_suspended_thread(t, ctx, 10, 4u);
            m.resume_thread(t);
        }
    }
    struct Job {
        uint32_t tag, i;
    };
    void start_task(CPUContext& cpu, std::shared_ptr<Job> job) {
        machine->call_module_entry(cpu, kTask, job->tag << 8 | job->i, 0, [this, job](CPUContext& caller, uint32_t) {
            if (++job->i < tasks_per_sync) start_task(caller, job);
        });
    }
    // asa-gcctx (os_context_publish.h): after run() no thread runs; each live rendezvous thread's guest OSContext holds
    // its stack pointer and non-volatile registers (r26 = its pass counter), also when it last stopped at a hand-off.
    void check_os_context() {
        auto& m = *machine;
        std::vector<uint32_t> ts = {abi::kDefaultThreadCore0, abi::kDefaultThreadCore2};
        if (shape.three) ts.push_back(m.main_thread_address());
        for (const uint32_t t : ts) {
            if (image.memory.read8(t + abi::kOsThreadStateOffset, 0) == abi::kThreadMoribund) continue;
            const auto& ctx = m.context(t);
            for (const uint32_t g : {1u, 22u, 23u, 24u, 25u, 26u, 28u})
                test::require(image.memory.read32(t + abi::kOsContextGprOffset + g * 4, 0) == ctx.gpr[g],
                              "OSContext of a stopped rendezvous thread = its registers (r" + std::to_string(g) + ")");
        }
    }
    StopCategory run(uint64_t budget, uint64_t quantum = 1000) {
        auto& c = si::counters();
        const uint64_t h0 = c.rdv_handoff.load(), rs0 = c.rdv_resume.load(), rf0 = c.rdv_refused.load(),
                       d0 = c.direct.load(), ri0 = c.inlined[si::kRendezvous].load(), so0 = c.spin_ok.load();
        const uint64_t late0 = c.rdv_late.load(), shared0 = c.rdv_shared.load();
        const auto stop = machine->run(budget, quantum);
        // yoshirdv: a handed-off thread never runs on past its import; the rig layouts never share a core.
        test::require(c.rdv_late.load() == late0, "no thread ran on after its hand-off (late)");
        test::require(c.rdv_shared.load() == shared0, "no hand-off refused for a shared core in the rig layout");
        r.handoff += c.rdv_handoff.load() - h0;
        r.resume += c.rdv_resume.load() - rs0;
        r.refused += c.rdv_refused.load() - rf0;
        r.direct += c.direct.load() - d0;
        r.rdv_inlined += c.inlined[si::kRendezvous].load() - ri0;
        r.spin_ok += c.spin_ok.load() - so0;
        check_os_context();
        return stop.category;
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

Result run_order(const Shape& shape, const Words& words) {
    Result r;
    for (uint64_t budget = 400'000; budget <= (400'000ull << 10); budget *= 2) {
        apply(words);
        World w;
        w.build(shape);
        const auto stop = w.run(budget);
        reset_words();
        test::require(stop == StopCategory::instruction_budget, "run ends on the budget");
        r = std::move(w.r);
        if (r.seq[0].size() >= kMinEvents && (shape.callbacks || r.seq[1].size() >= kMinEvents)) break;
    }
    return r;
}

void test_unit() {
    test::require(si::direct_from(nullptr) == 0 && si::direct_from("1") == 1 && si::direct_from("0") == 0,
                  "rdv word parsing (direct_from)");
    test::require(si::rdv_from("verify") == 2 && si::rdv_from("1") == 1 && si::rdv_from(nullptr) == 0 &&
                      si::rdv_from("0") == 0,
                  "rdv word parsing (rdv_from: verify = 2)");
    si::counters().rdv_handoff = 30;
    si::counters().rdv_resume = 9;
    si::counters().rdv_refused = 3;
    si::counters().rdv_shared = 6;
    si::counters().pending_stops = 12;
    const uint64_t late0 = si::counters().rdv_late.load();
    si::counters().rdv_late = 0;
    const std::string line = si::take_rdv_line(3);
    test::require(line == " rdvdirect=handoff:10.0,resume:3.0,refused:1.0,shared:2.0,late:0,pstop:4.0",
                  "rdvdirect= field: " + line);
    test::require(si::take_rdv_line(3) == " rdvdirect=handoff:0.0,resume:0.0,refused:0.0,shared:0.0,late:0,pstop:0.0",
                  "rdvdirect= reset (late is cumulative)");
    si::counters().rdv_late = late0;
    // yoshirdv: the pending stop is on with the word or its own word.
    si::rdv_direct() = 0;
    si::pending_stop_word() = 0;
    test::require(!si::pending_stop(), "pending stop off with both words off");
    si::rdv_direct() = 1;
    test::require(si::pending_stop(), "pending stop on with RDV_DIRECT");
    si::rdv_direct() = 0;
    si::pending_stop_word() = 1;
    test::require(si::pending_stop(), "pending stop on with NWIIU_NX_PENDING_STOP");
    si::pending_stop_word() = 0;
    // yoshirdv: the shared-core refusal. Rig layouts: 2 workers {cores 0+2, core 1}, 3 workers {0, 1, 2}.
    const std::array<uint8_t, 2> two{5, 2};
    const std::array<uint8_t, 3> three{1, 2, 4};
    test::require(!si::handoff_shared(1, two, 2, 0) && !si::handoff_shared(4, two, 2, 0) &&
                      !si::handoff_shared(2, two, 2, 1),
                  "2 workers: T0 / T2 / main never shared");
    test::require(!si::handoff_shared(1, three, 3, 0) && !si::handoff_shared(2, three, 3, 1) &&
                      !si::handoff_shared(4, three, 3, 2),
                  "3 workers: one core each, never shared");
    test::require(si::handoff_shared(3, two, 2, 0) && si::handoff_shared(7, three, 3, 1) &&
                      si::handoff_shared(5, three, 3, 0),
                  "a thread that may run on another worker's core is refused");
    test::require(!si::handoff_shared(7, two, 1, 0), "one worker: nobody else");
    std::printf("unit: ok\n");
}

void test_order() {
    struct Case {
        const char* name;
        Shape shape;
        Words base;
    };
    Shape alone;
    Shape higher;
    higher.high = true;
    Shape lower;
    lower.lower0 = true;
    Shape cbs;
    cbs.callbacks = true;
    Words plain;
    Words sd;
    sd.direct = 1;
    Words l2;
    l2.level = 2;
    Words mt;
    mt.mutex_thin = true;
    Words cbu;
    cbu.cb_mode = cb::Mode::all;
    const Case cases[] = {{"alone", alone, plain},   {"higher", higher, plain}, {"lower", lower, plain},
                          {"syncdirect", lower, sd}, {"level2", alone, l2},     {"mutex", alone, mt},
                          {"cb", cbs, cbu},          {"cb_gated", cbs, plain}};
    for (const auto& k : cases) {
        Words off = k.base;
        Words on = k.base;
        on.rdv = 1;
        const Result a = run_order(k.shape, off);
        test::require(a.handoff == 0 && a.resume == 0 && a.refused == 0, std::string(k.name) + ": word off does nothing");
        const Result b = run_order(k.shape, on);
        std::string why;
        test::require(same_prefix(a, b, kMinEvents, &why), std::string(k.name) + ": " + why);
        test::require(b.handoff > 0, std::string(k.name) + ": hand-offs happen (" + std::to_string(b.handoff) + ")");
        if (k.shape.high) {
            size_t h = 0;
            for (const uint32_t e : b.seq[0]) h += (e & 0x0FFFFFFF) == 5;
            test::require(h > 50, std::string(k.name) + ": H runs");
        }
        if (k.shape.callbacks) {
            size_t n = 0;
            for (const uint32_t e : b.seq[0]) n += (e & 0x0FFFFFFF) == 0x60;
            test::require(n > 20, std::string(k.name) + ": callbacks run (" + std::to_string(n) + ")");
            test::require(b.refused > 0, std::string(k.name) + ": a pick that begins a callback is refused");
        }
        std::printf("order %-10s: %zu/%zu events identical, handoff %llu resume %llu refused %llu direct %llu\n",
                    k.name, std::min(a.seq[0].size(), b.seq[0].size()), std::min(a.seq[1].size(), b.seq[1].size()),
                    static_cast<unsigned long long>(b.handoff), static_cast<unsigned long long>(b.resume),
                    static_cast<unsigned long long>(b.refused), static_cast<unsigned long long>(b.direct));
    }
    // Negative control: a hand-off that ignores the worker's core rotation picks L where the round picks T2.
    const Result a = run_order(lower, plain);
    Words badw;
    badw.rdv = 1;
    badw.ignore_rotation = true;
    const Result bad = run_order(lower, badw);
    std::string why;
    test::require(!same_prefix(a, bad, kMinEvents, &why) && why.find("differs") != std::string::npos,
                  "negative control: ignoring the rotation changes the order (" + why + ")");
    std::printf("order negative control: %s\n", why.c_str());
}

// Every pass on every rendezvous core, in order, returning 1, and the barrier holds in the global (gate) order.
void check_rdv3(const Result& r, uint32_t passes, uint32_t mask, const std::string& what) {
    std::array<uint32_t, 3> next{};
    std::vector<uint32_t> done(passes + 1, 0);
    const uint32_t parties = static_cast<uint32_t>(__builtin_popcount(mask));
    for (const auto& e : r.all) {
        if ((e.value & kRdvFlag) == 0) continue;
        test::require(((mask >> e.core) & 1u) != 0, what + ": rendezvous event on a core outside the mask");
        const uint32_t pass = e.value & 0xFFFF;
        test::require((e.value >> 16) == 1, what + ": OSWaitRendezvous returns 1");
        test::require(pass == next[e.core], what + ": core " + std::to_string(e.core) + " pass " +
                                               std::to_string(pass) + " out of order (want " +
                                               std::to_string(next[e.core]) + ")");
        test::require(pass == 0 || done[pass - 1] == parties,
                      what + ": pass " + std::to_string(pass) + " logged before every core finished the previous one");
        ++next[e.core];
        ++done[pass];
    }
    for (uint32_t core = 0; core < 3; ++core)
        if ((mask >> core) & 1u)
            test::require(next[core] == passes, what + ": core " + std::to_string(core) + " completed " +
                                                    std::to_string(next[core]) + "/" + std::to_string(passes));
}

Result run_rdv3(const Shape& shape, const Words& words, uint64_t budget) {
    apply(words);
    World w;
    w.build(shape);
    const auto stop = w.run(budget);
    reset_words();
    test::require(stop == StopCategory::instruction_budget, "rdv3 run ends on the budget");
    return std::move(w.r);
}

void test_rdv3() {
    constexpr uint32_t kPasses = 400;
    Shape three;
    three.three = true;
    three.passes = kPasses;
    Shape three_low = three;
    three_low.lower0 = three_low.lower2 = true;
    struct Arm {
        const char* name;
        const Shape* shape;
        Words words;
    };
    Words off, on, on_l2, on_sd, on_mt;
    on.rdv = on_l2.rdv = on_sd.rdv = on_mt.rdv = 1;
    on_l2.level = 2;
    on_l2.spin = 50;
    on_sd.direct = 1;
    on_mt.mutex_thin = true;
    const Arm arms[] = {{"off", &three, off},           {"on", &three, on},
                        {"on+level2+spin", &three, on_l2}, {"off lower", &three_low, off},
                        {"on+syncdirect lower", &three_low, on_sd}, {"on+mutex_thin", &three, on_mt}};
    for (const auto& arm : arms) {
        const Result r = run_rdv3(*arm.shape, arm.words, 12'000'000);
        check_rdv3(r, kPasses, 7, std::string("rdv3 ") + arm.name);
        if (arm.words.rdv) test::require(r.handoff > 0, std::string("rdv3 ") + arm.name + ": hand-offs happen");
        std::printf("rdv3 %-20s: %u passes ok, handoff %llu resume %llu refused %llu inlined %llu spin ok %llu\n",
                    arm.name, kPasses, static_cast<unsigned long long>(r.handoff),
                    static_cast<unsigned long long>(r.resume), static_cast<unsigned long long>(r.refused),
                    static_cast<unsigned long long>(r.rdv_inlined), static_cast<unsigned long long>(r.spin_ok));
    }
}

void test_save() {
    savestate::set_build_id_for_tests("uuid-rdvdirect-test");
    Shape alone;
    alone.passes = 600;
    alone.main_idle = true;
    Words on;
    on.rdv = 1;
    apply(on);
    World a;
    a.build(alone);
    std::vector<uint8_t> payload;
    uint32_t saved_pass = 0;
    const uint32_t c0 = abi::kDefaultThreadCore0, c2 = abi::kDefaultThreadCore2;
    for (int chunk = 0; chunk < 400 && payload.empty(); ++chunk) {
        test::require(a.run(3001 + 37ull * chunk) == StopCategory::instruction_budget, "save: chunk ends on the budget");
        for (const uint32_t t : {c0, c2}) {
            const auto& ctx = a.machine->context(t);
            if (chunk >= 3 && ctx.pc == kWait && a.machine->is_waiting_on(t, ctx.gpr[3])) {
                const auto refusal = a.machine->state_refusal();
                test::require(!refusal, "save: state can be saved at the run boundary (" + refusal.value_or("") + ")");
                payload = savestate::capture(*a.machine);
                saved_pass = ctx.gpr[26];
                break;
            }
        }
    }
    test::require(!payload.empty(), "save: a run boundary with a parked rendezvous waiter was found");
    test::require(a.r.handoff > 0, "save: hand-offs before the save");
    reset_words();
    const auto continue_from = [&](int rdv) {
        Words w;
        w.rdv = rdv;
        apply(w);
        World x;
        x.build(alone);
        savestate::restore(*x.machine, payload);
        test::require(x.run(20'000'000) == StopCategory::instruction_budget, "save: resumed run ends on the budget");
        reset_words();
        return std::move(x.r);
    };
    const Result b = continue_from(1);
    const Result c = continue_from(0);
    for (const Result* r : {&b, &c}) {
        std::array<std::vector<uint32_t>, 3> per;
        for (const auto& e : r->all)
            if (e.value & kRdvFlag) per[e.core].push_back(e.value & 0xFFFF);
        for (const uint32_t core : {0u, 2u}) {
            test::require(!per[core].empty() && per[core].back() == alone.passes - 1,
                          "save: every pass completes after the load (core " + std::to_string(core) + ")");
            for (size_t i = 1; i < per[core].size(); ++i)
                test::require(per[core][i] == per[core][i - 1] + 1, "save: passes in order after the load");
            test::require(per[core].front() + 1 >= saved_pass && per[core].front() <= saved_pass + 1,
                          "save: the continuation starts at the saved pass");
        }
    }
    test::require(b.seq[0] == c.seq[0], "save: worker 0 continues identically with the word on / off");
    test::require(b.handoff > 0, "save: hand-offs after the load");
    std::printf("save: waiter parked at pass %u, %zu worker-0 events identical after the load, handoff %llu\n",
                saved_pass, b.seq[0].size(), static_cast<unsigned long long>(b.handoff));
}

void test_native() {
    namespace ni = nwii::runtime;
    ni::set_lean_import_override(1);
    ni::set_direct_import_override(1);
    ni::gx2lean::set_mask_for_test(ni::gx2lean::kImport);
    ni::set_block_chain(true);
    g_native = true;
    // Both arms end slices at the import (the word-off arm needs NWIIU_NX_PENDING_STOP for that, else its own
    // dispatcher continuation reorders it: the latent word-off form of the bug).
    si::pending_stop_word() = 1;
    const uint64_t direct0 = ni::direct_import_calls();
    Shape alone;
    Words plain, l2, sd;
    l2.level = 2;
    sd.direct = 1;
    for (const auto& [name, base] : {std::pair<const char*, Words>{"plain", plain}, {"level2", l2}, {"syncdirect", sd}}) {
        Words off = base, on = base;
        on.rdv = 1;
        const Result a = run_order(alone, off);
        const Result b = run_order(alone, on);
        std::string why;
        test::require(same_prefix(a, b, kMinEvents, &why), std::string("native ") + name + ": " + why);
        test::require(b.handoff > 0, std::string("native ") + name + ": hand-offs happen");
        std::printf("native %s: handoff %llu resume %llu refused %llu, events %zu / %zu\n", name,
                    static_cast<unsigned long long>(b.handoff), static_cast<unsigned long long>(b.resume),
                    static_cast<unsigned long long>(b.refused), b.seq[0].size(), b.seq[1].size());
    }
    test::require(ni::direct_import_calls() >= direct0, "direct counter");  // per host thread: not summed here
    test::require(si::counters().pending_stops.load() > 0, "native: direct imports ended the dispatcher's loop");
    g_native = false;
    si::pending_stop_word() = 0;
    ni::set_lean_import_override(-1);
    ni::set_direct_import_override(-1);
    ni::gx2lean::set_mask_for_test(0);
    ni::set_block_chain(false);
}

void test_stress() {
    constexpr uint32_t kPasses = 2000;
    Shape s;
    s.three = true;
    s.lower0 = s.lower2 = true;
    s.passes = kPasses;
    Words w;
    w.rdv = 1;
    w.level = 2;
    w.spin = 100;
    w.direct = 1;
    for (int round = 0; round < 3; ++round) {
        const Result r = run_rdv3(s, w, 80'000'000);
        check_rdv3(r, kPasses, 7, "stress");
        std::printf("stress round %d: handoff %llu resume %llu refused %llu spin ok %llu direct %llu\n", round,
                    static_cast<unsigned long long>(r.handoff), static_cast<unsigned long long>(r.resume),
                    static_cast<unsigned long long>(r.refused), static_cast<unsigned long long>(r.spin_ok),
                    static_cast<unsigned long long>(r.direct));
    }
}
}  // namespace

// asa-gcctx: many short runs over the rendezvous passes (word on), so run() also ends while a thread that released the
// rendezvous and handed its worker over is still ready (it stopped at the hand-off, no slice end since): World::run
// checks every live rendezvous thread's OSContext after each run.
void test_ctx() {
    Shape alone;
    Words on;
    on.rdv = 1;
    apply(on);
    World w;
    w.build(alone);
    for (int i = 0; i < 400; ++i) w.run(3000);
    reset_words();
    test::require(w.r.handoff > 0, "ctx: hand-offs happen");
    std::printf("ctx: 400 runs checked, handoff %llu\n", static_cast<unsigned long long>(w.r.handoff));
}

int main(int argc, char** argv) {
    ::setenv("NWIIU_GMEM_FAST", "1", 1);  // yoshirdv native mode: the pinned table (Switch memory layout)
    const std::string mode = argc > 1 ? argv[1] : "unit";
    set_cores(mode == "stress" ? 3 : 2);
    if (mode == "unit") test_unit();
    else if (mode == "order") test_order();
    else if (mode == "rdv3") test_rdv3();
    else if (mode == "save") test_save();
    else if (mode == "stress") test_stress();
    else if (mode == "native") test_native();
    else if (mode == "ctx") test_ctx();
    else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    std::printf("rdv_direct_test %s ok\n", mode.c_str());
}

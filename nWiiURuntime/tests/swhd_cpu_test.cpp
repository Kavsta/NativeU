// macyoshi-swhdcpu (2026-12-31): the SWHD CPU tier (runtime/swhd_cpu.h) on synthetic guest code.
//
//   fiber      Fiber: resume / yield / finish, values across switches, callee-saved FP registers kept.
//   convert    to_cpu / from_cpu round trip of every register (CR nibbles <-> bytes, XER, FPR pairs, GQRs).
//   threads    two guest threads under a test scheduler that calls Executor::run_slice like Machine does.
//              Thread A runs a function written in the generator's Switch form (swhd/ppc.h macros): per round a
//              direct import (its handler reschedules some calls before doing anything: retry; starts a
//              synchronous guest callback on others), a direct call, an indirect call to a function, an indirect
//              call to an import slot, an indirect call into code that only the interpreter has, a loop back-edge;
//              then an exit import. The scheduler injects a callback into A whenever A was preempted (as
//              Machine::begin_callback does). Thread B spins in a call-free loop (only loop yields end its
//              slices), is finished from outside once (Machine::finish_thread) and restarted.
//              Every register result must equal the arithmetic (injected callbacks leave no trace); slices of both kinds must have happened.
//   block runs a context in interpreter-only code (a loaded state mid-function) runs in multi-block steps that
//              stop at the tier's return sentinels (the kInterp indirect call above returns to one).
//   parallel   3 worker threads, 6 guest threads from one queue (fibers move between workers), injected callbacks,
//              lwarx/stwcx. contention on one word; every result exact.
//   word off   test_force_on(false): run_slice is the block path (interpreter here).
#undef NDEBUG
#define NWIIU_SWHD 1
#include "../swhd/ppc.h"

#include "runtime/executor.h"
#include "runtime/swhd_cpu.h"
#include "runtime/code_patch.h"
#include "runtime/patch_bypass.h"
#include "test_support.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace sw = nwii::runtime::swhd;
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::SliceCategory;
using nwii::runtime::StopCategory;

namespace {

constexpr uint32_t kMain = 0x02000000;
constexpr uint32_t kAdd = 0x02000100;
constexpr uint32_t kCb = 0x02000200;
constexpr uint32_t kInterp = 0x02000300;  // addi r8,r8,1 ; blr (interpreter only)
constexpr uint32_t kSpinMain = 0x02000400;
constexpr uint32_t kSpin = 0x02000500;
constexpr uint32_t kLoop = 0x02000600;  // mtctr r10 ; addi r8,r8,1 ; bdnz .-4 ; blr (interpreter only)
constexpr uint32_t kLeaf = 0xC0000010;
constexpr uint32_t kLeaf2 = 0xC0000020;
constexpr uint32_t kExit = 0xC0000030;
constexpr uint32_t kCbRet = 0xC0000040;
constexpr uint32_t kInjRet = 0xC0000050;
constexpr uint32_t kPar = 0x02000700;
constexpr uint32_t kParImp = 0xC0000060;
constexpr uint32_t kParRet = 0xC0000070;
constexpr uint32_t kShared = 0x02008000;
constexpr uint32_t kImpMain = 0x02000800;
constexpr uint32_t kImpCode = 0x02000900;
constexpr uint32_t kTaskMain = 0x02000A00;  // 5 rounds: the task site at kTaskHook, then r9 += 1
constexpr uint32_t kTaskHook = 0x02000A10;
constexpr uint32_t kTaskTramp = 0xC0000080;
constexpr uint32_t kTaskLoop = 0x02000D00;  // interpreter-only worker loop: addi r9 ; bl kAdd | hook: addi r8 ; cmpwi r9,5 ; blt
constexpr uint32_t kTaskLoopHook = kTaskLoop + 8;
constexpr uint32_t kTaskTramp2 = 0xC0000090;
constexpr uint32_t kNatCode = 0x02000E00;  // interpreter-only: 10 x addi r14,r14,1 | +0x28: mtlr r10 ; blr (a native hook at +0)
constexpr uint32_t kLrFn = 0x02000B00;    // module epilogue helper: pops the caller's frame, LR from its save slot
constexpr uint32_t kImpQ = 0x02000F00;    // (best-0101: was 0x02000D00 = yoshi-bob kTaskLoop) r29 rounds of a direct HLE import (kLeaf2: r6 += r3), then exit
constexpr uint32_t kFwdLoop = 0x02001000;  // interpreter-only loop with forward branches: 4 blocks, 1 back-edge
constexpr uint32_t kLrCode = 0x02000C00;  // interpreter-only: b kLrFn | +4: mflr r9 ; mtlr r10 ; blr  // an import slot whose target is interpreter-only code: addi ; blr

// ---- guest functions in the generator's form ----
void imp_leaf(Cpu* c) { nwii_swhd_import(c, kLeaf); }
void imp_exit(Cpu* c) { nwii_swhd_import(c, kExit); }

void f_add(Cpu* c) {
    PPC_ENTER(kAdd);
    c->r[5] += c->r[3];
}

void f_cb(Cpu* c) {
    PPC_ENTER(kCb);
    c->r[7] += 1;
    c->f[14].ps0 += 1.0;
}

// r30 = rounds
void f_main(Cpu* c) {
    PPC_ENTER(kMain);
    const uint32_t rounds = c->r[30];
    double f14 = c->f[14].ps0;  // callee-saved FPR in a local across every call kind
    for (uint32_t i = 0; i < rounds; ++i) {
        const uint32_t r3 = i;
        c->r[3] = r3;
        c->lr = kMain + 0x10;
        imp_leaf(c);
        c->r[3] = r3;
        c->lr = kMain + 0x14;
        f_add(c);
        {
            uint32_t t = kAdd;
            c->lr = kMain + 0x18;
            c->pc = t;
            c->r[3] = r3;
            PPC_ICALL(c, t);
        }
        {
            uint32_t t = kLeaf2;
            c->lr = kMain + 0x1C;
            c->pc = t;
            c->r[3] = r3;
            PPC_ICALL(c, t);
            if (c->lr != kMain + 0x1C) c->r[11] += 1;  // lr after an indirect call = its return address
        }
        {
            uint32_t t = kInterp;
            c->lr = kMain + 0x20;
            c->pc = t;
            PPC_ICALL(c, t);
        }
        f14 += 0.5;
        PPC_LOOP();
    }
    c->f[14].ps0 = f14;
    c->lr = kMain + 0x24;
    imp_exit(c);
}

// r3 = iterations; r9 += iterations
void f_spin(Cpu* c) {
    PPC_ENTER(kSpin);
    uint32_t acc = c->r[9];
    const uint32_t n = c->r[3];
    for (uint32_t k = 0; k < n; ++k) {
        acc += 1;
        PPC_LOOP_WB(c->r[9] = acc;);  // swhd_glue.py --rewrite form: the live local reaches the parked context
    }
    c->r[9] = acc;
}

void f_spin_main(Cpu* c) {
    PPC_ENTER(kSpinMain);
    c->lr = kSpinMain + 0x8;
    f_spin(c);
    c->lr = kSpinMain + 0xC;
    imp_exit(c);
}

// parallel: r30 = rounds. Per round: an lwarx/stwcx. increment of the shared word, a direct import (atomic add;
// some calls reschedule first), an indirect call into interpreter-only code, a loop back-edge. Then exit.
void imp_par(Cpu* c) { nwii_swhd_import(c, kParImp); }
void f_par(Cpu* c) {
    PPC_ENTER(kPar);
    const uint32_t rounds = c->r[30];
    for (uint32_t i = 0; i < rounds; ++i) {
        do {
            const uint32_t v = ppc_lwarx(c, kShared);
            ppc_stwcx(c, kShared, v + 1);
        } while (!c->cr[2]);
        c->r[3] = i;
        c->lr = kPar + 0x10;
        imp_par(c);
        {
            uint32_t t = kInterp;
            c->lr = kPar + 0x14;
            c->pc = t;
            PPC_ICALL(c, t);
        }
        PPC_LOOP();
    }
    c->lr = kPar + 0x18;
    imp_exit(c);
}

// A direct import to code only the interpreter has (no HLE handler at the slot), 50 times; the word after the
// call site in guest memory is 0 (an illegal instruction): running on past the return would fault.
void f_imp_main(Cpu* c) {
    PPC_ENTER(kImpMain);
    for (int i = 0; i < 50; ++i) {
        c->lr = kImpMain + 0x40;
        nwii_swhd_import(c, kImpCode);
    }
    c->lr = kImpMain + 0x44;
    imp_exit(c);
}

void f_task_main(Cpu* c) {
    PPC_ENTER(kTaskMain);
    uint32_t r9 = c->r[9];  // a local across the site
    uint32_t seen = 0;
    for (int i = 0; i < 5; ++i) {
        nwii_swhd_site(c, kTaskHook);
        r9 += 1;
        seen += c->r[12];  // what the trampoline left in the context reaches the generated code
    }
    c->r[9] = r9;
    c->r[11] = seen;
    c->lr = kTaskMain + 0x40;
    imp_exit(c);
}

void f_imp_quantum(Cpu* c) {
    PPC_ENTER(kImpQ);
    const uint32_t n = c->r[29];
    for (uint32_t i = 0; i < n; ++i) {
        c->r[3] = 1;
        c->lr = kImpQ + 0x10;
        nwii_swhd_import(c, kLeaf2);
    }
    c->lr = kImpQ + 0x14;
    imp_exit(c);
}

void f_lr_fn(Cpu* c) {
    PPC_ENTER(kLrFn);
    c->r[7] += 1;
    c->r[1] += 0x30;           // the caller's frame
    c->lr = kLrCode + 4;       // mtlr r0 (the caller's saved LR), then blr
}

const NwiiSwhdEntry kFuncs[] = {
    {kMain, &f_main}, {kAdd, &f_add}, {kCb, &f_cb}, {kSpinMain, &f_spin_main}, {kSpin, &f_spin}, {kPar, &f_par},
    {kImpMain, &f_imp_main}, {kTaskMain, &f_task_main}, {kLrFn, &f_lr_fn}, {kImpQ, &f_imp_quantum},
};
// As the glue's constructor registers a module (tools/swhd_glue.py); swhd_rt.c holds ppc_mem_base_var.
const NwiiSwhdModule kModule = {kFuncs, sizeof kFuncs / sizeof kFuncs[0], "test", "-", 0, nullptr, &ppc_mem_base_var};

// ---- fiber ----
struct FiberProbe {
    sw::Fiber* self{};
    int step{};
    double fp{};
};
void fiber_body(void* arg) {
    auto* p = static_cast<FiberProbe*>(arg);
    for (int i = 0; i < 3; ++i) {
        p->step = i + 1;
        p->fp += 0.25;
        p->self->yield();
    }
    p->step = 100;
}

void test_fiber() {
    FiberProbe probe;
    sw::Fiber fiber(&fiber_body, &probe, 64 * 1024);
    probe.self = &fiber;
    volatile double keep = 3.5;  // a callee-saved FP register of the owner across the switches
    double owner = keep;
    for (int i = 0; i < 3; ++i) {
        fiber.resume();
        test::require(probe.step == i + 1, "fiber: step after resume");
        test::require(!fiber.finished(), "fiber: not finished while yielding");
        owner *= 2.0;
    }
    fiber.resume();
    test::require(probe.step == 100 && fiber.finished(), "fiber: entry returned");
    test::require(probe.fp == 0.75, "fiber: FP state in the fiber");
    test::require(owner == keep * 8.0, "fiber: owner FP state");
}

// ---- conversion ----
void test_convert() {
    CPUContext a;
    for (int i = 0; i < 32; ++i) {
        a.gpr[i] = 0x01010101u * static_cast<uint32_t>(i + 1);
        const double d0 = i * 1.5 - 7.0, d1 = -i * 0.25;
        std::memcpy(&a.fpr[i][0], &d0, 8);
        std::memcpy(&a.fpr[i][1], &d1, 8);
    }
    for (int i = 0; i < 8; ++i) a.cr[i] = static_cast<uint8_t>((i * 5 + 3) & 0xF);
    a.xer = 0xA0000045u;  // SO, CA, byte count 0x45
    a.lr = 0x02001234;
    a.ctr = 0x55;
    a.fpscr = 0x80000000u;
    for (int i = 0; i < 8; ++i) a.gqr[i] = 0x00070007u * static_cast<uint32_t>(i);
    a.pc = 0x02000040;
    a.reservation_valid = true;
    Cpu c{};
    sw::to_cpu(a, &c);
    test::require(c.cr[0 * 4 + 0] == 0 && c.cr[0 * 4 + 2] == 1 && c.cr[0 * 4 + 3] == 1, "convert: cr0 0b0011");
    test::require(c.cr[1 * 4 + 0] == 1 && c.cr[1 * 4 + 1] == 0, "convert: cr1 0b1000");
    test::require(c.xer_so == 1 && c.xer_ov == 0 && c.xer_ca == 1 && c.xer_bc == 0x45, "convert: xer");
    test::require(c.f[3].ps0 == 3 * 1.5 - 7.0 && c.f[3].ps1 == -0.75, "convert: fpr pair");
    test::require(c.pc == a.pc && c.lr == a.lr && c.ctr == a.ctr, "convert: pc lr ctr");
    CPUContext b;
    b.reservation_valid = true;
    sw::from_cpu(&c, b);
    test::require(b.gpr == a.gpr && b.fpr == a.fpr && b.cr == a.cr && b.xer == a.xer, "convert: round trip regs");
    test::require(b.lr == a.lr && b.ctr == a.ctr && b.fpscr == a.fpscr && b.gqr == a.gqr, "convert: round trip spr");
    test::require(!b.reservation_valid, "convert: reservation dropped at a boundary");
}

// ---- threads ----
struct World {
    ExecutionImage image;
    std::optional<Executor> executor;
    uint32_t leaf_calls{}, retries{}, sync_cbs{}, injected{}, inj_done{};
    std::vector<CPUContext> sync_saved;
    std::optional<CPUContext> inj_saved;
    std::atomic<uint32_t> exits_atomic{}, par_calls{}, par_retries{}, par_inj_done{};
    std::atomic<uint64_t> par_sum{};
    std::mutex par_mutex;
    std::map<const CPUContext*, CPUContext> par_saved;

    World() {
        image.memory = GuestMemory(GmemMode::fast);
        image.memory.map(0x02000000, 0x10000, {true, true, true});
        // kInterp: addi r8,r8,1 ; blr (big-endian)
        image.memory.write32(kInterp, 0x39080001u, 0);
        image.memory.write32(kInterp + 4, 0x4E800020u, 0);
        image.memory.write32(kLoop, 0x7D4903A6u, 0);
        image.memory.write32(kLoop + 4, 0x39080001u, 0);
        image.memory.write32(kLoop + 8, 0x4200FFFCu, 0);
        image.memory.write32(kLoop + 12, 0x4E800020u, 0);
        const uint32_t bl_add = 0x48000001u | ((kAdd - (kTaskLoop + 4)) & 0x03FFFFFCu);
        const uint32_t loop[] = {0x39290001u, bl_add, 0x39080001u, 0x2C090005u, 0x4180FFF0u, 0x7D4803A6u, 0x4E800020u};
        for (uint32_t i = 0; i < 7; ++i) image.memory.write32(kTaskLoop + 4 * i, loop[i], 0);
        for (uint32_t i = 0; i < 10; ++i) image.memory.write32(kNatCode + 4 * i, 0x39CE0001u, 0);
        image.memory.write32(kNatCode + 0x28, 0x7D4803A6u, 0);
        image.memory.write32(kNatCode + 0x2C, 0x4E800020u, 0);
        image.memory.write32(kLrCode, 0x4BFFFF00u, 0);      // b kLrFn
        image.memory.write32(kLrCode + 4, 0x7D2802A6u, 0);  // mflr r9
        image.memory.write32(kLrCode + 8, 0x7D4803A6u, 0);  // mtlr r10
        image.memory.write32(kLrCode + 12, 0x4E800020u, 0); // blr
        image.memory.write32(kLrFn, 0x4E800020u, 0);        // (guest copy of the function: blr)
        // kFwdLoop: mtctr r10 | addi r8,r8,1 ; andi. r0,r8,1 ; beq +8 | addi r7,r7,1 | b +4 | bdnz -0x14 | blr
        const uint32_t fwd[] = {0x7D4903A6u, 0x39080001u, 0x71000001u, 0x41820008u,
                                0x38E70001u, 0x48000004u, 0x4200FFECu, 0x4E800020u};
        for (uint32_t i = 0; i < 8; ++i) image.memory.write32(kFwdLoop + 4 * i, fwd[i], 0);
        image.memory.write32(kImpCode, 0x39080001u, 0);
        image.memory.write32(kImpCode + 4, 0x4E800020u, 0);
        for (uint32_t a : {kLeaf, kLeaf2, kExit, kCbRet, kInjRet, kParImp, kParRet, kTaskTramp, kTaskTramp2})
            image.imports.emplace(a, nwii::runtime::ImportTarget{"test", "imp"});
        executor.emplace(image);
        Executor& e = *executor;
        e.register_hle(kLeaf, [this](CPUContext& cpu, GuestMemory&) {
            ++leaf_calls;
            if (leaf_calls % 997 == 0) {  // nothing done yet: runs again after the reschedule
                ++retries;
                return HleAction::reschedule;
            }
            cpu.gpr[4] += cpu.gpr[3];
            if (leaf_calls % 7 == 0) {  // a synchronous guest callback, as Machine::call_guest_function
                ++sync_cbs;
                CPUContext saved = cpu;
                saved.pc = cpu.lr;
                sync_saved.push_back(saved);
                cpu.pc = kCb;
                cpu.lr = kCbRet;
                return HleAction::resume;
            }
            return HleAction::return_to_lr;
        });
        e.register_hle(kLeaf2, [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[6] += cpu.gpr[3];
            return HleAction::return_to_lr;
        });
        e.register_hle(kCbRet, [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t r7 = cpu.gpr[7];
            uint64_t f14 = cpu.fpr[14][0];
            cpu = sync_saved.back();
            sync_saved.pop_back();
            cpu.gpr[7] = r7;
            cpu.fpr[14][0] = f14;
            return HleAction::resume;
        });
        // An injected callback is invisible to the thread (Machine restores the whole saved context): count its
        // runs here (r7 of the callback ran +1 on the saved value).
        e.register_hle(kInjRet, [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[7] == inj_saved->gpr[7] + 1) ++inj_done;
            cpu = *inj_saved;
            inj_saved.reset();
            return HleAction::resume;
        });
        e.register_hle(kExit, [this](CPUContext&, GuestMemory&) {
            exits_atomic.fetch_add(1);
            return HleAction::exit;
        });
        // parallel: thread-safe handlers (the runtime's HLE gate is not in this test)
        e.register_hle(kParImp, [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t n = par_calls.fetch_add(1) + 1;
            if (n % 13 == 0 && cpu.gpr[20] != cpu.gpr[3] + 1) {  // retry once per call: reschedule, nothing done
                cpu.gpr[20] = cpu.gpr[3] + 1;
                par_retries.fetch_add(1);
                return HleAction::reschedule;
            }
            cpu.gpr[4] += cpu.gpr[3];
            par_sum.fetch_add(cpu.gpr[3]);
            return HleAction::return_to_lr;
        });
        e.register_hle(kParRet, [this](CPUContext& cpu, GuestMemory&) {
            std::lock_guard<std::mutex> hold(par_mutex);
            const auto it = par_saved.find(&cpu);
            if (cpu.gpr[7] == it->second.gpr[7] + 1) par_inj_done.fetch_add(1);
            cpu = it->second;
            par_saved.erase(it);
            return HleAction::resume;
        });
    }
};

// Word off: run_slice is the block path (here the interpreter, which has no code at kMain: a fault, no fiber).
void test_word_off() {
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(false);
    World w;
    CPUContext a;
    a.pc = kMain;
    const auto s = w.executor->run_slice(a, 1000, 0x1000);
    test::require(s.category == SliceCategory::terminal && s.terminal &&
                      s.terminal->category == StopCategory::guest_fault,
                  "word off: the interpreter ran kMain");
    test::require(sw::stats().slices == 0 && w.leaf_calls == 0, "word off: no SWHD slice");
}

void test_threads() {
    constexpr bool swhd_on = true;
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(true);
    World w;
    Executor& e = *w.executor;
    constexpr uint32_t kRounds = 20000;
    constexpr uint32_t kSpinN = 40000000;
    CPUContext a;
    a.pc = kMain;
    a.lr = kExit;
    a.gpr[30] = kRounds;
    a.gpr[1] = 0x0200F000;
    const double f14_0 = 2.0;
    std::memcpy(&a.fpr[14][0], &f14_0, 8);
    CPUContext b;
    b.pc = kSpinMain;
    b.gpr[3] = kSpinN;
    b.gpr[1] = 0x0200E000;
    bool a_done = false, b_done = false, b_restarted = false, b_live = false;
    uint32_t a_quanta = 0, b_quanta = 0;
    const uint64_t quantum = swhd_on ? 20000 : 2000;  // instructions (SWHD: ns at IPNS 1)
    for (int turn = 0; turn < 2000000 && !(a_done && b_done); ++turn) {
        if (!a_done) {
            const auto s = e.run_slice(a, a.instruction_count + quantum, 0x1000);
            if (s.category == SliceCategory::terminal) {
                test::require(s.terminal && s.terminal->category == StopCategory::guest_exit, "A: exits");
                a_done = true;
            } else if (s.category == SliceCategory::quantum) {
                ++a_quanta;
                // Machine::begin_callback on a preempted thread: every 2nd quantum stop
                if (swhd_on && a_quanta % 2 == 0 && !w.inj_saved) {
                    ++w.injected;
                    w.inj_saved = a;
                    a.pc = kCb;
                    a.lr = kInjRet;
                }
            }
        }
        if (!b_done) {
            const auto s = e.run_slice(b, b.instruction_count + quantum, 0x2000);
            if (s.category == SliceCategory::terminal) {
                test::require(s.terminal && s.terminal->category == StopCategory::guest_exit, "B: exits");
                b_done = true;
            } else if (s.category == SliceCategory::quantum) {
                ++b_quanta;
                if (b.gpr[9] != 0) b_live = true;  // a loop yield published the live count (review MUST 2)
                if (b_quanta == 2 && !b_restarted) {  // OSExitThread from outside + recreate (fresh context)
                    b_restarted = true;
                    sw::thread_finished(0x2000);
                    b = CPUContext{};
                    b.pc = kSpinMain;
                    b.gpr[3] = kSpinN;
                    b.gpr[1] = 0x0200E000;
                }
            }
        }
    }
    test::require(a_done && b_done, "threads: both finish");
    const uint64_t sum = static_cast<uint64_t>(kRounds) * (kRounds - 1) / 2;
    std::printf("swhd_cpu_test A: r4=%u r5=%u r6=%u r7=%u r8=%u leaf=%u retries=%u sync=%u injected=%u quanta=%u\n",
                a.gpr[4], a.gpr[5], a.gpr[6], a.gpr[7], a.gpr[8], w.leaf_calls, w.retries, w.sync_cbs, w.injected,
                a_quanta);
    test::require(a.gpr[4] == static_cast<uint32_t>(sum), "A: direct import results (r4)");
    test::require(a.gpr[5] == static_cast<uint32_t>(2 * sum), "A: direct + indirect call results (r5)");
    test::require(a.gpr[6] == static_cast<uint32_t>(sum), "A: indirect import results (r6)");
    test::require(a.gpr[8] == kRounds, "A: interpreted code (r8)");
    test::require(a.gpr[11] == 0, "A: lr after an indirect import call (r11)");
    test::require(a.gpr[7] == w.sync_cbs, "A: every synchronous callback ran once (r7)");
    test::require(w.inj_done == w.injected, "A: every injected callback ran once, invisibly");
    double f14;
    std::memcpy(&f14, &a.fpr[14][0], 8);
    test::require(f14 == f14_0 + kRounds * 0.5, "A: FPR local kept across calls and yields");
    test::require(w.retries > 0 && w.sync_cbs > 0 && w.injected > 0, "A: retries, sync and injected callbacks");
    test::require(b.gpr[9] == kSpinN, "B: loop count after yields (r9)");
    test::require(b_live, "B: a thread parked at a loop yield shows its live registers (PPC_LOOP_WB)");
    test::require(w.exits_atomic.load() == 2, "two exits");
    const auto st = sw::stats();
    std::printf("swhd_cpu_test threads: slices=%llu wait=%llu quantum=%llu loop=%llu imports=%llu calls=%llu "
                "interp=%llu injected=%llu nested_max=%llu fibers=%llu freed=%llu a_quanta=%u b_quanta=%u\n",
                (unsigned long long)st.slices, (unsigned long long)st.yields_wait,
                (unsigned long long)st.yields_quantum, (unsigned long long)st.yields_loop,
                (unsigned long long)st.imports, (unsigned long long)st.calls,
                (unsigned long long)st.interp_steps, (unsigned long long)st.injected,
                (unsigned long long)st.nested_max, (unsigned long long)st.fibers,
                (unsigned long long)st.fibers_freed, a_quanta, b_quanta);
    test::require(st.yields_loop > 0 && b_quanta > 2, "B: loop yields ended slices");
    test::require(st.yields_wait >= w.retries, "reschedules yield");
    test::require(st.injected == w.injected, "every injected callback seen");
    test::require(st.interp_steps >= kRounds, "the block path ran kInterp");
    test::require(st.step_ns > 0, "normal-path time is counted (SWHD-CPU step_ms)");
    test::require(st.fibers == 3 && st.fibers_freed == 3, "fibers: A, B, B again; all freed");
}

// A thread whose context is in code the module has no entry for (a loaded state stopped mid-function): the block
// path runs it in steps of NWIIU_SWHD_STEP instructions (a run of blocks each), not one block per step.
void test_block_runs() {
    unsetenv("NWIIU_SWHD_STEP");  // the default: one block after a module call, doubling while none is reached
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(true);
    World w;
    constexpr uint32_t kN = 20000;
    CPUContext c;
    c.pc = kLoop;
    c.lr = kExit;
    c.gpr[10] = kN;
    c.gpr[1] = 0x0200D000;
    bool done = false;
    for (int turn = 0; turn < 100000 && !done; ++turn) {
        const auto s = w.executor->run_slice(c, c.instruction_count + 200000, 0x3000);
        done = s.category == SliceCategory::terminal;
    }
    const auto st = sw::stats();
    std::printf("swhd_cpu_test block runs: r8=%u steps=%llu\n", c.gpr[8], (unsigned long long)st.interp_steps);
    test::require(done && w.exits_atomic.load() == 1, "block runs: the thread returned into its exit");
    test::require(c.gpr[8] == kN, "block runs: every iteration ran (r8)");
    test::require(st.interp_steps * 20 < kN, "block runs: a call-free loop runs in growing steps (NWIIU_SWHD_STEP_MAX)");
    // A direct import into interpreter-only code returns exactly at its call site.
    CPUContext d;
    d.pc = kImpMain;
    d.gpr[1] = 0x0200D000;
    bool d_done = false;
    for (int turn = 0; turn < 1000 && !d_done; ++turn) {
        const auto s = w.executor->run_slice(d, d.instruction_count + 200000, 0x3001);
        if (s.category == SliceCategory::terminal) {
            d_done = true;
            test::require(s.terminal && s.terminal->category == StopCategory::guest_exit,
                          "import to interpreter code: exits (no run past the return)");
        }
    }
    test::require(d_done && d.gpr[8] == 50, "import to interpreter code: 50 calls (r8)");
}

// A loaded state's call-free loop whose body has forward branches (w51's decompressor: one back-edge per 5 blocks):
// steps that stay inside the loop keep growing. Back-edge-only growth (a8ed9b0d) fell back to one block on every
// forward step, so the loop ran ~3 one-block steps per iteration and the loaded load finished ~1000 frames late.
void test_block_runs_forward() {
    unsetenv("NWIIU_SWHD_STEP");
    unsetenv("NWIIU_SWHD_STEP_MAX");
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(true);
    World w;
    constexpr uint32_t kN = 20000;
    CPUContext c;
    c.pc = kFwdLoop;
    c.lr = kExit;
    c.gpr[10] = kN;
    c.gpr[1] = 0x0200D000;
    bool done = false;
    for (int turn = 0; turn < 100000 && !done; ++turn) {
        const auto s = w.executor->run_slice(c, c.instruction_count + 200000, 0x3002);
        done = s.category == SliceCategory::terminal;
    }
    const auto st = sw::stats();
    std::printf("swhd_cpu_test forward loop: r7=%u r8=%u steps=%llu\n", c.gpr[7], c.gpr[8],
                (unsigned long long)st.interp_steps);
    test::require(done && w.exits_atomic.load() == 1, "forward loop: the thread returned into its exit");
    test::require(c.gpr[8] == kN && c.gpr[7] == kN / 2, "forward loop: every iteration and branch ran (r8, r7)");
    test::require(st.interp_steps * 20 < kN, "forward loop: steps grow across forward branches inside the loop");
    test::require(sw::step_stays_local(0x02BBBBA4u, 0x02BBBB04u) && sw::step_stays_local(0x02BBBB04u, 0x02BBBB0Cu) &&
                      !sw::step_stays_local(0x02BBBB04u, 0x02C2F9A0u) && !sw::step_stays_local(0x02C2F9A0u, 0x02BBBB04u) &&
                      !sw::step_stays_local(0x02000000u, 0x02001000u) && sw::step_stays_local(0x02000000u, 0x02000FFCu),
                  "step_stays_local: 4 KiB either way");
}

// Parallel workers (NWIIU_SWHD_PARALLEL): 3 host threads take guest threads from one queue (a thread's next slice
// often runs on another worker: its fiber moves), inject callbacks into preempted threads, and the guest threads
// contend on one word with lwarx/stwcx.
// Deterministic injection: a thread in a call-free module loop ends slices only by loop yields (quantum), so the
// injected-callback path (Machine::begin_callback on a preempted fiber) is taken on every run, not left to load.
void test_injected_spin() {
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(true);
    World w;
    Executor& e = *w.executor;
    constexpr uint32_t kN = 4000000;
    CPUContext t;
    t.pc = kSpinMain;
    t.gpr[3] = kN;
    t.gpr[1] = 0x0200E000;
    t.gpr[7] = 11;
    int injected = 0, quanta = 0;
    bool done = false;
    for (int turn = 0; turn < 200000 && !done; ++turn) {
        const auto sl = e.run_slice(t, t.instruction_count + 20000, 0x6000);
        if (sl.category == SliceCategory::terminal) {
            test::require(sl.terminal && sl.terminal->category == StopCategory::guest_exit, "spin injection: exits");
            done = true;
        } else if (sl.category == SliceCategory::quantum && ++quanta == 1) {
            std::lock_guard<std::mutex> hold(w.par_mutex);
            w.par_saved.emplace(&t, t);
            t.pc = kCb;
            t.lr = kParRet;
            ++injected;
        }
    }
    std::printf("swhd_cpu_test spin injection: quanta=%d injected=%d done=%u r9=%u\n", quanta, injected,
                w.par_inj_done.load(), t.gpr[9]);
    test::require(done && w.exits_atomic.load() == 1, "spin injection: the thread exits");
    test::require(quanta >= 1 && injected == 1, "spin injection: a quantum stop came (loop yield) and a callback was injected");
    test::require(w.par_inj_done.load() == 1, "spin injection: the callback ran once");
    test::require(t.gpr[9] == kN && t.gpr[7] == 11, "spin injection: the loop resumed exactly (r9), callback invisible (r7)");
}

// Returns whether the timing-dependent paths (an stwcx. retry, an injected callback) were exercised; every
// correctness check is hard on each call.
bool test_parallel() {
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(true);
    World w;
    Executor& e = *w.executor;
    sw::prepare_executor(e);  // as the Executor constructor does with NWIIU_SWHD_CPU=1, before any worker
    constexpr int kThreads = 6, kWorkers = 3;
    constexpr uint32_t kR = 3000;
    w.image.memory.write32(kShared, 0, 0);
    struct G {
        CPUContext ctx;
        uint32_t id{};
        int last_worker{-1};
        uint32_t quanta{};
        bool done{};
    };
    std::vector<G> g(kThreads);
    std::deque<int> queue;
    for (int i = 0; i < kThreads; ++i) {
        g[i].id = 0x5000u + static_cast<uint32_t>(i);
        g[i].ctx.pc = kPar;
        g[i].ctx.lr = kExit;
        g[i].ctx.gpr[30] = kR;
        g[i].ctx.gpr[1] = 0x0200C000u - static_cast<uint32_t>(i) * 0x400u;
        queue.push_back(i);
    }
    std::mutex qm;
    std::atomic<int> finished{0}, moves{0}, injected{0};
    std::atomic<bool> failed{false};
    auto worker = [&](int wid) {
        for (;;) {
            int i = -1;
            {
                std::lock_guard<std::mutex> hold(qm);
                if (!queue.empty()) {
                    i = queue.front();
                    queue.pop_front();
                }
            }
            if (i < 0) {
                if (finished.load() == kThreads) return;
                std::this_thread::yield();
                continue;
            }
            G& t = g[i];
            if (t.last_worker >= 0 && t.last_worker != wid) moves.fetch_add(1);
            t.last_worker = wid;
            // 2 us slices (not 20): an idle build Mac finished most slices by a reschedule before any quantum stop, so no
            // callback was injected (injected=0 on b1 01-01); short slices make quantum stops certain.
            const auto s = e.run_slice(t.ctx, t.ctx.instruction_count + 2000, t.id);
            if (s.category == SliceCategory::terminal) {
                if (!(s.terminal && s.terminal->category == StopCategory::guest_exit)) {
                    failed = true;
                    std::printf("parallel: thread %08X stopped: %s pc=%08X\n", t.id,
                                s.terminal ? s.terminal->reason.c_str() : "(no stop)", s.terminal ? s.terminal->pc : 0);
                }
                t.done = true;
                finished.fetch_add(1);
                continue;
            }
            if (s.category == SliceCategory::quantum && ++t.quanta % 3 == 0) {
                std::lock_guard<std::mutex> hold(w.par_mutex);
                if (!w.par_saved.contains(&t.ctx)) {  // Machine::begin_callback on a preempted thread
                    w.par_saved.emplace(&t.ctx, t.ctx);
                    t.ctx.pc = kCb;
                    t.ctx.lr = kParRet;
                    injected.fetch_add(1);
                }
            }
            std::lock_guard<std::mutex> hold(qm);
            queue.push_back(i);
        }
    };
    // The first slice decides (as the first slice of a run does, before the workers fan out).
    {
        const auto s0 = e.run_slice(g[0].ctx, g[0].ctx.instruction_count + 20000, g[0].id);
        test::require(s0.category != SliceCategory::terminal, "parallel: first slice");
    }
    std::vector<std::thread> pool;
    for (int k = 0; k < kWorkers; ++k) pool.emplace_back(worker, k);
    for (auto& th : pool) th.join();
    const auto st = sw::stats();
    const uint32_t shared = w.image.memory.read32(kShared, 0);
    std::printf("swhd_cpu_test parallel: shared=%u calls=%u retries=%u injected=%d done=%u moves=%d slices=%llu "
                "interp=%llu fibers=%llu freed=%llu\n",
                shared, w.par_calls.load(), w.par_retries.load(), injected.load(), w.par_inj_done.load(), moves.load(),
                (unsigned long long)st.slices, (unsigned long long)st.interp_steps, (unsigned long long)st.fibers,
                (unsigned long long)st.fibers_freed);
    test::require(!failed && finished.load() == kThreads, "parallel: every thread exits");
    test::require(shared == kThreads * kR, "parallel: lwarx/stwcx. increments under contention (none lost)");
    const uint64_t per = static_cast<uint64_t>(kR) * (kR - 1) / 2;
    test::require(w.par_sum.load() == kThreads * per, "parallel: import results");
    for (const G& t : g) {
        test::require(t.ctx.gpr[4] == static_cast<uint32_t>(per), "parallel: r4 per thread");
        test::require(t.ctx.gpr[8] == kR, "parallel: interpreter calls per thread (r8)");
    }
    const bool covered = w.par_retries.load() > 0 && injected.load() > 0;
    test::require(w.par_inj_done.load() == static_cast<uint32_t>(injected.load()),
                  "parallel: every injected callback ran once, invisibly");
    test::require(moves.load() > 0, "parallel: fibers resumed on another worker");
    test::require(st.fibers == kThreads && st.fibers_freed == kThreads, "parallel: every fiber freed");
    return covered;
}

// A TaskWait row under the tier: at the site the thread runs the row's trampoline, which parks (reschedule with
// pc still on it) and, on the next turn, hands back to the hook; the generated code then goes on.
void test_task_site() {
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(true);
    World w;
    uint32_t tramp_calls = 0, parks = 0;
    w.executor->register_hle(kTaskTramp, [&](CPUContext& cpu, GuestMemory&) {
        if (++tramp_calls % 2 == 1) {  // idle: park (the scheduler runs others; the check runs again after)
            ++parks;
            return HleAction::reschedule;
        }
        cpu.pc = kTaskHook;  // work: back to the hooked block
        cpu.gpr[12] = 2;
        return HleAction::reschedule;
    });
    sw::register_task_site(kTaskHook, kTaskTramp);
    CPUContext c;
    c.pc = kTaskMain;
    c.gpr[1] = 0x0200D000;
    c.gpr[9] = 100;
    bool done = false;
    int turns = 0;
    for (; turns < 1000 && !done; ++turns) {
        const auto s = w.executor->run_slice(c, c.instruction_count + 200000, 0x3100);
        done = s.category == SliceCategory::terminal;
    }
    std::printf("swhd_cpu_test task site: tramp=%u parks=%u r9=%u turns=%d\n", tramp_calls, parks, c.gpr[9], turns);
    test::require(done && w.exits_atomic.load() == 1, "task site: the thread ran to its exit");
    test::require(tramp_calls == 10 && parks == 5, "task site: the trampoline ran twice per site (park, then hand back)");
    test::require(c.gpr[9] == 105, "task site: the generated code went on after each site (r9)");
    test::require(c.gpr[11] == 10, "task site: the trampoline's registers reach the generated code (r11)");
    test::require(turns >= 6, "task site: each park was a reschedule (a turn of its own)");
    // A wait row that is busy: the generated code goes on without the trampoline (no turn given up).
    const uint32_t before = tramp_calls;
    c = CPUContext{};
    c.pc = kTaskMain;
    c.gpr[1] = 0x0200D000;
    int enters = 0;
    sw::register_task_site(kTaskHook, kTaskTramp, [&](const CPUContext&) { ++enters; return false; });
    done = false;
    for (int t = 0; t < 1000 && !done; ++t)
        done = w.executor->run_slice(c, c.instruction_count + 200000, 0x3101).category == SliceCategory::terminal;
    test::require(done && enters == 5 && tramp_calls == before && c.gpr[9] == 5, "task site: busy row skips the trampoline");
    // unsited rows: the module has no sites -> the registered row is reported; with the site listed -> nothing
    const auto count = [](const std::vector<std::string>& v, const char* what) {
        return std::count_if(v.begin(), v.end(), [&](const std::string& x) { return x.find(what) != std::string::npos; });
    };
    // two installed code-patch words of its own (test_code_patch_sites forgets its patches)
    GuestMemory pm(GmemMode::fast);
    pm.map(0x02100000, 0x1000, {true, true, true});
    pm.write32(0x02100010, 0x41800020u, 0);
    pm.write32(0x02100020, 0x41820010u, 0);
    test::require(nwii::runtime::code_patch::install(
                      pm, nwii::runtime::code_patch::parse("unsited", "02100010:41800020>48000020;02100020:41820010>60000000")),
                  "unsited: patch installed");
    const auto none = sw::unsited_rows(&kModule);
    test::require(count(none, "task row at 02000A10") == 1 && count(none, "code patch word at 02100010") == 1,
                  "unsited: task row and patch word without a module site are reported");
    static const uint32_t kSites[] = {kTaskHook, 0x02100010u, 0x02100020u};
    NwiiSwhdModule m2 = kModule;
    m2.sites = kSites;
    m2.site_count = 3;
    test::require(sw::unsited_rows(&m2).empty(), "unsited: listed sites are not reported");
    nwii::runtime::code_patch::reset_for_tests();
    sw::register_task_site(kTaskHook, 0);  // later tests: no row (a zero trampoline is never a site)
}

// A TaskWait-style native hook on the normal path (a loaded worker loop: a module call each round, the hook at its
// return address), with the default growing steps: the hook goes to the trampoline (park, then hand back with a
// bypass) and the hooked block runs once per round; busy, the hook hands the block back at once.
uint32_t g_loop_tramp = 0, g_loop_parks = 0;
bool g_loop_busy = false;
void loop_hook(CPUContext& cpu, GuestMemory&) {
    if (g_loop_busy) {
        nwii::runtime::request_patch_bypass(cpu, cpu.pc);  // work queued: the guest block runs
        return;
    }
    cpu.pc = kTaskTramp2;
}
void test_task_loop_native() {
    for (const bool busy : {false, true}) {
        unsetenv("NWIIU_SWHD_STEP");
        unsetenv("NWIIU_SWHD_STEP_MAX");
        sw::test_reset();
        nwii_swhd_register(&kModule);
        sw::test_force_on(true);
        World w;
        g_loop_tramp = g_loop_parks = 0;
        g_loop_busy = busy;
        w.executor->register_native(kTaskLoopHook, 3, &loop_hook);
        w.executor->register_hle(kTaskTramp2, [](CPUContext& cpu, GuestMemory&) {
            if (++g_loop_tramp % 2 == 1) {
                ++g_loop_parks;
                return HleAction::reschedule;
            }
            cpu.pc = kTaskLoopHook;
            nwii::runtime::request_patch_bypass(cpu, kTaskLoopHook);
            return HleAction::reschedule;
        });
        CPUContext l;
        l.pc = kTaskLoop;
        l.gpr[1] = 0x0200D000;
        l.gpr[3] = 2;
        l.gpr[10] = kExit;
        bool done = false;
        for (int t = 0; t < 1000 && !done; ++t)
            done = w.executor->run_slice(l, l.instruction_count + 200000, 0x3102).category == SliceCategory::terminal;
        const auto st = sw::stats();
        std::printf("swhd_cpu_test task loop (%s): tramp=%u parks=%u r5=%u r8=%u r9=%u calls=%llu\n", busy ? "busy" : "idle",
                    g_loop_tramp, g_loop_parks, l.gpr[5], l.gpr[8], l.gpr[9], (unsigned long long)st.calls);
        test::require(done && w.exits_atomic.load() == 1, "task loop: the loop exits");
        test::require(l.gpr[5] == 10 && st.calls >= 5, "task loop: the module function ran every round (r5, calls)");
        test::require(l.gpr[8] == 5 && l.gpr[9] == 5, "task loop: the hooked block ran once per round");
        if (busy)
            test::require(g_loop_tramp == 0, "task loop: busy, no trampoline");
        else
            test::require(g_loop_tramp == 10 && g_loop_parks == 5, "task loop: idle, the trampoline each round (park, hand back)");
    }
}

// Normal-path code (a loaded state's unfinished function) reaches a module epilogue helper by a plain b: the
// dispatch loop goes on where the helper's blr went (c->lr), not at the LR the helper was entered with.
void test_lr_after_module_call() {
    unsetenv("NWIIU_SWHD_STEP");  // the default (1): one block per step, the step ends at the callee's entry
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(true);
    {
        World w;
        CPUContext c;
        c.pc = kLrCode;
        c.gpr[1] = 0x0200D000;
        c.gpr[10] = kExit;
        c.lr = kLrCode + 0x40;  // LR at the b: stale (0 there: an illegal word, the thread would stop)
        bool done = false;
        for (int t = 0; t < 1000 && !done; ++t)
            done = w.executor->run_slice(c, c.instruction_count + 200000, 0x3200).category == SliceCategory::terminal;
        test::require(done && w.exits_atomic.load() == 1, "lr: the code returned into its exit");
        test::require(c.gpr[7] == 1, "lr: the module function ran (r7)");
        test::require(c.gpr[9] == kLrCode + 4, "lr: went on at the helper's blr target (mflr reads it)");
        test::require(c.gpr[1] == 0x0200D030, "lr: the helper popped the frame (r1)");
    }
}

// asa-mac-swhdcpu: a quantum ends at the first import past the deadline (not at the ticker's next pass).
void test_import_quantum() {
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(true);
    World w;
    CPUContext c;
    c.pc = kImpQ;
    c.gpr[1] = 0x0200D000;
    c.gpr[29] = 200000;
    c.lr = kExit;
    const auto s0 = w.executor->run_slice(c, c.instruction_count + 1, 0x3300);  // deadline 1 ns away
    std::printf("swhd_cpu_test import quantum: first slice %d, r6=%u\n", static_cast<int>(s0.category), c.gpr[6]);
    test::require(s0.category == SliceCategory::quantum && c.gpr[6] <= 2,
                  "import quantum: the slice ended at the first import past its deadline");
    bool done = false;
    for (int t = 0; t < 2000000 && !done; ++t)
        done = w.executor->run_slice(c, c.instruction_count + 20000, 0x3300).category == SliceCategory::terminal;
    test::require(done && c.gpr[6] == 200000, "import quantum: every import ran once across the slices (r6)");
}

// Code patches under the tier: a bc on one CR bit made unconditional (or a nop) is honoured at a site hook.
void test_code_patch_sites() {
    test::require(sw::forced_cr(0x02B38D7C, 0x41800020, 0x48000020).value().bit == 0 &&
                      sw::forced_cr(0x02B38D7C, 0x41800020, 0x48000020)->value == 1,
                  "blt -> b: cr0.lt forced 1");
    test::require(sw::forced_cr(0x1000, 0x40800020, 0x48000020)->value == 0, "bge -> b: lt forced 0");
    test::require(sw::forced_cr(0x1000, 0x41820010, 0x60000000)->bit == 2 &&
                      sw::forced_cr(0x1000, 0x41820010, 0x60000000)->value == 0,
                  "beq -> nop: eq forced 0");
    test::require(sw::forced_cr(0x1000, 0x4082FFD0, 0x4BFFFFD0)->value == 0, "bne back -> b back: eq 0");
    test::require(sw::forced_cr(0x1000, 0x419E0010, 0x60000000)->value == 0 &&
                      sw::forced_cr(0x1000, 0x419E0010, 0x60000000)->bit == 30,
                  "beq cr7 -> nop: bit 30");
    test::require(!sw::forced_cr(0x1000, 0x41800020, 0x48000024), "another target refused");
    test::require(!sw::forced_cr(0x1000, 0x42000020, 0x48000020), "bdnz refused (CTR)");
    test::require(!sw::forced_cr(0x1000, 0x41000020, 0x48000020), "bdnzt refused (CTR and a CR bit)");
    test::require(sw::plausible_return(0x02CB2B44u, 0) && sw::plausible_return(0xFFFE0010u, 0) &&
                      sw::plausible_return(0xFFFF0FF8u, 0) && sw::plausible_return(0xC0000000u, 0xC0000000u),
                  "plausible returns: code, stop pages, sentinel");
    test::require(!sw::plausible_return(0x3F800000u, 0) && !sw::plausible_return(0x02000002u, 0) &&
                      !sw::plausible_return(0xFFFD0000u, 0) && !sw::plausible_return(0, 1),
                  "odd returns: a float, unaligned, beside the stop pages, zero");
    test::require(!sw::forced_cr(0x1000, 0x41880020, 0x48000020) && !sw::forced_cr(0x1000, 0x41930020, 0x48000020),
                  "cr2 / cr4 bits refused (nonvolatile)");
    test::require(sw::forced_cr(0x1000, 0x41940020, 0x48000020)->bit == 20, "cr5 bit accepted");
    test::require(!sw::forced_cr(0x1000, 0x41800021, 0x48000021), "bcl refused (link)");
    test::require(!sw::forced_cr(0x1000, 0x41800020, 0x38600000), "new word neither b nor nop refused");
    test::require(!sw::forced_cr(0x1000, 0x48000020, 0x60000000), "old word not a bc refused");
    // nwii_swhd_site with an installed patch: the original branch's bit is forced; other addresses untouched
    GuestMemory mem(GmemMode::fast);
    mem.map(0x02100000, 0x1000, {true, true, true});
    mem.write32(0x02100010, 0x41800020u, 0);
    mem.write32(0x02100020, 0x41820010u, 0);
    test::require(nwii::runtime::code_patch::install(
                      mem, nwii::runtime::code_patch::parse("swhdsite", "02100010:41800020>48000020;02100020:41820010>60000000")),
                  "patch installed");
    Cpu c{};
    c.cr[0] = 0;
    c.cr[2] = 1;
    c.cr[5] = 7;
    nwii_swhd_site(&c, 0x02100010);
    test::require(c.cr[0] == 1, "site: blt made always taken (lt=1)");
    nwii_swhd_site(&c, 0x02100020);
    test::require(c.cr[2] == 0, "site: beq made never taken (eq=0)");
    c.cr[0] = 0;
    nwii_swhd_site(&c, 0x02100030);
    test::require(c.cr[0] == 0 && c.cr[5] == 7, "site without a patch changes nothing");
    // the installed words are process-wide: test_task_site's unsited_rows count must not see these two
    nwii::runtime::code_patch::reset_for_tests();
}

// A native block registered at normal-path code (a native hook: BpeLoop, TaskWait) runs with one-block steps
// (the default): the step widens to the block's size instead of handing it to the interpreter.
void nat_hook(CPUContext& cpu, GuestMemory&) {
    cpu.gpr[14] = 77;
    cpu.instruction_count += 10;
    cpu.pc = kNatCode + 0x28;
}
void test_native_hook_on_normal_path() {
    unsetenv("NWIIU_SWHD_STEP");
    sw::test_reset();
    nwii_swhd_register(&kModule);
    sw::test_force_on(true);
    World w;
    w.executor->register_native(kNatCode, 10, &nat_hook);
    CPUContext c;
    c.pc = kNatCode;
    c.gpr[1] = 0x0200D000;
    c.gpr[10] = kExit;
    bool done = false;
    for (int t = 0; t < 1000 && !done; ++t)
        done = w.executor->run_slice(c, c.instruction_count + 200000, 0x3300).category == SliceCategory::terminal;
    test::require(done && w.exits_atomic.load() == 1, "native hook: the code returned into its exit");
    test::require(c.gpr[14] == 77, "native hook: the registered block ran (not the interpreter's words)");
}

// ASA (asa-mac-swhdcpu): the generated code stores straight into the arena; a checked read (an HLE handler: the
// first FSOpenFileAsync's async data on a fresh stack page) saw zeros until prepare_memory touched every mapped page.
// Last: fault-mode coherence is process-wide.
void test_untouched_pages() {
    GuestMemory mem(GmemMode::fast);
    mem.map(0x4FF00000, 0x100000, {true, true, false});
    uint8_t* p = mem.checked_span(0x4FF00000, 4, 0, nwii::runtime::MemoryAccess::read);
    test::require(p != nullptr, "arena span");
    uint8_t* const base = p - 0x4FF00000u;
    const uint8_t bytes[4] = {0x02, 0x6C, 0x6B, 0x38};
    std::memcpy(base + 0x4FFFE77Cu, bytes, 4);  // what generated code does (no touch)
    test::require(mem.read32(0x4FFFE77C, 0) == 0, "before: an untouched page reads as zeros (the ASA stop)");
    test::require(sw::prepare_memory(mem), "prepare_memory: arena takes unchecked accesses");
    test::require(mem.read32(0x4FFFE77C, 0) == 0x026C6B38u, "after: the checked read sees the generated store");
    mem.map(0x50000000, 0x2000, {true, true, false});
    std::memcpy(base + 0x50001000u, bytes, 4);
    test::require(mem.read32(0x50001000, 0) == 0x026C6B38u, "a later mapping is touched too");
}

}  // namespace

int main() {
    // Loop yields after 50 us past the deadline (the default 2 ms would make the spin run long).
    setenv("NWIIU_SWHD_LOOP_US", "50", 1);
    setenv("NWIIU_SWHD_TICK_US", "20", 1);
    // asa-mac-swhdcpu: callee-saved write-backs before direct calls stay in NativeU's form (GC roots in Cpu / stack)
    int wb_probe = 0;
    PPC_WB_SAVED(wb_probe = 1);
    test::require(wb_probe == 1, "PPC_WB_SAVED keeps the store under NWIIU_SWHD");
    test_fiber();
    test_convert();
    test_threads();
    test_block_runs();
    test_block_runs_forward();
    test_injected_spin();  // deterministic: the injected-callback path on every run
    if (std::getenv("SWHD_CPU_TEST_SKIP_PARALLEL") == nullptr) {  // mutant runs skip the timing-dependent case
        bool covered = false;
        for (int attempt = 0; attempt < 4 && !covered; ++attempt) covered = test_parallel();  // a loaded machine may need more
        // Coverage, not correctness: on a loaded machine the import's reschedule can end every slice before a tick
        // preempts one (no injection point). Correctness was checked on every attempt, and test_injected_spin
        // proves the injection path deterministically; say so instead of failing.
        if (!covered) std::printf("swhd_cpu_test parallel: COVERAGE-MISS (no injected callback in 4 attempts)\n");
    }
    test_word_off();
    test_code_patch_sites();
    test_task_site();
    test_lr_after_module_call();
    test_import_quantum();
    test_untouched_pages();
    test_native_hook_on_normal_path();
    test_task_loop_native();
    std::printf("swhd_cpu_test: ok\n");
    return 0;
}

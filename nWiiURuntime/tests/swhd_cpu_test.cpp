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
//   word off   test_force_on(false): run_slice is the block path (interpreter here).
#undef NDEBUG
#define NWIIU_SWHD 1
#include "../swhd/ppc.h"

#include "runtime/executor.h"
#include "runtime/swhd_cpu.h"
#include "test_support.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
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
        PPC_LOOP();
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

const NwiiSwhdEntry kFuncs[] = {
    {kMain, &f_main}, {kAdd, &f_add}, {kCb, &f_cb}, {kSpinMain, &f_spin_main}, {kSpin, &f_spin},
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
    uint32_t leaf_calls{}, retries{}, sync_cbs{}, injected{}, inj_done{}, exits{};
    std::vector<CPUContext> sync_saved;
    std::optional<CPUContext> inj_saved;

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
        for (uint32_t a : {kLeaf, kLeaf2, kExit, kCbRet, kInjRet})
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
            ++exits;
            return HleAction::exit;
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
    bool a_done = false, b_done = false, b_restarted = false;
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
    test::require(w.exits == 2, "two exits");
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
    test::require(st.fibers == 3 && st.fibers_freed == 3, "fibers: A, B, B again; all freed");
}

// A thread whose context is in code the module has no entry for (a loaded state stopped mid-function): the block
// path runs it in steps of NWIIU_SWHD_STEP instructions (a run of blocks each), not one block per step.
void test_block_runs() {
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
    test::require(done && w.exits == 1, "block runs: the thread returned into its exit");
    test::require(c.gpr[8] == kN, "block runs: every iteration ran (r8)");
    test::require(st.interp_steps * 20 < kN, "block runs: steps are runs of blocks (NWIIU_SWHD_STEP)");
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
    test_word_off();
    std::printf("swhd_cpu_test: ok\n");
    return 0;
}

// nximport (2026-12-24) --direct-imports + NWIIU_NX_TLS_CACHE: differential test of the direct import path
// (pin::import_entry -> Executor::direct_import) against today's dispatch, for every import class.
//
// A program of three pinned blocks, written by hand in the form the generator emits with --pinned-args
// --lean-chain --direct-imports (budget accounting, flush at the exits, the import edge tail-calls
// pin::import_entry with budget left, other edges through pin::indirect_lean):
//   A  r3 += 1; lr = B; bl LEAF
//   B  r4 += 1; r4 < kRounds ? b A : (lr = END; bl TAIL)
//   END r7 += 1; guest exit
// LEAF is either a gate-free leaf class import (OSGetCoreId) or a gated one; its handler adds r3 to r5, charges
// three instructions every 4th call (the slice can end inside the import: the next block must not run) and
// reschedules every 7th call once (it runs again after the round). TAIL exits, clears cpu.running, throws a
// GuestFault, returns into END, or has no handler.
//
// Arms: the full path (lean import off), the lean loop (NWIIU_LEAN_IMPORT), the lean loop + direct imports, + the
// TLS cache; each with the import cache (NWIIU_GX2_LEAN=import) on / off and leaf imports on / off. Quanta 1..24 and
// 1000. Every slice boundary (category, pc, lr, count, registers, stop, HLE trace off) must equal the full path;
// gate enters / leaves and the gate state each handler saw must equal the lean loop with the same settings (a
// gate-free import runs without the gate, every other one inside it, released on every path). The direct arms must
// really run imports in place.
//
// `direct_import_test bench [rounds]`: host cost per import of the lean loop vs the direct path (+ TLS cache).
//
// yoshirdv `direct_import_test dispatcher`: the rig's RDV_DIRECT freeze shape. A is entered through a shard
// dispatcher thunk written like the generator's (while count < native_instruction_endpoint: switch (pc) ... default
// return; it never looks at cpu.import_pending), and LEAF sometimes ends the slice AFTER moving pc to lr (a released
// OSWaitRendezvous: pc = lr, reschedule). The direct arms must end the slice at that import, as the full path does:
// with NWIIU_NX_PENDING_STOP (on with RDV_DIRECT) boundaries equal the full path; negative control: without it the
// dispatcher runs B (and on) after the reschedule and the boundaries differ.
#undef NDEBUG
#include "runtime/ax_ungated.h"
#include "runtime/block_chain.h"
#include "runtime/direct_import.h"
#include "runtime/executor.h"
#include "runtime/gx2_lean.h"
#include "runtime/import_slots.h"
#include "runtime/leaf_imports.h"
#include "runtime/lean_import.h"
#include "runtime/pinned_args.h"
#include "runtime/slice_inline.h"
#include "test_support.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GuestFault;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::SliceCategory;
namespace pin = nwii::runtime::pin;

constexpr uint32_t kA = 0x02000000;
constexpr uint32_t kB = 0x02000004;
constexpr uint32_t kEnd = 0x02000100;
constexpr uint32_t kLeaf = 0xC0000010;
constexpr uint32_t kTail = 0xC0000020;
uint32_t g_rounds = 40;

static_assert(NWII_PIN_G1 == 3 && NWII_PIN_G2 == 4, "the blocks keep r3 / r4 in pin slots 1 / 2");

// The generated exit of a block of `n` instructions (flush_exit): pinned GPRs and the count back.
inline void exit_flush(CPUContext& cpu, int64_t budget, uint32_t n, uint32_t g0, uint32_t g1, uint32_t g2,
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

extern "C" NWII_PIN_CC void dimp_a_p(NWII_PIN_PARAMS) {
    CPUContext& cpu = nwii_pin_cpu;
    nwii_pin_g1 += 1;  // r3
    cpu.lr = kB;
    nwii_pin_budget -= 2;
    if (nwii_pin_budget >= 2) {
        cpu.pc = kLeaf;
        NWII_MUSTTAIL return pin::import_entry(cpu, nwii_pin_attr, nwii_pin_base, nwii_pin_budget, nwii_pin_g0,
                                               nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    }
    cpu.pc = kLeaf;
    exit_flush(cpu, nwii_pin_budget, 1, nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
}
extern "C" NWII_PIN_CC void dimp_b_p(NWII_PIN_PARAMS) {
    CPUContext& cpu = nwii_pin_cpu;
    nwii_pin_g2 += 1;  // r4
    nwii_pin_budget -= 2;
    if (nwii_pin_g2 >= g_rounds) {
        cpu.lr = kEnd;
        cpu.pc = kTail;
        if (nwii_pin_budget >= 2)
            NWII_MUSTTAIL return pin::import_entry(cpu, nwii_pin_attr, nwii_pin_base, nwii_pin_budget, nwii_pin_g0,
                                                   nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    } else {
        cpu.pc = kA;
        if (const auto next = pin::indirect_lean(cpu, nwii_pin_budget))
            NWII_MUSTTAIL return next(cpu, nwii_pin_attr, nwii_pin_base, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                                      nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    }
    exit_flush(cpu, nwii_pin_budget, 1, nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
}
extern "C" NWII_PIN_CC void dimp_end_p(NWII_PIN_PARAMS) {
    CPUContext& cpu = nwii_pin_cpu;
    cpu.gpr[7] += 1;
    nwii_pin_budget -= 2;
    exit_flush(cpu, nwii_pin_budget, 1, nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    cpu.pc = kEnd + 4;
    cpu.running = false;
}
void dimp_a(CPUContext& cpu, GuestMemory& memory) { pin::enter(&dimp_a_p, cpu, memory); }
void dimp_b(CPUContext& cpu, GuestMemory& memory) { pin::enter(&dimp_b_p, cpu, memory); }
void dimp_end(CPUContext& cpu, GuestMemory& memory) { pin::enter(&dimp_end_p, cpu, memory); }
// yoshirdv: the generated shard dispatcher (project_generator.cpp dispatch_name) over A, B, END.
void dimp_dispatch(CPUContext& cpu, GuestMemory& memory) {
    while (cpu.instruction_count < cpu.native_instruction_endpoint) {
        switch (cpu.pc) {
        case kA:
            if (1 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            dimp_a(cpu, memory);
            break;
        case kB:
            if (1 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            dimp_b(cpu, memory);
            break;
        case kEnd:
            if (1 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            dimp_end(cpu, memory);
            break;
        default:
            return;
        }
    }
}

enum class Tail { exit_action, legacy_exit, fault, return_end, missing };

struct CountGate : nwii::runtime::HleGate {
    int depth = 0;
    uint32_t enters = 0, leaves = 0;
    void enter() override { ++depth; ++enters; }
    void leave() override { --depth; ++leaves; }
};

struct Arm {
    const char* name;
    bool lean;
    int direct;  // set_direct_import_override
    bool tls;
    bool armed;  // imports must run in place
    int slots = 0;  // nximports NWIIU_NX_IMPORT_SLOTS (importslots::Mode)
};
constexpr Arm kFull{"full path", false, 0, false, false};
constexpr Arm kLean{"lean loop", true, 0, false, false};
constexpr Arm kDirect{"lean + direct", true, 1, false, true};
constexpr Arm kDirectTls{"lean + direct + tls cache", true, 1, true, true};
constexpr Arm kLeanTls{"lean + tls cache", true, 0, true, false};
constexpr Arm kSlots{"lean + slots", true, 0, false, false, 1};
constexpr Arm kSlotsDirect{"lean + direct + tls + slots", true, 1, true, true, 1};
constexpr Arm kVerify{"lean + direct + slots verify", true, 1, false, true, 2};

struct Settings {
    bool gate_free_leaf;  // LEAF is OSGetCoreId (leaf class) or a gated import
    bool cache;           // NWIIU_GX2_LEAN=import
    bool leaf;            // NWIIU_LEAF_IMPORT
    Tail tail;
    bool ax = false;  // LEAF is sndcore2 AXSetVoicePriority with NWIIU_NX_AX_UNGATED (reviewed voice call)
    bool dispatcher = false;  // yoshirdv: A only through the dispatcher thunk (no plain / pinned entry of its own)
    bool move_pc = false;     // yoshirdv: LEAF's reschedule completes the call first (pc = lr), like a release
};

struct Result {
    std::string arch;   // slice boundaries
    std::string gates;  // gate enters / leaves, gate state seen by each handler
    uint64_t direct = 0;
    uint32_t calls = 0;
    uint64_t slot_hits = 0, ax_calls = 0;
};

Result run(const Arm& arm, const Settings& s, uint64_t quantum, bool bench = false) {
    nwii::runtime::set_lean_import_override(arm.lean ? 1 : 0);
    nwii::runtime::set_direct_import_override(arm.direct);
    nwii::runtime::set_tls_cache_override(arm.tls ? 1 : 0);
    nwii::runtime::gx2lean::set_mask_for_test(s.cache ? nwii::runtime::gx2lean::kImport : 0);
    nwii::runtime::leafimport::set_override(s.leaf ? 1 : 0);
    nwii::runtime::set_block_chain(true);
    nwii::runtime::importslots::set_override(arm.slots);
    nwii::runtime::axungated::set_override(s.ax ? 1 : 0);
    const uint64_t hits_before = nwii::runtime::importslots::hits();
    const uint64_t ax_before = nwii::runtime::axungated::calls().load();
    ExecutionImage image;
    image.imports.emplace(kLeaf, s.ax ? nwii::runtime::ImportTarget{"sndcore2", "AXSetVoicePriority"}
                                      : nwii::runtime::ImportTarget{"coreinit",
                                                                    s.gate_free_leaf ? "OSGetCoreId" : "LeafGated"});
    image.imports.emplace(kTail, nwii::runtime::ImportTarget{"coreinit", "Tail"});
    // As a real title: import addresses far apart (Yoshi on the Switch: 520 imports spanning 3 GB).
    image.imports.emplace(0x00001000, nwii::runtime::ImportTarget{"coreinit", "FarLow"});
    image.imports.emplace(0xFFFFFF00, nwii::runtime::ImportTarget{"coreinit", "FarHigh"});
    Executor executor(image);
    executor.set_native_chain(2);
    executor.set_indirect_chain(true);
    executor.set_pinned_entry(true);
    if (s.dispatcher)
        executor.register_native(kA, 1, dimp_dispatch);  // thunk only: every entry of A goes through the loop
    else
        executor.register_native(kA, 1, dimp_a, dimp_a, &dimp_a_p);
    executor.register_native(kB, 1, dimp_b, dimp_b, &dimp_b_p);
    executor.register_native(kEnd, 1, dimp_end, dimp_end, &dimp_end_p);
    CountGate gate;
    executor.set_hle_gate(&gate);
    Result r;
    uint32_t leaf_calls = 0, blocked = 0;
    std::ostringstream gates;
    executor.register_hle(kLeaf, [&](CPUContext& cpu, GuestMemory&) {
        if (!bench) gates << "L" << gate.depth;
        ++leaf_calls;
        ++r.calls;
        cpu.gpr[5] += cpu.gpr[3];
        if (bench) return HleAction::return_to_lr;
        if (leaf_calls % 4 == 0) cpu.instruction_count += 3;  // charged: may end the slice inside the import
        if (leaf_calls % 7 == 0 && blocked < leaf_calls / 7) {
            ++blocked;
            if (s.move_pc) {  // done, goes on at lr after the round (released rendezvous)
                cpu.pc = cpu.lr;
                return HleAction::reschedule;
            }
            --leaf_calls;  // runs again after the round
            return HleAction::reschedule;
        }
        return HleAction::return_to_lr;
    });
    if (s.tail != Tail::missing) {
        executor.register_hle(kTail, [&](CPUContext& cpu, GuestMemory&) {
            gates << "T" << gate.depth;
            ++r.calls;
            switch (s.tail) {
            case Tail::exit_action: return HleAction::exit;
            case Tail::legacy_exit: cpu.running = false; return HleAction::return_to_lr;
            case Tail::fault: throw GuestFault("synthetic", 0x10, 4, cpu.pc, nwii::runtime::MemoryAccess::read);
            default: cpu.gpr[6] = 55; return HleAction::return_to_lr;
            }
        });
    }
    const uint64_t direct_before = nwii::runtime::direct_import_calls();
    CPUContext cpu;
    cpu.pc = kA;
    std::ostringstream arch;
    for (int slice_index = 0; slice_index < 20000; ++slice_index) {
        const auto slice = executor.run_slice(cpu, cpu.instruction_count + quantum);
        if (!bench) {
            arch << "cat=" << static_cast<int>(slice.category) << " pc=" << std::hex << cpu.pc << " lr=" << cpu.lr
                 << std::dec << " n=" << cpu.instruction_count << " r3=" << cpu.gpr[3] << " r4=" << cpu.gpr[4]
                 << " r5=" << cpu.gpr[5] << " r6=" << cpu.gpr[6] << " r7=" << cpu.gpr[7] << " run=" << cpu.running;
            if (slice.terminal)
                arch << " stop=" << static_cast<int>(slice.terminal->category) << " '" << slice.terminal->reason
                     << "' " << slice.terminal->module << "::" << slice.terminal->symbol << " spc=" << std::hex
                     << slice.terminal->pc << std::dec << " sn=" << slice.terminal->instruction_count;
            arch << "\n";
        }
        if (slice.category == SliceCategory::terminal) break;
    }
    r.direct = nwii::runtime::direct_import_calls() - direct_before;
    r.slot_hits = nwii::runtime::importslots::hits() - hits_before;
    r.ax_calls = nwii::runtime::axungated::calls().load() - ax_before;
    nwii::runtime::importslots::set_override(-1);
    nwii::runtime::axungated::set_override(-1);
    test::require(gate.depth == 0 && gate.enters == gate.leaves, std::string(arm.name) + ": gate released");
    gates << " ge=" << gate.enters << "/" << gate.leaves;
    r.arch = arch.str();
    r.gates = gates.str();
    test::require(cpu.import_direct == nullptr && cpu.import_pending == 0,
                  std::string(arm.name) + ": the direct path is disarmed and nothing is pending after a slice");
    nwii::runtime::set_lean_import_override(-1);
    nwii::runtime::set_direct_import_override(-1);
    nwii::runtime::set_tls_cache_override(-1);
    nwii::runtime::leafimport::set_override(-1);
    nwii::runtime::set_block_chain(false);
    return r;
}

const char* tail_name(Tail t) {
    switch (t) {
    case Tail::exit_action: return "exit";
    case Tail::legacy_exit: return "running=false";
    case Tail::fault: return "fault";
    case Tail::return_end: return "return";
    default: return "missing";
    }
}

void differential() {
    std::vector<uint64_t> quanta;
    for (uint64_t q = 1; q <= 24; ++q) quanta.push_back(q);
    quanta.push_back(1000);
    size_t cases = 0;
    for (const bool gate_free_leaf : {true, false})
        for (const bool cache : {true, false})
            for (const bool leaf : {true, false})
                for (const Tail tail :
                     {Tail::exit_action, Tail::legacy_exit, Tail::fault, Tail::return_end, Tail::missing}) {
                    const Settings s{gate_free_leaf, cache, leaf, tail};
                    const std::string label = std::string(gate_free_leaf ? "leaf-class" : "gated") + " LEAF, cache " +
                                              (cache ? "on" : "off") + ", leaf imports " + (leaf ? "on" : "off") +
                                              ", tail " + tail_name(tail);
                    uint64_t direct = 0, direct_tls = 0, ungated = 0;
                    for (const uint64_t q : quanta) {
                        const Result full = run(kFull, s, q);
                        const Result lean = run(kLean, s, q);
                        const Result d = run(kDirect, s, q);
                        const Result dt = run(kDirectTls, s, q);
                        const Result lt = run(kLeanTls, s, q);
                        const std::string at = label + ", quantum " + std::to_string(q);
                        for (const Result* x : {&lean, &d, &dt, &lt})
                            test::require(x->arch == full.arch && x->calls == full.calls,
                                          at + ": boundaries equal the full path\n--- full\n" + full.arch +
                                              "--- arm\n" + x->arch);
                        for (const Result* x : {&d, &dt, &lt})
                            test::require(x->gates == lean.gates,
                                          at + ": gate use equals the lean loop: " + lean.gates + " vs " + x->gates);
                        test::require(full.direct == 0 && lean.direct == 0 && lt.direct == 0,
                                      at + ": nothing runs in place unless armed");
                        // Only a gate-free import may run without the gate (at a slice start the
                        // full path takes it anyway); the tail import never.
                        const bool free_ok = gate_free_leaf && cache && leaf;
                        test::require((free_ok || d.gates.find("L0") == std::string::npos) &&
                                          d.gates.find("T0") == std::string::npos,
                                      at + ": gate state per class: " + d.gates);
                        ungated += d.gates.find("L0") != std::string::npos;
                        direct += d.direct;
                        direct_tls += dt.direct;
                        ++cases;
                    }
                    uint64_t slot_hits = 0;
                    for (const uint64_t q : quanta) {
                        const Result full = run(kFull, s, q);
                        const Result lean = run(kLean, s, q);
                        for (const Arm* arm : {&kSlots, &kSlotsDirect, &kVerify}) {
                            const Result x = run(*arm, s, q);
                            const std::string at = label + ", quantum " + std::to_string(q) + ", " + arm->name;
                            test::require(x.arch == full.arch && x.calls == full.calls, at + ": boundaries");
                            test::require(x.gates == lean.gates, at + ": gate use " + lean.gates + " vs " + x.gates);
                            slot_hits += x.slot_hits;
                        }
                    }
                    // lean imports come from slots; none without the import cache (quantum 1 alone never
                    // reaches the lean loop with an import)
                    test::require((slot_hits > 0) == cache, label + ": slot hits " + std::to_string(slot_hits));
                    test::require(nwii::runtime::importslots::mismatches().load() == 0, label + ": verify clean");
                    test::require(direct > 0 && direct_tls > 0, label + ": the direct arms ran imports in place");
                    test::require((ungated > 0) == (gate_free_leaf && cache && leaf),
                                  label + ": gate-free imports ran in place without the gate exactly when leaf "
                                          "imports apply");
                }
    std::printf("direct_import differential: %zu cases x 8 arms\n", cases);
}

// NWIIU_NX_AX_UNGATED: a reviewed AX voice call runs without the gate on every path (full, lean with and without the
// import cache, direct, slots); guest-visible state equals the gated run, the tail import keeps the gate.
void ax_differential() {
    for (const bool cache : {true, false})
        for (uint64_t q : {uint64_t{1}, uint64_t{5}, uint64_t{13}, uint64_t{1000}}) {
            Settings off{false, cache, false, Tail::return_end};
            Settings on = off;
            on.ax = true;
            const Result ref = run(kFull, off, q);
            test::require(ref.ax_calls == 0 && ref.gates.find("L0") == std::string::npos, "ax off: gated");
            for (const Arm* arm : {&kFull, &kLean, &kDirect, &kDirectTls, &kSlots, &kSlotsDirect, &kVerify}) {
                const Result x = run(*arm, on, q);
                const std::string at = std::string("ax, ") + arm->name + ", cache " + (cache ? "on" : "off") +
                                       ", quantum " + std::to_string(q);
                test::require(x.arch == ref.arch && x.calls == ref.calls, at + ": guest state equals the gated run");
                test::require(x.gates.find("L1") == std::string::npos && x.gates.find("L0") != std::string::npos &&
                                  x.gates.find("T1") != std::string::npos,
                              at + ": AX call off the gate, tail gated: " + x.gates);
                test::require(x.ax_calls > 0, at + ": counted");
            }
        }
    std::printf("ax_ungated differential ok\n");
}

// verify must see a slot that disagrees with the cache, and still run the cache's binding (behaviour unchanged).
void verify_control() {
    nwii::runtime::importslots::corrupt_for_test().store(true);
    const Settings s{false, true, false, Tail::return_end};
    const Result ref = run(kFull, s, 7);
    const uint64_t before = nwii::runtime::importslots::mismatches().load();
    const Result x = run(kVerify, s, 7);
    test::require(nwii::runtime::importslots::mismatches().load() > before, "verify control: mismatch reported");
    test::require(x.arch == ref.arch, "verify control: behaviour follows the cache");
    nwii::runtime::importslots::corrupt_for_test().store(false);
    std::printf("verify control ok\n");
}

// yoshirdv: see the header. Failing first: without the pending stop in Executor::direct_import the direct arms differ.
void dispatcher_differential() {
    namespace si = nwii::runtime::sliceinline;
    si::rdv_direct() = 0;  // the test owns the words (NWIIU_NX_RDV_DIRECT in the env would force the stop on)
    size_t cases = 0, differ_off = 0;
    for (const bool gate_free_leaf : {true, false})
        for (const bool move_pc : {true, false})
            for (const Tail tail : {Tail::exit_action, Tail::fault, Tail::return_end}) {
                Settings s{gate_free_leaf, true, true, tail};
                s.dispatcher = true;
                s.move_pc = move_pc;
                for (uint64_t q : {uint64_t{3}, uint64_t{7}, uint64_t{13}, uint64_t{29}, uint64_t{1000}}) {
                    const std::string at = std::string("dispatcher, ") + (gate_free_leaf ? "leaf-class" : "gated") +
                                           (move_pc ? ", pc moved" : ", pc kept") + ", tail " + tail_name(tail) +
                                           ", quantum " + std::to_string(q);
                    si::pending_stop_word() = 0;
                    const Result full = run(kFull, s, q);
                    const Result off = run(kDirect, s, q);
                    si::pending_stop_word() = 1;
                    const Result full_on = run(kFull, s, q);
                    test::require(full_on.arch == full.arch, at + ": the word does not touch the full path");
                    for (const Arm* arm : {&kLean, &kDirect, &kDirectTls, &kSlotsDirect}) {
                        const Result x = run(*arm, s, q);
                        test::require(x.arch == full.arch && x.calls == full.calls,
                                      at + ", " + arm->name + ": boundaries equal the full path\n--- full\n" +
                                          full.arch + "--- arm\n" + x.arch);
                        if (arm->armed) test::require(x.direct > 0, at + ", " + arm->name + ": imports ran in place");
                    }
                    si::pending_stop_word() = 0;
                    differ_off += off.arch != full.arch;
                    ++cases;
                }
            }
    // Negative control: today's direct path lets the dispatcher run on past a moved-pc reschedule.
    test::require(differ_off > 0, "dispatcher: without the pending stop the direct path differs (" +
                                      std::to_string(differ_off) + " cases)");
    std::printf("dispatcher differential: %zu cases, %zu differ without the pending stop\n", cases, differ_off);
}

void bench(uint32_t rounds) {
    g_rounds = rounds;
    const Settings s{std::getenv("BENCH_GATED") == nullptr, true, true, Tail::exit_action};
    for (const Arm* arm : {&kLean, &kSlots, &kDirectTls, &kSlotsDirect, &kLean, &kSlots, &kDirectTls, &kSlotsDirect}) {
        const auto t0 = std::chrono::steady_clock::now();
        const Result r = run(*arm, s, uint64_t{1} << 39, true);
        const double ns =
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
        std::printf("bench %-28s imports=%u direct=%llu  %.1f ns/import (incl. 2 blocks)\n", arm->name, r.calls,
                    static_cast<unsigned long long>(r.direct), ns / r.calls);
    }
}
} // namespace

int main(int argc, char** argv) {
    ::setenv("NWIIU_GMEM_FAST", "1", 1);  // the Switch memory layout (pinned table)
    if (argc > 1 && std::string(argv[1]) == "bench") {
        bench(argc > 2 ? static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 10)) : 2000000);
        return 0;
    }
    if (argc > 1 && std::string(argv[1]) == "dispatcher") {
        dispatcher_differential();
        std::puts("direct_import_test dispatcher ok");
        return 0;
    }
    differential();
    ax_differential();
    verify_control();
    std::puts("direct_import_test ok");
    return 0;
}

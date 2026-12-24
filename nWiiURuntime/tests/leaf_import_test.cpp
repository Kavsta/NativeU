// nximport NWIIU_LEAF_IMPORT (leaf_imports.h): gate-free leaf imports.
//
// 1. Classification: the reviewed gate-free set is exact (every entry, nothing that may block, reschedule or touch
//    gate-protected state), the "gated" set keeps the gate, unknown symbols are none.
// 2. Equivalence: a synthetic program calls a gate-free leaf import (coreinit::OSGetCoreId), a non-leaf import that
//    reschedules every third call (coreinit::OSYieldThread) and a gated leaf (coreinit::memcpy), under quanta 1..16
//    and 1000, native chain 1 and 2, with the switch off and on. Every slice boundary (category, pc, lr, count,
//    registers, call counts, reschedule points, stop) must be identical; with the switch on the leaf handler runs
//    with the gate NOT held and the other two always with it held; off = every handler under the gate.
// 3. The switch needs the lean import path and the import cache; a trace run keeps everything on the gated path.
#undef NDEBUG
#include "runtime/executor.h"
#include "runtime/gx2_lean.h"
#include "runtime/lean_import.h"
#include "runtime/leaf_imports.h"
#include "test_support.h"

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::SliceCategory;
namespace leaf = nwii::runtime::leafimport;

void classification() {
    using K = leaf::Kind;
    for (const char* s : {"OSGetCoreId", "OSGetCoreCount", "OSGetMainCoreId", "OSIsMainCore", "OSGetCurrentThread",
                          "OSGetThreadSpecific", "OSSetThreadSpecific", "OSGetStackPointer", "OSGetSystemInfo",
                          "OSIsDebuggerPresent", "OSIsDebuggerInitialized", "OSGetSecurityLevel", "__gh_errno_ptr",
                          "OSMemoryBarrier", "OSCoherencyBarrier", "OSEnforceInorderIO", "OSIsAddressRangeDCValid",
                          "DCFlushRange", "DCFlushRangeNoSync", "DCStoreRange", "DCStoreRangeNoSync",
                          "DCInvalidateRange", "DCZeroRange", "memset", "OSBlockSet", "__gh_set_errno"})
        test::require(leaf::classify("coreinit", s) == K::gate_free, std::string("gate-free: ") + s);
    // Never gate-free: shared HLE state (ticks, GX2 copy table, thread objects, interrupt state) ...
    for (const char* s : {"OSGetTime", "OSGetSystemTime", "OSGetTick", "memcpy", "memmove", "OSBlockMove",
                          "OSIsThreadSuspended", "OSIsThreadTerminated", "OSDisableInterrupts",
                          "OSRestoreInterrupts", "OSEnableInterrupts", "OSIsInterruptEnabled"})
        test::require(leaf::classify("coreinit", s) == K::gated, std::string("gated: ") + s);
    // ... and anything that can block, wake, reschedule or call back into the guest is not a leaf at all.
    for (const char* s : {"OSYieldThread", "OSLockMutex", "OSUnlockMutex", "OSTryLockMutex", "OSSleepTicks",
                          "OSWaitEvent", "OSSignalEvent", "OSResumeThread", "OSSuspendThread", "OSJoinThread",
                          "OSCreateThread", "OSExitThread", "OSSendMessage", "OSReceiveMessage", "OSSetAlarm",
                          "OSWaitRendezvous", "MEMAllocFromExpHeapEx", "MEMFreeToExpHeap", "OSFastMutex_Lock",
                          "__ghs_mtx_lock", "OSReport", "FSReadFile", "OSGetSystemTick"})
        test::require(leaf::classify("coreinit", s) == K::none, std::string("not a leaf: ") + s);
    test::require(leaf::classify("gx2", "GX2SetVertexUniformReg") == K::gated, "gx2 uniform reg gated");
    test::require(leaf::classify("gx2", "GX2SetPixelUniformReg") == K::gated, "gx2 pixel uniform reg gated");
    test::require(leaf::classify("gx2", "GX2SetPixelTexture") == K::gated, "gx2 texture gated");
    for (const char* s : {"GX2DrawDone", "GX2WaitForVsync", "GX2SwapScanBuffers", "GX2Flush", "GX2SetContextState",
                          "GX2SetTVBuffer", "GX2DrawIndexedEx", "GX2CallDisplayList", "GX2DirectCallDisplayList"})
        test::require(leaf::classify("gx2", s) == K::none, std::string("gx2 not a leaf: ") + s);
    test::require(leaf::classify("snd_core", "AXSetVoicePriority") == K::gated, "AX setter gated");
    test::require(leaf::classify("sndcore2", "AXSetVoiceVe") == K::gated, "AX setter gated (sndcore2)");
    test::require(leaf::classify("snd_core", "AXAcquireVoiceEx") == K::none, "AX acquire not a leaf");
    // A gate-free name in another module is not gate-free (the review is per module + symbol).
    test::require(leaf::classify("nn_ac", "memset") == K::none, "module matters");
    test::require(leaf::classify("coreinit", "OSGetCoreIdX") == K::none, "exact names only");
}

constexpr uint32_t kA = 0x02000000;    // calls kCore (gate-free leaf)
constexpr uint32_t kB = 0x02000004;    // calls kCopy (gated leaf)
constexpr uint32_t kC = 0x02000008;    // calls kYield (non-leaf, may reschedule), or ends
constexpr uint32_t kEnd = 0x02000100;
constexpr uint32_t kCore = 0xC0000010;
constexpr uint32_t kCopy = 0xC0000020;
constexpr uint32_t kYield = 0xC0000030;
constexpr uint32_t kRounds = 7;

void block_a(CPUContext& cpu, GuestMemory&) {
    cpu.gpr[30] += 1;
    cpu.instruction_count += 1;
    cpu.lr = kB;
    cpu.pc = kCore;
}
void block_b(CPUContext& cpu, GuestMemory&) {
    cpu.gpr[31] += cpu.gpr[3];  // OSGetCoreId's result
    cpu.instruction_count += 1;
    cpu.lr = kC;
    cpu.pc = kCopy;
}
void block_c(CPUContext& cpu, GuestMemory&) {
    cpu.instruction_count += 1;
    if (cpu.gpr[30] >= kRounds) {
        cpu.pc = kEnd;
    } else {
        cpu.lr = kA;
        cpu.pc = kYield;
    }
}
void block_end(CPUContext& cpu, GuestMemory&) {
    cpu.gpr[7] += 1;
    cpu.instruction_count += 1;
    cpu.running = false;
}

struct CountGate : nwii::runtime::HleGate {
    int depth = 0;
    uint32_t enters = 0;
    void enter() override { ++depth; ++enters; }
    void leave() override { --depth; }
};

struct Result {
    std::string trace;
    uint32_t core_calls = 0, core_entries = 0, core_gated = 0, other_calls = 0, other_gated = 0, gate_enters = 0;
    uint64_t leaf_calls = 0;
};

Result run(uint64_t quantum, bool leaf_on, int chain, bool trace, bool redirect_core = false) {
    nwii::runtime::set_lean_import_override(1);
    leaf::set_override(leaf_on ? 1 : 0);
    ExecutionImage image;
    image.imports.emplace(kCore, nwii::runtime::ImportTarget{"coreinit", "OSGetCoreId"});
    image.imports.emplace(kCopy, nwii::runtime::ImportTarget{"coreinit", "memcpy"});
    image.imports.emplace(kYield, nwii::runtime::ImportTarget{"coreinit", "OSYieldThread"});
    Executor executor(image);
    executor.set_native_chain(chain);
    executor.set_trace_enabled(trace);
    executor.register_native(kA, 1, block_a);
    executor.register_native(kB, 1, block_b);
    executor.register_native(kC, 1, block_c);
    executor.register_native(kEnd, 1, block_end);
    CountGate gate;
    executor.set_hle_gate(&gate);
    Result r;
    uint32_t yields = 0, redirects = 0;
    executor.register_hle(kCore, [&](CPUContext& cpu, GuestMemory&) {
        ++r.core_calls;
        ++r.core_entries;
        if (gate.depth == 1) ++r.core_gated;
        // A guest redirect registered for a classified symbol: its reschedule is still honoured.
        if (redirect_core && r.core_calls % 4 == 0 && redirects < r.core_calls / 4) {
            ++redirects;
            --r.core_calls;
            return HleAction::reschedule;
        }
        cpu.gpr[3] = 1;
        return HleAction::return_to_lr;
    });
    executor.register_hle(kCopy, [&](CPUContext& cpu, GuestMemory&) {
        ++r.other_calls;
        if (gate.depth == 1) ++r.other_gated;
        cpu.gpr[5] += 2;
        return HleAction::return_to_lr;
    });
    executor.register_hle(kYield, [&](CPUContext& cpu, GuestMemory&) {
        ++r.other_calls;
        if (gate.depth == 1) ++r.other_gated;
        cpu.gpr[6] += 1;
        if (++yields % 3 == 0) return HleAction::reschedule;  // the scheduler takes the core here
        return HleAction::return_to_lr;
    });
    const uint64_t before = nwii::runtime::leaf_import_calls();
    CPUContext cpu;
    cpu.pc = kA;
    std::ostringstream out;
    for (int i = 0; i < 600; ++i) {
        const auto slice = executor.run_slice(cpu, cpu.instruction_count + quantum);
        out << "cat=" << static_cast<int>(slice.category) << " pc=" << std::hex << cpu.pc << " lr=" << cpu.lr
            << std::dec << " n=" << cpu.instruction_count << " r3=" << cpu.gpr[3] << " r5=" << cpu.gpr[5]
            << " r6=" << cpu.gpr[6] << " r7=" << cpu.gpr[7] << " r30=" << cpu.gpr[30] << " r31=" << cpu.gpr[31]
            << " run=" << cpu.running << " core=" << r.core_calls << " other=" << r.other_calls;
        if (slice.terminal) out << " stop=" << static_cast<int>(slice.terminal->category);
        out << "\n";
        if (slice.category == SliceCategory::terminal) break;
    }
    r.trace = out.str();
    r.gate_enters = gate.enters;
    r.leaf_calls = nwii::runtime::leaf_import_calls() - before;
    test::require(gate.depth == 0, "gate balanced");
    leaf::set_override(-1);
    nwii::runtime::set_lean_import_override(-1);
    return r;
}

void equivalence(bool redirect) {
    nwii::runtime::gx2lean::set_mask_for_test(nwii::runtime::gx2lean::kImport);
    uint32_t reschedules = 0;
    for (const int chain : {1, 2}) {
        for (uint64_t q = 1; q <= 17; ++q) {
            const uint64_t quantum = q == 17 ? 1000 : q;
            const std::string label = std::string(redirect ? "redirect " : "") + "chain " + std::to_string(chain) +
                                      " quantum " + std::to_string(quantum);
            const Result off = run(quantum, false, chain, false, redirect);
            const Result on = run(quantum, true, chain, false, redirect);
            test::require(off.trace == on.trace,
                          label + ": identical slices\n--- off\n" + off.trace + "--- on\n" + on.trace);
            test::require(off.trace.find("r7=1") != std::string::npos, label + ": program completes\n" + off.trace);
            test::require(off.core_calls == kRounds && on.core_calls == kRounds, label + ": leaf calls");
            // off: everything under the gate; on: the leaf never, the others always.
            test::require(off.core_gated == off.core_entries && off.other_gated == off.other_calls,
                          label + ": off = every handler under the gate");
            test::require(on.other_gated == on.other_calls, label + ": non-leaf / gated imports keep the gate");
            // The leaf calls that reached the lean loop ran gate-free; a leaf call at a slice start goes through
            // run_slice's full import path (gated, as before) so leaf_calls + gated leaf calls = all leaf calls
            // (redirect: the rescheduled attempts are extra handler entries).
            test::require(on.core_gated + on.leaf_calls == on.core_entries, label + ": every leaf call accounted");
            test::require(on.gate_enters + on.leaf_calls == off.gate_enters,
                          label + ": the only gate entries saved are the gate-free leaf calls");
            test::require(off.leaf_calls == 0, label + ": off counts nothing");
            if (quantum == 1000) test::require(on.leaf_calls > 0, label + ": leaf ran gate-free");
            for (size_t p = 0; (p = on.trace.find("cat=1", p)) != std::string::npos; ++p) ++reschedules;
        }
    }
    test::require(reschedules > 0, "the program really reschedules (non-leaf import)");
}

void trace_keeps_gate() {
    nwii::runtime::gx2lean::set_mask_for_test(nwii::runtime::gx2lean::kImport);
    const Result on = run(1000, true, 1, true);
    test::require(on.leaf_calls == 0 && on.core_gated == on.core_entries, "trace run: leaf stays under the gate");
    nwii::runtime::gx2lean::set_mask_for_test(0);
    const Result nocache = run(1000, true, 1, false);
    test::require(nocache.leaf_calls == 0 && nocache.core_gated == nocache.core_entries,
                  "without the import cache: leaf stays under the gate");
}
}  // namespace

int main() {
    classification();
    equivalence(false);
    equivalence(true);
    trace_keeps_gate();
    std::puts("leaf_import_test ok");
    return 0;
}

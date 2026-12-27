#pragma once

#include "runtime/cpu_context.h"
#include "runtime/hot_layout.h"
#include "runtime/patch_guard.h"
#include "runtime/hot_inline.h"

#include <cstdint>

// Direct block-to-block edges for recompiled code generated with
// `nwiiu-recompile --chain-blocks` (cschain 2026-12-05). A block whose static
// successor (taken branch target, fall-through, call target) is itself a
// recompiled block ends with a guarded tail call into it instead of returning
// to the shard dispatcher. The guard is exactly the set of tests the
// dispatcher and Executor::run_slice apply before entering a block:
//   - an executor is driving the code (external hosts keep their per-block
//     relocated-word and first-word checks, which only run without one);
//   - the remaining instruction budget holds the whole target block, so the
//     slice ends at the same instruction count as before;
//   - no runtime patch overlaps the target (one flag load when none exist).
// Imports and hookable addresses are never chain targets (the generator leaves
// them out), so HLE calls and profile hooks still go through the executor.
// When any test fails the block simply returns with cpu.pc at the target, and
// the dispatcher or executor makes the same decision it always made.
// The tails are compiled in only with clang's musttail (flat host stack) and
// run only while g_block_chain is set (NWIIU_BLOCK_CHAIN=1, default off).
#if defined(__clang__) && defined(__has_cpp_attribute)
#if __has_cpp_attribute(clang::musttail)
#define NWII_CAN_CHAIN 1
#define NWII_MUSTTAIL [[clang::musttail]]
#endif
#elif defined(__GNUC__) && defined(__has_cpp_attribute)
// nxspeed: GCC 15+ (devkitA64 for the Switch) has the same guarantee as [[gnu::musttail]].
#if __has_cpp_attribute(gnu::musttail)
#define NWII_CAN_CHAIN 1
#define NWII_MUSTTAIL [[gnu::musttail]]
#endif
#endif
#ifndef NWII_CAN_CHAIN
#define NWII_CAN_CHAIN 0
#define NWII_MUSTTAIL
#endif

namespace nwii::runtime {
// NWIIU_BLOCK_CHAIN=1 (and no per-dispatch diagnostic env such as
// NWIIU_DISPATCH_RING / NWIIU_WATCH_RANGE / NWIIU_OPEN_TRACE /
// NWIIU_OPEN_PROFILE / NWIIU_PC_SAMPLE) turns the generated tails on.
extern bool g_block_chain NWII_HOT_DATA;
void set_block_chain(bool enabled);  // tests
// True when any per-dispatch diagnostic that has to observe every executor
// dispatch is enabled; chaining and the lean executor loop stay off then.
bool dispatch_diagnostics_enabled();

NWII_HOT_ATTR inline bool chain_ok(const CPUContext& cpu, uint32_t target,
                     uint32_t instructions) {
    const uint64_t count = cpu.instruction_count;
    const uint64_t end = cpu.native_instruction_endpoint;
    return cpu.native_executor != nullptr && count < end &&
           instructions <= end - count &&
           !(g_patch_any && range_has_patch(target, instructions));
}

// nxguest --fast-guard: the whole edge test in one compare. The executor sets
// cpu.chain_endpoint = cpu.native_instruction_endpoint when it starts a native
// dispatch and every test chain_ok_lean makes besides the budget holds for the
// whole dispatch (executor present, gate on, no runtime patch and no disable
// range: g_patch_any false), else 0. So a tail is taken exactly when
// chain_ok_lean would take it, except that with any patch published no tail
// is taken at all (the dispatcher then enters the same block: same slice ends).
NWII_HOT_ATTR inline bool chain_fast(const CPUContext& cpu, uint32_t instructions) {
    return cpu.instruction_count + instructions <= cpu.chain_endpoint;
}
// The bound itself, from the current gate and patch state; the executor calls
// this right after setting native_executor / native_instruction_endpoint.
// nxguest --bail-miss: leave the block before the instruction at pc (index
// done instructions into it); see CPUContext::native_bail.
NWII_FORCE_INLINE void native_bail(CPUContext& cpu, uint32_t pc, uint32_t done,
                                   uint32_t address, uint8_t access) {
    cpu.pc = pc;
    cpu.instruction_count += done;
    cpu.native_bail = 1;
    cpu.bail_address = address;  // the cold stub only: diagnostics (NWIIU_EXIT_CAUSES)
    cpu.bail_access = access;
}

inline void publish_chain_bound(CPUContext& cpu) {
    cpu.chain_endpoint = cpu.native_executor != nullptr && g_chain_gate.enabled && !g_patch_any
                             ? cpu.native_instruction_endpoint
                             : 0;
}

// nxguest --indirect-chain: the executor's native table, as the generated code
// sees it (layout of Executor::RegisteredNative, one 0x4000-slot array per
// 64 KiB guest page; executor.h static_asserts the layout).
class GuestMemory;
using ChainThunk = void (*)(CPUContext&, GuestMemory&);
struct ChainSlot {
    uint64_t instruction_count{};
    ChainThunk thunk{};
    ChainThunk block{};
};
// Block to tail-call for cpu.pc after a bclr / bcctr, or null (return to the
// dispatcher). Exactly the lean direct-entry loop's decision for a registered
// aligned block: a slot without `block` (hook patch, import, interpreter) or a
// block that does not fit before chain_endpoint is left to the dispatcher;
// chain_pages is published only while that loop would enter `block` directly
// (NWIIU_NATIVE_CHAIN=2, no trace) and chain_endpoint only without patches.
NWII_HOT_ATTR inline ChainThunk indirect_target(const CPUContext& cpu) {
    const auto* const* directory = static_cast<const ChainSlot* const*>(cpu.chain_pages);
    const uint32_t pc = cpu.pc;
    if (directory == nullptr || (pc & 3) != 0) return nullptr;
    const ChainSlot* page = directory[pc >> 16];
    if (page == nullptr) return nullptr;
    const ChainSlot& slot = page[(pc & 0xFFFFu) >> 2];
    if (slot.block == nullptr ||
        cpu.instruction_count + slot.instruction_count > cpu.chain_endpoint)
        return nullptr;
    return slot.block;
}

// --lean-guard variant of chain_ok: the same decision, with the patch test
// reduced to two compares against the effective bracket in g_chain_gate (see
// patch_guard.h) and slow-path calls only for a block range that overlaps it.
NWII_HOT_ATTR inline bool chain_ok_lean(const CPUContext& cpu, uint32_t target,
                          uint32_t instructions) {
    const uint64_t count = cpu.instruction_count;
    const uint64_t end = cpu.native_instruction_endpoint;
#if NWII_HOT_LAYOUT
    // Same decision as below, as predicted branches: budget and executor
    // tests fall through, the patch bracket misses, the slow test is cold.
    if (NWII_HL_UNLIKELY(cpu.native_executor == nullptr || !(count < end) ||
                         instructions > end - count))
        return false;
    if (NWII_HL_LIKELY(static_cast<uint64_t>(target) +
                               static_cast<uint64_t>(instructions) * 4 <=
                           g_chain_gate.lo ||
                       target > g_chain_gate.hi))
        return true;
    return !range_has_patch_slow(target, instructions);
#else
    return cpu.native_executor != nullptr && count < end &&
           instructions <= end - count &&
           (static_cast<uint64_t>(target) +
                    static_cast<uint64_t>(instructions) * 4 <=
                g_chain_gate.lo ||
            target > g_chain_gate.hi ||
            !range_has_patch_slow(target, instructions));
#endif
}
} // namespace nwii::runtime

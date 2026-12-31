#pragma once
// macyoshi-recompimpl (12-31): code patches (runtime/code_patch.h, e.g. NWIIU_MAP60) vs the --fast-guard chain bound.
//
// --fast-guard folds every chain test into cpu.chain_endpoint, so any published patch (g_patch_any) used to set it
// to 0: no chained tail at all. On the Mac that tripled guest dispatches (68 k -> 352 k per frame in 1-5 with
// NWIIU_MAP60=1) and made the Switch generator options +0.9..1.2 ms slower instead of faster.
//
// A fast-guard export now declares the code-patch addresses of its profile (every NWIIU_CODE_PATCH_* row of the
// title config) and leaves every block that covers one out of the direct chains; the executor also keeps those
// blocks out of the indirect-chain directory. A patch at a declared address therefore cannot be skipped by a chain
// and needs no global switch-off: such blocks are entered only from the dispatcher, whose range_has_patch test
// sends them to the interpreter. A patch anywhere else (or a NWIIU_DISABLE_* range) keeps the old behaviour.
//
// Not in the shard ABI header list on purpose (executor.cpp and patch_guard.cpp only): no shard rebuild.
#include <cstdint>
#include <span>

namespace nwii::runtime::cpcover {

// The export's declared addresses (register_recompiled_blocks, before any shard registers). Re-declaring replaces.
void declare(std::span<const uint32_t> addresses);
bool declared();
// Any declared address inside the guest range [start, start + 4 * instructions).
bool covers_range(uint32_t start, uint64_t instructions);
// g_patch_any, minus what the declaration makes safe: true when a NWIIU_DISABLE_* / NWIIU_ONLY_* range is active
// or a published patch address is not declared. Recomputed on every publish / declare; one load per dispatch.
bool uncovered();
// patch_guard.cpp calls this after it changed the published set.
void refresh();
// Tests only: forget the declaration.
void reset_for_test();

}  // namespace nwii::runtime::cpcover

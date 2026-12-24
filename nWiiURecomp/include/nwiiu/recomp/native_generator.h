#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nwiiu::recomp {
// A recompiled block another block may enter directly.
struct ChainTarget {
    uint32_t instruction_count{};
    std::string symbol;
};

// Optional block flavour (recompiler option --chain-blocks, cschain F2). The
// default (no options) output is unchanged.
struct NativeBlockOptions {
    // End the block with a guarded tail call into each static successor found
    // in chain_targets (block_chain.h: runtime gate NWIIU_BLOCK_CHAIN, budget,
    // patch, executor tests). Needs clang musttail; elsewhere it compiles out.
    bool chain{false};
    std::map<uint32_t, ChainTarget> chain_targets;
    // Recompiler option --batch-accounting (cschain F3): no per-instruction
    // pc/instruction_count update. The pc is a literal per instruction (dead
    // stores fold away), the count is added once at the block end, and a
    // fault inside the block materialises both exactly (batch_accounting.h).
    bool batch_accounting{false};
    // Recompiler option --lean-guard (pm19): the chain tails test the gate and
    // the patch bracket through one global (g_chain_gate) and chain_ok_lean
    // instead of g_block_chain + chain_ok; the same decisions, about half the
    // host instructions per block edge. Only meaningful with `chain`.
    bool lean_guard{false};
    // nxguest --fast-guard / --indirect-chain (project_generator.h).
    bool fast_guard{false};
    bool indirect_chain{false};
    bool lean_pc{false};  // nxguest --lean-pc (project_generator.h)
    bool lean_pc2{false};  // nxpc2 --lean-pc2 (project_generator.h)
    bool bail_miss{false};  // nxguest --bail-miss (project_generator.h)
    bool psq_gqr0{false};   // nxpsq0 --psq-gqr0 (project_generator.h)
    // Recompiler option --hot-order (hotcold): block starts a profile saw
    // running; their functions carry NWII_HOT_BLOCK (runtime/hot_layout.h).
    // Empty = unchanged output.
    std::set<uint32_t> hot_blocks;
    // --hot-tiers (nxcode): blocks of tier 2+ carry NWII_WARM_BLOCK instead.
    std::set<uint32_t> warm_blocks;
    // Recompiler option --pinned-args (pinregs): blocks take the pinned
    // convention of runtime/pinned_args.h (memory table, budget and five hot
    // GPRs as tail-call arguments); the plain symbol stays as the entry.
    // Needs chain + batch_accounting + lean_guard.
    bool pinned_args{false};
    // Recompiler option --fault-access (nxfault, fable-nxcg T7): pinned-form
    // bodies access guest memory unchecked (runtime/fault_access.h: one host
    // load/store, an extable entry, a data abort resumes at the slow path).
    // Needs pinned_args. Off = unchanged output.
    bool fault_access{false};
    // --hot-tiers (nxcode): block start -> profile tier (0 or 1). The body is
    // emitted as nwii_t<tier>_<symbol> and <symbol> becomes an alias of it
    // (hot_layout.h NWII_TIER_ALIAS), so GCC names its hot part
    // .text.hot.nwii_t<tier>_<symbol> and one SORT_BY_NAME statement per tier
    // packs the tiers (hot_sections.ld).
    std::map<uint32_t, uint8_t> tier_names;
    std::set<uint32_t> leaf_targets;
    // Only supply decoded, unrelocated blocks without hooks/imports/overrides.
    // Supplied targets still have to match the decoded CFG and chain_targets.
    std::map<uint32_t, uint32_t> hot_successors;
    std::map<uint32_t, std::vector<uint32_t>> trace_blocks;
    // Training only. Mutually exclusive with fusion.
    std::set<uint32_t> edge_sources;
    std::set<uint32_t> import_targets;
    std::set<uint32_t> interpreter_targets;
};

bool can_fuse_trace(uint32_t start, const NativeBlockOptions& options);

std::string generate_native_block(
    std::string_view name, uint32_t start_address,
    std::span<const uint32_t> instructions,
    const std::map<uint32_t, uint32_t>& branch_overrides);
std::string generate_native_block(
    std::string_view name, uint32_t start_address,
    std::span<const uint32_t> instructions,
    const std::map<uint32_t, uint32_t>& branch_overrides,
    const NativeBlockOptions& options);
std::string generate_native_function(
    std::string_view name, uint32_t start_address,
    std::span<const uint32_t> instructions,
    const std::map<uint32_t, uint32_t>& branch_overrides);
} // namespace nwiiu::recomp

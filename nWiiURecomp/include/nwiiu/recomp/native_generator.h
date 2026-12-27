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
    // --leaf-blocks (nxleafblk, fableF3 lever 1): pinned fault-form bodies run
    // over pin::leaf::GuestMemoryView (runtime/fault_access.h): a faulting
    // access does not call a slow path and merge back into the block; it
    // leaves the block (register-only asm branch to nwii_leaf_bail, which
    // hands that instruction to the interpreter). Needs fault_access. Blocks
    // whose restart is not idempotent keep the fault form. Off = unchanged.
    bool leaf_blocks{false};
    // --lean-chain (nxleafblk, fableF3 lever 2): pinned-form tails use the
    // one-test edge (pin::chain_lean: budget fit, patch bit only on the cold
    // side) and the lean indirect exit (pin::indirect_lean: one published
    // pointer table, no gate / null / patch tests). Needs pinned_args. Off =
    // unchanged.
    bool lean_chain{false};
    // --so-static (nxleafblk, fablefn rev 2 waste 1): XER[SO] is 0 for the
    // whole run (no OE form in the translated code; the runtime aborts if one
    // ever sets it), so compares and record forms stop reading XER. The block
    // text starts with #define NWII_SO_STATIC 1 (runtime/ppc_semantics_inl.h).
    bool so_static{false};
    // --reloc-static (nxleafblk, fablefn rev 2 waste 2): relocated branches
    // take the loader's target as a constant once the executor has checked
    // every relocated word (runtime/reloc_static.h) instead of re-reading
    // their own instruction word per call.
    bool reloc_static{false};
    // --fpr-local (nxfpr): leaf-form blocks that touch an FPR keep the FPRs
    // in block locals (runtime/fpr_local.h: lazy load, written back at every
    // exit and bail), so single-precision chains stay in host registers and
    // the exact conversions fold away. Needs leaf_blocks. Off = unchanged.
    bool fpr_local{false};
    // --bswap-elide (nxbswap): FP loads / stores of leaf-form blocks go
    // straight between guest memory and a SIMD register, byte-swapped there
    // (runtime/leaf_access.h read32f / read64pair / ..., ppc_semantics_inl.h
    // inline namespace bs1): ldr s + rev32 .8b instead of ldr w + rev + fmov.
    // The block text starts with #define NWII_BSWAP_ELIDE 1. Needs
    // leaf_blocks. Off = unchanged.
    bool bswap_elide{false};
    // --direct-imports (nximport, fablemain lever 5): a pinned block whose
    // last instruction branches (b / bl / bc, relocated or not) to an address
    // in direct_import_targets tail-calls pin::import_entry when it leaves
    // through that edge with budget left, instead of returning to the
    // executor; the runtime runs the import in place and goes on at lr
    // (runtime/direct_import.h). Needs pinned_args. Off = unchanged output.
    bool direct_imports{false};
    // --multiword-pairs (nxmainrt, swhd row 11 "save/restore helper inlining"):
    // pinned-form lmw / stmw move two registers per access (pinned_codegen.h
    // multiword, runtime/multiword_pair.h). Needs pinned_args. The registry
    // codegen words gain "multiword_pairs". Off = unchanged output.
    bool multiword_pairs{false};
    std::set<uint32_t> direct_import_targets;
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

// nxleafblk --so-static: the instruction can set XER[SO] (an integer OE form:
// addo / subfo / mullwo / divwo / nego and their carrying / extended forms).
// mtxer is unsupported by the runtime (mtspr throws) and mcrxr is not
// decoded, so these are the only writers of SO in guest code.
// nxfpr --fpr-local: the instruction reads or writes an FPR (FP loads /
// stores, psq_*, opcode 4 paired singles, opcodes 59 / 63, the indexed FP
// loads / stores and stfiwx of opcode 31). Over-inclusive is harmless: a
// block without FPR use compiles the same over either view.
inline bool ppc_touches_fpr(uint32_t word) {
    const uint32_t op = word >> 26;
    if (op == 4 || op == 59 || op == 63 || (op >= 48 && op <= 57) || (op >= 60 && op <= 61)) return true;
    if (op != 31) return false;
    switch ((word >> 1) & 0x3FFu) {
    case 535: case 567: case 599: case 631: case 663: case 695: case 727: case 759: case 983:
        return true;
    default:
        return false;
    }
}

inline bool ppc_sets_so(uint32_t word) {
    if ((word >> 26) != 31 || (word & 0x400u) == 0) return false;
    switch ((word >> 1) & 0x1FFu) {
    case 8: case 10: case 40: case 104: case 136: case 138: case 200:
    case 202: case 232: case 234: case 235: case 266: case 459: case 491:
        return true;
    default:
        return false;
    }
}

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

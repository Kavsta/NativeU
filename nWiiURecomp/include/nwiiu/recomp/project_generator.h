#pragma once

#include "nwiiu/analyzer/game_config.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nwiiu::analyzer {
struct Analysis;
struct RpxImage;
} // namespace nwiiu::analyzer

namespace nwiiu::recomp {
struct ProjectSummary {
    uint64_t block_count{};
    uint64_t instruction_count{};
    uint64_t shard_count{};
    std::vector<std::filesystem::path> emitted_files;
    // Profile hook addresses strictly inside a recompiled block. The chained
    // dispatchers cannot stop there, so the runtime refuses these hooks.
    std::vector<uint32_t> uncovered_hooks;
    // With ProjectOptions::only_functions: functions kept / functions analysed.
    uint64_t functions_kept{};
    uint64_t functions_total{};
    uint64_t fused_entries{};
    // With ProjectOptions::hot_order: listed PCs that are recompiled blocks.
    uint64_t hot_blocks{};
    uint64_t instrumented_entries{};
    // --direct-imports: blocks whose import edge tail-calls pin::import_entry.
    uint64_t direct_import_sites{};
};

struct ProjectOptions {
    // --chain-blocks (cschain F2): every block also ends in guarded tail calls
    // to its static successors (run only with NWIIU_BLOCK_CHAIN=1), and every
    // block is registered with its own function so NWIIU_NATIVE_CHAIN=2 can
    // enter it without the shard dispatcher. Off = unchanged output.
    bool chain_blocks{false};
    // --batch-accounting (cschain F3): blocks add pc/instruction count once
    // per block instead of per instruction; faults still see the exact pc and
    // count. Off = unchanged output.
    bool batch_accounting{false};
    // --lean-guard (pm19): the chain tails use the one-global lean guard
    // (block_chain.h chain_ok_lean); only with chain_blocks. Off = unchanged.
    bool lean_guard{false};
    // --fast-guard (nxguest): the chain tails test one per-thread bound,
    // `instruction_count + n <= cpu.chain_endpoint` (block_chain.h chain_fast);
    // the executor folds the gate, the executor test and the patch state into
    // that bound when it starts a native dispatch. Only with chain_blocks;
    // replaces the lean/full guard. Off = unchanged output.
    bool fast_guard{false};
    // --indirect-chain (nxguest): blocks ending in bclr/bcctr look the target
    // up in the executor's native table (block_chain.h indirect_target) and
    // tail-call it instead of returning to the dispatcher; at runtime only with
    // NWIIU_INDIRECT_CHAIN=1. Needs fast_guard. Off = unchanged output.
    bool indirect_chain{false};
    // --lean-pc (nxguest, batch accounting only): instructions whose code only
    // touches registers and guest memory skip their `cpu.pc = literal` store
    // (the memory call gets the literal); a GuestFault restores cpu.pc from
    // the fault's pc in the block's handler. Other exceptions are fatal to the
    // executor (it catches GuestFault only), so their pc is not needed.
    bool lean_pc{false};
    // --lean-pc2 (nxpc2, fable-nxcg T2; implies --lean-pc): helper-form
    // instructions run their helpers over a pc view (runtime/ppc_nopc.h), so
    // no instruction stores cpu.pc; the block keeps its exit pc in a local and
    // writes cpu.pc only where it leaves chained code (return, indirect tail,
    // counted copy), the GuestFault arm takes it from the fault. Off =
    // unchanged output.
    bool lean_pc2{false};
    // --bail-miss (nxguest, batch accounting only): every D-form load/store
    // (lwz..sthu, lfs..stfdu; not lmw/stmw) first tests its page inline; a miss
    // stores the pc and the instructions done, sets cpu.native_bail and returns,
    // and the executor interprets that instruction. The access itself then folds
    // to the fast path: blocks without other calls lose their frame and the
    // register reloads after cold calls.
    bool bail_miss{false};
    // --psq-gqr0 (nxpsq0): psq_l/psq_lu/psq_st/psq_stu with GQR index 0 test
    // GQR0's type and the access's fast page inline and then move the float
    // lanes as one plain 64-bit (32-bit with W) access; any other case runs
    // the generic helper at the same address (ppc_semantics_inl.h
    // psq_l_gqr0 / psq_l_miss). With --lean-pc the pc store moves into the
    // helper arm; with --pinned-args such blocks can take the pinned form.
    // Off = unchanged output.
    bool psq_gqr0{false};
    // --pinned-args (pinregs): blocks pass the memory table, the budget and
    // five hot GPRs to each other as tail-call arguments
    // (runtime/pinned_args.h). Needs the three options above. Off = unchanged.
    bool pinned_args{false};
    // --fault-access (nxfault): pinned-form blocks run their guest loads and
    // stores unchecked (runtime/fault_access.h). Needs --pinned-args. Off =
    // unchanged.
    bool fault_access{false};
    // --leaf-blocks / --lean-chain (nxleafblk): native_generator.h. Off = unchanged.
    bool leaf_blocks{false};
    bool lean_chain{false};
    // --so-static / --reloc-static (nxleafblk, fablefn rev 2): native_generator.h. Off = unchanged.
    bool so_static{false};
    bool reloc_static{false};
    // --fpr-local (nxfpr): native_generator.h. Off = unchanged.
    bool fpr_local{false};
    // --bswap-elide (nxbswap): native_generator.h. Needs --leaf-blocks. Off = unchanged.
    bool bswap_elide{false};
    // --direct-imports (nximport): native_generator.h. Needs --pinned-args. Off = unchanged.
    bool direct_imports{false};
    // --multiword-pairs (nxmainrt): native_generator.h. Needs --pinned-args. Off = unchanged.
    bool multiword_pairs{false};
    // --interpreter-only (wwhd2 bring-up preview): emit the runner, registry,
    // module and program.cmake but no recompiled blocks, so `<prefix>-native`
    // builds in about a minute and runs the whole game through the
    // interpreter with the full renderer (--window). For looking at a new
    // title's menus before the multi-GB shard build exists; not for play.
    bool interpreter_only{false};
    // --only-functions <file> (wwhd2): translate only the functions that
    // contain at least one of these guest addresses (e.g. the PCs of an
    // NWIIU_EXEC_PROFILE run); every other function stays with the
    // interpreter. Unset = every function (unchanged output).
    std::optional<std::set<uint32_t>> only_functions;
    // Blocks per block_NNNN.cpp shard. Tests use small shards to get
    // cross-shard edges from a handful of blocks.
    size_t blocks_per_shard{128};
    // --tar <file|-> (tphd-perf 2026-12-08): write the generated project as
    // one POSIX ustar stream (members "<output-directory name>/<file>", the
    // same bytes) to this file, or to stdout for "-", instead of creating the
    // output directory. Lets a box without disk room for a ~1 GB export
    // stream it straight to the build machine (`... --tar - | zstd | ssh`).
    std::string tar_path;
    // Absolute PCs in the current execution image. Training and fusion
    // require native chaining and batched accounting, in separate builds.
    std::map<uint32_t, uint32_t> hot_successors;
    std::set<uint32_t> edge_sources;
    // --hot-layout (hotcold): program.cmake builds the shard objects with
    // NWII_HOT_LAYOUT=1 (runtime/hot_layout.h: one-test inline memory
    // accessors, cold miss calls). The generated sources do not change.
    bool hot_layout{false};
    // --hot-order <file> (hotcold): guest PCs in the wanted link order,
    // hottest group first (tools/wiiu_hot_order.py from NWIIU_EXEC_PROFILE
    // runs). PCs that are not recompiled block starts are dropped. The export
    // gains hot_order.txt (Mach-O `ld -order_file`, wired in program.cmake)
    // and hot_order.elf.txt (the same order as ELF symbol names), and the
    // listed blocks carry NWII_HOT_BLOCK. Empty = unchanged output.
    std::vector<uint32_t> hot_order;
    // --hot-tiers (nxcode): hot_order_tiers[i] = tier of hot_order[i] (the
    // third column of wiiu_hot_order.py output). Tiers 0 and 1 carry
    // NWII_HOT_BLOCK (O2 + block partition on GCC) and are listed, in order,
    // in hot_sections.ld (an ELF `ld --section-ordering-file` body that packs
    // them at the start of .text); tier 2+ carry NWII_WARM_BLOCK (attribute
    // hot only: .text.hot.*, size-optimised as before). Empty = every listed
    // block is tier 0 and no hot_sections.ld is written (the hotcold output).
    std::vector<uint8_t> hot_order_tiers;
};

// One generated file: path relative to the project directory, contents.
using GeneratedFile = std::pair<std::filesystem::path, std::string>;
// POSIX ustar archive of `files` under `directory/` (a directory member
// first, then regular files, mode 0644 / 0755 for the directory, the given
// mtime), ended by two zero blocks. Throws std::invalid_argument when a
// member name does not fit the ustar name / prefix fields.
void write_ustar(std::ostream& output, std::string_view directory,
                 const std::vector<GeneratedFile>& files, uint64_t mtime);

// The profile decides what the emitted project is called (`<prefix>-native`,
// `<prefix>-module`), which title id the module reports to the host, and which
// image the generated runner will accept. Everything it contributes is baked
// into the generated sources, so the built program never reads the .toml.
ProjectSummary generate_native_project(
    const analyzer::RpxImage& image, const analyzer::Analysis& analysis,
    const std::filesystem::path& output_directory,
    const analyzer::GameConfig& config);
ProjectSummary generate_native_project(
    const analyzer::RpxImage& image, const analyzer::Analysis& analysis,
    const std::filesystem::path& output_directory,
    const analyzer::GameConfig& config, const ProjectOptions& options);
} // namespace nwiiu::recomp

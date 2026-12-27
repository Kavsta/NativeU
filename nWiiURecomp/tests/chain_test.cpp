// cschain (2026-12-05): F1 NWIIU_NATIVE_CHAIN (lean executor re-dispatch,
// direct block entry) and F2 --chain-blocks / NWIIU_BLOCK_CHAIN (guarded tail
// calls between blocks).
//
// A synthetic program of ten blocks in five two-block shards is generated with
// --chain-blocks; the shard sources are checked against a golden fixture that
// is compiled into this test. The program is then run under every mode
// (interpreter only, plain shard dispatch, lean, direct entry, chained tails,
// and their combinations) for every quantum 1..12 and every single-slice
// endpoint 1..64, with and without a runtime patch on a hooked block, and with
// a faulting load. Every slice boundary (pc, count, registers, stop) must match
// the interpreter exactly: pre-emption points do not move.
//
// pm19: chain_lean_test compiles this file with NWIIU_CHAIN_BATCH=1
// NWIIU_CHAIN_LEAN=1 against the program generated with --chain-blocks
// --batch-accounting --lean-guard (tails read g_chain_gate and call
// chain_ok_lean): the same quantum / endpoint / patch / import / fault parity
// suite, so the lean guard makes the same decision as the full guard at every
// slice boundary, with and without a runtime patch.
//
// nxguest: chain_fast_test compiles this file with NWIIU_CHAIN_BATCH=1
// NWIIU_CHAIN_LEAN=1 NWIIU_CHAIN_FAST=1 against the program generated with
// --fast-guard --indirect-chain as well (one-compare tails on
// cpu.chain_endpoint; B7's blr tail-calls its return block through
// indirect_target): the same parity suite plus modes with
// NWIIU_INDIRECT_CHAIN on, so chained, indirect-chained and unchained runs
// stop at the same slice boundaries as the interpreter.
//
// Regenerate the fixture: NWIIU_REGEN_FIXTURE=1 ./chain_test, then rebuild.
//
// pinregs: chain_pinned_test compiles this file with NWIIU_CHAIN_BATCH=1
// NWIIU_CHAIN_LEAN=1 NWIIU_CHAIN_PINNED=1 against the program generated with
// --pinned-args on top (runtime/pinned_args.h: blocks pass the memory table,
// the budget and five GPRs as tail-call arguments; the plain symbols are entry
// thunks). The same parity suite, so every slice boundary, the runtime patch,
// the import call and the faulting load see exactly the state the interpreter
// has; the per-index fault test also runs a pinned block (r3 / r4 are pinned
// and written before the faults) with and without a chainable budget.
//
// cschain F3: chain_batch_test compiles this file with NWIIU_CHAIN_BATCH=1
// against the same program generated with --chain-blocks --batch-accounting
// (pc/count added once per block, materialised on faults), so the whole suite
// - every quantum, every endpoint, runtime patch, import call, faulting load -
// checks pc and count at every slice boundary and on faults with batched
// blocks. It also runs a synthetic block that faults at each memory
// instruction index (loads and stores, unmapped and read-only) against the
// unbatched block and the interpreter.
#include "nwiiu/analyzer/analysis.h"
#include "nwiiu/analyzer/rpx.h"
#include "nwiiu/recomp/project_generator.h"
#include "runtime/block_chain.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "runtime/direct_import.h"
#include "runtime/lean_import.h"
#include "runtime/savestate.h"
#include "nwiiu/recomp/native_generator.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <unistd.h>

using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::ExecutionSlice;
using nwii::runtime::Executor;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::SliceCategory;

// Defined by the generated fixture (tests/generated/chain_project_fixture.cpp).
void register_recompiled_blocks_0000(Executor&);
void register_recompiled_blocks_0001(Executor&);
void register_recompiled_blocks_0002(Executor&);
void register_recompiled_blocks_0003(Executor&);
void register_recompiled_blocks_0004(Executor&);
extern "C" void dispatch_recompiled_blocks_0002(CPUContext&, GuestMemory&);
extern "C" void dispatch_recompiled_blocks_0004(CPUContext&, GuestMemory&);
extern "C" void recomp_02000024(CPUContext&, GuestMemory&);
#if NWIIU_CHAIN_BATCH
// Defined by tests/generated/batch_fault_fixture.cpp.
extern "C" void batch_fault_plain(CPUContext&, GuestMemory&);
extern "C" void batch_fault_batched(CPUContext&, GuestMemory&);
#endif
#if NWIIU_CHAIN_PINNED
// Defined by tests/generated/pinned_fault_fixture.cpp (entry thunks).
extern "C" void batch_fault_pinned(CPUContext&, GuestMemory&);
extern "C" void multiword_plain(CPUContext&, GuestMemory&);
extern "C" void multiword_pinned(CPUContext&, GuestMemory&);
#endif

namespace {
#if NWIIU_CHAIN_LEAN
constexpr bool kLean = true;
#else
constexpr bool kLean = false;
#endif
#if NWIIU_CHAIN_FAST
constexpr bool kFast = true;
#else
constexpr bool kFast = false;
#endif
#if NWIIU_CHAIN_PINNED
constexpr bool kPinned = true;
#else
constexpr bool kPinned = false;
#endif
#if NWIIU_CHAIN_PC2
constexpr bool kPc2 = true;  // nxpc2 --lean-pc2 (on the fast flavour)
#else
constexpr bool kPc2 = false;
#endif
#if NWIIU_CHAIN_LEANCHAIN
constexpr bool kLeanChain = true;  // nxleafblk --lean-chain (on the pinned pc2 flavour)
#else
constexpr bool kLeanChain = false;
#endif
#if NWIIU_CHAIN_DIMPORT
// nximport --direct-imports (on the lean-chain flavour): B2's `bl IMPORT` and
// B9's `bl EXIT` tail-call pin::import_entry; modes with the lean import path
// on run them in place (runtime/direct_import.h).
constexpr bool kDimport = true;
#else
constexpr bool kDimport = false;
#endif
bool g_gen_dimport = kDimport;  // generate_shards: --direct-imports (off = the base fixture)
#if NWIIU_CHAIN_BATCH
constexpr bool kBatch = true;
#else
constexpr bool kBatch = false;
#endif
constexpr uint32_t kText = 0x02000000;
constexpr uint32_t kImport = 0x02000100;  // returns to lr
constexpr uint32_t kExit = 0x02000104;    // guest exit
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kUnmapped = 0x0F000000;
constexpr uint32_t kHook = kText + 0x24;

uint32_t addi(uint32_t d, uint32_t a, int16_t imm) {
    return (14u << 26) | (d << 21) | (a << 16) | static_cast<uint16_t>(imm);
}
uint32_t cmpwi(uint32_t a, int16_t imm) {
    return (11u << 26) | (a << 16) | static_cast<uint16_t>(imm);
}
uint32_t b(uint32_t from, uint32_t to, bool link) {
    return (18u << 26) | ((to - from) & 0x03FFFFFCu) | (link ? 1u : 0u);
}
uint32_t bc(uint32_t bo, uint32_t bi, uint32_t from, uint32_t to) {
    return (16u << 26) | (bo << 21) | (bi << 16) | ((to - from) & 0xFFFCu);
}
uint32_t lwz(uint32_t d, uint32_t a, int16_t imm) {
    return (32u << 26) | (d << 21) | (a << 16) | static_cast<uint16_t>(imm);
}
uint32_t stw(uint32_t s, uint32_t a, int16_t imm) {
    return (36u << 26) | (s << 21) | (a << 16) | static_cast<uint16_t>(imm);
}
constexpr uint32_t kNop = 0x60000000;
constexpr uint32_t kBlr = 0x4E800020;

// Block layout (address offset, instructions), two blocks per shard:
//  s0: B0 00 addi r3,r3,1 ; bl F(30)          cross-shard call
//      B1 08 addi r4,r4,2 ; cmpwi r3,6 ; blt 00   in-shard loop, falls to B2
//  s1: B2 14 bl IMPORT                         import, returns to 18
//      B3 18 addi r5,r5,5 ; b 24               to the hookable block
//  s2: B4 20 nop                               never run
//      B5 24 lwz r7,0(r8) ; b 40               hook target, cross-shard branch
//  s3: B6 2C nop                               never run
//      B7 30 F: addi r6,r6,3 ; blr             dynamic return to B1
//  s4: B8 38 nop ; nop                         never run
//      B9 40 addi r9,r9,1 (relocated) ; bl EXIT
std::vector<uint32_t> program() {
    std::vector<uint32_t> w(0x48 / 4, kNop);
    const auto at = [&](uint32_t offset, uint32_t word) { w[offset / 4] = word; };
    at(0x00, addi(3, 3, 1));
    at(0x04, b(kText + 0x04, kText + 0x30, true));
    at(0x08, addi(4, 4, 2));
    at(0x0C, cmpwi(3, 6));
    at(0x10, bc(12, 0, kText + 0x10, kText + 0x00));
    at(0x14, b(kText + 0x14, kImport, true));
    at(0x18, addi(5, 5, 5));
    at(0x1C, b(kText + 0x1C, kText + 0x24, false));
    at(0x24, lwz(7, 8, 0));
    at(0x28, b(kText + 0x28, kText + 0x40, false));
    at(0x30, addi(6, 6, 3));
    at(0x34, kBlr);
    at(0x40, addi(9, 9, 1));
    at(0x44, b(kText + 0x44, kExit, true));
    return w;
}

nwiiu::analyzer::RpxImage make_rpx() {
    nwiiu::analyzer::RpxImage image;
    image.entry_point = kText;
    image.file_info = nwiiu::analyzer::RpxFileInfo{};
    image.file_info->core_stack_size = 0x1000;
    nwiiu::analyzer::Section text;
    text.index = 0;
    text.name = ".text";
    text.type = nwiiu::analyzer::kShtProgbits;
    text.flags = nwiiu::analyzer::kShfAlloc | nwiiu::analyzer::kShfExec;
    text.address = kText;
    for (const uint32_t word : program()) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            text.data.push_back(static_cast<uint8_t>(word >> shift));
        }
    }
    text.stored_size = static_cast<uint32_t>(text.data.size());
    text.decompressed_size = text.stored_size;
    image.sections.push_back(std::move(text));
    // A loader-relocated immediate in B9: the block carries a relocated-word
    // check that only runs without an executor (external hosts).
    image.relocations.push_back(nwiiu::analyzer::Relocation{
        0, kText + 0x42, nwiiu::analyzer::kRppcAddr16Lo, 0, {}, 0, 0x00000002});
    if (kDimport) {
        // nximport: IMPORT and EXIT as RPL function imports, so the generator
        // sees them (execution_image.imports) and --direct-imports finds the
        // two edges. Without the option the output stays the base fixture.
        image.symbols.push_back({0, "ChainTestImport", kImport, 0, 0x12, 0, 0});
        image.symbols.push_back({1, "ChainTestExit", kExit, 0, 0x12, 0, 0});
        image.imports.push_back({"coreinit", {0, 1}, {}});
    }
    return image;
}

nwiiu::analyzer::Analysis make_analysis() {
    nwiiu::analyzer::Analysis analysis;
    const std::array<std::pair<uint32_t, uint32_t>, 10> blocks{{
        {0x00, 2}, {0x08, 3}, {0x14, 1}, {0x18, 2}, {0x20, 1},
        {0x24, 2}, {0x2C, 1}, {0x30, 2}, {0x38, 2}, {0x40, 2}}};
    for (const auto& [offset, count] : blocks) {
        nwiiu::analyzer::Function function;
        function.start = kText + offset;
        function.end = kText + offset + count * 4;
        function.instruction_count = count;
        function.basic_blocks.push_back(nwiiu::analyzer::BasicBlock{
            kText + offset, kText + offset + count * 4, count});
        analysis.functions.emplace(kText + offset, std::move(function));
    }
    return analysis;
}

nwiiu::analyzer::GameConfig make_config() {
    nwiiu::analyzer::GameConfig config;
    config.project_name = "Chain Test";
    config.target_prefix_override = "chaintest";
    config.hle_hooks = {{kHook, "Yaz0Decode"}};
    return config;
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    test::require(static_cast<bool>(input), "file opens: " + path.string());
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

std::string generate_shards(bool chain_blocks, bool batch = false,
                            bool lean = false, bool fast = false) {
    const auto root = std::filesystem::temp_directory_path() /
                      ("nwiiu_chain_test_" + std::to_string(chain_blocks) +
                       std::to_string(batch) + std::to_string(lean) +
                       std::to_string(fast) + "_" +
                       std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    nwiiu::recomp::ProjectOptions options;
    options.chain_blocks = chain_blocks;
    options.batch_accounting = batch;
    options.lean_guard = lean;
    options.fast_guard = fast;
    options.indirect_chain = fast;
    options.lean_pc = fast;  // nxguest --lean-pc rides on the fast flavour
    options.lean_pc2 = fast && kPc2;
    options.bail_miss = fast && !kPinned;  // and --bail-miss (fault scenario: interpreter takes the access)
    options.pinned_args = kPinned && chain_blocks && batch && lean;
    options.lean_chain = kLeanChain && options.pinned_args;
    options.direct_imports = g_gen_dimport && options.pinned_args;
    options.blocks_per_shard = 2;
    const auto summary = nwiiu::recomp::generate_native_project(
        make_rpx(), make_analysis(), root, make_config(), options);
    test::require(summary.shard_count == 5, "five shards");
    std::string text;
    for (size_t shard = 0; shard < summary.shard_count; ++shard) {
        char name[32];
        std::snprintf(name, sizeof name, "block_%04zu.cpp", shard);
        text += read_file(root / name);
    }
    std::filesystem::remove_all(root);
    return text;
}

size_t count_of(const std::string& text, const std::string& needle) {
    size_t n = 0;
    for (size_t at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + 1)) {
        ++n;
    }
    return n;
}

#if NWIIU_CHAIN_BATCH
// Synthetic block for the per-index fault test (its own text range):
//   00 addi r3,r3,1   04 lwz r4,0(r20)  08 addi r5,r5,1  0C lwz r6,0(r21)
//   10 stw r3,4(r22)  14 addi r7,r7,1   18 lwz r8,0(r23)  1C bl EXIT
constexpr uint32_t kFaultText = 0x02100000;
constexpr uint32_t kFaultExit = kFaultText + 0x100;
constexpr uint32_t kReadOnly = 0x10001000;
std::vector<uint32_t> fault_block() {
    return {addi(3, 3, 1), lwz(4, 20, 0), addi(5, 5, 1), lwz(6, 21, 0),
            stw(3, 22, 4), addi(7, 7, 1), lwz(8, 23, 0),
            b(kFaultText + 0x1C, kFaultExit, true)};
}

// pinregs: 00 stmw r29,0(r20)  04 addi r3,r3,1  08 lmw r28,0(r21)  0C bl EXIT
// (r30 / r31 are pinned, r28 / r29 are not; r3 is pinned).
constexpr uint32_t kMultiText = 0x02100200;
std::vector<uint32_t> multiword_block() {
    return {(47u << 26) | (29u << 21) | (20u << 16),
            addi(3, 3, 1),
            (46u << 26) | (28u << 21) | (21u << 16),
            b(kMultiText + 0x0C, kFaultExit, true)};
}

std::string generate_fault_fixture() {
    const auto words = fault_block();
    nwiiu::recomp::NativeBlockOptions batched;
    batched.batch_accounting = true;
    batched.lean_pc = kFast;  // fast flavour: pc stores only where observed
    batched.lean_pc2 = kPc2;
    std::string text =
           nwiiu::recomp::generate_native_block("batch_fault_plain",
                                                kFaultText, words, {}) +
           "\n" +
           nwiiu::recomp::generate_native_block("batch_fault_batched",
                                                kFaultText, words, {},
                                                batched);
    if (kPinned) {
        nwiiu::recomp::NativeBlockOptions pinned;
        pinned.chain = pinned.batch_accounting = pinned.lean_guard = true;
        pinned.pinned_args = true;
        pinned.fast_guard = kFast;  // nxcode: the NX flavour under the pinned one
        pinned.lean_pc = kFast;
        pinned.lean_pc2 = kPc2;
        pinned.lean_chain = kLeanChain;
        // nximport: the block's `bl EXIT` is an import edge (not armed in the
        // fault test: import_entry only flushes and returns).
        pinned.direct_imports = kDimport;
        if (kDimport) pinned.direct_import_targets.insert(kFaultExit);
        text += "\n" + nwiiu::recomp::generate_native_block(
                           "batch_fault_pinned", kFaultText, words, {}, pinned);
        // stmw / lmw are written out per register in pinned form.
        const auto multi = multiword_block();
        text += "\n" + nwiiu::recomp::generate_native_block(
                           "multiword_plain", kMultiText, multi, {}, batched) +
                "\n" + nwiiu::recomp::generate_native_block(
                           "multiword_pinned", kMultiText, multi, {}, pinned);
    }
    return text;
}
#endif

// The emitted edge test for a successor at pc with n instructions.
std::string edge(uint32_t pc, int n) {
    char text[96];
    if (kFast)
        std::snprintf(text, sizeof text,
                      "cpu.pc == 0x%08X && nwii::runtime::chain_fast(cpu, %d)", pc, n);
    else
        std::snprintf(text, sizeof text, "%s0x%08X, %d)",
                      kLean ? "chain_ok_lean(cpu, " : "chain_ok(cpu, ", pc, n);
    return text;
}

void test_generator_output() {
    const std::string chained = generate_shards(true, kBatch, kLean, kFast);
    const std::string guard = kFast ? "chain_fast(cpu, "
                              : kLean ? "chain_ok_lean(cpu, " : "chain_ok(cpu, ";
    const std::string gate =
        kFast ? "#if NWII_CAN_CHAIN\n    {\n"
        : kLean ? "if (nwii::runtime::g_chain_gate.enabled)"
                : "if (nwii::runtime::g_block_chain)";
    if (std::getenv("NWIIU_REGEN_FIXTURE") != nullptr) {
        std::ofstream(NWIIU_CHAIN_FIXTURE_PATH, std::ios::binary) << chained;
#if NWIIU_CHAIN_BATCH
        std::ofstream(NWIIU_BATCH_FAULT_FIXTURE_PATH, std::ios::binary)
            << generate_fault_fixture();
#endif
        std::fprintf(stderr, "fixture written: rebuild and rerun\n");
        std::exit(0);
    }
    test::require(read_file(NWIIU_CHAIN_FIXTURE_PATH) == chained,
                  "chain fixture matches the generator output "
                  "(NWIIU_REGEN_FIXTURE=1 to refresh)");
    if (kPc2) {
        // nxpc2 --lean-pc2: no instruction stores cpu.pc (addi / lwz are
        // inline forms; cmpwi, bc and the six b / bl / blr run over the pc view); every
        // block keeps its exit pc in nwii_next, its tails test that, and
        // cpu.pc is written once where it leaves chained code. Fault arms:
        // pc from the fault (always), block start for host exceptions.
        test::require(count_of(chained, "\n    cpu.pc = 0x") == 0,
                      "no per-instruction pc store");
        test::require(count_of(chained, "nopc::Ctx nwii_v{cpu, 0x") == 8,
                      "8 helper-form instructions run over the pc view");
        test::require(count_of(chained, "    uint32_t nwii_next = 0;\n") == 10 &&
                          count_of(chained, "    cpu.pc = nwii_next;\n") >= 10,
                      "one exit variable per block, stored on the exits");
        test::require(count_of(chained, "        cpu.pc = fault.pc;\n") == 10 &&
                          chained.find("if (fault.pc != 0)") == std::string::npos,
                      "the GuestFault arm takes the pc from the fault");
        test::require(count_of(chained, "nwii_next == 0x02000030 && ") == 2 &&
                          count_of(chained, "nwii_next == 0x02000000 && ") == 1 &&
                          count_of(chained, "nwii_next == 0x02000040 && ") == 2 &&
                          chained.find("cpu.pc == 0x") == std::string::npos,
                      "tails test the exit variable, not cpu.pc");
        test::require(kPinned ? count_of(chained, "pin::ppc::nopc::") > 0 &&
                                    chained.find("nwii::runtime::ppc::") == std::string::npos
                              : chained.find("pin::") == std::string::npos,
                      "pinned bodies use the pinned pc view");
        const std::string without = generate_shards(true, kBatch, kLean, kFast);
        test::require(without == chained, "deterministic");
        // nximport --direct-imports: exactly the two import edges (B2 bl
        // IMPORT, B9 bl EXIT) tail-call import_entry, on the exit variable,
        // with budget left; nothing else changes (base fixture).
        test::require(count_of(chained, "nwii::runtime::pin::import_entry(NWII_PIN_PASS);") == (kDimport ? 2u : 0u) &&
                          count_of(chained, "nwii_next == 0x02000100 && cpu.budget >= 2) {\n"
                                            "            cpu.pc = 0x02000100;\n") == (kDimport ? 1u : 0u) &&
                          count_of(chained, "nwii_next == 0x02000104 && cpu.budget >= 2) {\n"
                                            "            cpu.pc = 0x02000104;\n") == (kDimport ? 1u : 0u),
                      "direct import edges exactly with --direct-imports");
#ifdef NWIIU_CHAIN_BASE_FIXTURE_PATH
        g_gen_dimport = false;
        test::require(generate_shards(true, kBatch, kLean, kFast) == read_file(NWIIU_CHAIN_BASE_FIXTURE_PATH),
                      "without --direct-imports the output is the lean-chain fixture");
        g_gen_dimport = kDimport;
#endif
#if NWIIU_CHAIN_BATCH
        test::require(read_file(NWIIU_BATCH_FAULT_FIXTURE_PATH) == generate_fault_fixture(),
                      "fault fixture matches the generator output");
#endif
        return;
    }
#if NWIIU_CHAIN_PINNED
    {
        // Ten blocks: a pinned-convention body and a standard entry each.
        // Tails pass the pinned values; the gate / executor / budget tests are
        // pin::chain_ok on the pinned counter; every non-chained end flushes.
        const std::string pin_guard = "nwii::runtime::pin::chain_ok(cpu.budget, ";
        test::require(count_of(chained, "(NWII_PIN_PARAMS) {") == 10 &&
                          count_of(chained, "nwii::runtime::pin::enter(&recomp_") == 10,
                      "every block has a pinned body and a standard entry");
        test::require(chained.find(pin_guard + "0x02000030, 2)") != std::string::npos &&
                          chained.find(pin_guard + "0x02000000, 2)") != std::string::npos &&
                          chained.find(pin_guard + "0x02000040, 2)") != std::string::npos,
                      "call, loop back edge and cross-shard branch chain");
        test::require(chained.find(pin_guard + "0x02000024") == std::string::npos &&
                          chained.find(pin_guard + "0x02000100") == std::string::npos,
                      "hookable blocks and imports are never chain targets");
        test::require(count_of(chained, "_p(NWII_PIN_PASS);") ==
                          count_of(chained, pin_guard),
                      "every pinned tail passes the pinned arguments");
        test::require(count_of(chained, "    cpu.flush_exit(") == 10 &&
                          count_of(chained, "        cpu.flush_fault();\n"
                                            "        nwii::runtime::batch_fault(cpu.real, ") == 10,
                      "every block flushes at its exit and in its fault handler");
        test::require(chained.find("nwii::runtime::ppc::") == std::string::npos &&
                          chained.find("    cpu.instruction_count += ") == std::string::npos &&
                          count_of(chained, "    cpu.account(") == 10,
                      "pinned bodies use the view helpers and the pinned count");
        // nxcode: on the Switch flavour the bclr block (B7) tail-calls the
        // pinned body the indirect table holds, on the pinned budget.
        test::require(count_of(chained, "nwii::runtime::pin::indirect_target(cpu.real, cpu.budget)") ==
                              (kFast ? 1u : 0u) &&
                          count_of(chained, "nwii::runtime::indirect_target(cpu)") == 0,
                      "pinned indirect tail exactly with --indirect-chain");
        test::require(!kFast || (chained.find("chain_fast(") == std::string::npos &&
                                 count_of(chained, "if (fault.pc != 0) cpu.pc = fault.pc;") == 10),
                      "pinned form needs no fast guard; lean-pc keeps its fault arm");
        test::require(chained.find("&recomp_02000024, &recomp_02000024_p);") !=
                          std::string::npos,
                      "blocks are registered with their standard entry and "
                      "their pinned body");
        test::require(read_file(NWIIU_BATCH_FAULT_FIXTURE_PATH) ==
                          generate_fault_fixture(),
                      "fault fixture matches the generator output");
        // lmw / stmw: pinned form, the register loop written out.
        nwiiu::recomp::NativeBlockOptions opt;
        opt.chain = opt.batch_accounting = opt.lean_guard = opt.pinned_args = true;
        opt.chain_targets.emplace(kText + 8, nwiiu::recomp::ChainTarget{1, "next"});
        const std::array<uint32_t, 2> multi{0xBBC10008u /* lmw r30,8(r1) */,
                                            addi(3, 3, 1)};
        const auto unrolled = nwiiu::recomp::generate_native_block(
            "unrolled", kText, multi, {}, opt);
        test::require(unrolled.find("CPUContextView") != std::string::npos &&
                          unrolled.find("ppc::lmw") == std::string::npos &&
                          unrolled.find("    cpu.pc = 0x02000000;\n    {\n"
                                        "        const uint32_t nwii_ea = cpu.gpr[1] + static_cast<uint32_t>(8);\n"
                                        "        cpu.gpr[30] = memory.read32(nwii_ea + 0u, cpu.pc);\n"
                                        "        cpu.gpr[31] = memory.read32(nwii_ea + 4u, cpu.pc);\n"
                                        "    }\n    cpu.pc += 4;\n") != std::string::npos,
                      "lmw is written out per register in pinned form");
        // A quantized paired-single load is not forced inline over the
        // views: fallback form (spill, plain body and guard, reload for the
        // tail).
        const std::array<uint32_t, 2> words{0xE0230000u /* psq_l f1,0(r3),0,0 */,
                                            addi(3, 3, 1)};
        const auto fallback = nwiiu::recomp::generate_native_block(
            "fallback", kText, words, {}, opt);
        test::require(fallback.find("nwii::runtime::pin::spill(cpu, ") != std::string::npos &&
                          fallback.find("CPUContextView") == std::string::npos &&
                          fallback.find("nwii::runtime::ppc::psq_l") != std::string::npos &&
                          fallback.find("chain_ok_lean(cpu, 0x02000008, 1)") != std::string::npos &&
                          fallback.find("return next_p(NWII_PIN_RELOAD);") != std::string::npos &&
                          fallback.find("    cpu.instruction_count += 2;") != std::string::npos,
                      "a block with psq_l is emitted in fallback form");
        opt.fast_guard = true;  // nxcode: fallback blocks keep the fast guard
        const auto fallback_fast = nwiiu::recomp::generate_native_block(
            "fallback", kText, words, {}, opt);
        test::require(fallback_fast.find("nwii::runtime::chain_fast(cpu, 1)") != std::string::npos &&
                          fallback_fast.find("return next_p(NWII_PIN_RELOAD);") != std::string::npos,
                      "a fallback block under --fast-guard uses chain_fast, then reloads");
        opt.fast_guard = false;
        opt.bail_miss = true;
        bool refused_bail = false;
        try {
            (void)nwiiu::recomp::generate_native_block("x", kText, multi, {}, opt);
        } catch (const std::invalid_argument&) {
            refused_bail = true;
        }
        test::require(refused_bail, "--pinned-args refuses --bail-miss");
        opt.bail_miss = false;
        opt.lean_guard = false;
        bool refused = false;
        try {
            (void)nwiiu::recomp::generate_native_block("x", kText, words, {}, opt);
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        test::require(refused, "--pinned-args needs the lean chained batched flavour");
        test::require(generate_shards(false).find("pinned") == std::string::npos,
                      "default output carries no pinned code");
        return;
    }
#endif
    // Tails: B0 -> F (call) and B1 (fall-through after return is dynamic, but
    // bl also falls through statically), B1 -> B0 / B2, B5 -> B9, B9 -> none
    // (EXIT is an import, not a block). B3 -> B5 is a hook target: no tail.
    test::require(chained.find(edge(0x02000030, 2)) != std::string::npos,
                  "call into another shard chains");
    test::require(chained.find(edge(0x02000000, 2)) != std::string::npos,
                  "loop back edge chains");
    test::require(chained.find(edge(0x02000040, 2)) != std::string::npos,
                  "cross-shard branch chains");
    test::require(chained.find("cpu.pc == 0x02000024 && ") == std::string::npos,
                  "a hookable block is never a chain target");
    test::require(chained.find("cpu.pc == 0x02000100 && ") == std::string::npos,
                  "an import is never a chain target");
    // nxguest: only the bclr block (B7) gets the indirect tail, only with the
    // option, and the fast guard replaces both other guards.
    test::require(count_of(chained, "indirect_target(cpu)") == (kFast ? 1u : 0u),
                  "one indirect tail (B7 blr) exactly with --indirect-chain");
    test::require(!kFast || (chained.find("g_chain_gate") == std::string::npos &&
                             chained.find("chain_ok") == std::string::npos),
                  "the fast guard replaces the lean and full guards");
    test::require(kFast || chained.find("chain_fast(") == std::string::npos,
                  "no fast guard without --fast-guard");
    // (--bail-miss blocks include block_chain.h for native_bail without tails.)
    test::require(kFast ? count_of(chained, gate) <=
                              count_of(chained, "#include \"runtime/block_chain.h\"")
                        : count_of(chained, gate) ==
                              count_of(chained, "#include \"runtime/block_chain.h\""),
                  "every tail is behind the runtime gate");
    test::require(chained.find("&recomp_02000024);") != std::string::npos,
                  "blocks are registered with their own function");
    test::require(kFast || kLean == (chained.find("g_chain_gate") != std::string::npos) &&
                      kLean == (chained.find("chain_ok_lean(") !=
                                std::string::npos) &&
                      (kLean ? chained.find("g_block_chain") ==
                                       std::string::npos &&
                                   chained.find("chain_ok(") ==
                                       std::string::npos
                             : true),
                  "the lean guard is emitted only with --lean-guard, and then "
                  "replaces the full guard");
    // The lean flag changes only the tails: without it the output is the
    // existing flavour (and equals the non-lean fixture of the other suites).
    test::require(kLean || generate_shards(true, kBatch, false) == chained,
                  "default output is unchanged when the flag is not given");
    test::require(kFast || generate_shards(true, kBatch, kLean, false) == chained,
                  "output without --fast-guard is unchanged");
#if NWIIU_CHAIN_BATCH
    test::require(read_file(NWIIU_BATCH_FAULT_FIXTURE_PATH) ==
                      generate_fault_fixture(),
                  "batch fault fixture matches the generator output");
    // Batched: no per-instruction count, one add and one fault handler per
    // block (ten blocks), a literal pc per instruction (18 instructions).
    test::require(chained.find("++cpu.instruction_count") == std::string::npos,
                  "batched blocks do not count per instruction");
    test::require(count_of(chained, "    cpu.instruction_count += ") == 10,
                  "one count update per block");
    // --lean-pc (fast flavour) adds a GuestFault handler (restores the pc of
    // the faulting access) in front of the catch-all one.
    test::require(count_of(chained, "nwii::runtime::batch_fault(cpu, ") == (kFast ? 20u : 10u),
                  "one fault handler per block");
    test::require(count_of(chained, "if (fault.pc != 0) cpu.pc = fault.pc;") == (kFast ? 10u : 0u),
                  "lean-pc blocks restore the pc from the fault");
    test::require(!kFast || count_of(chained, "    cpu.pc = 0x") < count_of(generate_shards(true, kBatch, kLean, false), "    cpu.pc = 0x"),
                  "lean-pc drops pc stores nothing observes");
    test::require(kFast == (chained.find("return nwii::runtime::native_bail(cpu, 0x") != std::string::npos),
                  "bail-miss tests every D-form access inline (fast flavour only)");
    if (kFast) {
        // X-forms: lwzx r3,r4,r5 / stwx r3,r0,r5 / lfdx f1,r4,r5, then blr.
        nwiiu::recomp::NativeBlockOptions bail;
        bail.batch_accounting = true;
        bail.bail_miss = true;
        const std::vector<uint32_t> words{0x7C64282Eu, 0x7C60292Eu, 0x7C242CAEu, 0x4E800020u};
        const auto xform = nwiiu::recomp::generate_native_block("xform", 0x02200000, words, {}, bail);
        test::require(xform.find("fast_span_ok<uint32_t>(cpu.gpr[4] + cpu.gpr[5], false)") != std::string::npos &&
                          xform.find("fast_span_ok<uint32_t>(cpu.gpr[5], true)") != std::string::npos &&
                          xform.find("fast_span_ok<uint64_t>(cpu.gpr[4] + cpu.gpr[5], false)") != std::string::npos &&
                          xform.find("native_bail(cpu, 0x02200008, 2, cpu.gpr[4] + cpu.gpr[5], 8)") != std::string::npos,
                      "bail-miss tests X-form accesses with (ra|0) + rb");
    }
    test::require(chained.find("    cpu.instruction_count += 2;\n#if "
                               "NWII_CAN_CHAIN") != std::string::npos,
                  "the count is final before the chain tails test the budget");
    test::require(chained.find("        nwii::runtime::batch_fault(cpu, "
                               "0x02000024);") != std::string::npos,
                  "the handler names its block start");
    const std::string unbatched = generate_shards(true, false);
    test::require(count_of(unbatched, "++cpu.instruction_count") == 18 &&
                      unbatched.find("batch_fault") == std::string::npos,
                  "default output counts every instruction, no handler");
#else
    test::require(chained.find("batch_fault") == std::string::npos,
                  "no batching without the option");
#endif
    // Dispatchers are untouched by the option.
    const std::string plain = generate_shards(false);
    test::require(plain.find("block_chain.h") == std::string::npos &&
                      plain.find("NWII_MUSTTAIL") == std::string::npos &&
                      plain.find("&recomp_") == std::string::npos,
                  "default output carries no chain code");
    const auto dispatchers = [](const std::string& text) {
        std::string out;
        for (size_t at = text.find("extern \"C\" void dispatch_");
             at != std::string::npos;
             at = text.find("extern \"C\" void dispatch_", at + 1)) {
            out += text.substr(at, text.find("\nvoid register_", at) - at);
        }
        return out;
    };
    // --bail-miss (fast flavour) adds `&& !cpu.native_bail` to each loop.
    std::string chained_dispatchers = dispatchers(chained);
    for (std::string::size_type at; (at = chained_dispatchers.find(" && !cpu.native_bail")) != std::string::npos;)
        chained_dispatchers.erase(at, 20);
    test::require(kFast == (dispatchers(chained) != chained_dispatchers),
                  "bail-miss dispatchers stop on cpu.native_bail");
    test::require(dispatchers(plain) == chained_dispatchers,
                  "shard dispatchers identical with and without the option");
}

struct Mode {
    const char* name;
    bool natives;
    int native_chain;
    bool block_chain;
    bool indirect{false};  // nxguest NWIIU_INDIRECT_CHAIN
    bool pinned_entry = false;  // pinregs NWIIU_PINNED_ENTRY
    bool lean_import = false;   // pm19 NWIIU_LEAN_IMPORT (nximport modes)
    int direct_import = -1;     // nximport set_direct_import_override
    bool tls_cache = false;     // nximport NWIIU_NX_TLS_CACHE
    bool armed = false;         // the direct path is expected to run
};
constexpr Mode kModes[] = {
    {"interpreter", false, 0, false},
    {"plain", true, 0, false},
    {"lean", true, 1, false},
    {"direct", true, 2, false},
    {"chain", true, 0, true},
    {"lean+chain", true, 1, true},
    {"direct+chain", true, 2, true},
    {"direct+chain(no flag)", true, 2, false},
    {"direct+chain+indirect", true, 2, true, true},
    {"lean+chain+indirect(no direct)", true, 1, true, true},
    {"direct+indirect(no chain flag)", true, 2, false, true},
#if NWIIU_CHAIN_PINNED
    // The executor calls the pinned bodies itself instead of the entries.
    {"direct+pinned entry", true, 2, false, false, true},
    {"direct+chain+pinned entry", true, 2, true, false, true},
    {"lean+chain+pinned entry", true, 1, true, false, true},
    // nxcode: pinned bodies in the indirect table (pin::indirect_target).
    {"direct+chain+indirect+pinned entry", true, 2, true, true, true},
#endif
#if NWIIU_CHAIN_DIMPORT
    // nximport: the lean import path without and with direct import calls
    // (15 = the reference for the direct modes' states), the TLS cache, and
    // configurations where the direct path must stay unarmed.
    {"direct+chain+indirect+pinned entry+lean import", true, 2, true, true, true, true, 0},
    {"...+direct import", true, 2, true, true, true, true, 1, false, true},
    {"...+direct import+tls cache", true, 2, true, true, true, true, 1, true, true},
    {"...+lean import, tls cache only", true, 2, true, true, true, true, 0, true},
    {"lean(1)+chain+indirect+pinned+direct import (not armed)", true, 1, true, true, true, true, 1},
    {"direct+chain+pinned+direct import, no indirect (not armed)", true, 2, true, false, true, true, 1},
    {"direct+chain+indirect+pinned+direct import, no lean import (not armed)", true, 2, true, true, true, false, 1},
#endif
};

struct Boundary {
    uint32_t pc{};
    uint64_t count{};
    std::array<uint32_t, 32> gpr{};
    uint32_t lr{};
    decltype(CPUContext::cr) cr{};
    int category{};
    int stop{};
    uint32_t stop_pc{};
    uint64_t stop_count{};
    bool operator==(const Boundary&) const = default;
};

struct Outcome {
    std::vector<Boundary> boundaries;
    uint64_t dispatches{};
    uint32_t import_calls{};
    uint32_t patch_calls{};
    // nximport: the save-state bytes of the context at every slice boundary
    // (state_io), imports run in place, handler calls that saw the gate state.
    std::vector<std::vector<uint8_t>> states;
    uint64_t direct_calls{};
};

std::vector<uint8_t> context_state(CPUContext& cpu) {
    nwii::runtime::state::Archive archive;
    nwii::runtime::state_io(archive, cpu);
    return archive.buffer();
}

uint32_t g_patch_calls = 0;
void patch_thunk(CPUContext& cpu, GuestMemory&) {
    // Stands in for the hooked lwz: counted, different value, falls through.
    ++g_patch_calls;
    ++cpu.instruction_count;
    cpu.gpr[7] = 0x77;
    cpu.pc += 4;
}

// nximport scenarios (direct-import flavour): the import's first call
// reschedules (and runs again after it), throws a GuestFault, clears
// cpu.running while returning to lr, or has no handler at all.
enum class Scenario { normal, patched, fault, import_reschedule, import_throw, import_running, import_missing };

// `resume`: start from these save-state bytes of the context (nximport).
Outcome run(const Mode& mode, Scenario scenario, uint64_t quantum,
            uint64_t limit, const std::vector<uint8_t>* resume = nullptr) {
    static ExecutionImage image = [] {
        auto made = nwii::runtime::make_execution_image(make_rpx());
        made.imports[kImport] = {"coreinit", "ChainTestImport"};
        made.imports[kExit] = {"coreinit", "ChainTestExit"};
        made.memory.map(kData, 0x100, {true, true, false});
        made.memory.write32(kData, 0x12345678, 0);
        return made;
    }();
    Executor executor(image);
    executor.set_native_chain(mode.native_chain);
    executor.set_indirect_chain(mode.indirect);
    executor.set_pinned_entry(mode.pinned_entry);
    nwii::runtime::set_block_chain(mode.block_chain);
    if (mode.natives) {
        register_recompiled_blocks_0000(executor);
        register_recompiled_blocks_0001(executor);
        register_recompiled_blocks_0002(executor);
        register_recompiled_blocks_0003(executor);
        register_recompiled_blocks_0004(executor);
    }
    g_patch_calls = 0;
    if (scenario == Scenario::patched) {
        executor.register_patch(kHook, &patch_thunk);
    }
    Outcome outcome;
    if (kDimport) {
        nwii::runtime::set_lean_import_override(mode.lean_import ? 1 : 0);
        nwii::runtime::set_direct_import_override(mode.direct_import);
        nwii::runtime::set_tls_cache_override(mode.tls_cache ? 1 : 0);
    }
    const uint64_t direct_before = nwii::runtime::direct_import_calls();
    if (scenario != Scenario::import_missing)
        executor.register_hle(kImport, [&outcome, scenario](CPUContext& cpu, GuestMemory&) {
            ++outcome.import_calls;
            if (outcome.import_calls == 1) {
                if (scenario == Scenario::import_reschedule) return HleAction::reschedule;
                if (scenario == Scenario::import_throw)
                    throw nwii::runtime::GuestFault("synthetic", 0x10, 4, cpu.pc,
                                                    nwii::runtime::MemoryAccess::read);
                if (scenario == Scenario::import_running) {
                    cpu.gpr[10] += 0x30;
                    cpu.running = false;
                    return HleAction::return_to_lr;
                }
            }
            cpu.gpr[10] += 0x10;
            return HleAction::return_to_lr;
        });
    executor.register_hle(kExit, [](CPUContext&, GuestMemory&) {
        return HleAction::exit;
    });
    CPUContext cpu;
    cpu.pc = kText;
    cpu.gpr[8] = scenario == Scenario::fault ? kUnmapped : kData;
    if (resume != nullptr) {
        nwii::runtime::state::Archive archive(*resume);
        nwii::runtime::state_io(archive, cpu);
    }
    for (int slices = 0; slices < 4000; ++slices) {
        const uint64_t endpoint =
            std::min(cpu.instruction_count + quantum, limit);
        const ExecutionSlice slice = executor.run_slice(cpu, endpoint);
        Boundary boundary;
        boundary.pc = cpu.pc;
        boundary.count = cpu.instruction_count;
        boundary.gpr = cpu.gpr;
        boundary.lr = cpu.lr;
        boundary.cr = cpu.cr;
        boundary.category = static_cast<int>(slice.category);
        if (slice.terminal) {
            boundary.stop = static_cast<int>(slice.terminal->category);
            boundary.stop_pc = slice.terminal->pc;
            boundary.stop_count = slice.terminal->instruction_count;
        }
        outcome.boundaries.push_back(boundary);
        if (kDimport) outcome.states.push_back(context_state(cpu));
        if (slice.category == SliceCategory::terminal ||
            cpu.instruction_count >= limit) {
            break;
        }
    }
    outcome.dispatches = executor.native_dispatch_count();
    outcome.patch_calls = g_patch_calls;
    outcome.direct_calls = nwii::runtime::direct_import_calls() - direct_before;
    nwii::runtime::set_block_chain(false);
    if (kDimport) {
        nwii::runtime::set_lean_import_override(-1);
        nwii::runtime::set_direct_import_override(-1);
        nwii::runtime::set_tls_cache_override(-1);
    }
    return outcome;
}

void test_parity() {
    std::vector<Scenario> scenarios{Scenario::normal, Scenario::patched, Scenario::fault};
    if (kDimport)
        scenarios.insert(scenarios.end(), {Scenario::import_reschedule, Scenario::import_throw,
                                           Scenario::import_running, Scenario::import_missing});
    // nximport: imports run in place per mode over the whole sweep.
    std::vector<uint64_t> direct_total(std::size(kModes));
    for (const Scenario scenario : scenarios) {
        // Quantum sweep: many slices per run, every pre-emption point.
        for (uint64_t quantum = 1; quantum <= 12; ++quantum) {
            const Outcome reference = run(kModes[0], scenario, quantum, 100000);
            test::require(reference.boundaries.back().category ==
                              static_cast<int>(SliceCategory::terminal),
                          "reference run reaches its terminal stop");
            const Outcome* lean_states = nullptr;
            Outcome lean_reference;
            for (size_t m = 0; m < std::size(kModes); ++m) {
                const Mode& mode = kModes[m];
                const Outcome outcome = run(mode, scenario, quantum, 100000);
                direct_total[m] += outcome.direct_calls;
                test::require(outcome.boundaries == reference.boundaries,
                              std::string("slice boundaries match the "
                                          "interpreter: ") + mode.name);
                // nximport: every context field a save state holds is the
                // same with direct imports as with the lean import path alone.
                if (kDimport && mode.lean_import && mode.native_chain == 2 && mode.indirect &&
                    mode.pinned_entry && mode.block_chain) {
                    if (lean_states == nullptr) {
                        lean_reference = outcome;
                        lean_states = &lean_reference;
                    } else {
                        test::require(outcome.states == lean_states->states,
                                      std::string("save-state bytes at every boundary match the lean import "
                                                  "path: ") + mode.name);
                    }
                }
                test::require(outcome.import_calls == reference.import_calls &&
                                  outcome.patch_calls == reference.patch_calls,
                              std::string("same HLE and patch calls: ") +
                                  mode.name);
            }
        }
        // Single slices: every endpoint, one run_slice each.
        for (uint64_t endpoint = 1; endpoint <= 64; ++endpoint) {
            const Outcome reference = run(kModes[0], scenario, endpoint, endpoint);
            for (size_t m = 0; m < std::size(kModes); ++m) {
                const Mode& mode = kModes[m];
                const Outcome outcome = run(mode, scenario, endpoint, endpoint);
                direct_total[m] += outcome.direct_calls;
                test::require(outcome.boundaries.front() ==
                                  reference.boundaries.front(),
                              std::string("endpoint parity: ") + mode.name);
            }
        }
    }
    for (size_t m = 0; m < std::size(kModes); ++m)
        test::require((direct_total[m] > 0) == kModes[m].armed,
                      std::string("imports run in place exactly in the armed modes: ") + kModes[m].name +
                          " (" + std::to_string(direct_total[m]) + ")");
}

#if NWIIU_CHAIN_DIMPORT
// nximport: a save state taken where a direct import ended the slice (its
// handler rescheduled: pc on the import, the chain unwound), loaded into a
// fresh context and executor, runs on to exactly the interpreter's stop.
void test_savestate_mid_import() {
    const uint64_t big = 100000;
    const Outcome reference = run(kModes[0], Scenario::import_reschedule, big, big);
    for (size_t m = 0; m < std::size(kModes); ++m) {
        if (!kModes[m].armed) continue;
        // Both imports of the run reach import_entry armed and end the chain
        // there (reschedule, then exit): two direct misses, none handled.
        Executor::set_exit_causes(true);
        const auto causes_before = Executor::exit_causes();
        const Outcome first = run(kModes[m], Scenario::import_reschedule, big, big);
        const auto causes_after = Executor::exit_causes();
        Executor::set_exit_causes(false);
        test::require(causes_after.direct_misses - causes_before.direct_misses == 2 &&
                          causes_after.direct_imports == causes_before.direct_imports,
                      std::string("the reschedule and the exit come back through the direct path: ") +
                          kModes[m].name);
        test::require(first.direct_calls == 0 && first.boundaries.size() == 2 &&
                          first.boundaries[0].pc == kImport &&
                          first.boundaries[0].category == static_cast<int>(SliceCategory::reschedule),
                      std::string("the first slice ends on the import's reschedule: ") + kModes[m].name);
        // Resume from the state at that boundary; the import runs again and returns.
        const Outcome resumed = run(kModes[m], Scenario::normal, big, big, &first.states[0]);
        test::require(resumed.boundaries.size() == 1 && resumed.boundaries[0] == reference.boundaries[1] &&
                          resumed.import_calls == 1 && resumed.direct_calls == 0,
                      std::string("a save state at the import resumes to the interpreter's stop: ") +
                          kModes[m].name);
        test::require(resumed.states.back() == first.states.back(),
                      std::string("the resumed run ends in the same context state: ") + kModes[m].name);
    }
}
#endif

#if NWIIU_CHAIN_BATCH
struct FaultRun {
    CPUContext cpu;
    bool faulted{};
    uint32_t fault_pc{};
    uint32_t fault_address{};
};

void fault_setup(CPUContext& cpu, int faulting_register, bool read_only) {
    cpu.pc = kFaultText;
    cpu.instruction_count = 1000;  // the handler adds to the entry count
    for (const uint32_t reg : {20u, 21u, 22u, 23u}) {
        cpu.gpr[reg] = kData;
    }
    if (faulting_register != 0) {
        cpu.gpr[faulting_register] = read_only ? kReadOnly : kUnmapped;
    }
}

// Faults at instruction index 1, 3 (loads), 4 (store, unmapped and read-only)
// and 6 (load); none. pc, count, every GPR, lr and the fault pc must equal
// the unbatched block and the interpreter.
void test_fault_every_index() {
    static ExecutionImage image = [] {
        nwiiu::analyzer::RpxImage rpx;
        rpx.entry_point = kFaultText;
        rpx.file_info = nwiiu::analyzer::RpxFileInfo{};
        rpx.file_info->core_stack_size = 0x1000;
        nwiiu::analyzer::Section text;
        text.name = ".text";
        text.type = nwiiu::analyzer::kShtProgbits;
        text.flags = nwiiu::analyzer::kShfAlloc | nwiiu::analyzer::kShfExec;
        text.address = kFaultText;
        for (const uint32_t word : fault_block()) {
            for (int shift = 24; shift >= 0; shift -= 8) {
                text.data.push_back(static_cast<uint8_t>(word >> shift));
            }
        }
        text.stored_size = static_cast<uint32_t>(text.data.size());
        text.decompressed_size = text.stored_size;
        rpx.sections.push_back(std::move(text));
        auto made = nwii::runtime::make_execution_image(rpx);
        made.imports[kFaultExit] = {"coreinit", "ChainTestExit"};
        made.memory.map(kData, 0x100, {true, true, false});
        made.memory.write32(kData, 0x12345678, 0);
        made.memory.map(kReadOnly, 0x1000, {true, false, false});
        return made;
    }();
    struct Case {
        int reg;
        bool read_only;
        uint32_t index;  // faulting instruction, 8 = none
    };
    constexpr std::array<Case, 6> cases{{{0, false, 8},
                                         {20, false, 1},
                                         {21, false, 3},
                                         {22, false, 4},
                                         {22, true, 4},
                                         {23, false, 6}}};
    for (const Case& c : cases) {
        // Interpreter.
        Executor executor(image);
        executor.register_hle(kFaultExit, [](CPUContext&, GuestMemory&) {
            return HleAction::exit;
        });
        CPUContext reference;
        fault_setup(reference, c.reg, c.read_only);
        const ExecutionSlice slice = executor.run_slice(reference, 2000);
        test::require(slice.terminal.has_value(), "interpreter stops");
        const auto native = [&](void (*block)(CPUContext&, GuestMemory&)) {
            FaultRun run;
            fault_setup(run.cpu, c.reg, c.read_only);
            try {
                block(run.cpu, image.memory);
            } catch (const nwii::runtime::GuestFault& fault) {
                run.faulted = true;
                run.fault_pc = fault.pc;
                run.fault_address = fault.address;
            }
            return run;
        };
        const FaultRun plain = native(&batch_fault_plain);
        const FaultRun batched = native(&batch_fault_batched);
#if NWIIU_CHAIN_PINNED
        // Entered without an executor: the no-chain budget (the context count
        // was never stale). Then with a chainable budget, as inside a chain:
        // the count is rebuilt from the pinned counter.
        const FaultRun pinned_plain = native(&batch_fault_pinned);
        const auto chainable = [&] {
            FaultRun run;
            fault_setup(run.cpu, c.reg, c.read_only);
            run.cpu.native_executor = &executor;
            run.cpu.native_instruction_endpoint = run.cpu.instruction_count + 500;
            nwii::runtime::set_block_chain(true);
            try {
                batch_fault_pinned(run.cpu, image.memory);
            } catch (const nwii::runtime::GuestFault& fault) {
                run.faulted = true;
                run.fault_pc = fault.pc;
                run.fault_address = fault.address;
            }
            nwii::runtime::set_block_chain(false);
            return run;
        };
        const FaultRun pinned_chain = chainable();
#endif
        const std::string where =
            " (fault index " + std::to_string(c.index) +
            (c.read_only ? ", read-only)" : ")");
        const uint32_t expected_pc =
            c.index == 8 ? kFaultExit : kFaultText + c.index * 4;
        const uint64_t expected_count = 1000 + std::min(c.index + 1, 8u);
        for (const FaultRun* run : {&plain, &batched,
#if NWIIU_CHAIN_PINNED
                                    &pinned_plain, &pinned_chain,
#endif
                                    }) {
            test::require(run->faulted == (c.index != 8),
                          "faults exactly when expected" + where);
            test::require(run->cpu.pc == expected_pc &&
                              run->cpu.instruction_count == expected_count,
                          "pc and count at the fault" + where);
            test::require(run->cpu.pc == reference.pc &&
                              run->cpu.instruction_count ==
                                  reference.instruction_count &&
                              run->cpu.gpr == reference.gpr &&
                              run->cpu.lr == reference.lr &&
                              run->cpu.cr == reference.cr,
                          "native state equals the interpreter" + where);
            if (run->faulted) {
                test::require(run->fault_pc == expected_pc &&
                                  slice.terminal->pc == expected_pc &&
                                  slice.terminal->instruction_count ==
                                      expected_count,
                              "fault pc equals the interpreter stop" + where);
            }
        }
        test::require(plain.fault_address == batched.fault_address,
                      "same faulting address" + where);
    }
}
#endif

#if NWIIU_CHAIN_PINNED
// stmw / lmw written out per register equal the helper loops: registers,
// memory, pc and count, without a fault and with a fault after 0, 1 and 2
// stores (the store range runs off the mapped bytes) or in the loads.
void test_multiword() {
    static GuestMemory memory;
    static bool mapped = false;
    if (!mapped) {
        memory.map(kData, 0x100, {true, true, false});
        mapped = true;
    }
    struct Case {
        uint32_t store_base;
        uint32_t load_base;
    };
    const std::array<Case, 6> cases{{{kData + 0x40, kData + 0x80},
                                     {kData + 0x100, kData + 0x80},
                                     {kData + 0xFC, kData + 0x80},
                                     {kData + 0xF8, kData + 0x80},
                                     {kData + 0x40, kData + 0xF8},
                                     {kData + 0x40, kUnmapped}}};
    for (const Case& c : cases) {
        const auto run = [&](void (*block)(CPUContext&, GuestMemory&)) {
            for (uint32_t offset = 0; offset < 0x100; offset += 4)
                memory.write32(kData + offset, 0xA0000000u + offset, 0);
            CPUContext cpu;
            cpu.pc = kMultiText;
            cpu.instruction_count = 500;
            for (uint32_t reg = 0; reg < 32; ++reg) cpu.gpr[reg] = 0x1000 + reg;
            cpu.gpr[20] = c.store_base;
            cpu.gpr[21] = c.load_base;
            bool faulted = false;
            uint32_t fault_pc = 0, fault_address = 0;
            try {
                block(cpu, memory);
            } catch (const nwii::runtime::GuestFault& fault) {
                faulted = true;
                fault_pc = fault.pc;
                fault_address = fault.address;
            }
            std::array<uint32_t, 0x40> bytes{};
            for (uint32_t i = 0; i < bytes.size(); ++i)
                bytes[i] = memory.read32(kData + i * 4, 0);
            return std::tuple{cpu.gpr, cpu.pc, cpu.lr, cpu.instruction_count,
                              faulted, fault_pc, fault_address, bytes};
        };
        const auto plain = run(&multiword_plain);
        const auto pinned = run(&multiword_pinned);
        test::require(plain == pinned,
                      "stmw / lmw written out equal the helpers (store base " +
                          std::to_string(c.store_base - kData) + ")");
        test::require(std::get<4>(plain) ==
                          (c.store_base != kData + 0x40 ||
                           c.load_base != kData + 0x80),
                      "the multiword cases fault where intended");
    }
}
#endif

void test_dispatch_accounting() {
    // The census counts executor dispatches. The lean loop counts every
    // dispatch the full loop would have made; chained edges are not
    // dispatches (like in-shard edges today).
    const uint64_t big = 100000;
    const Outcome plain = run(kModes[1], Scenario::normal, big, big);
    const Outcome lean = run(kModes[2], Scenario::normal, big, big);
    const Outcome direct = run(kModes[3], Scenario::normal, big, big);
    const Outcome chained = run(kModes[6], Scenario::normal, big, big);
    test::require(lean.dispatches == plain.dispatches,
                  "lean loop counts the same dispatches as the full loop");
    test::require(direct.dispatches > plain.dispatches,
                  "direct entry dispatches each unchained block");
    test::require(chained.dispatches < direct.dispatches,
                  "chained tails replace dispatches");
    // nxguest: B7's blr return re-enters B1 in the block itself.
    const Outcome indirect = run(kModes[8], Scenario::normal, big, big);
#if NWIIU_CHAIN_PINNED
    // Pinned bodies chain indirectly only through a table of pinned bodies
    // (NWIIU_PINNED_ENTRY=1): without it the tail falls back to a return.
    test::require(indirect.dispatches == chained.dispatches,
                  "pinned indirect tails need pinned table entries");
    if (kFast) {
        const Outcome pin_chained = run(kModes[11], Scenario::normal, big, big);
        const Outcome pin_indirect = run(kModes[14], Scenario::normal, big, big);
        test::require(pin_indirect.dispatches < pin_chained.dispatches,
                      "pinned indirect tails replace the return dispatches");
    }
#else
    test::require(kFast ? indirect.dispatches < chained.dispatches
                        : indirect.dispatches == chained.dispatches,
                  "indirect tails replace the return dispatches (only with "
                  "--indirect-chain code)");
#endif
    // NWIIU_EXIT_CAUSES: the unchained returns are counted as `ret`.
    Executor::set_exit_causes(true);
    const auto before = Executor::exit_causes();
    // Pinned builds: the indirect tails need the pinned table (modes 11/14).
    run(kModes[kPinned ? 11 : 6], Scenario::normal, big, big);
    const auto mid = Executor::exit_causes();
    run(kModes[kPinned ? 14 : 8], Scenario::normal, big, big);
    const auto after = Executor::exit_causes();
    Executor::set_exit_causes(false);
    test::require(mid.ret > before.ret, "blr re-dispatches are counted as ret");
    test::require(kFast ? after.ret == mid.ret : after.ret > mid.ret,
                  "with indirect tails no ret re-dispatch is left");
    test::require(mid.end_budget + mid.end_other > before.end_budget + before.end_other,
                  "loop exits are counted");
}

#if NWIIU_CHAIN_FAST
// indirect_target on a hand-built table: every refusal and the hit.
extern "C" void indirect_unit_block(CPUContext&, GuestMemory&) {}
extern "C" void indirect_unit_thunk(CPUContext&, GuestMemory&) {}
void test_indirect_target_unit() {
    using nwii::runtime::ChainSlot;
    std::vector<ChainSlot> page(0x4000);
    page[0x10 >> 2] = {4, &indirect_unit_thunk, &indirect_unit_block};
    page[0x20 >> 2] = {1, &indirect_unit_thunk, nullptr};  // hook patch
    std::vector<const ChainSlot*> directory(0x10000, nullptr);
    directory[0x0200] = page.data();
    CPUContext cpu;
    cpu.instruction_count = 100;
    cpu.chain_endpoint = 104;
    cpu.pc = 0x02000010;
    test::require(nwii::runtime::indirect_target(cpu) == nullptr, "no table: no tail");
    cpu.chain_pages = directory.data();
    test::require(nwii::runtime::indirect_target(cpu) == &indirect_unit_block, "fitting block");
    cpu.chain_endpoint = 103;
    test::require(nwii::runtime::indirect_target(cpu) == nullptr, "block past the bound");
    cpu.chain_endpoint = 0;
    test::require(nwii::runtime::indirect_target(cpu) == nullptr, "bound 0 (gate off / patches)");
    cpu.chain_endpoint = 1000;
    cpu.pc = 0x02000020;
    test::require(nwii::runtime::indirect_target(cpu) == nullptr, "hook slot (no block)");
    cpu.pc = 0x02000014;
    test::require(nwii::runtime::indirect_target(cpu) == nullptr, "empty slot (interpreter/import)");
    cpu.pc = 0x02000012;
    test::require(nwii::runtime::indirect_target(cpu) == nullptr, "unaligned pc");
    cpu.pc = 0x03000010;
    test::require(nwii::runtime::indirect_target(cpu) == nullptr, "page without natives");
}
#endif

#if NWIIU_CHAIN_LEANCHAIN
}  // namespace
#include "runtime/pinned_args.h"
namespace {
// nxleafblk --lean-chain: pin::indirect_lean / chain_lean against pin::indirect_target / chain_ok on a hand-built
// table, every budget around the fit, with and without the patch bracket, inside and outside it.
NWII_PIN_CC void lean_unit_block(NWII_PIN_TYPES) {}
void test_lean_chain_unit() {
    using nwii::runtime::ChainSlot;
    namespace pin = nwii::runtime::pin;
    std::vector<ChainSlot> page(0x4000), empty(0x4000);
    page[0x10 >> 2] = {4, &indirect_unit_thunk, reinterpret_cast<nwii::runtime::ChainThunk>(&lean_unit_block)};
    page[0x20 >> 2] = {1, &indirect_unit_thunk, nullptr};  // hook patch
    std::vector<const ChainSlot*> directory(0x10000, empty.data());
    directory[0x0200] = page.data();
    CPUContext cpu;
    const auto saved_gate = nwii::runtime::g_chain_gate;
    const bool saved_pinned = pin::g_table_pinned;
    pin::g_table_pinned = true;
    size_t checks = 0;
    for (const uint32_t pc : {0x02000010u, 0x02000014u, 0x02000020u, 0x02000012u, 0x03000010u}) {
        for (int bracket = 0; bracket < 3; ++bracket) {
            // 0: no patches; 1: bracket elsewhere; 2: bracket over the block at 0x02000010
            nwii::runtime::g_chain_gate.lo = bracket == 0 ? 0xFFFFFFFFu : bracket == 1 ? 0x02800000u : 0x02000018u;
            nwii::runtime::g_chain_gate.hi = bracket == 0 ? 0u : bracket == 1 ? 0x02800010u : 0x0200001Cu;
            for (int64_t left = 0; left < 12; ++left) {
                const int64_t budget = left * 2 | (bracket != 0 ? 1 : 0);
                cpu.pc = pc;
                cpu.chain_pages = directory.data();
                cpu.chain_pinned = nullptr;
                test::require(pin::indirect_lean(cpu, budget) == nullptr, "lean: no pinned table, no tail");
                cpu.chain_pinned = directory.data();
                const auto lean = pin::indirect_lean(cpu, budget);
                const auto old = pin::indirect_target(cpu, budget & ~int64_t{1});
                // Outside the bracket (or none) the lean exit takes exactly the tails the old one took without
                // the patch bit; inside it, none.
                const bool inside = bracket == 2 && pc == 0x02000010u;
                test::require(lean == (inside ? nullptr : old), "lean indirect == indirect_target outside the bracket");
                if (pc == 0x02000010u && !inside && left >= 4)
                    test::require(lean == &lean_unit_block, "lean indirect: the fitting block");
                for (const uint32_t n : {1u, 4u, 6u}) {
                    const bool chain_old = pin::chain_ok(budget, pc, n);
                    const bool chain_new = pin::chain_lean(budget, pc, n);
                    const bool overlaps = bracket != 0 &&
                                          !(uint64_t{pc} + uint64_t{n} * 4 <= nwii::runtime::g_chain_gate.lo ||
                                            pc > nwii::runtime::g_chain_gate.hi);
                    // chain_lean refuses only where the old edge would have searched the patch list.
                    test::require(chain_new == (overlaps ? false : chain_old), "chain_lean == chain_ok outside the bracket");
                    ++checks;
                }
            }
        }
    }
    nwii::runtime::g_chain_gate = saved_gate;
    pin::g_table_pinned = saved_pinned;
    std::printf("lean chain unit: %zu edge checks\n", checks);
}
#endif

void test_counted_copy_generation() {
    const std::array<uint32_t, 3> words{0x8d5e0001, 0x9d430001, 0x4200fff8};
    nwiiu::recomp::NativeBlockOptions opt;
    opt.chain = true;
    opt.batch_accounting = kBatch;
    opt.lean_guard = kLean;
    opt.fast_guard = kFast;
    opt.chain_targets.emplace(kText, nwiiu::recomp::ChainTarget{3, "copy_loop"});
    const auto emit = [&] {
        return nwiiu::recomp::generate_native_block("copy_loop", kText, words, {}, opt);
    };
    ::unsetenv("NWIIU_COPY_LOOPS");
    test::require(emit().find("counted_copy") == std::string::npos, "opt-in generation");
    ::setenv("NWIIU_COPY_LOOPS", "1", 1);
    const auto code = emit();
    const auto guard = code.find(kFast ? "chain_fast(" : kLean ? "chain_ok_lean(" : "chain_ok(");
    const auto copy = code.find("counted_copy(cpu, memory, 10, 30, 3)");
    test::require(guard != std::string::npos && copy != std::string::npos &&
                  guard < copy && code.find("return copy_loop(", copy) != std::string::npos,
                  "copy shortcut must follow the self-edge guard and preserve scalar fallback");
    opt.chain = false;
    test::require(emit().find("counted_copy") == std::string::npos, "unchained block");
    opt.chain = true;
    opt.chain_targets.clear();
    test::require(emit().find("counted_copy") == std::string::npos, "missing loop target");
}

void test_tail_needs_executor_and_flag() {
    static ExecutionImage image = nwii::runtime::make_execution_image(make_rpx());
    // Two touched pages: the inline path needs the span bit (page and next
    // page fast); --bail-miss would leave the block at the first access otherwise.
    image.memory.map(kData, 0x2000, {true, true, false});
    image.memory.write32(kData + 0x1000, 0, 0);  // pages become fast once touched
    image.memory.write32(kData, 0, 0);
    Executor executor(image);
#if defined(__clang__)
    test::require(NWII_CAN_CHAIN == 1, "clang builds compile the tails in");
#endif
    const auto fresh = [](const Executor* driver) {
        CPUContext cpu;
        cpu.pc = kHook;
        cpu.gpr[8] = kData;
        cpu.native_instruction_endpoint = 100;
        cpu.native_executor = driver;
        nwii::runtime::publish_chain_bound(cpu);  // as the executor does
        return cpu;
    };
    // Flag on, executor present: B5 chains into B9, which calls EXIT.
    nwii::runtime::set_block_chain(true);
    CPUContext on = fresh(&executor);
    recomp_02000024(on, image.memory);
    test::require(on.pc == kExit && on.instruction_count == 4 &&
                      on.gpr[9] != 0,
                  "B5 chains into B9 with the flag and an executor");
    // Budget: room for B5 only.
    CPUContext tight = fresh(&executor);
    tight.native_instruction_endpoint = 3;
    nwii::runtime::publish_chain_bound(tight);
    recomp_02000024(tight, image.memory);
    test::require(tight.pc == kText + 0x40 && tight.instruction_count == 2,
                  "a successor that does not fit is not entered");
    // A runtime patch covering the successor keeps it with the dispatcher.
    const std::array<uint32_t, 1> patched{kText + 0x44};
    nwii::runtime::set_patched_addresses(patched.data(), 1);
    CPUContext guarded = fresh(&executor);
    recomp_02000024(guarded, image.memory);
    test::require(guarded.pc == kText + 0x40 && guarded.instruction_count == 2,
                  "a patched successor is not entered");
    nwii::runtime::set_patched_addresses(nullptr, 0);
    // Flag off: plain return.
    nwii::runtime::set_block_chain(false);
    CPUContext off = fresh(&executor);
    recomp_02000024(off, image.memory);
    test::require(off.pc == kText + 0x40 && off.instruction_count == 2,
                  "no tail without the flag");
    // External host (no executor): no tail, and the relocated-word check in
    // B9's case still refuses a changed word.
    nwii::runtime::set_block_chain(true);
    CPUContext host = fresh(nullptr);
    dispatch_recompiled_blocks_0002(host, image.memory);
    test::require(host.pc == kText + 0x40 && host.instruction_count == 2,
                  "no tail without an executor");
    const uint32_t original = image.memory.fetch32(kText + 0x40);
    image.memory.patch32(kText + 0x40, original ^ 0x1u);
    dispatch_recompiled_blocks_0004(host, image.memory);
    test::require(host.pc == kText + 0x40 && host.instruction_count == 2,
                  "changed relocated word sends the external host back");
    image.memory.patch32(kText + 0x40, original);
    dispatch_recompiled_blocks_0004(host, image.memory);
    test::require(host.pc == kExit && host.instruction_count == 4,
                  "unchanged word runs the block");
    nwii::runtime::set_block_chain(false);
}
} // namespace

int main() {
    // Fast flavour = the Switch rig: arena memory with the inline page table
    // (--bail-miss tests it; legacy memory would send every access to the
    // interpreter). Every image below is made after this.
    if (kFast) ::setenv("NWIIU_GMEM_FAST", "1", 1);
    ::unsetenv("NWIIU_CHAIN_LEAVES");
    test_generator_output();
#if NWIIU_CHAIN_PINNED
    // NWIIU_CHAIN_LEAVES is refused with --pinned-args (a leaf call would need
    // the pinned values back from the callee).
    test_parity();
    test_fault_every_index();
    test_multiword();
    test_dispatch_accounting();
    test_tail_needs_executor_and_flag();
#if NWIIU_CHAIN_LEANCHAIN
    test_lean_chain_unit();
#endif
#if NWIIU_CHAIN_DIMPORT
    test_savestate_mid_import();
#endif
    std::puts("chain_pinned_test ok");
    return 0;
#endif
    ::setenv("NWIIU_CHAIN_LEAVES", "1", 1);
    const auto with_leaf = generate_shards(true, kBatch, kLean, kFast);
    const auto no_chain = generate_shards(false, kBatch, kLean, kFast);
    ::unsetenv("NWIIU_CHAIN_LEAVES");
    test::require(with_leaf.find("return recomp_02000008(cpu, memory)") != std::string::npos,
                  "linked leaf resumes at caller fallthrough");
    test::require(with_leaf.find("return recomp_02000018(cpu, memory)") == std::string::npos,
                  "import edges cannot resume through a leaf");
    test::require(no_chain.find("return recomp_02000008(cpu, memory)") == std::string::npos,
                  "leaf option cannot enable disabled chains");
#if NWIIU_CHAIN_FAST
    test_indirect_target_unit();
#endif
    test_parity();
#if NWIIU_CHAIN_BATCH
    test_fault_every_index();
#endif
    test_dispatch_accounting();
    test_counted_copy_generation();
    test_tail_needs_executor_and_flag();
    std::puts(kFast ? "chain_fast_test ok" : kLean ? "chain_lean_test ok"
                  : kBatch ? "chain_batch_test ok" : "chain_test ok");
    return 0;
}

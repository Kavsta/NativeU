// nxfault (2026-12-23, fable-nxcg T7): --fault-access runs pinned-form guest
// loads / stores unchecked (runtime/fault_access.h); an access to memory with
// no backing raises a host fault that resumes at the slow path. This test takes
// every memory form (and the probe load after it) and compares, for random and
// edge-value inputs,
//   - the interpreter (Executor, no natives),
//   - the pinned block (checked view, the nxpin5 form), and
//   - the pinned block with --fault-access,
// in four scenarios: no fault; the form's base unmapped (fault -> GuestFault);
// the probe's base unmapped (fault after the form); the form's base on a
// mapped page nobody wrote, in a granule nobody committed (fault -> slow path
// backs it -> the value; run again: direct, no abort). pc, instruction count,
// GPRs, FPRs (bit patterns), CR, XER, LR, CTR, GQRs, guest memory and the
// fault pc / address must be equal; the fault flavour must really have taken
// the abort path where expected (hit counter).
//
// The arena plays Horizon (memory_commit.h hooks): the guest part starts
// PROT_NONE and the commit hook opens 64 KiB granules, so on this Mac the
// unchecked accesses fault exactly where the Switch window would.
// Regenerate the fixture: NWIIU_REGEN_FIXTURE=1 ./fault_access_test, rebuild
// (and NWIIU_REGEN_FIXTURE=1 ./fault_access_combo_test for the combo fixture).
#ifndef NWIIU_FAULT_COMBO
#define NWIIU_FAULT_COMBO 0
#endif
// nxmainrt (fault_access_mwpairs_test): the same cases with --multiword-pairs (pinned lmw / stmw two registers per
// access, runtime/pinned_args.h pin::store2 / load2) in all three flavours, plus pairs that cross into the
// unmapped page after kData (8-byte access faults; the per-register result must stand: first word written /
// loaded, fault at the second word's address) and an odd tail at the page end.
#ifndef NWIIU_FAULT_MWPAIRS
#define NWIIU_FAULT_MWPAIRS 0
#endif
#include "nwiiu/analyzer/rpx.h"
#include "nwiiu/recomp/native_generator.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "runtime/fault_table.h"
#include "runtime/memory_commit.h"
#include "test_support.h"

#include <sys/mman.h>

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GuestMemory;
using Block = void (*)(CPUContext&, GuestMemory&);

// Defined by tests/generated/fault_access_fixture.cpp: {pinned, fault, leaf} per case.
extern const Block fault_table[][3];
extern const unsigned fault_table_size;

namespace {
constexpr uint32_t kText = 0x02400000;
constexpr uint32_t kStride = 0x40;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kDataSize = 0x1000;
constexpr uint32_t kUnmapped = 0x0F000000;
constexpr uint32_t kFresh = 0x20000000;          // mapped read/write, never written by the loader
constexpr uint32_t kFreshSize = 0x10000000;      // 256 MiB = 4096 granules
constexpr uint32_t kBase = kData + 0x400;
constexpr uint32_t kIndex = 0x40;
constexpr uint32_t kProbe = kData + 0x800;
constexpr uint64_t kGranule = 0x10000;

uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return (op << 26) | (rt << 21) | (ra << 16) | (static_cast<uint32_t>(d) & 0xFFFF);
}
uint32_t x_form(uint32_t rt, uint32_t ra, uint32_t rb, uint32_t xo, bool rc = false) {
    return (31u << 26) | (rt << 21) | (ra << 16) | (rb << 11) | (xo << 1) | (rc ? 1 : 0);
}
uint32_t branch(uint32_t from, uint32_t to, bool link) {
    return (18u << 26) | ((to - from) & 0x03FFFFFCu) | (link ? 1u : 0u);
}

struct Case {
    const char* name;
    uint32_t word;
    bool direct;  // the form itself is an unchecked access in the fault flavour (else: helper / fallback block)
};

std::vector<Case> cases() {
    std::vector<Case> c;
    const auto mem = [&](const char* n, uint32_t w) { c.push_back({n, w, true}); };
    const auto helper = [&](const char* n, uint32_t w) { c.push_back({n, w, false}); };
    mem("lwz", d_form(32, 3, 20, 8));
    mem("lwzu", d_form(33, 3, 20, 8));
    mem("lbz", d_form(34, 3, 20, 3));
    mem("lbzu", d_form(35, 3, 20, 5));
    mem("stw", d_form(36, 3, 20, 8));
    mem("stwu", d_form(37, 3, 20, -8));
    mem("stb", d_form(38, 3, 20, 7));
    mem("stbu", d_form(39, 3, 20, 9));
    mem("lhz", d_form(40, 3, 20, 2));
    mem("lhzu", d_form(41, 3, 20, 6));
    mem("lha", d_form(42, 3, 20, 10));
    mem("lhau", d_form(43, 3, 20, 14));
    mem("sth", d_form(44, 3, 20, 18));
    mem("sthu", d_form(45, 3, 20, 22));
    mem("lmw", d_form(46, 28, 20, 16));
    mem("stmw", d_form(47, 27, 20, 32));
    mem("lfs", d_form(48, 1, 20, 4));
    mem("lfsu", d_form(49, 1, 20, 8));
    mem("lfd", d_form(50, 1, 20, 16));
    mem("lfdu", d_form(51, 1, 20, 24));
    mem("stfs", d_form(52, 2, 20, 4));
    mem("stfsu", d_form(53, 2, 20, 12));
    mem("stfd", d_form(54, 2, 20, 16));
    mem("stfdu", d_form(55, 2, 20, 32));
    mem("lwz(unaligned)", d_form(32, 3, 20, 3));
    mem("stw(page end)", d_form(36, 3, 20, 0x0BFC));  // the last word of kData's page
    mem("lwzx", x_form(3, 20, 21, 23));
    mem("lwzux", x_form(3, 20, 21, 55));
    mem("lwbrx", x_form(3, 20, 21, 534));
    mem("lbzx", x_form(3, 20, 21, 87));
    mem("lhzx", x_form(3, 20, 21, 279));
    mem("lhax", x_form(3, 20, 21, 343));
    mem("stwx", x_form(3, 20, 21, 151));
    mem("stwux", x_form(3, 20, 21, 183));
    mem("stwbrx", x_form(3, 20, 21, 662));
    mem("stbx", x_form(3, 20, 21, 215));
    mem("sthx", x_form(3, 20, 21, 407));
    mem("stfiwx", x_form(2, 20, 21, 983));
    mem("stfsx", x_form(2, 20, 21, 663));
    mem("lfsx", x_form(1, 20, 21, 535));
    mem("lfdx", x_form(1, 20, 21, 599));
    mem("stfdx", x_form(2, 20, 21, 727));
    helper("dcbz", x_form(0, 20, 21, 1014));
    helper("lwarx", x_form(3, 20, 21, 20));
    helper("stwcx.", x_form(3, 20, 21, 150, true));
    helper("lswi", x_form(5, 20, 7, 597));   // fallback block (not pin-safe)
    helper("psq_l", (56u << 26) | (1u << 21) | (20u << 16) | 8u);  // fallback block
    mem("lhbrx", x_form(3, 20, 21, 790));   // pushmo 12-31: written-out byte-reversed halfword forms
    mem("sthbrx", x_form(3, 20, 21, 918));
    if (NWIIU_FAULT_MWPAIRS) {
        // base - 0x404 = 4 bytes before a granule start: kData - 4 (unmapped, uncommitted granule: the pair's
        // first word faults) and, in the fresh scenario, the last word of the previous (committed) fresh granule
        // with the second word in the new, uncommitted one (the 8-byte access aborts; the slow path writes /
        // reads word 1 directly and backs the granule for word 2). An unmapped page inside a committed granule
        // does not abort for any store (Cemu permission model), so the cases sit on granule boundaries.
        mem("stmw(pair across granule start)", d_form(47, 30, 20, -0x404));
        mem("lmw(pair across granule start)", d_form(46, 30, 20, -0x404));
        mem("stmw(pairs + tail across granule start)", d_form(47, 27, 20, -0x40C));
        mem("lmw(pairs + tail across granule start)", d_form(46, 27, 20, -0x40C));
        mem("lmw(pairs, 6 words)", d_form(46, 26, 20, 0x40));
        mem("stmw(pairs, 7 words)", d_form(47, 25, 20, 0x40));
    }
    return c;
}

std::vector<uint32_t> block(const Case& c, size_t index) {
    const uint32_t start = kText + static_cast<uint32_t>(index) * kStride;
    return {c.word, d_form(32, 26, 25, 0), branch(start + 8, start + 0x20, true)};
}
uint32_t block_start(size_t index) { return kText + static_cast<uint32_t>(index) * kStride; }

nwiiu::recomp::NativeBlockOptions pinned_options(bool fault, bool leaf = false) {
    nwiiu::recomp::NativeBlockOptions o;
    o.batch_accounting = o.lean_pc = true;
    o.chain = o.lean_guard = o.fast_guard = o.pinned_args = true;
    o.fault_access = fault;
    o.leaf_blocks = leaf;  // nxleafblk: the third flavour
    // best7p combo build (fault_access_combo_test): the same cases with --lean-pc2 and --psq-gqr0 on in both
    // the reference and the fault blocks (the options the best7p NRO ships together).
    o.lean_pc2 = o.psq_gqr0 = NWIIU_FAULT_COMBO != 0;
    o.multiword_pairs = NWIIU_FAULT_MWPAIRS != 0;
    return o;
}

std::string generate_fixture() {
    const auto all = cases();
    std::string text;
    std::string table = "\nusing FaultBlock = void (*)(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&);\n"
                        "extern const FaultBlock fault_table[][3] = {\n";
    for (size_t i = 0; i < all.size(); ++i) {
        const auto words = block(all[i], i);
        const std::string n = std::to_string(i);
        text += "// case " + n + ": " + all[i].name + "\n";
        text += nwiiu::recomp::generate_native_block("fa_pin_" + n, block_start(i), words, {}, pinned_options(false));
        text += nwiiu::recomp::generate_native_block("fa_fault_" + n, block_start(i), words, {}, pinned_options(true));
        text += nwiiu::recomp::generate_native_block("fa_leaf_" + n, block_start(i), words, {}, pinned_options(true, true));
        table += "    {&fa_pin_" + n + ", &fa_fault_" + n + ", &fa_leaf_" + n + "},\n";
    }
    table += "};\nextern const unsigned fault_table_size = " + std::to_string(all.size()) + ";\n";
    return text + table;
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    test::require(static_cast<bool>(input), "file opens: " + path.string());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::string function_text(const std::string& fixture, const std::string& name) {
    const auto at = fixture.find(" " + name + "(NWII_PIN_PARAMS)");
    test::require(at != std::string::npos, "function in fixture: " + name);
    return fixture.substr(at, fixture.find("\n}\n", at) - at);
}

void test_generator() {
    const std::string generated = generate_fixture();
    if (std::getenv("NWIIU_REGEN_FIXTURE") != nullptr) {
        std::ofstream(NWIIU_FAULT_FIXTURE_PATH, std::ios::binary) << generated;
        std::fprintf(stderr, "fixture written: rebuild and rerun\n");
        std::exit(0);
    }
    test::require(read_file(NWIIU_FAULT_FIXTURE_PATH) == generated,
                  "fault-access fixture matches the generator output (NWIIU_REGEN_FIXTURE=1 to refresh)");
    const auto all = cases();
    for (size_t i = 0; i < all.size(); ++i) {
        const std::string plain = function_text(generated, "fa_pin_" + std::to_string(i) + "_p");
        const std::string fault = function_text(generated, "fa_fault_" + std::to_string(i) + "_p");
        const std::string leaf = function_text(generated, "fa_leaf_" + std::to_string(i) + "_p");
        test::require(plain.find("pin::fault::") == std::string::npos, "checked flavour names no fault view");
        const bool fallback = plain.find("pin::spill(") != std::string::npos;
        test::require(fallback == (std::string(all[i].name) == "lswi" || (!NWIIU_FAULT_COMBO && std::string(all[i].name) == "psq_l")),
                      std::string("pinned form exactly where pin-safe: ") + all[i].name);
        if (fallback) {
            test::require(fault == plain.substr(0, plain.size()) || fault.find("pin::fault::") == std::string::npos,
                          "fallback blocks stay checked");
        } else {
            test::require(fault.find("nwii::runtime::pin::fault::GuestMemoryView memory{") != std::string::npos,
                          std::string("fault flavour runs over the fault view: ") + all[i].name);
            test::require(fault.find("nwii::runtime::pin::ppc::") == std::string::npos,
                          std::string("fault flavour has no checked helper left: ") + all[i].name);
            // nxleafblk: the leaf flavour = the fault text over the leaf view (+ the block start).
            test::require(leaf.find("nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, " +
                                    std::string("0x") + [&] { char b[16]; std::snprintf(b, sizeof b, "%08X", block_start(i)); return std::string(b); }() +
                                    "};") != std::string::npos,
                          std::string("leaf flavour runs over the leaf view: ") + all[i].name);
            test::require(leaf.find("pin::fault::") == std::string::npos && leaf.find("nwii::runtime::pin::ppc::") == std::string::npos,
                          std::string("leaf flavour names no fault / checked helper: ") + all[i].name);
        }
        if (fallback)
            test::require(leaf.find("pin::leaf::") == std::string::npos, "fallback blocks stay checked (leaf)");
    }
    // Option off: byte-identical to the pinned generator; on without --pinned-args: refused.
    auto off = pinned_options(false);
    const auto words = block(all[0], 0);
    std::string reference = nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, off);
    test::require(reference.find("fault_access.h") == std::string::npos &&
                      reference.find("pin::fault::") == std::string::npos,
                  "option off: no fault view, no fault header");
    test::require(nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, pinned_options(true))
                          .find("#include \"runtime/fault_access.h\"") != std::string::npos,
                  "option on: the fault header is included");
    auto bad = pinned_options(true);
    bad.pinned_args = false;
    bool refused = false;
    try {
        (void)nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, bad);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    test::require(refused, "--fault-access without --pinned-args is refused");
    // nxmainrt --multiword-pairs: stmw / lmw texts go through pin::store2 / load2 only with the option; the option
    // never touches a block without lmw / stmw; refused without --pinned-args.
    {
        const std::vector<uint32_t> mw{d_form(47, 27, 20, 32), d_form(32, 26, 25, 0),
                                       branch(block_start(0) + 8, block_start(0) + 0x20, true)};
        auto po = pinned_options(true), pf = pinned_options(true);
        po.multiword_pairs = true;
        pf.multiword_pairs = false;
        const auto on = nwiiu::recomp::generate_native_block("x", block_start(0), mw, {}, po);
        const auto offp = nwiiu::recomp::generate_native_block("x", block_start(0), mw, {}, pf);
        test::require(on.find("nwii::runtime::pin::store2(memory, nwii_ea + 0u") != std::string::npos &&
                          on.find("nwii::runtime::pin::store2(memory, nwii_ea + 8u") != std::string::npos &&
                          on.find("memory.write32(nwii_ea + 16u") != std::string::npos,
                      "pairs on: r27/r28, r29/r30 as pairs, r31 as the odd tail");
        test::require(offp.find("pin::store2") == std::string::npos && offp.find("memory.write32(nwii_ea + 4u") != std::string::npos,
                      "pairs off: per-register text");
        test::require(nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, po) ==
                          nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, pf),
                      "pairs: a block without lmw / stmw is unchanged");
        auto pbad = po;
        pbad.pinned_args = pbad.fault_access = false;
        test::require(nwiiu::recomp::generate_native_block("x", block_start(0), mw, {}, pbad).find("pin::store2") ==
                          std::string::npos,
                      "pairs without the pinned form: the plain helper text");
    }
    // nxleafblk: leaf off = the fault text; leaf without fault refused; lmw with rA in the loaded range and blocks
    // with relocated branches keep the fault form.
    test::require(nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, pinned_options(true, false)) ==
                          nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, pinned_options(true)),
                  "leaf off: fault output unchanged");
    test::require(nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, pinned_options(true, true))
                          .find("#include \"runtime/leaf_access.h\"") != std::string::npos,
                  "leaf on: the leaf header is included");
    auto leaf_bad = pinned_options(false, true);
    refused = false;
    try {
        (void)nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, leaf_bad);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    test::require(refused, "--leaf-blocks without --fault-access is refused");
    const std::vector<uint32_t> lmw_in_range{d_form(46, 28, 29, 16), d_form(32, 26, 25, 0),
                                             branch(block_start(0) + 8, block_start(0) + 0x20, true)};
    const std::vector<uint32_t> lmw_below{d_form(46, 28, 20, 16), d_form(32, 26, 25, 0),
                                          branch(block_start(0) + 8, block_start(0) + 0x20, true)};
    const auto in_range = nwiiu::recomp::generate_native_block("x", block_start(0), lmw_in_range, {}, pinned_options(true, true));
    const auto below = nwiiu::recomp::generate_native_block("x", block_start(0), lmw_below, {}, pinned_options(true, true));
    test::require(in_range.find("pin::leaf::") == std::string::npos && in_range.find("pin::fault::GuestMemoryView") != std::string::npos,
                  "lmw with rA in the loaded range keeps the fault form");
    test::require(below.find("pin::leaf::GuestMemoryView") != std::string::npos, "lmw with rA below rT takes the leaf form");
    const auto relocated = nwiiu::recomp::generate_native_block("x", block_start(0), words,
                                                                {{block_start(0) + 8, block_start(0) + 0x20}},
                                                                pinned_options(true, true));
    test::require(relocated.find("pin::leaf::") == std::string::npos, "relocated branches keep the fault form");
}

// ---------------------------------------------------------------- Horizon-like arena
uint8_t* g_arena = nullptr;
std::set<uint64_t> g_committed;
void on_created(void* base, uint64_t bytes) {
    g_arena = static_cast<uint8_t*>(base);
    g_committed.clear();
    test::require(::mprotect(g_arena + nwii::runtime::kArenaAttrBytes, bytes - nwii::runtime::kArenaAttrBytes,
                             PROT_NONE) == 0,
                  "protect the guest part");
}
bool on_commit(void* address, uint64_t bytes) {
    const auto off = static_cast<uint64_t>(static_cast<uint8_t*>(address) - g_arena);
    for (uint64_t g = off / kGranule; g <= (off + bytes - 1) / kGranule; ++g)
        if (g_committed.insert(g).second)
            test::require(::mprotect(g_arena + g * kGranule, kGranule, PROT_READ | PROT_WRITE) == 0, "commit");
    return true;
}

// ---------------------------------------------------------------- execution
struct State {
    CPUContext cpu;
    std::array<uint8_t, kDataSize> data{};
    std::array<uint8_t, 0x80> fresh{};
    bool faulted{};
    uint32_t fault_pc{};
    uint32_t fault_address{};
    bool operator==(const State& o) const {
        return cpu.pc == o.cpu.pc && cpu.instruction_count == o.cpu.instruction_count && cpu.gpr == o.cpu.gpr &&
               cpu.fpr == o.cpu.fpr && cpu.cr == o.cpu.cr && cpu.xer == o.cpu.xer && cpu.lr == o.cpu.lr &&
               cpu.ctr == o.cpu.ctr && cpu.gqr == o.cpu.gqr && data == o.data && fresh == o.fresh &&
               faulted == o.faulted && (!faulted || (fault_pc == o.fault_pc && fault_address == o.fault_address));
    }
};

uint64_t g_seed = 0x9E3779B97F4A7C15ull;
uint64_t next_random() {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return g_seed;
}
constexpr std::array<uint32_t, 8> kEdge32{0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFF8000, 0x00010000, 0x7F800001};
constexpr std::array<uint64_t, 6> kEdge64{0, 0x8000000000000000ull, 0x7FF8000000012345ull, 0x7FF0000000000777ull,
                                          0x0000000000000001ull, 0x3FB999999999999Aull};

struct Inputs {
    std::array<uint32_t, 32> gpr{};
    std::array<std::array<uint64_t, 2>, 32> fpr{};
    std::array<uint8_t, 8> cr{};
    uint32_t xer{}, lr{}, ctr{};
    std::array<uint32_t, 8> gqr{};
    std::array<uint8_t, kDataSize> data{};
};

Inputs make_inputs(int variant, size_t index) {
    Inputs in;
    for (auto& g : in.gpr) {
        g = (variant & 1) ? kEdge32[next_random() % kEdge32.size()] : static_cast<uint32_t>(next_random());
        // A random value inside the fresh range would be rewritten as a fresh-relative offset by save() for one
        // flavour's granule and not another's (nxleafblk: seen once the third flavour shifted the granule order).
        if (g >= kFresh && g < kFresh + kFreshSize) g ^= 0x40000000u;
    }
    for (auto& f : in.fpr)
        for (auto& lane : f)
            lane = (variant & 2) ? kEdge64[next_random() % kEdge64.size()]
                                 : std::bit_cast<uint64_t>(static_cast<double>(static_cast<int32_t>(next_random())));
    for (auto& field : in.cr) field = static_cast<uint8_t>(next_random() & 0xF);
    in.xer = static_cast<uint32_t>(next_random()) & 0xE0000000u;
    in.lr = block_start(index) + 0x30;
    in.ctr = block_start(index) + 0x20;
    in.gqr = {0, 0, 0x40004, 0x50005, 0x60006, 0x70007, 0, 0};
    // nxleafblk: variant 3 quantizes GQR0 (u8 load / store, scale 3), so a GQR0 psq takes its helper arm (the
    // leaf flavour bails there).
    if (variant == 3) in.gqr[0] = 0x03040304u;
    for (size_t i = 0; i < in.data.size(); i += 4) {
        const uint32_t word = (variant & 2) ? kEdge32[next_random() % kEdge32.size()]
                                            : static_cast<uint32_t>(next_random());
        std::memcpy(in.data.data() + i, &word, 4);
    }
    in.gpr[20] = kBase;
    in.gpr[21] = kIndex;
    in.gpr[25] = kProbe;
    in.gpr[7] = 7;
    return in;
}

ExecutionImage& image() {
    static ExecutionImage made = [] {
        const auto all = cases();
        nwiiu::analyzer::RpxImage rpx;
        rpx.entry_point = kText;
        rpx.file_info = nwiiu::analyzer::RpxFileInfo{};
        rpx.file_info->core_stack_size = 0x1000;
        nwiiu::analyzer::Section text;
        text.name = ".text";
        text.type = nwiiu::analyzer::kShtProgbits;
        text.flags = nwiiu::analyzer::kShfAlloc | nwiiu::analyzer::kShfExec;
        text.address = kText;
        std::vector<uint32_t> words(all.size() * kStride / 4, 0x60000000u);
        for (size_t i = 0; i < all.size(); ++i) {
            const auto b = block(all[i], i);
            std::copy(b.begin(), b.end(), words.begin() + i * kStride / 4);
        }
        for (const uint32_t word : words)
            for (int shift = 24; shift >= 0; shift -= 8) text.data.push_back(static_cast<uint8_t>(word >> shift));
        text.stored_size = static_cast<uint32_t>(text.data.size());
        text.decompressed_size = text.stored_size;
        rpx.sections.push_back(std::move(text));
        auto image = nwii::runtime::make_execution_image(rpx);
        image.memory.map(kData, kDataSize, {true, true, false});
        image.memory.map(kFresh, kFreshSize, {true, true, false});
        return image;
    }();
    return made;
}

enum Scenario { kNone, kFormUnmapped, kProbeUnmapped, kFormFresh };

// One fresh granule per (flavour) run: nobody wrote it, nobody committed it.
uint32_t g_fresh_next = kFresh;
uint32_t take_fresh() {
    const uint32_t at = g_fresh_next;
    g_fresh_next += static_cast<uint32_t>(kGranule);
    test::require(g_fresh_next <= kFresh + kFreshSize, "enough fresh granules");
    return at;
}

void load(State& s, const Inputs& in, size_t index, Scenario scenario, uint32_t fresh) {
    GuestMemory& memory = image().memory;
    for (uint32_t i = 0; i < kDataSize; i += 4) {
        uint32_t word;
        std::memcpy(&word, in.data.data() + i, 4);
        memory.write32(kData + i, word, 0);
    }
    s.cpu = CPUContext{};
    s.cpu.gpr = in.gpr;
    s.cpu.fpr = in.fpr;
    s.cpu.cr = in.cr;
    s.cpu.xer = in.xer;
    s.cpu.lr = in.lr;
    s.cpu.ctr = in.ctr;
    s.cpu.gqr = in.gqr;
    s.cpu.pc = block_start(index);
    s.cpu.instruction_count = 5000;
    if (scenario == kFormUnmapped) s.cpu.gpr[20] = kUnmapped;
    if (scenario == kProbeUnmapped) s.cpu.gpr[25] = kUnmapped;
    if (scenario == kFormFresh) s.cpu.gpr[20] = fresh + 0x400;
}

void save(State& s, Scenario scenario, uint32_t fresh) {
    GuestMemory& memory = image().memory;
    for (uint32_t i = 0; i < kDataSize; i += 4) {
        const uint32_t word = memory.read32(kData + i, 0);
        std::memcpy(s.data.data() + i, &word, 4);
    }
    if (scenario == kFormFresh) {
        for (uint32_t i = 0; i < s.fresh.size(); i += 4) {
            const uint32_t word = memory.read32(fresh + 0x400 - 0x40 + i, 0);
            std::memcpy(s.fresh.data() + i, &word, 4);
        }
        // Fresh-relative pointers (an update form wrote r20) compare as offsets.
        for (auto& g : s.cpu.gpr)
            if (g >= fresh && g < fresh + kGranule) g = g - fresh + 0xF0000000u;
    }
}

State interpret(const Inputs& in, size_t index, Scenario scenario) {
    State s;
    const uint32_t fresh = take_fresh();
    load(s, in, index, scenario, fresh);
    Executor executor(image());
    const auto slice = executor.run_slice(s.cpu, s.cpu.instruction_count + 3);
    if (slice.terminal && slice.terminal->category == nwii::runtime::StopCategory::guest_fault) {
        s.faulted = true;
        s.fault_pc = slice.terminal->pc;
        s.fault_address = slice.terminal->fault_address;
    }
    save(s, scenario, fresh);
    return s;
}

uint64_t g_leaf_continued = 0;
State native(Block fn, const Inputs& in, size_t index, Scenario scenario, uint32_t fresh) {
    State s;
    load(s, in, index, scenario, fresh);
    try {
        fn(s.cpu, image().memory);
    } catch (const nwii::runtime::GuestFault& fault) {
        s.faulted = true;
        s.fault_pc = fault.pc;
        s.fault_address = fault.address;
    }
    // nxleafblk: a leaf block that bailed returned with the bailed instruction pending (native_bail); the executor
    // interprets from there to the end of the reference's slice (3 instructions), as it would in a run.
    if (!s.faulted && s.cpu.native_bail) {
        ++g_leaf_continued;
        test::require(s.cpu.leaf_jmp == nullptr, "leaf entry disarmed after a bail");
        Executor executor(image());
        const auto slice = executor.run_slice(s.cpu, 5003);
        test::require(!s.cpu.native_bail, "the executor consumed the bail");
        if (slice.terminal && slice.terminal->category == nwii::runtime::StopCategory::guest_fault) {
            s.faulted = true;
            s.fault_pc = slice.terminal->pc;
            s.fault_address = slice.terminal->fault_address;
        }
    }
    save(s, scenario, fresh);
    if (s.faulted && scenario == kFormFresh) s.fault_address = s.fault_address - fresh + 0xF0000000u;
    return s;
}

uint64_t hits() { return __atomic_load_n(&nwii::runtime::fault::nwii_fault_state.hits, __ATOMIC_RELAXED); }

void test_execution() {
    const auto all = cases();
    test::require(fault_table_size == all.size(), "fixture table covers every case");
    size_t runs = 0, aborts = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        const Case& c = all[i];
        const bool fallback = std::string(c.name) == "lswi" || (!NWIIU_FAULT_COMBO && std::string(c.name) == "psq_l");
        // nxmainrt mwpairs cases that start below kData: they fault in every scenario but the fresh one (there the
        // pair straddles two mapped fresh granules).
        const bool crosses = std::string(c.name).find("across granule start") != std::string::npos;
        for (const Scenario scenario : {kNone, kFormUnmapped, kProbeUnmapped, kFormFresh}) {
            for (int variant = 0; variant < 4; ++variant) {
                const Inputs in = make_inputs(variant, i);
                const State reference = interpret(in, i, scenario);
                const std::string where = std::string(c.name) + " variant " + std::to_string(variant) +
                                          " scenario " + std::to_string(scenario);
                test::require(reference.faulted == (crosses ? scenario != kFormFresh
                                                            : (scenario == kFormUnmapped || scenario == kProbeUnmapped)) ||
                                  std::string(c.name) == "stwcx.",
                              "interpreter faults exactly with an unmapped base: " + where);
                const char* flavours[3] = {"pinned", "pinned fault-access", "pinned leaf-blocks"};
                for (int f = 0; f < 3; ++f) {
                    const uint32_t fresh = take_fresh();
                    const uint64_t before = hits();
                    const State got = native(fault_table[i][f], in, i, scenario, fresh);
                    const uint64_t taken = hits() - before;
                    if (!(got == reference)) {
                        std::fprintf(stderr, "%s %s: pc %08X/%08X count %llu/%llu fault %d/%d fpc %08X/%08X fad %08X/%08X\n",
                                     flavours[f], where.c_str(), got.cpu.pc, reference.cpu.pc,
                                     static_cast<unsigned long long>(got.cpu.instruction_count),
                                     static_cast<unsigned long long>(reference.cpu.instruction_count), got.faulted,
                                     reference.faulted, got.fault_pc, reference.fault_pc, got.fault_address,
                                     reference.fault_address);
                        for (int r = 0; r < 32; ++r)
                            if (got.cpu.gpr[r] != reference.cpu.gpr[r])
                                std::fprintf(stderr, "  r%d %08X/%08X\n", r, got.cpu.gpr[r], reference.cpu.gpr[r]);
                    }
                    test::require(got == reference, std::string(flavours[f]) + " equals the interpreter: " + where);
                    ++runs;
                    // The abort path must really carry the fault flavour's faulting accesses.
                    // nxleafblk: with GQR0 quantized (variant 3) the leaf psq leaves at its helper arm, before any
                    // access: the interpreter then does the rest (no abort).
                    const bool psq_arm = f == 2 && variant == 3 && std::string(c.name).rfind("psq", 0) == 0;
                    const bool expect = f >= 1 && !fallback && !psq_arm &&
                                        (scenario == kProbeUnmapped || (crosses && scenario == kNone) ||
                                         ((scenario == kFormUnmapped || scenario == kFormFresh) && c.direct));
                    if (f == 0) {
                        test::require(taken == 0, "checked flavour never aborts: " + where);
                    } else if (expect) {
                        test::require(taken >= 1, "fault flavour took the abort path: " + where);
                        aborts += taken;
                    } else if (scenario == kNone) {
                        test::require(taken == 0, "no abort without a fault: " + where);
                    }
                    // Fresh: the slow path backed the page; the same block again is direct and equal.
                    if (f >= 1 && scenario == kFormFresh && !fallback) {
                        const uint64_t again = hits();
                        const State second = native(fault_table[i][f], in, i, scenario, fresh);
                        test::require(hits() == again, "second run on the backed page is direct: " + where);
                        test::require(second.cpu.gpr == got.cpu.gpr && second.cpu.fpr == got.cpu.fpr &&
                                          second.faulted == got.faulted,
                                      "second run equal: " + where);
                    }
                }
            }
        }
    }
    const auto stats = nwii::runtime::fault::stats();
    std::printf("fault_access_test: %zu cases, %zu block runs equal the interpreter, %zu aborts redirected "
                "(%llu sites, misses %llu)\n",
                all.size(), runs, aborts, static_cast<unsigned long long>(stats.sites),
                static_cast<unsigned long long>(stats.misses));
    test::require(stats.misses == 0, "no abort outside the table");
    std::printf("fault_access_test: leaf flavour: %llu bails, %llu continued by the executor, entries armed %d\n",
                static_cast<unsigned long long>(stats.bails), static_cast<unsigned long long>(g_leaf_continued),
                stats.leaf ? 1 : 0);
    test::require(stats.leaf, "an image with leaf blocks arms the entries");
    test::require(stats.bails > 0 && stats.bails == g_leaf_continued, "every leaf bail was continued by the executor");
}
}  // namespace

int main() {
    ::setenv("NWIIU_GMEM_FAST", "1", 1);  // the Switch memory flavour
    nwii::runtime::ArenaCommitHooks hooks;
    hooks.commit = on_commit;
    hooks.created = on_created;
    hooks.policy = nwii::runtime::ArenaCommitPolicy::touch;
    hooks.granule = kGranule;
    nwii::runtime::set_arena_commit_hooks(hooks);
    test_generator();
    test_execution();
    std::puts("fault_access_test ok");
    return 0;
}

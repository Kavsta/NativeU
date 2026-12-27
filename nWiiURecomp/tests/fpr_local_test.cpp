// nxfpr (2026-12-24): --fpr-local (block-local FPRs over --leaf-blocks,
// runtime/fpr_local.h) against the interpreter.
//
// Every case is a short FP-heavy block (scalar single / double chains, fused
// multiply-add forms, conversions, compares, bit forms, estimates, paired
// singles through psq GQR0) followed by a probe load `lwz r26, 0(r25)` and a
// branch out. Each block is generated twice with the hot-build options
// (pinned + fault + leaf + lean-pc2 + psq-gqr0): the leaf form and the leaf
// form with --fpr-local. Both are run against the interpreter (Executor, no
// natives) for random and edge inputs (signalling / quiet NaNs with payloads,
// infinities, signed zeros, subnormals of both widths, values that round
// differently in single and double, values out of single range) in five
// scenarios:
//   none          plain run;
//   form unmapped r20 (the data base) unmapped: the first access leaves the
//                 block (leaf bail) and the interpreter faults;
//   probe unmapped the probe faults after every FP result is written: the
//                 bail must write the dirty FPRs back first;
//   probe fresh   the probe hits a mapped, never-committed granule: bail with
//                 dirty FPRs, the executor backs the page and finishes the
//                 block in the interpreter (full state compared);
//   form fresh    the first access hits such a granule.
// Variant 3 quantizes GQR0, so a psq takes its helper arm (the leaf bail)
// after earlier FP results are dirty.
// pc, instruction count, GPRs, FPRs (bit patterns, both lanes), CR, XER, LR,
// CTR, GQRs, guest memory and the fault pc / address must be equal.
//
// One documented exception, shared with the leaf form: a single loaded by
// lfs / psq_l and stored again by stfs / psq_st with no arithmetic in between
// may keep a signalling NaN signalling (the compiler folds
// (float)(double)f -> f within a block; the interpreter's two conversions
// quiet it; Espresso's lfs / stfs do not quiet). Such words are counted and
// accepted only when that is the whole difference; the leaf form already does
// it (best16), so --fpr-local adds no new class of difference.
//
// Regenerate the fixture: NWIIU_REGEN_FIXTURE=1 ./fpr_local_test, rebuild.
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

// Defined by tests/generated/fpr_local_fixture.cpp: {leaf, leaf + fpr-local} per case.
extern const Block fpr_table[][2];
extern const unsigned fpr_table_size;
// The chained pair A -> B per flavour: {entry A, pinned body A, entry B, pinned body B}.
using Pinned = void (*)();
extern const Block chain_entry[2][2];
extern const Pinned chain_pinned[2][2];

namespace {
constexpr uint32_t kText = 0x02400000;
constexpr uint32_t kStride = 0x80;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kDataSize = 0x1000;
constexpr uint32_t kUnmapped = 0x0F000000;
constexpr uint32_t kFresh = 0x20000000;
constexpr uint32_t kFreshSize = 0x10000000;
constexpr uint32_t kBase = kData + 0x400;
constexpr uint32_t kProbe = kData + 0x800;
constexpr uint64_t kGranule = 0x10000;

// ---------------------------------------------------------------- encodings
uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return (op << 26) | (rt << 21) | (ra << 16) | (static_cast<uint32_t>(d) & 0xFFFF);
}
uint32_t x_form(uint32_t op, uint32_t rt, uint32_t ra, uint32_t rb, uint32_t xo, bool rc = false) {
    return (op << 26) | (rt << 21) | (ra << 16) | (rb << 11) | (xo << 1) | (rc ? 1 : 0);
}
// A-form: op 4 / 59 / 63, frT, frA, frB, frC, xo5.
uint32_t a_form(uint32_t op, uint32_t t, uint32_t a, uint32_t b, uint32_t c, uint32_t xo5) {
    return (op << 26) | (t << 21) | (a << 16) | (b << 11) | (c << 6) | (xo5 << 1);
}
uint32_t fcmp(uint32_t bf, uint32_t a, uint32_t b, bool ordered) {
    return (63u << 26) | (bf << 23) | (a << 16) | (b << 11) | ((ordered ? 32u : 0u) << 1);
}
uint32_t psq(uint32_t op, uint32_t f, uint32_t ra, bool w, int32_t d) {
    return (op << 26) | (f << 21) | (ra << 16) | (w ? 1u << 15 : 0u) | (static_cast<uint32_t>(d) & 0xFFF);
}
uint32_t lfs(uint32_t f, int32_t d) { return d_form(48, f, 20, d); }
uint32_t lfd(uint32_t f, int32_t d) { return d_form(50, f, 20, d); }
uint32_t stfs(uint32_t f, int32_t d) { return d_form(52, f, 20, d); }
uint32_t stfd(uint32_t f, int32_t d) { return d_form(54, f, 20, d); }
uint32_t branch(uint32_t from, uint32_t to, bool link) {
    return (18u << 26) | ((to - from) & 0x03FFFFFCu) | (link ? 1u : 0u);
}

struct Case {
    const char* name;
    std::vector<uint32_t> words;  // the FP body; the probe and the branch are appended
};

std::vector<Case> cases() {
    std::vector<Case> c;
    c.push_back({"single chain", {lfs(1, 0), lfs(2, 4), a_form(59, 3, 1, 0, 2, 25), a_form(59, 4, 3, 1, 0, 21),
                                  a_form(59, 5, 4, 2, 0, 20), a_form(59, 6, 5, 3, 0, 18), stfs(6, 8), stfs(4, 12)}});
    c.push_back({"single on register inputs", {a_form(59, 3, 1, 0, 2, 25), a_form(59, 4, 3, 7, 0, 21),
                                               a_form(59, 3, 4, 8, 0, 20), a_form(59, 9, 3, 3, 0, 18)}});
    c.push_back({"double chain", {lfd(1, 0), lfd(2, 8), a_form(63, 3, 1, 0, 2, 25), a_form(63, 4, 3, 1, 0, 21),
                                  a_form(63, 5, 4, 2, 0, 20), a_form(63, 6, 5, 3, 0, 18), stfd(6, 16), stfd(3, 24)}});
    c.push_back({"single fma forms", {lfs(1, 0), lfs(2, 4), lfs(3, 8), a_form(59, 4, 1, 3, 2, 29),
                                      a_form(59, 5, 4, 1, 2, 28), a_form(59, 6, 5, 4, 3, 28),
                                      a_form(59, 7, 6, 5, 1, 30), stfs(7, 12)}});
    c.push_back({"double fma forms", {lfd(1, 0), a_form(63, 4, 1, 3, 2, 29), a_form(63, 5, 4, 1, 2, 28),
                                      a_form(63, 6, 5, 4, 3, 28), a_form(63, 7, 6, 5, 1, 30), stfd(7, 16)}});
    c.push_back({"mixed single / double", {lfs(1, 0), lfd(2, 8), a_form(59, 3, 1, 2, 0, 21), a_form(63, 4, 3, 0, 2, 25),
                                           a_form(59, 5, 4, 1, 0, 20), x_form(63, 6, 0, 4, 12), stfs(5, 4), stfd(6, 16)}});
    c.push_back({"conversions", {lfd(1, 0), x_form(63, 2, 0, 1, 12), x_form(63, 3, 0, 1, 15), x_form(63, 4, 0, 2, 14),
                                 x_form(31, 3, 20, 21, 983), stfd(4, 24), stfs(2, 4)}});
    c.push_back({"compares", {lfs(1, 0), lfs(2, 4), fcmp(0, 1, 2, false), fcmp(1, 2, 1, false), a_form(59, 3, 1, 2, 0, 21),
                              fcmp(6, 3, 7, false), fcmp(7, 8, 3, false)}});
    c.push_back({"bit forms", {lfs(1, 0), x_form(63, 2, 0, 1, 72), x_form(63, 3, 0, 2, 40), x_form(63, 4, 0, 3, 264),
                               x_form(63, 5, 0, 4, 136), a_form(63, 6, 1, 3, 5, 23), a_form(63, 7, 3, 4, 2, 23),
                               stfd(6, 16), stfd(7, 24)}});
    c.push_back({"estimates", {lfs(1, 0), lfd(2, 8), a_form(59, 3, 0, 1, 0, 24), a_form(63, 4, 0, 2, 0, 26),
                               a_form(59, 5, 3, 4, 0, 21), stfs(5, 12)}});
    c.push_back({"copy (no arithmetic)", {lfs(1, 0), lfs(2, 4), stfs(1, 8), stfs(2, 12), stfs(1, 16), lfd(3, 24),
                                          stfd(3, 32), stfs(3, 40)}});
    c.push_back({"paired chain", {psq(56, 1, 20, false, 0), psq(56, 2, 20, false, 8), a_form(4, 3, 1, 0, 2, 25),
                                  a_form(4, 4, 3, 2, 1, 29), a_form(4, 5, 4, 3, 2, 10), a_form(4, 6, 5, 4, 1, 11),
                                  x_form(4, 7, 6, 5, 592), psq(60, 7, 20, false, 16), psq(60, 4, 20, false, 24)}});
    c.push_back({"paired ops", {psq(56, 1, 20, false, 0), a_form(4, 2, 1, 8, 0, 21), a_form(4, 3, 2, 1, 0, 20),
                                a_form(4, 4, 3, 2, 0, 18), a_form(4, 5, 4, 0, 1, 12), a_form(4, 6, 5, 0, 2, 13),
                                a_form(4, 7, 6, 3, 1, 14), a_form(4, 9, 7, 4, 2, 15), psq(60, 9, 20, false, 16)}});
    c.push_back({"paired misc", {psq(56, 1, 20, true, 0), psq(56, 2, 20, false, 8), x_form(4, 3, 0, 2, 40),
                                 x_form(4, 4, 0, 3, 264), x_form(4, 5, 0, 4, 136), x_form(4, 6, 0, 5, 72),
                                 a_form(4, 7, 1, 2, 6, 23), x_form(4, 8, 7, 1, 528), x_form(4, 9, 8, 2, 560),
                                 x_form(4, 10, 9, 7, 624), psq(60, 10, 20, false, 16), psq(60, 6, 20, true, 24),
                                 x_form(4, 11, 2, 1, 592), a_form(4, 12, 11, 1, 2, 28), a_form(4, 13, 12, 11, 1, 30),
                                 a_form(4, 14, 13, 2, 12, 31), psq(60, 14, 20, false, 32)}});
    c.push_back({"paired estimates", {psq(56, 1, 20, false, 0), x_form(4, 2, 0, 1, 24), x_form(4, 3, 0, 1, 26),
                                      a_form(4, 4, 2, 3, 0, 21), psq(60, 4, 20, false, 16)}});
    c.push_back({"psq after dirty", {lfs(1, 0), a_form(59, 2, 1, 1, 0, 21), psq(56, 3, 20, false, 8),
                                     a_form(4, 4, 3, 2, 0, 21), psq(60, 4, 20, false, 16), a_form(59, 5, 4, 0, 2, 25)}});
    c.push_back({"same register reuse", {lfs(1, 0), a_form(59, 1, 1, 1, 0, 21), a_form(59, 1, 1, 0, 1, 25),
                                         a_form(59, 1, 1, 1, 0, 20), x_form(63, 1, 0, 1, 40), stfs(1, 4)}});
    return c;
}

std::vector<uint32_t> block(const Case& c, size_t index) {
    const uint32_t start = kText + static_cast<uint32_t>(index) * kStride;
    std::vector<uint32_t> words = c.words;
    words.push_back(d_form(32, 26, 25, 0));  // probe: lwz r26, 0(r25)
    const uint32_t at = start + static_cast<uint32_t>(words.size()) * 4;
    words.push_back(branch(at, start + kStride - 4, true));
    return words;
}
uint32_t block_start(size_t index) { return kText + static_cast<uint32_t>(index) * kStride; }

// A chained pair: A leaves its FP results in registers and tail-calls B (pin::chain_lean, NWII_PIN_PASS), which
// reads them. Laid out after the cases.
uint32_t chain_a(size_t cases) { return kText + static_cast<uint32_t>(cases) * kStride; }
uint32_t chain_b(size_t cases) { return chain_a(cases) + kStride; }
std::vector<uint32_t> chain_words_a(size_t cases) {
    std::vector<uint32_t> w{lfs(1, 0), lfs(2, 4), a_form(59, 3, 1, 0, 2, 25), a_form(59, 4, 3, 1, 0, 21),
                            psq(56, 5, 20, false, 8), a_form(4, 6, 5, 0, 5, 25), lfd(7, 16), a_form(63, 8, 7, 0, 7, 25)};
    const uint32_t at = chain_a(cases) + static_cast<uint32_t>(w.size()) * 4;
    w.push_back(branch(at, chain_b(cases), false));
    return w;
}
std::vector<uint32_t> chain_words_b(size_t cases) {
    std::vector<uint32_t> w{a_form(59, 9, 3, 4, 0, 21), a_form(4, 10, 6, 5, 0, 21), a_form(63, 11, 8, 7, 0, 20),
                            stfs(9, 32), psq(60, 10, 20, false, 40), stfd(11, 48), d_form(32, 26, 25, 0)};
    const uint32_t at = chain_b(cases) + static_cast<uint32_t>(w.size()) * 4;
    w.push_back(branch(at, chain_b(cases) + kStride - 4, true));
    return w;
}

nwiiu::recomp::NativeBlockOptions options(bool fpr) {
    nwiiu::recomp::NativeBlockOptions o;
    o.batch_accounting = o.lean_pc = true;
    o.chain = o.lean_guard = o.fast_guard = o.pinned_args = true;
    o.fault_access = o.leaf_blocks = true;
    o.lean_pc2 = o.psq_gqr0 = true;  // the hot build's options
    o.fpr_local = fpr;
    return o;
}

std::string hex(uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08X", value);
    return text;
}

std::string generate_fixture() {
    const auto all = cases();
    std::string text;
    std::string table = "\nusing FprBlock = void (*)(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&);\n"
                        "extern const FprBlock fpr_table[][2] = {\n";
    for (size_t i = 0; i < all.size(); ++i) {
        const auto words = block(all[i], i);
        const std::string n = std::to_string(i);
        text += "// case " + n + ": " + all[i].name + "\n";
        text += nwiiu::recomp::generate_native_block("fl_leaf_" + n, block_start(i), words, {}, options(false));
        text += nwiiu::recomp::generate_native_block("fl_fpr_" + n, block_start(i), words, {}, options(true));
        table += "    {&fl_leaf_" + n + ", &fl_fpr_" + n + "},\n";
    }
    table += "};\nextern const unsigned fpr_table_size = " + std::to_string(all.size()) + ";\n";
    // The chained pair, both flavours.
    const char* tags[2] = {"leaf", "fpr"};
    std::string entries = "extern const FprBlock chain_entry[2][2] = {\n";
    std::string pinned = "using FprPinned = void (*)();\nextern const FprPinned chain_pinned[2][2] = {\n";
    for (int f = 0; f < 2; ++f) {
        const std::string a = std::string("fl_ca_") + tags[f], b = std::string("fl_cb_") + tags[f];
        auto oa = options(f == 1);
        oa.chain_targets.emplace(chain_b(all.size()), nwiiu::recomp::ChainTarget{
                                                           static_cast<uint32_t>(chain_words_b(all.size()).size()), b});
        text += "// chained pair (" + std::string(tags[f]) + ")\n";
        text += nwiiu::recomp::generate_native_block(b, chain_b(all.size()), chain_words_b(all.size()), {}, options(f == 1));
        text += nwiiu::recomp::generate_native_block(a, chain_a(all.size()), chain_words_a(all.size()), {}, oa);
        entries += "    {&" + a + ", &" + b + "},\n";
        pinned += "    {reinterpret_cast<FprPinned>(&" + a + "_p), reinterpret_cast<FprPinned>(&" + b + "_p)},\n";
    }
    return text + table + entries + "};\n" + pinned + "};\n";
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

std::string replace_all(std::string text, const std::string& from, const std::string& to) {
    for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) text.replace(at, from.size(), to);
    return text;
}

void test_generator() {
    const std::string generated = generate_fixture();
    if (std::getenv("NWIIU_REGEN_FIXTURE") != nullptr) {
        std::ofstream(NWIIU_FPR_FIXTURE_PATH, std::ios::binary) << generated;
        std::fprintf(stderr, "fixture written: rebuild and rerun\n");
        std::exit(0);
    }
    test::require(read_file(NWIIU_FPR_FIXTURE_PATH) == generated,
                  "fpr-local fixture matches the generator output (NWIIU_REGEN_FIXTURE=1 to refresh)");
    const auto all = cases();
    for (size_t i = 0; i < all.size(); ++i) {
        const std::string n = std::to_string(i);
        const std::string leaf = function_text(generated, "fl_leaf_" + n + "_p");
        const std::string fpr = function_text(generated, "fl_fpr_" + n + "_p");
        test::require(leaf.find("nwii::runtime::pin::leaf::GuestMemoryView memory{") != std::string::npos,
                      std::string("leaf form: ") + all[i].name);
        test::require(fpr.find("nwii::runtime::pin::CPUContextViewF cpu{") != std::string::npos &&
                          fpr.find("nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, " +
                                   hex(block_start(i)) + "};") != std::string::npos,
                      std::string("fpr-local form runs over the FPR-local views: ") + all[i].name);
        test::require(fpr.find("pin::leaf::") == std::string::npos, std::string("no leaf helper left: ") + all[i].name);
        // The fpr-local text is the leaf text over the other views, nothing else.
        std::string mapped = replace_all(leaf, "nwii::runtime::pin::leaf::", "nwii::runtime::pin::leaff::");
        mapped = replace_all(mapped, "nwii::runtime::pin::CPUContextView cpu{", "nwii::runtime::pin::CPUContextViewF cpu{");
        mapped = replace_all(mapped, "fl_leaf_", "fl_fpr_");
        test::require(mapped == fpr, std::string("fpr-local text = leaf text over the FPR-local views: ") + all[i].name);
    }
    const auto words = block(all[0], 0);
    const auto leaf = nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, options(false));
    const auto fpr = nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, options(true));
    test::require(leaf.find("fpr_local.h") == std::string::npos && fpr.find("#include \"runtime/fpr_local.h\"") != std::string::npos,
                  "the FPR-local header only with the word");
    // A block without FPR use keeps the leaf text byte for byte.
    const std::vector<uint32_t> integer{d_form(32, 3, 20, 8), d_form(14, 3, 3, 1), d_form(36, 3, 20, 12),
                                        branch(block_start(0) + 12, block_start(0) + 0x40, true)};
    test::require(nwiiu::recomp::generate_native_block("x", block_start(0), integer, {}, options(true)) ==
                      nwiiu::recomp::generate_native_block("x", block_start(0), integer, {}, options(false)),
                  "integer blocks: --fpr-local changes nothing");
    // Not leaf form (relocated branch): the fault form, no FPR locals.
    const auto relocated = nwiiu::recomp::generate_native_block("x", block_start(0), words,
                                                                {{block_start(0) + static_cast<uint32_t>(words.size() - 1) * 4,
                                                                  block_start(0) + 0x40}},
                                                                options(true));
    test::require(relocated.find("CPUContextViewF") == std::string::npos && relocated.find("pin::leaff::") == std::string::npos,
                  "non-leaf blocks keep the plain view");
    auto bad = options(true);
    bad.leaf_blocks = false;
    bool refused = false;
    try {
        (void)nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, bad);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    test::require(refused, "--fpr-local without --leaf-blocks is refused");
    test::require(nwiiu::recomp::ppc_touches_fpr(lfs(1, 0)) && nwiiu::recomp::ppc_touches_fpr(psq(60, 1, 20, false, 0)) &&
                      nwiiu::recomp::ppc_touches_fpr(x_form(31, 2, 20, 21, 983)) &&
                      nwiiu::recomp::ppc_touches_fpr(x_form(31, 1, 20, 21, 535)) &&
                      nwiiu::recomp::ppc_touches_fpr(a_form(4, 1, 2, 3, 0, 21)) &&
                      !nwiiu::recomp::ppc_touches_fpr(d_form(32, 3, 20, 8)) &&
                      !nwiiu::recomp::ppc_touches_fpr(x_form(31, 3, 20, 21, 23)),
                  "ppc_touches_fpr");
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
};

uint64_t g_seed = 0xD1B54A32D192ED03ull;
uint64_t next_random() {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return g_seed;
}
// Singles (memory words): zeros, one, max, rounding-sensitive, subnormals, infinities, odd mantissas.
constexpr std::array<uint32_t, 14> kEdgeSingle{0x00000000, 0x80000000, 0x3F800000, 0x3F800001, 0x7F7FFFFF, 0x00000001,
                                               0x807FFFFF, 0x00800000, 0x7F800000, 0xFF800000, 0x4B000001, 0xBEAAAAAB,
                                               0x33800000, 0xC07FFFFF};
// Doubles (FPRs and memory doublewords): zeros, one, 1 + 2^-30 (rounds in single), out of single range, double
// subnormals, single-subnormal range, infinities, ties.
constexpr std::array<uint64_t, 14> kEdgeDouble{0x0000000000000000ull, 0x8000000000000000ull, 0x3FF0000000000000ull,
                                               0x3FF0000004000000ull, 0x47F0000000000000ull, 0x0000000000000001ull,
                                               0x800FFFFFFFFFFFFFull, 0x3800000000000000ull, 0x7FF0000000000000ull,
                                               0xFFF0000000000000ull, 0x3FF0000010000000ull, 0x3FB999999999999Aull,
                                               0xC1E0000000000000ull, 0x41DFFFFFFFC00000ull};
// NaNs: one per run (one FPR lane or one data word), quiet or signalling, with a payload in the bits a single
// keeps. Which NaN an operation with two NaN operands returns is not fixed by the compilers (they commute
// a + b), so a run never holds two different NaNs; the payload, the quieting and the propagation through every
// form are compared exactly.
constexpr uint32_t kQnanSingle = 0x7FD00000u, kSnanSingle = 0x7F900000u;
constexpr uint64_t kQnanDouble = 0x7FFA000000000000ull, kSnanDouble = 0x7FF2000000000000ull;

struct Inputs {
    std::array<uint32_t, 32> gpr{};
    std::array<std::array<uint64_t, 2>, 32> fpr{};
    std::array<uint8_t, 8> cr{};
    uint32_t xer{}, lr{}, ctr{};
    std::array<uint32_t, 8> gqr{};
    std::array<uint8_t, kDataSize> data{};
};

uint64_t random_double() {
    // Mostly ordinary values of both precisions, so arithmetic stays meaningful.
    switch (next_random() % 3) {
    case 0: return std::bit_cast<uint64_t>(static_cast<double>(static_cast<int32_t>(next_random())) / 4096.0);
    case 1: return std::bit_cast<uint64_t>(static_cast<double>(std::bit_cast<float>(
                static_cast<uint32_t>(next_random() % 0x7F000000u) | (next_random() & 1 ? 0x80000000u : 0u))));
    default: return (next_random() & 0x3FFFFFFFFFFFFFFFull) | 0x3000000000000000ull;
    }
}
uint32_t random_single() {
    return next_random() % 4 == 0 ? static_cast<uint32_t>(next_random())
                                  : std::bit_cast<uint32_t>(static_cast<float>(static_cast<int32_t>(next_random() % 100000)) /
                                                            37.0f);
}

Inputs make_inputs(int variant, size_t index) {
    Inputs in;
    for (auto& g : in.gpr) {
        g = static_cast<uint32_t>(next_random());
        if (g >= kFresh && g < kFresh + kFreshSize) g ^= 0x40000000u;
    }
    const bool edge = (variant & 1) != 0;
    for (auto& f : in.fpr)
        for (auto& lane : f) lane = edge ? kEdgeDouble[next_random() % kEdgeDouble.size()] : random_double();
    for (auto& field : in.cr) field = static_cast<uint8_t>(next_random() & 0xF);
    in.xer = static_cast<uint32_t>(next_random()) & 0x20000000u;  // CA only (--so-static contract is not in play here)
    in.lr = block_start(index) + 0x70;
    in.ctr = block_start(index) + 0x60;
    in.gqr = {0, 0, 0x40004, 0x50005, 0x60006, 0x70007, 0, 0};
    if (variant == 3) in.gqr[0] = 0x03040304u;  // quantized GQR0: psq takes its helper arm (leaf bail)
    const bool edge_data = (variant & 2) != 0;
    for (size_t i = 0; i < in.data.size(); i += 4) {
        uint32_t word;
        if (edge_data && (i & 4) == 0 && next_random() % 2 == 0) {
            // A double at an 8-aligned slot (lfd reads it whole), big-endian words.
            const uint64_t d = kEdgeDouble[next_random() % kEdgeDouble.size()];
            const uint32_t hi = static_cast<uint32_t>(d >> 32), lo = static_cast<uint32_t>(d);
            const uint32_t hi_be = __builtin_bswap32(hi), lo_be = __builtin_bswap32(lo);
            std::memcpy(in.data.data() + i, &hi_be, 4);
            std::memcpy(in.data.data() + i + 4, &lo_be, 4);
            i += 4;
            continue;
        }
        word = __builtin_bswap32(edge_data ? kEdgeSingle[next_random() % kEdgeSingle.size()] : random_single());
        std::memcpy(in.data.data() + i, &word, 4);
    }
    if (edge || edge_data) {
        const bool signalling = next_random() & 1;
        if (next_random() & 1) {
            in.fpr[1 + next_random() % 12][next_random() & 1] = signalling ? kSnanDouble : kQnanDouble;
        } else {
            const uint32_t at = static_cast<uint32_t>(next_random() % 16) * 4;  // the words the cases read
            const uint32_t word = __builtin_bswap32(signalling ? kSnanSingle : kQnanSingle);
            std::memcpy(in.data.data() + 0x400 + at, &word, 4);
        }
    }
    in.gpr[20] = kBase;
    in.gpr[21] = 0x40;
    in.gpr[25] = kProbe;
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
        std::vector<uint32_t> words((all.size() + 2) * kStride / 4, 0x60000000u);
        for (size_t i = 0; i < all.size(); ++i) {
            const auto b = block(all[i], i);
            test::require(b.size() * 4 <= kStride - 4, "block fits its stride");
            std::copy(b.begin(), b.end(), words.begin() + i * kStride / 4);
        }
        const auto ca = chain_words_a(all.size()), cb = chain_words_b(all.size());
        std::copy(ca.begin(), ca.end(), words.begin() + all.size() * kStride / 4);
        std::copy(cb.begin(), cb.end(), words.begin() + (all.size() + 1) * kStride / 4);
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

enum Scenario { kNone, kFormUnmapped, kProbeUnmapped, kProbeFresh, kFormFresh };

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
        memory.write32(kData + i, __builtin_bswap32(word), 0);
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
    if (scenario == kProbeFresh) s.cpu.gpr[25] = fresh + 0x400;
    if (scenario == kFormFresh) s.cpu.gpr[20] = fresh + 0x400;
}

void save(State& s, Scenario scenario, uint32_t fresh) {
    GuestMemory& memory = image().memory;
    for (uint32_t i = 0; i < kDataSize; i += 4) {
        const uint32_t word = __builtin_bswap32(memory.read32(kData + i, 0));
        std::memcpy(s.data.data() + i, &word, 4);
    }
    if (scenario == kFormFresh || scenario == kProbeFresh) {
        for (uint32_t i = 0; i < s.fresh.size(); i += 4) {
            const uint32_t word = __builtin_bswap32(memory.read32(fresh + 0x400 + i, 0));
            std::memcpy(s.fresh.data() + i, &word, 4);
        }
        for (auto& g : s.cpu.gpr)
            if (g >= fresh && g < fresh + kGranule) g = g - fresh + 0xF0000000u;
    }
}

State interpret(const Inputs& in, size_t index, Scenario scenario, size_t length) {
    State s;
    const uint32_t fresh = (scenario == kFormFresh || scenario == kProbeFresh) ? take_fresh() : 0;
    load(s, in, index, scenario, fresh);
    Executor executor(image());
    const auto slice = executor.run_slice(s.cpu, s.cpu.instruction_count + length);
    if (slice.terminal && slice.terminal->category == nwii::runtime::StopCategory::guest_fault) {
        s.faulted = true;
        s.fault_pc = slice.terminal->pc;
        s.fault_address = slice.terminal->fault_address;
    }
    save(s, scenario, fresh);
    if (s.faulted && (scenario == kFormFresh || scenario == kProbeFresh) && s.fault_address >= fresh &&
        s.fault_address < fresh + kGranule)
        s.fault_address = s.fault_address - fresh + 0xF0000000u;
    return s;
}

uint64_t g_continued = 0;
State native(Block fn, const Inputs& in, size_t index, Scenario scenario, size_t length) {
    State s;
    const uint32_t fresh = (scenario == kFormFresh || scenario == kProbeFresh) ? take_fresh() : 0;
    load(s, in, index, scenario, fresh);
    try {
        fn(s.cpu, image().memory);
    } catch (const nwii::runtime::GuestFault& fault) {
        s.faulted = true;
        s.fault_pc = fault.pc;
        s.fault_address = fault.address;
    }
    if (!s.faulted && s.cpu.native_bail) {
        ++g_continued;
        test::require(s.cpu.leaf_jmp == nullptr, "leaf entry disarmed after a bail");
        Executor executor(image());
        const auto slice = executor.run_slice(s.cpu, 5000 + length);
        test::require(!s.cpu.native_bail, "the executor consumed the bail");
        if (slice.terminal && slice.terminal->category == nwii::runtime::StopCategory::guest_fault) {
            s.faulted = true;
            s.fault_pc = slice.terminal->pc;
            s.fault_address = slice.terminal->fault_address;
        }
    }
    save(s, scenario, fresh);
    if (s.faulted && (scenario == kFormFresh || scenario == kProbeFresh) && s.fault_address >= fresh &&
        s.fault_address < fresh + kGranule)
        s.fault_address = s.fault_address - fresh + 0xF0000000u;
    return s;
}

// Which NaN an operation with two different NaN operands returns is not fixed by the compilers: they commute
// a + b, and a negated fused form is fnmadd or fneg + fmadd (the default NaN of an invalid operation then has
// either sign), in the interpreter as in a block. A run is NaN-ambiguous when its inputs and the interpreter's
// result hold two or more different NaNs (compared in the form a single keeps: quieted, payload cut to 22 bits,
// sign kept), e.g. an injected NaN and the default NaN of an invalid operation. Only there, and only between two
// NaNs, may a value differ; such values are counted. Everything else, NaNs of unambiguous runs included
// (payload, quieting, propagation), is compared bit for bit.
bool nan64(uint64_t v) { return (v & 0x7FF0000000000000ull) == 0x7FF0000000000000ull && (v & 0x000FFFFFFFFFFFFFull) != 0; }
bool nan32(uint32_t w) { return (w & 0x7F800000u) == 0x7F800000u && (w & 0x007FFFFFu) != 0; }
uint64_t nan_key(uint64_t v) { return (v | 0x0008000000000000ull) & 0xFFFFFFFFE0000000ull; }
uint64_t widen32(uint32_t w) {
    return (uint64_t{w & 0x80000000u} << 32) | 0x7FF0000000000000ull | (uint64_t{w & 0x007FFFFFu} << 29);
}
uint32_t data_word(const std::array<uint8_t, kDataSize>& data, size_t at) {
    uint32_t w;
    std::memcpy(&w, data.data() + at, 4);
    return __builtin_bswap32(w);
}
void nan_keys(std::set<uint64_t>& keys, const std::array<std::array<uint64_t, 2>, 32>& fpr,
              const std::array<uint8_t, kDataSize>& data) {
    for (const auto& f : fpr)
        for (const uint64_t lane : f)
            if (nan64(lane)) keys.insert(nan_key(lane));
    for (size_t i = 0; i < kDataSize; i += 4) {
        const uint32_t w = data_word(data, i);
        if (nan32(w)) keys.insert(nan_key(widen32(w)));
        if ((i & 7) == 0) {
            const uint64_t d = (uint64_t{w} << 32) | data_word(data, i + 4);
            if (nan64(d)) keys.insert(nan_key(d));
        }
    }
}
bool nan_ambiguous(const Inputs& in, const State& ref) {
    std::set<uint64_t> keys;
    nan_keys(keys, in.fpr, in.data);
    nan_keys(keys, ref.cpu.fpr, ref.data);
    return keys.size() >= 2;
}
uint64_t g_nan_ambiguous = 0;

bool is_snan32(uint32_t w) { return (w & 0x7F800000u) == 0x7F800000u && (w & 0x007FFFFFu) != 0 && (w & 0x00400000u) == 0; }

// Equal, or different only in data words where the interpreter holds the quieted form of the signalling NaN the
// block kept (the documented exception). Returns false on any other difference; counts the excepted words.
bool same(const State& got, const State& ref, uint64_t& snan_words, bool ambiguous) {
    const auto& a = got.cpu;
    const auto& b = ref.cpu;
    uint64_t nan_pairs = 0;  // values that differ between two NaNs (ambiguous runs)
    for (int r = 0; r < 32; ++r)
        for (int l = 0; l < 2; ++l) {
            const uint64_t x = a.fpr[r][l], y = b.fpr[r][l];
            if (x == y) continue;
            if (!(ambiguous && nan64(x) && nan64(y))) return false;
            ++nan_pairs;
        }
    if (!(a.pc == b.pc && a.instruction_count == b.instruction_count && a.gpr == b.gpr &&
          a.cr == b.cr && a.xer == b.xer && a.lr == b.lr && a.ctr == b.ctr && a.gqr == b.gqr && got.fresh == ref.fresh &&
          got.faulted == ref.faulted && (!got.faulted || (got.fault_pc == ref.fault_pc && got.fault_address == ref.fault_address))))
        return false;
    uint64_t excepted = 0;
    for (size_t i = 0; i < kDataSize; i += 4) {
        uint32_t x, y;
        std::memcpy(&x, got.data.data() + i, 4);
        std::memcpy(&y, ref.data.data() + i, 4);
        if (x == y) continue;
        x = __builtin_bswap32(x);  // data holds big-endian words
        y = __builtin_bswap32(y);
        if (is_snan32(x) && y == (x | 0x00400000u)) {
            ++excepted;
            continue;
        }
        // NaN-ambiguous run: two NaN singles, or a word of two NaN doubles.
        if (ambiguous) {
            const size_t pair = i & ~size_t{7};
            const uint64_t dx = (uint64_t{data_word(got.data, pair)} << 32) | data_word(got.data, pair + 4);
            const uint64_t dy = (uint64_t{data_word(ref.data, pair)} << 32) | data_word(ref.data, pair + 4);
            if ((nan32(x) && nan32(y)) || (nan64(dx) && nan64(dy))) {
                ++nan_pairs;
                continue;
            }
        }
        return false;
    }
    snan_words += excepted;
    g_nan_ambiguous += nan_pairs;
    return true;
}

void dump_difference(const State& got, const State& ref) {
    std::fprintf(stderr, "  pc %08X/%08X count %llu/%llu fault %d/%d fpc %08X/%08X\n", got.cpu.pc, ref.cpu.pc,
                 static_cast<unsigned long long>(got.cpu.instruction_count),
                 static_cast<unsigned long long>(ref.cpu.instruction_count), got.faulted, ref.faulted, got.fault_pc,
                 ref.fault_pc);
    for (int r = 0; r < 32; ++r)
        for (int l = 0; l < 2; ++l)
            if (got.cpu.fpr[r][l] != ref.cpu.fpr[r][l])
                std::fprintf(stderr, "  f%d[%d] %016llX/%016llX\n", r, l,
                             static_cast<unsigned long long>(got.cpu.fpr[r][l]),
                             static_cast<unsigned long long>(ref.cpu.fpr[r][l]));
    for (int r = 0; r < 32; ++r)
        if (got.cpu.gpr[r] != ref.cpu.gpr[r]) std::fprintf(stderr, "  r%d %08X/%08X\n", r, got.cpu.gpr[r], ref.cpu.gpr[r]);
    for (int f = 0; f < 8; ++f)
        if (got.cpu.cr[f] != ref.cpu.cr[f]) std::fprintf(stderr, "  cr%d %X/%X\n", f, got.cpu.cr[f], ref.cpu.cr[f]);
    for (size_t i = 0; i < kDataSize; i += 4) {
        uint32_t x, y;
        std::memcpy(&x, got.data.data() + i, 4);
        std::memcpy(&y, ref.data.data() + i, 4);
        if (x != y) std::fprintf(stderr, "  data+%03zX %08X/%08X\n", i, __builtin_bswap32(x), __builtin_bswap32(y));
    }
}

uint64_t bails() { return nwii::runtime::fault::stats().bails; }

void test_execution() {
    const auto all = cases();
    test::require(fpr_table_size == all.size(), "fixture table covers every case");
    size_t runs = 0;
    uint64_t snan[2] = {0, 0};
    uint64_t dirty_bails = 0;
    const char* flavours[2] = {"leaf", "leaf fpr-local"};
    for (size_t i = 0; i < all.size(); ++i) {
        const size_t length = block(all[i], i).size();
        for (const Scenario scenario : {kNone, kFormUnmapped, kProbeUnmapped, kProbeFresh, kFormFresh}) {
            for (int variant = 0; variant < 4; ++variant) {
                for (int repeat = 0; repeat < 6; ++repeat) {
                    const Inputs in = make_inputs(variant, i);
                    const State reference = interpret(in, i, scenario, length);
                    const std::string where = std::string(all[i].name) + " variant " + std::to_string(variant) +
                                              " scenario " + std::to_string(scenario) + " repeat " + std::to_string(repeat);
                    const bool ambiguous = nan_ambiguous(in, reference);
                    for (int f = 0; f < 2; ++f) {
                        const uint64_t before = bails();
                        const State got = native(fpr_table[i][f], in, i, scenario, length);
                        if (!same(got, reference, snan[f], ambiguous)) {
                            std::fprintf(stderr, "%s %s differs from the interpreter:\n", flavours[f], where.c_str());
                            dump_difference(got, reference);
                            for (uint32_t o = 0x400; o < 0x440; o += 4) {
                                uint32_t w;
                                std::memcpy(&w, in.data.data() + o, 4);
                                std::fprintf(stderr, "  in data+%03X %08X\n", o, __builtin_bswap32(w));
                            }
                            for (int r = 0; r < 32; ++r)
                                std::fprintf(stderr, "  in f%d %016llX %016llX\n", r,
                                             static_cast<unsigned long long>(in.fpr[r][0]),
                                             static_cast<unsigned long long>(in.fpr[r][1]));
                        }
                        test::require(same(got, reference, snan[f], ambiguous),
                                      std::string(flavours[f]) + " equals the interpreter: " + where);
                        if (f == 1 && (scenario == kProbeUnmapped || scenario == kProbeFresh) && bails() > before)
                            ++dirty_bails;
                        ++runs;
                    }
                }
            }
        }
    }
    const auto stats = nwii::runtime::fault::stats();
    std::printf("fpr_local_test: %zu cases, %zu block runs equal the interpreter; %llu bails continued by the executor, "
                "%llu of them fpr-local bails at the probe (all FP results dirty); signalling-NaN copies kept: "
                "leaf %llu, fpr-local %llu words; values differing between two NaNs in NaN-ambiguous runs %llu\n",
                all.size(), runs, static_cast<unsigned long long>(g_continued), static_cast<unsigned long long>(dirty_bails),
                static_cast<unsigned long long>(snan[0] / 2), static_cast<unsigned long long>(snan[1] / 2),
                static_cast<unsigned long long>(g_nan_ambiguous / 2));
    test::require(stats.misses == 0, "no abort outside the table");
    test::require(stats.leaf && stats.bails > 0 && stats.bails == g_continued, "every leaf bail was continued by the executor");
    test::require(dirty_bails >= all.size() * 2, "fpr-local blocks bailed with dirty FPRs");
}
// The chained pair through the executor (pinned entries, direct chain): A's dirty FPRs must reach the context
// before the tail call (NWII_PIN_PASS), B's at its exit or bail.
void test_chain() {
    const size_t n = cases().size();
    const uint32_t a = chain_a(n), b = chain_b(n);
    const size_t length = chain_words_a(n).size() + chain_words_b(n).size();
    size_t runs = 0, chained = 0;
    uint64_t snan = 0;
    for (const Scenario scenario : {kNone, kProbeUnmapped, kProbeFresh}) {
        for (int variant = 0; variant < 4; ++variant) {
            for (int repeat = 0; repeat < 8; ++repeat) {
                const Inputs in = make_inputs(variant, n);
                State reference;
                {
                    const uint32_t fresh = scenario == kProbeFresh ? take_fresh() : 0;
                    load(reference, in, n, scenario, fresh);
                    reference.cpu.pc = a;
                    Executor executor(image());
                    const auto slice = executor.run_slice(reference.cpu, reference.cpu.instruction_count + length);
                    if (slice.terminal && slice.terminal->category == nwii::runtime::StopCategory::guest_fault) {
                        reference.faulted = true;
                        reference.fault_pc = slice.terminal->pc;
                        reference.fault_address = slice.terminal->fault_address;
                    }
                    save(reference, scenario, fresh);
                    if (reference.faulted && scenario == kProbeFresh) reference.fault_address -= fresh - 0xF0000000u;
                }
                const bool ambiguous = nan_ambiguous(in, reference);
                for (int f = 0; f < 2; ++f) {
                    State got;
                    const uint32_t fresh = scenario == kProbeFresh ? take_fresh() : 0;
                    load(got, in, n, scenario, fresh);
                    got.cpu.pc = a;
                    Executor executor(image());
                    executor.set_native_chain(2);
                    executor.set_pinned_entry(true);
                    nwii::runtime::set_block_chain(true);
                    executor.register_native_pinned(a, chain_words_a(n).size(), chain_entry[f][0], chain_entry[f][0],
                                                    chain_pinned[f][0]);
                    executor.register_native_pinned(b, chain_words_b(n).size(), chain_entry[f][1], chain_entry[f][1],
                                                    chain_pinned[f][1]);
                    const auto slice = executor.run_slice(got.cpu, got.cpu.instruction_count + length);
                    nwii::runtime::set_block_chain(false);
                    if (slice.terminal && slice.terminal->category == nwii::runtime::StopCategory::guest_fault) {
                        got.faulted = true;
                        got.fault_pc = slice.terminal->pc;
                        got.fault_address = slice.terminal->fault_address;
                    }
                    save(got, scenario, fresh);
                    if (got.faulted && scenario == kProbeFresh) got.fault_address -= fresh - 0xF0000000u;
                    const std::string where = std::string(f ? "fpr-local" : "leaf") + " chain variant " +
                                              std::to_string(variant) + " scenario " + std::to_string(scenario);
                    if (!same(got, reference, snan, ambiguous)) {
                        std::fprintf(stderr, "%s differs from the interpreter:\n", where.c_str());
                        dump_difference(got, reference);
                    }
                    test::require(same(got, reference, snan, ambiguous), where + " equals the interpreter");
                    // Variant 3 (quantized GQR0): A's psq leaves at its helper arm, the interpreter goes on.
                    if (scenario == kNone && variant != 3 && executor.native_dispatch_count() == 1) ++chained;
                    ++runs;
                }
            }
        }
    }
    std::printf("fpr_local_test: chained pair: %zu runs equal the interpreter, %zu of them one dispatch (A tail-called B)\n",
                runs, chained);
    test::require(chained == 2 * 3 * 8, "every plain run with GQR0 unquantized chained A into B");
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
    test_chain();
    std::puts("fpr_local_test ok");
    return 0;
}

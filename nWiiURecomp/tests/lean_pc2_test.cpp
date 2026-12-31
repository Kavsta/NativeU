// nxpc2 (2026-12-23, fable-nxcg T2): --lean-pc2 runs helper-form
// instructions over a pc view (runtime/ppc_nopc.h) and writes cpu.pc only at
// block exits. This test takes every converted helper form (and a few that
// stay as emitted) and compares, for random and edge-value inputs,
//   - the interpreter (Executor, no natives),
//   - the batched --lean-pc block (the current Switch form),
//   - the --lean-pc2 block, and
//   - the --lean-pc2 block in the pinned flavour (pinned_args.h),
// in three scenarios: no fault, a fault at the form itself (memory forms;
// base register unmapped) and a fault at the load after it. pc, instruction
// count, GPRs, FPRs (bit patterns, NaN payloads included), CR, XER, LR, CTR,
// GQRs, guest memory and the fault's pc / address must be equal.
// The generator side: the fixture equals the generator output, and the text
// of a converted instruction names neither cpu.pc nor the real helper.
// Regenerate the fixture: NWIIU_REGEN_FIXTURE=1 ./lean_pc2_test, rebuild.
#include "nwiiu/analyzer/rpx.h"
#include "nwiiu/recomp/native_generator.h"
#include "nwiiu/recomp/nopc_codegen.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "test_support.h"

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GuestMemory;
using Block = void (*)(CPUContext&, GuestMemory&);

// Defined by tests/generated/lean_pc2_fixture.cpp.
extern const Block pc2_table[][3];
extern const unsigned pc2_table_size;

namespace {
constexpr uint32_t kText = 0x02400000;
constexpr uint32_t kStride = 0x40;  // one case per 64 bytes of text
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kDataSize = 0x1000;
constexpr uint32_t kUnmapped = 0x0F000000;
constexpr uint32_t kBase = kData + 0x400;  // r20 (D-form / X-form base)
constexpr uint32_t kIndex = 0x40;          // r21 (X-form index)
constexpr uint32_t kProbe = kData + 0x800; // r25 (the load after the form)

uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return (op << 26) | (rt << 21) | (ra << 16) | (static_cast<uint32_t>(d) & 0xFFFF);
}
uint32_t x_form(uint32_t rt, uint32_t ra, uint32_t rb, uint32_t xo, bool rc = false) {
    return (31u << 26) | (rt << 21) | (ra << 16) | (rb << 11) | (xo << 1) | (rc ? 1 : 0);
}
uint32_t a_form(uint32_t op, uint32_t frt, uint32_t fra, uint32_t frb, uint32_t frc, uint32_t xo5) {
    return (op << 26) | (frt << 21) | (fra << 16) | (frb << 11) | (frc << 6) | (xo5 << 1);
}
uint32_t fx_form(uint32_t op, uint32_t frt, uint32_t fra, uint32_t frb, uint32_t xo) {
    return (op << 26) | (frt << 21) | (fra << 16) | (frb << 11) | (xo << 1);
}
uint32_t spr_form(uint32_t xo, uint32_t rt, uint32_t spr) {
    const uint32_t field = ((spr & 0x1F) << 5) | (spr >> 5);
    return (31u << 26) | (rt << 21) | (field << 11) | (xo << 1);
}
uint32_t rlw(uint32_t op, uint32_t rs, uint32_t ra, uint32_t sh, uint32_t mb, uint32_t me, bool rc) {
    return (op << 26) | (rs << 21) | (ra << 16) | (sh << 11) | (mb << 6) | (me << 1) | (rc ? 1 : 0);
}
uint32_t branch(uint32_t from, uint32_t to, bool link) {
    return (18u << 26) | ((to - from) & 0x03FFFFFCu) | (link ? 1u : 0u);
}
uint32_t bc(uint32_t bo, uint32_t bi, uint32_t from, uint32_t to, bool link = false) {
    return (16u << 26) | (bo << 21) | (bi << 16) | ((to - from) & 0xFFFCu) | (link ? 1u : 0u);
}
uint32_t xl(uint32_t bo, uint32_t bi, uint32_t xo, bool link) {
    return (19u << 26) | (bo << 21) | (bi << 16) | (xo << 1) | (link ? 1u : 0u);
}

struct Case {
    const char* name;
    uint32_t word;
    bool branch;      // last instruction of its block
    bool memory;      // faults when r20 is unmapped
    bool converted;   // --lean-pc2 runs it over the pc view
};

// The non-branch cases run as {form, lwz r26,0(r25), bl +0x20}; branch cases
// as {addi r30,r30,1, form}.
std::vector<Case> cases() {
    std::vector<Case> c;
    const auto alu = [&](const char* n, uint32_t w) { c.push_back({n, w, false, false, true}); };
    const auto mem = [&](const char* n, uint32_t w) { c.push_back({n, w, false, true, true}); };
    // integer
    alu("mulli", d_form(7, 3, 4, -1234));
    alu("subfic", d_form(8, 3, 4, 77));
    alu("cmpli", d_form(10, 3 << 2, 4, 0x8000));
    alu("cmpi", d_form(11, 6 << 2, 4, -5));
    alu("addic", d_form(12, 3, 4, -1));
    alu("addic.", d_form(13, 3, 4, 1));
    alu("rlwinm", rlw(21, 4, 3, 5, 3, 28, false));
    alu("rlwinm.", rlw(21, 4, 3, 31, 0, 31, true));
    alu("rlwnm", (23u << 26) | (4u << 21) | (3u << 16) | (5u << 11) | (0u << 6) | (31u << 1));
    alu("rlwimi", rlw(20, 4, 3, 8, 16, 23, false));
    alu("andi.", d_form(28, 4, 3, 0x0F0F));
    alu("andis.", d_form(29, 4, 3, 0xF00F));
    alu("cmp", x_form(1 << 2, 4, 5, 0));
    alu("cmpl", x_form(7 << 2, 4, 5, 32));
    alu("mfcr", x_form(3, 0, 0, 19));
    alu("subf.", x_form(3, 4, 5, 40, true));
    alu("subfc", x_form(3, 4, 5, 8));
    alu("subfe", x_form(3, 4, 5, 136));
    alu("subfme", x_form(3, 4, 0, 232));
    alu("subfmeo", x_form(3, 4, 0, 744));
    alu("subfze", x_form(3, 4, 0, 200));
    alu("addze.", x_form(3, 4, 0, 202, true));
    alu("addme", x_form(3, 4, 0, 234));
    alu("adde", x_form(3, 4, 5, 138));
    alu("neg", x_form(3, 4, 0, 104));
    alu("cntlzw", x_form(4, 3, 0, 26));
    alu("and.", x_form(4, 3, 5, 28, true));
    alu("andc", x_form(4, 3, 5, 60));
    alu("nor", x_form(4, 3, 5, 124));
    alu("nand", x_form(4, 3, 5, 476));
    alu("eqv", x_form(4, 3, 5, 284));
    alu("mulhwu", x_form(3, 4, 5, 11));
    alu("mulhw", x_form(3, 4, 5, 75));
    alu("divwu", x_form(3, 4, 5, 459));
    alu("divw", x_form(3, 4, 5, 491));
    alu("divwo.", x_form(3, 4, 5, 1003, true));
    alu("mullw", x_form(3, 4, 5, 235));
    alu("add.", x_form(3, 4, 5, 266, true));
    alu("addc", x_form(3, 4, 5, 10));
    alu("slw", x_form(4, 3, 5, 24));
    alu("srw", x_form(4, 3, 5, 536));
    alu("or.", x_form(4, 3, 5, 444, true));
    alu("orc", x_form(4, 3, 5, 412));
    alu("xor", x_form(4, 3, 5, 316));
    alu("srawi.", x_form(4, 3, 7, 824, true));
    alu("sraw", x_form(4, 3, 5, 792));
    alu("extsb", x_form(4, 3, 0, 954));
    alu("extsh.", x_form(4, 3, 0, 922, true));
    alu("mflr", spr_form(339, 3, 8));
    alu("mfctr", spr_form(339, 3, 9));
    alu("mfgqr3", spr_form(339, 3, 915));
    alu("mtlr", spr_form(467, 4, 8));
    alu("mtctr", spr_form(467, 4, 9));
    alu("mtugqr6", spr_form(467, 4, 902));
    alu("crxor", xl(6, 9, 193, false) | (13u << 11));
    alu("creqv", xl(1, 2, 289, false) | (3u << 11));
    alu("isync", xl(0, 0, 150, false));
    alu("dcbf", x_form(0, 20, 21, 86));
    alu("dcbst", x_form(0, 20, 21, 54));
    // loads / stores
    c.push_back({"lwz(inline)", d_form(32, 3, 20, 8), false, true, false});
    c.push_back({"stw(inline)", d_form(36, 3, 20, 8), false, true, false});
    mem("lwzu", d_form(33, 3, 20, 8));
    mem("lbz", d_form(34, 3, 20, 3));
    mem("lbzu", d_form(35, 3, 20, 5));
    mem("stb", d_form(38, 3, 20, 7));
    mem("stbu", d_form(39, 3, 20, 9));
    mem("stwu", d_form(37, 3, 20, -8));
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
    mem("lwzx", x_form(3, 20, 21, 23));
    mem("lwzux", x_form(3, 20, 21, 55));
    mem("lwbrx", x_form(3, 20, 21, 534));
    mem("lbzx", x_form(3, 20, 21, 87));
    mem("lbzux", x_form(3, 20, 21, 119));
    mem("lhzx", x_form(3, 20, 21, 279));
    mem("lhzux", x_form(3, 20, 21, 311));
    mem("lhax", x_form(3, 20, 21, 343));
    mem("lhaux", x_form(3, 20, 21, 375));
    mem("stwx", x_form(3, 20, 21, 151));
    mem("stwux", x_form(3, 20, 21, 183));
    mem("stwbrx", x_form(3, 20, 21, 662));
    mem("stbx", x_form(3, 20, 21, 215));
    mem("stbux", x_form(3, 20, 21, 247));
    mem("sthx", x_form(3, 20, 21, 407));
    mem("sthux", x_form(3, 20, 21, 439));
    // pushmo 12-31: written out (no ppc:: helper), so --lean-pc2 keeps --lean-pc's treatment.
    c.push_back({"lhbrx", x_form(3, 20, 21, 790), false, true, false});
    c.push_back({"sthbrx", x_form(3, 20, 21, 918), false, true, false});
    mem("dcbz", x_form(0, 20, 21, 1014));
    mem("lswi", x_form(5, 20, 7, 597));
    mem("stswi", x_form(5, 20, 6, 725));
    mem("stfiwx", x_form(2, 20, 21, 983));
    mem("stfsx", x_form(2, 20, 21, 663));
    mem("stfsux", x_form(2, 20, 21, 695));
    mem("lfsx", x_form(1, 20, 21, 535));
    mem("lfsux", x_form(1, 20, 21, 567));
    mem("lfdx", x_form(1, 20, 21, 599));
    mem("lfdux", x_form(1, 20, 21, 631));
    mem("stfdx", x_form(2, 20, 21, 727));
    mem("stfdux", x_form(2, 20, 21, 759));
    // floating point (frt 1, fra 2, frb 3, frc 4)
    alu("fdivs", a_form(59, 1, 2, 3, 0, 18));
    alu("fsubs", a_form(59, 1, 2, 3, 0, 20));
    alu("fadds", a_form(59, 1, 2, 3, 0, 21));
    alu("fmuls", a_form(59, 1, 2, 0, 4, 25));
    alu("fmsubs", a_form(59, 1, 2, 3, 4, 28));
    alu("fmadds", a_form(59, 1, 2, 3, 4, 29));
    alu("fnmsubs", a_form(59, 1, 2, 3, 4, 30));
    alu("fres", fx_form(59, 1, 0, 3, 24));
    alu("fdiv", a_form(63, 1, 2, 3, 0, 18));
    alu("fsub", a_form(63, 1, 2, 3, 0, 20));
    alu("fadd", a_form(63, 1, 2, 3, 0, 21));
    alu("fmul", a_form(63, 1, 2, 0, 4, 25));
    alu("fmsub", a_form(63, 1, 2, 3, 4, 28));
    alu("fmadd", a_form(63, 1, 2, 3, 4, 29));
    alu("fnmsub", a_form(63, 1, 2, 3, 4, 30));
    alu("fsel", a_form(63, 1, 2, 3, 4, 23));
    alu("fcmpu", fx_form(63, 5 << 2, 2, 3, 0));
    alu("frsp", fx_form(63, 1, 0, 3, 12));
    alu("fctiw", fx_form(63, 1, 0, 3, 14));
    alu("fctiwz", fx_form(63, 1, 0, 3, 15));
    alu("frsqrte", fx_form(63, 1, 0, 3, 26));
    alu("fneg", fx_form(63, 1, 0, 3, 40));
    alu("fmr", fx_form(63, 1, 0, 3, 72));
    alu("fnabs", fx_form(63, 1, 0, 3, 136));
    alu("fabs", fx_form(63, 1, 0, 3, 264));
    // paired singles
    alu("ps_merge00", fx_form(4, 1, 2, 3, 528));
    alu("ps_merge01", fx_form(4, 1, 2, 3, 560));
    alu("ps_merge10", fx_form(4, 1, 2, 3, 592));
    alu("ps_merge11", fx_form(4, 1, 2, 3, 624));
    alu("ps_mr", fx_form(4, 1, 0, 3, 72));
    alu("ps_nabs", fx_form(4, 1, 0, 3, 136));
    alu("ps_abs", fx_form(4, 1, 0, 3, 264));
    alu("ps_neg", fx_form(4, 1, 0, 3, 40));
    alu("ps_res", fx_form(4, 1, 0, 3, 24));
    alu("ps_rsqrte", fx_form(4, 1, 0, 3, 26));
    alu("ps_cmpo0", fx_form(4, 2 << 2, 2, 3, 32));
    alu("ps_div", a_form(4, 1, 2, 3, 0, 18));
    alu("ps_sub", a_form(4, 1, 2, 3, 0, 20));
    alu("ps_add", a_form(4, 1, 2, 3, 0, 21));
    alu("ps_mul", a_form(4, 1, 2, 0, 4, 25));
    alu("ps_muls0", a_form(4, 1, 2, 0, 4, 12));
    alu("ps_muls1", a_form(4, 1, 2, 0, 4, 13));
    alu("ps_sum0", a_form(4, 1, 2, 3, 4, 10));
    alu("ps_sum1", a_form(4, 1, 2, 3, 4, 11));
    alu("ps_madds0", a_form(4, 1, 2, 3, 4, 14));
    alu("ps_madds1", a_form(4, 1, 2, 3, 4, 15));
    alu("ps_sel", a_form(4, 1, 2, 3, 4, 23));
    alu("ps_msub", a_form(4, 1, 2, 3, 4, 28));
    alu("ps_madd", a_form(4, 1, 2, 3, 4, 29));
    alu("ps_nmsub", a_form(4, 1, 2, 3, 4, 30));
    alu("ps_nmadd", a_form(4, 1, 2, 3, 4, 31));
    // stay as emitted (read cpu.pc for semantics, or brief 4's)
    c.push_back({"lwarx", x_form(3, 20, 21, 20), false, true, false});
    c.push_back({"stwcx.", x_form(3, 20, 21, 150, true), false, true, false});
    c.push_back({"tw", x_form(4, 3, 5, 4), false, false, false});
    c.push_back({"psq_l", (56u << 26) | (1u << 21) | (20u << 16) | 8u, false, true, false});
    c.push_back({"psq_st", (60u << 26) | (2u << 21) | (20u << 16) | (1u << 15) | 8u, false, true, false});
    // inline forms (--lean-pc's): addi / oris / ori
    c.push_back({"addi(inline)", d_form(14, 3, 4, 100), false, false, false});
    c.push_back({"oris(inline)", d_form(25, 4, 3, 0x1234), false, false, false});
    // branches (block exits)
    const auto br = [&](const char* n, uint32_t w) { c.push_back({n, w, true, false, true}); };
    br("b", 0);       // words filled in by block(): need the address
    br("bl", 0);
    br("bc.lt", 0);
    br("bc.ne.l", 0);
    br("bdnz", 0);
    br("bdz.eq", 0);
    br("bclr", xl(20, 0, 16, false));
    br("bclrl", xl(20, 0, 16, true));
    br("bnelr", xl(4, 2, 16, false));
    br("bdnzlr", xl(16, 0, 16, false));
    br("bctr", xl(20, 0, 528, false));
    br("bctrl", xl(20, 0, 528, true));
    br("beqctr", xl(12, 6, 528, false));
    return c;
}

std::vector<uint32_t> block(const Case& c, size_t index) {
    const uint32_t start = kText + static_cast<uint32_t>(index) * kStride;
    if (!c.branch)
        return {c.word, d_form(32, 26, 25, 0), branch(start + 8, start + 0x20, true)};
    const uint32_t at = start + 4;
    uint32_t word = c.word;
    const std::string n = c.name;
    if (n == "b") word = branch(at, start + 0x30, false);
    if (n == "bl") word = branch(at, start + 0x30, true);
    if (n == "bc.lt") word = bc(12, 0, at, start + 0x30);
    if (n == "bc.ne.l") word = bc(4, 6, at, start - 0x10, true);
    if (n == "bdnz") word = bc(16, 0, at, start + 0x20);
    if (n == "bdz.eq") word = bc(10, 2, at, start + 0x20);
    return {d_form(14, 30, 30, 1), word};
}

uint32_t block_start(size_t index) { return kText + static_cast<uint32_t>(index) * kStride; }

std::string generate_fixture() {
    const auto all = cases();
    std::string text;
    std::string table = "\nusing Pc2Block = void (*)(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&);\n"
                        "extern const Pc2Block pc2_table[][3] = {\n";
    for (size_t i = 0; i < all.size(); ++i) {
        const auto words = block(all[i], i);
        nwiiu::recomp::NativeBlockOptions batched;
        batched.batch_accounting = true;
        batched.lean_pc = true;
        auto pc2 = batched;
        pc2.lean_pc2 = true;
        auto pinned = pc2;
        pinned.chain = pinned.lean_guard = pinned.fast_guard = pinned.pinned_args = true;
        const std::string n = std::to_string(i);
        text += "// case " + n + ": " + all[i].name + "\n";
        text += nwiiu::recomp::generate_native_block("pc2_batched_" + n, block_start(i), words, {}, batched);
        text += nwiiu::recomp::generate_native_block("pc2_lean_" + n, block_start(i), words, {}, pc2);
        text += nwiiu::recomp::generate_native_block("pc2_pin_" + n, block_start(i), words, {}, pinned);
        table += "    {&pc2_batched_" + n + ", &pc2_lean_" + n + ", &pc2_pin_" + n + "},\n";
    }
    table += "};\nextern const unsigned pc2_table_size = " + std::to_string(all.size()) + ";\n";
    return text + table;
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    test::require(static_cast<bool>(input), "file opens: " + path.string());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// The emitted text of the instruction at `pc` inside function `name`.
std::string instruction_text(const std::string& fixture, const std::string& name, uint32_t pc) {
    const auto fn = fixture.find(" " + name + "(");
    test::require(fn != std::string::npos, "function in fixture: " + name);
    char comment[32];
    std::snprintf(comment, sizeof comment, "    // 0x%08X: ", pc);
    const auto at = fixture.find(comment, fn);
    test::require(at != std::string::npos, "instruction comment in " + name);
    auto end = fixture.find("    // 0x", at + 1);
    const auto close = fixture.find("    } catch", at);
    if (end == std::string::npos || close < end) end = close;
    return fixture.substr(at, end - at);
}

void test_generator() {
    const std::string generated = generate_fixture();
    if (std::getenv("NWIIU_REGEN_FIXTURE") != nullptr) {
        std::ofstream(NWIIU_PC2_FIXTURE_PATH, std::ios::binary) << generated;
        std::fprintf(stderr, "fixture written: rebuild and rerun\n");
        std::exit(0);
    }
    test::require(read_file(NWIIU_PC2_FIXTURE_PATH) == generated,
                  "lean-pc2 fixture matches the generator output (NWIIU_REGEN_FIXTURE=1 to refresh)");
    const auto all = cases();
    for (size_t i = 0; i < all.size(); ++i) {
        const uint32_t pc = block_start(i) + (all[i].branch ? 4 : 0);
        for (const char* flavour : {"pc2_lean_", "pc2_pin_"}) {
            const std::string body = flavour + std::to_string(i) + (std::string(flavour) == "pc2_pin_" ? "_p" : "");
            const std::string text = instruction_text(generated, body, pc);
            if (all[i].converted) {
                test::require(text.find("cpu.pc") == std::string::npos,
                              std::string("converted form names no cpu.pc: ") + all[i].name);
                const bool written_out = std::string(flavour) == "pc2_pin_" &&
                                         (std::string(all[i].name) == "lmw" || std::string(all[i].name) == "stmw");
                test::require(written_out ? text.find("memory.read32(nwii_ea") != std::string::npos ||
                                                text.find("memory.write32(nwii_ea") != std::string::npos
                                          : text.find("::nopc::") != std::string::npos,
                              std::string("converted form runs over the pc view: ") + all[i].name);
            } else {
                test::require(text.find("::nopc::") == std::string::npos,
                              std::string("unconverted form keeps its helper: ") + all[i].name);
            }
        }
    }
    // Text pieces.
    test::require(nwiiu::recomp::nopc::convert(
                      "    // 0x02000000: 0x7C64282E\n    cpu.pc = 0x02000000;\n"
                      "    nwii::runtime::ppc::lwzx(cpu, memory, 3, 4, 5);\n",
                      "0x02000000", false) ==
                      "    // 0x02000000: 0x7C64282E\n    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02000000}; "
                      "nwii::runtime::ppc::nopc::lwzx(nwii_v, memory, 3, 4, 5); }\n",
                  "convert: one helper call over the view");
    test::require(nwiiu::recomp::nopc::convert(
                      "    // 0x02000000: 0x48000010\n    cpu.pc = 0x02000000;\n"
                      "    nwii::runtime::ppc::b(cpu, 0x02000010, false);\n",
                      "0x02000000", true)
                          .find("nwii_next = nwii_v.pc; }") != std::string::npos,
                  "convert: a final branch writes the exit variable");
    test::require(nwiiu::recomp::nopc::convert(
                      "    // 0x02000000: 0x48000010\n    cpu.pc = 0x02000000;\n"
                      "    nwii::runtime::ppc::b(cpu, nwii::runtime::ppc::relocated_branch_target(memory, "
                      "0x02000000, 0x48000010, 0x02000010), false);\n",
                      "0x02000000", true)
                      .empty(),
                  "convert: relocated branches stay");
    test::require(nwiiu::recomp::nopc::convert(
                      "    // 0x02000000: 0x7C64282E\n    cpu.pc = 0x02000000;\n"
                      "    nwii::runtime::ppc::lwarx(cpu, memory, 3, 4, 5);\n",
                      "0x02000000", false)
                      .empty(),
                  "convert: lwarx stays");
    // Option off: output unchanged.
    nwiiu::recomp::NativeBlockOptions off;
    off.batch_accounting = off.lean_pc = true;
    auto on = off;
    on.lean_pc2 = true;
    const auto words = block(all[0], 0);
    test::require(nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, off).find("nopc") ==
                          std::string::npos &&
                      nwiiu::recomp::generate_native_block("x", block_start(0), words, {}, on).find("nopc") !=
                          std::string::npos,
                  "lean-pc2 only with the option");
}

// ---------------------------------------------------------------- execution

struct State {
    CPUContext cpu;
    std::array<uint8_t, kDataSize> data{};
    bool faulted{};
    uint32_t fault_pc{};
    uint32_t fault_address{};
    bool operator==(const State& o) const {
        return cpu.pc == o.cpu.pc && cpu.instruction_count == o.cpu.instruction_count &&
               cpu.gpr == o.cpu.gpr && cpu.fpr == o.cpu.fpr && cpu.cr == o.cpu.cr &&
               cpu.xer == o.cpu.xer && cpu.lr == o.cpu.lr && cpu.ctr == o.cpu.ctr &&
               cpu.gqr == o.cpu.gqr && data == o.data && faulted == o.faulted &&
               (!faulted || (fault_pc == o.fault_pc && fault_address == o.fault_address));
    }
};

uint64_t g_seed = 0x9E3779B97F4A7C15ull;
uint64_t next_random() {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return g_seed;
}

constexpr std::array<uint32_t, 10> kEdge32{0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 2, 31, 32, 0xFFFF8000, 0x00010000};
// Doubles: +-0, 1, -1.5, denormal, max, inf, -inf, qNaN with payload, sNaN,
// a float-exact value and one that rounds.
constexpr std::array<uint64_t, 12> kEdge64{
    0x0000000000000000ull, 0x8000000000000000ull, 0x3FF0000000000000ull, 0xBFF8000000000000ull,
    0x0000000000000001ull, 0x7FEFFFFFFFFFFFFFull, 0x7FF0000000000000ull, 0xFFF0000000000000ull,
    0x7FF8000000012345ull, 0x7FF0000000000777ull, 0x4009200000000000ull, 0x3FB999999999999Aull};
constexpr std::array<uint32_t, 8> kEdgeFloat{0x00000000, 0x80000000, 0x3F800000, 0x00000001,
                                             0x7F800000, 0x7FC01234, 0x7F800777, 0x4B000001};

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
    for (auto& g : in.gpr)
        g = (variant & 1) ? kEdge32[next_random() % kEdge32.size()] : static_cast<uint32_t>(next_random());
    for (auto& f : in.fpr)
        for (auto& lane : f)
            lane = (variant & 2) ? kEdge64[next_random() % kEdge64.size()] : std::bit_cast<uint64_t>(
                static_cast<double>(static_cast<int32_t>(next_random())) / 1024.0);
    for (auto& field : in.cr) field = static_cast<uint8_t>(next_random() & 0xF);
    in.xer = static_cast<uint32_t>(next_random()) & 0xE0000000u;
    // Branch targets inside the case's own text (bclr / bcctr).
    in.lr = block_start(index) + 0x30 + (static_cast<uint32_t>(next_random()) & 1);
    in.ctr = (variant & 4) ? 1 : block_start(index) + 0x20;
    in.gqr = {0, 0, 0x40004, 0x50005, 0x60006, 0x70007, 0, 0};
    for (size_t i = 0; i < in.data.size(); i += 4) {
        uint32_t word = (variant & 2) ? kEdgeFloat[next_random() % kEdgeFloat.size()]
                                      : static_cast<uint32_t>(next_random());
        std::memcpy(in.data.data() + i, &word, 4);
    }
    in.gpr[20] = kBase;
    in.gpr[21] = kIndex;
    in.gpr[25] = kProbe;
    in.gpr[6] = 6;   // stswi byte count register is the instruction's nb (6)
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
            for (int shift = 24; shift >= 0; shift -= 8)
                text.data.push_back(static_cast<uint8_t>(word >> shift));
        text.stored_size = static_cast<uint32_t>(text.data.size());
        text.decompressed_size = text.stored_size;
        rpx.sections.push_back(std::move(text));
        auto image = nwii::runtime::make_execution_image(rpx);
        image.memory.map(kData, kDataSize, {true, true, false});
        return image;
    }();
    return made;
}

void load(State& s, const Inputs& in, size_t index, uint32_t unmapped_reg) {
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
    if (unmapped_reg != 0) s.cpu.gpr[unmapped_reg] = kUnmapped;
}

void save(State& s) {
    GuestMemory& memory = image().memory;
    for (uint32_t i = 0; i < kDataSize; i += 4) {
        const uint32_t word = memory.read32(kData + i, 0);
        std::memcpy(s.data.data() + i, &word, 4);
    }
}

State interpret(const Inputs& in, size_t index, uint32_t unmapped_reg, uint32_t instructions) {
    State s;
    load(s, in, index, unmapped_reg);
    Executor executor(image());
    const auto slice = executor.run_slice(s.cpu, s.cpu.instruction_count + instructions);
    if (slice.terminal && slice.terminal->category == nwii::runtime::StopCategory::guest_fault) {
        s.faulted = true;
        s.fault_pc = slice.terminal->pc;
        s.fault_address = slice.terminal->fault_address;
    }
    save(s);
    return s;
}

State native(Block fn, const Inputs& in, size_t index, uint32_t unmapped_reg) {
    State s;
    load(s, in, index, unmapped_reg);
    try {
        fn(s.cpu, image().memory);
    } catch (const nwii::runtime::GuestFault& fault) {
        s.faulted = true;
        s.fault_pc = fault.pc;
        s.fault_address = fault.address;
    }
    save(s);
    return s;
}

void test_execution() {
    const auto all = cases();
    test::require(pc2_table_size == all.size(), "fixture table covers every case");
    size_t runs = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        const Case& c = all[i];
        const uint32_t length = c.branch ? 2 : 3;
        // unmapped register: none, the form's base (memory forms), the probe base.
        std::vector<uint32_t> scenarios{0};
        if (c.memory) scenarios.push_back(20);
        if (!c.branch) scenarios.push_back(25);
        for (const uint32_t unmapped : scenarios) {
            for (int variant = 0; variant < 8; ++variant) {
                const Inputs in = make_inputs(variant, i);
                const State reference = interpret(in, i, unmapped, length);
                const std::string where = std::string(c.name) + " variant " + std::to_string(variant) +
                                          " unmapped r" + std::to_string(unmapped);
                test::require(reference.faulted == (unmapped != 0) || std::string(c.name) == "tw" || std::string(c.name) == "stwcx.",
                              "interpreter faults exactly with an unmapped base: " + where);
                const char* flavours[3] = {"batched", "lean-pc2", "pinned lean-pc2"};
                for (int f = 0; f < 3; ++f) {
                    const State got = native(pc2_table[i][f], in, i, unmapped);
                    if (!(got == reference)) {
                        std::fprintf(stderr,
                                     "%s %s: pc %08X/%08X count %llu/%llu fault %d/%d fpc %08X/%08X\n",
                                     flavours[f], where.c_str(), got.cpu.pc, reference.cpu.pc,
                                     static_cast<unsigned long long>(got.cpu.instruction_count),
                                     static_cast<unsigned long long>(reference.cpu.instruction_count),
                                     got.faulted, reference.faulted, got.fault_pc, reference.fault_pc);
                        for (int r = 0; r < 32; ++r)
                            if (got.cpu.gpr[r] != reference.cpu.gpr[r])
                                std::fprintf(stderr, "  r%d %08X/%08X\n", r, got.cpu.gpr[r], reference.cpu.gpr[r]);
                        for (int r = 0; r < 32; ++r)
                            if (got.cpu.fpr[r] != reference.cpu.fpr[r])
                                std::fprintf(stderr, "  f%d %016llX %016llX / %016llX %016llX\n", r,
                                             static_cast<unsigned long long>(got.cpu.fpr[r][0]),
                                             static_cast<unsigned long long>(got.cpu.fpr[r][1]),
                                             static_cast<unsigned long long>(reference.cpu.fpr[r][0]),
                                             static_cast<unsigned long long>(reference.cpu.fpr[r][1]));
                    }
                    test::require(got == reference, std::string(flavours[f]) + " equals the interpreter: " + where);
                    if (got.faulted)
                        test::require(got.fault_pc != 0, "every fault carries its pc: " + where);
                    ++runs;
                }
            }
        }
    }
    std::printf("lean_pc2_test: %zu cases, %zu block runs equal the interpreter\n", all.size(), runs);
}
} // namespace

int main() {
    ::setenv("NWIIU_GMEM_FAST", "1", 1);  // the Switch memory flavour
    test_generator();
    test_execution();
    std::puts("lean_pc2_test ok");
    return 0;
}

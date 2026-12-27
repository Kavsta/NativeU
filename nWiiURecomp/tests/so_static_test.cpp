// nxleafblk --so-static / --reloc-static (fablefn rev 2 wastes 1 and 2).
//
// --so-static: blocks generated with it read XER[SO] as 0 (the re-included
// helper copies of runtime/ppc_semantics_inl.h, under NWII_SO_STATIC). The
// fixture so_static_off_fixture.cpp holds every case generated without the
// word, so_static_on_fixture.cpp the same cases with it (pinned form, and
// pinned + --lean-pc2 = the nopc helpers). Checked here:
//   - every case equals the interpreter in both fixtures, for random and edge
//     inputs with XER[SO] = 0 (the word's contract);
//   - with SO = 1 the "off" blocks still equal the interpreter and the "on"
//     blocks differ (the word really drops the read);
//   - the generator refuses --so-static when a translated block holds an OE
//     form, and the text differs from the plain one only by the define;
//   - the runtime guard: with g_so_static on, an OE form that overflows stops
//     the process (SIGABRT), and one that does not runs on.
// --reloc-static: the relocated-branch expression takes the baked target once
// g_reloc_static_ok is set; Executor::arm_static_relocations sets it only when
// every site decodes to its baked target (checked against moved and
// unchanged words).
//
// Regenerate the fixtures: NWIIU_REGEN_FIXTURE=1 ./so_static_test, then rebuild.
#include "nwiiu/analyzer/rpx.h"
#include "nwiiu/recomp/native_generator.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "test_support.h"

#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GuestMemory;
using Block = void (*)(CPUContext&, GuestMemory&);

extern const Block so_off_table[][2];
extern const Block so_on_table[][2];

namespace {
constexpr uint32_t kText = 0x02400000;
constexpr uint32_t kStride = 0x20;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kDataSize = 0x1000;

uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return (op << 26) | (rt << 21) | (ra << 16) | (static_cast<uint32_t>(d) & 0xFFFF);
}
uint32_t x_form(uint32_t rt, uint32_t ra, uint32_t rb, uint32_t xo, bool rc = false) {
    return (31u << 26) | (rt << 21) | (ra << 16) | (rb << 11) | (xo << 1) | (rc ? 1 : 0);
}
uint32_t cmp_form(uint32_t op, uint32_t bf, uint32_t ra, uint32_t imm_or_rb, uint32_t xo = 0) {
    if (op == 31) return (31u << 26) | (bf << 23) | (ra << 16) | (imm_or_rb << 11) | (xo << 1);
    return (op << 26) | (bf << 23) | (ra << 16) | (imm_or_rb & 0xFFFF);
}
// bc BO, BI, +8 (skips the next word when taken).
uint32_t bc(uint32_t bo, uint32_t bi) { return (16u << 26) | (bo << 21) | (bi << 16) | 8u; }
uint32_t rlwinm(uint32_t ra, uint32_t rs, uint32_t sh, uint32_t mb, uint32_t me, bool rc) {
    return (21u << 26) | (rs << 21) | (ra << 16) | (sh << 11) | (mb << 6) | (me << 1) | (rc ? 1 : 0);
}

struct Case {
    const char* name;
    std::vector<uint32_t> words;  // ends with the bc
};

std::vector<Case> cases() {
    return {
        {"cmpw beq", {cmp_form(31, 0, 3, 4, 0), bc(12, 2)}},
        {"cmpwi cr5 bgt", {cmp_form(11, 5, 3, 0xFFFF), bc(12, 21)}},
        {"cmplw cr7 blt", {cmp_form(31, 7, 3, 4, 32), bc(12, 28)}},
        {"cmplwi bne", {cmp_form(10, 0, 3, 0x8000), bc(4, 2)}},
        {"cmpw bso", {cmp_form(31, 0, 3, 4, 0), bc(12, 3)}},
        {"cmpwi cr1 bns", {cmp_form(11, 1, 4, 7), bc(4, 7)}},
        {"add. beq", {x_form(5, 3, 4, 266, true), bc(12, 2)}},
        {"add. bso", {x_form(5, 3, 4, 266, true), bc(12, 3)}},
        {"rlwinm. beq", {rlwinm(5, 3, 0, 29, 29, true), bc(12, 2)}},
        {"and. blt", {x_form(3, 5, 4, 28, true), bc(12, 0)}},
        {"or. bgt", {x_form(3, 5, 4, 444, true), bc(12, 1)}},
        {"subf. bso", {x_form(5, 3, 4, 40, true), bc(12, 3)}},
        {"addic. bne", {d_form(13, 5, 3, -1), bc(4, 2)}},
        {"lwarx stwcx. bne", {x_form(5, 0, 20, 20), x_form(3, 0, 20, 150, true), bc(4, 2)}},
        {"stwcx. alone bso", {x_form(3, 0, 20, 150, true), bc(12, 3)}},
    };
}

uint32_t block_start(size_t index) { return kText + static_cast<uint32_t>(index) * kStride; }

nwiiu::recomp::NativeBlockOptions options(bool so_static, bool pc2) {
    nwiiu::recomp::NativeBlockOptions o;
    o.batch_accounting = o.lean_pc = true;
    o.chain = o.lean_guard = o.fast_guard = o.pinned_args = true;
    o.lean_pc2 = pc2;
    o.so_static = so_static;
    return o;
}

std::string generate_fixture(bool so_static) {
    const auto all = cases();
    const std::string p = so_static ? "so_on_" : "so_off_";
    std::string text, table = "\nusing SoBlock = void (*)(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&);\n"
                              "extern const SoBlock " + p + "table[][2] = {\n";
    for (size_t i = 0; i < all.size(); ++i) {
        const std::string n = std::to_string(i);
        text += "// case " + n + ": " + all[i].name + "\n";
        text += nwiiu::recomp::generate_native_block(p + "pin_" + n, block_start(i), all[i].words, {},
                                                     options(so_static, false));
        text += nwiiu::recomp::generate_native_block(p + "pc2_" + n, block_start(i), all[i].words, {},
                                                     options(so_static, true));
        table += "    {&" + p + "pin_" + n + ", &" + p + "pc2_" + n + "},\n";
    }
    return text + table + "};\n";
}

std::string read_file(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void test_generator() {
    const std::string off = generate_fixture(false), on = generate_fixture(true);
    if (std::getenv("NWIIU_REGEN_FIXTURE") != nullptr) {
        std::ofstream(NWIIU_SO_OFF_FIXTURE_PATH, std::ios::binary) << off;
        std::ofstream(NWIIU_SO_ON_FIXTURE_PATH, std::ios::binary) << on;
        std::puts("fixture written: rebuild and rerun");
        std::exit(0);
    }
    test::require(read_file(NWIIU_SO_OFF_FIXTURE_PATH) == off && read_file(NWIIU_SO_ON_FIXTURE_PATH) == on,
                  "fixtures match the generator (NWIIU_REGEN_FIXTURE=1 to refresh)");
    test::require(off.find("NWII_SO_STATIC") == std::string::npos, "off: no define");
    // The word changes only the header semantics: the text is the plain text plus one define per block.
    std::string stripped = on;
    const std::string define = "#define NWII_SO_STATIC 1\n";
    size_t defines = 0;
    for (size_t at; (at = stripped.find(define)) != std::string::npos; ++defines) stripped.erase(at, define.size());
    std::string renamed = off;
    for (size_t at; (at = renamed.find("so_off_")) != std::string::npos;) renamed.replace(at, 7, "so_on_");
    test::require(stripped == renamed, "--so-static text = plain text + the define");
    test::require(defines == cases().size() * 2 && on.rfind(define, 0) == std::string::npos &&
                      on.find("// case 0: cmpw beq\n" + define) == 0,
                  "the define comes before each block's includes");
    // OE forms set SO: the generator scan refuses them.
    test::require(nwiiu::recomp::ppc_sets_so(x_form(5, 3, 4, 266) | 0x400) &&    // addo
                      nwiiu::recomp::ppc_sets_so(x_form(5, 3, 0, 104) | 0x400) &&  // nego
                      nwiiu::recomp::ppc_sets_so(x_form(5, 3, 4, 491) | 0x400) &&  // divwo
                      !nwiiu::recomp::ppc_sets_so(x_form(5, 3, 4, 266)) &&         // add
                      !nwiiu::recomp::ppc_sets_so(x_form(5, 3, 4, 444) | 0x400) && // or with bit 21 (not OE)
                      !nwiiu::recomp::ppc_sets_so(cmp_form(31, 0, 3, 4, 0)),
                  "ppc_sets_so: OE forms only");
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
        for (size_t i = 0; i < all.size(); ++i)
            for (size_t w = 0; w < all[i].words.size(); ++w) words[i * kStride / 4 + w] = all[i].words[w];
        // Two more blocks after the cases: divwo r5,r3,r4 + blr (the guard test) and the relocated branch.
        words[all.size() * kStride / 4] = x_form(5, 3, 4, 491) | 0x400;
        words[all.size() * kStride / 4 + 1] = 0x4E800020u;
        for (const uint32_t word : words)
            for (int shift = 24; shift >= 0; shift -= 8) text.data.push_back(static_cast<uint8_t>(word >> shift));
        text.stored_size = static_cast<uint32_t>(text.data.size());
        text.decompressed_size = text.stored_size;
        rpx.sections.push_back(std::move(text));
        auto image = nwii::runtime::make_execution_image(rpx);
        image.memory.map(kData, kDataSize, {true, true, false});
        return image;
    }();
    return made;
}

uint64_t g_seed = 0x2545F4914F6CDD1Dull;
uint32_t next_random() {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return static_cast<uint32_t>(g_seed);
}
constexpr std::array<uint32_t, 8> kEdge{0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x8000, 0xFFFF8000, 7};

CPUContext make_cpu(int variant, size_t index, bool so) {
    CPUContext cpu;
    for (auto& g : cpu.gpr) g = (variant & 1) ? kEdge[next_random() % kEdge.size()] : next_random();
    if (variant & 2) cpu.gpr[4] = cpu.gpr[3];  // equal operands
    cpu.gpr[20] = kData + 0x100;
    for (auto& field : cpu.cr) field = static_cast<uint8_t>(next_random() & 0xF);
    cpu.xer = (next_random() & 0x60000000u) | (so ? 0x80000000u : 0u);
    cpu.lr = block_start(index) + 0x10;
    cpu.pc = block_start(index);
    cpu.instruction_count = 1000;
    return cpu;
}

bool same(const CPUContext& a, const CPUContext& b) {
    return a.pc == b.pc && a.instruction_count == b.instruction_count && a.gpr == b.gpr && a.cr == b.cr &&
           a.xer == b.xer && a.lr == b.lr && a.ctr == b.ctr && a.reservation_valid == b.reservation_valid;
}

void reset_data() {
    for (uint32_t i = 0; i < kDataSize; i += 4) image().memory.write32(kData + i, i * 0x01010101u, 0);
}

CPUContext interpret(CPUContext cpu, size_t words) {
    reset_data();
    Executor executor(image());
    executor.run_slice(cpu, cpu.instruction_count + words);
    return cpu;
}

CPUContext native(Block fn, CPUContext cpu) {
    reset_data();
    fn(cpu, image().memory);
    return cpu;
}

void test_execution() {
    const auto all = cases();
    size_t runs = 0, so_diffs = 0;
    for (size_t i = 0; i < all.size(); ++i)
        for (int variant = 0; variant < 4; ++variant)
            for (int rep = 0; rep < 16; ++rep)
                for (const bool so : {false, true}) {
                    const CPUContext in = make_cpu(variant, i, so);
                    const CPUContext reference = interpret(in, all[i].words.size());
                    for (int f = 0; f < 2; ++f) {
                        const CPUContext off = native(so_off_table[i][f], in);
                        test::require(same(off, reference),
                                      std::string("off equals the interpreter: ") + all[i].name);
                        const CPUContext on = native(so_on_table[i][f], in);
                        if (!so)
                            test::require(same(on, reference),
                                          std::string("--so-static equals the interpreter (SO = 0): ") + all[i].name);
                        else if (!same(on, reference))
                            ++so_diffs;
                        ++runs;
                    }
                }
    test::require(so_diffs > 0, "with SO = 1 the --so-static blocks read it as 0");
    std::printf("so_static_test: %zu block runs, %zu cases, SO=1 differences under the word: %zu\n", runs,
                all.size(), so_diffs);
}

// The runtime guard, in a child: the interpreter runs divwo r5,r3,r4 with g_so_static on (divisor 0 overflows).
int guard_child(bool overflow) {
    std::fflush(stdout);
    const pid_t pid = ::fork();
    if (pid == 0) {
        ::signal(SIGABRT, SIG_DFL);
        std::freopen("/dev/null", "w", stderr);
        nwii::runtime::g_so_static = true;
        CPUContext cpu;
        cpu.pc = block_start(cases().size());
        cpu.gpr[3] = 6;
        cpu.gpr[4] = overflow ? 0u : 3u;
        cpu.lr = 0x02000000;
        cpu.instruction_count = 1000;
        Executor executor(image());
        executor.run_slice(cpu, 1001);
        ::_exit(cpu.xer >> 31 == 0 ? 0 : 3);
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFSIGNALED(status) ? -WTERMSIG(status) : WEXITSTATUS(status);
}

void test_guard() {
    test::require(guard_child(true) == -SIGABRT, "OE overflow under --so-static stops the process");
    test::require(guard_child(false) == 0, "OE without overflow runs on");
    test::require(!nwii::runtime::g_so_static, "the guard is off unless a registry arms it");
}

void test_reloc_static() {
    // The generated expression.
    const uint32_t start = block_start(cases().size() + 1);
    const std::vector<uint32_t> words{0x48000001u};  // bl +0 (relocated)
    const std::map<uint32_t, uint32_t> overrides{{start, 0x02000100u}};
    auto o = options(false, false);
    const std::string plain = nwiiu::recomp::generate_native_block("rs_plain", start, words, overrides, o);
    o.reloc_static = true;
    const std::string with = nwiiu::recomp::generate_native_block("rs_static", start, words, overrides, o);
    test::require(plain.find("g_reloc_static_ok") == std::string::npos &&
                      with.find("(nwii::runtime::g_reloc_static_ok ? 0x02000100 : nwii::runtime::pin::ppc::"
                                "relocated_branch_target(memory, ") != std::string::npos,
                  "--reloc-static: the baked target behind g_reloc_static_ok");
    // Arming: every site must decode to its target in this image.
    ExecutionImage& img = image();
    const uint32_t site = block_start(cases().size() + 1);
    img.memory.patch32(site, 0x48000001u);
    Executor executor(img);
    const nwii::runtime::RelocSite good[] = {{site, 0x48000001u, 0x02000100u}};  // word unchanged: baked target
    test::require(executor.arm_static_relocations(good) && nwii::runtime::g_reloc_static_ok, "matching sites arm");
    img.memory.patch32(site, 0x48000101u);  // relocated to site + 0x100, not the baked target
    test::require(!executor.arm_static_relocations(good) && !nwii::runtime::g_reloc_static_ok,
                  "a differing site disarms");
    const nwii::runtime::RelocSite moved[] = {{site, 0x48000001u, site + 0x100}};
    test::require(executor.arm_static_relocations(moved) && nwii::runtime::g_reloc_static_ok,
                  "a site relocated to its baked target arms");
    test::require(executor.arm_static_relocations({}) && nwii::runtime::g_reloc_static_ok, "no sites arm");
    nwii::runtime::g_reloc_static_ok = false;
    img.memory.patch32(site, 0x60000000u);
}
} // namespace

int main() {
    ::setenv("NWIIU_GMEM_FAST", "1", 1);
    test_generator();
    test_execution();
    test_guard();
    test_reloc_static();
    std::puts("so_static_test ok");
    return 0;
}

// map60 2026-12-22: runtime guest code patches (runtime/code_patch.h) on
// synthetic code: parse / gate, all-or-nothing install with the instruction
// check, the patch guard + interpreter taking over a recompiled block, and the
// save-state helpers (original words for capture and the layout hash).
#include "runtime/code_patch.h"
#include "runtime/executor.h"
#include "runtime/patch_guard.h"
#include "test_support.h"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace {
namespace cp = nwii::runtime::code_patch;
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GuestMemory;

constexpr uint32_t kCode = 0x02000000;

// A frame-rate mode switch shaped like the game's (cmplwi r3,1; blt 60-fps path;
// else 30-fps path): r4 = 1 means "30 fps path ran", r4 = 0 "60 fps path ran".
//   +00 cmplwi r3,1         28030001
//   +04 blt +0x10 (-> +14)  41800010   <- patched to `b +0x10` (48000010)
//   +08 li r4,1             38800001
//   +0C li r5,30            38A0001E
//   +10 b +8 (-> +18)       48000008
//   +14 li r4,0             38800000
//   +18 (end)               60000000
const std::vector<uint32_t> kWords = {0x28030001, 0x41800010, 0x38800001, 0x38A0001E,
                                      0x48000008, 0x38800000, 0x60000000, 0x60000000,
                                      0x60000000, 0x60000000, 0x60000000};
constexpr uint32_t kBlt = kCode + 4;
constexpr uint32_t kOld = 0x41800010;
constexpr uint32_t kNew = 0x48000010;

ExecutionImage make_image() {
    ExecutionImage image;
    std::vector<uint8_t> bytes;
    for (const uint32_t w : kWords) {
        bytes.push_back(static_cast<uint8_t>(w >> 24));
        bytes.push_back(static_cast<uint8_t>(w >> 16));
        bytes.push_back(static_cast<uint8_t>(w >> 8));
        bytes.push_back(static_cast<uint8_t>(w));
    }
    bytes.resize(0x1000, 0);
    image.memory.map(kCode, 0x1000, {true, false, true}, bytes);  // read-only code
    return image;
}

int g_native_runs = 0;
// The recompiled block as the generator emits it: patch-guard test at entry,
// then the ORIGINAL instruction words baked in (the whole switch here).
void baked_block(CPUContext& cpu, GuestMemory&) {
    if (nwii::runtime::range_has_patch(kCode, 5)) return;  // refuse -> interpreter
    ++g_native_runs;
    if (cpu.gpr[3] < 1) {
        cpu.gpr[4] = 0;
        cpu.instruction_count += 3;
    } else {
        cpu.gpr[4] = 1;
        cpu.gpr[5] = 30;
        cpu.instruction_count += 5;
    }
    cpu.pc = kCode + 0x18;
}

void test_parse() {
    const auto p = cp::parse("MAP60", "02B38D7C:41800020>48000020");
    test::require(p.name == "map60" && p.words.size() == 1 && p.words[0].address == 0x02B38D7C &&
                      p.words[0].old_word == 0x41800020 && p.words[0].new_word == 0x48000020,
                  "single word row");
    const auto m = cp::parse("x", "\" 10:1>2 ; 14 : 3 > 4,\"");
    test::require(m.words.size() == 2 && m.words[1].address == 0x14 && m.words[1].new_word == 4,
                  "list, spaces, quotes");
    test::require_throws([] { cp::parse("x", "02B38D7E:1>2"); }, "word aligned", "odd address");
    test::require_throws([] { cp::parse("x", "10:1"); }, "expected ADDR:OLD>NEW", "missing new");
    test::require_throws([] { cp::parse("x", "10:1G>2"); }, "bad hex", "bad hex");
    test::require_throws([] { cp::parse("x", ""); }, "no words", "empty");
    test::require_throws([] { cp::parse("x", "10:1>2;10:3>4"); }, "duplicate", "duplicate");
}

void test_gate() {
    test::require(!cp::enabled_in(nullptr, nullptr, "map60"), "unset = off");
    test::require(!cp::enabled_in("0", nullptr, "map60") && !cp::enabled_in("", nullptr, "map60"),
                  "0 / empty = off");
    test::require(cp::enabled_in("1", nullptr, "map60"), "own word");
    test::require(cp::enabled_in(nullptr, "foo, MAP60", "map60"), "list, case");
    test::require(cp::enabled_in(nullptr, "all", "map60"), "all");
    test::require(!cp::enabled_in(nullptr, "map6,map600", "map60"), "no prefix match");
}

void test_install_and_interpreter() {
    cp::reset_for_tests();
    auto image = make_image();
    Executor executor(image);
    executor.register_native(kCode, 5, &baked_block, &baked_block);
    auto run = [&](uint32_t r3, uint64_t budget) {
        CPUContext cpu;
        cpu.pc = kCode;
        cpu.gpr[3] = r3;
        cpu.gpr[4] = 0xFF;
        executor.run(cpu, budget);
        test::require(cpu.instruction_count == budget, "budget used (no spin on a refused block)");
        return cpu.gpr[4];
    };
    g_native_runs = 0;
    test::require(run(1, 5) == 1 && g_native_runs == 1, "unpatched: recompiled 30 fps path");
    test::require(run(0, 3) == 0, "unpatched mode 0: 60 fps path");

    // Wrong expected word (other version): nothing written, nothing published.
    test::require(!cp::install(image.memory, cp::parse("other", "02000004:41800020>48000020")),
                  "mismatch not installed");
    test::require(image.memory.read32(kBlt, 0) == kOld && cp::installed().empty() &&
                      !nwii::runtime::range_has_patch(kCode, 5),
                  "mismatch leaves memory and guard alone");
    // All-or-nothing: second word wrong -> first not written either.
    test::require(!cp::install(image.memory, cp::parse("two", "02000004:41800010>48000010;02000008:0>1")),
                  "partial mismatch not installed");
    test::require(image.memory.read32(kBlt, 0) == kOld, "partial mismatch writes nothing");
    test::require(!cp::install(image.memory, cp::parse("unmapped", "03000000:0>1")), "unmapped");

    test::require(cp::install(image.memory, cp::parse("map60", "02000004:41800010>48000010")),
                  "installs on read-only code");
    test::require(image.memory.read32(kBlt, 0) == kNew && nwii::runtime::range_has_patch(kCode, 5) &&
                      !nwii::runtime::range_has_patch(kCode + 0x100, 4),
                  "word written, block covered, others not");
    test::require(!cp::install(image.memory, cp::parse("again", "02000004:48000010>41800010")),
                  "an address is patched once");
    const int before = g_native_runs;
    // Budget >= the block's 5 instructions, so the executor does try the
    // recompiled block: it must fall back to the interpreter, not re-dispatch
    // the refusing block forever (the P1_on hang).
    test::require(run(1, 6) == 0, "patched: request for 30 fps takes the 60 fps path");
    test::require(g_native_runs == before, "the recompiled block refused (interpreter ran)");
    test::require(run(0, 6) == 0, "patched mode 0 unchanged");

    // Save-state helpers.
    {
        const cp::Unapplied original(image.memory);
        test::require(image.memory.read32(kBlt, 0) == kOld, "Unapplied: original word in scope");
    }
    test::require(image.memory.read32(kBlt, 0) == kNew, "Unapplied: patch back after scope");
    std::vector<uint8_t> page(0x1000, 0);
    page[4] = 0x48; page[5] = 0x00; page[6] = 0x00; page[7] = 0x10;
    cp::restore_original(kCode, page.data());
    test::require(page[4] == 0x41 && page[5] == 0x80 && page[7] == 0x10,
                  "layout hash sees the original word");
    std::vector<uint8_t> other(0x1000, 0);
    cp::restore_original(kCode + 0x1000, other.data());
    test::require(other[4] == 0, "other pages untouched");
    // A restored state (original word) gets the patch back.
    image.memory.patch32(kBlt, kOld);
    cp::reapply(image.memory);
    test::require(image.memory.read32(kBlt, 0) == kNew, "reapply after restore");
    cp::reset_for_tests();
    test::require(!nwii::runtime::range_has_patch(kCode, 5), "reset clears the guard");
}

void test_install_from_env() {
    cp::reset_for_tests();
    auto image = make_image();
    ::setenv("NWIIU_CODE_PATCH_TESTMAP", "02000004:41800010>48000010", 1);
    ::unsetenv("NWIIU_TESTMAP");
    ::unsetenv("NWIIU_CODE_PATCHES");
    test::require(cp::install_from_env(image.memory) == 0 && image.memory.read32(kBlt, 0) == kOld,
                  "row alone (title profile) installs nothing");
    ::setenv("NWIIU_TESTMAP", "0", 1);
    test::require(cp::install_from_env(image.memory) == 0, "=0 off");
    ::setenv("NWIIU_TESTMAP", "1", 1);
    test::require(cp::install_from_env(image.memory) == 1 && image.memory.read32(kBlt, 0) == kNew,
                  "NWIIU_<NAME>=1 installs");
    cp::reset_for_tests();
    auto image2 = make_image();
    ::unsetenv("NWIIU_TESTMAP");
    ::setenv("NWIIU_CODE_PATCHES", "testmap", 1);
    test::require(cp::install_from_env(image2.memory) == 1, "NWIIU_CODE_PATCHES list installs");
    cp::reset_for_tests();
    auto image3 = make_image();
    ::setenv("NWIIU_CODE_PATCH_TESTMAP", "bogus", 1);
    test::require(cp::install_from_env(image3.memory) == 0, "malformed row skipped, no throw");
    ::unsetenv("NWIIU_CODE_PATCH_TESTMAP");
    ::unsetenv("NWIIU_CODE_PATCHES");
    cp::reset_for_tests();
}

// asa-trap-1231: the former ASA row (a blr over GameManager.CollectResourceUsageData). asa-gcctx-1231 fixed the cause
// (the guest OSContext is now published, so Mono's GC scans other threads' stacks) and the title config no longer
// carries the row. The row shape is still checked: it parses, installs over the game's two words (mflr r0 and the stwu
// guard), leaves a blr that returns to the caller without running the body, and installs nothing when the guard differs.
void test_asa_resource_log_row() {
    constexpr uint32_t kEntry = 0x040DEBF0;
    std::ifstream file(NWIIU_REPO_CONFIGS "/asa-eu-v18.toml");
    std::string line;
    bool row = false;
    while (std::getline(file, line))
        if (line.starts_with("NWIIU_CODE_PATCH_ASARESLOG") || line.starts_with("NWIIU_ASARESLOG")) row = true;
    test::require(file.eof() && !row, "the title config no longer carries the workaround row");
    const std::string spec = "\"040DEBF0:7C0802A6>4E800020;040DEBF8:9421FF40>9421FF40\"";
    const auto patch = cp::parse("asareslog", spec);
    test::require(patch.words.size() == 2 && patch.words[0].address == kEntry, "two words from the entry");

    // entry: mflr r0; stw r0,4(r1); stwu r1,-192(r1); li r5,7 (the body); ... blr
    const std::vector<uint32_t> words = {0x7C0802A6, 0x90010004, 0x9421FF40, 0x38A00007, 0x4E800020};
    auto build = [&](uint32_t guard) {
        ExecutionImage image;
        std::vector<uint8_t> bytes;
        for (size_t i = 0; i < words.size(); ++i) {
            const uint32_t w = i == 2 ? guard : words[i];
            for (int shift = 24; shift >= 0; shift -= 8) bytes.push_back(static_cast<uint8_t>(w >> shift));
        }
        bytes.resize(0x1000, 0);
        image.memory.map(kEntry & ~0xFFFu, 0x1000, {true, false, true}, [&] {
            std::vector<uint8_t> page(0x1000, 0);
            std::copy(bytes.begin(), bytes.begin() + 20, page.begin() + (kEntry & 0xFFF));
            return page;
        }());
        return image;
    };

    cp::reset_for_tests();
    auto other = build(0x9421FFC0);
    test::require(!cp::install(other.memory, patch), "another build: not installed");
    test::require(other.memory.read32(kEntry, 0) == 0x7C0802A6, "another build: entry untouched");

    cp::reset_for_tests();
    auto image = build(0x9421FF40);
    test::require(cp::install(image.memory, patch), "installs on the game's words");
    test::require(image.memory.read32(kEntry, 0) == 0x4E800020, "entry is blr");
    Executor executor(image);
    CPUContext cpu;
    cpu.pc = kEntry;
    cpu.lr = kEntry + 0x10;  // a caller: lands on the trailing blr
    cpu.gpr[1] = 0x1000;
    cpu.gpr[5] = 0;
    executor.run(cpu, 1);
    test::require(cpu.pc == kEntry + 0x10 && cpu.gpr[5] == 0 && cpu.gpr[1] == 0x1000,
                  "returns to the caller: no body, no stack frame");
    cp::reset_for_tests();
}

}  // namespace

int main() {
    test_parse();
    test_gate();
    test_install_and_interpreter();
    test_install_from_env();
    test_asa_resource_log_row();
    return 0;
}

// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base port, licence TBD by USER) ported from NativeU nu/nx-a57 platform/switch/tests/nx_code_blocks_test.cpp (ours).
// a57 (2026-12-28): nx/code_blocks.h (NWIIU_NX_CODE_BLOCKS word, plan / address math, fallback reasons, the stub's
// control flow) and the asm stub's svc sequence in src/nx_code_blocks.cpp. Synthetic data only.
#include "yexp/yexp_code_blocks.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {
int g_failures = 0, g_checks = 0;
void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}
namespace cb = yexp::codeblocks;
constexpr uint64_t MiB = 1ull << 20;

void test_word() {
    check(cb::parse_word(nullptr, nullptr).mode == cb::Mode::off, "unset = off");
    check(cb::parse_word("", nullptr).mode == cb::Mode::off, "empty = off");
    check(cb::parse_word("0", nullptr).mode == cb::Mode::off && !cb::parse_word("0", nullptr).bad, "0 = off, not bad");
    check(cb::parse_word("off", nullptr).mode == cb::Mode::off, "off");
    check(cb::parse_word("1", nullptr).mode == cb::Mode::all, "1 = all");
    check(cb::parse_word("on", nullptr).mode == cb::Mode::all, "on = all");
    check(cb::parse_word("all", nullptr).mode == cb::Mode::all, "all");
    check(cb::parse_word("hot", nullptr).mode == cb::Mode::hot, "hot");
    check(cb::parse_word("selftest", nullptr).mode == cb::Mode::selftest, "selftest");
    const auto bad = cb::parse_word("yes", nullptr);
    check(bad.mode == cb::Mode::off && bad.bad, "unknown word = off + bad");
    check(cb::parse_word("2", nullptr).bad, "2 is not a word");
    check(cb::parse_word("1", nullptr).max_bytes == 64 * MiB, "default max 64 MiB");
    check(cb::parse_word("1", "24").max_bytes == 24 * MiB, "max 24");
    check(cb::parse_word("1", "1024").max_bytes == 1024 * MiB, "max 1024 accepted");
    check(cb::parse_word("1", "1025").max_bytes == 64 * MiB, "max above 1024 ignored");
    check(cb::parse_word("1", "0").max_bytes == 64 * MiB, "max 0 ignored");
    check(cb::parse_word("1", "12x").max_bytes == 64 * MiB, "max junk ignored");
    check(cb::parse_word("1", "").max_bytes == 64 * MiB, "max empty ignored");
    check(std::strcmp(cb::mode_name(cb::Mode::all), "1") == 0 && std::strcmp(cb::mode_name(cb::Mode::hot), "hot") == 0 &&
              std::strcmp(cb::mode_name(cb::Mode::off), "off") == 0 &&
              std::strcmp(cb::mode_name(cb::Mode::selftest), "selftest") == 0,
          "mode names");
}

// hbloader-like inputs: text at a random page-aligned code address, the runtime block ends 18.4 MB in, the loader's copy
// at the 2 MiB-aligned heap start, borrowed and covering the whole NRO.
cb::Inputs good() {
    cb::Inputs in;
    in.have_proc = true;
    in.text_va = 0x0000000823456000ull;  // 0x56000 past a 2 MiB boundary
    in.text = {in.text_va, 410 * MiB, cb::kTypeModuleCodeStatic, cb::kPermRx, 0};
    in.hot_end = in.text_va + 0x1265cd8;
    in.heap_base = 0x0000002000000000ull;
    in.heap_first = {in.heap_base, 470 * MiB, 0x05, 0, cb::kAttrBorrowed};
    in.max_bytes = 32 * MiB;
    return in;
}

void test_plan_ok() {
    const cb::Inputs in = good();
    const cb::Plan p = cb::plan(in);
    check(p.ok, "plan ok");
    check(p.va == in.text_va, "va = text start");
    const uint64_t end = cb::align_up(in.hot_end, cb::kBlock);
    check(end % cb::kBlock == 0 && end >= in.hot_end && end - in.hot_end < cb::kBlock, "end = next 2 MiB at/after hot_end");
    check(p.size == end - in.text_va, "size = end - va");
    check(p.size % cb::kPage == 0, "size whole pages");
    check(p.old_src == in.heap_base, "old source = heap start (text offset 0)");
    check(p.lead == 0x56000, "lead = va mod 2 MiB");
    check(p.alloc_bytes == p.lead + p.size + cb::kPage, "alloc = lead + size + guard page");
    check(p.first_block == 0x0000000823600000ull, "first whole block");
    check(p.blocks == (end - p.first_block) / cb::kBlock && p.blocks == 9, "9 whole blocks");
    check(p.pages_4k == p.size / 4096, "4 KiB pages");
    check(p.hot_bytes == 0x1265cd8, "hot bytes");
    // the copy lines up with va modulo 2 MiB for any 2 MiB-aligned allocation
    for (uint64_t raw : {0x0000002100000000ull, 0x0000002100200000ull, 0x00000021fe000000ull}) {
        const uint64_t copy = cb::copy_address(p, raw);
        check(cb::copy_in_line(p, copy), "copy in line with va");
        check(copy == raw + 0x56000, "copy = raw + lead");
        check(copy + p.size <= raw + p.alloc_bytes - cb::kPage, "copy + guard page inside the allocation");
        check((copy + (p.first_block - p.va)) % cb::kBlock == 0, "first block's copy 2 MiB aligned");
    }
    check(!cb::copy_in_line(p, 0x0000002100000000ull), "unshifted allocation is not in line");
    check(!cb::copy_in_line(p, 0x0000002100001000ull + 0x56000), "off by a page is not in line");
}

// (fork) mode 1: the whole text segment (~46 MB, hot_end = text end, not 2 MiB aligned at its end)
void test_plan_whole_text() {
    cb::Inputs in = good();
    in.text = {in.text_va, 0x2d96000, cb::kTypeModuleCodeStatic, cb::kPermRx, 0};  // the fork's .text + .init/.fini, paged
    in.hot_end = in.text.end();
    in.heap_first = {in.heap_base, 0x3a50000, 0x05, 0, cb::kAttrBorrowed};
    in.max_bytes = cb::kDefaultMaxBytes;
    cb::Plan p = cb::plan(in);
    check(p.ok, "whole text ok under the default 64 MiB");
    check(p.size == in.text.size, "whole text: size = text size (clamped to the text end)");
    check(p.va + p.size == in.text.end(), "whole text: ends at the text end");
    check(p.first_block == 0x0000000823600000ull, "whole text: first block");
    check(p.blocks == (cb::align_down(in.text.end(), cb::kBlock) - p.first_block) / cb::kBlock && p.blocks == 21,
          "whole text: 21 whole 2 MiB blocks");
    check(p.pages_4k == 0x2d96, "whole text: was 11,670 pages");
    in.max_bytes = 32 * MiB;
    check(!cb::plan(in).ok, "whole text above a 32 MiB cap refused");
    in = good();
    in.text = {in.text_va, 0x2d96000, cb::kTypeModuleCodeStatic, cb::kPermRx, 0};
    in.hot_end = in.text.end();
    in.max_bytes = cb::kDefaultMaxBytes;
    in.heap_first = {in.heap_base, 0x2d00000, 0x05, 0, cb::kAttrBorrowed};
    check(!cb::plan(in).ok, "loader copy smaller than the whole text refused");
}

void test_plan_edges() {
    // text already 2 MiB aligned: no lead, first block = va
    cb::Inputs in = good();
    in.text_va = 0x0000000823400000ull;
    in.text.addr = in.text_va;
    in.hot_end = in.text_va + 5 * MiB;
    cb::Plan p = cb::plan(in);
    check(p.ok && p.lead == 0 && p.first_block == in.text_va && p.size == 6 * MiB && p.blocks == 3, "aligned text");
    // hot_end exactly on a boundary: no extra block
    in.hot_end = in.text_va + 4 * MiB;
    p = cb::plan(in);
    check(p.ok && p.size == 4 * MiB && p.blocks == 2, "hot_end on a boundary");
    // range clamped at the text end (small text)
    in = good();
    in.text.size = 0x1300000;  // text ends before the 2 MiB boundary after hot_end
    p = cb::plan(in);
    check(p.ok && p.va + p.size == in.text.end(), "clamped to the text end");
    check(p.size % cb::kPage == 0, "clamped size whole pages");
    // hot_end at the very end of text
    in = good();
    in.hot_end = in.text.end();
    in.max_bytes = 1024 * MiB;
    p = cb::plan(in);
    check(p.ok && p.va + p.size == in.text.end(), "hot_end = text end");
    // exactly max_bytes is fine, one page more is not
    in = good();
    in.max_bytes = cb::align_up(in.hot_end, cb::kBlock) - in.text_va;
    check(cb::plan(in).ok, "size == max ok");
    in.max_bytes -= cb::kPage;
    check(!cb::plan(in).ok, "size > max skipped");
    // range holding exactly one whole block
    in = good();
    in.hot_end = in.text_va + (0x200000 - 0x56000) + 1;  // just past the first boundary
    p = cb::plan(in);
    check(p.ok && p.blocks == 1, "one whole block");
    // no whole block: hot_end before the first boundary
    in.hot_end = in.text_va + 0x1000;
    p = cb::plan(in);
    check(!p.ok && std::strstr(p.why, "no whole 2 MiB block"), "no whole block");
    // heap block covering exactly the range
    in = good();
    in.heap_first.size = cb::align_up(in.hot_end, cb::kBlock) - in.text_va;
    check(cb::plan(in).ok, "heap copy exactly the range");
    in.heap_first.size -= cb::kPage;
    check(!cb::plan(in).ok, "heap copy one page short");
    // heap block starting before heap_base but covering
    in = good();
    in.heap_first.addr = in.heap_base - cb::kPage;
    check(cb::plan(in).ok && cb::plan(in).old_src == in.heap_base, "heap block from before heap_base: source = heap_base");
    in.heap_first.addr = in.heap_base + cb::kPage;
    check(!cb::plan(in).ok, "heap block starting after heap_base");
}

void test_plan_skips() {
    struct Case {
        const char* name;
        void (*edit)(cb::Inputs&);
        const char* why;
    };
    const Case cases[] = {
        {"text va 0", [](cb::Inputs& i) { i.text_va = 0; }, "not page aligned"},
        {"text va unaligned", [](cb::Inputs& i) { i.text_va += 8; i.text.addr = i.text_va; }, "not page aligned"},
        {"text block elsewhere", [](cb::Inputs& i) { i.text.addr -= cb::kPage; }, "does not start at crt0"},
        {"text block after crt0", [](cb::Inputs& i) { i.text.addr += cb::kPage; }, "does not start at crt0"},
        {"text X only", [](cb::Inputs& i) { i.text.perm = cb::kPermX; }, "not R-X"},
        {"text size 0", [](cb::Inputs& i) { i.text.size = 0; }, "does not start at crt0"},
        {"text not X", [](cb::Inputs& i) { i.text.perm = cb::kPermR; }, "not R-X"},
        {"text RWX", [](cb::Inputs& i) { i.text.perm = cb::kPermRx | cb::kPermW; }, "not R-X"},
        {"Ryujinx / ExeFS text", [](cb::Inputs& i) { i.text.type = cb::kTypeCodeStatic; }, "not mapped by a loader"},
        {"no proc", [](cb::Inputs& i) { i.have_proc = false; }, "no own process handle"},
        {"hot_end before text", [](cb::Inputs& i) { i.hot_end = i.text_va - 4; }, "outside the text"},
        {"hot_end at text start", [](cb::Inputs& i) { i.hot_end = i.text_va; }, "outside the text"},
        {"hot_end past text", [](cb::Inputs& i) { i.hot_end = i.text.end() + 4; }, "outside the text"},
        {"marker far (no order file)", [](cb::Inputs& i) { i.hot_end = i.text_va + 300 * MiB; }, "MAX_MB"},
        {"no heap", [](cb::Inputs& i) { i.heap_base = 0; }, "no heap region"},
        {"heap not borrowed", [](cb::Inputs& i) { i.heap_first.attr = 0; }, "not borrowed"},
        {"heap copy small", [](cb::Inputs& i) { i.heap_first.size = 4 * MiB; }, "smaller than"},
    };
    for (const Case& c : cases) {
        cb::Inputs in = good();
        c.edit(in);
        const cb::Plan p = cb::plan(in);
        char what[160];
        std::snprintf(what, sizeof what, "skip: %s (got '%s')", c.name, p.why);
        check(!p.ok && std::strstr(p.why, c.why) != nullptr, what);
        check(p.size == 0 && p.va == 0, "skip plan carries no range");
    }
    // the module-code mutable type is accepted as well as hbloader's static one
    cb::Inputs in = good();
    in.text.type = cb::kTypeModuleCodeMutable;
    check(cb::plan(in).ok, "ModuleCodeMutable accepted");
    // the reason value names the offending number
    in = good();
    in.text.type = cb::kTypeCodeStatic;
    check(cb::plan(in).why_value == cb::kTypeCodeStatic, "why_value = type");
}

void test_swap_args() {
    const cb::Plan p = cb::plan(good());
    const uint64_t copy = 0x0000002100056000ull;
    const cb::SwapArgs in = cb::swap_in(p, 0xABCD, copy);
    const cb::SwapArgs back = cb::swap_back(p, 0xABCD, copy);
    check(in.proc == 0xABCD && in.va == p.va && in.from == p.old_src && in.to == copy && in.size == p.size &&
              in.perm == cb::kPermRx,
          "swap in: loader copy -> new copy, R-X");
    check(back.va == p.va && back.from == copy && back.to == p.old_src && back.size == p.size && back.perm == cb::kPermRx,
          "swap back: new copy -> loader copy");
}

struct Script {
    uint32_t unmap_old, map_new, perm_new, unmap_new, map_old, perm_old;
};
uint32_t run(const Script& s, std::string& calls) {
    char buf[32];
    const uint32_t rc = cb::stub_model(
        [&](char k, bool is_new) -> uint32_t {
            if (k == 'U') return is_new ? s.unmap_new : s.unmap_old;
            if (k == 'M') return is_new ? s.map_new : s.map_old;
            return is_new ? s.perm_new : s.perm_old;
        },
        buf, sizeof buf);
    calls = buf;
    return rc;
}

void test_stub_model() {
    std::string c;
    check(run({0, 0, 0, 0, 0, 0}, c) == 0 && c == "UMP", "all ok: unmap, map, perm");
    check(run({0xE01, 0, 0, 0, 0, 0}, c) == 0xE01 && c == "U", "unmap refused: nothing else");
    check(run({0, 0xE02, 0, 0, 0, 0}, c) == 0xE02 && c == "UMMP", "map refused: old back, rc = map's");
    check(run({0, 0, 0xE03, 0, 0, 0}, c) == 0xE03 && c == "UMPUMP", "perm refused: undo, old back, rc = perm's");
    check(run({0, 0, 0xE03, 0xE04, 0, 0}, c) == 0xFFFFFFFFu && c == "UMPUB", "undo unmap refused: brk");
    check(run({0, 0xE02, 0, 0, 0xE05, 0}, c) == 0xFFFFFFFFu && c == "UMMB", "old map refused: brk");
    check(run({0, 0xE02, 0, 0, 0, 0xE06}, c) == 0xFFFFFFFFu && c == "UMMPB", "old perm refused: brk");
    // a refused restore never reports success
    check(run({0, 0, 0xE03, 0, 0xE05, 0}, c) == 0xFFFFFFFFu, "perm refused then old map refused: brk");
    char tiny[2];
    cb::stub_model([](char, bool) -> uint32_t { return 0; }, tiny, sizeof tiny);
    check(tiny[1] == '\0', "call log bounded");
}

void test_lines() {
    char buf[320];
    cb::Plan skipped = cb::plan([] { auto i = good(); i.text.type = cb::kTypeCodeStatic; return i; }());
    cb::format_line(buf, sizeof buf, cb::Mode::all, skipped, 0, 0);
    check(std::strstr(buf, "left where it is (1): text not mapped by a loader") && std::strstr(buf, "(0x3)"), "skip line");
    const cb::Plan p = cb::plan(good());
    cb::format_line(buf, sizeof buf, cb::Mode::hot, p, 0xCA01, 0);
    check(std::strstr(buf, "kernel refused the swap rc=0xca01") && std::strstr(buf, "(hot)"), "refused line");
    cb::format_line(buf, sizeof buf, cb::Mode::all, p, 0, 0x2100056000ull);
    check(std::strstr(buf, "code blocks: ON (1) va 0x823456000") && std::strstr(buf, "9 x 2 MiB blocks") &&
              std::strstr(buf, "copy 0x2100056000") && std::strstr(buf, "lead 344 KiB"),
          "on line");
}

void test_selftest_verdict() {
    cb::SelfTest t{0, 0, 0xD401, 0, 0, 1, 3, 2, 3, 1};
    check(std::strcmp(cb::selftest_verdict(t, false), "pass") == 0, "selftest pass");
    cb::SelfTest j = t;
    j.v_swapped = 1, j.v_after_wrong = 1;
    check(std::strcmp(cb::selftest_verdict(j, true), "pass (stale jit)") == 0, "stale jit pass on an emulator");
    check(std::strcmp(cb::selftest_verdict(j, false), "FAIL") == 0, "stale reads on a console = FAIL");
    check(std::strcmp(cb::selftest_verdict(t, true), "pass") == 0, "real pass on an emulator");
    cb::SelfTest f = t;
    f.wrong_rc = 0;
    check(std::strcmp(cb::selftest_verdict(f, false), "FAIL") == 0, "wrong source accepted = FAIL");
    f = t, f.v_second = 3;
    check(std::strcmp(cb::selftest_verdict(f, false), "FAIL") == 0, "partial swap moved the second page = FAIL");
    f = t, f.v_back = 3;
    check(std::strcmp(cb::selftest_verdict(f, false), "FAIL") == 0, "not back = FAIL");
    f = t, f.swap_rc = 1;
    check(std::strcmp(cb::selftest_verdict(f, false), "FAIL") == 0, "swap refused = FAIL");
    f = t, f.map_rc = 1;
    check(std::strcmp(cb::selftest_verdict(f, false), "FAIL") == 0, "map refused = FAIL");
    f = t, f.unmap_rc = 1;
    check(std::strcmp(cb::selftest_verdict(f, false), "FAIL") == 0, "unmap refused = FAIL");
    f = t, f.back_rc = 1;
    check(std::strcmp(cb::selftest_verdict(f, false), "FAIL") == 0, "back refused = FAIL");
    f = t, f.v_after_wrong = 1;
    check(std::strcmp(cb::selftest_verdict(f, false), "FAIL") == 0, "wrong swap changed the page = FAIL");
    f = t, f.v_swapped = 1;
    check(std::strcmp(cb::selftest_verdict(f, true), "FAIL") == 0, "stale first read but swapped after = FAIL");
    f = t, f.v_before = 2;
    check(std::strcmp(cb::selftest_verdict(f, false), "FAIL") == 0, "first value wrong = FAIL");
}

// The asm stub (src/nx_code_blocks.cpp) against stub_model: svc order, the register loads before each svc (SwapArgs
// offsets), the branches. Text-level: the stub only runs on Horizon.
void test_stub_asm(const char* src_path) {
    std::ifstream f(src_path);
    check(f.good(), "nx_code_blocks.cpp readable");
    if (!f.good()) return;
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string s = ss.str();
    const size_t b = s.find("yexp_cb_stub_begin:\\n"), e = s.find("yexp_cb_stub_end:\\n");
    check(b != std::string::npos && e != std::string::npos && b < e, "stub labels");
    if (b == std::string::npos || e == std::string::npos) return;
    std::vector<std::string> ins;
    std::regex q("\"([^\"]*)\\\\n\"");
    const std::string body = s.substr(b, e - b);
    for (std::sregex_iterator it(body.begin(), body.end(), q), end; it != end; ++it) {
        std::string t = (*it)[1];
        while (!t.empty() && t[0] == ' ') t.erase(0, 1);
        ins.push_back(t);
    }
    std::string svcs, loads, cur;
    for (const std::string& t : ins) {
        std::smatch m;
        if (std::regex_search(t, m, std::regex("ldr\\s+x([123]), \\[x19, #(\\d+)\\]"))) cur += m[1].str() + "@" + m[2].str() + " ";
        if (std::regex_search(t, m, std::regex("svc\\s+#0x(7[378])"))) {
            svcs += m[1].str() + " ";
            loads += cur + "| ";
            cur.clear();
        }
    }
    check(svcs == "78 77 73 78 77 73 ", ("svc order " + svcs).c_str());
    // unmap old (va, from, size); map new (va, to, size); perm (va, size, perm); unmap new; map old; perm
    check(loads == "1@8 2@16 3@32 | 1@8 2@24 3@32 | 1@8 2@32 3@40 | 1@8 2@24 3@32 | 1@8 2@16 3@32 | 1@8 2@32 3@40 | ",
          ("svc arguments " + loads).c_str());
    int proc_loads = 0;
    for (const std::string& t : ins) proc_loads += t.find("ldr  w0, [x19]") != std::string::npos;
    check(proc_loads == 6, "proc handle before every svc");
    std::string flow2;  // labels and branches only
    for (const std::string& t : ins) {
        std::string k = t;
        const size_t cpos = k.find("//");
        if (cpos != std::string::npos) k.erase(cpos);
        while (!k.empty() && (k.back() == ' ' || k.back() == '"')) k.pop_back();
        if (k.find("cbnz") != std::string::npos || k.find("cbz") != std::string::npos || k.find("svc") != std::string::npos ||
            k.rfind("2:", 0) == 0 || k.rfind("8:", 0) == 0 || k.rfind("9:", 0) == 0 || k == "ret" ||
            k.find("w20") != std::string::npos)
            flow2 += k + "; ";
    }
    check(flow2 ==
              "svc  #0x78; cbnz w0, 9f; svc  #0x77; mov  w20, w0; cbnz w0, 2f; svc  #0x73; mov  w20, w0; cbz  w0, 9f; "
              "svc  #0x78; cbnz w0, 8f; 2:  ldr  w0, [x19]; svc  #0x77; cbnz w0, 8f; svc  #0x73; cbnz w0, 8f; "
              "mov  w0, w20; 9:  ldp  x19, x20, [sp], #16; ret; 8:  brk  #0xcb; ",
          ("stub flow " + flow2).c_str());
    std::string all;
    for (const std::string& t : ins) all += t + "\n";
    check(!ins.empty() && ins.front() == "stp  x19, x20, [sp, #-16]!" && all.find("mov  x19, x0\n") != std::string::npos,
          "stub saves x19/x20 and keeps the args pointer");
    // nothing PC-relative or out of line (the stub runs copied to another page)
    check(all.find("adr") == std::string::npos && all.find("bl ") == std::string::npos && all.find("=") == std::string::npos &&
              all.find("ldr  x0") == std::string::npos && all.find(" b ") == std::string::npos,
          "stub position independent");
}
}  // namespace

int main(int argc, char** argv) {
    test_word();
    test_plan_ok();
    test_plan_whole_text();
    test_plan_edges();
    test_plan_skips();
    test_swap_args();
    test_stub_model();
    test_lines();
    test_selftest_verdict();
    test_stub_asm(argc > 1 ? argv[1] : "runtime/src/yexp/yexp_code_blocks_switch.cpp");
    if (g_failures) {
        std::fprintf(stderr, "nx_code_blocks_test: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("nx_code_blocks_test: %d checks ok\n", g_checks);
    return 0;
}

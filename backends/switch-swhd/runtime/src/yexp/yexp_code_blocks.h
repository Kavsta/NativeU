// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base port, licence TBD by USER) Ported from our NativeU nu/nx-a57 b73fad54 (nx/code_blocks.h, our own code).
// The text of the NRO on 2 MiB-aligned memory. Platform-neutral parts (word, plan, address math, fallback reasons),
// unit-tested on the host (tools/swhdbase/test_code_blocks.cpp); the svc calls and the swap stub are in
// yexp_code_blocks_switch.cpp.
//
// Why: hbloader reads the NRO into the start of its heap and aliases it at a random page-aligned address of the code
// region (svcMapProcessCodeMemory). The text's virtual address and the heap's physical pages then disagree modulo
// 2 MiB, so the kernel maps the text with 4 KiB pages: the fork's ~46 MB .text is ~11,600 pages against the A57's
// 48-entry L1 iTLB and a 1,024-entry L2 TLB shared with data. Copying the text to heap memory whose address agrees
// with the text address modulo 2 MiB and aliasing that copy at the SAME virtual address lets the kernel use 2 MiB
// blocks (when the heap's physical memory is 2 MiB blocks). No pointer moves: the bytes and their addresses are the same.
// Technique as described by the public fh1-nx project; our own code.
//
// Word (env.txt / --set=, read once at the end of yexp_main.cpp's priority-101 constructor, before any thread of ours):
//   YEXP_CODE_BLOCKS = 0 (default: nothing runs) | 1 (the whole text segment) | hot (crt0 .. the hot-end marker of the
//                      section order file, rounded up to 2 MiB: CMake YEXP_HOT_ORDER) | selftest (no move: the swap stub
//                      is exercised on two scratch code pages, for emulators / a first console check)
//   YEXP_CODE_BLOCKS_MAX_MB = upper bound of the moved bytes (default 64; the whole text is ~46 MB)
// Any failed check or refused svc leaves the text where it is, with one "code blocks: left where it is: ..." line.
// The copy is aliased back before the loader return (yexp_exit_switch.cpp, after the guest memory, every other thread paused).
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace yexp::codeblocks {

constexpr uint64_t kBlock = 0x200000;  // 2 MiB: the AArch64 level-2 block with 4 KiB granules
constexpr uint64_t kPage = 0x1000;
constexpr uint64_t kDefaultMaxBytes = uint64_t{64} << 20;
// libnx MemoryType / MemoryAttribute / Permission values (kernel/svc.h), repeated so the host test needs no libnx
constexpr uint32_t kTypeCodeStatic = 0x03;        // mapped by the kernel's process loader (Ryujinx NRO, ExeFS)
constexpr uint32_t kTypeModuleCodeStatic = 0x08;  // svcMapProcessCodeMemory (hbloader)
constexpr uint32_t kTypeModuleCodeMutable = 0x09;
constexpr uint32_t kAttrBorrowed = 1u << 0;
constexpr uint32_t kPermR = 1u << 0, kPermW = 1u << 1, kPermX = 1u << 2;
constexpr uint32_t kPermRx = kPermR | kPermX;

enum class Mode : uint8_t { off, all, hot, selftest };

struct Word {
    Mode mode{Mode::off};
    bool bad{false};  // a value that is not one of the words: off, and said so in the line
    uint64_t max_bytes{kDefaultMaxBytes};
};

inline Word parse_word(const char* mode, const char* max_mb) {
    Word w;
    if (mode == nullptr || mode[0] == '\0' || std::strcmp(mode, "0") == 0 || std::strcmp(mode, "off") == 0) {
        w.mode = Mode::off;
    } else if (std::strcmp(mode, "1") == 0 || std::strcmp(mode, "on") == 0 || std::strcmp(mode, "all") == 0) {
        w.mode = Mode::all;
    } else if (std::strcmp(mode, "hot") == 0) {
        w.mode = Mode::hot;
    } else if (std::strcmp(mode, "selftest") == 0) {
        w.mode = Mode::selftest;
    } else {
        w.mode = Mode::off;
        w.bad = true;
    }
    if (max_mb != nullptr && max_mb[0] != '\0') {
        char* end = nullptr;
        const unsigned long long v = std::strtoull(max_mb, &end, 10);
        if (end != nullptr && *end == '\0' && v > 0 && v <= 1024) w.max_bytes = uint64_t(v) << 20;
    }
    return w;
}

inline const char* mode_name(Mode m) {
    switch (m) {
        case Mode::off: return "off";
        case Mode::all: return "1";
        case Mode::hot: return "hot";
        case Mode::selftest: return "selftest";
    }
    return "?";
}

constexpr uint64_t align_down(uint64_t v, uint64_t a) { return v & ~(a - 1); }
constexpr uint64_t align_up(uint64_t v, uint64_t a) { return (v + a - 1) & ~(a - 1); }

// svcQueryMemory result, reduced to what the plan reads.
struct Region {
    uint64_t addr{}, size{};
    uint32_t type{}, perm{}, attr{};
    uint64_t end() const { return addr + size; }
};

struct Inputs {
    bool have_proc{};    // the loader passed our own process handle (homebrew ABI); svcMap* refuse the pseudo handle
    uint64_t text_va{};  // first byte of the NRO (crt0, offset 0 of the text segment)
    Region text{};       // svcQueryMemory(text_va)
    uint64_t hot_end{};  // end of the moved part: the text end (mode 1) or the order file's marker (hot)
    uint64_t heap_base{};  // InfoType_HeapRegionAddress: hbloader reads the NRO to the start of its heap
    Region heap_first{};   // svcQueryMemory(heap_base)
    uint64_t max_bytes{kDefaultMaxBytes};
};

// What Apply does, or why it does nothing. All addresses are page aligned when ok.
struct Plan {
    bool ok{false};
    const char* why{""};  // reason when !ok (one short phrase)
    uint64_t why_value{0};
    uint64_t va{};         // text_va: where the moved bytes stay
    uint64_t size{};       // bytes moved: up to the first 2 MiB boundary at or after hot_end, never past the text
    uint64_t old_src{};    // the loader's copy (lent to the kernel): heap_base + 0
    uint64_t lead{};       // va mod 2 MiB: the copy starts this far into a 2 MiB-aligned allocation
    uint64_t alloc_bytes{};  // memalign(kBlock, alloc_bytes): lead + size + one page clear of the next heap header
    uint64_t first_block{};  // first 2 MiB-aligned address in [va, va + size)
    uint64_t blocks{};       // whole 2 MiB blocks in [va, va + size)
    uint64_t pages_4k{};     // 4 KiB pages in [va, va + size): what the old mapping needed
    uint64_t hot_bytes{};    // hot_end - va: the part the marker names (the rest is rounding)
};

inline Plan skip(const char* why, uint64_t value) {
    Plan p;
    p.why = why;
    p.why_value = value;
    return p;
}

inline Plan plan(const Inputs& in) {
    if (in.text_va == 0 || (in.text_va & (kPage - 1)) != 0) return skip("text start not page aligned", in.text_va);
    if (in.text.addr != in.text_va || in.text.size == 0) return skip("text block does not start at crt0", in.text.addr);
    if ((in.text.perm & kPermRx) != kPermRx || (in.text.perm & kPermW) != 0)
        return skip("text is not R-X", in.text.perm);
    if (in.text.type != kTypeModuleCodeStatic && in.text.type != kTypeModuleCodeMutable)
        return skip("text not mapped by a loader (svcMapProcessCodeMemory)", in.text.type);
    if (!in.have_proc) return skip("no own process handle from the loader", 0);
    if (in.hot_end <= in.text_va || in.hot_end > in.text.end()) return skip("hot-end marker outside the text", in.hot_end);
    const uint64_t end = std::min(align_up(in.hot_end, kBlock), in.text.end());
    const uint64_t size = end - in.text_va;
    if (size > in.max_bytes) return skip("moved range above YEXP_CODE_BLOCKS_MAX_MB (hot marker not in the order file?)", size);
    if ((size & (kPage - 1)) != 0) return skip("moved range not whole pages", size);
    const uint64_t first_block = align_up(in.text_va, kBlock);
    if (first_block + kBlock > end) return skip("no whole 2 MiB block in the range", size);
    // The loader's copy: the heap's first block must be borrowed (lent to the code alias) and cover the range. The
    // kernel compares the pages of the unmap with the mapped ones, so a wrong guess here is refused, not obeyed.
    if (in.heap_base == 0) return skip("no heap region address", 0);
    if ((in.heap_first.attr & kAttrBorrowed) == 0) return skip("heap start is not the loader's copy (not borrowed)", in.heap_first.attr);
    if (in.heap_first.addr > in.heap_base || in.heap_first.end() < in.heap_base + size)
        return skip("loader's copy smaller than the moved range", in.heap_first.size);
    Plan p;
    p.ok = true;
    p.va = in.text_va;
    p.size = size;
    p.old_src = in.heap_base;
    p.lead = in.text_va & (kBlock - 1);
    p.alloc_bytes = p.lead + size + kPage;
    p.first_block = first_block;
    p.blocks = (align_down(end, kBlock) - first_block) / kBlock;
    p.pages_4k = size / kPage;
    p.hot_bytes = in.hot_end - in.text_va;
    return p;
}

// Where the copy goes inside a memalign(kBlock, alloc_bytes) allocation: raw + lead, so copy == va (mod 2 MiB).
inline uint64_t copy_address(const Plan& p, uint64_t raw) { return raw + p.lead; }
inline bool copy_in_line(const Plan& p, uint64_t copy) { return ((copy - p.va) & (kBlock - 1)) == 0; }

// One swap for the stub: unmap va (from `from`), alias `to` at va, set perm; undo on failure. Layout read by the asm
// stub (src/nx_code_blocks.cpp): keep the offsets.
struct SwapArgs {
    uint32_t proc;
    uint32_t pad;
    uint64_t va;    // +8
    uint64_t from;  // +16 currently aliased source
    uint64_t to;    // +24 new source
    uint64_t size;  // +32
    uint64_t perm;  // +40
};
static_assert(offsetof(SwapArgs, va) == 8 && offsetof(SwapArgs, from) == 16 && offsetof(SwapArgs, to) == 24 &&
                  offsetof(SwapArgs, size) == 32 && offsetof(SwapArgs, perm) == 40,
              "the asm stub reads these offsets");

inline SwapArgs swap_in(const Plan& p, uint32_t proc, uint64_t copy) { return {proc, 0, p.va, p.old_src, copy, p.size, kPermRx}; }
inline SwapArgs swap_back(const Plan& p, uint32_t proc, uint64_t copy) { return {proc, 0, p.va, copy, p.old_src, p.size, kPermRx}; }

// Model of the stub's control flow over three svc results, for the test (and the documentation of the asm):
// returns the stub's result and fills `calls` with the svc sequence ('U' unmap, 'M' map, 'P' perm, 'B' brk).
// svc(kind, arg_is_new) answers each call; arg_is_new tells whether it targets the new source.
template <class Svc>
uint32_t stub_model(Svc&& svc, char* calls, size_t cap) {
    size_t n = 0;
    auto note = [&](char c) { if (n + 1 < cap) { calls[n++] = c; calls[n] = '\0'; } };
    if (cap) calls[0] = '\0';
    note('U');
    if (uint32_t rc = svc('U', false)) return rc;  // nothing changed
    note('M');
    uint32_t rc = svc('M', true);
    if (rc == 0) {
        note('P');
        rc = svc('P', true);
        if (rc == 0) return 0;
        note('U');
        if (svc('U', true)) { note('B'); return 0xFFFFFFFFu; }  // brk: nothing mapped at va any more
    }
    note('M');
    if (svc('M', false)) { note('B'); return 0xFFFFFFFFu; }
    note('P');
    if (svc('P', false)) { note('B'); return 0xFFFFFFFFu; }
    return rc;  // the first refusal; the old copy is mapped again
}

// The result line (boot log). ok: what moved; else the reason.
inline int format_line(char* buf, size_t n, Mode mode, const Plan& p, uint32_t rc, uint64_t copy) {
    if (!p.ok)
        return std::snprintf(buf, n, "code blocks: left where it is (%s): %s (0x%llx)", mode_name(mode), p.why,
                             static_cast<unsigned long long>(p.why_value));
    if (rc != 0)
        return std::snprintf(buf, n, "code blocks: left where it is (%s): kernel refused the swap rc=0x%x (va 0x%llx +%llu KiB)",
                             mode_name(mode), rc, static_cast<unsigned long long>(p.va),
                             static_cast<unsigned long long>(p.size >> 10));
    return std::snprintf(buf, n,
                         "code blocks: ON (%s) va 0x%llx +%llu KiB (hot %llu KiB) copy 0x%llx: %llu x 2 MiB blocks "
                         "(was %llu x 4 KiB pages), lead %llu KiB",
                         mode_name(mode), static_cast<unsigned long long>(p.va), static_cast<unsigned long long>(p.size >> 10),
                         static_cast<unsigned long long>(p.hot_bytes >> 10), static_cast<unsigned long long>(copy),
                         static_cast<unsigned long long>(p.blocks), static_cast<unsigned long long>(p.pages_4k),
                         static_cast<unsigned long long>(p.lead >> 10));
}

// selftest verdict: values read through the scratch code page at each step.
struct SelfTest {
    uint32_t map_rc{1}, swap_rc{1}, wrong_rc{0}, back_rc{1}, unmap_rc{1};
    int v_before{-1}, v_swapped{-1}, v_second{-1}, v_after_wrong{-1}, v_back{-1};
};
// PASS needs: every intended svc ok, the refused swap refused, the second page untouched by the partial swap, and the
// page back on its first source at the end. v_swapped may stay 1 on an emulator whose JIT keeps old translations of
// an address (the real use maps identical bytes, so that cannot matter there): "pass (stale jit)", accepted only when
// `emulator` (text mapped by the kernel's loader, CodeStatic); on a console it is a FAIL (a swap that changed nothing).
inline const char* selftest_verdict(const SelfTest& t, bool emulator) {
    if (t.map_rc || t.swap_rc || t.back_rc || t.unmap_rc || t.wrong_rc == 0) return "FAIL";
    if (t.v_before != 1 || t.v_second != 2 || t.v_back != 1) return "FAIL";
    if (t.v_swapped == 3 && t.v_after_wrong == 3) return "pass";
    if (emulator && t.v_swapped == 1 && t.v_after_wrong == 1) return "pass (stale jit)";
    return "FAIL";
}

}  // namespace yexp::codeblocks

namespace yexp {
// yexp_code_blocks_switch.cpp (Switch only)
void code_blocks_start();                  // the word, from yexp_main.cpp's priority-101 constructor
const std::string& code_blocks_lines();    // "[code blocks] ..." lines of the start, printed once the log is open
unsigned code_blocks_release();            // leave_on_main, other threads paused: the loader copy back (0 = ok)
bool code_blocks_moved();                  // the text runs from the copy now
}  // namespace yexp

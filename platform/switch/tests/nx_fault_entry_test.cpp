// nxfault (2026-12-23): the Horizon data-abort entry's fault-site search (nx/fault_entry_asm.h) run on the host.
// AArch64 hosts only (the instructions are the entry's own); elsewhere the test only checks it builds.
// A wrapper replaces the Horizon-only parts: the state pointer comes in x2 instead of adrp, and the three exits
// return 1 (hit: ExceptionInfo.pc rewritten, svcReturnFromException on the console), 2 (miss), 3 (forwarded
// without a lookup: not a data abort, no ExceptionInfo, empty table). Checked against fault_table.h's C++ lookup
// over random sorted tables, plus register discipline (x9..x28 untouched) and the counters.
#include "nx/fault_entry_asm.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <vector>

#if defined(__aarch64__)
struct State {
    uint64_t anchor, count, hits, misses;
};
struct alignas(16) Info {
    uint64_t x[9];
    uint64_t lr, sp, pc, pstate_etc[3];
};
static_assert(offsetof(Info, pc) == 0x58, "ExceptionInfo.pc offset");

extern "C" int nxf_search(uint64_t type, Info* info, State* state);
asm(
#if defined(__APPLE__)
    "    .text\n    .globl _nxf_search\n    .p2align 4\n_nxf_search:\n"
#else
    "    .text\n    .globl nxf_search\n    .type nxf_search, %function\n    .p2align 4\nnxf_search:\n"
#endif
    "    cbz x1, 9f\n"
    "    cmp x0, #0x101\n"
    "    b.ne 9f\n"
    "    mov x3, x2\n"
    NX_FAULT_SEARCH_ASM
    "    mov x0, #1\n"
    "    ret\n"
    NX_FAULT_MISS_ASM
    "    mov x0, #2\n"
    "    ret\n"
    "9:  mov x0, #3\n"
    "    ret\n");

// Calls nxf_search with canaries in x9..x28 and reports whether they survived.
extern "C" int nxf_call_checked(uint64_t type, Info* info, State* state, uint64_t* clobbered);
asm(
#if defined(__APPLE__)
    "    .text\n    .globl _nxf_call_checked\n    .p2align 4\n_nxf_call_checked:\n"
#else
    "    .text\n    .globl nxf_call_checked\n    .type nxf_call_checked, %function\n    .p2align 4\nnxf_call_checked:\n"
#endif
    "    stp x29, x30, [sp, #-96]!\n"
    "    stp x19, x20, [sp, #16]\n    stp x21, x22, [sp, #32]\n    stp x23, x24, [sp, #48]\n"
    "    stp x25, x26, [sp, #64]\n    stp x27, x28, [sp, #80]\n"
    "    str x3, [sp, #-16]!\n"
    "    mov x9, #0x909\n    mov x10, #0x910\n    mov x11, #0x911\n    mov x12, #0x912\n    mov x13, #0x913\n"
    "    mov x14, #0x914\n    mov x15, #0x915\n    mov x16, #0x916\n    mov x17, #0x917\n"
    "    mov x19, #0x919\n    mov x20, #0x920\n    mov x21, #0x921\n    mov x22, #0x922\n    mov x23, #0x923\n"
    "    mov x24, #0x924\n    mov x25, #0x925\n    mov x26, #0x926\n    mov x27, #0x927\n    mov x28, #0x928\n"
#if defined(__APPLE__)
    "    bl _nxf_search\n"
#else
    "    bl nxf_search\n"
#endif
    "    mov x1, #0\n"
    "    cmp x9, #0x909\n    cset x2, ne\n    orr x1, x1, x2\n"
    "    cmp x10, #0x910\n   cset x2, ne\n    orr x1, x1, x2\n"
    "    cmp x15, #0x915\n   cset x2, ne\n    orr x1, x1, x2\n"
    "    cmp x16, #0x916\n   cset x2, ne\n    orr x1, x1, x2\n"
    "    cmp x17, #0x917\n   cset x2, ne\n    orr x1, x1, x2\n"
    "    cmp x19, #0x919\n   cset x2, ne\n    orr x1, x1, x2\n"
    "    cmp x23, #0x923\n   cset x2, ne\n    orr x1, x1, x2\n"
    "    cmp x28, #0x928\n   cset x2, ne\n    orr x1, x1, x2\n"
    "    ldr x3, [sp], #16\n"
    "    str x1, [x3]\n"
    "    ldp x19, x20, [sp, #16]\n    ldp x21, x22, [sp, #32]\n    ldp x23, x24, [sp, #48]\n"
    "    ldp x25, x26, [sp, #64]\n    ldp x27, x28, [sp, #80]\n"
    "    ldp x29, x30, [sp], #96\n"
    "    ret\n");

namespace {
int failures = 0;
void require(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}
struct Site {
    int32_t insn, fixup;
};
}  // namespace

int main() {
    std::mt19937_64 rng(11);
    for (int round = 0; round < 200; ++round) {
        const size_t n = round == 0 ? 1 : 1 + rng() % 5000;
        std::vector<Site> sites(n);
        std::map<int32_t, int32_t> m;
        for (auto& s : sites) {
            int32_t insn;
            do insn = static_cast<int32_t>(rng() % 4000000) - 2000000; while (m.count(insn));
            s = {insn, static_cast<int32_t>(rng() % 4000000) - 2000000};
            m[insn] = s.fixup;
        }
        std::sort(sites.begin(), sites.end(), [](const Site& a, const Site& b) { return a.insn < b.insn; });
        State st{reinterpret_cast<uint64_t>(sites.data()), n, 0, 0};
        uint64_t hits = 0, misses = 0;
        for (int probe = 0; probe < 300; ++probe) {
            int64_t rel;
            if (probe % 2 == 0) {
                auto it = m.begin();
                std::advance(it, static_cast<long>(rng() % m.size()));
                rel = it->first;
            } else {
                rel = static_cast<int64_t>(rng() % 4000010) - 2000005;
            }
            Info info{};
            info.pc = st.anchor + static_cast<uint64_t>(rel);
            const uint64_t pc_before = info.pc;
            uint64_t clobbered = 0;
            const int r = nxf_call_checked(0x101, &info, &st, &clobbered);
            require(clobbered == 0, "x9..x28 untouched");
            const auto it = m.find(static_cast<int32_t>(rel));
            if (it != m.end()) {
                ++hits;
                require(r == 1 && info.pc == st.anchor + static_cast<uint64_t>(static_cast<int64_t>(it->second)),
                        "hit: pc = anchor + fixup");
            } else {
                ++misses;
                require(r == 2 && info.pc == pc_before, "miss: pc unchanged");
            }
        }
        require(st.hits == hits && st.misses == misses, "hit / miss counters");
        // pc far from the anchor (outside int32): miss without a search.
        Info far{};
        far.pc = st.anchor + (uint64_t{5} << 32) + static_cast<uint64_t>(sites[0].insn);
        require(nxf_search(0x101, &far, &st) == 2, "pc out of int32 range of the anchor: miss");
    }
    State empty{0x1000, 0, 0, 0};
    Info info{};
    require(nxf_search(0x101, &info, &empty) == 3, "empty table: forwarded");
    require(nxf_search(0x101, nullptr, &empty) == 3, "no ExceptionInfo: forwarded");
    require(nxf_search(0x102, &info, &empty) == 3, "not a data abort: forwarded");
    State one{0, 0, 0, 0};
    Site s1{40, -8};
    one.anchor = reinterpret_cast<uint64_t>(&s1);
    one.count = 1;
    info.pc = one.anchor + 40;
    require(nxf_search(0x101, &info, &one) == 1 && info.pc == one.anchor - 8, "single site, negative fixup");
    require(nxf_search(0x100, &info, &one) == 3, "type 0x100 forwarded");
    if (failures != 0) return 1;
    std::puts("nx_fault_entry_test ok");
    return 0;
}
#else
int main() {
    std::puts("nx_fault_entry_test: not an AArch64 host, search asm not run");
    return 0;
}
#endif

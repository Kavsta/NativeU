// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base port, licence TBD by USER) YEXP_CODE_BLOCKS: the NRO's text re-aliased from 2 MiB-aligned heap memory at
// the same address (yexp_code_blocks.h has the why, the words and the plan; host test tools/swhdbase/test_code_blocks.cpp).
// Ported from our NativeU nu/nx-a57 b73fad54 (platform/switch/src/nx_code_blocks.cpp, our own code).
//
// Sequence (start, from yexp_main.cpp's priority-101 constructor once env.txt / --set= are applied; no thread of ours
// runs yet):
//   1. plan: the text must be the loader's alias of its heap copy (hbloader); else one "left where it is" line.
//   2. memalign(2 MiB) a block, copy the range to block + (va mod 2 MiB), clean D-cache / invalidate I-cache.
//   3. map the swap stub (asm below, position independent, svc only) on a page of its own in the code region: the
//      range being swapped includes the code that calls the swap, which is unmapped for the few microseconds
//      between the unmap and the map.
//   4. stub: unmap va (loader copy), alias the new copy at va, set R-X. A refused step puts the loader copy back, so
//      the text is always mapped when the stub returns; only a refused undo is fatal (brk).
//   5. release (yexp_exit_switch.cpp leave_on_main, every other thread paused, after the guest memory is given back):
//      the loader copy is aliased back (hbloader unmaps the whole text from its heap copy and aborts if the kernel
//      refuses) and the copy becomes plain heap again, so the exit's heap check sees nothing held.
//      Other exits (svcExitProcess, crash) end the process: the kernel cleans up.
// The loader's copy of the moved range is not reused (~the text's size of hbloader's heap stays unused until exit).
#ifdef __SWITCH__
#include <switch.h>

#include <malloc.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "yexp/yexp_code_blocks.h"

namespace cb = yexp::codeblocks;

#if defined(__aarch64__)
// u32 nx_cb_stub(const SwapArgs*): see cb::stub_model for the same control flow. 0x78 svcUnmapProcessCodeMemory
// (proc, dst, src, size), 0x77 svcMapProcessCodeMemory (proc, dst, src, size), 0x73 svcSetProcessMemoryPermission
// (proc, addr, size, perm). Only x0-x3, x19, x20 and the stack: never executed in place, only copied to its page.
asm("    .section .text.yexp_cb_stub,\"ax\",%progbits\n"
    "    .global yexp_cb_stub_begin\n"
    "    .global yexp_cb_stub_end\n"
    "    .p2align 4\n"
    "yexp_cb_stub_begin:\n"
    "    stp  x19, x20, [sp, #-16]!\n"
    "    mov  x19, x0\n"
    "    ldr  w0, [x19]\n"          // unmap va from the current source
    "    ldr  x1, [x19, #8]\n"
    "    ldr  x2, [x19, #16]\n"
    "    ldr  x3, [x19, #32]\n"
    "    svc  #0x78\n"
    "    cbnz w0, 9f\n"             // refused: nothing changed
    "    ldr  w0, [x19]\n"          // alias the new source at va
    "    ldr  x1, [x19, #8]\n"
    "    ldr  x2, [x19, #24]\n"
    "    ldr  x3, [x19, #32]\n"
    "    svc  #0x77\n"
    "    mov  w20, w0\n"
    "    cbnz w0, 2f\n"
    "    ldr  w0, [x19]\n"          // permission of va
    "    ldr  x1, [x19, #8]\n"
    "    ldr  x2, [x19, #32]\n"
    "    ldr  x3, [x19, #40]\n"
    "    svc  #0x73\n"
    "    mov  w20, w0\n"
    "    cbz  w0, 9f\n"             // done: w0 = 0
    "    ldr  w0, [x19]\n"          // undo the new alias
    "    ldr  x1, [x19, #8]\n"
    "    ldr  x2, [x19, #24]\n"
    "    ldr  x3, [x19, #32]\n"
    "    svc  #0x78\n"
    "    cbnz w0, 8f\n"
    "2:  ldr  w0, [x19]\n"          // the old source back at va
    "    ldr  x1, [x19, #8]\n"
    "    ldr  x2, [x19, #16]\n"
    "    ldr  x3, [x19, #32]\n"
    "    svc  #0x77\n"
    "    cbnz w0, 8f\n"
    "    ldr  w0, [x19]\n"
    "    ldr  x1, [x19, #8]\n"
    "    ldr  x2, [x19, #32]\n"
    "    ldr  x3, [x19, #40]\n"
    "    svc  #0x73\n"
    "    cbnz w0, 8f\n"
    "    mov  w0, w20\n"            // the first refusal
    "9:  ldp  x19, x20, [sp], #16\n"
    "    ret\n"
    "8:  brk  #0xcb\n"              // va has no mapping and none can be made: nothing can run
    "yexp_cb_stub_end:\n"
    "    .text\n");
#endif

extern "C" {
extern const char yexp_cb_stub_begin[];
extern const char yexp_cb_stub_end[];
extern char _start;  // crt0's first instruction (libnx)
// Placed by the section order file (CMake YEXP_HOT_ORDER) right after the hot functions; without it, wherever the linker
// puts it (mode hot then refuses through YEXP_CODE_BLOCKS_MAX_MB or uses whatever comes first). noipa: never folded.
__attribute__((section(".text.yexp_cb_hot_end"), used, noipa)) void yexp_cb_hot_end() { __asm__ volatile("nop"); }
}
Handle core_switch_own_process_handle();  // core_switch.cpp: the homebrew ABI's own process handle

namespace {
using StubFn = uint32_t (*)(const cb::SwapArgs*);

std::string& lines() {  // stderr is not the log yet when start() runs: yexp_main.cpp prints these in switch_start
    static std::string s;
    return s;
}
void mark(const char* fmt, ...) {
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    lines() += "[code blocks] ";
    lines() += buf;
    lines() += "\n";
}

constinit struct State {
    void* stub_heap = nullptr;  // the stub page's heap memory and its alias in the code region
    uint64_t stub_va = 0;
    VirtmemReservation* stub_resv = nullptr;
    uint32_t proc = 0;
    cb::Plan plan{};
    uint64_t copy = 0;
    void* raw = nullptr;
    bool moved = false;
} g;

bool region(uint64_t addr, cb::Region& r) {
    MemoryInfo mi{};
    u32 pi = 0;
    if (R_FAILED(svcQueryMemory(&mi, &pi, addr))) return false;
    r = {mi.addr, mi.size, mi.type & 0xFF, mi.perm, mi.attr};
    return true;
}

// The stub's bytes on a heap page aliased R-X in the code region. rc 0 = ok.
Result map_stub(uint32_t proc) {
    const size_t bytes = static_cast<size_t>(yexp_cb_stub_end - yexp_cb_stub_begin);
    if (bytes == 0 || bytes > cb::kPage) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    void* page = memalign(cb::kPage, cb::kPage);
    if (page == nullptr) return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    std::memset(page, 0, cb::kPage);
    std::memcpy(page, yexp_cb_stub_begin, bytes);
    armDCacheFlush(page, cb::kPage);
    armICacheInvalidate(page, cb::kPage);
    virtmemLock();
    void* va = virtmemFindCodeMemory(cb::kPage, cb::kPage);
    Result rc = va ? svcMapProcessCodeMemory(proc, reinterpret_cast<u64>(va), reinterpret_cast<u64>(page), cb::kPage)
                   : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    bool page_held = false;  // a refused cleanup unmap: the kernel still holds the page, never free it
    if (R_SUCCEEDED(rc)) {
        rc = svcSetProcessMemoryPermission(proc, reinterpret_cast<u64>(va), cb::kPage, Perm_Rx);
        if (R_FAILED(rc))
            page_held = R_FAILED(
                svcUnmapProcessCodeMemory(proc, reinterpret_cast<u64>(va), reinterpret_cast<u64>(page), cb::kPage));
    }
    if (R_SUCCEEDED(rc)) g.stub_resv = virtmemAddReservation(va, cb::kPage);
    virtmemUnlock();
    if (R_FAILED(rc)) {
        if (!page_held) std::free(page);
        return rc;
    }
    g.stub_heap = page;
    g.stub_va = reinterpret_cast<uint64_t>(va);
    return 0;
}

bool unmap_stub(uint32_t proc, bool exiting = false) {
    if (g.stub_va == 0) return true;
    const Result rc = svcUnmapProcessCodeMemory(proc, g.stub_va, reinterpret_cast<u64>(g.stub_heap), cb::kPage);
    if (R_FAILED(rc)) return false;  // still mapped: keep the reservation and the page
    if (!exiting) {  // (review 9) on the way out a paused thread may hold the virtmem lock; the process ends anyway
        virtmemLock();
        if (g.stub_resv) virtmemRemoveReservation(g.stub_resv);
        virtmemUnlock();
    }
    std::free(g.stub_heap);
    g.stub_resv = nullptr;
    g.stub_va = 0;
    g.stub_heap = nullptr;
    return true;
}

uint32_t swap(const cb::SwapArgs& a) { return reinterpret_cast<StubFn>(g.stub_va)(&a); }

// Physical extent at addr (diagnostic only; hbloader's NPDM grants svc 0x54, the hint says whether we may ask).
void phys_note(const char* what, uint64_t addr) {
    if (!envIsSyscallHinted(0x54)) {
        mark("%s: svcQueryPhysicalAddress not hinted", what);
        return;
    }
    PhysicalMemoryInfo pi{};
    const Result rc = svcQueryPhysicalAddress(&pi, addr);
    if (R_FAILED(rc)) {
        mark("%s 0x%llx: svcQueryPhysicalAddress rc=0x%x", what, static_cast<unsigned long long>(addr), rc);
        return;
    }
    mark("%s 0x%llx: pa 0x%llx (mod 2 MiB 0x%llx) extent va 0x%llx +%llu KiB", what, static_cast<unsigned long long>(addr),
         static_cast<unsigned long long>(pi.physical_address),
         static_cast<unsigned long long>(pi.physical_address & (cb::kBlock - 1)),
         static_cast<unsigned long long>(pi.virtual_address), static_cast<unsigned long long>(pi.size >> 10));
}

// (review 4) an svc the loader did not grant would end the process here, before the log exists: say so instead
bool svcs_hinted() {
    for (const unsigned id : {0x73u, 0x77u, 0x78u})
        if (!envIsSyscallHinted(id)) {
            mark("left where it is: svc 0x%x not granted by the loader", id);
            return false;
        }
    return true;
}

void apply(const cb::Word& w) {
    char line[400];
    if (!svcs_hinted()) return;
    cb::Inputs in;
    in.text_va = reinterpret_cast<uint64_t>(&_start);
    in.max_bytes = w.max_bytes;
    if (!region(in.text_va, in.text)) {
        mark("left where it is: svcQueryMemory(text) failed");
        return;
    }
    const Handle env_proc = envGetOwnProcessHandle();
    in.have_proc = env_proc != INVALID_HANDLE && env_proc != 0;
    in.hot_end = w.mode == cb::Mode::hot ? reinterpret_cast<uint64_t>(&yexp_cb_hot_end) : in.text.end();
    u64 heap = 0;
    if (R_SUCCEEDED(svcGetInfo(&heap, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0))) {
        in.heap_base = heap;
        region(heap, in.heap_first);
    }
    const cb::Plan p = cb::plan(in);
    mark("text 0x%llx +%llu KiB type 0x%x perm %u; hot_end +0x%llx; heap 0x%llx first block +%llu KiB attr %u",
         static_cast<unsigned long long>(in.text_va), static_cast<unsigned long long>(in.text.size >> 10), in.text.type,
         in.text.perm, static_cast<unsigned long long>(reinterpret_cast<uint64_t>(&yexp_cb_hot_end) - in.text_va),
         static_cast<unsigned long long>(in.heap_base), static_cast<unsigned long long>(in.heap_first.size >> 10),
         in.heap_first.attr);
    if (!p.ok) {
        cb::format_line(line, sizeof line, w.mode, p, 0, 0);
        mark("%s", line);
        return;
    }
    void* raw = memalign(cb::kBlock, p.alloc_bytes);
    if (raw == nullptr) {
        mark("left where it is: no memory for the copy (%llu KiB)", static_cast<unsigned long long>(p.alloc_bytes >> 10));
        return;
    }
    const uint64_t copy = cb::copy_address(p, reinterpret_cast<uint64_t>(raw));
    if (!cb::copy_in_line(p, copy)) {  // an allocator that ignores the 2 MiB alignment: no gain
        mark("left where it is: allocation %p not 2 MiB aligned", raw);
        std::free(raw);
        return;
    }
    std::memcpy(reinterpret_cast<void*>(copy), reinterpret_cast<const void*>(p.va), p.size);
    armDCacheFlush(reinterpret_cast<void*>(copy), p.size);
    armICacheInvalidate(reinterpret_cast<void*>(copy), p.size);
    const uint32_t proc = env_proc;
    if (const Result rc = map_stub(proc); R_FAILED(rc)) {
        std::free(raw);
        mark("left where it is: swap stub page not mapped rc=0x%x", rc);
        return;
    }
    phys_note("copy", copy + (p.first_block - p.va));
    const uint32_t rc = swap(cb::swap_in(p, proc, copy));
    cb::format_line(line, sizeof line, w.mode, p, rc, copy);
    mark("%s", line);
    if (rc != 0) {
        unmap_stub(proc);
        std::free(raw);
        return;
    }
    phys_note("text after", p.first_block);
    g.proc = proc;
    g.plan = p;
    g.copy = copy;
    g.raw = raw;
    g.moved = true;
}

// Two scratch pages aliased R-X; the second stays put while the first is swapped (a partial swap, as the real one).
int call(uint64_t va) { return reinterpret_cast<int (*)()>(va)(); }
void put_ret(void* page, uint32_t value) {
    uint32_t* w = static_cast<uint32_t*>(page);
    w[0] = 0x52800000u | (value << 5);  // mov w0, #value
    w[1] = 0xd65f03c0u;                 // ret
}

void selftest() {
    if (!svcs_hinted()) return;
    const Handle env_proc = envGetOwnProcessHandle();
    const uint32_t proc = core_switch_own_process_handle();
    cb::Region text{};
    const bool emulator = region(reinterpret_cast<uint64_t>(&_start), text) && text.type == cb::kTypeCodeStatic;
    if (proc == INVALID_HANDLE || proc == 0) {
        mark("selftest FAIL: no own process handle");
        return;
    }
    if (const Result rc = map_stub(proc); R_FAILED(rc)) {
        mark("selftest FAIL: stub page rc=0x%x", rc);
        return;
    }
    void* a = memalign(cb::kPage, 2 * cb::kPage);
    void* b = memalign(cb::kPage, cb::kPage);
    void* c = memalign(cb::kPage, cb::kPage);
    if (!a || !b || !c) {
        std::free(a), std::free(b), std::free(c);
        unmap_stub(proc);
        mark("selftest FAIL: no memory");
        return;
    }
    std::memset(a, 0, 2 * cb::kPage);
    std::memset(b, 0, cb::kPage);
    std::memset(c, 0, cb::kPage);
    put_ret(a, 1);
    put_ret(static_cast<char*>(a) + cb::kPage, 2);
    put_ret(b, 3);
    put_ret(c, 4);
    for (void* p : {a, b, c}) {
        const size_t n = p == a ? 2 * cb::kPage : cb::kPage;
        armDCacheFlush(p, n);
        armICacheInvalidate(p, n);
    }
    cb::SelfTest t;
    virtmemLock();
    void* xva = virtmemFindCodeMemory(2 * cb::kPage, cb::kPage);
    VirtmemReservation* xr = nullptr;
    const uint64_t x = reinterpret_cast<uint64_t>(xva);
    bool leak = false;
    t.map_rc = xva ? svcMapProcessCodeMemory(proc, x, reinterpret_cast<u64>(a), 2 * cb::kPage) : 1;
    if (t.map_rc == 0) {
        t.map_rc = svcSetProcessMemoryPermission(proc, x, 2 * cb::kPage, Perm_Rx);
        if (t.map_rc != 0) leak = R_FAILED(svcUnmapProcessCodeMemory(proc, x, reinterpret_cast<u64>(a), 2 * cb::kPage));
        else xr = virtmemAddReservation(xva, 2 * cb::kPage);
    }
    virtmemUnlock();
    if (t.map_rc == 0) {
        t.v_before = call(x);
        t.swap_rc = swap({proc, 0, x, reinterpret_cast<u64>(a), reinterpret_cast<u64>(b), cb::kPage, Perm_Rx});
        t.v_swapped = call(x);
        t.v_second = call(x + cb::kPage);
        // wrong source (c is not what x aliases): the kernel must refuse, and x must still run b's bytes
        t.wrong_rc = swap({proc, 0, x, reinterpret_cast<u64>(c), reinterpret_cast<u64>(a), cb::kPage, Perm_Rx});
        t.v_after_wrong = call(x);
        t.back_rc = t.swap_rc == 0
                        ? swap({proc, 0, x, reinterpret_cast<u64>(b), reinterpret_cast<u64>(a), cb::kPage, Perm_Rx})
                        : 0;
        t.v_back = call(x);
        t.unmap_rc = svcUnmapProcessCodeMemory(proc, x, reinterpret_cast<u64>(a), 2 * cb::kPage);
        leak = t.unmap_rc != 0;
        if (!leak) {
            virtmemLock();
            if (xr) virtmemRemoveReservation(xr);
            virtmemUnlock();
        }
    }
    unmap_stub(proc);
    if (!leak) std::free(a), std::free(b);  // on a failed unmap the kernel may still hold them
    std::free(c);
    if (proc != env_proc) svcCloseHandle(proc);  // (review 8) a self session made for this test only
    mark("selftest %s map=0x%x swap=0x%x wrong=0x%x back=0x%x unmap=0x%x values %d %d %d %d %d (want 1 3 2 3 1)",
         cb::selftest_verdict(t, emulator), t.map_rc, t.swap_rc, t.wrong_rc, t.back_rc, t.unmap_rc, t.v_before,
         t.v_swapped, t.v_second, t.v_after_wrong, t.v_back);
}
}  // namespace

namespace yexp {
void code_blocks_start() {
    const char* mode = std::getenv("YEXP_CODE_BLOCKS");
    const cb::Word w = cb::parse_word(mode, std::getenv("YEXP_CODE_BLOCKS_MAX_MB"));
    if (w.bad) mark("YEXP_CODE_BLOCKS=%s is not a word (0|1|hot|selftest): off", mode);
    if (w.mode == cb::Mode::off) return;
    if (w.mode == cb::Mode::selftest) return selftest();
    apply(w);
}
const std::string& code_blocks_lines() { return lines(); }
bool code_blocks_moved() { return g.moved; }
// leave_on_main: every other thread is paused. 0 = nothing moved or the loader copy is back; else the refusal.
unsigned code_blocks_release() {
    if (!g.moved) return 0;
    // The loader copy is plain heap memory since the swap and nothing wrote it (text has no relocations): its bytes are
    // still the text's, so it is aliased back as it is.
    const uint32_t rc = swap(cb::swap_back(g.plan, g.proc, g.copy));
    if (rc != 0) return rc;  // still on the copy: the caller ends the process (hbloader would abort)
    g.moved = false;
    unmap_stub(g.proc, true);  // (a refused unmap keeps the stub page: the exit's heap check then reports it)
    std::free(g.raw);    // no longer aliased: plain heap again
    g.raw = nullptr;
    return 0;
}
}  // namespace yexp
#endif  // __SWITCH__

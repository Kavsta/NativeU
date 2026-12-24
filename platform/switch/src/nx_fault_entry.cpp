// nxfault (2026-12-23, fable-nxcg T7): Horizon data-abort entry for unchecked guest accesses (runtime/fault_access.h).
//
// The kernel delivers a user exception by jumping to the process entry (crt0) with x0 = exception type and
// x1 = ExceptionInfo* (saved x0-x8, lr 0x48, sp 0x50, pc 0x58, pstate 0x60, ..., far 0x70); x9-x30 and the NEON
// registers are still the faulting thread's. crt0 branches to __libnx_exception_entry; the NRO is linked with
// -Wl,--wrap=__libnx_exception_entry, so that branch lands here first.
//
// A data abort (0x101) whose pc is a fault site (nwii_fault_state: sorted int32 {insn, fixup} pairs relative to
// `anchor`, fault_table.h) is resumed at the site's slow label: write ExceptionInfo.pc, svcReturnFromException(0).
// The kernel restores x0-x8, lr, sp, pstate from ExceptionInfo and pc = the label; nothing else was touched (this
// code uses x0-x8 only, no stack), so the label runs with the exact register state of the faulting access, which
// did not complete. Only one thread per process can be between the abort and the return svc (the kernel's
// exception-thread lock), so the counters need no atomics. Probe nxabort (hw24, 12-23): this form resumes on
// hardware, 1.75 us per fault, 6.5 us with two threads faulting at once.
//
// Anything else (another exception type, a pc outside the table, no table) goes to libnx's own entry
// (__real___libnx_exception_entry) with x0/x1 as the kernel left them: the platform's __libnx_exception_handler
// FATAL line etc. as before.
//
// Placement: section .text.nwii_fault_entry, listed right after libnx's .crt0 in the NRO's section-ordering file
// (platform/switch/CMakeLists.txt), so crt0's `b` reaches it directly. (Not in .crt0 itself: ld put this object's
// .crt0 ahead of libnx's, at offset 0 where the NRO header must be; 12-23 b1 link.) Placed anywhere else, a
// multi-hundred-MiB text needs a range veneer (adrp/add/br x16) between crt0 and here, and that veneer would clobber
// the faulting thread's x16/x17, which svcReturnFromException does not restore (first b1 link, 12-23). The miss
// path's branch to libnx may use a veneer: it only leads to the fatal path, as the stock crt0 branch did. The search itself is nx/fault_entry_asm.h (host-tested: nx_fault_entry_test).
#include "nx/fault_entry_asm.h"

#if defined(__aarch64__)
asm("    .section .text.nwii_fault_entry,\"ax\",%progbits\n"
    "    .global __wrap___libnx_exception_entry\n"
    "    .type __wrap___libnx_exception_entry, %function\n"
    "    .balign 16\n"
    "__wrap___libnx_exception_entry:\n"
    "    cbz x1, 9f\n"
    "    cmp x0, #0x101\n"
    "    b.ne 9f\n"
    "    adrp x3, nwii_fault_state\n"
    "    add x3, x3, :lo12:nwii_fault_state\n"
    NX_FAULT_SEARCH_ASM
    "    mov w0, wzr\n"
    "    svc #0x28\n"            // svcReturnFromException(0)
    "    brk #0x28\n"
    NX_FAULT_MISS_ASM
    "    mov x0, #0x101\n"
    "9:  b __real___libnx_exception_entry\n"
    "    .size __wrap___libnx_exception_entry, .-__wrap___libnx_exception_entry\n"
    "    .text\n");
#endif

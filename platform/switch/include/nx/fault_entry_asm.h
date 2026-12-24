// nxfault (2026-12-23): the fault-site search of the Horizon data-abort entry (src/nx_fault_entry.cpp), as text
// shared with its host test (tests/nx_fault_entry_test.cpp runs the same instructions on an AArch64 Mac).
//
// In:  x1 = ExceptionInfo* (pc at +0x58), x3 = &nwii_fault_state {anchor, count, hits, misses} (fault_table.h).
// Uses x2, x4-x8 only (the kernel restores x0-x8 on svcReturnFromException; x9-x30 / NEON must stay untouched).
// Out: falls through after writing ExceptionInfo.pc = the site's slow label and counting the hit;
//      branches to local label 8 on a miss (table present, pc not in it), to 9 when there is no table.
#pragma once

#define NX_FAULT_SEARCH_ASM                                                                                   \
    "    ldp x4, x5, [x3]\n"          /* anchor, count */                                                     \
    "    cbz x5, 9f\n"                                                                                         \
    "    ldr x2, [x1, #0x58]\n"       /* faulting pc */                                                       \
    "    sub x2, x2, x4\n"                                                                                     \
    "    sxtw x6, w2\n"               /* pc - anchor must fit the int32 entries */                            \
    "    cmp x6, x2\n"                                                                                         \
    "    b.ne 8f\n"                                                                                            \
    "    mov x7, #0\n"                /* lo; x5 = hi */                                                       \
    "1:  cmp x7, x5\n"                                                                                         \
    "    b.hs 8f\n"                                                                                            \
    "    add x8, x7, x5\n"                                                                                     \
    "    lsr x8, x8, #1\n"                                                                                     \
    "    add x6, x4, x8, lsl #3\n"                                                                             \
    "    ldrsw x6, [x6]\n"            /* sites[mid].insn */                                                   \
    "    cmp x6, x2\n"                                                                                         \
    "    b.eq 2f\n"                                                                                            \
    "    b.gt 3f\n"                                                                                            \
    "    add x7, x8, #1\n"                                                                                     \
    "    b 1b\n"                                                                                               \
    "3:  mov x5, x8\n"                                                                                         \
    "    b 1b\n"                                                                                               \
    "2:  add x6, x4, x8, lsl #3\n"                                                                             \
    "    ldrsw x6, [x6, #4]\n"        /* sites[mid].fixup */                                                  \
    "    add x6, x6, x4\n"                                                                                     \
    "    str x6, [x1, #0x58]\n"       /* resume at the slow label */                                          \
    "    ldr x7, [x3, #16]\n"                                                                                  \
    "    add x7, x7, #1\n"                                                                                     \
    "    str x7, [x3, #16]\n"

// The miss counter (label 8's body, before the platform-specific forward).
#define NX_FAULT_MISS_ASM                                                                                     \
    "8:  ldr x7, [x3, #24]\n"                                                                                  \
    "    add x7, x7, #1\n"                                                                                     \
    "    str x7, [x3, #24]\n"

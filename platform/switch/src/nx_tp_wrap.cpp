// nxswhd49 (swhd row 10): -Wl,--wrap=__aarch64_read_tp. NWIIU_NX_TP_CENSUS=1 counts thread_local reads per census
// role (runtime/tp_census.h). Off (nwii_tpc_off == 0): one adrp + ldr + cbnz, then a tail branch to libnx's routine.
//
// The compiler treats `bl __aarch64_read_tp` as clobbering x0 and x30 only (plus what a linker veneer may touch), so
// the wrapper preserves every other register and the flags: the counting path uses x0..x2 (x1/x2 saved), the 1-in-64
// sample path saves x3..x18, x29, x30 and NZCV and calls nwii_tpc_sample, which is built with -mgeneral-regs-only
// (no FP/SIMD register is touched) and uses no TLS and no heap.
#include "runtime/tp_census.h"

#include <cstdint>

extern "C" {
uint64_t nwii_tpc_off = 0;
__attribute__((target("general-regs-only"), used)) void nwii_tpc_sample(nwii::runtime::tpcensus::Block* b,
                                                                       uint64_t lr) {
    // = tpcensus::sample() (tp_census_test covers that one), spelled out here so no inlining across targets
    using namespace nwii::runtime::tpcensus;
    uint32_t h = static_cast<uint32_t>((lr >> 2) * 0x9E3779B1u) & (kSlots - 1);
    for (uint32_t probe = 0; probe < 8; ++probe, h = (h + 1) & (kSlots - 1)) {
        if (b->lr[h] == lr) {
            ++b->n[h];
            return;
        }
        if (b->lr[h] == 0) {
            b->lr[h] = lr;
            b->n[h] = 1;
            return;
        }
    }
    ++b->overflow;
}
}

asm(R"(
    .text
    .global __wrap___aarch64_read_tp
    .type __wrap___aarch64_read_tp, %function
    .balign 16
__wrap___aarch64_read_tp:
    adrp x0, nwii_tpc_off
    ldr  x0, [x0, :lo12:nwii_tpc_off]
    cbnz x0, 1f
    b    __real___aarch64_read_tp
1:
    stp  x1, x2, [sp, #-16]!
    mrs  x1, tpidrro_el0
    ldr  x1, [x1, x0]
    cbz  x1, 9f
    ldr  x2, [x1]
    add  x2, x2, #1
    str  x2, [x1]
    and  x0, x2, #63
    cbnz x0, 9f
    sub  sp, sp, #160
    stp  x3, x4, [sp, #0]
    stp  x5, x6, [sp, #16]
    stp  x7, x8, [sp, #32]
    stp  x9, x10, [sp, #48]
    stp  x11, x12, [sp, #64]
    stp  x13, x14, [sp, #80]
    stp  x15, x16, [sp, #96]
    stp  x17, x18, [sp, #112]
    stp  x29, x30, [sp, #128]
    mrs  x3, nzcv
    str  x3, [sp, #144]
    mov  x0, x1
    mov  x1, x30
    bl   nwii_tpc_sample
    ldr  x3, [sp, #144]
    msr  nzcv, x3
    ldp  x29, x30, [sp, #128]
    ldp  x17, x18, [sp, #112]
    ldp  x15, x16, [sp, #96]
    ldp  x13, x14, [sp, #80]
    ldp  x11, x12, [sp, #64]
    ldp  x9, x10, [sp, #48]
    ldp  x7, x8, [sp, #32]
    ldp  x5, x6, [sp, #16]
    ldp  x3, x4, [sp, #0]
    add  sp, sp, #160
9:
    ldp  x1, x2, [sp], #16
    b    __real___aarch64_read_tp
    .size __wrap___aarch64_read_tp, .-__wrap___aarch64_read_tp
)");

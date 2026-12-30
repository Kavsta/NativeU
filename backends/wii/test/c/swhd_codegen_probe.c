// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// Compiled to assembly only (devkitA64 GCC, -O3, as the Switch title is) by test_recomp_swhd.py's CodegenTest: what the
// build options NX_WII_SWHD_MEM_INLINE and NX_WII_BASE_REG make of SWHD-form code. A function in SWHD's form with
// guest loads and stores between them (so a base read from a variable would have to be read again after each store),
// a float load, and the runtime's entry into it (swhd_glue.h). Synthetic: no game code.
#include "swhd/swhd_glue.h"

void s_probe(Cpu* __restrict c) {
    uint32_t r3 = c->r[3], r4 = c->r[4], r5 = c->r[5];
    for (int i = 0; i < 8; i++) {
        r3 = ld32(r4 + 0x10u);
        st32(r5 + 4u * (uint32_t)i, r3 + 1u);
        r3 = ld32(r4 + 0x14u) ^ r3;
        st16(r5 + 0x40u, (uint16_t)r3);
        c->f[1] = ldf32(r4 + 0x20u) + c->f[1];
    }
    c->r[3] = r3;
}

void f_probe(void) { SWHD_ENTER_FROM_RUNTIME(s_probe); }

// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// Crossings between code from SwitchWakerHD's translator (swhd_ppc.h, s_X(Cpu*)) and everything else (the runtime,
// emit.py's code): included by the title's generated swhd_glue_*.c (translate/swhd_wii.py).
//
// The condition register is one byte per bit (cpu.crb) in SWHD's code and a nibble per field (cpu.cr) everywhere
// else. Every crossing moves it: into crb when the runtime or emit.py's code calls SWHD's, back into cr when SWHD's
// code calls out (hooks, polls, dispatch). The rest of the register file is the same struct on both sides.
#pragma once
#include "swhd_ppc.h"

typedef struct { uint32_t address; PpcFunc run; } SwhdEntry;
typedef struct { uint32_t address; void (*run)(void); } SwhdEmitEntry;  // WII_SWHD_BISECT: emit.py's form
extern const SwhdEntry swhd_table[];
extern const int swhd_table_count;

static inline __attribute__((always_inline)) void swhd_cr_in(Cpu* c) {
  for (int f = 0; f < 8; f++) {
    uint8_t v = c->cr[f];
    c->crb[4 * f + 0] = (v >> 3) & 1; c->crb[4 * f + 1] = (v >> 2) & 1;
    c->crb[4 * f + 2] = (v >> 1) & 1; c->crb[4 * f + 3] = v & 1;
  }
}
static inline __attribute__((always_inline)) void swhd_cr_out(Cpu* c) {
  for (int f = 0; f < 8; f++)
    c->cr[f] = (uint8_t)((c->crb[4 * f] & 1) << 3 | (c->crb[4 * f + 1] & 1) << 2 | (c->crb[4 * f + 2] & 1) << 1 | (c->crb[4 * f + 3] & 1));
}
#define SWHD_CR_IN(c) swhd_cr_in(c)
#define SWHD_CR_OUT(c) swhd_cr_out(c)
// f_x for the rest of the title: emit.py's name, SWHD's code.
#ifdef WII_SWHD_BASE_REG
// (NX_WII_BASE_REG) x28 = the window while SWHD's code runs, the caller's x28 back after (swhd_basereg.h).
#define SWHD_ENTER_FROM_RUNTIME(fn) do {                                                                  \
    unsigned char* base_was_ = swhd_base_reg;                                                             \
    swhd_base_reg = GUEST_BASE;                                                                           \
    swhd_cr_in(&cpu); fn(&cpu); swhd_cr_out(&cpu);                                                        \
    swhd_base_reg = base_was_;                                                                            \
  } while (0)
#else
#define SWHD_ENTER_FROM_RUNTIME(fn) do { swhd_cr_in(&cpu); fn(&cpu); swhd_cr_out(&cpu); } while (0)
#endif

/* This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
 * distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * WII_CPU_MODEL=yoshi (translate/yoshicpu.py): the Yoshi port's guest memory accesses (SwitchWakerHD's
 * runtime/include/ppc.h, swhd-base base/shared2: window + address, no hardware test) for the loads and stores the
 * translation shows can't reach the hardware. Included at the end of swhd_ppc.h when the title's swhd_funcs.h defines
 * WII_CPU_MODEL_YOSHI. Every other access keeps swhd_ppc.h's checked accessors (ld32, st32, ...).
 *
 * Differences from Yoshi's form, for a Wii:
 *   - the address is masked (one AND): the Wii's cached (0x80000000), uncached (0xc0000000) and physical views are
 *     the same memory, and a plain Horizon NRO can't map one memory at several places (Yoshi needs no views);
 *   - plain, not volatile, accesses: Broadway is one core (Yoshi's volatile is for Espresso's three); PPC_LOOP's
 *     barrier stays;
 *   - single-precision loads and stores: swhd_ppc.h's (emit.py's NaN-keeping conversions), as the default model.
 * Results are the default model's for every address outside the hardware block. An unchecked access inside it reaches
 * the window's hardware block, which is never mapped: the Switch runtime refuses a yoshi title unless it isn't
 * (nx_guest_memory.c), and the Mac's fault handler does the access through hw_read / hw_write and logs it
 * (guest_memory.c, yoshi verify). */
#pragma once

#ifdef WII_SWHD_BASE_REG
#define YOSHI_BASE ((uint8_t*)swhd_base_reg)
#else
#define YOSHI_BASE ((uint8_t*)GUEST_BASE)
#endif
#ifndef YOSHI_MASK
#define YOSHI_MASK 0x3fffffffu
#endif
#define YOSHI_MEM static inline __attribute__((always_inline))

YOSHI_MEM uint8_t* yoshi_ptr(uint32_t ea) { return YOSHI_BASE + (ea & YOSHI_MASK); }
YOSHI_MEM uint8_t yld8(uint32_t ea) { return *yoshi_ptr(ea); }
YOSHI_MEM uint16_t yld16(uint32_t ea) { uint16_t v; memcpy(&v, yoshi_ptr(ea), 2); return __builtin_bswap16(v); }
YOSHI_MEM uint32_t yld32(uint32_t ea) { uint32_t v; memcpy(&v, yoshi_ptr(ea), 4); return __builtin_bswap32(v); }
YOSHI_MEM uint64_t yld64(uint32_t ea) { uint64_t v; memcpy(&v, yoshi_ptr(ea), 8); return __builtin_bswap64(v); }
YOSHI_MEM void yst8(uint32_t ea, uint8_t v) { *yoshi_ptr(ea) = v; }
YOSHI_MEM void yst16(uint32_t ea, uint16_t v) { uint16_t s = __builtin_bswap16(v); memcpy(yoshi_ptr(ea), &s, 2); }
YOSHI_MEM void yst32(uint32_t ea, uint32_t v) { uint32_t s = __builtin_bswap32(v); memcpy(yoshi_ptr(ea), &s, 4); }
YOSHI_MEM void yst64(uint32_t ea, uint64_t v) { uint64_t s = __builtin_bswap64(v); memcpy(yoshi_ptr(ea), &s, 8); }
YOSHI_MEM double yldf32(uint32_t ea) { return ppc_lfs_value(yld32(ea)); }
YOSHI_MEM double yldf64(uint32_t ea) { return u64_as_f64(yld64(ea)); }
YOSHI_MEM void ystf32(uint32_t ea, double d) { yst32(ea, ppc_stfs_bits(d)); }
YOSHI_MEM void ystf64(uint32_t ea, double d) { yst64(ea, f64_as_u64(d)); }

/* psq_l / psq_st: swhd_ppc.h's psq_load_l / psq_store_l (same test), the float case's two words unchecked; a quantized
 * GQR takes the same slow path (checked accessors: rare). */
YOSHI_MEM void ypsq_load_l(Cpu* c, double* p0, double* p1, uint32_t ea, int w, int i) {
    if (((PPC_GQR_STATIC_FLOAT >> i) & 1) || __builtin_expect(((PPC_GQR(c, i) >> 16) & 7) < 4, 1)) {
        *p0 = ppc_lfs_value(yld32(ea));
        *p1 = w ? 1.0 : ppc_lfs_value(yld32(ea + 4));
        return;
    }
    psq_load_slow_l(c, p0, p1, ea, w, i);
}
YOSHI_MEM void ypsq_store_l(Cpu* c, double v0, double v1, uint32_t ea, int w, int i) {
    if (((PPC_GQR_STATIC_FLOAT >> i) & 1) || __builtin_expect((PPC_GQR(c, i) & 7) < 4, 1)) {
        yst32(ea, double_to_single_flushed(v0));
        if (!w) yst32(ea + 4, double_to_single_flushed(v1));
        return;
    }
    psq_store_slow_l(c, v0, v1, ea, w, i);
}
YOSHI_MEM void ypsq_load(Cpu* c, int fd, uint32_t ea, int w, int i) { ypsq_load_l(c, &c->f[fd], &c->p[fd], ea, w, i); }
YOSHI_MEM void ypsq_store(Cpu* c, int fs, uint32_t ea, int w, int i) { ypsq_store_l(c, c->f[fs], c->p[fs], ea, w, i); }

/* WII_YOSHI_NO_LR (translate/yoshicpu.py): PPC_SET_LR is left out (WII_SWHD_NO_LR) at direct calls to functions that
 * don't read LR as data; every other call keeps the store. NOT exact: a callee's frame then saves a stale LR (stack
 * walkers, OSReport backtraces see the wrong return address). */
#define PPC_SET_LR_KEEP(c, v) ((c)->lr = (v))

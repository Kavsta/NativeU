/* This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
 * distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * macyoshi-swhdcpu (2026-12-31): the module side of swhd/ppc.h for NativeU's SWHD CPU tier. Compiled into the
 * generated module (tools/swhd_lib.sh) next to the game code, so the hot globals (memory base, reservation
 * buckets, nativelib state) are local to it and the site caches measure offsets from this module's ppc_dispatch.
 * Everything else goes to the runtime in the exe (nwii_swhd_rt_*, runtime/swhd_cpu.h).
 */
#include "ppc.h"

#include <stdlib.h>

typedef void (*NwiiSwhdFn)(Cpu*);
NwiiSwhdFn nwii_swhd_rt_lookup(uint32_t pc);
void nwii_swhd_rt_dynamic(Cpu* c);
void nwii_swhd_rt_yield(Cpu* c, int loop);
void nwii_swhd_rt_fault(Cpu* c, int kind, uint32_t addr, uint32_t insn);
int nwii_swhd_rt_native_rows(void);
uint64_t nwii_swhd_rt_timebase(void);
double nwii_swhd_rt_fres(double x);
double nwii_swhd_rt_frsqrte(double x);

uint8_t* ppc_mem_base_var;
int g_ppc_trace;
uint32_t g_ppc_res_gen[PPC_RES_BUCKETS];
uint8_t g_ppc_res_lock[PPC_RES_BUCKETS];

/* nativelib rows (recomp.py nativelib.py): a row runs its native body while its state byte is 1; 0 asks
 * yexp_nl_on. NWIIU_SWHD_NATIVE=1 turns them on, else the translated game code runs (state 2). */
volatile unsigned char yexp_nl_state[256];
volatile unsigned char yexp_nl_count;
int yexp_nl_on(int row) {
    const int on = nwii_swhd_rt_native_rows();
    if (row >= 0 && row < 256) yexp_nl_state[row] = on ? 1 : 2;
    return on;
}
void yexp_nl_hit(int row) { (void)row; }
/* The fork's heap index (YEXP_HEAPIDX): off (state 2), so the generated code never calls these. */
volatile unsigned char yexp_hx_state = 2;
int yexp_hx_decide(void) { return 0; }
void yexp_hx_free(Cpu* c) { (void)c; abort(); }
void yexp_hx_after_alloc(uint32_t heap, uint32_t p) { (void)heap; (void)p; }
int yexp_hx_alloc(Cpu* c) { (void)c; abort(); }
void yexp_hx_drop(uint32_t heap) { (void)heap; }

void ppc_dispatch(Cpu* c) {
    const NwiiSwhdFn f = nwii_swhd_rt_lookup(c->pc);
    if (f) {
        f(c);
        return;
    }
    nwii_swhd_rt_dynamic(c);
}

/* the newest target first, the previous one second (ppc.h PPC_SITE_FN: offset from ppc_dispatch) */
static void remember(uint64_t* slot, uint32_t pc, NwiiSwhdFn f) {
    const intptr_t off = (intptr_t)f - (intptr_t)&ppc_dispatch;
    if (off != (intptr_t)(int32_t)off) return;
    __atomic_store_n(&slot[1], __atomic_load_n(&slot[0], __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&slot[0], (uint64_t)pc << 32 | (uint32_t)(int32_t)off, __ATOMIC_RELAXED);
}

void ppc_icall_miss(Cpu* c, uint64_t* slot) {
    const NwiiSwhdFn f = nwii_swhd_rt_lookup(c->pc);
    if (!f) { /* an import slot, an HLE stub, code only the interpreter has: not remembered */
        nwii_swhd_rt_dynamic(c);
        return;
    }
    remember(slot, c->pc, f);
    f(c);
}

static void return_now(Cpu* c) { (void)c; }

PpcFunc ppc_ijump_resolve(Cpu* c, uint64_t* slot) {
    const NwiiSwhdFn f = nwii_swhd_rt_lookup(c->pc);
    if (!f) { /* a tail jump to a host target: run it, then straight back to the jump site's caller */
        nwii_swhd_rt_dynamic(c);
        return return_now;
    }
    remember(slot, c->pc, f);
    return f;
}

void ppc_host_call(Cpu* c, PpcFunc fn) { fn(c); }
void ppc_preempt(Cpu* c) { nwii_swhd_rt_yield(c, 0); }
void ppc_preempt_loop(Cpu* c) { nwii_swhd_rt_yield(c, 1); }
void ppc_preempt_again(Cpu* c, PpcFunc self) {
    nwii_swhd_rt_yield(c, 0);
    self(c);
}
void ppc_unimplemented(Cpu* c, uint32_t addr, uint32_t insn) { nwii_swhd_rt_fault(c, 0, addr, insn); }
void ppc_trap(Cpu* c, uint32_t addr) { nwii_swhd_rt_fault(c, 1, addr, 0); }
void ppc_trace_enter(uint32_t addr) { (void)addr; }
uint64_t ppc_timebase(void) { return nwii_swhd_rt_timebase(); }
double ppc_fres(double x) { return nwii_swhd_rt_fres(x); }
double ppc_frsqrte(double x) { return nwii_swhd_rt_frsqrte(x); }

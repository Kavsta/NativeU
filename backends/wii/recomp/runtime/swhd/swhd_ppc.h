/* This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
 * distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * Modified from SwitchWakerHD's runtime/include/ppc.h (swhd-base, MPL-2.0): the helpers the code from its
 * translator (tools/recomp) calls, fitted to this runtime for a Wii program (translate/swhd_wii.py):
 *   - the register file is this runtime's Cpu (cpu.h); swhd_wii.py renames SWHD's fields in the generated text
 *     (f[n].ps0/ps1 -> f[n]/p[n], cr -> crb, xer_* -> so/ov/ca, gqr[i] -> spr[912+i]);
 *   - guest memory is cpu.h's: the 1 GiB window with its mask, and the check that sends the Wii's hardware
 *     registers to hw_read/hw_write (the write-gather pipe included); stack accesses (r1) skip the check as
 *     emit.py's do;
 *   - interrupts: a function entry and a loop turn look at cpu.preempt (set by a ticker and by the runtime when
 *     something is due) and poll there (swhd_glue.h);
 *   - indirect calls and jumps find SWHD's function through swhd_table (a one-entry cache per site), else the
 *     runtime's dispatch;
 *   - the Switch's forms everywhere (EABI trusted: callee-saved registers are not read again after a call, the
 *     return address of a direct call is not stored).
 * Changes are marked "(wii)". */
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "../cpu.h"

typedef void (*PpcFunc)(Cpu*);
/* (wii) the stack pointer as translate/swhd_wii.py writes it (c->r[R1]): kept out of SWHD's register locals */
#define R1 1
/* (wii) the same, as swhd_wii.py writes it with WII_SWHD_NONLEAF_SP=1 (not "c->...": see swhd_wii.py) */
#define PPC_SP (c->r[R1])
#define MUSTTAIL __attribute__((musttail))

/* (wii) the runtime side (swhd_glue.h) */
void swhd_poll(Cpu* c);
void swhd_poll_again(Cpu* c);
void swhd_loop_poll(Cpu* c);
extern PpcFunc swhd_self;
void ppc_dispatch(Cpu* c);
void swhd_icall_miss(Cpu* c, uint32_t t, uint32_t* site_address, PpcFunc* site_function);
PpcFunc swhd_ijump_miss(Cpu* c, uint32_t* site_address, PpcFunc* site_function);
void ppc_unimplemented(Cpu* c, uint32_t addr, uint32_t insn);
void ppc_trap(Cpu* c, uint32_t addr);

/* (wii) build option WII_SWHD_COUNT (dev only, kirbybranchx): counts of the dispatch and interrupt-check paths, printed
 * once a second by the ticker (swhd_glue_title.h). Index: SWHD_N_* below. Off: nothing. Set through the title's C flags
 * (Mac: WII_RECOMP_TITLE_FLAGS=-DWII_SWHD_COUNT); no Switch CMake option on purpose (never in a shipped NRO). */
enum { SWHD_N_ENTER, SWHD_N_LOOP, SWHD_N_ICALL, SWHD_N_ICALL_MISS, SWHD_N_IJUMP, SWHD_N_IJUMP_MISS, SWHD_N_FIND,
       SWHD_N_FIND_SEARCH, SWHD_N_RUNTIME, SWHD_N_POLL_LOOP, SWHD_N_WAYS_MISS, SWHD_N_COUNT };
#ifdef WII_SWHD_COUNT
extern unsigned long swhd_n[SWHD_N_COUNT];
#define SWHD_COUNT(i) ((void)(swhd_n[i]++))
#else
#define SWHD_COUNT(i) ((void)0)
#endif
/* (wii) build option WII_SWHD_ITRACE (dev only, kirbyicache): every indirect call / jump's site and target, for a
 * window of seconds (WII_SWHD_ITRACE=path,start_s,secs at run time), written as pairs for a cache simulation. */
#ifdef WII_SWHD_ITRACE
extern volatile int swhd_itrace_on;
void swhd_itrace(const void* site, uint32_t target);
#define SWHD_ITRACE(site, t) do { if (__builtin_expect(swhd_itrace_on, 0)) swhd_itrace((site), (t)); } while (0)
#else
#define SWHD_ITRACE(site, t) ((void)0)
#endif
#define PPC_HOOK_CALL(c, fn) fn(c)
#ifndef WII_SWHD_ICACHE
/* (wii) indirect call: the last target of this site, else the table (swhd_icall_miss) */
#define PPC_ICALL(c, t) do {                                                                       \
        static uint32_t ia_; static PpcFunc if_;                                                   \
        uint32_t t_ = (t);                                                                         \
        SWHD_COUNT(SWHD_N_ICALL);                                                                  \
        SWHD_ITRACE(&ia_, t_);                                                                     \
        if (__builtin_expect(ia_ == t_ && if_ != 0, 1)) if_(c);                                    \
        else swhd_icall_miss(c, t_, &ia_, &if_);                                                   \
    } while (0)
#define PPC_IJUMP(c) ({                                                                            \
        static uint32_t ja_; static PpcFunc jf_;                                                   \
        SWHD_COUNT(SWHD_N_IJUMP);                                                                  \
        SWHD_ITRACE(&ja_, (c)->pc);                                                                \
        (__builtin_expect(ja_ == (c)->pc && jf_ != 0, 1)) ? jf_ : swhd_ijump_miss((c), &ja_, &jf_);\
    })
#else
/* (wii) build option WII_SWHD_ICACHE=N (2..8; CMake NX_WII_SWHD_ICACHE, default off; kirbyicache): an indirect call /
 * jump site remembers its last N targets, not one (Kirby: 63 of ~490 sites seen call several targets; the one-entry
 * form misses ~10 % of indirect branches, 4 ways ~1.5 %). The inline check is the one-entry form's (entry 0, the most
 * recent target, same 16 bytes). The other entries are looked at out of line (swhd_icall_ways / swhd_ijump_ways,
 * swhd_glue_title.h), which moves a hit to entry 0; a miss finds the function (swhd_find) and pushes it in at entry
 * 0. Only functions from swhd_table go in (fixed code: nothing to invalidate). As in the one-entry form, a site's
 * entries are written only by the thread running SWHD's code. Off: the one-entry form below, unchanged. */
#if WII_SWHD_ICACHE < 2 || WII_SWHD_ICACHE > 8
#error "WII_SWHD_ICACHE: 2..8 targets a site"
#endif
typedef struct { uint32_t a; PpcFunc f; } SwhdWay;
typedef struct { _Alignas(16) SwhdWay w[WII_SWHD_ICACHE]; } SwhdSite;
void swhd_icall_ways(Cpu* c, uint32_t t, SwhdSite* site);
PpcFunc swhd_ijump_ways(Cpu* c, SwhdSite* site);
#define PPC_ICALL(c, t) do {                                                                       \
        static SwhdSite is_;                                                                       \
        uint32_t t_ = (t);                                                                         \
        SWHD_COUNT(SWHD_N_ICALL);                                                                  \
        SWHD_ITRACE(&is_, t_);                                                                     \
        if (__builtin_expect(is_.w[0].a == t_ && is_.w[0].f != 0, 1)) is_.w[0].f(c);               \
        else swhd_icall_ways(c, t_, &is_);                                                         \
    } while (0)
#define PPC_IJUMP(c) ({                                                                            \
        static SwhdSite js_;                                                                       \
        SWHD_COUNT(SWHD_N_IJUMP);                                                                  \
        SWHD_ITRACE(&js_, (c)->pc);                                                                \
        (__builtin_expect(js_.w[0].a == (c)->pc && js_.w[0].f != 0, 1)) ? js_.w[0].f : swhd_ijump_ways((c), &js_);\
    })
#endif

/* (wii) a debugging build (WII_SWHD_BISECT_BUILD=1 at translation): a function whose address is in
 * WII_SWHD_EMIT=lo-hi runs emit.py's form instead (swhd_emit_form), to find one SWHD's form gets wrong. */
#ifdef WII_SWHD_BISECT
extern uint32_t swhd_emit_lo, swhd_emit_hi;
int swhd_emit_form(Cpu* c, uint32_t address);
#define SWHD_BISECT_CHECK(a) do {                                                                  \
        if (__builtin_expect((uint32_t)(a) - swhd_emit_lo < swhd_emit_hi - swhd_emit_lo, 0) && swhd_emit_form(c, (a))) return; \
    } while (0)
#else
#define SWHD_BISECT_CHECK(a) ((void)0)
#endif
/* (wii, kirbygoto) translate/entryhooks.py: the first line of each function a title's profile names (`hook ADDR ROLE`),
 * before the interrupt check and the argument loads. The pointer lives in the title's last glue part; 0 = nothing. */
extern void (*volatile wii_entry_hook)(Cpu* c, uint32_t address);
/* (kirbysmooth) a second pointer for the same entries, so a watcher (runtime/smooth.c: which stage starts) and the
 * hook's owner (the direct level entry) don't have to know each other. */
extern void (*volatile wii_entry_watch)(Cpu* c, uint32_t address);
#define PPC_ENTRY_HOOK(c, a) do {                                             \
        void (*h_)(Cpu*, uint32_t) = wii_entry_hook;                          \
        if (__builtin_expect(h_ != 0, 0)) h_((c), (a));                       \
        void (*w_)(Cpu*, uint32_t) = wii_entry_watch;                         \
        if (__builtin_expect(w_ != 0, 0)) w_((c), (a));                       \
    } while (0)
/* (kirbysmooth) `skip ADDR ROLE` profile lines: the runtime may have the function return at its entry (it sets the
 * result registers itself). 0 until the runtime sets it; nonzero result = return now. Used as
 * `if (PPC_ENTRY_SKIP(c, a)) return;` before anything else in the body. */
extern int (*volatile wii_entry_skip)(Cpu* c, uint32_t address);
static inline __attribute__((always_inline)) int ppc_entry_skip(Cpu* c, uint32_t a) {
    int (*s_)(Cpu*, uint32_t) = wii_entry_skip;
    return __builtin_expect(s_ != 0, 0) && s_(c, a);
}
#define PPC_ENTRY_SKIP(c, a) ppc_entry_skip((c), (a))
/* (wii) interrupts at a function entry: cpu.preempt, not a count kept in memory */
#define PPC_ENTER(a) do {                                                     \
        SWHD_BISECT_CHECK(a);                                                 \
        SWHD_COUNT(SWHD_N_ENTER);                                             \
        if (__builtin_expect(c->preempt, 0)) swhd_poll(c);                    \
    } while (0)
#define PPC_ENTER_FN(a, self) do {                                            \
        SWHD_BISECT_CHECK(a);                                                 \
        SWHD_COUNT(SWHD_N_ENTER);                                             \
        if (__builtin_expect(c->preempt, 0)) { swhd_self = self; MUSTTAIL return swhd_poll_again(c); } \
    } while (0)
/* (wii) loop turn: a compiler barrier (guest memory read again, see SWHD's text) and the same check; the slow
 * path polls as an entry does (the stack pointer is always in the register file, see R1) */
#define PPC_LOOP() do {                                                       \
        __asm__ __volatile__("" ::: "memory");                                \
        SWHD_COUNT(SWHD_N_LOOP);                                              \
        if (__builtin_expect(c->preempt, 0)) swhd_loop_poll(c);               \
    } while (0)

/* (wii) WII_SWHD_GQR_STATIC (translate/swhd_gqr.py): a function's first body takes GQR0 as plain floats, loads and
 * stores (the type fields' top bit clear in both halves, psq_load_l's and psq_store_l's test); these look at the
 * register and go on in the second body when it isn't. A loop turn looks only after a poll. */
#if defined(__GNUC__) && !defined(__clang__)
#define PPC_COLD_LABEL __attribute__((cold))
#else
#define PPC_COLD_LABEL ((void)0)
#endif
#ifdef WII_SWHD_SPLIT_COLD
/* (build option NX_WII_SPLIT_COLD) GCC moves only what surely calls a cold function out of the hot section, and what
 * is reached from there alone: so every way into a second body calls this one, which does nothing. */
static __attribute__((noinline, cold, unused)) void swhd_cold_here(void) { __asm__ __volatile__(""); }
#else
#define swhd_cold_here() ((void)0)
#endif
#define PPC_GQR0_PLAIN(c) (((c)->spr[912] & 0x00040004u) == 0)
#define PPC_CHECK_GQR0(general) do {                                          \
        if (__builtin_expect(!PPC_GQR0_PLAIN(c), 0)) { swhd_cold_here(); goto general; } \
    } while (0)
#define PPC_LOOP_GQR0(leave) do {                                             \
        __asm__ __volatile__("" ::: "memory");                                \
        SWHD_COUNT(SWHD_N_LOOP);                                              \
        if (__builtin_expect(c->preempt, 0)) {                                \
            swhd_loop_poll(c);                                                \
            if (!PPC_GQR0_PLAIN(c)) { swhd_cold_here(); leave; }              \
        }                                                                     \
    } while (0)

/* (wii, kirbyregcc) WII_REGCC=1 at translation (swhd-base regcc.py): a fast body s_X_rc(c, r3..r(2+k)) has its k
 * arguments only in its parameters. Its entry check stores them in the register file before the poll (the handler, a context save or a
 * thread switch sees the whole file, as at any entry) and reads them back after it (the handler or the context that
 * was loaded may have changed them); no tail call to swhd_poll_again, the signature is not Cpu*'s. The two forms poll
 * as PPC_ENTER and PPC_ENTER_FN do: once, or (the frame-free form, which PPC_ENTER_FN enters again) until clear. */
#ifndef PPC_ENTER_RC  /* (a test may give its own: test_recomp_regcc.py's mutant) */
#define PPC_ENTER_RC(a, k) do {                                               \
        if (__builtin_expect(c->preempt, 0)) { PPC_RC_SPILL(c, k); swhd_poll(c); PPC_RC_FILL(c, k); } \
    } while (0)
#endif
#ifndef PPC_ENTER_FN_RC
#define PPC_ENTER_FN_RC(a, k) do {                                            \
        while (__builtin_expect(c->preempt, 0)) { PPC_RC_SPILL(c, k); swhd_poll(c); PPC_RC_FILL(c, k); } \
    } while (0)
#endif

/* Callee-saved registers held in locals across a call (SWHD's leaflocal.py). The default trusts the PowerPC EABI
 * as SWHD's Switch build does. WII_SWHD_SAFE_EABI: SWHD's desktop form (written back before a call, read again
 * after). WII_SWHD_NONLEAF_CHECK: written back, and a callee that changed one is reported (swhd_keep_failed).
 * (wii) A tree translated with WII_SWHD_NONLEAF_SP (swhd_funcs.h defines it before this header) takes WII_SWHD_WB_SAVED
 * unless WII_SWHD_TRUST_EABI asks for SWHD's trusting form. */
#if defined(WII_SWHD_WB_SAVED) && defined(WII_SWHD_SAFE_EABI)
#error "WII_SWHD_WB_SAVED and WII_SWHD_SAFE_EABI: pick one"
#endif
#if defined(WII_SWHD_NONLEAF_SP) && !defined(WII_SWHD_TRUST_EABI) && !defined(WII_SWHD_SAFE_EABI) && !defined(WII_SWHD_WB_SAVED)
#define WII_SWHD_WB_SAVED 1
#endif
#if defined(WII_SWHD_NONLEAF_CHECK)
void swhd_keep_failed(Cpu* c, int reg, uint32_t fn);
#define PPC_KEEP_R(c, n, v, fn) do { if ((c)->r[n] != (v)) swhd_keep_failed(c, n, fn), (v) = (c)->r[n]; } while (0)
#define PPC_KEEP_F(c, n, v0, v1, fn) do {                                                                 \
        double a_ = (c)->f[n], b_ = (c)->p[n], x_ = (v0), y_ = (v1);                                     \
        if (memcmp(&a_, &x_, 8) || memcmp(&b_, &y_, 8)) swhd_keep_failed(c, 32 + (n), fn), (v0) = a_, (v1) = b_; \
    } while (0)
#define PPC_WB_SAVED(x) ((void)(x))
#define PPC_RELOAD_SKIPPED(...) __VA_ARGS__
#elif defined(WII_SWHD_WB_SAVED)
/* (wii) build option NX_WII_SWHD_WB_SAVED: the registers a call's write-back elision left in locals are stored before
 * the call (the callee, an interrupt or a context save then reads the caller's values from the register file, and a
 * callee that saves a callee-saved register on the stack saves the right value), but not read again after it (the
 * EABI's promise that the callee puts them back). With translate/swhd_wii.py's WII_SWHD_NONLEAF_SP most functions
 * with calls keep registers in locals: this keeps guest memory and the register file as emit.py's code leaves them at
 * every call (at a preempt poll inside a function, PPC_ENTER / PPC_LOOP, registers may still be only in locals: an
 * interrupt's saved context then holds older values of them, as with SWHD's leaf functions). */
#define PPC_KEEP_R(c, n, v, fn) ((void)0)
#define PPC_KEEP_F(c, n, v0, v1, fn) ((void)0)
#define PPC_WB_SAVED(x) ((void)(x))
#define PPC_RELOAD_SKIPPED(...)
#elif defined(WII_SWHD_SAFE_EABI)
#define PPC_KEEP_R(c, n, v, fn) ((v) = (c)->r[n])
#define PPC_KEEP_F(c, n, v0, v1, fn) ((v0) = (c)->f[n], (v1) = (c)->p[n])
#define PPC_WB_SAVED(x) ((void)(x))
#define PPC_RELOAD_SKIPPED(...) __VA_ARGS__
#else
#define PPC_KEEP_R(c, n, v, fn) ((void)0)
#define PPC_KEEP_F(c, n, v0, v1, fn) ((void)0)
#define PPC_WB_SAVED(x) ((void)0)
#define PPC_RELOAD_SKIPPED(...)
#endif
/* (wii) the return address is stored as the processor does: the game's frames keep it (backtraces, OSReport),
 * and the runtime reads it (OSSaveContext's resume point, setjmp). WII_SWHD_NO_LR elides it as SWHD does. */
#ifdef WII_SWHD_NO_LR
#define PPC_SET_LR(c, v) ((void)0)
#else
#define PPC_SET_LR(c, v) ((c)->lr = (v))
#endif
#define PPC_CR_DEAD(c, i) ((void)0)
#define PPC_CRL_DEAD(p) ((void)0)

/* ---- memory (wii: cpu.h's accessors) ---- */
#if defined(WII_SWHD_MEM_INLINE) || defined(WII_SWHD_BASE_REG)
/* (wii) build options (backends/wii/platform/switch CMakeLists.txt, all off by default): SWHD's code gets its own
 * accessors, with the same results as cpu.h's: the memory path written here, the hardware path one call to cpu.h's
 * accessor (hw_read / hw_write and the inline pipe append, as before).
 *   WII_SWHD_MEM_INLINE: the memory path always inline. GCC -O3 left 274 out-of-line copies of rd32 / wr32 / ldf32
 *     in the hw9 NRO (with the pipe append inline, wr32 was over its limit): a call per guest access, and the
 *     caller's registers spilled around it.
 *   WII_SWHD_BASE_REG: the window's address is x28 (swhd_basereg.h, forced first into every title file; every file
 *     of the program -ffixed-x28), set by each crossing from the runtime (swhd_glue.h). Without it the base is the
 *     variable guest_window, read again after every guest store (a store might change it). */
#ifdef WII_SWHD_MEM_INLINE
#define SWHD_MEM static inline __attribute__((always_inline))
#else
#define SWHD_MEM static inline
#endif
#ifdef WII_SWHD_BASE_REG
#define SWHD_BASE ((uint8_t*)swhd_base_reg)
#else
#define SWHD_BASE GUEST_BASE
#endif
static inline __attribute__((always_inline)) uint8_t* swhd_flat(uint32_t ea) { return SWHD_BASE + (ea & 0x3fffffffu); }
/* cpu.h's is_hardware, always inline (test_swhd_mem.c compares every access with cpu.h's) */
static inline __attribute__((always_inline)) int swhd_is_hw(uint32_t ea) { return (ea & 0x38000000u) == 0x08000000u; }
/* the hardware path (not marked cold: stores to the write-gather pipe are frequent in drawing code). With
 * WII_SWHD_MEM_INLINE on AArch64 it keeps q8-q23 whole (the vector calling convention), so a function's float
 * locals stay in registers across these calls instead of going to the stack around each guest access (the hw9
 * audio kernel 80681680: 794 stack loads in its body for 13 such calls). */
#if defined(WII_SWHD_MEM_INLINE) && defined(__aarch64__)
#define SWHD_HW_PATH __attribute__((noinline, aarch64_vector_pcs))
#else
#define SWHD_HW_PATH __attribute__((noinline))
#endif
static SWHD_HW_PATH uint32_t swhd_hw_ld(uint32_t ea, int bytes) {
    return bytes == 1 ? rd8(ea) : bytes == 2 ? rd16(ea) : rd32(ea);
}
static SWHD_HW_PATH uint64_t swhd_hw_ld64(uint32_t ea) { return rd64(ea); }
static SWHD_HW_PATH void swhd_hw_st(uint32_t ea, uint32_t v, int bytes) {
    if (bytes == 1) wr8(ea, v); else if (bytes == 2) wr16(ea, v); else wr32(ea, v);
}
static SWHD_HW_PATH void swhd_hw_st64(uint32_t ea, uint64_t v) { wr64(ea, v); }
static inline uint8_t* ppc_ptr(uint32_t ea) { return swhd_flat(ea); }
SWHD_MEM uint8_t ld8(uint32_t ea) {
    if (__builtin_expect(swhd_is_hw(ea), 0)) return (uint8_t)swhd_hw_ld(ea, 1);
    return *swhd_flat(ea);
}
SWHD_MEM uint16_t ld16(uint32_t ea) {
    if (__builtin_expect(swhd_is_hw(ea), 0)) return (uint16_t)swhd_hw_ld(ea, 2);
    uint16_t v; memcpy(&v, swhd_flat(ea), 2); return __builtin_bswap16(v);
}
SWHD_MEM uint32_t ld32(uint32_t ea) {
    if (__builtin_expect(swhd_is_hw(ea), 0)) return swhd_hw_ld(ea, 4);
    uint32_t v; memcpy(&v, swhd_flat(ea), 4); return __builtin_bswap32(v);
}
SWHD_MEM uint64_t ld64(uint32_t ea) {
    if (__builtin_expect(swhd_is_hw(ea), 0)) return swhd_hw_ld64(ea);
    uint64_t v; memcpy(&v, swhd_flat(ea), 8); return __builtin_bswap64(v);
}
SWHD_MEM void st8(uint32_t ea, uint8_t v) {
    if (__builtin_expect(swhd_is_hw(ea), 0)) { swhd_hw_st(ea, v, 1); return; }
    *swhd_flat(ea) = v;
}
SWHD_MEM void st16(uint32_t ea, uint16_t v) {
    if (__builtin_expect(swhd_is_hw(ea), 0)) { swhd_hw_st(ea, v, 2); return; }
    uint16_t s = __builtin_bswap16(v); memcpy(swhd_flat(ea), &s, 2);
}
SWHD_MEM void st32(uint32_t ea, uint32_t v) {
    if (__builtin_expect(swhd_is_hw(ea), 0)) { swhd_hw_st(ea, v, 4); return; }
    uint32_t s = __builtin_bswap32(v); memcpy(swhd_flat(ea), &s, 4);
}
SWHD_MEM void st64(uint32_t ea, uint64_t v) {
    if (__builtin_expect(swhd_is_hw(ea), 0)) { swhd_hw_st64(ea, v); return; }
    uint64_t s = __builtin_bswap64(v); memcpy(swhd_flat(ea), &s, 8);
}
/* the stack (r1): always memory, no check (emit.py's rd*s / wr*s) */
SWHD_MEM uint8_t ld8s(uint32_t ea) { return *swhd_flat(ea); }
SWHD_MEM uint16_t ld16s(uint32_t ea) { uint16_t v; memcpy(&v, swhd_flat(ea), 2); return __builtin_bswap16(v); }
SWHD_MEM uint32_t ld32s(uint32_t ea) { uint32_t v; memcpy(&v, swhd_flat(ea), 4); return __builtin_bswap32(v); }
SWHD_MEM uint64_t ld64s(uint32_t ea) { uint64_t v; memcpy(&v, swhd_flat(ea), 8); return __builtin_bswap64(v); }
SWHD_MEM void st8s(uint32_t ea, uint8_t v) { *swhd_flat(ea) = v; }
SWHD_MEM void st16s(uint32_t ea, uint16_t v) { uint16_t s = __builtin_bswap16(v); memcpy(swhd_flat(ea), &s, 2); }
SWHD_MEM void st32s(uint32_t ea, uint32_t v) { uint32_t s = __builtin_bswap32(v); memcpy(swhd_flat(ea), &s, 4); }
SWHD_MEM void st64s(uint32_t ea, uint64_t v) { uint64_t s = __builtin_bswap64(v); memcpy(swhd_flat(ea), &s, 8); }
#else
static inline uint8_t* ppc_ptr(uint32_t ea) { return flat(ea); }
static inline uint8_t ld8(uint32_t ea) { return (uint8_t)rd8(ea); }
static inline uint16_t ld16(uint32_t ea) { return (uint16_t)rd16(ea); }
static inline uint32_t ld32(uint32_t ea) { return rd32(ea); }
static inline uint64_t ld64(uint32_t ea) { return rd64(ea); }
static inline void st8(uint32_t ea, uint8_t v) { wr8(ea, v); }
static inline void st16(uint32_t ea, uint16_t v) { wr16(ea, v); }
static inline void st32(uint32_t ea, uint32_t v) { wr32(ea, v); }
static inline void st64(uint32_t ea, uint64_t v) { wr64(ea, v); }
static inline uint8_t ld8s(uint32_t ea) { return (uint8_t)rd8s(ea); }
static inline uint16_t ld16s(uint32_t ea) { return (uint16_t)rd16s(ea); }
static inline uint32_t ld32s(uint32_t ea) { return rd32s(ea); }
static inline uint64_t ld64s(uint32_t ea) { return rd64s(ea); }
static inline void st8s(uint32_t ea, uint8_t v) { wr8s(ea, v); }
static inline void st16s(uint32_t ea, uint16_t v) { wr16s(ea, v); }
static inline void st32s(uint32_t ea, uint32_t v) { wr32s(ea, v); }
static inline void st64s(uint32_t ea, uint64_t v) { wr64s(ea, v); }
#define SWHD_MEM static inline
#endif
/* ---- bit casts ---- */
static inline __attribute__((always_inline)) double u64_as_f64(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static inline __attribute__((always_inline)) uint64_t f64_as_u64(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static inline __attribute__((always_inline)) float u32_as_f32(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline __attribute__((always_inline)) uint32_t f32_as_u32(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
#define snan_chk32(b, ea, kind) (b)
#define snan_chk64(d, ea, kind) (d)

/* (wii) single-precision loads and stores: emit.py's conversions (cpu.h), which keep a NaN's bits */
#if defined(WII_YOSHI_HOST_F32)
/* (kirbyyoshicpu) WII_CPU_MODEL=yoshi + WII_YOSHI_HOST_F32 (yoshi_mem.h): Yoshi's Switch form, the host's conversions.
 * NOT exact: a signalling NaN comes back quiet, and a double that isn't a single is rounded, not truncated. */
static inline __attribute__((always_inline)) double ppc_lfs_value(uint32_t v) { return (double)u32_as_f32(v); }
static inline __attribute__((always_inline)) uint32_t ppc_stfs_bits(double d) { return f32_as_u32((float)d); }
#elif defined(WII_SWHD_MEM_INLINE)
/* (wii) cpu.h's single_to_double / double_to_single, always inline (GCC left single_to_double out of line in the
 * hw9 NRO's large functions: 137 calls in 80244DD8); test_swhd_glue.c and test_swhd_mem.c compare them with cpu.h's */
static inline __attribute__((always_inline)) double ppc_lfs_value(uint32_t v) {
    if (__builtin_expect((v & 0x7f800000u) == 0x7f800000u, 0))
        return u64_as_f64((uint64_t)(v & 0x80000000u) << 32 | 0x7ff0000000000000ull | (uint64_t)(v & 0x007fffffu) << 29);
    return (double)u32_as_f32(v);
}
static inline __attribute__((always_inline)) uint32_t ppc_stfs_bits(double d) {
    if (__builtin_expect(d != d, 0)) {
        uint64_t x = f64_as_u64(d);
        return (uint32_t)((x >> 32) & 0xc0000000u) | (uint32_t)((x >> 29) & 0x3fffffffu);
    }
    return f32_as_u32((float)d);
}
#else
static inline uint32_t ppc_stfs_bits(double d) { return double_to_single(d); }
static inline double ppc_lfs_value(uint32_t w) { return single_to_double(w); }
#endif
SWHD_MEM double ldf32(uint32_t ea) { return ppc_lfs_value(ld32(ea)); }
SWHD_MEM double ldf64(uint32_t ea) { return u64_as_f64(ld64(ea)); }
SWHD_MEM void stf32(uint32_t ea, double d) { st32(ea, ppc_stfs_bits(d)); }
SWHD_MEM void stf64(uint32_t ea, double d) { st64(ea, f64_as_u64(d)); }
SWHD_MEM double ldf32s(uint32_t ea) { return ppc_lfs_value(ld32s(ea)); }
SWHD_MEM double ldf64s(uint32_t ea) { return u64_as_f64(ld64s(ea)); }
SWHD_MEM void stf32s(uint32_t ea, double d) { st32s(ea, ppc_stfs_bits(d)); }
SWHD_MEM void stf64s(uint32_t ea, double d) { st64s(ea, f64_as_u64(d)); }

#ifdef WII_SWHD_FIFO_FAST
/* (kirbywgpipe) WII_SWHD_FIFO_FAST=1 (translate/fifofast.py; swhd_funcs.h defines this): stores whose address is
 * `rX + 0xFFFF8000u` (the write-gather port 0xCC008000 through lis rX, 0xCC01, the GX library's form) take cpu.h
 * pipe_append's first branch, the linear window, here inline: no hardware test, no call to swhd_hw_st, and a run of
 * such stores (consecutive instruction lines, one base) tests the window once and writes its bytes with plain stores.
 * Anything else (the address not the port, the window closed or too short for the whole run) runs the original
 * accessors, which are the same path as before (the window test again, then the burst, then hw_write): the state
 * the fast path leaves is the one the stores one by one would have left, as they would all have taken the window.
 * Without WII_RECOMP_PIPE_INLINE (no inline pipe: every pipe store is hw_write) the fast path is never taken.
 * lin_at / lin_end are read as two relaxed loads (not a pair: a 16-byte load after the last 8-byte store of lin_at
 * can't be forwarded on the A57) and are only written by the game's thread (gx_fifo.c's window functions). */
#define SWHD_FIFO static inline __attribute__((always_inline))
#ifdef WII_SWHD_FIFO_COUNT
/* (a Mac count build, title flag -DWII_SWHD_FIFO_COUNT) calls / bytes / not taken, a line every 2^20 calls */
#include <stdio.h>
#include <time.h>
__attribute__((weak)) uint64_t swhd_fifo_counts[3];
static __attribute__((noinline)) void swhd_fifo_count_line(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    fprintf(stderr, "fifo-count t=%.3f calls %llu bytes %llu missed %llu\n", t.tv_sec + t.tv_nsec * 1e-9,
            (unsigned long long)swhd_fifo_counts[0], (unsigned long long)swhd_fifo_counts[1],
            (unsigned long long)swhd_fifo_counts[2]);
}
#define SWHD_FIFO_COUNT(n, hit) do { swhd_fifo_counts[1] += (n); swhd_fifo_counts[2] += !(hit); \
    if ((++swhd_fifo_counts[0] & 0xfffff) == 0) swhd_fifo_count_line(); } while (0)
#else
#define SWHD_FIFO_COUNT(n, hit) ((void)0)
#endif
/* The window's next `n` bytes if the address is the port and they all fit, else 0 (the original path). */
SWHD_FIFO uint8_t* swhd_fifo_room(uint32_t ea, uint32_t n) {
#ifdef WII_RECOMP_PIPE_INLINE
    if (__builtin_expect(ea - 0xcc008000u < 0x1000u, 1)) {
        uint8_t* at = __atomic_load_n(&gx_pipe.lin_at, __ATOMIC_RELAXED);
        uint8_t* end = __atomic_load_n(&gx_pipe.lin_end, __ATOMIC_RELAXED);
        int hit = (uintptr_t)end - (uintptr_t)at >= (uintptr_t)n;
        SWHD_FIFO_COUNT(n, hit);
        if (__builtin_expect(hit, 1)) return at;
    }
#else
    (void)ea; (void)n;
#endif
    return 0;
}
SWHD_FIFO void swhd_fifo_done(uint8_t* at) { __atomic_store_n(&gx_pipe.lin_at, at, __ATOMIC_RELAXED); }
/* pipe_append's bytes (its value already cut to the store's width by the accessor's parameter type) */
SWHD_FIFO void swhd_fifo_put8(uint8_t* p, uint8_t v) { p[0] = v; }
SWHD_FIFO void swhd_fifo_put16(uint8_t* p, uint16_t v) { uint16_t s = __builtin_bswap16(v); memcpy(p, &s, 2); }
SWHD_FIFO void swhd_fifo_put32(uint8_t* p, uint32_t v) { uint32_t s = __builtin_bswap32(v); memcpy(p, &s, 4); }
SWHD_FIFO void swhd_fifo_putf32(uint8_t* p, double d) { swhd_fifo_put32(p, ppc_stfs_bits(d)); }
#ifdef WII_SWHD_FIFO_CHECK
/* (a dev translation, WII_FIFO_FAST_CHECK=1) the fast bytes are written and kept, lin_at left where it was, then the
 * original stores run (the word-off path the game sees) and the window must hold the same bytes, lin_at past them. */
#include <stdio.h>
__attribute__((weak)) uint64_t swhd_fifo_checks[4];  /* checked, differing, bytes, too long to check */
__attribute__((weak)) uint8_t swhd_fifo_shadow[1024];
SWHD_FIFO void swhd_fifo_check_begin(uint8_t* at, uint32_t n) { if (n <= sizeof swhd_fifo_shadow) memcpy(swhd_fifo_shadow, at, n); }
static __attribute__((noinline)) void swhd_fifo_check_end(uint8_t* at, uint32_t n) {
    if (n > sizeof swhd_fifo_shadow) { swhd_fifo_checks[3]++; return; }
    int differ = memcmp(swhd_fifo_shadow, at, n) != 0 || gx_pipe.lin_at != at + n;
    swhd_fifo_checks[0]++, swhd_fifo_checks[1] += differ, swhd_fifo_checks[2] += n;
    if (differ && swhd_fifo_checks[1] <= 20)
        fprintf(stderr, "fifo-check DIFFER: %u bytes, window %s\n", n, gx_pipe.lin_at != at + n ? "moved otherwise" : "bytes differ");
    if ((swhd_fifo_checks[0] & 0xfffff) == 0 || (differ && swhd_fifo_checks[1] <= 20))
        fprintf(stderr, "fifo-check: checked %llu, differ %llu, bytes %llu, unchecked long %llu\n", (unsigned long long)swhd_fifo_checks[0],
                (unsigned long long)swhd_fifo_checks[1], (unsigned long long)swhd_fifo_checks[2], (unsigned long long)swhd_fifo_checks[3]);
}
#define SWHD_FIFO_SINGLE(name, type, n, put, slow) \
    SWHD_FIFO void name(uint32_t ea, type v) { \
        uint8_t* p = swhd_fifo_room(ea, n); \
        if (p) { put(p, v); swhd_fifo_check_begin(p, n); } \
        slow(ea, v); \
        if (p) swhd_fifo_check_end(p, n); \
    }
#else
#define SWHD_FIFO_SINGLE(name, type, n, put, slow) \
    SWHD_FIFO void name(uint32_t ea, type v) { \
        uint8_t* p = swhd_fifo_room(ea, n); \
        if (p) { put(p, v); swhd_fifo_done(p + n); } else slow(ea, v); \
    }
#endif
/* one store (a line with other statements, or a store alone): st8 / st16 / st32 / stf32 with the same parameters */
SWHD_FIFO_SINGLE(swhd_fifo_st8, uint8_t, 1, swhd_fifo_put8, st8)
SWHD_FIFO_SINGLE(swhd_fifo_st16, uint16_t, 2, swhd_fifo_put16, st16)
SWHD_FIFO_SINGLE(swhd_fifo_st32, uint32_t, 4, swhd_fifo_put32, st32)
SWHD_FIFO_SINGLE(swhd_fifo_stf32, double, 4, swhd_fifo_putf32, stf32)
#endif

/* ---- integer helpers ---- */
static inline uint32_t rotl32(uint32_t v, uint32_t sh) { sh &= 31; return sh ? (v << sh) | (v >> (32 - sh)) : v; }

static inline void cr_set_s(Cpu* c, int f, int32_t a, int32_t b) {
    c->crb[4 * f + 0] = a < b; c->crb[4 * f + 1] = a > b; c->crb[4 * f + 2] = a == b; c->crb[4 * f + 3] = (uint8_t)c->so;
}
static inline void cr_set_u(Cpu* c, int f, uint32_t a, uint32_t b) {
    c->crb[4 * f + 0] = a < b; c->crb[4 * f + 1] = a > b; c->crb[4 * f + 2] = a == b; c->crb[4 * f + 3] = (uint8_t)c->so;
}
static inline void cr0_rc(Cpu* c, uint32_t v) { cr_set_s(c, 0, (int32_t)v, 0); }
static inline __attribute__((always_inline)) void cr_set_s_m(Cpu* c, int f, int32_t a, int32_t b, int m) {
    if (m & 1) c->crb[4 * f + 0] = a < b;
    if (m & 2) c->crb[4 * f + 1] = a > b;
    if (m & 4) c->crb[4 * f + 2] = a == b;
    if (m & 8) c->crb[4 * f + 3] = (uint8_t)c->so;
}
static inline __attribute__((always_inline)) void cr_set_u_m(Cpu* c, int f, uint32_t a, uint32_t b, int m) {
    if (m & 1) c->crb[4 * f + 0] = a < b;
    if (m & 2) c->crb[4 * f + 1] = a > b;
    if (m & 4) c->crb[4 * f + 2] = a == b;
    if (m & 8) c->crb[4 * f + 3] = (uint8_t)c->so;
}
static inline __attribute__((always_inline)) void cr0_rc_m(Cpu* c, uint32_t v, int m) { cr_set_s_m(c, 0, (int32_t)v, 0, m); }

static inline uint32_t ppc_divw(uint32_t a, uint32_t b) {
    if (b == 0 || (a == 0x80000000u && b == 0xFFFFFFFFu)) return ((int32_t)a < 0) ? 0xFFFFFFFFu : 0;
    return (uint32_t)((int32_t)a / (int32_t)b);
}
static inline uint32_t ppc_divwu(uint32_t a, uint32_t b) { return b ? a / b : 0; }

static inline uint32_t ppc_cr_pack8(const uint8_t* p) {
    uint64_t x;
    memcpy(&x, p, 8);
    return (uint32_t)(((x & 0x0101010101010101ull) * 0x8040201008040201ull) >> 56);
}
static inline __attribute__((always_inline)) uint32_t ppc_mfcr(const Cpu* c) {
    return ppc_cr_pack8(c->crb) << 24 | ppc_cr_pack8(c->crb + 8) << 16 | ppc_cr_pack8(c->crb + 16) << 8 | ppc_cr_pack8(c->crb + 24);
}
/* (kirbyhotfn) WII_SWHD_MFCR_BIT=1 (translate/hotfn.py): mfcr directly followed by an rlwinm taking one bit,
 * rotl32(ppc_mfcr(c), n) & 1, is CR bit (n + 31) & 31: its byte's low bit, as ppc_cr_pack8 takes it (n 1..31). */
#ifdef WII_SWHD_HOTFN_CHECK
/* (a dev translation, WII_SWHD_HOTFN_CHECK=1) both ways, compared: "hotfn-check" lines on stderr */
#include <stdio.h>
__attribute__((weak)) uint64_t swhd_hotfn_checks[4];  /* mfcr bits checked, differing; clean registers checked, differing */
static __attribute__((noinline, unused)) void swhd_hotfn_report(int kind, int n, uint32_t pc) {
    swhd_hotfn_checks[2 * kind + 1]++;
    if (swhd_hotfn_checks[2 * kind + 1] <= 20)
        fprintf(stderr, "hotfn-check DIFFER: %s %d (lr %08x)\n", kind ? "clean register" : "mfcr bit", n, pc);
}
__attribute__((weak, unused)) void swhd_hotfn_summary(void) {
    fprintf(stderr, "hotfn-check: mfcr bits %llu (differ %llu), clean registers %llu (differ %llu)\n",
            (unsigned long long)swhd_hotfn_checks[0], (unsigned long long)swhd_hotfn_checks[1],
            (unsigned long long)swhd_hotfn_checks[2], (unsigned long long)swhd_hotfn_checks[3]);
}
/* every 2^24 checks and once at exit (each file registers the destructor: the shared flag prints it once) */
__attribute__((weak)) int swhd_hotfn_exit_done;
__attribute__((weak, destructor, unused)) void swhd_hotfn_at_exit(void) {
    if (!swhd_hotfn_exit_done) { swhd_hotfn_exit_done = 1; swhd_hotfn_summary(); }
}
static __attribute__((noinline, unused)) void swhd_hotfn_tick(int kind) {
    if ((++swhd_hotfn_checks[2 * kind] & 0xffffff) == 0) swhd_hotfn_summary();
}
static inline __attribute__((always_inline)) uint32_t swhd_mfcr_bit_checked(Cpu* c, int n) {
    uint32_t fast = (uint32_t)(c->crb[(n + 31) & 31] & 1u), full = rotl32(ppc_mfcr(c), (uint32_t)n) & 1u;
    swhd_hotfn_tick(0);
    if (fast != full) swhd_hotfn_report(0, n, c->lr);
    return full;
}
#define PPC_MFCR_BIT(c, n) swhd_mfcr_bit_checked((c), (n))
/* WII_SWHD_WB_CLEAN's check form (swhd-base leaflocal.py WB_CLEAN_CHECK): a register held clean at a call must be the
 * register file's value (floats bit for bit, both halves) */
#define PPC_WB_CHECK_R(c, n, v) do { swhd_hotfn_tick(1); if ((c)->r[n] != (v)) swhd_hotfn_report(1, (n), (c)->lr); } while (0)
#define PPC_WB_CHECK_F(c, n, v0, v1) do {                                                                  \
        double a_ = (c)->f[n], b_ = (c)->p[n], x_ = (v0), y_ = (v1);                                      \
        swhd_hotfn_tick(1);                                                                               \
        if (memcmp(&a_, &x_, 8) || memcmp(&b_, &y_, 8)) swhd_hotfn_report(1, 32 + (n), (c)->lr);         \
    } while (0)
#else
#define PPC_MFCR_BIT(c, n) ((uint32_t)((c)->crb[((n) + 31) & 31] & 1u))
#endif
static inline void ppc_mtcrf(Cpu* c, uint32_t crm, uint32_t v) {
    for (int f = 0; f < 8; f++)
        if (crm & (0x80u >> f))
            for (int b = 0; b < 4; b++) c->crb[4 * f + b] = (v >> (31 - (4 * f + b))) & 1;
}
/* (wii) XER: so/ov/ca and the string byte count as cpu.h keeps them */
static inline uint32_t ppc_mfxer(const Cpu* c) {
    return (c->so << 31) | (c->ov << 30) | (c->ca << 29) | c->xer_string;
}
static inline void ppc_mtxer(Cpu* c, uint32_t v) {
    c->so = (v >> 31) & 1; c->ov = (v >> 30) & 1; c->ca = (v >> 29) & 1; c->xer_string = v & 0xFF7Fu;
}

/* (wii) lwarx / stwcx.: one processor, so a reservation holds unless another stwcx. took it */
static inline uint32_t ppc_lwarx(Cpu* c, uint32_t ea) {
    uint32_t v = ld32(ea);
    c->res_addr = ea; c->res_val = v;
    return v;
}
static inline void ppc_stwcx(Cpu* c, uint32_t ea, uint32_t v) {
    int ok = c->res_addr == ea;
    if (ok) st32(ea, v);
    c->res_addr = 0xFFFFFFFFu;
    c->crb[0] = 0; c->crb[1] = 0; c->crb[2] = (uint8_t)ok; c->crb[3] = (uint8_t)c->so;
}
/* (wii) dcbz / dcbz_l: through the accessors, so the locked cache (0xe0000000) works as emit.py's does */
static inline void ppc_dcbz(uint32_t ea) { ea &= ~31u; for (int i = 0; i < 32; i += 4) st32(ea + i, 0); }

/* ---- floating point ---- */
static inline double round25(double d) {
#ifdef SWHD_TEST_NO_ROUND25 /* (wii) test/c/swhd_differential.c: emit.py's code doesn't round the operand */
    return d;
#endif
    uint64_t v = f64_as_u64(d);
    v = (v & 0xFFFFFFFFF8000000ull) + (v & 0x8000000ull);
    return u64_as_f64(v);
}
static inline double to_single(double d) { return (double)(float)d; }
/* (wii) emit.py's reciprocal estimates: exact host math (the game's numbers as with emit.py's code) */
static inline double ppc_fres(double x) { return (double)(float)(1.0 / x); }
static inline double ppc_frsqrte(double x) { return 1.0 / sqrt(x); }
static inline uint64_t ppc_timebase(void) { return guest_time_base(); }

static inline void cr_set_f(Cpu* c, int f, double a, double b) {
    c->crb[4 * f + 0] = a < b; c->crb[4 * f + 1] = a > b;
    c->crb[4 * f + 2] = a == b; c->crb[4 * f + 3] = (uint8_t)__builtin_isunordered(a, b);
}
static inline __attribute__((always_inline)) void cr_set_f_m(Cpu* c, int f, double a, double b, int m) {
    if (m & 1) c->crb[4 * f + 0] = a < b;
    if (m & 2) c->crb[4 * f + 1] = a > b;
    if (m & 4) c->crb[4 * f + 2] = a == b;
    if (m & 8) c->crb[4 * f + 3] = (uint8_t)__builtin_isunordered(a, b);
}
static inline __attribute__((always_inline)) void crl_set_s_m(uint8_t* lt, uint8_t* gt, uint8_t* eq, uint8_t* so,
                                                              const Cpu* c, int32_t a, int32_t b, int m) {
    if (m & 1) *lt = a < b;
    if (m & 2) *gt = a > b;
    if (m & 4) *eq = a == b;
    if (m & 8) *so = (uint8_t)c->so;
}
static inline __attribute__((always_inline)) void crl_set_u_m(uint8_t* lt, uint8_t* gt, uint8_t* eq, uint8_t* so,
                                                              const Cpu* c, uint32_t a, uint32_t b, int m) {
    if (m & 1) *lt = a < b;
    if (m & 2) *gt = a > b;
    if (m & 4) *eq = a == b;
    if (m & 8) *so = (uint8_t)c->so;
}
static inline __attribute__((always_inline)) void crl_set_f_m(uint8_t* lt, uint8_t* gt, uint8_t* eq, uint8_t* so,
                                                              const Cpu* c, double a, double b, int m) {
    (void)c;
    if (m & 1) *lt = a < b;
    if (m & 2) *gt = a > b;
    if (m & 4) *eq = a == b;
    if (m & 8) *so = (uint8_t)__builtin_isunordered(a, b);
}
static inline __attribute__((always_inline)) void crl0_rc_m(uint8_t* lt, uint8_t* gt, uint8_t* eq, uint8_t* so,
                                                            const Cpu* c, uint32_t v, int m) {
    crl_set_s_m(lt, gt, eq, so, c, (int32_t)v, 0, m);
}
#define crl_set_s(lt, gt, eq, so, c, a, b) crl_set_s_m(lt, gt, eq, so, c, a, b, 15)
#define crl_set_u(lt, gt, eq, so, c, a, b) crl_set_u_m(lt, gt, eq, so, c, a, b, 15)
#define crl_set_f(lt, gt, eq, so, c, a, b) crl_set_f_m(lt, gt, eq, so, c, a, b, 15)
#define crl0_rc(lt, gt, eq, so, c, v) crl0_rc_m(lt, gt, eq, so, c, v, 15)

static inline uint64_t ppc_fctiwz(double d) {
    int32_t r;
    if (isnan(d)) r = (int32_t)0x80000000;
    else if (d >= 2147483647.0) r = 0x7FFFFFFF;
    else if (d <= -2147483648.0) r = (int32_t)0x80000000;
    else r = (int32_t)d;
    return 0xFFF8000000000000ull | (uint32_t)r;
}
static inline uint64_t ppc_fctiw(Cpu* c, double d) {
    switch (c->fpscr & 3) {
    case 0: d = nearbyint(d); break;
    case 1: d = trunc(d); break;
    case 2: d = ceil(d); break;
    case 3: d = floor(d); break;
    }
    return ppc_fctiwz(d);
}
static inline double ppc_fsel(double a, double b, double cc) { return a >= 0.0 ? cc : b; }

/* ---- paired single quantization ---- */
static inline float psq_pow2(int e) { return u32_as_f32((uint32_t)(127 + e) << 23); }
static inline double psq_dequant(uint32_t data, uint32_t type, uint32_t scale) {
    if (type < 4) return ppc_lfs_value(data);
    float s = psq_pow2(-(int)((int32_t)(scale << 26) >> 26));
    switch (type) {
    case 4: return (float)(uint8_t)data * s;
    case 5: return (float)(uint16_t)data * s;
    case 6: return (float)(int8_t)data * s;
    case 7: return (float)(int16_t)data * s;
    default: return ppc_lfs_value(data);
    }
}
static inline uint32_t psq_quant(double d, uint32_t type, uint32_t scale) {
    if (type < 4) return ppc_stfs_bits(d);
    float v = (float)d;
    if (__builtin_expect(v != v, 0)) v = (f64_as_u64(d) >> 63) ? -INFINITY : INFINITY;
    float s = psq_pow2((int)((int32_t)(scale << 26) >> 26));
    switch (type) {
    case 4: v *= s; v = v < 0 ? 0 : v > 255 ? 255 : v; return (uint8_t)(uint32_t)v;
    case 5: v *= s; v = v < 0 ? 0 : v > 65535 ? 65535 : v; return (uint16_t)(uint32_t)v;
    case 6: v *= s; v = v < -128 ? -128 : v > 127 ? 127 : v; return (uint8_t)(int32_t)v;
    case 7: v *= s; v = v < -32768 ? -32768 : v > 32767 ? 32767 : v; return (uint16_t)(int32_t)v;
    default: return ppc_stfs_bits(d);
    }
}
#define PPC_GQR(c, i) ((c)->spr[912 + (i)])  /* (wii) GQRs are SPRs 912-919 in cpu.h */
/* (wii) quantized loads and stores: emit.py's (cpu.h ps_load_one, ps_store_one), so both forms round alike */
static __attribute__((noinline)) void psq_load_slow_l(Cpu* c, double* p0, double* p1, uint32_t ea, int w, int i) {
    uint32_t g = PPC_GQR(c, i);
    int type = (g >> 16) & 7;
    double factor = ps_power_of_two(-ps_scale((g >> 24) & 63));
    *p0 = ps_load_one(ea, type, factor);
    *p1 = w ? 1.0 : ps_load_one(ea + (uint32_t)ps_bytes(type), type, factor);
}
static __attribute__((noinline)) void psq_store_slow_l(Cpu* c, double v0, double v1, uint32_t ea, int w, int i) {
    uint32_t g = PPC_GQR(c, i);
    int type = g & 7;
    double factor = ps_power_of_two(ps_scale((g >> 8) & 63));
    ps_store_one(ea, type, factor, v0);
    if (!w) ps_store_one(ea + (uint32_t)ps_bytes(type), type, factor, v1);
}
#ifndef PPC_GQR_STATIC_FLOAT
#define PPC_GQR_STATIC_FLOAT 0
#endif
/* (wii) an access as two plain floats (or one, with w) */
#ifdef WII_SWHD_PS_BYVALUE
/* (translation word WII_SWHD_PS_BYVALUE) One comparison finds a NaN in either element; only then is each converted by
 * its bits, as before (a cast would quiet a signaling NaN; infinities convert exactly). The general load returns its
 * pair in registers: with pointers to them, every float local a psq_l touches was kept on the host's stack. On AArch64
 * the general paths keep q8-q23, as the hardware paths above. */
typedef struct { double first, second; } PsPair;
#ifdef __aarch64__
#define PSQ_GENERAL static __attribute__((noinline, cold, aarch64_vector_pcs))
#else
#define PSQ_GENERAL static __attribute__((noinline, cold))
#endif
PSQ_GENERAL PsPair psq_load_general(uint32_t g, uint32_t ea, int w) {
    int type = (g >> 16) & 7;
    double factor = ps_power_of_two(-ps_scale((g >> 24) & 63));
    PsPair v;
    v.first = ps_load_one(ea, type, factor);
    v.second = w ? 1.0 : ps_load_one(ea + (uint32_t)ps_bytes(type), type, factor);
    return v;
}
PSQ_GENERAL void psq_store_general(uint32_t g, double v0, double v1, uint32_t ea, int w) {
    int type = g & 7;
    double factor = ps_power_of_two(ps_scale((g >> 8) & 63));
    ps_store_one(ea, type, factor, v0);
    if (!w) ps_store_one(ea + (uint32_t)ps_bytes(type), type, factor, v1);
}
/* a value that isn't a NaN as psq_st stores it: denormals become zero */
static inline __attribute__((always_inline)) uint32_t psq_number_bits(double d) {
    uint32_t bits = f32_as_u32((float)d);
    return bits & 0x7f800000u ? bits : bits & 0x80000000u;
}
static inline __attribute__((always_inline)) void psq_load_plain(double* p0, double* p1, uint32_t ea, int w) {
    uint32_t a = ld32(ea);
    if (w) { *p0 = ppc_lfs_value(a); *p1 = 1.0; return; }
    uint32_t b = ld32(ea + 4);
    float x = u32_as_f32(a), y = u32_as_f32(b);
    if (__builtin_expect(__builtin_isunordered(x, y), 0)) { *p0 = ppc_lfs_value(a); *p1 = ppc_lfs_value(b); return; }
    *p0 = x;
    *p1 = y;
}
static inline __attribute__((always_inline)) void psq_store_plain(double v0, double v1, uint32_t ea, int w) {
    if (w) { st32(ea, double_to_single_flushed(v0)); return; }
    uint32_t a, b;
    if (__builtin_expect(__builtin_isunordered(v0, v1), 0)) a = double_to_single_flushed(v0), b = double_to_single_flushed(v1);
    else a = psq_number_bits(v0), b = psq_number_bits(v1);
    st32(ea, a);
    st32(ea + 4, b);
}
#else
static inline __attribute__((always_inline)) void psq_load_plain(double* p0, double* p1, uint32_t ea, int w) {
    *p0 = ppc_lfs_value(ld32(ea));
    *p1 = w ? 1.0 : ppc_lfs_value(ld32(ea + 4));
}
static inline __attribute__((always_inline)) void psq_store_plain(double v0, double v1, uint32_t ea, int w) {
    st32(ea, double_to_single_flushed(v0)); /* (wii) psq_st flushes denormals, as emit.py's does */
    if (!w) st32(ea + 4, double_to_single_flushed(v1));
}
#endif
static inline __attribute__((always_inline)) void psq_load_l(Cpu* c, double* p0, double* p1, uint32_t ea, int w, int i) {
    if (((PPC_GQR_STATIC_FLOAT >> i) & 1) || __builtin_expect(((PPC_GQR(c, i) >> 16) & 7) < 4, 1)) {
        psq_load_plain(p0, p1, ea, w);
        return;
    }
#ifdef WII_SWHD_PS_BYVALUE
    PsPair v = psq_load_general(PPC_GQR(c, i), ea, w);
    *p0 = v.first;
    *p1 = v.second;
#else
    psq_load_slow_l(c, p0, p1, ea, w, i);
#endif
}
static inline __attribute__((always_inline)) void psq_store_l(Cpu* c, double v0, double v1, uint32_t ea, int w, int i) {
    if (((PPC_GQR_STATIC_FLOAT >> i) & 1) || __builtin_expect((PPC_GQR(c, i) & 7) < 4, 1)) {
        psq_store_plain(v0, v1, ea, w);
        return;
    }
#ifdef WII_SWHD_PS_BYVALUE
    psq_store_general(PPC_GQR(c, i), v0, v1, ea, w);
#else
    psq_store_slow_l(c, v0, v1, ea, w, i);
#endif
}
/* the same on the register file (functions whose registers aren't in locals) */
static inline __attribute__((always_inline)) void psq_load_plain_c(Cpu* c, int fd, uint32_t ea, int w) {
    psq_load_plain(&c->f[fd], &c->p[fd], ea, w);
}
static inline __attribute__((always_inline)) void psq_store_plain_c(Cpu* c, int fs, uint32_t ea, int w) {
    psq_store_plain(c->f[fs], c->p[fs], ea, w);
}
static inline __attribute__((always_inline)) void psq_load(Cpu* c, int fd, uint32_t ea, int w, int i) {
    psq_load_l(c, &c->f[fd], &c->p[fd], ea, w, i);
}
static inline __attribute__((always_inline)) void psq_store(Cpu* c, int fs, uint32_t ea, int w, int i) {
    psq_store_l(c, c->f[fs], c->p[fs], ea, w, i);
}

/* (kirbyyoshicpu) WII_CPU_MODEL=yoshi: the unchecked accessors translate/yoshicpu.py writes (swhd_funcs.h defines the
 * word before including this header). */
#ifdef WII_CPU_MODEL_YOSHI
#include "yoshi_mem.h"
#endif

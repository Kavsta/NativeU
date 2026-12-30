// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// The functions swhd_ppc.h names, once per title (the last generated swhd_glue_*.c includes this).
#pragma once
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <dlfcn.h>
#ifndef RTLD_DEFAULT
#define RTLD_DEFAULT ((void*)0)  // glibc names it only with _GNU_SOURCE.
#endif
#endif

#include "swhd_glue.h"

PpcFunc swhd_self;
#ifdef WII_SWHD_COUNT
unsigned long swhd_n[SWHD_N_COUNT];
#endif

static PpcFunc swhd_search(uint32_t address, int* at) {
  SWHD_COUNT(SWHD_N_FIND_SEARCH);
  int lo = 0, hi = swhd_table_count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) >> 1;
    uint32_t a = swhd_table[mid].address;
    if (a == address) { *at = mid; return swhd_table[mid].run; }
    if (a < address) lo = mid + 1; else hi = mid - 1;
  }
  return 0;
}
#if defined(WII_SWHD_FIND_PAIRS)
// (build option NX_WII_SWHD_FIND_PAIRS, kirbyicache; in place of WII_SWHD_FIND_CACHE) the table by address holds the
// address and the function together, one 64-bit word a slot (address << 32 | the function's offset from
// swhd_pair_anchor), so a hit is one load, not two dependent ones (the A57 stalled on both: kb-prof3). A slot is read
// and written whole (another thread sees old, new or empty, never a mix); 0 = empty (an entry that packs to 0 is not
// kept: it is searched again, still right); a function too far from the anchor for 32 bits is not kept either.
#define SWHD_FIND_SLOTS 16384u
static uint64_t swhd_find_pair[SWHD_FIND_SLOTS];
static inline uint32_t swhd_find_hash(uint32_t address) { return (address >> 2 ^ address >> 15) & (SWHD_FIND_SLOTS - 1); }
static void swhd_pair_anchor(Cpu* c) { (void)c; }
static PpcFunc swhd_find(uint32_t address) {
  SWHD_COUNT(SWHD_N_FIND);
  uint64_t* slot = &swhd_find_pair[swhd_find_hash(address)];
  uint64_t w = __atomic_load_n(slot, __ATOMIC_RELAXED);
  if (w && (uint32_t)(w >> 32) == address) return (PpcFunc)((uintptr_t)swhd_pair_anchor + (uintptr_t)(intptr_t)(int32_t)(uint32_t)w);
  int at;
  PpcFunc f = swhd_search(address, &at);
  if (f) {
    intptr_t d = (intptr_t)((uintptr_t)f - (uintptr_t)swhd_pair_anchor);
    if (d == (intptr_t)(int32_t)d) __atomic_store_n(slot, (uint64_t)address << 32 | (uint32_t)(int32_t)d, __ATOMIC_RELAXED);
  }
  return f;
}
#elif defined(WII_SWHD_FIND_CACHE)
// (build option NX_WII_SWHD_FIND_CACHE) a site cache's miss (a site that calls several targets, ~0.7 ms a picture on
// the hw9 profile) looks in a table by address first: one 32-bit word per slot (the table's index + 1), checked
// against the table, so a slot another thread is writing reads as old, new or empty, never as a wrong function.
#define SWHD_FIND_SLOTS 8192u
static uint32_t swhd_find_slot[SWHD_FIND_SLOTS];
static inline uint32_t swhd_find_hash(uint32_t address) { return (address >> 2 ^ address >> 15) & (SWHD_FIND_SLOTS - 1); }
static PpcFunc swhd_find(uint32_t address) {
  SWHD_COUNT(SWHD_N_FIND);
  uint32_t* slot = &swhd_find_slot[swhd_find_hash(address)];
  uint32_t s = __atomic_load_n(slot, __ATOMIC_RELAXED);
  if (s && swhd_table[s - 1].address == address) return swhd_table[s - 1].run;
  int at;
  PpcFunc f = swhd_search(address, &at);
  if (f) __atomic_store_n(slot, (uint32_t)at + 1, __ATOMIC_RELAXED);
  return f;
}
#else
static PpcFunc swhd_find(uint32_t address) {
  SWHD_COUNT(SWHD_N_FIND);
  int at;
  return swhd_search(address, &at);
}
#endif

// Interrupts: the runtime's poll, with the condition register where its code (and the game's handlers, entered
// through f_x) expect it.
// Polls answered (cpu.preempt seen set), for the ticker's activity line (and wii_nativelib.h's check word: a run of
// the game's code with a poll inside is not compared).
unsigned long swhd_polls;
// NX_WII_TICK_DEADLINE=1 (run time; default off): the ticker sets cpu.preempt only when the runtime has something
// due (interrupts.c, "The deadline ticker"), not at every tick. Set before the ticker starts, never after.
static int swhd_tick_deadline;
static void (*swhd_tick_opened)(void), (*swhd_tick_settled)(void);
static int (*swhd_tick_due)(long tick_us);
static long swhd_tick_period;
void swhd_poll(Cpu* c) {
  c->preempt = 0;
  swhd_polls++;
  if (swhd_tick_deadline) swhd_tick_opened();
  swhd_cr_out(c);
  poll_interrupts();
  swhd_cr_in(c);
  if (swhd_tick_deadline) swhd_tick_settled();
}
void swhd_poll_again(Cpu* c) {
  PpcFunc self = swhd_self;
  swhd_poll(c);
  self(c);
}
// A loop turn: the same as an entry (the stack pointer is always in the register file: R1 in swhd_ppc.h).
// WII_SWHD_LOOP_POLL=0: loops leave interrupts to the next function entry.
static int swhd_loop_on = -1;
void swhd_loop_poll(Cpu* c) {
  if (swhd_loop_on < 0) {
    const char* v = getenv("WII_SWHD_LOOP_POLL");
    swhd_loop_on = !(v && *v == '0');
  }
  if (swhd_loop_on) { SWHD_COUNT(SWHD_N_POLL_LOOP); swhd_poll(c); }
}

#ifdef WII_SWHD_NONLEAF_CHECK
// A callee changed a register its caller kept in a local (swhd_ppc.h): once per caller and register.
void swhd_keep_failed(Cpu* c, int reg, uint32_t fn) {
  static uint64_t seen[4096];
  uint64_t key = (uint64_t)fn << 8 | (uint64_t)reg;
  for (int i = 0; i < 4096; i++) {
    if (seen[i] == key) return;
    if (!seen[i]) { seen[i] = key; break; }
  }
  fprintf(stderr, "swhd: a callee changed %s%d kept by %08x (lr %08x)\n", reg < 32 ? "r" : "f", reg & 31, fn, c->lr);
}
#endif

#ifdef WII_SWHD_BISECT
extern const SwhdEmitEntry swhd_emit_table[];
extern const int swhd_emit_table_count;
uint32_t swhd_emit_lo, swhd_emit_hi;
__attribute__((constructor)) static void swhd_emit_range(void) {
  const char* v = getenv("WII_SWHD_EMIT");
  unsigned lo, hi;
  if (v && sscanf(v, "%x-%x", &lo, &hi) == 2) swhd_emit_lo = lo, swhd_emit_hi = hi;
  fprintf(stderr, "swhd: emit.py's form for %08x-%08x\n", swhd_emit_lo, swhd_emit_hi);
}
int swhd_emit_form(Cpu* c, uint32_t address) {
  int lo = 0, hi = swhd_emit_table_count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) >> 1;
    uint32_t a = swhd_emit_table[mid].address;
    if (a == address) {
      swhd_cr_out(c);
      swhd_emit_table[mid].run();
      swhd_cr_in(c);
      return 1;
    }
    if (a < address) lo = mid + 1; else hi = mid - 1;
  }
  return 0;  // Not one of emit.py's functions (SWHD found it inside one): SWHD's form.
}
#endif

void ppc_dispatch(Cpu* c) {
  PpcFunc f = swhd_find(c->pc);
  if (f) MUSTTAIL return f(c);
  SWHD_COUNT(SWHD_N_RUNTIME);
  swhd_cr_out(c);
  dispatch(c->pc);
  swhd_cr_in(c);
}
static void swhd_runtime_jump(Cpu* c) {
  SWHD_COUNT(SWHD_N_RUNTIME);
  swhd_cr_out(c);
  dispatch(c->pc);
  swhd_cr_in(c);
}
void swhd_icall_miss(Cpu* c, uint32_t t, uint32_t* site_address, PpcFunc* site_function) {
  SWHD_COUNT(SWHD_N_ICALL_MISS);
  PpcFunc f = swhd_find(t);
  if (f) {
    *site_address = t;
    *site_function = f;
    f(c);
    return;
  }
  SWHD_COUNT(SWHD_N_RUNTIME);
  swhd_cr_out(c);
  dispatch(t);
  swhd_cr_in(c);
}
PpcFunc swhd_ijump_miss(Cpu* c, uint32_t* site_address, PpcFunc* site_function) {
  SWHD_COUNT(SWHD_N_IJUMP_MISS);
  PpcFunc f = swhd_find(c->pc);
  if (!f) return swhd_runtime_jump;
  *site_address = c->pc;
  *site_function = f;
  return f;
}
#ifdef WII_SWHD_ICACHE
#include "swhd_icache.h"
#endif
void ppc_unimplemented(Cpu* c, uint32_t addr, uint32_t insn) {
  (void)insn;
  swhd_cr_out(c);
  unimplemented(addr, "swhd");
  swhd_cr_in(c);
}
void ppc_trap(Cpu* c, uint32_t addr) {
  swhd_cr_out(c);
  trap_taken(addr);
  swhd_cr_in(c);
}

// The ticker: SWHD's code checks cpu.preempt only, so something must set it. The runtime's own requests
// (interrupt_budget set to 0 when something is due) are seen here too. WII_SWHD_TICK_US (default 250).
// Once, after 10 s worth of ticks: "swhd: ticker N ticks, M polls in S s" (S measured; sleeps overshoot) (SWHD's code is running and polling).
static _Atomic unsigned long swhd_ticks;
static long swhd_tick_us(void) {
  const char* v = getenv("WII_SWHD_TICK_US");
  long us = v ? atol(v) : 250;
  return us < 20 ? 20 : us;
}
// The deadline ticker's answers by reason (interrupts.c's TICK_ numbers; 0: nothing due, no check).
static unsigned long swhd_tick_reasons[16];
#ifdef __SWITCH__
extern void interrupts_tick_opened(void), interrupts_tick_settled(void);
extern int interrupts_tick_due(long tick_us);
#endif
static void swhd_tick_choose(void) {
  const char* v = getenv("NX_WII_TICK_DEADLINE");
  if (!v || strcmp(v, "1")) return;
#ifdef __SWITCH__
  swhd_tick_opened = interrupts_tick_opened, swhd_tick_settled = interrupts_tick_settled, swhd_tick_due = interrupts_tick_due;
#else  // The runtime is the program that loaded this title; a harness may have no interrupts.c.
  swhd_tick_opened = (void (*)(void))dlsym(RTLD_DEFAULT, "interrupts_tick_opened");
  swhd_tick_settled = (void (*)(void))dlsym(RTLD_DEFAULT, "interrupts_tick_settled");
  swhd_tick_due = (int (*)(long))dlsym(RTLD_DEFAULT, "interrupts_tick_due");
#endif
  swhd_tick_period = swhd_tick_us();
  swhd_tick_deadline = swhd_tick_opened && swhd_tick_settled && swhd_tick_due;
  fprintf(stderr, "swhd: NX_WII_TICK_DEADLINE=1: %s\n", swhd_tick_deadline ? "checks only when something is due, at most 1 ms apart"
                                                                            : "ignored, the runtime has no deadlines");
}
static void swhd_tick(void) {
  if (swhd_tick_deadline) {
    if (cpu.preempt) return;  // Asked already.
    int why = swhd_tick_due(swhd_tick_period);
    swhd_tick_reasons[why & 15]++;
    if (!why) return;
  }
  cpu.preempt = 1;
}
#ifdef WII_SWHD_ITRACE
// Dev trace (kirbyicache): (site - &swhd_itrace_on) << 32 | target per indirect call / jump, in a window.
volatile int swhd_itrace_on;
static uint64_t* swhd_itrace_buf;
static size_t swhd_itrace_n, swhd_itrace_cap = (size_t)1 << 25;
void swhd_itrace(const void* site, uint32_t target) {
  if (swhd_itrace_n < swhd_itrace_cap)
    swhd_itrace_buf[swhd_itrace_n++] = (uint64_t)(uint32_t)((uintptr_t)site - (uintptr_t)&swhd_itrace_on) << 32 | target;
}
static void swhd_itrace_tick(void) {
  static int state;  // 0 waiting, 1 on, 2 done
  static int parsed;
  static double start, secs;
  static char path[512];
  static struct timespec t0;
  struct timespec now;
  if (state == 2) return;
  clock_gettime(CLOCK_MONOTONIC, &now);
  if (!parsed) {
    parsed = 1;
    const char* v = getenv("WII_SWHD_ITRACE");
    if (!v || sscanf(v, "%511[^,],%lf,%lf", path, &start, &secs) != 3 || start < 0 || secs <= 0) { state = 2; return; }
    swhd_itrace_buf = malloc(swhd_itrace_cap * sizeof(uint64_t));
    if (!swhd_itrace_buf) { state = 2; return; }
    t0 = now;
  }
  double t = (double)(now.tv_sec - t0.tv_sec) + (double)(now.tv_nsec - t0.tv_nsec) / 1e9;
  if (state == 0 && t >= start) { state = 1; swhd_itrace_on = 1; fprintf(stderr, "swhd itrace: on at %.1f s\n", t); }
  else if (state == 1 && (t >= start + secs || swhd_itrace_n >= swhd_itrace_cap)) {
    swhd_itrace_on = 0;
    state = 2;
    usleep(2000);
    FILE* f = fopen(path, "wb");
    if (f) { fwrite(swhd_itrace_buf, sizeof(uint64_t), swhd_itrace_n, f); fclose(f); }
    fprintf(stderr, "swhd itrace: %zu events in %.2f s -> %s (site base %p)\n", swhd_itrace_n, t - start, path, (void*)&swhd_itrace_on);
  }
}
#endif
#ifdef WII_SWHD_COUNT
// About once a second (by the clock, as sleeps overshoot): the counts since the last line, scaled to one second
// (read without a lock: dev numbers, a count may be off by a few). "swhd count/s:" lines; per picture = these / fps.
// "enter" counts an entry that polls first (PPC_ENTER_FN) twice: high by at most "polls".
static void swhd_count_line(long us) {
  (void)us;
  static unsigned long last[SWHD_N_COUNT], last_polls;
  static struct timespec was;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  if (!was.tv_sec) { was = now; return; }
  double s = (double)(now.tv_sec - was.tv_sec) + (double)(now.tv_nsec - was.tv_nsec) / 1e9;
  if (s < 1.0) return;
  was = now;
  double d[SWHD_N_COUNT];
  for (int i = 0; i < SWHD_N_COUNT; i++) { unsigned long v = swhd_n[i]; d[i] = (double)(v - last[i]) / s; last[i] = v; }
  double polls = (double)(swhd_polls - last_polls) / s;
  last_polls = swhd_polls;
  fprintf(stderr, "swhd count/s: enter %.0f loop %.0f icall %.0f icall_miss %.0f ijump %.0f ijump_miss %.0f find %.0f search %.0f "
          "runtime %.0f polls %.0f poll_loop %.0f ways_miss %.0f\n", d[SWHD_N_ENTER], d[SWHD_N_LOOP], d[SWHD_N_ICALL], d[SWHD_N_ICALL_MISS],
          d[SWHD_N_IJUMP], d[SWHD_N_IJUMP_MISS], d[SWHD_N_FIND], d[SWHD_N_FIND_SEARCH], d[SWHD_N_RUNTIME], polls, d[SWHD_N_POLL_LOOP], d[SWHD_N_WAYS_MISS]);
}
#endif
static void* swhd_ticker(void* arg) {
  (void)arg;
  long us = swhd_tick_us();
  unsigned long reported_at = (unsigned long)(10000000 / us);
  struct timespec began, now;
  clock_gettime(CLOCK_MONOTONIC, &began);
  for (;;) {
#ifdef __SWITCH__
    svcSleepThread(us * 1000);
#else
    usleep((useconds_t)us);
#endif
    swhd_tick();
#ifdef WII_SWHD_ITRACE
    swhd_itrace_tick();
#endif
#ifdef WII_SWHD_COUNT
    swhd_count_line(us);
#endif
    if (++swhd_ticks == reported_at) {
      clock_gettime(CLOCK_MONOTONIC, &now);
      double seconds = (double)(now.tv_sec - began.tv_sec) + (double)(now.tv_nsec - began.tv_nsec) / 1e9;
      fprintf(stderr, "swhd: ticker %lu ticks, %lu polls in %.1f s (every %ld us asked)\n", (unsigned long)swhd_ticks, swhd_polls,
              seconds, us);
      if (swhd_tick_deadline) {
        unsigned long* n = swhd_tick_reasons;
        fprintf(stderr, "swhd: deadline ticks: %lu nothing due; asked: %lu checking, %lu checked elsewhere, %lu register written, "
                "%lu line up, %lu decrementer, %lu timed, %lu busy, %lu floor\n", n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7], n[8]);
      }
    }
  }
  return 0;
}
// The build options SWHD's code was compiled with (CMake NX_WII_BASE_REG, NX_WII_SWHD_MEM_INLINE,
// NX_WII_SWHD_FIND_CACHE, NX_WII_HIDDEN), for the log: proof of which arm a run had.
#define SWHD_STR_(x) #x
#define SWHD_STR(x) SWHD_STR_(x)
static const char* swhd_build_options(void) {
  return ""
#ifdef WII_SWHD_BASE_REG
         " base-x28"
#endif
#ifdef WII_SWHD_MEM_INLINE
         " mem-inline"
#endif
#if defined(WII_SWHD_FIND_PAIRS)
         " find-pairs"
#elif defined(WII_SWHD_FIND_CACHE)
         " find-cache"
#endif
#ifdef WII_SWHD_ICACHE
         " icache-" SWHD_STR(WII_SWHD_ICACHE)
#endif
#ifdef WII_SWHD_COUNT
         " count"
#endif
#ifdef WII_HIDDEN_VISIBILITY
         " hidden"
#endif
#ifdef WII_SWHD_NONLEAF_SP
         " nonleaf-sp"
#endif
#ifdef WII_SWHD_WB_SAVED
         " wb-saved"
#endif
#ifdef WII_SWHD_PS_BYVALUE
         " ps-byvalue"
#endif
#ifdef WII_SWHD_GQR_STATIC
         " gqr0-static"
#endif
#ifdef WII_SWHD_JT_SWITCH
         " jt-switch"
#endif
#ifdef WII_SWHD_SPLIT_COLD
         " split-cold"
#endif
#ifdef WII_SWHD_FIFO_FAST
         " fifo-fast"
#endif
#ifdef WII_SWHD_FIFO_CHECK
         " fifo-check"
#endif
#ifdef WII_SWHD_WB_CLEAN
         " wb-clean"
#endif
#ifdef WII_SWHD_MFCR_BIT
         " mfcr-bit"
#endif
#ifdef WII_SWHD_HOTFN_CHECK
         " hotfn-check"
#endif
#if defined(NX_WII_PGO_GEN)
         " pgo-gen"
#elif defined(NX_WII_PGO_USE)
         " pgo-use"
#endif
         "";
}
#ifdef __SWITCH__
static Thread swhd_ticker_thread;
static void swhd_ticker_entry(void* arg) { swhd_ticker(arg); }
// Horizon: started by the platform's main (nx_wii_main.c) once env.txt is read, so NX_WII_TICK_CORE and
// WII_SWHD_TICK_US are seen (a constructor runs before the file is read: hw8's ticker never saw them).
void wii_swhd_ticker_start(void) {
  static int started;
  if (started) return;
  started = 1;
  swhd_tick_choose();
  // Above the game's priority so it runs on time; on core 0 (the game is on 1, graphics on 2) unless told.
  const char* core = getenv("NX_WII_TICK_CORE");
  int on = core && *core ? atoi(core) : 0;
  if (R_SUCCEEDED(threadCreate(&swhd_ticker_thread, swhd_ticker_entry, 0, 0, 0x4000, 0x2b, on)) &&
      R_SUCCEEDED(threadStart(&swhd_ticker_thread)))
    fprintf(stderr, "swhd: %d functions from SWHD's translator; ticker every %ld us on core %d, priority 0x2b\n",
            swhd_table_count, swhd_tick_us(), on);
  else
    fprintf(stderr, "swhd: no ticker thread: interrupts wait for the runtime's own requests\n");
  const char* options = swhd_build_options();
  fprintf(stderr, "swhd: build options:%s\n", *options ? options : " none");
}
#else
__attribute__((constructor)) static void swhd_ticker_start(void) {
  if (getenv("WII_SWHD_VERBOSE")) {
    const char* options = swhd_build_options();
    fprintf(stderr, "swhd: %d functions from SWHD's translator; build options:%s\n", swhd_table_count, *options ? options : " none");
  }
  swhd_tick_choose();
  pthread_t t;
  if (pthread_create(&t, 0, swhd_ticker, 0) == 0) pthread_detach(t);
}
#endif

// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// swhd_ppc.h's dev counters (WII_SWHD_COUNT, kirbybranchx): the inline ones (entries of both forms, loop turns of both
// forms, indirect calls and jumps) counted where they happen; the miss/find/poll counters live in swhd_glue_title.h and
// are not covered here, and nothing at all without the word (then swhd_n is not even defined here, so a counting
// macro left on would not link). Run by test_swhd_count.py. Synthetic only.
#include <stdio.h>
#include <stdlib.h>

#include "swhd/swhd_ppc.h"

Cpu cpu;
GxPipe gx_pipe;
int gx_efb_pokes_waiting;
int interrupt_budget;
#ifdef WII_SWHD_COUNT
unsigned long swhd_n[SWHD_N_COUNT];
#endif
static int polls, loop_polls, misses, jmisses, ran_a, ran_b;
void poll_interrupts(void) {}
uint32_t hw_read(uint32_t a, int b) { (void)a; (void)b; return 0; }
void hw_write(uint32_t a, uint32_t v, int b) { (void)a; (void)v; (void)b; }
uint64_t guest_time_base(void) { return 0; }
void swhd_poll(Cpu* c) { c->preempt = 0; polls++; }
void swhd_poll_again(Cpu* c) { c->preempt = 0; polls++; }
void swhd_loop_poll(Cpu* c) { c->preempt = 0; loop_polls++; }
PpcFunc swhd_self;
void ppc_dispatch(Cpu* c) { (void)c; }
static void fa(Cpu* c) { (void)c; ran_a++; }
static void fb(Cpu* c) { (void)c; ran_b++; }
void swhd_icall_miss(Cpu* c, uint32_t t, uint32_t* a, PpcFunc* f) {
  misses++;
  *a = t; *f = t == 0x80001000u ? fa : fb;
  (*f)(c);
}
PpcFunc swhd_ijump_miss(Cpu* c, uint32_t* a, PpcFunc* f) {
  jmisses++;
  *a = c->pc; *f = c->pc == 0x80001000u ? fa : fb;
  return *f;
}
void ppc_unimplemented(Cpu* c, uint32_t a, uint32_t i) { (void)c; (void)a; (void)i; }
void ppc_trap(Cpu* c, uint32_t a) { (void)c; (void)a; }

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void entered(Cpu* c) { PPC_ENTER(0x80000100u); }
static int fn_bodies;
static void entered_fn(Cpu* c) { PPC_ENTER_FN(0x80000200u, entered_fn); fn_bodies++; }
static void looped(Cpu* c, int n) { for (int i = 0; i < n; i++) PPC_LOOP(); }
static int looped_gqr(Cpu* c, int n) { for (int i = 0; i < n; i++) PPC_LOOP_GQR0(goto general); return 0; general: return 1; }
static void icall(Cpu* c, uint32_t t) { PPC_ICALL(c, t); }
static void ijump(Cpu* c, uint32_t t) { c->pc = t; PpcFunc f = PPC_IJUMP(c); f(c); }

int main(void) {
  Cpu* c = &cpu;
  for (int i = 0; i < 5; i++) entered(c);
  c->preempt = 1; entered(c);
  for (int i = 0; i < 3; i++) entered_fn(c);  // ENTER_FN: 3 entries, no poll
  looped(c, 7);
  CHECK(looped_gqr(c, 4) == 0, "gqr loop left");  // LOOP_GQR0: 4 turns, no poll
  c->preempt = 1; looped(c, 2);
  // One site, targets a a a b b a: misses at the first a, the first b, and the a after.
  uint32_t seq[] = {0x80001000u, 0x80001000u, 0x80001000u, 0x80002000u, 0x80002000u, 0x80001000u};
  for (int i = 0; i < 6; i++) icall(c, seq[i]);
  for (int i = 0; i < 6; i++) ijump(c, seq[i]);
  // Behaviour is the same with or without the word.
  CHECK(fn_bodies == 3, "fn bodies %d", fn_bodies);
  CHECK(polls == 1 && loop_polls == 1, "polls %d loop polls %d", polls, loop_polls);
  CHECK(ran_a == 8 && ran_b == 4, "ran a %d b %d", ran_a, ran_b);
  CHECK(misses == 3 && jmisses == 3, "misses %d jump misses %d", misses, jmisses);
#ifdef WII_SWHD_COUNT
  CHECK(swhd_n[SWHD_N_ENTER] == 9, "enter %lu", swhd_n[SWHD_N_ENTER]);
  CHECK(swhd_n[SWHD_N_LOOP] == 13, "loop %lu", swhd_n[SWHD_N_LOOP]);
  CHECK(swhd_n[SWHD_N_ICALL] == 6, "icall %lu", swhd_n[SWHD_N_ICALL]);
  CHECK(swhd_n[SWHD_N_IJUMP] == 6, "ijump %lu", swhd_n[SWHD_N_IJUMP]);
  printf("counted\n");
#endif
  if (failures) return 1;
  printf("ok\n");
  return 0;
}

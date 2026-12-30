// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// WII_SWHD_ICACHE=N (swhd_ppc.h PPC_ICALL / PPC_IJUMP, swhd/swhd_icache.h): an indirect call / jump site that
// remembers N targets. Built by test_swhd_icache.py with -DWII_SWHD_ICACHE=N -DWII_SWHD_COUNT (and with and without
// -DWII_SWHD_FIND_PAIRS). Synthetic: 64 small functions in swhd_table, each records that it ran.
//   1. every call / jump reaches the function the table names for its target, or the runtime (dispatch) for an
//      address the table does not have (also 0, which an empty entry holds), with patterns of 1..12 targets a site,
//      two "threads" taking turns at the same sites, and a target that calls its own site again (nested);
//   2. the table is asked exactly as often as a reference model of an N-entry most-recent-first list says
//      (swhd_n[SWHD_N_FIND]), and entry 0 misses (the out-of-line path) as often too (SWHD_N_ICALL_MISS / IJUMP_MISS).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "swhd/swhd_glue.h"

Cpu cpu;
GxPipe gx_pipe;
int gx_efb_pokes_waiting;
int interrupt_budget;
void poll_interrupts(void) {}
static uint32_t dispatched_to;
static int dispatches;
void dispatch(uint32_t a) { dispatched_to = a; dispatches++; }
void unimplemented(uint32_t a, const char* n) { (void)a; (void)n; }
void trap_taken(uint32_t a) { (void)a; }
uint64_t guest_time_base(void) { return 0; }
uint32_t hw_read(uint32_t a, int b) { (void)a; (void)b; return 0; }
void hw_write(uint32_t a, uint32_t v, int b) { (void)a; (void)v; (void)b; }

#define COUNT 64
static int ran;  // the last function that ran (its index), -1 none
static int nest_depth;
static void nested_site(Cpu* c, uint32_t t);
#define F(i) static void fn_##i(Cpu* c) { (void)c; ran = i; }
F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7) F(8) F(9) F(10) F(11) F(12) F(13) F(14) F(15)
F(16) F(17) F(18) F(19) F(20) F(21) F(22) F(23) F(24) F(25) F(26) F(27) F(28) F(29) F(30) F(31)
F(32) F(33) F(34) F(35) F(36) F(37) F(38) F(39) F(40) F(41) F(42) F(43) F(44) F(45) F(46) F(47)
F(48) F(49) F(50) F(51) F(52) F(53) F(54) F(55) F(56) F(57) F(58) F(59) F(60) F(61) F(62)
// function 63 calls the nesting site again once (a target that reaches its own site)
static void fn_63(Cpu* c) {
  if (nest_depth++ == 0) nested_site(c, 0x80004000u + 4 * 0x40);
  nest_depth--;
  ran = 63;
}
#define P(i) fn_##i
static const PpcFunc fns[COUNT] = {
  P(0), P(1), P(2), P(3), P(4), P(5), P(6), P(7), P(8), P(9), P(10), P(11), P(12), P(13), P(14), P(15),
  P(16), P(17), P(18), P(19), P(20), P(21), P(22), P(23), P(24), P(25), P(26), P(27), P(28), P(29), P(30), P(31),
  P(32), P(33), P(34), P(35), P(36), P(37), P(38), P(39), P(40), P(41), P(42), P(43), P(44), P(45), P(46), P(47),
  P(48), P(49), P(50), P(51), P(52), P(53), P(54), P(55), P(56), P(57), P(58), P(59), P(60), P(61), P(62), P(63)};
// function i at 0x80004000 + 0x40 * i; anything else is not one of SWHD's functions
SwhdEntry table_[COUNT];
#define swhd_table table_
const int swhd_table_count = COUNT;
#include "swhd/swhd_glue_title.h"
#undef swhd_table

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; if (failures < 20) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static int index_of(uint32_t t) {
  if (t < 0x80004000u || (t - 0x80004000u) % 0x40 || (t - 0x80004000u) / 0x40 >= COUNT) return -1;
  return (int)((t - 0x80004000u) / 0x40);
}

// The reference: per site a most-recent-first list of N known targets.
typedef struct { uint32_t a[8]; int n; } Model;
static unsigned long model_finds, model_slow;
static void model_use(Model* m, uint32_t t) {
  int known = index_of(t) >= 0, k;
  if (m->n && m->a[0] == t) return;
  model_slow++;
  for (k = 1; k < m->n; k++)
    if (m->a[k] == t) break;
  if (k >= m->n) {
    model_finds++;
    if (!known) return;
    if (m->n < WII_SWHD_ICACHE) m->n++;
    k = m->n - 1;
  }
  for (; k > 0; k--) m->a[k] = m->a[k - 1];
  m->a[0] = t;
}

// Four call sites and one jump site, each its own static SwhdSite (the macros' form).
static void site_call(Cpu* c, int which, uint32_t t) {
  switch (which) {
  case 0: PPC_ICALL(c, t); break;
  case 1: PPC_ICALL(c, t); break;
  case 2: PPC_ICALL(c, t); break;
  default: PPC_ICALL(c, t); break;
  }
}
static PpcFunc site_jump(Cpu* c, uint32_t t) {
  c->pc = t;
  return PPC_IJUMP(c);
}
static Model nested_model;
static void nested_site(Cpu* c, uint32_t t) {
  model_use(&nested_model, t);
  PPC_ICALL(c, t);
}

static void expect_call(int which, Model* m, uint32_t t, const char* what) {
  model_use(m, t);
  ran = -1;
  int d = dispatches;
  site_call(&cpu, which, t);
  int want = index_of(t);
  if (want >= 0) CHECK(ran == want && dispatches == d, "%s: call %08x ran %d, want %d", what, t, ran, want);
  else CHECK(ran == -1 && dispatches == d + 1 && dispatched_to == t, "%s: call %08x ran %d, not the runtime", what, t, ran);
}
static void expect_jump(Model* m, uint32_t t, const char* what) {
  model_use(m, t);
  PpcFunc f = site_jump(&cpu, t);
  int want = index_of(t);
  if (want >= 0) CHECK(f == fns[want], "%s: jump %08x got the wrong function", what, t);
  else CHECK(f == swhd_runtime_jump, "%s: jump %08x not to the runtime", what, t);
}

static uint32_t fa(int i) { return 0x80004000u + 0x40u * (uint32_t)i; }

int main(void) {
  for (int i = 0; i < COUNT; i++) table_[i].address = fa(i), table_[i].run = fns[i];
  Model m[5];
  memset(m, 0, sizeof m);
  // an empty site and target 0 (what an empty entry holds), an unknown address, then known ones
  expect_call(0, &m[0], 0, "empty");
  expect_call(0, &m[0], 0x80004004u, "unknown");
  expect_jump(&m[4], 0, "empty");
  // patterns of 1..12 targets: cycles (more targets than entries: every call misses), A A A B, random
  for (int k = 1; k <= 12; k++)
    for (int r = 0; r < 40; r++) {
      expect_call(1, &m[1], fa((r % k) * 3 + 1), "cycle");
      expect_jump(&m[4], fa((r % k) * 5 + 2), "cycle");
    }
  for (int r = 0; r < 400; r++) expect_call(2, &m[2], r % 4 == 3 ? fa(9) : fa(10), "AAAB");
  for (int r = 0; r < 400; r++) expect_jump(&m[4], r % 5 == 4 ? fa(11) : fa(12 + (r / 50) % 2), "AAAAB");
  unsigned seed = 7;
  for (int r = 0; r < 20000; r++) {
    seed = seed * 1103515245u + 12345u;
    int pick = (int)(seed >> 16) % 23;  // mostly a few targets, some rare ones and some unknown addresses
    uint32_t t = pick < 14 ? fa(pick % 5) : pick < 20 ? fa(5 + (int)(seed >> 8) % 50) : fa(pick) + 8;
    // two "threads" taking turns at the same sites (a thread switch at a poll changes who calls, not the cache)
    int thread = (r / 37) % 2;
    expect_call(3, &m[3], thread ? t : fa((pick % 3) + 30), "random");
    if (r % 3 == 0) expect_jump(&m[4], t, "random");
  }
  // a target that calls its own site once more, inside the call (the site is changed under it)
  for (int r = 0; r < 50; r++) {
    ran = -1;
    nested_site(&cpu, r % 2 ? fa(63) : fa(r % 6));
    CHECK(ran == (r % 2 ? 63 : r % 6), "nested: ran %d", ran);
  }
  unsigned long finds = swhd_n[SWHD_N_FIND], slow = swhd_n[SWHD_N_ICALL_MISS] + swhd_n[SWHD_N_IJUMP_MISS];
  CHECK(finds == model_finds, "table asked %lu times, the model says %lu", finds, model_finds);
  CHECK(slow == model_slow, "entry 0 missed %lu times, the model says %lu", slow, model_slow);
  CHECK(swhd_n[SWHD_N_ICALL] + swhd_n[SWHD_N_IJUMP] > 25000, "too few calls");
  printf("ways %d: %lu calls + jumps, %lu past entry 0, %lu table lookups, %d to the runtime; %s (%d failures)\n",
         WII_SWHD_ICACHE, swhd_n[SWHD_N_ICALL] + swhd_n[SWHD_N_IJUMP], slow, finds, dispatches, failures ? "FAILED" : "ok", failures);
  return failures != 0;
}

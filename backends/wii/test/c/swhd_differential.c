// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// Differential check of SWHD's translation (s_X, swhd/swhd_ppc.h) against emit.py's (f_x) for the same guest
// functions: test_recomp_swhd.py builds this with a generated list (SWHD_CASES: {address, f_x, s_X}) and the two
// translations. Each case runs from the same pseudo-random registers and memory under both; what a caller can see
// under the PowerPC EABI must agree: r1-r4, r13, r14-r31, f1-f2 and f14-f31 (both halves), CR fields 2-4, the
// stores to memory and the hardware accesses. A case that faults or runs too long under emit.py's code is skipped.
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <unistd.h>

#include "swhd/swhd_glue.h"

typedef struct { uint32_t address; GuestFunction ours; PpcFunc swhd; } Case;
// Options of test_recomp_swhd_cg2.py: SWHD_RANDOM_GQR0: GQR0 quantized in a third of the states. SWHD_TABLES: switch
// tables {address, value} put in memory, one entry changed in some states. SWHD_ON_OFF: the first side is SWHD's own
// translation without a word (off_X, reached through SWHD's entries here), and every loop turn polls: the poll
// changes GQR0 now and then, and both sides must have polled as often.
#include SWHD_CASES  // const Case cases[]; const int case_count;

Cpu cpu;
int interrupt_budget = 1 << 30;
GxPipe gx_pipe;
int gx_efb_pokes_waiting;
static uint64_t hw_digest;
static sigjmp_buf escape;
static volatile int escaping;

void poll_interrupts(void) { interrupt_budget = 1 << 30; }
uint32_t hw_read(uint32_t a, int b) { hw_digest = hw_digest * 31 + a * 7 + (uint32_t)b; return a * 2654435761u >> (32 - 8 * b); }
#ifdef SWHD_PIPE_WINDOW
// (kirbywgpipe, test_recomp_fifofast.py; build with -DWII_RECOMP_PIPE_INLINE) cpu.h's inline pipe in a random state:
// the linear window gx_pipe.lin_at..lin_end in a small ring (closed in some states, any room), the burst on or off
// with some bytes in it, EFB pokes waiting now and then. A store to the pipe that reaches hw_write "shows" the ring
// as the runtime would and opens 8 bytes more (so the order of window stores and hw_write calls matters). Both
// sides must leave the same ring bytes, the same lin_at / lin_end and the same burst.
static uint8_t ring_bytes[1024];
typedef struct { uint8_t ring[sizeof ring_bytes]; GxPipe pipe; int pokes; } PipeState;
static PipeState pipe_start, pipe_ours;
static void pipe_save(PipeState* p) { memcpy(p->ring, ring_bytes, sizeof ring_bytes); p->pipe = gx_pipe; p->pokes = gx_efb_pokes_waiting; }
static void pipe_load(const PipeState* p) { memcpy(ring_bytes, p->ring, sizeof ring_bytes); gx_pipe = p->pipe; gx_efb_pokes_waiting = p->pokes; }
#endif
void hw_write(uint32_t a, uint32_t v, int b) {
  hw_digest = hw_digest * 31 + a * 13 + v * 3 + (uint32_t)b;
#ifdef SWHD_PIPE_WINDOW
  // the window and burst as each hw_write sees them: the order of window stores and hw_write calls counts
  hw_digest = hw_digest * 31 + (uint64_t)(gx_pipe.lin_at ? gx_pipe.lin_at - ring_bytes + 1 : 0) * 17 +
              (uint64_t)(gx_pipe.lin_end ? gx_pipe.lin_end - ring_bytes + 1 : 0) * 5 + gx_pipe.used;
  if (a - 0xcc008000u < 0x1000u && gx_pipe.lin_at && gx_pipe.lin_end + 8 <= ring_bytes + sizeof ring_bytes) gx_pipe.lin_end += 8;
#endif
}
uint64_t guest_time_base(void) { return 123456789; }
#if defined(SWHD_ON_OFF) && !defined(SWHD_POLL_RT)
static int first_side, polls, polls_first;
#define SIDE(k) (first_side ? off_side(k) : (k)->swhd)
static PpcFunc off_side(const Case* k);
#else
#define SIDE(k) ((k)->swhd)
#endif
// Calls through a register reach the cases (each side its own form); anything else escapes.
static const Case* case_at(uint32_t a);
static int dispatched;  // emit.py's form dispatches by a call: one that never ends runs out of stack before time
void dispatch(uint32_t a) {
  const Case* k = case_at(a);
  if (!k || ++dispatched > 2000) siglongjmp(escape, 2);
  k->ours();
}
void unimplemented(uint32_t a, const char* n) { (void)a; (void)n; siglongjmp(escape, 2); }
void trap_taken(uint32_t a) { (void)a; }
// Anything else the code calls (stubs a test generates for the runtime's other functions).
void escape_now(void) { siglongjmp(escape, 2); }
// SWHD's runtime entries: a case that reaches one is skipped (ours ran) or fails.
#ifdef SWHD_POLL_RT
// (kirbyregcc, with SWHD_ON_OFF) every function entry and loop turn polls (the poll arms cpu.preempt again, two polls
// in three), and a poll does to the register file what a thread switch does: the whole file is saved, another thread
// overwrites it, the saved one is loaded back. A register the code holds only in a local at an entry check (where the
// file must be whole) comes back as the old value the file had: both sides must still end the same, and poll as often.
static int polls, polls_first, first_side;
void swhd_poll(Cpu* c) {
  Cpu saved = *c;
  polls++;
  for (int i = 0; i < 32; i++) c->r[i] = 0xDEAD0000u + (uint32_t)i, c->f[i] = c->p[i] = -1.0;
  for (int i = 0; i < 32; i++) c->crb[i] = 1;
  *c = saved;
  c->preempt = polls % 3 != 0;
}
PpcFunc swhd_self;
void swhd_poll_again(Cpu* c) { PpcFunc self = swhd_self; swhd_poll(c); self(c); }
void swhd_loop_poll(Cpu* c) { swhd_poll(c); }
#define SWHD_POLLS_DEFINED 1
#else
void swhd_poll(Cpu* c) { (void)c; }
void swhd_poll_again(Cpu* c) { (void)c; siglongjmp(escape, 2); }
#endif
#if defined(SWHD_POLLS_DEFINED)
#elif defined(SWHD_ON_OFF)
void swhd_loop_poll(Cpu* c) { if (++polls % 3 == 0) c->spr[912] = c->spr[912] ? 0 : 0x05060705u; }
#else
void swhd_loop_poll(Cpu* c) { (void)c; }
#endif
#ifndef SWHD_POLLS_DEFINED
PpcFunc swhd_self;
#endif
void ppc_dispatch(Cpu* c) {
  const Case* k = case_at(c->pc);
  if (!k) siglongjmp(escape, 2);
  SIDE(k)(c);
}
void swhd_icall_miss(Cpu* c, uint32_t t, uint32_t* a, PpcFunc* f) {
  const Case* k = case_at(t);
  if (!k) siglongjmp(escape, 2);
  *a = t, *f = SIDE(k);
  SIDE(k)(c);
}
PpcFunc swhd_ijump_miss(Cpu* c, uint32_t* a, PpcFunc* f) {
  const Case* k = case_at(c->pc);
  if (!k) siglongjmp(escape, 2);
  *a = c->pc, *f = SIDE(k);
  return SIDE(k);
}
void ppc_unimplemented(Cpu* c, uint32_t a, uint32_t i) { (void)c; (void)a; (void)i; siglongjmp(escape, 2); }
void ppc_trap(Cpu* c, uint32_t a) { (void)c; (void)a; }
const SwhdEntry swhd_table[1];
const int swhd_table_count;

static const Case* case_at(uint32_t a) {  // cases are in address order
  int lo = 0, hi = case_count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) >> 1;
    if (cases[mid].address == a) return &cases[mid];
    if (cases[mid].address < a) lo = mid + 1; else hi = mid - 1;
  }
  return 0;
}
#ifdef WII_SWHD_ICACHE
// (kirbyicache) an N-entry site's out-of-line side, as the title has it (swhd/swhd_icache.h), over the cases: a
// target that is not a case escapes. SWHD_ICACHE_HEADER: a test's changed copy of the header.
static PpcFunc swhd_find(uint32_t a) {
  const Case* k = case_at(a);
  return k ? SIDE(k) : 0;
}
static void swhd_runtime_jump(Cpu* c) { (void)c; siglongjmp(escape, 2); }
#ifdef SWHD_ICACHE_HEADER
#include SWHD_ICACHE_HEADER
#else
#include "swhd/swhd_icache.h"
#endif
#endif

#ifdef SWHD_ON_OFF
static PpcFunc off_side(const Case* k) { return off_functions[k - cases]; }
#endif

static void on_signal(int s) { (void)s; if (escaping) siglongjmp(escape, 1); _exit(9); }

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

#define AREA 0x80100000u
#define AREA_BYTES 0x100000u

#ifdef SWHD_PIPE_WINDOW
static int pipe_moved;
#endif
static void random_state(void) {
  memset(&cpu, 0, sizeof cpu);
  for (int i = 0; i < 32; i++) {
    uint64_t v = next();
    cpu.r[i] = (v & 3) ? AREA + (uint32_t)(v >> 8) % (AREA_BYTES - 0x1000) : (uint32_t)(v >> 32) % 64;
    double d = (double)(int64_t)(next() % 2000000) / 1000.0 - 1000.0;
    cpu.f[i] = d;
    cpu.p[i] = (double)(float)(d * 0.5);
  }
  cpu.r[1] = AREA + AREA_BYTES - 0x2000;  // A stack with room below it.
  for (int i = 0; i < 8; i++) cpu.cr[i] = next() & 15;
  cpu.lr = 0x80001234u; cpu.ctr = (uint32_t)(next() % 40) + 1;
#ifdef SWHD_POLL_RT
  cpu.preempt = 1;
#endif
  cpu.ca = next() & 1; cpu.so = 0; cpu.ov = 0; cpu.xer_string = 0;
  // GQR0 floats, the others float or quantized (u8, u16, s8, s16) with a scale, for loads and stores.
  static const uint32_t types[] = {0, 4, 5, 6, 7};
  cpu.spr[912] = 0;
  for (int i = 1; i < 8; i++) {
    uint64_t v = next();
    cpu.spr[912 + i] = types[v % 5] | (uint32_t)((v >> 8) & 63) << 8 | types[(v >> 16) % 5] << 16 | (uint32_t)((v >> 24) & 63) << 24;
  }
#ifdef SWHD_RANDOM_GQR0
  if (next() % 3 == 0) cpu.spr[912] = types[next() % 5] | (uint32_t)(next() & 63) << 8 | types[next() % 5] << 16 | (uint32_t)(next() & 63) << 24;
#endif
  uint8_t* m = flat(AREA);
  // Words of memory: pointers into the area (structures that point at each other), small numbers, or anything.
  for (uint32_t i = 0; i < AREA_BYTES; i += 4) {
    uint64_t v = next();
    uint32_t w = (v & 3) == 0 ? (uint32_t)(v >> 32) : (v & 3) == 1 ? (uint32_t)(v >> 40) % 64
               : AREA + (uint32_t)(v >> 8) % (AREA_BYTES - 0x1000);
    m[i] = (uint8_t)(w >> 24); m[i + 1] = (uint8_t)(w >> 16); m[i + 2] = (uint8_t)(w >> 8); m[i + 3] = (uint8_t)w;
  }
#ifdef SWHD_PIPE_WINDOW
  for (unsigned i = 0; i < sizeof ring_bytes; i++) ring_bytes[i] = (uint8_t)next();
  memset(&gx_pipe, 0, sizeof gx_pipe);
  uint64_t w = next();
  if (w % 6) {
    gx_pipe.lin_at = ring_bytes + (w >> 8) % 64;
    gx_pipe.lin_end = gx_pipe.lin_at + ((w >> 16) % 4 ? (w >> 20) % 48 : (w >> 20) % 600);
  }
  gx_pipe.on = (w >> 32) & 1;
  gx_pipe.used = (uint32_t)(w >> 40) % 33;
  for (unsigned i = 0; i < 32; i++) gx_pipe.bytes[i] = (uint8_t)next();
  gx_efb_pokes_waiting = (w >> 48) % 7 == 0;
#endif
#ifdef SWHD_TABLES
  int count = sizeof table_words / sizeof *table_words, change = next() % 2;
  for (int i = 0; i < count; i++) wr32s(table_words[i].address, table_words[change && next() % 4 == 0 ? next() % count : (unsigned)i].value);
#endif
}

static int same_double(double a, double b) {
  if (isnan(a) && isnan(b)) return 1;
  return memcmp(&a, &b, 8) == 0;
}

int main(int argc, char** argv) {
  int states = argc > 1 ? atoi(argv[1]) : 40;
  int verbose = argc > 2;
  // Only the area is guest memory: an access anywhere else faults, and the state is skipped (memory outside the
  // area would keep what the first run stored there).
  if (mmap(GUEST_BASE, 0x40000000, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;
  if (mprotect(flat(AREA), AREA_BYTES, PROT_READ | PROT_WRITE)) return 3;
  signal(SIGSEGV, on_signal); signal(SIGBUS, on_signal); signal(SIGALRM, on_signal); signal(SIGILL, on_signal);
  uint8_t* before = malloc(AREA_BYTES);
  uint8_t* after_ours = malloc(AREA_BYTES);
  Cpu start, ours;
  int compared = 0, skipped = 0, failed_cases = 0;
  for (int k = 0; k < case_count; k++) {
    int failed = 0, ran = 0;
    for (int s = 0; s < states && !failed; s++) {
      random_state();
      start = cpu;
      memcpy(before, flat(AREA), AREA_BYTES);
#ifdef SWHD_PIPE_WINDOW
      pipe_save(&pipe_start);
#endif
      struct itimerval t = {{0, 0}, {0, 20000}}, longer = {{0, 0}, {3, 0}}, off = {{0, 0}, {0, 0}};
      hw_digest = 0, dispatched = 0;
      escaping = 1;
      setitimer(ITIMER_REAL, &t, 0);
      if (sigsetjmp(escape, 1)) { setitimer(ITIMER_REAL, &off, 0); escaping = 0; skipped++; continue; }
#ifdef SWHD_ON_OFF
      first_side = 1, polls = 0;
#endif
      cases[k].ours();
      setitimer(ITIMER_REAL, &off, 0);
      escaping = 0;
      ours = cpu;
      uint64_t hw_ours = hw_digest;
      memcpy(after_ours, flat(AREA), AREA_BYTES);
      cpu = start;
      memcpy(flat(AREA), before, AREA_BYTES);
#ifdef SWHD_PIPE_WINDOW
      pipe_save(&pipe_ours);
      pipe_load(&pipe_start);
#endif
      hw_digest = 0, dispatched = 0;
      escaping = 1;
      setitimer(ITIMER_REAL, &longer, 0);  // (the first side ended: only a loop without end takes this long)
      if (sigsetjmp(escape, 1)) {
        setitimer(ITIMER_REAL, &off, 0); escaping = 0;
        printf("%08x state %d: emit.py's code ran, SWHD's escaped or faulted\n", cases[k].address, s);
        failed = 1; break;
      }
#ifdef SWHD_ON_OFF
      first_side = 0, polls_first = polls, polls = 0;
#endif
      swhd_cr_in(&cpu);
      cases[k].swhd(&cpu);
      swhd_cr_out(&cpu);
      setitimer(ITIMER_REAL, &off, 0);
      escaping = 0;
      ran++;
      if (ours.spr[912] != cpu.spr[912]) { printf("%08x state %d: gqr0 %08x vs %08x\n", cases[k].address, s, ours.spr[912], cpu.spr[912]); failed = 1; }
#ifdef SWHD_ON_OFF
      if (polls != polls_first) { printf("%08x state %d: polls %d vs %d\n", cases[k].address, s, polls_first, polls); failed = 1; }
#endif
      static const int gprs[] = {1, 2, 3, 4, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31};
      for (unsigned i = 0; i < sizeof gprs / sizeof *gprs; i++)
        if (ours.r[gprs[i]] != cpu.r[gprs[i]]) { if (verbose || !failed) printf("%08x state %d: r%d %08x vs %08x\n", cases[k].address, s, gprs[i], ours.r[gprs[i]], cpu.r[gprs[i]]); failed = 1; }
      for (int i = 1; i < 32; i++) {
        if (i > 2 && i < 14) continue;
        if (!same_double(ours.f[i], cpu.f[i]) || !same_double(ours.p[i], cpu.p[i])) {
          if (verbose || !failed) printf("%08x state %d: f%d %a/%a vs %a/%a\n", cases[k].address, s, i, ours.f[i], ours.p[i], cpu.f[i], cpu.p[i]);
          failed = 1;
        }
      }
      for (int f = 2; f <= 4; f++)
        if (ours.cr[f] != cpu.cr[f]) { if (verbose || !failed) printf("%08x state %d: cr%d %x vs %x\n", cases[k].address, s, f, ours.cr[f], cpu.cr[f]); failed = 1; }
      if (memcmp(after_ours, flat(AREA), AREA_BYTES)) {
        uint32_t i = 0;
        while (after_ours[i] == flat(AREA)[i]) i++;
        printf("%08x state %d: memory differs first at %08x (%02x%02x%02x%02x%02x%02x%02x%02x vs %02x%02x%02x%02x%02x%02x%02x%02x from %08x)\n",
               cases[k].address, s, AREA + i, after_ours[i & ~7u], after_ours[(i & ~7u) + 1], after_ours[(i & ~7u) + 2],
               after_ours[(i & ~7u) + 3], after_ours[(i & ~7u) + 4], after_ours[(i & ~7u) + 5], after_ours[(i & ~7u) + 6],
               after_ours[(i & ~7u) + 7], flat(AREA)[i & ~7u], flat(AREA)[(i & ~7u) + 1], flat(AREA)[(i & ~7u) + 2],
               flat(AREA)[(i & ~7u) + 3], flat(AREA)[(i & ~7u) + 4], flat(AREA)[(i & ~7u) + 5], flat(AREA)[(i & ~7u) + 6],
               flat(AREA)[(i & ~7u) + 7], AREA + (i & ~7u));
        failed = 1;
      }
      if (hw_ours != hw_digest) { printf("%08x state %d: hardware accesses differ\n", cases[k].address, s); failed = 1; }
#ifdef SWHD_PIPE_WINDOW
      if (memcmp(pipe_ours.ring, ring_bytes, sizeof ring_bytes) || pipe_ours.pipe.lin_at != gx_pipe.lin_at ||
          pipe_ours.pipe.lin_end != gx_pipe.lin_end || pipe_ours.pipe.used != gx_pipe.used ||
          memcmp(pipe_ours.pipe.bytes, gx_pipe.bytes, sizeof gx_pipe.bytes)) {
        printf("%08x state %d: pipe differs (window at +%ld vs +%ld, burst %u vs %u)\n", cases[k].address, s,
               pipe_ours.pipe.lin_at ? (long)(pipe_ours.pipe.lin_at - ring_bytes) : -1L,
               gx_pipe.lin_at ? (long)(gx_pipe.lin_at - ring_bytes) : -1L, pipe_ours.pipe.used, gx_pipe.used);
        failed = 1;
      }
      if (pipe_ours.pipe.lin_at != pipe_start.pipe.lin_at) pipe_moved++;
#endif
    }
    compared += ran;
    failed_cases += failed;
    if (!ran && !failed && getenv("SWHD_DIFF_UNCOMPARED")) printf("%08x never compared\n", cases[k].address);
  }
  printf("cases %d, states compared %d, skipped %d, cases failing %d\n", case_count, compared, skipped, failed_cases);
#ifdef SWHD_PIPE_WINDOW
  printf("pipe window moved in %d states\n", pipe_moved);
#endif
  return failed_cases ? 1 : 0;
}

// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// The Wii native-function library's run-time side and bodies (runtime/wii_nativelib.c, swhd/wii_nativelib.h), on
// synthetic data: the row words, each body's guard (hardware addresses, GQR0, indices, overlaps hand the call back),
// and the bodies' results against plain reference arithmetic. The equivalence with the game's own translated code is
// recomp/tools/check_wii_nativelib.py's job (it needs a game's generated code). Run by test_recomp_wii_nativelib.py.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "swhd/swhd_glue.h"
#include "swhd/wii_nativelib.h"
#include "wii_nativelib_rows.h"

Cpu cpu;
GxPipe gx_pipe;
int gx_efb_pokes_waiting;
int interrupt_budget;
void poll_interrupts(void) {}
uint32_t hw_read(uint32_t a, int b) { (void)a; (void)b; return 0; }
void hw_write(uint32_t a, uint32_t v, int b) { (void)a; (void)v; (void)b; }
uint64_t guest_time_base(void) { return 0; }
void swhd_poll(Cpu* c) { (void)c; }
void swhd_poll_again(Cpu* c) { (void)c; }
void swhd_loop_poll(Cpu* c) { (void)c; }
PpcFunc swhd_self;
void ppc_dispatch(Cpu* c) { (void)c; }
void swhd_icall_miss(Cpu* c, uint32_t t, uint32_t* a, PpcFunc* f) { (void)c; (void)t; (void)a; (void)f; }
PpcFunc swhd_ijump_miss(Cpu* c, uint32_t* a, PpcFunc* f) { (void)c; (void)a; (void)f; return 0; }
void ppc_unimplemented(Cpu* c, uint32_t a, uint32_t i) { (void)c; (void)a; (void)i; }
void ppc_trap(Cpu* c, uint32_t a) { (void)c; (void)a; }
const SwhdEntry swhd_table[1];
const int swhd_table_count;

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const char* words[8];
static const char* row_word(int row) { return words[row]; }
static void w32(uint32_t a, uint32_t v) { wr32s(a, v); }
static uint32_t r32(uint32_t a) { return rd32s(a); }
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bitsf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static void test_words(void) {
  unsigned char s[WII_NL_MAX_ROWS];
  CHECK(wii_nl_decide(s, NULL, NULL, NULL) == 0 && s[0] == 1 && s[1] == 1 && s[2] == 1, "default: every row on");
  CHECK(s[WII_NL_NUM_ROWS] == 2, "rows past the table are off");
  wii_nl_decide(s, "0", NULL, NULL);
  CHECK(s[0] == 2 && s[1] == 2 && s[2] == 2, "WII_NATIVE=0: all off");
  wii_nl_decide(s, "1", NULL, NULL);
  CHECK(s[0] == 1, "WII_NATIVE=1 is not off");
  int unknown = wii_nl_decide(s, NULL, " ps_mtx_concat , nope,axfx_reverb_kernel", NULL);
  CHECK(unknown == 1 && s[0] == 2 && s[1] == 2 && s[2] == 1, "WII_NATIVE_OFF list (spaces, unknown name counted)");
  wii_nl_decide(s, NULL, "ps_mtx_conca", NULL);
  CHECK(s[1] == 1, "a prefix is not a row");
  words[2] = "0"; words[0] = "1";
  wii_nl_decide(s, "0", NULL, row_word);
  CHECK(s[0] == 1 && s[1] == 2 && s[2] == 2, "WII_NATIVE_<ROW> wins over WII_NATIVE=0");
  words[0] = NULL; words[2] = NULL;
  CHECK(wii_nl_row_id("ps_mtx_copy", 11) == 2 && wii_nl_row_id("ps_mtx_cop", 10) == -1, "row ids");
}

#define A 0x80100000u
static void fill_mtx(uint32_t at, uint32_t seed) {
  for (int i = 0; i < 12; i++) w32(at + 4 * i, fbits((float)((int)(seed * 7 + i * 13) % 17 - 8) / 4.0f));
}

static void test_copy(void) {
  Cpu c; memset(&c, 0, sizeof c);
  fill_mtx(A, 1);
  w32(A + 4, 0x00000123u);   // a denormal: psq_st flushes it to +0
  w32(A + 8, 0x80000001u);   // to -0
  w32(A + 12, 0x7F800001u);  // a signalling NaN keeps its bits
  c.r[3] = A; c.r[4] = A + 0x100;
  CHECK(nl_ps_mtx_copy(&c) == 1, "copy ran");
  CHECK(r32(A + 0x104) == 0 && r32(A + 0x108) == 0x80000000u && r32(A + 0x10C) == 0x7F800001u, "flush and NaN bits: %08X %08X %08X",
        r32(A + 0x104), r32(A + 0x108), r32(A + 0x10C));
  for (int i = 4; i < 12; i++) CHECK(r32(A + 0x100 + 4 * i) == r32(A + 4 * i), "word %d copied", i);
  CHECK(c.f[2] == (double)bitsf(r32(A + 16)) && c.p[2] == (double)bitsf(r32(A + 20)), "f2 is the third pair");
  // guards: a quantised GQR0, a hardware address: nothing written, 0 returned
  w32(A + 0x100, 0x11111111u);
  c.spr[912] = 0x00070000u;
  CHECK(nl_ps_mtx_copy(&c) == 0 && r32(A + 0x100) == 0x11111111u, "quantised GQR0 load hands back");
  c.spr[912] = 0x00000005u;
  CHECK(nl_ps_mtx_copy(&c) == 0, "quantised GQR0 store hands back");
  c.spr[912] = 0x00030003u;
  CHECK(nl_ps_mtx_copy(&c) == 1, "GQR0 types 1-3 are floats too");
  c.r[4] = 0xCC008000u;
  CHECK(nl_ps_mtx_copy(&c) == 0, "a hardware destination hands back");
  c.r[4] = 0x87FFFFF0u;
  CHECK(nl_ps_mtx_copy(&c) == 0, "a range across a 128 MiB block hands back");
}

static void test_concat(void) {
  Cpu c; memset(&c, 0, sizeof c);
  uint32_t a = A, b = A + 0x40, ab = A + 0x80, unit = A + 0xC0;
  fill_mtx(a, 3); fill_mtx(b, 5);
  w32(unit, 0); w32(unit + 4, fbits(1.0f));
  c.r[3] = a; c.r[4] = b; c.r[5] = ab;
  c.f[14] = 7.0; c.f[15] = 8.0; c.f[31] = 9.0;
  CHECK(nl_ps_mtx_concat(&c, unit) == 1, "concat ran");
  // reference: ab = a x b with the bottom row (0, 0, 0, 1), each step rounded to single as the code does
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 4; j++) {
      double s = (double)bitsf(r32(a + 16 * i)) * (double)bitsf(r32(b + 4 * j));
      s = to_single(s);
      for (int k = 1; k < 3; k++) s = to_single((double)bitsf(r32(b + 16 * k + 4 * j)) * (double)bitsf(r32(a + 16 * i + 4 * k)) + s);
      if (j >= 2) s = to_single((j == 3 ? 1.0 : 0.0) * (double)bitsf(r32(a + 16 * i + 12)) + s);
      CHECK(r32(ab + 16 * i + 4 * j) == double_to_single_flushed(s), "ab[%d][%d] %08X want %08X", i, j, r32(ab + 16 * i + 4 * j),
            double_to_single_flushed(s));
    }
  CHECK(c.f[14] == 7.0 && c.f[15] == 8.0 && c.f[31] == 9.0, "first halves of f14/f15/f31 kept");
  CHECK(c.p[31] == 1.0, "f31's second half is the unit row's (as stfd/lfd leave it)");
  c.spr[912] = 0x00040000u;
  CHECK(nl_ps_mtx_concat(&c, unit) == 0, "quantised GQR0 hands back");
  c.spr[912] = 0; c.r[5] = 0xCD000000u;
  CHECK(nl_ps_mtx_concat(&c, unit) == 0, "hardware output hands back");
  c.r[5] = ab;
  CHECK(nl_ps_mtx_concat(&c, 0xCC000000u) == 0, "hardware constant hands back");
}

// A reverb state at S with lines from L, buffers from BUF; r2 constants at R2 (1.0, 0.5, 0.5, magic, 0.0).
#define S 0x80200000u
#define L 0x80201000u
#define BUF 0x80240000u
#define R2 0x80280000u
static void reverb_state(Cpu* c, uint32_t elen) {
  memset(ppc_ptr(S), 0, 0x50000);
  uint32_t next = L;
  for (int ch = 0; ch < 3; ch++) {
    w32(S + 4 * ch, next); next += 4 * elen;
    w32(S + 0x2C + 4 * ch, 0);
    for (int k = 0; k < 3; k++) { w32(S + 0x44 + 12 * ch + 4 * k, next); next += 4 * 10; }
    for (int k = 0; k < 2; k++) { w32(S + 0x98 + 8 * ch + 4 * k, next); next += 4 * 10; }
    w32(S + 0xC8 + 4 * ch, next); next += 4 * 10;
    w32(S + 0xE0 + 4 * ch, 10);
  }
  w32(S + 0x18, elen);
  for (int k = 0; k < 3; k++) w32(S + 0x74 + 4 * k, 10);
  for (int k = 0; k < 2; k++) w32(S + 0xB8 + 4 * k, 10);
  w32(S + 0x0C, 5); w32(S + 0x10, 3); w32(S + 0x14, 0);
  w32(S + 0x140, fbits(1.0f));
  for (int k = 0; k < 3; k++) w32(BUF + 4 * k, BUF + 0x100 + 0x200 * k);
  for (int k = 0; k < 3; k++)
    for (int i = 0; i < 96; i++) w32(BUF + 0x100 + 0x200 * k + 4 * i, (uint32_t)(i * 1000 - 40000 + k));
  w32(R2 - 16, fbits(1.0f)); w32(R2 - 12, fbits(0.5f)); w32(R2 - 8, fbits(0.5f));
  w32(R2 - 32, 0x43300000u); w32(R2 - 28, 0x80000000u); w32(R2 - 20, 0);
  memset(c, 0, sizeof *c);
  c->r[1] = 0x80300000u; c->r[2] = R2; c->r[3] = BUF; c->r[4] = S; c->lr = 0x80001234u; c->ctr = 77;
  w32(c->r[1] + 4, 0);
}
static int reverb(Cpu* c) { return nl_axfx_reverb_kernel(c, -16, -12, -8, -32, -20); }

static void test_reverb(void) {
  Cpu c;
  reverb_state(&c, 200);
  CHECK(reverb(&c) == 1, "reverb ran");
  // the input reached the early line at the third tap (index 0 then 1, 2, ...): sample i of channel ch as a float
  for (int ch = 0; ch < 3; ch++)
    for (int i = 0; i < 96; i += 19)
      CHECK(r32(r32(S + 4 * ch) + 4 * i) == fbits((float)(int32_t)(i * 1000 - 40000 + ch)), "early line ch %d sample %d", ch, i);
  CHECK(r32(S + 0x0C) == 101 && r32(S + 0x10) == 99 && r32(S + 0x14) == 96, "tap indices advanced: %u", r32(S + 0x0C));
  CHECK(r32(S + 0x68) == 96 % 10 && r32(S + 0xB4) == 96 % 10 && r32(S + 0xD8) == 96 % 10, "line indices wrapped");
  CHECK(r32(c.r[1] + 4) == 0x80001234u, "the return address went to the caller's frame");
  CHECK(c.ctr == 0 && c.r[3] == BUF, "ctr 0, r3 as the code leaves it");
  // every gain 0 and every line empty: nothing comes back out (the input only fills lines), so the outputs are 0
  for (int ch = 0; ch < 3; ch++)
    CHECK(r32(BUF + 0x100 + 0x200 * ch) == 0 && r32(BUF + 0x100 + 0x200 * ch + 4 * 95) == 0, "silent output ch %d", ch);
  // the second bus: written, r3 left at its end
  reverb_state(&c, 200);
  for (int k = 0; k < 3; k++) w32(BUF + 0x20 + 4 * k, BUF + 0x800 + 0x200 * k);
  w32(S + 0x13C, BUF + 0x20);
  w32(BUF + 0x800, 0x55555555u);
  CHECK(reverb(&c) == 1 && c.r[3] == BUF + 0x800 + 96 * 4 && r32(BUF + 0x800) != 0x55555555u, "bus out, r3 %08X", c.r[3]);
  // busy: bit 1 cleared, nothing else
  reverb_state(&c, 200);
  w32(S + 0x10C, 7);
  CHECK(reverb(&c) == 1 && r32(S + 0x10C) == 5 && r32(S + 0x0C) == 5 && c.ctr == 77, "busy frame skipped");
  // guards: each returns 0 with nothing written
  struct { uint32_t at, v; const char* what; } bad[] = {
      {S + 0x0C, 200, "a tap index at its length"},
      {S + 0x18, 0, "an empty early line"},
      {S + 0x44, S + 0x40, "a comb line over the state"},
      {S + 0x98, 0xCC008000u, "an allpass line in the hardware"},
      {BUF + 4, 0xCC000000u, "a buffer in the hardware"},
      {BUF + 8, S + 0x10, "a buffer over the state"},
      {S + 0xE4, 0, "a last allpass line of length 0"},
      {S + 0x38, 5, "a predelay index past its length (length 0x3C set below)"},
      {S + 0x138, 0xCC000000u, "a send table in the hardware"},
  };
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    reverb_state(&c, 200);
    w32(bad[i].at, bad[i].v);
    if (bad[i].at == S + 0x38) w32(S + 0x3C, 5);
    uint32_t before = r32(BUF + 0x100);
    CHECK(reverb(&c) == 0 && r32(BUF + 0x100) == before && r32(c.r[1] + 4) == 0 && c.ctr == 77, "guard: %s", bad[i].what);
  }
  reverb_state(&c, 200);
  c.r[4] = 0xCC008000u;
  CHECK(reverb(&c) == 0, "a state in the hardware hands back");
}

int main(void) {
  if (mmap(GUEST_BASE, 0x40000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;
  test_words();
  test_copy();
  test_concat();
  test_reverb();
  printf(failures ? "%d failures\n" : "all passed\n", failures);
  return failures != 0;
}

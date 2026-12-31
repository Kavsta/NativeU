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

// WII_RECOMP_AX_FX_FAST: frames the reverb's single-precision loop took (test_reverb_f32)
static unsigned long reverb_f32_hits;
void wii_nl_fx_counts(unsigned long long out[4]);
#define NL_REVERB_F32_HIT() (reverb_f32_hits++)
// batch nw4r1: concat_v's fused way and the dirty state's one window test, counted
static unsigned long nw_fused_hits, nw_window_hits;
#define NL_PS_FAST_HIT() (nw_fused_hits++)
#define NL_PW_TAKEN() (nw_window_hits++)
// batch spline1: the calls bspline2_eval's body took
static unsigned long bs_hits;
#define NL_BSPLINE_HIT() (bs_hits++)
void wii_nl_bs_counts(unsigned long long out[8]);
// batch yarn2: the outermost calls yarn_subdiv's body took, the subtrees it handed to the function past its host frames
static unsigned long sd_hits, sd_again_n;
#define NL_SUBDIV_HIT() (sd_hits++)
#define NL_SUBDIV_AGAIN() (sd_again_n++)
void wii_nl_sd_counts(unsigned long long out[8]);
#include "swhd/swhd_glue.h"
#include "swhd/wii_nativelib.h"
#include "wii_nativelib_rows.h"

Cpu cpu;
GxPipe gx_pipe;
int gx_efb_pokes_waiting;
int interrupt_budget;
void poll_interrupts(void) {}
uint32_t hw_read(uint32_t a, int b) { (void)a; (void)b; return 0; }
// The write-gather pipe's sink: every byte a body sends, in order.
static uint8_t pipe[4096];
static int pipe_n, not_pipe;
void hw_write(uint32_t a, uint32_t v, int b) {
  if (a - 0xCC008000u >= 0x1000u) { not_pipe++; return; }
  for (int i = b - 1; i >= 0 && pipe_n < (int)sizeof pipe; i--) pipe[pipe_n++] = (uint8_t)(v >> (8 * i));
}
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

static const char* words[WII_NL_MAX_ROWS];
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
  unknown = wii_nl_decide(s, NULL, "gx2, gx_begin,gx", NULL);
  int off2 = 1, on1 = 1;
  for (int k = 0; k < wii_nl_batches[1].count; k++) off2 &= s[wii_nl_batches[1].first + k] == 2;
  for (int k = 0; k < wii_nl_batches[0].count; k++) on1 &= s[wii_nl_batches[0].first + k] == (wii_nl_row_id("gx_begin", 8) == wii_nl_batches[0].first + k ? 2 : 1);
  CHECK(unknown == 1 && off2 && on1 && s[0] == 1, "WII_NATIVE_OFF: a batch's name is its rows, others stay");
  CHECK(wii_nl_row_id("ps_mtx_copy", 11) == 2 && wii_nl_row_id("ps_mtx_cop", 10) == -1, "row ids");
  const int cv = wii_nl_row_id("ps_mtx_concat_v", 15), dv = wii_nl_row_id("gx_set_dirty_state_v", 20);
  wii_nl_decide(s, NULL, "ps_mtx_concat", NULL);
  CHECK(s[cv] == 2 && s[dv] == 1, "a base off: the row over it off too");
  wii_nl_decide(s, NULL, "gx1", NULL);
  CHECK(s[dv] == 2 && s[cv] == 1, "the base's batch off: the row over it off too");
  words[3] = "0";
  wii_nl_decide(s, NULL, NULL, row_word);
  CHECK(s[dv] == 2, "WII_NATIVE_<BASE>=0: the row over it off too");
  words[3] = NULL;
  wii_nl_decide(s, NULL, "nw4r1", NULL);
  CHECK(s[cv] == 2 && s[dv] == 2 && s[1] == 1 && s[3] == 1, "nw4r1 off: the bases stay");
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

// ---- the GX rows: each body's bytes against hand-written ones, its state stores, its guard ----
#define GXS 0x80300000u
#define GXR2 0x80310000u
#define GXR13 0x80320000u
#define OBJ 0x80330000u
#define KGX (-0x100)
static Cpu gx_cpu(void) {
  Cpu c; memset(&c, 0, sizeof c);
  memset(ppc_ptr(GXS), 0, 0x40000);
  c.r[1] = 0x80340000u; c.r[2] = GXR2; c.r[13] = GXR13; c.lr = 0x80001234u;
  w32(GXR2 + KGX, GXS);
  w32(GXS, 0x00010001u);
  pipe_n = not_pipe = 0;
  return c;
}
static int sent(const char* hex) {  // the pipe holds exactly these bytes
  int n = 0;
  for (; *hex; hex++) {
    if (*hex == ' ') continue;
    unsigned v; sscanf(hex, "%2x", &v); hex++;
    if (n >= pipe_n || pipe[n] != v) { printf("byte %d: %02X want %02X; ", n, n < pipe_n ? pipe[n] : 0, v); return 0; }
    n++;
  }
  return n == pipe_n && !not_pipe;
}
static void test_gx(void) {
  Cpu c = gx_cpu();
  // a draw with nothing dirty; then with the flush primitive (2 vertices of 5 bytes: 3 zero words); then dirty
  c.r[3] = 0x98; c.r[4] = 3; c.r[5] = 0x0102;
  CHECK(nl_gx_begin(&c, KGX) == 1 && sent("9B 0102"), "GXBegin");
  c = gx_cpu(); w32(GXS, 0); w32(GXS + 4, 0x00020005u); c.r[3] = 0x80; c.r[5] = 4;
  CHECK(nl_gx_begin(&c, KGX) == 1 && sent("98 0002 00000000 00000000 00000000 80 0004") && r32(GXS) == 1, "GXBegin with the flush primitive");
  c = gx_cpu(); w32(GXS + 0x5FC, 1);
  CHECK(nl_gx_begin(&c, KGX) == 0 && pipe_n == 0, "GXBegin with something dirty hands back");
  c = gx_cpu(); w32(GXS, 0); w32(GXS + 4, 0xFFFF0200u); c.r[3] = 0x80; c.r[5] = 4;
  CHECK(nl_gx_begin(&c, KGX) == 0 && pipe_n == 0, "GXBegin with a flush primitive past the bound hands back");
  // a matrix: bits kept (a signalling NaN too), denormals flushed
  c = gx_cpu(); c.r[3] = OBJ; c.r[4] = 3;
  for (int i = 0; i < 12; i++) w32(OBJ + 4 * i, 0x3F800000u + i);
  w32(OBJ, 0x7F800001u); w32(OBJ + 4, 0x80000001u);
  CHECK(nl_gx_load_pos_mtx_imm(&c) == 1 && sent("10 000B000C 7F800001 80000000 3F800002 3F800003 3F800004 3F800005 3F800006 3F800007"
        "3F800008 3F800009 3F80000A 3F80000B"), "GXLoadPosMtxImm");
  pipe_n = 0; c.spr[912] = 0x00040000u;
  CHECK(nl_gx_load_pos_mtx_imm(&c) == 0 && pipe_n == 0, "a quantised GQR0 hands back before the first byte");
  c.spr[912] = 0; c.r[3] = 0xCC001000u;
  CHECK(nl_gx_load_pos_mtx_imm(&c) == 0 && pipe_n == 0, "a matrix in the hardware block hands back");
  c = gx_cpu(); c.r[3] = OBJ; c.r[4] = 0x43; c.r[5] = 1;
  CHECK(nl_gx_load_tex_mtx_imm(&c) == 1 && sent("10 0007050C 00000000 00000000 00000000 00000000 00000000 00000000 00000000 00000000"), "GXLoadTexMtxImm 2x4");
  // the dirty state: the counts, a vertex format, the descriptor's sizes, a matrix index
  c = gx_cpu();
  w32(GXS + 0x254, 0x00000010u); w32(GXS + 0x14, 0x00002200u); w32(GXS + 0x18, 1); wr8s(GXS + 0x5FB, 2); w32(GXS + 0x20, 0xAABBCCDDu);
  w32(GXS + 0x80, 0x12345678u); w32(GXS + 0x84, 0x9ABCDEF0u);
  w32(GXS + 0x5FC, 0x0400001Cu);
  CHECK(nl_gx_set_dirty_state(&c, KGX, -0x20, -0x28, -0x30, -0x40, -0x44) == 1, "dirty state ran");
  CHECK(sent("61 00000010  08 50 00002200 08 60 00000001 10 00001008 00000011"
             "08 71 AABBCCDD 08 81 00000000 08 91 00000000 00"
             "08 30 12345678 10 00001018 12345678 08 40 9ABCDEF0 10 00001019 9ABCDEF0"), "dirty state's bytes");
  CHECK(r32(GXS + 0x5FC) == 0 && rd8s(GXS + 0x5FB) == 0 && r32(GXS) == 0x00010001u, "nothing left dirty");
  c = gx_cpu(); w32(GXR2 + KGX, 0xCC001000u);
  CHECK(nl_gx_set_dirty_state(&c, KGX, -0x20, -0x28, -0x30, -0x40, -0x44) == 0 && pipe_n == 0, "a state block in the hardware block hands back");
  // a texture: the map's register numbers go in the top bytes; a palette one hands back
  c = gx_cpu(); c.r[3] = OBJ; c.r[4] = OBJ + 0x40; c.r[5] = 1; wr8s(OBJ + 0x1F, 2); w32(OBJ + 8, 0x00012345u);
  static const int32_t t[6] = {-0x80, -0x78, -0x70, -0x68, -0x60, -0x58};
  for (int i = 0; i < 6; i++) wr8s(GXR13 + t[i] + 1, 0x81 + 4 * i);
  CHECK(nl_gx_load_tex_obj_preloaded(&c, KGX, t[0], t[1], t[2], t[3], t[4], t[5]) == 1 &&
        sent("61 81000000 61 85000000 61 89012345 61 8D000000 61 91000000 61 95000000"), "GXLoadTexObjPreLoaded");
  CHECK(r32(GXS + 0x568) == 0x89012345u && r32(GXS + 0x5FC) == 1 && r32(GXS) == 0x00010000u, "its state");
  wr8s(OBJ + 0x1F, 0); pipe_n = 0;
  CHECK(nl_gx_load_tex_obj_preloaded(&c, KGX, t[0], t[1], t[2], t[3], t[4], t[5]) == 0 && pipe_n == 0, "a palette texture hands back");
  wr8s(OBJ + 0x1F, 2); c.r[3] = OBJ; c.r[4] = 0; w32(GXS + 0x518, 0x80004000u);
  CHECK(nl_gx_load_tex_obj(&c, KGX, 0x80004004u, t[0], t[1], t[2], t[3], t[4], t[5]) == 0 && pipe_n == 0, "another region callback hands back");
  // a switch: the case comes from the table; an address that is no case hands back
  c = gx_cpu(); c.r[3] = 9; c.r[4] = 3; w32(OBJ + 36, 0x80005000u + 0x0D4);
  CHECK(nl_gx_set_vtx_desc(&c, KGX, 0x80005000u, OBJ) == 1 && r32(GXS + 0x14) == 0x600 && r32(GXS + 0x5FC) == 8, "GXSetVtxDesc position");
  c.r[3] = 9; w32(OBJ + 36, 0x80005000u + 0x0D8); w32(GXS + 0x5FC, 0);
  CHECK(nl_gx_set_vtx_desc(&c, KGX, 0x80005000u, OBJ) == 0 && r32(GXS + 0x5FC) == 0, "an unknown case hands back");
  // a stage register, its bounds
  c = gx_cpu(); c.r[3] = 2; c.r[4] = 15; c.r[5] = 8; c.r[6] = 10; c.r[7] = 1; w32(GXS + 0x188, 0xC4000000u);
  CHECK(nl_gx_set_tev_color_in(&c, KGX) == 1 && sent("61 C400F8A1") && r32(GXS + 0x188) == 0xC400F8A1u && r32(GXS) == 0x00010000u, "GXSetTevColorIn");
  c.r[3] = 16; pipe_n = 0;
  CHECK(nl_gx_set_tev_color_in(&c, KGX) == 0 && pipe_n == 0, "a stage past the last hands back");
  c = gx_cpu(); c.r[3] = 25; c.r[4] = 0x90001000u; c.r[5] = 12;
  CHECK(nl_gx_set_array(&c) == 1 && sent("08 A1 10001000 08 B1 0000000C"), "GXSetArray (NBT is the normals' array)");
}

// The memory and string rows (batch mem1) against plain byte loops written from their description, and the guards.
#define MA 0x80020000u
#define MB 0x80028000u
#define DELAY 0x80030000u
static Cpu mem_cpu(uint32_t r3, uint32_t r4, uint32_t r5) {
  Cpu c; memset(&c, 0x11, sizeof c);
  c.r[1] = 0x80010000u; c.r[3] = r3; c.r[4] = r4; c.r[5] = r5; c.lr = 0x80001234u; c.ca = 0;
  return c;
}
static void test_memory(void) {
  static uint8_t want[1024], line[1024];
  uint8_t* m = ppc_ptr(MA);
  int bad = 0, regs = 0;
  for (int n = 0; n < 300; n++)  // every length and alignment, overlaps on both sides
    for (int by = -40; by <= 40; by += 1 + (n + by & 3)) {
      for (int i = 0; i < 1024; i++) m[i] = line[i] = (uint8_t)(i * 13 + n);
      const int from = 100 + (n & 7);
      memcpy(want, line, sizeof want);
      for (int i = 0; i < n; i++) want[from + by + i] = line[from + i];
      Cpu c = mem_cpu(MA + from + by, MA + from, n);
      bad += nl_c_memmove(&c) != 1 || memcmp(m, want, sizeof want);
      regs += c.r[3] != MA + from + by || c.ctr != (n && by ? 0 : 0x11111111u);
      // upwards the source ends past, or on, its last byte; downwards, or byte by byte, it is as it was
      regs += by < 0 && n >= 128 && !(by & 7) ? c.r[4] - (MA + from + n - 1) > 1 : by < 0 && n > 20 && n < 128 && !(by & 3) ? c.r[4] - (MA + from + n - 1) > 1 : c.r[4] != MA + from;
      if (n >= 128 && by && !(by & 7)) regs += c.f[1] == mem_cpu(0, 0, 0).f[1];  // the last block's doubles
    }
  CHECK(!bad && !regs, "memmove: %d wrong, %d with a wrong register", bad, regs);
  for (int n = 0; n < 300; n++)
    for (int at = 0; at < 8; at++) {
      const uint8_t v = n % 3 ? 0xA0 + at : 0;
      for (int i = 0; i < 1024; i++) m[i] = want[i] = (uint8_t)i;
      for (int i = 0; i < n; i++) want[64 + at + i] = v;
      Cpu c = mem_cpu(MA + 64 + at, 0xFFFFFF00u | v, n);
      bad += nl_c_memset(&c) != 1 || memcmp(m, want, sizeof want) || r32(c.r[1] + 4) != c.lr;
      regs += c.r[3] != MA + 64 + at || c.r[4] != (n >= 32 && v ? v | v << 8 : 0xFFFFFF00u | v) || c.ca != (n != 0);
    }
  CHECK(!bad && !regs, "memset: %d wrong, %d with a wrong register", bad, regs);
  static const uint32_t away[] = {0xCC008000u, 0xCD000000u, 0xC8000000u, 0xE0000000u, 0x81800000u, 0x94000000u, 0x817FFFFFu, 0x93FFFFFFu, 0x20000000u};
  for (unsigned i = 0; i < sizeof away / sizeof away[0]; i++) {
    Cpu c = mem_cpu(away[i], MA, 2); CHECK(nl_c_memmove(&c) == 0, "memmove to %08X hands back", away[i]);
    c = mem_cpu(MA, away[i], 2); CHECK(nl_c_memmove(&c) == 0, "memmove from %08X hands back", away[i]);
    c = mem_cpu(away[i], 0, 2); CHECK(nl_c_memset(&c) == 0, "memset at %08X hands back", away[i]);
    c = mem_cpu(away[i], MA, 0); CHECK(nl_c_memmove(&c) == 1 && nl_c_memset(&c) == 1, "no bytes, nothing touched");
    if ((away[i] & 0xFFFF) == 0xFFFF) wr8s(away[i], 'x');
    c = mem_cpu(away[i], MA, 0); CHECK(nl_c_strlen(&c) == 0, "strlen at %08X hands back", away[i]);
    if ((away[i] & 0xFFFF) == 0xFFFF) wr8s(MA, 'x');
    c = mem_cpu(away[i], MA, 2); CHECK(nl_c_strcmp(&c) == 0 && nl_c_strncmp(&c) == 0, "strcmp at %08X hands back", away[i]);
    c = mem_cpu(MA, away[i], 2); CHECK(nl_c_strcmp(&c) == 0 && nl_c_strncmp(&c) == 0, "strcmp with %08X hands back", away[i]);
  }
  Cpu c = mem_cpu(MA, MB, 0x10000); CHECK(nl_c_memmove(&c) == 1, "64 KiB is taken");
  c = mem_cpu(MA, MB, 0x10001); CHECK(nl_c_memmove(&c) == 0 && nl_c_memset(&c) == 0, "more is the game's");
  c = mem_cpu(MA, (MA + 8) ^ 0x40000000u, 64); CHECK(nl_c_memmove(&c) == 0, "an overlap through the other mirror hands back");
  c = mem_cpu(MA, MB ^ 0x40000000u, 64); CHECK(nl_c_memmove(&c) == 1, "no overlap: any mirror");
  c = mem_cpu(0x80010004u, 0, 4); CHECK(nl_c_memset(&c) == 0, "a fill over the saved lr hands back");
  c = mem_cpu(0x80010008u, 0, 4); CHECK(nl_c_memset(&c) == 1, "above it is fine");
}
static void test_strings(void) {
  int bad = 0;
  for (int n = 0; n < 40; n++) for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++) for (int kind = 0; kind < 4; kind++) {
    uint8_t* a = ppc_ptr(MA + x); uint8_t* b = ppc_ptr(MB + y);
    memset(ppc_ptr(MA), 0xEE, 128); memset(ppc_ptr(MB), 0xDD, 128);
    for (int i = 0; i < n; i++) a[i] = b[i] = (uint8_t)(1 + (i * 37 + n) % 255);
    a[n] = b[n] = 0;
    int at = n;  // where it ends
    if (kind && n) {
      at = (n * 5 + x) % n;
      if (kind == 1) a[at] = 0; else if (kind == 2) b[at] = 0; else b[at] = b[at] == 0xFF ? 1 : 0xFF;
    }
    const uint32_t want = (uint32_t)a[at] - b[at];
    Cpu c = mem_cpu(MA + x, MB + y, 0);
    bad += nl_c_strcmp(&c) != 1 || c.r[3] != want || c.r[4] != MB + y + at;
    for (int most = 0; most < n + 10; most++) {
      c = mem_cpu(MA + x, MB + y, most);
      bad += nl_c_strncmp(&c) != 1 || c.r[3] != (at < most ? want : 0) || c.r[4] != MB + y + (at < most ? at : most - 1) || c.ca != 1;
    }
    c = mem_cpu(MB + y, 0, 0);
    const uint32_t len = (uint32_t)strlen((char*)b);
    bad += nl_c_strlen(&c) != 1 || c.r[3] != len || c.r[4] != MB + y + len;
  }
  CHECK(!bad, "strings: %d wrong", bad);
  memset(ppc_ptr(MA), 'x', 0x10008);
  Cpu c = mem_cpu(MA, MA, 0); CHECK(nl_c_strlen(&c) == 0 && nl_c_strcmp(&c) == 0, "over 64 KiB hands back");
}
static void test_delay(void) {
  // one channel's line of 4 samples: 128 of 128 of the input kept, half of the delayed sample out and back in
  for (uint32_t i = 0; i < 0x4000; i += 4) w32(DELAY + i, 0);
  for (int k = 0; k < 3; k++) {
    w32(DELAY + 4 * k, DELAY + 0x100 + 0x40 * k);
    w32(DELAY + 0x80 + 4 * k, DELAY + 0x1000 + 0x400 * k);
    w32(DELAY + 0x1000 + 0x400 * k, 0x1000 << k);
  }
  w32(DELAY + 0x10, 4); w32(DELAY + 0x18, 64); w32(DELAY + 0x28, 0); w32(DELAY + 0x2C, 64);
  Cpu c = mem_cpu(DELAY + 0x80, DELAY, 0);
  CHECK(nl_axfx_delay_kernel(&c) == 1 && c.ctr == 0 && c.r[3] == DELAY + 0x80, "the delay ran");
  int bad = 0;
  for (int k = 0; k < 3; k++) for (int i = 0; i < 96; i++)
    bad += r32(DELAY + 0x1000 + 0x400 * k + 4 * i) != (i && i % 4 == 0 && i / 4 < 32 ? (uint32_t)(0x1000 << k) >> (i / 4) : 0);
  CHECK(!bad && r32(DELAY + 0x0C) == 0, "echoes every 4 samples, each half as loud (%d wrong)", bad);
  w32(DELAY + 0x0C, 4); c = mem_cpu(DELAY + 0x80, DELAY, 0); CHECK(nl_axfx_delay_kernel(&c) == 0, "an index past the line hands back");
  w32(DELAY + 0x0C, 0); w32(DELAY + 4, 0xCC008000u); CHECK(nl_axfx_delay_kernel(&c) == 0, "a line in the hardware hands back");
  w32(DELAY + 0x34, 3); CHECK(nl_axfx_delay_kernel(&c) == 1 && r32(DELAY + 0x34) == 1, "busy: bit 1 cleared, nothing else");
}

// batches sdk1 / sdk2 (PSMTX / PSVEC): small integer-valued inputs, whose results are exact (or nearly, past the
// reciprocal estimates), against plain arithmetic; what each writes back; and each guard
static float rdf(uint32_t a) { return bitsf(r32(a)); }
static void put_vec(uint32_t a, float x, float y, float z) { w32(a, fbits(x)); w32(a + 4, fbits(y)); w32(a + 8, fbits(z)); }
static void put_mtx(uint32_t a, const float* m) { for (int i = 0; i < 12; i++) w32(a + 4 * i, fbits(m[i])); }
#define SDA 0x80300000u
static void test_sdk(void) {
  Cpu c; memset(&c, 0, sizeof c);
  const uint32_t m = A + 0x200, v = A + 0x300, d = A + 0x340, r2 = SDA + 0x8000;
  w32(r2 - 0x10, fbits(0.0f)); w32(r2 - 0x0C, fbits(1.0f)); w32(r2 - 0x08, fbits(0.5f)); w32(r2 - 0x04, fbits(3.0f));
  c.r[2] = r2;
  // identity
  for (int i = 0; i < 12; i++) w32(m + 4 * i, 0x12345678u);
  c.r[3] = m;
  CHECK(nl_ps_mtx_identity(&c, -0x10, -0x0C) == 1, "identity ran");
  for (int i = 0; i < 12; i++) CHECK(rdf(m + 4 * i) == ((i == 0 || i == 5 || i == 10) ? 1.0f : 0.0f), "identity word %d", i);
  CHECK(c.f[1] == 0.0 && c.p[1] == 1.0 && c.f[2] == 1.0 && c.p[2] == 0.0, "identity: f1 (0, 1), f2 (1, 0)");
  c.spr[912] = 0x00000004u;
  CHECK(nl_ps_mtx_identity(&c, -0x10, -0x0C) == 0, "identity: quantised GQR0 store hands back");
  c.spr[912] = 0; c.r[3] = 0xCC008000u;
  CHECK(nl_ps_mtx_identity(&c, -0x10, -0x0C) == 0, "identity: hardware matrix hands back");
  c.r[2] = 0xCC000010u; c.r[3] = m;
  CHECK(nl_ps_mtx_identity(&c, -0x10, -0x0C) == 0, "identity: a constant in the hardware hands back");
  c.r[2] = r2;
  // magnitude, normalise
  put_vec(v, 3, 4, 12);
  c.r[3] = v;
  CHECK(nl_ps_vec_mag(&c, -0x08, -0x04) == 1 && fabs(c.f[1] - 13.0) < 1e-4 && c.f[1] == c.p[1], "mag (3, 4, 12) = %f", c.f[1]);
  put_vec(v, 0, -0.0f, 0);
  CHECK(nl_ps_vec_mag(&c, -0x08, -0x04) == 1 && c.f[1] == 0.0 && c.f[2] == 0.0, "mag of zero is zero (no estimate)");
  c.r[3] = 0xCD000000u;
  CHECK(nl_ps_vec_mag(&c, -0x08, -0x04) == 0, "mag: hardware vector hands back");
  c.r[3] = v; c.r[2] = 0xCC000010u;
  CHECK(nl_ps_vec_mag(&c, -0x08, -0x04) == 0, "mag: a constant in the hardware hands back");
  c.r[2] = 0xCC000008u;
  CHECK(nl_ps_vec_mag(&c, -0x08, 0x10) == 0, "mag: the second constant in the hardware hands back");
  c.r[4] = d; c.r[2] = 0xCC000010u;
  CHECK(nl_ps_vec_normalize(&c, -0x08, -0x04) == 0, "normalize: a constant in the hardware hands back");
  c.r[2] = 0xCC000008u;
  CHECK(nl_ps_vec_normalize(&c, -0x08, 0x10) == 0, "normalize: the second constant in the hardware hands back");
  c.r[2] = r2;
  put_vec(v, 3, 4, 0); w32(d + 12, 0x5A5A5A5Au);
  c.r[3] = v; c.r[4] = d;
  CHECK(nl_ps_vec_normalize(&c, -0x08, -0x04) == 1, "normalize ran");
  CHECK(fabs(rdf(d) - 0.6) < 1e-5 && fabs(rdf(d + 4) - 0.8) < 1e-5 && rdf(d + 8) == 0.0f && r32(d + 12) == 0x5A5A5A5Au,
        "normalize (3, 4, 0): %f %f %f, the word past it kept", rdf(d), rdf(d + 4), rdf(d + 8));
  CHECK(c.f[1] == 3.0 && c.p[1] == 3.0, "normalize: f1 is the 3.0 it loaded");
  c.r[4] = 0x87FFFFFCu;
  CHECK(nl_ps_vec_normalize(&c, -0x08, -0x04) == 0, "normalize: an output across a 128 MiB block hands back");
  // matrix x vector, in place
  const float tm[12] = {1, 2, 3, 10, 4, 5, 6, 20, 7, 8, 9, 30};
  put_mtx(m, tm); put_vec(v, 1, -1, 2);
  c.r[3] = m; c.r[4] = v; c.r[5] = v;
  CHECK(nl_ps_mtx_mult_vec(&c) == 1, "mult_vec ran");
  CHECK(rdf(v) == 15 && rdf(v + 4) == 31 && rdf(v + 8) == 47, "mult_vec in place: %g %g %g", rdf(v), rdf(v + 4), rdf(v + 8));
  CHECK(c.f[1] == 2.0 && c.p[1] == 1.0 && c.f[2] == 7.0 && c.p[2] == 8.0, "mult_vec: f1 (z, 1), f2 the third row's first pair");
  c.r[5] = 0xCC008000u;
  CHECK(nl_ps_mtx_mult_vec(&c) == 0, "mult_vec: hardware output hands back");
  // cross product
  put_vec(v, 1, 2, 3); put_vec(v + 16, 4, 5, 6);
  c.r[3] = v; c.r[4] = v + 16; c.r[5] = d;
  CHECK(nl_ps_vec_cross(&c) == 1 && rdf(d) == -3 && rdf(d + 4) == 6 && rdf(d + 8) == -3, "cross: %g %g %g", rdf(d), rdf(d + 4), rdf(d + 8));
  c.r[5] = v;
  CHECK(nl_ps_vec_cross(&c) == 1 && rdf(v) == -3 && rdf(v + 4) == 6 && rdf(v + 8) == -3, "cross into its first input");
  c.spr[912] = 0x00050000u;
  CHECK(nl_ps_vec_cross(&c) == 0, "cross: quantised GQR0 load hands back");
  c.spr[912] = 0;
  // apply translation / scale (frsp first), into another matrix
  put_mtx(m, tm);
  c.r[3] = m; c.r[4] = m + 0x40; c.f[1] = 1.0; c.f[2] = 2.0; c.f[3] = 3.0;
  CHECK(nl_ps_mtx_trans_apply(&c) == 1, "trans_apply ran");
  for (int i = 0; i < 12; i++) CHECK(rdf(m + 0x40 + 4 * i) == tm[i] + (i % 4 == 3 ? (float)(i / 4 + 1) : 0.0f), "trans_apply word %d", i);
  c.f[1] = 1.0000000001; c.f[2] = -2.0; c.f[3] = 0.5;
  CHECK(nl_ps_mtx_scale_apply(&c) == 1 && c.f[1] == 1.0, "scale_apply ran, f1 rounded to single");
  const float row_scale[3] = {1.0f, -2.0f, 0.5f};
  for (int i = 0; i < 12; i++) CHECK(rdf(m + 0x40 + 4 * i) == tm[i] * row_scale[i / 4], "scale_apply word %d", i);
  c.r[4] = 0xCC000000u;
  CHECK(nl_ps_mtx_trans_apply(&c) == 0 && nl_ps_mtx_scale_apply(&c) == 0, "apply: hardware output hands back");
  // inverse: diag(2, 4, 8) with a translation; a singular matrix leaves the output alone and returns 0
  const float dm[12] = {2, 0, 0, 1, 0, 4, 0, 2, 0, 0, 8, 3};
  put_mtx(m, dm);
  c.r[3] = m; c.r[4] = m + 0x40;
  CHECK(nl_ps_mtx_inverse(&c) == 1 && c.r[3] == 1, "inverse ran, returns 1");
  const float want[12] = {0.5f, 0, 0, -0.5f, 0, 0.25f, 0, -0.5f, 0, 0, 0.125f, -0.375f};
  for (int i = 0; i < 12; i++) CHECK(fabs(rdf(m + 0x40 + 4 * i) - want[i]) < 1e-6, "inverse word %d: %g", i, rdf(m + 0x40 + 4 * i));
  const float sm[12] = {1, 2, 3, 0, 2, 4, 6, 0, 0, 0, 1, 0};
  put_mtx(m, sm); for (int i = 0; i < 12; i++) w32(m + 0x40 + 4 * i, 0x77777777u);
  c.r[3] = m;
  CHECK(nl_ps_mtx_inverse(&c) == 1 && c.r[3] == 0, "singular: returns 0");
  for (int i = 0; i < 12; i++) CHECK(r32(m + 0x40 + 4 * i) == 0x77777777u, "singular: output word %d untouched", i);
  c.r[3] = m; c.r[4] = 0xCD000000u;
  CHECK(nl_ps_mtx_inverse(&c) == 0, "inverse: hardware output hands back");
}

// WII_RECOMP_AX_FX_FAST (nl_reverb_frame_f32): the same frame with the word off and on, from the same memory and
// registers, must leave every byte of memory and every register alike. Random effects: lines anywhere in a heap (apart,
// touching, now and then overlapping), lengths 1-40 (and long ones), every index, the predelay / send / second bus or
// not, gains and line contents ordinary or the awkward kinds (denormals, infinities, quiet and signalling NaNs, huge),
// samples any int32; the constants' magic usual or not. Then fixed overlaps the single-precision loop must refuse.
static uint64_t xs = 0x9E3779B97F4A7C15ull;
static uint32_t xr(void) { xs ^= xs << 13; xs ^= xs >> 7; xs ^= xs << 17; return (uint32_t)(xs >> 11); }
static uint32_t xf(int tame) {
  if (tame || xr() % 4) { float f = ((float)(int)(xr() % 2000001) - 1000000.0f) / 1000000.0f * (tame ? 0.9f : 1.5f); return fbits(f); }
  switch (xr() % 8) {
  case 0: return xr() & 0x807FFFFFu;                    // denormal
  case 1: return 0x7F800000u | (xr() & 0x80000000u);     // infinity
  case 2: return 0x7FC00000u | (xr() & 0x803FFFFFu);     // quiet NaN
  case 3: return 0x7F800001u | (xr() & 0x803FFFFEu);     // signalling NaN
  case 4: return fbits((float)((int)(xr() % 100000)) * 1e30f);
  case 5: return 0x80000000u;
  case 6: return xr();
  default: return fbits(1e-38f * (float)(xr() % 100));  // near the bottom of the normal range
  }
}
#define RV_MEM 0x80400000u   // the test's heap: state, constants, tables, buffers, lines
#define RV_SIZE 0x40000u
static uint32_t rv_heap, rv_ints_lo, rv_ints_hi;  // the buffers (int32 samples): compared exactly
static uint32_t rv_take(uint32_t bytes, int gap) { uint32_t a = rv_heap; rv_heap += bytes + (gap ? 4u * (xr() % 5) : 0); return a; }
static uint32_t rv_line(uint32_t n, int tame) {
  uint32_t a = rv_take(4 * n, xr() & 1);
  for (uint32_t i = 0; i < n; i++) w32(a + 4 * i, xf(tame));
  return a;
}
static uint32_t rv_len(void) { return xr() % 16 == 0 ? 200 + xr() % 300 : 1 + xr() % 40; }
// a random effect; r2's constants at RV_MEM + 0x200 (displacements as reverb(): -16 one, -12 k1, -8 k2, -32 magic, -20 zero)
static void rv_make(Cpu* c, int tame, int send, int outb, int pre) {
  memset(ppc_ptr(RV_MEM), 0, RV_SIZE);
  const uint32_t st = RV_MEM, r2 = RV_MEM + 0x200, tabs = RV_MEM + 0x300;
  rv_heap = RV_MEM + 0x400;
  for (uint32_t i = 0; i < 0x148; i += 4) w32(st + i, xf(tame));
  w32(st + 0x10C, 0);
  const uint32_t elen = rv_len(), plen = pre ? rv_len() : 0;
  w32(st + 0x18, elen); w32(st + 0x3C, plen);
  for (int k = 0; k < 3; k++) w32(st + 0x0C + 4 * k, xr() % elen);
  w32(st + 0x38, plen ? xr() % plen : xr());
  for (int k = 0; k < 3; k++) { uint32_t n = rv_len(); w32(st + 0x74 + 4 * k, n); w32(st + 0x68 + 4 * k, xr() % n); }
  for (int k = 0; k < 2; k++) { uint32_t n = rv_len(); w32(st + 0xB8 + 4 * k, n); w32(st + 0xB0 + 4 * k, xr() % n); }
  for (int ch = 0; ch < 3; ch++) {
    uint32_t n = rv_len(); w32(st + 0xE0 + 4 * ch, n); w32(st + 0xD4 + 4 * ch, xr() % n);
    w32(st + 4 * ch, rv_line(elen, tame));
    w32(st + 0x2C + 4 * ch, plen ? rv_line(plen, tame) : 0);
    for (int k = 0; k < 3; k++) w32(st + 0x44 + 12 * ch + 4 * k, rv_line(r32(st + 0x74 + 4 * k), tame));
    for (int k = 0; k < 2; k++) w32(st + 0x98 + 8 * ch + 4 * k, rv_line(r32(st + 0xB8 + 4 * k), tame));
    w32(st + 0xC8 + 4 * ch, rv_line(n, tame));
  }
  rv_ints_lo = rv_heap - RV_MEM;
  for (int t = 0; t < 3; t++)
    for (int k = 0; k < 3; k++) {
      uint32_t b = rv_take(96 * 4, xr() & 1);
      w32(tabs + 12 * t + 4 * k, b);
      for (int i = 0; i < 96; i++) {
        uint32_t v = xr() % 6 == 0 ? (xr() & 1 ? 0x7FFFFFFFu : 0x80000000u) : xr() % 3 == 0 ? xr() : (uint32_t)((int32_t)(xr() % 16777216) - 8388608);
        w32(b + 4 * i, v);
      }
    }
  rv_ints_hi = rv_heap - RV_MEM;
  w32(st + 0x138, send ? tabs + 12 : 0);
  w32(st + 0x13C, outb ? tabs + 24 : 0);
  w32(r2 - 16, tame ? fbits(1.0f) : xf(0)); w32(r2 - 12, xf(tame)); w32(r2 - 8, xf(tame));
  w32(r2 - 32, xr() % 16 ? 0x43300000u : xf(0)); w32(r2 - 28, xr() % 8 ? 0x80000000u : xr()); w32(r2 - 20, xr() % 4 ? 0 : xf(tame));
  memset(c, 0, sizeof *c);
  for (int i = 0; i < 32; i++) { c->f[i] = single_to_double(xf(0)); c->p[i] = single_to_double(xf(0)); }
  c->r[1] = RV_MEM + 0x3F000; c->r[2] = r2; c->r[3] = tabs; c->r[4] = st; c->lr = 0x80001234u; c->ctr = 77;
}
static uint8_t rv_snap[RV_SIZE], rv_off[RV_SIZE];
static unsigned long rv_nan_pairs;
// one frame, word off then on, from the same start: 1 if alike (and *fast set when the single-precision loop ran)
static int rv_same(Cpu* c, int* fast, const char* what) {
  memcpy(rv_snap, ppc_ptr(RV_MEM), RV_SIZE);
  Cpu off = *c, on = *c;
  wii_nl_ax_fx_fast = 0;
  unsigned long h0 = reverb_f32_hits;
  int r_off = reverb(&off);
  CHECK(reverb_f32_hits == h0, "%s: word off, the single-precision loop ran", what);
  memcpy(rv_off, ppc_ptr(RV_MEM), RV_SIZE);
  memcpy(ppc_ptr(RV_MEM), rv_snap, RV_SIZE);
  wii_nl_ax_fx_fast = 1;
  int r_on = reverb(&on);
  wii_nl_ax_fx_fast = 0;
  *fast = reverb_f32_hits != h0;
  // A NaN against a NaN is alike (as check_wii_nativelib.py counts them): the compiler may swap a + or *'s operands
  // in either loop, and which NaN's bits come out follows the order. No sample can show it: a NaN reaches the
  // output only through fctiwz (0x80000000 whatever its bits) and nothing compares one.
  for (int i = 0; i < 32; i++) {  // f2's first half holds fctiwz's bits (a NaN as a double): exactly
    if (i != 2 && isnan(on.f[i]) && isnan(off.f[i])) on.f[i] = off.f[i];
    if (isnan(on.p[i]) && isnan(off.p[i])) on.p[i] = off.p[i];
  }
  int at = -1;
  const uint8_t* m = ppc_ptr(RV_MEM);
  for (int i = 0; i < RV_SIZE && at < 0; i += 4) {
    if (!memcmp(rv_off + i, m + i, 4)) continue;
    uint32_t a, b; memcpy(&a, rv_off + i, 4); memcpy(&b, m + i, 4);
    a = __builtin_bswap32(a); b = __builtin_bswap32(b);
    const int ints = (uint32_t)i >= rv_ints_lo && (uint32_t)i < rv_ints_hi;
    if (!ints && (a & 0x7f800000u) == 0x7f800000u && (a & 0x7fffffu) && (b & 0x7f800000u) == 0x7f800000u && (b & 0x7fffffu)) { rv_nan_pairs++; continue; }
    at = i;
  }
  int same = r_on == r_off && !memcmp(&on, &off, sizeof on) && at < 0;
  if (!same)
    CHECK(0, "%s: word on differs from off (returns %d/%d, registers %s, first memory word %x%s)", what, r_off, r_on,
          memcmp(&on, &off, sizeof on) ? "differ" : "alike", at, at >= 0 ? "" : " (none)");
  return same;
}
#if defined(__x86_64__)
#include <xmmintrin.h>
#endif
#if defined(__aarch64__)
static uint64_t fpcr_get(void) { uint64_t v; __asm__ volatile("mrs %0, fpcr" : "=r"(v)); return v; }
static void fpcr_set(uint64_t v) { __asm__ volatile("msr fpcr, %0" : : "r"(v)); }
#endif
static void test_reverb_f32(void) {
  Cpu c;
  int fast, ran = 0, refused = 0, rounds = 3000;
#if defined(__aarch64__)
  const uint64_t fpcr0 = fpcr_get();
#elif defined(__x86_64__)
  const unsigned csr0 = _mm_getcsr();
#endif
  for (int i = 0; i < rounds; i++) {
#if defined(__aarch64__)
    fpcr_set(i % 5 == 4 ? fpcr0 | (1ull << 24) : fpcr0);  // FZ now and then: both loops flush alike
#elif defined(__x86_64__)
    _mm_setcsr(i % 5 == 4 ? csr0 | 0x8040u : csr0);      // FTZ + DAZ now and then
#endif
    rv_make(&c, i & 1, xr() % 3 == 0, xr() % 3 == 0, xr() % 3 != 0);
    if (!rv_same(&c, &fast, "random effect")) { printf("  (round %d)\n", i); break; }
    ran += fast;
  }
#if defined(__aarch64__)
  fpcr_set(fpcr0);
#elif defined(__x86_64__)
  _mm_setcsr(csr0);
#endif
  CHECK(ran == rounds, "every apart effect takes the single-precision loop: %d of %d", ran, rounds);
  if (getenv("RV_DEBUG")) printf("  reverb f32: %d rounds, NaN-against-NaN words %lu\n", rounds, rv_nan_pairs);
  // overlaps it must refuse (and the double loop then runs: still alike)
  const uint32_t st = RV_MEM, r2 = RV_MEM + 0x200, tabs = RV_MEM + 0x300;
  for (int kind = 0; kind < 8; kind++)
    for (int i = 0; i < 40; i++) {
      rv_make(&c, 1, kind == 5, kind == 6, 1);
      w32(st + 0x74, 1);  w32(st + 0x68, 0);  // comb 0: one word a channel, written every sample
      const uint32_t comb0 = r32(st + 0x44), comb1_ch1 = r32(st + 0x44 + 12 + 4);
      const char* what = "?";
      switch (kind) {
      case 0: w32(st + 0x44 + 12, comb0); what = "two channels' comb lines the same"; break;
      case 1: w32(r2 - 20, 0); w32(st + 0x44, r2 - 20); what = "the zero constant in a comb line"; break;
      case 2: w32(st + 0xC8 + 4, r32(tabs + 4) + 4 * (xr() % 90)); what = "a last allpass line in an input buffer"; break;
      case 3: w32(st + 0x98, (comb1_ch1 & 0x3fffffffu) | 0xC0000000u); what = "a line over another through the mirror"; break;
      case 4: w32(st + 0x0, r32(st + 0x2C + 8)); what = "an early line over a predelay line"; break;
      case 5: w32(tabs + 12 + 8, comb0); what = "a send buffer over a comb line"; break;
      case 6: w32(tabs + 24 + 4, r32(st + 0x98 + 8)); what = "a second-bus buffer over an allpass line"; break;
      case 7: w32(tabs + 8, r32(tabs + 0) + 4 * (1 + xr() % 95)); what = "two input buffers overlapping"; break;
      }
      if (!rv_same(&c, &fast, what)) break;
      refused += !fast;
      if (fast) { CHECK(0, "%s: the single-precision loop ran", what); break; }
    }
  CHECK(refused == 8 * 40, "overlaps refused: %d", refused);
  // a touching pair (one line ends where the next starts) is apart
  rv_make(&c, 1, 0, 0, 0);
  w32(st + 0x44 + 4, r32(st + 0x44) + 4 * r32(st + 0x74));  // ch0 comb 1 right after ch0 comb 0
  CHECK(rv_same(&c, &fast, "touching lines") && fast, "touching lines take the single-precision loop");
  // word 2 (the check for dev runs): the double loop's result, both loops compared and found alike
  unsigned long long k0[4], k1[4];
  wii_nl_fx_counts(k0);
  int checked = 0;
  for (int i = 0; i < 200; i++) {
    rv_make(&c, i & 1, xr() % 3 == 0, xr() % 3 == 0, xr() % 3 != 0);
    memcpy(rv_snap, ppc_ptr(RV_MEM), RV_SIZE);
    Cpu off = c, chk = c;
    wii_nl_ax_fx_fast = 0; reverb(&off);
    memcpy(rv_off, ppc_ptr(RV_MEM), RV_SIZE);
    memcpy(ppc_ptr(RV_MEM), rv_snap, RV_SIZE);
    unsigned long h0 = reverb_f32_hits;
    wii_nl_ax_fx_fast = 2; reverb(&chk); wii_nl_ax_fx_fast = 0;
    checked += reverb_f32_hits != h0;
    CHECK(!memcmp(&off, &chk, sizeof off) && !memcmp(rv_off, ppc_ptr(RV_MEM), RV_SIZE), "check word: the double loop's bytes and registers exactly (round %d)", i);
  }
  wii_nl_fx_counts(k1);
  CHECK(checked == 200 && k1[0] - k0[0] == 200 && k1[1] - k0[1] == 200 && k1[2] == k0[2], "check word: %llu frames, %llu alike, %llu differ",
        k1[0] - k0[0], k1[1] - k0[1], k1[2] - k0[2]);
  // and it sees a difference: a word changed between the two loops' results
  {
    uint8_t* B = GUEST_BASE;
    uint64_t lo = 0x00500000u, hi = lo + 64;
    uint32_t st[20] = {0};
    const uint8_t zero_tag = 1;  // samples: compared exactly
    memset(B + lo, 0x11, 64);
    wii_nl_fx_save(B, &lo, &hi, &zero_tag, 1);
    memset(B + lo, 0x22, 64);                  // "the single-precision loop's" bytes
    wii_nl_fx_swap(B, st, 20);
    CHECK(B[lo] == 0x11, "check word: the bytes put back before the double loop");
    memset(B + lo, 0x22, 64); B[lo + 8] = 0x23;  // "the double loop's": one word off
    wii_nl_fx_counts(k0);
    wii_nl_fx_compare(B, st, 20);
    wii_nl_fx_counts(k1);
    CHECK(k1[2] == k0[2] + 1, "check word: a differing word is counted");
    wii_nl_fx_save(B, &lo, &hi, &zero_tag, 1); wii_nl_fx_swap(B, st, 20);
    st[3] = 1;                                   // the same bytes, an index off
    wii_nl_fx_compare(B, st, 20);
    wii_nl_fx_counts(k0);
    CHECK(k0[2] == k1[2] + 1, "check word: a differing index is counted");
  }
  // the busy frame and the guards are the word's too: nothing changes
  rv_make(&c, 1, 0, 0, 1);
  w32(st + 0x10C, 6);
  CHECK(rv_same(&c, &fast, "busy") && !fast, "busy frame: no loop");
}

// batch nw4r1 (kirbynw4r): ps_mtx_concat_v against ps_mtx_concat bit for bit (both its ways: the fused one when every
// output is finite, the scalar body otherwise), and gx_set_dirty_state_v's bytes through the linear window
// (WII_RECOMP_PIPE_INLINE builds) against the base row's through the pipe. Built with and without NL_PS_SCALAR.
static uint32_t nw_s = 12345;
static uint32_t nw_rnd(void) { nw_s ^= nw_s << 13; nw_s ^= nw_s >> 17; nw_s ^= nw_s << 5; return nw_s; }
static uint32_t nw_word(int wild) {
  static const uint32_t odd[] = {0, 0x80000000u, 0x00000001u, 0x807FFFFFu, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u,
                                 0xFF800000u, 0x7FC00000u, 0x7F800001u, 0x00800000u, 0x3F800000u, 0x1E3CE508u, 0xA0000001u};
  uint32_t r = nw_rnd();
  if (wild && r % 5 == 0) return odd[nw_rnd() % (sizeof odd / sizeof odd[0])];
  if (r % 3 == 0) return fbits((float)((int)(nw_rnd() % 33) - 16) / 8.0f);
  return (nw_rnd() & 0x8FFFFFFFu) | (0x30000000u + (nw_rnd() % 0x10000000u & 0x0F800000u));  // finite, wide exponents
}
static void test_nw4r(void) {
  uint32_t a = A, b = A + 0x40, ab = A + 0x80, unit = A + 0xC0, ab2 = A + 0x100;
  int fused = 0;
  for (int round = 0; round < 4000; round++) {
    const int wild = round & 1;
    for (int i = 0; i < 12; i++) { w32(a + 4 * i, nw_word(wild)); w32(b + 4 * i, nw_word(wild)); }
    w32(unit, nw_word(wild)); w32(unit + 4, round & 2 ? fbits(1.0f) : nw_word(wild));
    Cpu c1; memset(&c1, 0x5A, sizeof c1); c1.spr[912] = 0;
    c1.r[3] = a; c1.r[4] = b; c1.r[5] = ab;
    const int alias = round % 7 == 3;  // ab over a: the body must read everything first
    if (alias) c1.r[5] = a;
    Cpu c2 = c1;
    uint8_t keep[48]; memcpy(keep, ppc_ptr(a), 48);
    CHECK(nl_ps_mtx_concat(&c1, unit) == 1, "concat ran (round %d)", round);
    uint8_t want[48]; memcpy(want, ppc_ptr(c1.r[5]), 48);
    if (alias) memcpy(ppc_ptr(a), keep, 48);
    else c2.r[5] = ab2;
    CHECK(nl_ps_mtx_concat_v(&c2, unit) == 1, "concat_v ran (round %d)", round);
    CHECK(!memcmp(want, ppc_ptr(c2.r[5]), 48), "concat_v's matrix (round %d)", round);
    c2.r[5] = c1.r[5];
    for (int k = 0; k < 32; k++)
      CHECK(f64_as_u64(c1.f[k]) == f64_as_u64(c2.f[k]) && f64_as_u64(c1.p[k]) == f64_as_u64(c2.p[k]), "f%d after concat_v (round %d)", k, round);
    int fin = 1;
    for (int i = 0; i < 12; i++) fin &= (r32(c1.r[5] + 4 * i) & 0x7F800000u) != 0x7F800000u;
    fused += fin;
  }
  CHECK(fused > 1000, "concat_v rounds with every output finite: %d", fused);
#ifdef NL_PS_FUSED
  CHECK(nw_fused_hits == (unsigned long)fused, "concat_v took the fused way exactly when every output was finite: %lu of %d", nw_fused_hits, fused);
#else
  CHECK(nw_fused_hits == 0, "the scalar build has no fused way");
#endif
  Cpu c; memset(&c, 0, sizeof c);
  fill_mtx(a, 3); fill_mtx(b, 5); w32(unit, 0); w32(unit + 4, fbits(1.0f));  // finite: the fused way's guards
  c.r[3] = a; c.r[4] = b; c.r[5] = ab;
  const unsigned long hits = nw_fused_hits;
  CHECK(nl_ps_mtx_concat_v(&c, unit) == 1, "concat_v ran on a finite matrix");
#ifdef NL_PS_FUSED
  CHECK(nw_fused_hits == hits + 1, "the fused way");
#endif
  (void)hits;
  c.spr[912] = 0x00040000u;
  CHECK(nl_ps_mtx_concat_v(&c, unit) == 0, "concat_v: quantised GQR0 hands back");
  c.spr[912] = 0; c.r[5] = 0xCD000000u;
  CHECK(nl_ps_mtx_concat_v(&c, unit) == 0, "concat_v: hardware output hands back");
  c.r[5] = 0x87FFFFF0u;
  CHECK(nl_ps_mtx_concat_v(&c, unit) == 0, "concat_v: an output across a 128 MiB block hands back");
  c.r[5] = ab;
  CHECK(nl_ps_mtx_concat_v(&c, 0xCC000000u) == 0, "concat_v: hardware constant hands back");

  // the dirty state, base row through the pipe, then the _v row (through the window when the build has one)
  static uint8_t ring[2048], ring_base[2048];
  unsigned long whole = 0; int nw_max = 0;
  for (int round = 0; round < 600; round++) {
    const int room = round % 3;
    Cpu g = gx_cpu();
    if (round < 3) {
      w32(GXS + 0x254, 0x00000010u); w32(GXS + 0x14, 0x00002200u); w32(GXS + 0x18, 1); wr8s(GXS + 0x5FB, 2); w32(GXS + 0x20, 0xAABBCCDDu);
      w32(GXS + 0x80, 0x12345678u); w32(GXS + 0x84, 0x9ABCDEF0u);
      w32(GXS + 0x5FC, 0x0400001Cu);
    } else {  // every dirty bit (or a random set) over a random state: all the cursor's paths, the bound's worst cases
      for (uint32_t i = 4; i < 0x600; i += 4) w32(GXS + i, nw_rnd() % 4 ? nw_rnd() & 0x0F0F00FFu : nw_rnd());
      for (int i = 0; i < 4; i++) w32(GXS + 0x564 + 4 * i, 0);  // no map pointer: the C test has no hardware reads
      for (int i = 0; i < 8; i++) w32(GXS + 0x584 + 4 * i, 0);
      wr8s(GXS + 0x5FB, (uint8_t)nw_rnd());
      w32(GXS + 0x5FC, round & 1 ? 0xFFFFFFFFu : nw_rnd());
    }
    uint8_t state[0x600]; memcpy(state, ppc_ptr(GXS), sizeof state);
    Cpu g2 = g;
    // the base row under the same short window (room 1): its puts fill the window, then the pipe, as cpu.h's do
    memset(ring_base, 0xEE, sizeof ring_base);
    gx_pipe.lin_at = room == 1 ? ring_base : 0; gx_pipe.lin_end = room == 1 ? ring_base + 100 : 0;
    const int ran = nl_gx_set_dirty_state(&g, KGX, -0x20, -0x28, -0x30, -0x40, -0x44);
    const long base_in = gx_pipe.lin_at ? gx_pipe.lin_at - ring_base : 0;
    CHECK(ran == 1 || round >= 3, "dirty state ran");
    if (round >= 3 && pipe_n > 300) whole++;
    if (pipe_n > nw_max) nw_max = pipe_n;
    uint8_t base[4096]; const int base_n = pipe_n; memcpy(base, pipe, (size_t)pipe_n);
    uint8_t after[0x600]; memcpy(after, ppc_ptr(GXS), sizeof after);
    memcpy(ppc_ptr(GXS), state, sizeof state); pipe_n = 0;
    memset(ring, 0xEE, sizeof ring);
    // room 0: closed; 1: a window too short for the bound (the pipe); 2: room enough (one window test)
    gx_pipe.lin_at = room ? ring : 0; gx_pipe.lin_end = room == 1 ? ring + 100 : room == 2 ? ring + sizeof ring : 0;
    CHECK(nl_gx_set_dirty_state_v(&g2, KGX, -0x20, -0x28, -0x30, -0x40, -0x44) == ran, "dirty state _v ran as the base (round %d)", round);
    const int in_ring = gx_pipe.lin_at ? (int)(gx_pipe.lin_at - ring) : 0;
#ifdef WII_RECOMP_PIPE_INLINE
    if (room == 2 && ran) CHECK(in_ring == base_n && pipe_n == 0 && !memcmp(ring, base, (size_t)base_n), "room %d: the window took all %d bytes", room, base_n);
    else
#endif
    {
      CHECK(in_ring == base_in && !memcmp(ring, ring_base, sizeof ring) && pipe_n == base_n && !memcmp(pipe, base, (size_t)base_n),
            "room %d: the bytes (%d / %ld in the window, %d / %d through the pipe)", room, in_ring, base_in, pipe_n, base_n);
    }
    CHECK(!memcmp(after, ppc_ptr(GXS), sizeof after), "room %d: the state after", room);
    CHECK(!memcmp(&g, &g2, sizeof g), "room %d: the registers after", room);
    gx_pipe.lin_at = gx_pipe.lin_end = 0;
  }
  CHECK(whole > 50, "rounds sending over 300 bytes: %lu (most %d)", whole, nw_max);
#ifdef WII_RECOMP_PIPE_INLINE
  CHECK(nw_window_hits > 150, "calls by the window test: %lu", nw_window_hits);
#else
  CHECK(nw_window_hits == 0, "no window without the inline pipe");
#endif
}

// ---- batch spline1 (kirbyyarnnative): bspline2_eval against the game's code written out plainly: the recursion
// as the four basis functions have it (doubles, each single operation rounded by to_single, fres as the translation's
// division, the two multiply-add shapes product then sum), no value shared, nothing skipped but what the game's code
// skips. The body shares values, drops the terms of constant zeros and works in float where that is the same number.
#define SP_MEM 0x80500000u
#define SP_STACK (SP_MEM + 0x8000u)
#define SP_R2 (SP_MEM + 0x11000u)  // the constants at SP_MEM + 0x9028 / 0x9034: clear of the stack
#define SP_Z (-0x7FCC)
#define SP_O (-0x7FD8)
#define SP_UM (-0x7F70)  // the unpacker's 2^52 double and its two scales
#define SP_UA (-0x7EF4)
#define SP_UB (-0x7EF0)
static double sp_s(double d) { return (double)(float)d; }
static double sp_ld(uint32_t a) { return (double)bitsf(r32(a)); }
static double sp_K0, sp_K1;
static double sp_recip(double den) {
  const double e = sp_s(1.0 / den), two = sp_s(e + e), sq = sp_s(e * e);
  return sp_s(-(den * sq - two));
}
static double sp_basis(uint32_t knots, uint32_t span, uint32_t i, int p, double t) {
  if (p == 0) return i == span ? sp_K1 : sp_K0;
  double acc = sp_K0;
  const double left = sp_basis(knots, span, i, p - 1, t);
  if (!(sp_K0 == left)) {
    const double d = sp_s(t - sp_ld(knots + 4 * i));
    if (!(sp_K0 == d)) {
      const double num = sp_s(d * left), den = sp_s(sp_ld(knots + 4 * (i + (uint32_t)p)) - sp_ld(knots + 4 * i));
      acc = sp_s(num * sp_recip(den) + acc);
    }
  }
  const double right = sp_basis(knots, span, i + 1, p - 1, t);
  if (!(sp_K0 == right)) {
    const double d = sp_s(sp_ld(knots + 4 * (i + (uint32_t)p + 1)) - t);
    if (!(sp_K0 == d)) {
      const double num = sp_s(d * right), den = sp_s(sp_ld(knots + 4 * (i + (uint32_t)p + 1)) - sp_ld(knots + 4 * (i + 1)));
      acc = sp_s(num * sp_recip(den) + acc);
    }
  }
  return acc;
}
// the game's code on c: frame, out and registers as bspline2_eval's comment lists them. Returns whether every stored
// float is finite (else the body hands back, and this reference's NaN bits are nobody's business).
static int sp_game(Cpu* c) {
  const uint32_t curve = c->r[3], span = c->r[4], out = c->r[6], sp = c->r[1], fr = sp - 0x80;
  const double t = c->f[1];
  sp_K0 = sp_ld(c->r[2] + (uint32_t)SP_Z); sp_K1 = sp_ld(c->r[2] + (uint32_t)SP_O);
  w32(fr, sp); w32(sp + 4, c->lr);
  { uint64_t v = f64_as_u64(c->f[31]); w32(fr + 0x70, (uint32_t)(v >> 32)); w32(fr + 0x74, (uint32_t)v); }
  w32(fr + 0x78, double_to_single_flushed(c->f[31])); w32(fr + 0x7C, double_to_single_flushed(c->p[31]));
  for (int i = 0; i < 7; i++) w32(fr + 0x54 + 4 * (uint32_t)i, c->r[25 + i]);
  const uint32_t knots = r32(curve + 8), rows = r32(curve + 4);
  double w[4];
  if (c->r[5]) {  // a filled weights word: the unpacker (its frame below the function's)
    const uint32_t word = r32(c->r[5]), ia = word >> 22, ib = (word >> 11) & 0x7FF, ic = word & 0x7FF, lo = fr - 0x20;
    const double ka = sp_ld(c->r[2] + (uint32_t)SP_UA), kb = sp_ld(c->r[2] + (uint32_t)SP_UB);
    w32(lo, fr);
    w32(lo + 0x08, 0x43300000u); w32(lo + 0x0C, ia); w32(lo + 0x10, 0x43300000u); w32(lo + 0x14, ib); w32(lo + 0x18, 0x43300000u); w32(lo + 0x1C, ic);
    w[0] = sp_s(ka * (double)ia); w[1] = sp_s(kb * (double)ib); w[2] = sp_s(kb * (double)ic);
    w[3] = sp_s(sp_K1 - sp_s(w[2] + sp_s(w[0] + w[1])));
    if (w[3] < sp_K0) w[3] = sp_K0;
  } else
    for (int j = 0; j < 4; j++) w[j] = sp_basis(knots, span, span - 3 + (uint32_t)j, 3, t);
  for (int j = 0; j < 4; j++) w32(fr + 0x14 - 4 * (uint32_t)j, fbits((float)w[j]));
  double x[4], y[4];
  for (int j = 3; j >= 0; j--) {  // row span first
    x[j] = sp_s(sp_ld(rows + 20 * (span - 3 + (uint32_t)j)) * w[j]); y[j] = sp_s(sp_ld(rows + 20 * (span - 3 + (uint32_t)j) + 4) * w[j]);
    w32(fr + 0x18 + 8 * (uint32_t)(3 - j), fbits((float)x[j])); w32(fr + 0x1C + 8 * (uint32_t)(3 - j), fbits((float)y[j]));
  }
  double sx = x[0], sy = y[0];
  for (int j = 1; j < 4; j++) {
    sx = sp_s(sx + x[j]); sy = sp_s(sy + y[j]);
    w32(fr + 0x30 + 8 * (uint32_t)j, fbits((float)sx)); w32(fr + 0x34 + 8 * (uint32_t)j, fbits((float)sy));
  }
  w32(out, fbits((float)sx)); w32(out + 4, fbits((float)sy));
  c->r[3] = out; c->r[4] = fr + 0x48;
  c->f[1] = c->p[1] = c->f[2] = c->p[2] = sx;
  c->p[31] = single_to_double(double_to_single_flushed(c->p[31]));
  c->r[0] = c->lr; c->r[5] = fr + 0x18; c->r[11] = fr + 0x70;
  int fin = 1;
  for (int j = 0; j < 4; j++) fin &= isfinite(w[j]) && isfinite(x[j]) && isfinite(y[j]);
  return fin && isfinite(sx) && isfinite(sy);
}
static uint32_t sp_knots, sp_rows, sp_out, sp_curve;
static void sp_consts(uint32_t r2) {  // the unpacker's: 2^52 as a double, 1/1023, 1/2047
  w32(r2 + (uint32_t)SP_UM, 0x43300000u); w32(r2 + (uint32_t)SP_UM + 4, 0);
  w32(r2 + (uint32_t)SP_UA, fbits(1.0f / 1023)); w32(r2 + (uint32_t)SP_UB, fbits(1.0f / 2047));
}
static void sp_word(Cpu* c, uint32_t word) { c->r[5] = SP_MEM + 0x2000; w32(c->r[5], word); }  // a filled weights word
// a curve of n rows: the knots rising (kind 0 by ones, 1 by odd steps, 2 with equal neighbours, 3 wild floats among them)
static void sp_make(Cpu* c, int kind, int wild) {
  memset(ppc_ptr(SP_MEM), 0, 0x12000);
  memset(c, 0x5A, sizeof *c); c->spr[912] = 0; c->preempt = 0;
  const uint32_t n = 4 + nw_rnd() % 13, span = 3 + nw_rnd() % (n - 3);
  sp_curve = SP_MEM + 0x100; sp_knots = SP_MEM + 0x200; sp_rows = SP_MEM + 0x400; sp_out = SP_MEM + 0x1000;
  w32(sp_curve + 4, sp_rows); w32(sp_curve + 8, sp_knots);
  float k = (float)((int)(nw_rnd() % 2001) - 1000) / 16.0f;
  for (uint32_t i = 0; i < n + 4; i++) {
    w32(sp_knots + 4 * i, kind == 3 && nw_rnd() % 4 == 0 ? nw_word(1) : fbits(k));
    k += kind == 0 ? 1.0f : kind == 1 ? (float)(nw_rnd() % 1000 + 1) / 997.0f : nw_rnd() % 3 ? (float)(nw_rnd() % 1000 + 1) / 64.0f : 0.0f;
  }
  for (uint32_t i = 0; i < 5 * n; i++) w32(sp_rows + 4 * i, wild ? nw_word(1) : fbits((float)((int)(nw_rnd() % 20001) - 10000) / 8.0f));
  const float k0 = bitsf(r32(sp_knots + 4 * span)), k1 = bitsf(r32(sp_knots + 4 * span + 4));
  float t = k0 + (k1 - k0) * (float)(nw_rnd() % 4097) / 4096.0f;
  if (wild) switch (nw_rnd() % 8) { case 0: t = k0; break; case 1: t = k1; break; case 2: t = bitsf(nw_word(1)); break; case 3: t = t * 3.0f - 7.0f; break; }
  w32(SP_R2 + (uint32_t)SP_Z, 0); w32(SP_R2 + (uint32_t)SP_O, fbits(1.0f));
  sp_consts(SP_R2);
  for (int i = 0; i < 32; i++) { c->r[i] = nw_rnd(); c->f[i] = single_to_double(nw_word(1)); c->p[i] = single_to_double(nw_word(1)); }
  c->lr = nw_rnd(); c->so = nw_rnd() & 1;
  c->r[1] = SP_STACK; c->r[2] = SP_R2; c->r[3] = sp_curve; c->r[4] = span; c->r[5] = 0; c->r[6] = sp_out;
  c->f[1] = single_to_double(fbits(t));
}
#define SP_ARGS8 SP_Z, SP_O, SP_Z, SP_O, SP_Z, SP_O, SP_Z, SP_O
static const int32_t sp_u[5] = {SP_UM, SP_UA, SP_UB, SP_O, SP_Z};
#define SP_ARGS SP_ARGS8, sp_u
static uint8_t sp_before[0x12000], sp_want[0x12000];
// the body against the reference on c's setup; returns 1 when the body took the call
static int sp_same(Cpu* c, const char* what, int round) {
  Cpu g = *c, h = *c;
  memcpy(sp_before, ppc_ptr(SP_MEM), sizeof sp_before);
  const int fin = sp_game(&g);
  memcpy(sp_want, ppc_ptr(SP_MEM), sizeof sp_want);
  memcpy(ppc_ptr(SP_MEM), sp_before, sizeof sp_before);
  const unsigned long hits = bs_hits;
  const int took = nl_bspline2_eval(&h, SP_ARGS);
  // (flush-to-zero: a t below the smallest normal float is no float to the body, as it is none to a float operation)
  const int tiny_t = (fpcr_get() >> 24 & 1) && c->f[1] != 0 && fabs(c->f[1]) < 0x1p-126;
  const int nearest = (fpcr_get() >> 22 & 3) == 0;  // the directed rounding modes are handed back
  // (a NaN t the conversion changes is no float either: only a call with a weights word gets here with one)
  const int t_float = f64_as_u64((double)(float)c->f[1]) == f64_as_u64(c->f[1]);
  CHECK(took == (fin && !tiny_t && nearest && t_float), "%s (round %d): the body takes the call exactly when every stored float is finite (took %d, finite %d)", what, round, took, fin);
  CHECK(bs_hits == hits + (unsigned long)took, "%s (round %d): the body's count", what, round);
  if (!took) {
    CHECK(!memcmp(ppc_ptr(SP_MEM), sp_before, sizeof sp_before) && !memcmp(&h, c, sizeof h), "%s (round %d): a call handed back has changed nothing", what, round);
    return 0;
  }
  if (!fin) return took;
  CHECK(!memcmp(ppc_ptr(SP_MEM), sp_want, sizeof sp_want), "%s (round %d): memory (frame, out) as the game's code leaves it", what, round);
  CHECK(!memcmp(&g, &h, sizeof g), "%s (round %d): the registers", what, round);
  return 1;
}
static int sp_refused(Cpu* c) {
  Cpu h = *c;
  memcpy(sp_before, ppc_ptr(SP_MEM), sizeof sp_before);
  const unsigned long hits = bs_hits;
  const int took = nl_bspline2_eval(&h, SP_ARGS);
  return !took && bs_hits == hits && !memcmp(ppc_ptr(SP_MEM), sp_before, sizeof sp_before) && !memcmp(&h, c, sizeof h);
}
static void sp_game_fn(Cpu* __restrict c) { sp_game(c); }
// the game's code on a weights word not yet filled: the basis functions' weights, then the word filled
static void sp_game_fills(Cpu* __restrict c) {
  const uint32_t wp = c->r[5];
  if (wp && r32(wp) == 0xFFFFFFFFu) { c->r[5] = 0; sp_game(c); w32(wp, (341u << 22) | (682u << 11) | 682u); return; }
  sp_game(c);
}
static int sp_break;
static void sp_game_broken(Cpu* __restrict c) {  // the game's code, one bit of out / the frame / f1 off
  const uint32_t out = c->r[6], fr = c->r[1] - 0x80;
  sp_game(c);
  if (sp_break == 4) w32(fr - 0x0C, r32(fr - 0x0C) ^ 1);  // the unpacker's frame
  if (sp_break == 5) { swhd_polls++; w32(out, r32(out) ^ 0x100); w32(fr - 0x18, 7); }  // a poll answered inside: a handler's frame, another result
  if (sp_break == 0) w32(out + 4, r32(out + 4) ^ 1);
  if (sp_break == 1) w32(fr + 0x0C, r32(fr + 0x0C) ^ 0x80000000u);
  if (sp_break == 2) c->p[2] = -c->p[2];
  if (sp_break == 3) c->r[31] ^= 4;
}
static const int32_t sp_k[13] = {SP_ARGS8, SP_UM, SP_UA, SP_UB, SP_O, SP_Z};
static void test_spline(void) {
#if NL_BSPLINE
  Cpu c;
  int took = 0, rounds = 6000;
  const uint64_t fpcr0 = fpcr_get();
  for (int i = 0; i < rounds; i++) {
    // flush-to-zero on and off: the reference's doubles and the body's floats round alike; now and then a directed
    // rounding mode (handed back)
    sp_make(&c, i % 4, (i >> 2) & 1);
    if (i & 8) {  // half of them with a filled weights word: any bits, or a proper one (the three sum to about 1 or less)
      uint32_t word = i & 64 ? ((nw_rnd() % 400) << 22) | ((nw_rnd() % 800) << 11) | (nw_rnd() % 800) : nw_rnd();
      sp_word(&c, word == 0xFFFFFFFFu ? 0 : word);
      if (i % 96 == 8) w32(SP_R2 + (uint32_t)(i & 128 ? SP_UA : SP_UB), nw_word(1));  // any float for a scale
    }
    fpcr_set((fpcr0 & ~(7ull << 22)) | ((uint64_t)(i % 16 == 9 ? 1 + (i >> 4) % 3 : 0) << 22) | ((uint64_t)((i >> 5) & 1) << 24));
    took += sp_same(&c, "random curve", i);
    fpcr_set(fpcr0);
    if (failures) { printf("  (round %d)\n", i); break; }
  }
  CHECK(took > rounds / 2 && took < rounds, "the body took most random curves, not all (non-finite ones go back): %d of %d", took, rounds);
  // the plain uniform cubic at a span's start: the weights 1/6, 4/6, 1/6, 0 (the last one's term skipped: exactly +0)
  sp_make(&c, 0, 0);
  c.f[1] = single_to_double(r32(sp_knots + 4 * c.r[4]));
  const uint32_t fr = SP_STACK - 0x80;
  CHECK(sp_same(&c, "span start", 0) == 1, "the span's start is taken");
  CHECK(r32(fr + 0x08) == 0, "w3 at the span's start is +0: %08X", r32(fr + 0x08));
  CHECK(fabsf(bitsf(r32(fr + 0x14)) - 1.0f / 6) < 1e-6f && fabsf(bitsf(r32(fr + 0x10)) - 4.0f / 6) < 1e-6f && fabsf(bitsf(r32(fr + 0x0C)) - 1.0f / 6) < 1e-6f,
        "uniform weights at the span's start: %g %g %g", bitsf(r32(fr + 0x14)), bitsf(r32(fr + 0x10)), bitsf(r32(fr + 0x0C)));
  // out over the inputs: taken (every load is before out's store)
  for (int k = 0; k < 40; k++) {
    sp_make(&c, k % 3, 0);
    c.r[6] = k % 4 == 0 ? sp_curve + 4 : k % 4 == 1 ? sp_knots + 4 * (c.r[4] - 2) + 4 * (uint32_t)(k % 5) : k % 4 == 2 ? sp_rows + 20 * (c.r[4] - 3) + 4 * (uint32_t)(k % 16) : SP_R2 + (uint32_t)SP_Z;
    CHECK(sp_same(&c, "out over an input", k) == 1, "out over an input is taken (%d)", k);
  }
  // the guards: each hands the call back with nothing changed
  sp_make(&c, 0, 0); sp_word(&c, 0xFFFFFFFFu);
  CHECK(sp_refused(&c), "a weights word not yet filled hands back (the game's code computes and packs)");
  // a filled one: thirds (341/1023, 682/2047 twice), the fourth what is left of 1.0; a sum over 1.0: the fourth 0.0
  sp_make(&c, 0, 0); sp_word(&c, (341u << 22) | (682u << 11) | 682u);
  CHECK(sp_same(&c, "a weights word", 0) == 1, "a filled weights word is taken");
  CHECK(fabsf(bitsf(r32(fr + 0x14)) - 1.0f / 3) < 1e-6f && fabsf(bitsf(r32(fr + 0x10)) - 682.0f / 2047) < 1e-6f && fabsf(bitsf(r32(fr + 0x0C)) - 682.0f / 2047) < 1e-6f &&
        fabsf(bitsf(r32(fr + 0x08)) - (1.0f - 1.0f / 3 - 2 * 682.0f / 2047)) < 1e-6f && bitsf(r32(fr + 0x08)) > 0,
        "the word's weights: %g %g %g %g", bitsf(r32(fr + 0x14)), bitsf(r32(fr + 0x10)), bitsf(r32(fr + 0x0C)), bitsf(r32(fr + 0x08)));
  CHECK(r32(fr - 0x20) == fr && r32(fr - 0x18) == 0x43300000u && r32(fr - 0x14) == 341 && r32(fr - 0x0C) == 682 && r32(fr - 0x04) == 682, "the unpacker's frame");
  sp_make(&c, 0, 0); sp_word(&c, 0xFFFFFFFEu);
  CHECK(sp_same(&c, "a weights word over 1.0", 0) == 1 && r32(fr + 0x08) == 0 && r32(fr + 0x14) == fbits(1.0f), "three weights over 1.0: the fourth is +0");
  sp_make(&c, 0, 0); sp_word(&c, 0);
  CHECK(sp_same(&c, "a weights word 0", 0) == 1 && r32(fr + 0x08) == fbits(1.0f), "the word 0: the fourth weight 1.0");
  sp_make(&c, 0, 0); sp_word(&c, 0x12345678u); w32(SP_R2 + (uint32_t)SP_UM, 0x43300001u);
  CHECK(sp_refused(&c), "an int-to-double constant that is not 2^52 hands back (high word)");
  sp_make(&c, 0, 0); sp_word(&c, 0x12345678u); w32(SP_R2 + (uint32_t)SP_UM + 4, 1);
  CHECK(sp_refused(&c), "an int-to-double constant that is not 2^52 hands back (low word)");
  sp_make(&c, 0, 0); w32(SP_R2 + (uint32_t)SP_UM, 0);
  CHECK(sp_same(&c, "no word", 0) == 1, "without a word the unpacker's constants are not looked at");
  sp_make(&c, 0, 0); c.r[5] = 0xCC000000u; w32(0x8C000000u, 0x12345678u);
  CHECK(sp_refused(&c), "a hardware weights word hands back");
  sp_make(&c, 0, 0); c.r[5] = 0x87FFFFFEu;
  CHECK(sp_refused(&c), "a weights word across a memory's end hands back");
  for (int which = 0; which < 2; which++) {  // the unpacker's 1.0 / 0.0 are not the basis functions'
    int32_t u[5] = {SP_UM, SP_UA, SP_UB, SP_O, SP_Z};
    Cpu d; sp_make(&d, 0, 0); sp_word(&d, 0x12345678u);
    u[3 + which] += 0x100; w32(SP_R2 + (uint32_t)u[3 + which], which ? 0 : fbits(1.0f));
    CHECK(nl_bspline2_eval(&d, SP_ARGS8, u) == 0, "an unpacker with its own %s hands back", which ? "0.0" : "1.0");
    d.r[5] = 0;
    CHECK(nl_bspline2_eval(&d, SP_ARGS8, u) == 1, "(without a word it is not asked)");
  }
  sp_make(&c, 0, 0); c.spr[912] = 0x00040004u;
  CHECK(sp_refused(&c), "a quantised GQR0 hands back");
  sp_make(&c, 0, 0); c.f[1] = c.f[1] * 1.0000001 + 1e-9;
  CHECK(sp_refused(&c), "a t that is no float hands back");
  sp_make(&c, 0, 0); c.f[1] = u64_as_f64(0x7FF8000000000001ull);
  CHECK(sp_refused(&c), "a NaN t hands back");
  for (uint32_t span = 0; span < 3; span++) { sp_make(&c, 0, 0); c.r[4] = span; CHECK(sp_refused(&c), "span %u (under 3) hands back", span); }
  sp_make(&c, 0, 0); c.r[4] = 0x01000003u;
  CHECK(sp_refused(&c), "a span whose rows lie 2^24 rows on hands back");
  sp_make(&c, 0, 0); w32(sp_curve + 8, sp_knots - 4 * 0x01000000u); c.r[4] = 0x01000002u; w32(sp_curve + 4, sp_rows - 20 * 0x00FFFFFFu);
  CHECK(sp_same(&c, "the largest span", 0) == 1, "the largest span the guard lets through is computed");
  // hardware addresses: the window's bytes behind them (written here through 0x8C..., 0x8D...) are a proper curve,
  // so only the guard refuses
  sp_make(&c, 0, 0); c.r[3] = 0xCC000000u; w32(0x8C000004u, sp_rows); w32(0x8C000008u, sp_knots);
  CHECK(sp_refused(&c), "a hardware curve hands back");
  sp_make(&c, 0, 0); c.r[6] = 0xCC008000u;
  CHECK(sp_refused(&c), "a hardware out hands back");
  sp_make(&c, 0, 0); c.r[6] = 0x87FFFFFCu;
  CHECK(sp_refused(&c), "an out across a memory's end hands back");
  sp_make(&c, 0, 0); c.r[1] = 0xCC008080u;
  CHECK(sp_refused(&c), "a hardware stack hands back");
  sp_make(&c, 0, 0);
  for (uint32_t i = 0; i < 24; i += 4) w32(0x8C000000u + 4 * (c.r[4] - 2) + i, r32(sp_knots + 4 * (c.r[4] - 2) + i));
  w32(sp_curve + 8, 0xCC000000u);
  CHECK(sp_refused(&c), "hardware knots hand back");
  sp_make(&c, 0, 0);
  for (uint32_t i = 0; i < 68; i += 4) w32(0x8D000000u + 20 * (c.r[4] - 3) + i, r32(sp_rows + 20 * (c.r[4] - 3) + i));
  w32(sp_curve + 4, 0xCD000000u);
  CHECK(sp_refused(&c), "hardware rows hand back");
  sp_make(&c, 0, 0); c.r[2] = 0xCC010000u; w32(0x8C010000u + (uint32_t)SP_Z, 0); w32(0x8C010000u + (uint32_t)SP_O, fbits(1.0f));
  CHECK(sp_refused(&c), "hardware constants hand back");
  sp_make(&c, 0, 0); w32(SP_R2 + (uint32_t)SP_Z, 0x80000000u);
  CHECK(sp_refused(&c), "a zero constant that is -0.0 hands back");
  sp_make(&c, 0, 0); w32(SP_R2 + (uint32_t)SP_O, fbits(2.0f));
  CHECK(sp_refused(&c), "a one constant that is 2.0 hands back");
  Cpu k0;
  for (int which = 2; which < 8; which++) {  // one basis function's 0.0 or 1.0 from elsewhere (a proper constant there too)
    int32_t k[8] = {SP_Z, SP_O, SP_Z, SP_O, SP_Z, SP_O, SP_Z, SP_O};
    k[which] += 0x100;
    sp_make(&k0, 0, 0);
    w32(SP_R2 + (uint32_t)k[which], which & 1 ? fbits(1.0f) : 0);
    CHECK(nl_bspline2_eval(&k0, k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], sp_u) == 0, "basis functions with different constants hand back (%d)", which);
  }
  for (int mode = 1; mode < 4; mode++) {
    sp_make(&c, 0, 0);
    fpcr_set(fpcr0 | ((uint64_t)mode << 22));
    const int back = sp_refused(&c);
    fpcr_set(fpcr0);
    CHECK(back, "rounding mode %d hands back", mode);
  }
  sp_make(&k0, 0, 0);
  CHECK(nl_bspline2_eval(&k0, SP_Z, SP_Z, SP_Z, SP_Z, SP_Z, SP_Z, SP_Z, SP_Z, sp_u) == 0, "one constant for both hands back");
  // anything the body reads inside the frame (its 0x80 bytes and the return address above), and out there
#define SP_OV(start, len) ((uint32_t)(start) < fr + 0x88 && (uint32_t)(start) + (len) > fr)  /* [start, start + len) meets the frame */
#define SP_EDGE(over, what) CHECK((over) ? sp_refused(&c) : sp_same(&c, what, (int)(at - fr)) == 1, "%s at frame + %d (%s)", what, (int)(at - fr), (over) ? "inside: handed back" : "apart: taken")
  for (uint32_t at = fr - 0x50; at <= fr + 0x90; at += 4) {
    sp_make(&c, 0, 0); c.r[3] = at - 4;                       // the header's two pointers at `at`
    w32(c.r[3] + 4, sp_rows); w32(c.r[3] + 8, sp_knots);
    SP_EDGE(SP_OV(at, 8), "the header's pointers");
    sp_make(&c, 0, 0); c.r[6] = at;
    SP_EDGE(SP_OV(at, 8), "out");
    sp_make(&c, 0, 0);                                        // the six knots read at `at`
    for (uint32_t i = 0; i < 24; i += 4) w32(at + i, r32(sp_knots + 4 * (c.r[4] - 2) + i));
    w32(sp_curve + 8, at - 4 * (c.r[4] - 2));
    SP_EDGE(SP_OV(at, 24), "the knots read");
    sp_make(&c, 0, 0);                                        // the four rows read (68 bytes) at `at`
    for (uint32_t i = 0; i < 68; i += 4) w32(at + i, r32(sp_rows + 20 * (c.r[4] - 3) + i));
    w32(sp_curve + 4, at - 20 * (c.r[4] - 3));
    SP_EDGE(SP_OV(at, 68), "the rows read");
    for (int which = 0; which < 2; which++) {                 // a constant at `at` (the other one 12 bytes off)
      sp_make(&c, 0, 0); c.r[2] = at - (uint32_t)(which ? SP_O : SP_Z);
      w32(c.r[2] + (uint32_t)SP_Z, 0); w32(c.r[2] + (uint32_t)SP_O, fbits(1.0f));
      SP_EDGE(SP_OV(c.r[2] + (uint32_t)SP_Z, 4) || SP_OV(c.r[2] + (uint32_t)SP_O, 4), which ? "the constant 1.0" : "the constant 0.0");
    }
  }
  // with a filled weights word: the unpacker's frame (0x20 bytes below) counts too, and the word and the unpacker's
  // constants are read as well
#define SP_OV2(start, len) ((uint32_t)(start) < fr + 0x88 && (uint32_t)(start) + (len) > fr - 0x20)
  for (uint32_t at = fr - 0x70; at <= fr + 0x90; at += 4) {
    sp_make(&c, 0, 0); c.r[5] = at; w32(at, 0x12345678u);
    SP_EDGE(SP_OV2(at, 4), "the weights word");
    sp_make(&c, 0, 0); sp_word(&c, 0x12345678u); c.r[3] = at - 4;
    w32(c.r[3] + 4, sp_rows); w32(c.r[3] + 8, sp_knots);
    SP_EDGE(SP_OV2(at, 8), "the header's pointers (a word)");
    sp_make(&c, 0, 0); sp_word(&c, 0x12345678u); c.r[6] = at;
    SP_EDGE(SP_OV2(at, 8), "out (a word)");
    sp_make(&c, 0, 0); sp_word(&c, 0x12345678u);
    for (uint32_t i = 0; i < 68; i += 4) w32(at + i, r32(sp_rows + 20 * (c.r[4] - 3) + i));
    w32(sp_curve + 4, at - 20 * (c.r[4] - 3));
    SP_EDGE(SP_OV2(at, 68), "the rows read (a word)");
    for (int which = 0; which < 5; which++) {                 // one of the five constants at `at`
      static const int32_t disp[5] = {SP_UM, SP_UA, SP_UB, SP_O, SP_Z};
      sp_make(&c, 0, 0); sp_word(&c, 0x12345678u); c.r[2] = at - (uint32_t)disp[which];
      w32(c.r[2] + (uint32_t)SP_Z, 0); w32(c.r[2] + (uint32_t)SP_O, fbits(1.0f)); sp_consts(c.r[2]);
      SP_EDGE(SP_OV2(c.r[2] + (uint32_t)SP_UM, 8) || SP_OV2(c.r[2] + (uint32_t)SP_UA, 4) || SP_OV2(c.r[2] + (uint32_t)SP_UB, 4) ||
              SP_OV2(c.r[2] + (uint32_t)SP_O, 4) || SP_OV2(c.r[2] + (uint32_t)SP_Z, 4), "a constant (a word)");
    }
  }
  // the basis functions' 0.0 / 1.0 alone at the unpacker's frame's edges (with a word; without one that frame is nobody's)
  for (int which = 0; which < 2; which++)
    for (int e = 0; e < 4; e++) {
      const uint32_t at = e == 0 ? fr - 0x24 : e == 1 ? fr - 0x20 : e == 2 ? fr - 4 : fr - 0x10;
      const int32_t z = which ? SP_Z : (int32_t)(at - SP_R2), o = which ? (int32_t)(at - SP_R2) : SP_O;
      const int32_t u[5] = {SP_UM, SP_UA, SP_UB, o, z};
      Cpu d; sp_make(&d, 0, 0); sp_word(&d, 0x12345678u);
      w32(at, which ? fbits(1.0f) : 0);
      Cpu d2 = d; d2.r[5] = 0;
      CHECK(nl_bspline2_eval(&d, z, o, z, o, z, o, z, o, u) == (e == 0), "the constant %s alone at the unpacker's frame (%d): %s", which ? "1.0" : "0.0", e, e == 0 ? "below, taken" : "inside, handed back");
      if (e) CHECK(nl_bspline2_eval(&d2, z, o, z, o, z, o, z, o, u) == 1, "(without a word: taken)");
    }
  // each of the unpacker's three constants alone at the frames' edges (its own displacement: the others stay)
  for (int which = 0; which < 3; which++) {
    const uint32_t len = which == 0 ? 8 : 4;
    const uint32_t at[4] = {fr - 0x20 - len, fr - 0x20 - len + 4, fr + 0x84, fr + 0x88};  // below, its last word inside, its first inside, above
    for (int e = 0; e < 4; e++) {
      int32_t u[5] = {SP_UM, SP_UA, SP_UB, SP_O, SP_Z};
      u[which] = (int32_t)(at[e] - SP_R2);
      Cpu d; sp_make(&d, 0, 0); sp_word(&d, 0x12345678u);
      if (which == 0) { w32(at[e], 0x43300000u); w32(at[e] + 4, 0); } else w32(at[e], fbits(which == 1 ? 1.0f / 1023 : 1.0f / 2047));
      CHECK(nl_bspline2_eval(&d, SP_ARGS8, u) == (e == 0 || e == 3), "the unpacker's constant %d alone at the frames' edge %d: %s", which, e, e == 0 || e == 3 ? "apart, taken" : "inside, handed back");
    }
  }
  // non-finite results: handed back before any store (inf rows, knots all equal: 1 / 0)
  sp_make(&c, 0, 0); w32(sp_rows + 20 * c.r[4], 0x7F800000u);
  CHECK(sp_refused(&c), "an infinite control point hands back");
  sp_make(&c, 0, 0); w32(sp_rows + 20 * (c.r[4] - 3) + 4, 0x7FC00001u);
  CHECK(sp_refused(&c), "a NaN control point hands back");
  sp_make(&c, 0, 0); w32(sp_rows + 20 * c.r[4] + 8, 0x7FC00001u); w32(sp_rows + 20 * c.r[4] + 12, 0x7F800000u);
  CHECK(sp_same(&c, "the rows' other floats", 0) == 1, "a row's third to fifth floats are not read");
  sp_make(&c, 0, 0); w32(sp_knots + 4 * (c.r[4] - 3), 0x7FC00000u); w32(sp_knots + 4 * (c.r[4] + 4), 0x7F800000u);
  CHECK(sp_same(&c, "the knots beside the six", 0) == 1, "the knots beside span - 2 .. span + 3 are not used");

  // WII_NATIVE_BSPLINE_CHECK=1: both ways on a call, the game's code's result kept, differences counted
  unsigned long long n0[8], n1[8];
  wii_nl_bs_counts(n0);
  for (int i = 0; i < 400; i++) {
    sp_make(&c, i % 3, i % 7 == 0);
    if (i & 2) sp_word(&c, nw_rnd() & 0xFFFFFFFEu);
    Cpu g = c, h = c;
    memcpy(sp_before, ppc_ptr(SP_MEM), sizeof sp_before);
    sp_game(&g);
    memcpy(sp_want, ppc_ptr(SP_MEM), sizeof sp_want);
    memcpy(ppc_ptr(SP_MEM), sp_before, sizeof sp_before);
    nl_bspline2_checked(&h, sp_k, sp_game_fn);
    CHECK(!memcmp(ppc_ptr(SP_MEM), sp_want, sizeof sp_want) && !memcmp(&g, &h, sizeof g), "the check leaves the game's code's result (call %d)", i);
  }
  wii_nl_bs_counts(n1);
  CHECK(n1[0] - n0[0] + n1[3] - n0[3] == 400 && n1[0] - n0[0] > 300 && n1[1] == n0[1] && n1[2] == n0[2] && n1[4] == n0[4],
        "the check: 400 calls alike or handed back (%llu alike, %llu back, %llu + %llu differ)", n1[0] - n0[0], n1[3] - n0[3], n1[1] - n0[1], n1[2] - n0[2]);
  CHECK(n1[5] - n0[5] <= n1[0] - n0[0], "timed calls are compared calls");
  for (sp_break = 0; sp_break < 5; sp_break++)
    for (int turn = 0; turn < 2; turn++) {  // either way first
      wii_nl_bs_counts(n0);
      sp_make(&c, 0, 0);
      if (sp_break == 4) sp_word(&c, 0x12345678u);
      nl_bspline2_checked(&c, sp_k, sp_game_broken);
      wii_nl_bs_counts(n1);
      const int want = sp_break < 2 || sp_break == 4 ? 2 : 1;
      CHECK(n1[want] == n0[want] + 1 && n1[0] == n0[0], "a game's code that differs (%d) is counted as %s", sp_break, want == 2 ? "memory" : "registers");
    }
  for (int turn = 0; turn < 2; turn++) {  // either way first: a word not yet filled is the game's code's alone
    wii_nl_bs_counts(n0);
    sp_make(&c, 0, 0); sp_word(&c, 0xFFFFFFFFu);
    nl_bspline2_checked(&c, sp_k, sp_game_fills);
    wii_nl_bs_counts(n1);
    CHECK(n1[3] == n0[3] + 1 && n1[0] == n0[0] && n1[1] == n0[1] && n1[2] == n0[2] && r32(SP_MEM + 0x2000) != 0xFFFFFFFFu,
          "a weights word not yet filled: the game's code only, counted as handed back (%d)", turn);
  }
  sp_break = 5;
  for (int turn = 0; turn < 4; turn++) {  // either way first, with and without a weights word
    wii_nl_bs_counts(n0);
    sp_make(&c, 0, 0);
    if (turn & 2) sp_word(&c, 0x12345678u);
    Cpu g = c;
    memcpy(sp_before, ppc_ptr(SP_MEM), sizeof sp_before);
    sp_game_broken(&g);
    memcpy(sp_want, ppc_ptr(SP_MEM), sizeof sp_want);
    memcpy(ppc_ptr(SP_MEM), sp_before, sizeof sp_before);
    nl_bspline2_checked(&c, sp_k, sp_game_broken);
    wii_nl_bs_counts(n1);
    CHECK(n1[4] == n0[4] + 1 && n1[0] == n0[0] && n1[1] == n0[1] && n1[2] == n0[2], "a game's run with a poll answered inside is not compared (%d)", turn);
    CHECK(!memcmp(ppc_ptr(SP_MEM), sp_want, sizeof sp_want) && !memcmp(&g, &c, sizeof g), "and its result is the one left (%d)", turn);
  }
  wii_nl_bs_counts(n0);
  sp_make(&c, 0, 0); c.preempt = 1;
  nl_bspline2_checked(&c, sp_k, sp_game_fn);
  sp_make(&c, 0, 0);
  nl_bspline2_checked(&c, sp_k, sp_game_fn);
  wii_nl_bs_counts(n1);
  { const int32_t odd[13] = {SP_Z, SP_O, SP_Z, SP_O, SP_Z, SP_O + 0x100, SP_Z, SP_O, SP_UM, SP_UA, SP_UB, SP_O, SP_Z};
    unsigned long long m0[8], m1[8];
    for (int turn = 0; turn < 2; turn++) {
      wii_nl_bs_counts(m0);
      Cpu d; sp_make(&d, 0, 0); w32(SP_R2 + (uint32_t)(SP_O + 0x100), fbits(1.0f));
      nl_bspline2_checked(&d, odd, sp_game_fn);
      wii_nl_bs_counts(m1);
      CHECK(m1[3] == m0[3] + 1 && m1[0] == m0[0], "the check with one function's own constant: handed back");
    }
  }
  CHECK(n1[4] == n0[4] + 1 && n1[0] == n0[0] + 1, "a call with an interrupt waiting is not checked (%llu), the next one is (%llu)", n1[4] - n0[4], n1[0] - n0[0]);
#else
  Cpu c; memset(&c, 0, sizeof c);
  static const int32_t u0[5] = {8, 16, 20, 4, 0};
  CHECK(nl_bspline2_eval(&c, 0, 4, 0, 4, 0, 4, 0, 4, u0) == 0, "no body on this host: the game's code");
#endif
}

// ---- batch yarn2 (kirbyyarnfull): yarn_subdiv against the game's code written out plainly (sd_game: the
// translation's way, every value in a local mirroring its register, the register file written at each call and read
// after it, the frame stored and read back), with made-up evaluators that save callee-saved registers on their own
// frames (so a wrong r27-r31 / f28-f31 shows in memory), write the mid point and log what they were called with.
#define SD_MEM 0x80600000u
#define SD_SIZE 0x30000u
#define SD_STACK (SD_MEM + 0x20000u)
#define SD_R2 (SD_MEM + 0x28000u)
#define SD_Z (-0x7FCC)
#define SD_H (-0x7FA4)
#define SD_SELF 0x80016898u
#define SD_STAGE (SD_MEM + 0x24000u)
#define SD_TABLE (SD_MEM + 0x24100u)
#define SD_OBJ (SD_MEM + 0x100u)
#define SD_PTS (SD_MEM + 0x1000u)
#define SD_AB (SD_MEM + 0x6000u)
#define SD_WTS (SD_MEM + 0x8000u)
static unsigned long sd_again;  /* calls of the function from the body (the row's wrapper here) */
typedef struct { uint32_t lr, r0, r1, r3, r4, r5, r6, r7, r11, r27[5]; double f0, p0, f1, p1, f2, p2, f3, f4, f5, f6, f28[4][2]; char which; } SdLog;
static SdLog sd_log[2][4096];
static int sd_n[2], sd_side;
static void sd_note(Cpu* c, char which) {
  if (sd_n[sd_side] >= 4096) return;
  SdLog* l = &sd_log[sd_side][sd_n[sd_side]++];
  memset(l, 0, sizeof *l);
  l->lr = c->lr; l->r1 = c->r[1]; l->r3 = c->r[3]; l->r4 = c->r[4]; l->r5 = c->r[5]; l->r6 = c->r[6]; l->which = which;
  l->r0 = c->r[0]; l->r7 = c->r[7]; l->r11 = c->r[11];  // dead in a compiler's callee, but the processor's values
  l->f0 = c->f[0]; l->p0 = c->p[0]; l->p1 = c->p[1]; l->p2 = c->p[2]; l->f3 = c->f[3]; l->f4 = c->f[4]; l->f5 = c->f[5]; l->f6 = c->f[6];
  for (int i = 0; i < 5; i++) l->r27[i] = c->r[27 + i];
  l->f1 = c->f[1]; l->f2 = c->f[2];
  for (int i = 0; i < 4; i++) { l->f28[i][0] = c->f[28 + i]; l->f28[i][1] = c->p[28 + i]; }
}
// an evaluator: a frame of 0x30 below r1 (back chain, the return address in the caller's frame, r30 / r31 and f31's
// pair saved), out = (mid * 3 + obj's word 0x40, the weights word or -1), r3 / r4 / f1 / f2 / r0 / r5 / f0 / f31's
// second half changed as a callee may (f31 restored from its pair: flushed)
static void sd_eval(Cpu* __restrict c, char which) {
  sd_note(c, which);
  const uint32_t sp = c->r[1] - 0x30u, out = c->r[6];
  w32(sp, c->r[1]); w32(c->r[1] + 4, c->lr);
  w32(sp + 0x10, c->r[30]); w32(sp + 0x14, c->r[31]);
  w32(sp + 0x18, double_to_single_flushed(c->f[31])); w32(sp + 0x1C, double_to_single_flushed(c->p[31]));
  const double x = (double)(float)(c->f[1] * 3.0 + (double)bitsf(r32(c->r[3] + 0x40)));
  w32(out, fbits((float)x)); w32(out + 4, c->r[5] ? r32(c->r[5]) : 0xBF800000u);
  c->r[0] = 0x1234; c->r[3] = out; c->r[4] = sp; c->r[5] = 0x5555; c->f[0] = -2.0; c->f[1] = x; c->p[1] = 7.0; c->f[2] = x;
  c->p[31] = single_to_double(r32(sp + 0x1C));
}
static void sd_ev_a(Cpu* __restrict c) { sd_eval(c, 'a'); }
static void sd_ev_s(Cpu* __restrict c) { sd_eval(c, 's'); }
static void sd_ev_b(Cpu* __restrict c) { sd_eval(c, 'b'); }
static void sd_game_fn(Cpu* __restrict c);
static NlSdK sd_k = {SD_Z, SD_H, SD_SELF, SD_STAGE, SD_TABLE, -1, 0, sd_ev_a, sd_ev_s, sd_ev_b, 0};
// the row as the build places it: its body, or the game's code when the body hands back
static void sd_row(Cpu* __restrict c) { if (!nl_yarn_subdiv(c, &sd_k)) sd_game_fn(c); }
static void sd_again_row(Cpu* __restrict c) { sd_again++; sd_row(c); }
static double sd_ld(uint32_t a) { return ppc_lfs_value(r32(a)); }
static void sd_std(uint32_t a, double d) { uint64_t v = f64_as_u64(d); w32(a, (uint32_t)(v >> 32)); w32(a + 4, (uint32_t)v); }
static double sd_ldd(uint32_t a) { return u64_as_f64((uint64_t)r32(a) << 32 | r32(a + 4)); }
static void (*sd_self)(Cpu* __restrict) = sd_game_fn;  // the recursion's callee in the game's code (the row, in a build)
// the game's code, as the translation has it: locals for the registers it uses, loaded on entry, written back at a
// call (the evaluators': r0, r3-r7, r11, r27-r31, f0-f2, f4-f6, f28-f31; the recursion's: r0, r3-r7, f1-f3,
// f28-f31), read again after one (r0, r3, r4, r6, r11, f0-f6; callee-saved ones trusted), and at the return r3, r4,
// r27-r31, f28-f31 from the frame
static void sd_game_fn(Cpu* __restrict c) {
  uint32_t r0 = c->r[0], r3 = c->r[3], r4 = c->r[4], r5 = c->r[5], r6 = c->r[6], r7 = c->r[7], r11 = c->r[11];
  uint32_t r27 = c->r[27], r28 = c->r[28], r29 = c->r[29], r30 = c->r[30], r31 = c->r[31];
  double f0 = c->f[0], f1 = c->f[1], f1b = c->p[1], f2 = c->f[2], f2b = c->p[2], f3 = c->f[3], f4 = c->f[4], f5 = c->f[5], f6 = c->f[6];
  double f28 = c->f[28], f28b = c->p[28], f29 = c->f[29], f29b = c->p[29], f30 = c->f[30], f30b = c->p[30], f31 = c->f[31], f31b = c->p[31];
  const uint32_t r2 = c->r[2];
  uint32_t sp = c->r[1] - 0x70u;
  w32(sp, c->r[1]); c->r[1] = sp;
  r0 = c->lr; w32(sp + 0x74, r0); r11 = sp + 0x30;
  sd_std(sp + 0x60, f31); w32(sp + 0x68, double_to_single_flushed(f31)); w32(sp + 0x6C, double_to_single_flushed(f31b));
  sd_std(sp + 0x50, f30); w32(sp + 0x58, double_to_single_flushed(f30)); w32(sp + 0x5C, double_to_single_flushed(f30b));
  sd_std(sp + 0x40, f29); w32(sp + 0x48, double_to_single_flushed(f29)); w32(sp + 0x4C, double_to_single_flushed(f29b));
  sd_std(sp + 0x30, f28); w32(sp + 0x38, double_to_single_flushed(f28)); w32(sp + 0x3C, double_to_single_flushed(f28b));
  w32(r11 - 0x14, r27); w32(r11 - 0x10, r28); w32(r11 - 0x0C, r29); w32(r11 - 0x08, r30); w32(r11 - 0x04, r31);
  f28 = f1; r27 = r3; f29 = f2; r28 = r4; f30 = f3; r29 = r5; r30 = r6; r31 = r7;
#define SD_WB_EVAL() do { c->r[0] = r0; c->r[3] = r3; c->r[4] = r4; c->r[5] = r5; c->r[6] = r6; c->r[7] = r7; c->r[11] = r11; \
    c->r[27] = r27; c->r[28] = r28; c->r[29] = r29; c->r[30] = r30; c->r[31] = r31; c->f[0] = f0; c->p[0] = f0; c->f[1] = f1; c->p[1] = f1b; \
    c->f[2] = f2; c->p[2] = f2b; c->f[4] = f4; c->p[4] = f4; c->f[5] = f5; c->p[5] = f5; c->f[6] = f6; c->p[6] = f6; \
    c->f[28] = f28; c->p[28] = f28b; c->f[29] = f29; c->p[29] = f29b; c->f[30] = f30; c->p[30] = f30b; c->f[31] = f31; c->p[31] = f31b; } while (0)
#define SD_RELOAD() do { r0 = c->r[0]; r3 = c->r[3]; r4 = c->r[4]; r6 = c->r[6]; r11 = c->r[11]; f0 = c->f[0]; f1 = c->f[1]; f1b = c->p[1]; \
    f2 = c->f[2]; f2b = c->p[2]; f3 = c->f[3]; f4 = c->f[4]; f5 = c->f[5]; f6 = c->f[6]; } while (0)
#define SD_WB_SELF() do { c->r[0] = r0; c->r[3] = r3; c->r[4] = r4; c->r[5] = r5; c->r[6] = r6; c->r[7] = r7; c->f[1] = f1; c->p[1] = f1b; \
    c->f[2] = f2; c->p[2] = f2b; c->f[3] = f3; c->f[28] = f28; c->p[28] = f28b; c->f[29] = f29; c->p[29] = f29b; c->f[30] = f30; c->p[30] = f30b; \
    c->f[31] = f31; c->p[31] = f31b; c->r[27] = r27; c->r[28] = r28; c->r[29] = r29; c->r[30] = r30; c->r[31] = r31; } while (0)
  if (f1 == f2) goto out;
  f4 = sd_ld(r4 + 4); f0 = sd_ld(r5 + 4); f6 = sd_ld(r4);
  f4 = to_single(f4 - f0);
  f5 = sd_ld(r5); f0 = sd_ld(r3 + 0xDC);
  f5 = to_single(f6 - f5);
  w32(sp + 0x0C, fbits((float)f4)); f4 = to_single(f4 * f4); w32(sp + 0x08, fbits((float)f5)); f4 = to_single(f5 * f5 + f4);
  if (!(f4 < f0 || f4 == f0)) {
    r4 = r32(r3 + 0xE0);
    if ((int32_t)r4 < 10) goto split;
  }
  {
    r4 = SD_STAGE; r0 = r7 << 2;
    const uint32_t wx = r32(r5); f0 = ppc_lfs_value(wx);
    r6 = r4 + r0; r0 = r32(r4 + r0); r4 = r32(r6 + 12); r0 <<= 3;
    r4 = r4 + r0; w32(r4, wx);
    const uint32_t wy = r32(r5 + 4); f0 = ppc_lfs_value(wy); w32(r4 + 4, wy);
    r4 = r32(r6); r0 = r4 + 1; w32(r6, r0);
    r4 = rd8s(r3 + 0x10); r0 = r32(r3 + 0xE0);
    if ((int32_t)r0 < (int32_t)r4) {
      r0 = (r4 - r0) << 2; r5 = r32(r3 + 0xE4); r0 = r32(SD_TABLE + r0); r4 = r0 + r5; r0 = r4 - 1; w32(r3 + 0xE4, r0);
    }
    goto out;
  }
split: {
    const uint32_t wz = r32(r2 + (uint32_t)SD_Z); f0 = ppc_lfs_value(wz);
    f2 = to_single(f1 + f2); f2b = f2;
    w32(sp + 0x10, wz);
    r5 = 0;
    f1 = sd_ld(r2 + (uint32_t)SD_H); f1b = f1;
    w32(sp + 0x14, wz);
    f31 = to_single(f1 * f2); f31b = f31;
    r0 = rd8s(r3 + 0x10);
    if ((int32_t)r4 < (int32_t)r0) {
      r7 = r32(r3 + 0x0C); r5 = r32(r3 + 0xE4);
      if (r7) { r4 = rd8s(r3 + 0x11); r0 = r6 - 3; r0 = r4 * r0; r0 = r5 + r0; r5 = r7 + (r0 << 2); } else r5 = 0;
      r4 = r32(r3 + 0xE4); r0 = r4 + 1; w32(r3 + 0xE4, r0);
    }
    r0 = ((uint32_t)rd8s(r3 + 0x14) << 8 | rd8s(r3 + 0x15)) & 2;
    if (r0) {
      f0 = sd_ld(r2 + (uint32_t)SD_Z);
      if (f0 == f3) { f1 = f31; r3 = r27; r4 = r30; r6 = sp + 0x10; c->lr = SD_SELF + 0x1BC; SD_WB_EVAL(); sd_k.ev_s(c); }
      else { f1 = f31; r3 = r27; f2 = f30; r4 = r30; r6 = sp + 0x10; c->lr = SD_SELF + 0x1A4; SD_WB_EVAL(); sd_k.ev_a(c); }
    } else { f1 = f31; r3 = r27; r4 = r30; r6 = sp + 0x10; c->lr = SD_SELF + 0x1D4; SD_WB_EVAL(); sd_k.ev_b(c); }
    SD_RELOAD();
    r4 = r32(r27 + 0xE0); f1 = f28; f2 = f31; r3 = r27; r0 = r4 + 1; f3 = f30; w32(r27 + 0xE0, r0);
    r4 = r28; r6 = r30; r7 = r31; r5 = sp + 0x10;
    c->lr = SD_SELF + 0x204; SD_WB_SELF(); sd_self(c); SD_RELOAD(); r5 = c->r[5]; r7 = c->r[7];
    f1 = f31; r3 = r27; f2 = f29; r5 = r29; f3 = f30; r6 = r30; r7 = r31; r4 = sp + 0x10;
    c->lr = SD_SELF + 0x228; SD_WB_SELF(); sd_self(c); SD_RELOAD();
    r3 = r32(r27 + 0xE0); r0 = r3 - 1; w32(r27 + 0xE0, r0);
  }
out:
  c->f[31] = sd_ldd(sp + 0x60); c->p[31] = sd_ld(sp + 0x6C);
  c->f[30] = sd_ldd(sp + 0x50); c->p[30] = sd_ld(sp + 0x5C);
  c->f[29] = sd_ldd(sp + 0x40); c->p[29] = sd_ld(sp + 0x4C);
  c->f[28] = sd_ldd(sp + 0x30); c->p[28] = sd_ld(sp + 0x3C);
  for (int i = 0; i < 5; i++) c->r[27 + i] = r32(sp + 0x1C + 4 * (uint32_t)i);
  c->lr = r32(sp + 0x74); c->r[1] = sp + 0x70; c->r[3] = r3; c->r[4] = r4;
#undef SD_WB_EVAL
#undef SD_RELOAD
#undef SD_WB_SELF
}
// a setup: obj with its fields, the two points, t's, the staging slot, the table
static void sd_make(Cpu* c, int tol_kind, int32_t depth) {
  memset(ppc_ptr(SD_MEM), 0, SD_SIZE);
  memset(c, 0, sizeof *c);
  for (int i = 0; i < 32; i++) { c->r[i] = nw_rnd(); c->f[i] = single_to_double(nw_word(0)); c->p[i] = single_to_double(nw_word(0)); }
  c->lr = nw_rnd(); c->spr[912] = 0; c->preempt = 0;
  if (nw_rnd() % 3 == 0) { c->f[28 + nw_rnd() % 4] = single_to_double(nw_rnd() & 0x807FFFFFu); c->p[28 + nw_rnd() % 4] = single_to_double(nw_rnd() & 0x807FFFFFu); }  // denormal (the pairs are flushed)
  c->r[1] = SD_STACK; c->r[2] = SD_R2; c->r[3] = SD_OBJ; c->r[4] = SD_AB; c->r[5] = SD_AB + 8; c->r[6] = 3 + nw_rnd() % 6; c->r[7] = nw_rnd() % 3;
  c->f[1] = (double)(float)((double)(nw_rnd() % 1000) / 64.0); c->f[2] = (double)(float)(c->f[1] + 1.0 + (double)(nw_rnd() % 100) / 32.0);
  c->f[3] = nw_rnd() % 5 ? 0.0 : 0.5;
  for (int i = 0; i < 4; i++) w32(SD_AB + 4 * (uint32_t)i, fbits((float)((int)(nw_rnd() % 4001) - 2000) / 16.0f));
  if (nw_rnd() % 8 == 0) { w32(SD_AB + 8, r32(SD_AB)); w32(SD_AB + 12, r32(SD_AB + 4)); }  // a chord of 0 (<= a tolerance of 0)
  static const float tols[] = {0.0f, 1e-6f, 4.0f, 100.0f, 1e30f};
  w32(SD_OBJ + 0xDC, tol_kind < 5 ? fbits(tols[tol_kind]) : 0x7FC00000u);
  w32(SD_OBJ + 0xE0, (uint32_t)depth); w32(SD_OBJ + 0xE4, nw_rnd() % 64);
  w32(SD_OBJ + 0x40, fbits((float)(nw_rnd() % 100) / 8.0f));
  wr8s(SD_OBJ + 0x10, (uint8_t)(nw_rnd() % 13)); wr8s(SD_OBJ + 0x11, (uint8_t)(nw_rnd() % 4));
  wr8s(SD_OBJ + 0x15, nw_rnd() % 6 ? 2 : 0);
  w32(SD_OBJ + 0x0C, nw_rnd() % 3 ? SD_WTS : 0);
  for (uint32_t i = 0; i < 0x1000; i++) w32(SD_WTS + 4 * i, nw_rnd());
  w32(SD_R2 + (uint32_t)SD_Z, 0); w32(SD_R2 + (uint32_t)SD_H, 0x3F000000u);
  w32(SD_STAGE + 4 * c->r[7], nw_rnd() % 50); w32(SD_STAGE + 4 * c->r[7] + 12, SD_PTS);
  for (uint32_t i = 0; i < 32; i++) w32(SD_TABLE + 4 * i, (1u << (i < 12 ? i : 12)) - 1u);
}
typedef struct { uint32_t r[23], lr; double f[18], p[18]; } SdLive;
static void sd_live(const Cpu* c, SdLive* s) {
  memset(s, 0, sizeof *s);
  for (int i = 0; i < 4; i++) s->r[i] = c->r[1 + i];
  for (int i = 0; i < 19; i++) s->r[4 + i] = c->r[13 + i];
  s->lr = c->lr;
  for (int i = 0; i < 18; i++) { s->f[i] = c->f[14 + i]; s->p[i] = c->p[14 + i]; }
}
static uint8_t sd_before[SD_SIZE + 0x101000u], sd_want[SD_SIZE + 0x101000u];
static uint32_t sd_size = SD_SIZE;  /* the bytes compared from SD_MEM */
// the body against the game's code on c's setup: memory, live registers, the evaluators' calls; 1 when the body took it
static int sd_same(Cpu* c, const char* what, int round) {
  Cpu g = *c, h = *c;
  memcpy(sd_before, ppc_ptr(SD_MEM), sd_size);
  sd_side = 0; sd_n[0] = 0; sd_self = sd_game_fn;
  sd_game_fn(&g);
  memcpy(sd_want, ppc_ptr(SD_MEM), sd_size);
  memcpy(ppc_ptr(SD_MEM), sd_before, sd_size);
  sd_side = 1; sd_n[1] = 0;
  const unsigned long hits = sd_hits, again = sd_again;
  const int took = nl_yarn_subdiv(&h, &sd_k);
  CHECK(sd_hits - (sd_again - again) == hits + (unsigned long)took, "%s (round %d): the body's count", what, round);  // (the function past the host frames: the row again)
  if (!took) {
    CHECK(!memcmp(ppc_ptr(SD_MEM), sd_before, sd_size) && !memcmp(&h, c, sizeof h), "%s (round %d): a call handed back has changed nothing", what, round);
    return 0;
  }
  if (memcmp(ppc_ptr(SD_MEM), sd_want, sd_size)) {
    uint32_t i = 0; while (((uint8_t*)ppc_ptr(SD_MEM))[i] == sd_want[i]) i++;
    CHECK(0, "%s (round %d): memory differs at %08X: game %02X body %02X", what, round, SD_MEM + i, sd_want[i], ((uint8_t*)ppc_ptr(SD_MEM))[i]);
  }
  SdLive a, b; sd_live(&g, &a); sd_live(&h, &b);
  CHECK(!memcmp(&a, &b, sizeof a), "%s (round %d): the live registers", what, round);
  CHECK(sd_n[0] == sd_n[1] && !memcmp(sd_log[0], sd_log[1], sizeof sd_log[0][0] * (size_t)sd_n[0]),
        "%s (round %d): the evaluators' calls (%d against %d)", what, round, sd_n[0], sd_n[1]);
  return 1;
}
static int sd_refused(Cpu* c) {
  Cpu h = *c;
  memcpy(sd_before, ppc_ptr(SD_MEM), sd_size);
  const unsigned long hits = sd_hits;
  const int took = nl_yarn_subdiv(&h, &sd_k);
  return !took && sd_hits == hits && !memcmp(ppc_ptr(SD_MEM), sd_before, sd_size) && !memcmp(&h, c, sizeof h);
}
static int sd_break;
static void sd_game_broken(Cpu* __restrict c) {  // the game's code, one thing off
  const uint32_t sp = c->r[1];
  sd_game_fn(c);
  if (sd_break == 0) w32(SD_STAGE + 4 * 0, r32(SD_STAGE) ^ 1);    // the staging count (slot 0 is always in the region? see below)
  if (sd_break == 1) w32(sp - 0x70 + 0x08, r32(sp - 0x70 + 0x08) ^ 1);  // the dead frame's dx
  if (sd_break == 2) c->r[31] ^= 4;  // (the last live register: a check that stops short misses it)
  if (sd_break == 3) c->p[30] = -c->p[30];
  if (sd_break == 4) { swhd_polls++; w32(sp - 0x200, 7); }        // a poll answered inside: not compared
}
static void test_subdiv(void) {
#if NL_SUBDIV
  Cpu c;
  int took = 0, splits = 0, rounds = 3000;
  for (int i = 0; i < rounds; i++) {
    sd_make(&c, i % 6, (int32_t)(nw_rnd() % 12));
    sd_k.again = sd_again_row;
    if (i % 11 == 3) c.f[2] = c.f[1];                     // tA == tB
    const int t = sd_same(&c, "random strand", i);
    took += t; splits += sd_n[0] > 0;
    if (failures) { printf("  (round %d)\n", i); break; }
  }
  CHECK(took == rounds, "every ordinary strand is taken: %d of %d", took, rounds);
  CHECK(splits > rounds / 3, "most strands split (evaluators called): %d", splits);
  // deeper than the body's host frames (17 levels: the depth word from -7, tolerance 0): the subtrees past 16 frames
  // go to the function (here the row again, as in a build), the point buffer past the usual region
  sd_again = 0;
  for (int i = 0; i < 3; i++) {
    sd_make(&c, 0, -7); wr8s(SD_OBJ + 0x15, (uint8_t)(i == 2 ? 0 : 2)); c.f[3] = i == 1 ? 0.5 : 0.0;
    w32(SD_STAGE + 4 * c.r[7] + 12, SD_MEM + SD_SIZE); sd_size = SD_SIZE + 0x101000u;
    CHECK(sd_same(&c, "a deep strand", i) == 1, "a 17-level strand is taken (%d)", i);
    sd_size = SD_SIZE;
  }
  CHECK(sd_again > 1000, "past 16 host frames the function is called: %lu times", sd_again);
  // the evaluators' registers: the spline point (w 0.0, bit set), the two others
  for (int which = 0; which < 3; which++) {
    sd_make(&c, 0, 8);
    w32(SD_AB + 8, fbits(bitsf(r32(SD_AB)) + 1.0f));  // a chord over the tolerance: a split
    wr8s(SD_OBJ + 0x15, which == 2 ? 0 : 2); c.f[3] = which == 1 ? 0.25 : 0.0;
    CHECK(sd_same(&c, "an evaluator", which) == 1 && sd_n[1] == 3 && sd_log[1][0].which == "sab"[which], "evaluator %c called (%d calls)", "sab"[which], sd_n[1]);
    CHECK(sd_log[1][0].lr == SD_SELF + (which == 0 ? 0x1BCu : which == 1 ? 0x1A4u : 0x1D4u) && sd_log[1][0].r1 == SD_STACK - 0x70 &&
          sd_log[1][0].r6 == SD_STACK - 0x70 + 0x10 && sd_log[1][0].r3 == SD_OBJ, "evaluator %c: lr, r1, r3, out", "sab"[which]);
    CHECK(sd_log[1][0].f2 == (which == 1 ? 0.25 : (double)(float)(c.f[1] + c.f[2])), "evaluator %c: f2", "sab"[which]);
  }
  // emit: the staging slot's point and count, the weights cache's slots skipped
  sd_make(&c, 4, 3); c.r[7] = 1; w32(SD_STAGE + 4, 5); w32(SD_STAGE + 16, SD_PTS); wr8s(SD_OBJ + 0x10, 7); w32(SD_OBJ + 0xE4, 10);
  CHECK(sd_same(&c, "a leaf", 0) == 1 && r32(SD_STAGE + 4) == 6 && r32(SD_PTS + 40) == r32(SD_AB + 8) && r32(SD_PTS + 44) == r32(SD_AB + 12) &&
        r32(SD_OBJ + 0xE4) == 10 + 15 - 1 && sd_n[1] == 0, "a leaf puts B at the count, the count + 1, the cache + table[7 - 3] - 1");
  // the guards: each hands the call back with nothing changed
  sd_make(&c, 0, 0); c.spr[912] = 0x00040004u;
  CHECK(sd_refused(&c), "a quantised GQR0 hands back");
  sd_make(&c, 0, 0); c.f[1] = u64_as_f64(0x7FF8000000000001ull);
  CHECK(sd_refused(&c), "a NaN tA hands back");
  sd_make(&c, 0, 0); c.f[2] = 0x1p127;
  CHECK(sd_refused(&c), "a huge tB hands back");
  sd_make(&c, 0, 0); c.f[2] = -0x1p126;
  CHECK(sd_same(&c, "the largest t", 0) == 1, "t = -2^126 is taken");
  sd_make(&c, 0, 0); w32(SD_R2 + (uint32_t)SD_H, fbits(0.25f));
  CHECK(sd_refused(&c), "a 0.5 that is not 0.5 hands back");
  sd_make(&c, 0, 0); c.r[1] = 0xCC008000u + 0x300;
  CHECK(sd_refused(&c), "a hardware stack hands back");
  sd_make(&c, 0, 0); c.r[1] = 0x80000000u + 0x500;
  CHECK(sd_refused(&c), "a stack whose reach leaves the memory hands back");
  sd_make(&c, 0, 0); c.r[3] = 0xCC000000u;
  CHECK(sd_refused(&c), "a hardware obj hands back");
  sd_make(&c, 0, 0); c.r[4] = 0xCD000000u;
  CHECK(sd_refused(&c), "a hardware A hands back");
  sd_make(&c, 0, 0); c.r[5] = 0x87FFFFFCu;
  CHECK(sd_refused(&c), "a B across a memory's end hands back");
  sd_make(&c, 0, 0); c.r[7] = (0xCC000000u - SD_STAGE) >> 2;
  CHECK(sd_refused(&c), "a hardware staging slot hands back");
  sd_make(&c, 0, 0); c.r[2] = 0xCC010000u;
  CHECK(sd_refused(&c), "hardware constants hand back");
  // memory over memory: obj inside the stack's frames, the point buffer over a frame: the game's order of loads and stores
  for (int k = 0; k < 40; k++) {
    sd_make(&c, k % 3, 7);
    if (k & 1) { w32(SD_STAGE + 4 * c.r[7] + 12, SD_STACK - 0x70 * (uint32_t)(1 + k % 4) + 4 * (uint32_t)(k % 7)); w32(SD_STAGE + 4 * c.r[7], 0); }
    else c.r[5] = SD_STACK - 0x70 * (uint32_t)(1 + k % 3) + 8 + 4 * (uint32_t)(k % 9);
    CHECK(sd_same(&c, "memory over memory", k) == 1, "overlaps are taken and come out as the game's (%d)", k);
  }
  // WII_NATIVE_SUBDIV_CHECK=1: both ways on a call, the game's code's result kept, differences counted
  unsigned long long n0[8], n1[8];
  sd_k.again = sd_row;
  wii_nl_sd_counts(n0);
  for (int i = 0; i < 200; i++) {
    sd_make(&c, i % 5, (int32_t)(nw_rnd() % 11));
    Cpu g = c, h = c;
    memcpy(sd_before, ppc_ptr(SD_MEM), SD_SIZE);
    sd_side = 0; sd_n[0] = 0; sd_self = sd_game_fn;
    sd_game_fn(&g);
    memcpy(sd_want, ppc_ptr(SD_MEM), SD_SIZE);
    memcpy(ppc_ptr(SD_MEM), sd_before, SD_SIZE);
    nl_yarn_subdiv_checked(&h, &sd_k, sd_game_fn);
    CHECK(!memcmp(ppc_ptr(SD_MEM), sd_want, SD_SIZE), "the check leaves the game's code's memory (call %d)", i);
    CHECK(!memcmp(&g, &h, sizeof g), "the check leaves the game's code's registers (call %d)", i);
  }
  wii_nl_sd_counts(n1);
  CHECK(n1[0] - n0[0] == 200 && n1[1] == n0[1] && n1[2] == n0[2], "the check: 200 calls alike (%llu alike, %llu + %llu differ, %llu back, %llu not checked)",
        n1[0] - n0[0], n1[1] - n0[1], n1[2] - n0[2], n1[3] - n0[3], n1[4] - n0[4]);
  for (sd_break = 0; sd_break < 5; sd_break++)
    for (int turn = 0; turn < 2; turn++) {  // either way first
      wii_nl_sd_counts(n0);
      sd_make(&c, 0, 6); c.r[7] = 0; w32(SD_STAGE, 3); w32(SD_STAGE + 12, SD_PTS);
      nl_yarn_subdiv_checked(&c, &sd_k, sd_game_broken);
      wii_nl_sd_counts(n1);
      const int want = sd_break < 2 ? 2 : sd_break < 4 ? 1 : 4;
      CHECK(n1[want] == n0[want] + 1 && n1[0] == n0[0], "a game's code that differs (%d) is counted as %d", sd_break, want);
    }
  wii_nl_sd_counts(n0);
  sd_make(&c, 0, 0); c.preempt = 1;
  nl_yarn_subdiv_checked(&c, &sd_k, sd_game_fn);
  sd_make(&c, 0, 0); c.spr[912] = 0x00040004u;
  nl_yarn_subdiv_checked(&c, &sd_k, sd_game_fn);
  wii_nl_sd_counts(n1);
  CHECK(n1[4] == n0[4] + 1 && n1[3] == n0[3] + 1, "an interrupt waiting: not checked; a body handing back: counted as handed back");
#else
  Cpu c; memset(&c, 0, sizeof c);
  CHECK(nl_yarn_subdiv(&c, &sd_k) == 0, "no body on this host: the game's code");
#endif
}

int main(void) {
  if (mmap(GUEST_BASE, 0x40000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;
  test_words();
  test_copy();
  test_concat();
  test_reverb();
  test_reverb_f32();
  // the word through the rows' decision (once a run): exactly "1" turns it on
  setenv("WII_RECOMP_AX_FX_FAST", "1", 1);
  wii_nl_on(0);
  CHECK(wii_nl_ax_fx_fast == 1, "WII_RECOMP_AX_FX_FAST=1 read with the rows' words");
  wii_nl_ax_fx_fast = 0;
  test_gx();
  test_memory();
  test_strings();
  test_delay();
  test_sdk();
  test_nw4r();
  test_spline();
  test_subdiv();
  printf(failures ? "%d failures\n" : "all passed\n", failures);
  return failures != 0;
}

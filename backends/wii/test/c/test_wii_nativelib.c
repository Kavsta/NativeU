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
  printf(failures ? "%d failures\n" : "all passed\n", failures);
  return failures != 0;
}

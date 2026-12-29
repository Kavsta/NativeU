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

int main(void) {
  if (mmap(GUEST_BASE, 0x40000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;
  test_words();
  test_copy();
  test_concat();
  test_reverb();
  test_gx();
  printf(failures ? "%d failures\n" : "all passed\n", failures);
  return failures != 0;
}

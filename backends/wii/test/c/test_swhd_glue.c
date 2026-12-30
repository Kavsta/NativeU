// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// The crossings between SWHD's code and the rest (swhd/swhd_glue.h) and the adapter's choices in swhd/swhd_ppc.h
// that must agree with emit.py's code (cpu.h): run by test_recomp_swhd.py. Synthetic values only.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "swhd/swhd_glue.h"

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

static double bits_double(uint64_t v) { double d; memcpy(&d, &v, 8); return d; }

int main(void) {
  if (mmap(GUEST_BASE, 0x40000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;

  // The condition register: every field value there and back, and each bit where the PowerPC puts it.
  for (int f = 0; f < 8; f++) {
    for (int v = 0; v < 16; v++) {
      memset(cpu.cr, 0, sizeof cpu.cr);
      cpu.cr[f] = (uint8_t)v;
      swhd_cr_in(&cpu);
      for (int bit = 0; bit < 4; bit++) CHECK(cpu.crb[4 * f + bit] == ((v >> (3 - bit)) & 1), "cr%d=%x bit %d", f, v, bit);
      memset(cpu.cr, 0xff, sizeof cpu.cr);
      swhd_cr_out(&cpu);
      CHECK(cpu.cr[f] == v, "cr%d=%x came back %x", f, v, cpu.cr[f]);
    }
  }
  // The adapter's compare helpers set the bits the branches test: cmpw 1 < 2 is LT in cr0 (crb[0]).
  memset(cpu.crb, 0, sizeof cpu.crb);
  cr_set_s(&cpu, 0, 1, 2);
  CHECK(cpu.crb[0] == 1 && cpu.crb[1] == 0 && cpu.crb[2] == 0, "cmpw 1,2 gave %d%d%d", cpu.crb[0], cpu.crb[1], cpu.crb[2]);
  swhd_cr_out(&cpu);
  CHECK(cpu.cr[0] == 8, "cmpw 1,2 as a field: %x", cpu.cr[0]);

  // Single-precision loads and stores keep a NaN's bits as emit.py's do (a host conversion would quiet a
  // signalling NaN).
  uint32_t snan = 0x7f800001u;
  CHECK(ppc_stfs_bits(ppc_lfs_value(snan)) == snan, "stfs(lfs(%08x)) = %08x", snan, ppc_stfs_bits(ppc_lfs_value(snan)));
  CHECK(ppc_stfs_bits(ppc_lfs_value(snan)) == double_to_single(single_to_double(snan)), "NaN path differs from cpu.h");
  // psq_st of a float flushes a denormal, as emit.py's does; stfs keeps it.
  double tiny = (double)1e-40f;
  wr32(0x80001000u, 0x12345678u);
  psq_store_l(&cpu, tiny, tiny, 0x80001000u, 0, 0);
  CHECK(rd32(0x80001000u) == 0 && rd32(0x80001004u) == 0, "psq_st denormal: %08x", rd32(0x80001000u));
  stf32(0x80001008u, tiny);
  CHECK(rd32(0x80001008u) == double_to_single(tiny) && rd32(0x80001008u) != 0, "stfs denormal: %08x", rd32(0x80001008u));

  // Quantized loads and stores: the same bytes and values as emit.py's (cpu.h ps_load_inline, ps_store_inline)
  // for every type and a spread of scales and values.
  static const int types[] = {4, 5, 6, 7};
  static const double values[] = {0.0, 1.0, -1.0, 0.49, 0.5, 1.5, 127.6, -128.7, 255.9, 1000.25, -40000.0, 70000.0};
  for (int t = 0; t < 4; t++) {
    for (int scale = 0; scale < 64; scale += 7) {
      cpu.spr[913] = (uint32_t)types[t] | (uint32_t)scale << 8 | (uint32_t)types[t] << 16 | (uint32_t)scale << 24;
      for (unsigned v = 0; v < sizeof values / sizeof *values; v++) {
        double x = values[v], y = -values[v] * 0.75;
        cpu.f[2] = x; cpu.p[2] = y;
        memset(flat(0x80002000u), 0xaa, 16);
        ps_store_inline(0x80002000u, 0, 1, 2);
        uint8_t ours[16];
        memcpy(ours, flat(0x80002000u), 16);
        memset(flat(0x80002000u), 0xaa, 16);
        psq_store_l(&cpu, x, y, 0x80002000u, 0, 1);
        CHECK(!memcmp(ours, flat(0x80002000u), 16), "psq_st type %d scale %d value %g", types[t], scale, x);
        ps_load_inline(0x80002000u, 0, 1, 3);
        double a, b;
        psq_load_l(&cpu, &a, &b, 0x80002000u, 0, 1);
        CHECK(a == cpu.f[3] && b == cpu.p[3], "psq_l type %d scale %d: %g %g vs %g %g", types[t], scale, a, b, cpu.f[3], cpu.p[3]);
        psq_load_l(&cpu, &a, &b, 0x80002000u, 1, 1);
        CHECK(b == 1.0, "psq_l w=1 second half %g", b);
      }
    }
  }

  // The return address of a call is stored (WII_SWHD_NO_LR leaves it out): OSSaveContext and setjmp read it.
  cpu.lr = 0;
  PPC_SET_LR(&cpu, 0x80001234u);
  CHECK(cpu.lr == 0x80001234u, "PPC_SET_LR left lr %08x", cpu.lr);

  // Reciprocal estimates: emit.py's exact results.
  CHECK(ppc_fres(4.0) == 0.25, "fres(4) = %g", ppc_fres(4.0));
  (void)bits_double;
  printf("%s (%d failures)\n", failures ? "FAILED" : "ok", failures);
  return failures != 0;
}

// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// SWHD-form paired-single accesses (swhd/swhd_ppc.h) against cpu.h's ps_load_inline / ps_store_inline, bit for bit, with
// and without WII_SWHD_PS_BYVALUE (test_recomp_swhd_cg2.py): every GQR type and scale, one value and two, NaNs with
// payloads in either element, infinities, denormals, and the same hardware accesses in the same order.
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "swhd/swhd_glue.h"

Cpu cpu;
GxPipe gx_pipe;
int gx_efb_pokes_waiting;
int interrupt_budget;
static uint64_t hw_digest;
void poll_interrupts(void) {}
uint32_t hw_read(uint32_t a, int b) { hw_digest = hw_digest * 31 + a * 7 + (uint32_t)b; return a * 2654435761u >> (32 - 8 * b); }
void hw_write(uint32_t a, uint32_t v, int b) { hw_digest = hw_digest * 31 + a * 13 + v * 3 + (uint32_t)b; }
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

static int failures, compared;
#define FAIL(...) do { if (failures++ < 20) { printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const uint32_t words[] = {
  0x00000000u, 0x80000000u, 0x3f800000u, 0xbf800000u, 0x7f800000u, 0xff800000u, 0x7fc00000u, 0xffc12345u, 0x7f800001u,
  0xffa0ff40u, 0x7fbfffffu, 0x00000001u, 0x807fffffu, 0x00800000u, 0x7f7fffffu, 0x437f0000u, 0xc2ff8000u, 0x47000000u, 0x12345678u};
static const uint64_t doubles[] = {
  0, 0x8000000000000000ull, 0x3ff0000000000000ull, 0xbfe8000000000000ull, 0x7ff0000000000000ull, 0xfff0000000000000ull,
  0x7ff8000000000000ull, 0xfff8000123456789ull, 0x7ff0000020000000ull, 0xfff4000fe0000000ull, 0x7ff0000000000001ull,
  0x3690000000000000ull, 0x380fffffc0000000ull, 0xb80fffffffffffffull, 0x3810000000000000ull, 0x47efffffe0000000ull,
  0x47effffff0000000ull, 0x7fefffffffffffffull, 0x0000000000000001ull, 0x405fe66666666666ull, 0xc060133333333333ull, 0x40f1170000000000ull};
#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))

static int same(double a, double b) { return !memcmp(&a, &b, 8); }

static void load_case(uint32_t ea, int w, int gqr, const char* what) {
  double a = -7, b = -7;
  hw_digest = 0;
  ps_load_inline(ea, w, gqr, 3);
  uint64_t hw = hw_digest;
  hw_digest = 0;
  psq_load_l(&cpu, &a, &b, ea, w, gqr);
  compared++;
  if (!same(a, cpu.f[3]) || !same(b, cpu.p[3]) || hw != hw_digest)
    FAIL("%s psq_l gqr %08x w %d ea %08x: %a %a vs %a %a", what, cpu.spr[912 + gqr], w, ea, a, b, cpu.f[3], cpu.p[3]);
  psq_load(&cpu, 5, ea, w, gqr);
  if (!same(cpu.f[5], cpu.f[3]) || !same(cpu.p[5], cpu.p[3])) FAIL("%s psq_l register form ea %08x", what, ea);
  if (((cpu.spr[912 + gqr] >> 16) & 7) < 4) {
    a = b = -7, hw_digest = 0;
    psq_load_plain(&a, &b, ea, w);
    if (!same(a, cpu.f[3]) || !same(b, cpu.p[3]) || hw != hw_digest) FAIL("%s psq_l plain w %d ea %08x: %a %a", what, w, ea, a, b);
    psq_load_plain_c(&cpu, 6, ea, w);
    if (!same(cpu.f[6], cpu.f[3]) || !same(cpu.p[6], cpu.p[3])) FAIL("%s psq_l plain register form ea %08x", what, ea);
  }
}

static void store_case(uint32_t ea, int w, int gqr, uint64_t x, uint64_t y, const char* what) {
  uint8_t ours[16];
  int memory = !is_hardware(ea);
  memcpy(&cpu.f[2], &x, 8), memcpy(&cpu.p[2], &y, 8);
  double a = cpu.f[2], b = cpu.p[2];
  for (int form = 0; form < 4; form++) {
    if (form >= 2 && (cpu.spr[912 + gqr] & 7) >= 4) break;
    if (memory) memset(flat(ea), 0xaa, 16);
    hw_digest = 0;
    ps_store_inline(ea, w, gqr, 2);
    uint64_t hw = hw_digest;
    if (memory) memcpy(ours, flat(ea), 16), memset(flat(ea), 0xaa, 16);
    hw_digest = 0;
    if (form == 0) psq_store_l(&cpu, a, b, ea, w, gqr);
    else if (form == 1) psq_store(&cpu, 2, ea, w, gqr);
    else if (form == 2) psq_store_plain(a, b, ea, w);
    else psq_store_plain_c(&cpu, 2, ea, w);
    compared++;
    if ((memory && memcmp(ours, flat(ea), 16)) || hw != hw_digest)
      FAIL("%s psq_st form %d gqr %08x w %d %016llx %016llx", what, form, cpu.spr[912 + gqr], w, (unsigned long long)x, (unsigned long long)y);
  }
}

int main(void) {
  if (mmap(GUEST_BASE, 0x40000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;
  for (int type = 0; type < 8; type++) {
    for (int scale = 0; scale < 64; scale++) {
      if (type < 4 && scale % 21) continue;
      // The other half gets another type, so a load that looked at the store's half would show.
      cpu.spr[913] = (uint32_t)type << 16 | (uint32_t)scale << 24 | (uint32_t)(type ^ 5) | (uint32_t)(scale ^ 9) << 8;
      cpu.spr[914] = (uint32_t)type | (uint32_t)scale << 8 | (uint32_t)(type ^ 5) << 16 | (uint32_t)(scale ^ 9) << 24;
      for (int w = 0; w < 2; w++) {
        for (int i = 0; i < COUNT(words); i++)
          for (int j = 0; j < COUNT(words); j++) {
            wr32(0x80002000u, words[i]), wr32(0x80002004u, words[j]);
            load_case(0x80002000u, w, 1, "memory");
          }
        for (int i = 0; i < COUNT(doubles); i++)
          for (int j = 0; j < COUNT(doubles); j++) store_case(0x80002000u, w, 2, doubles[i], doubles[j], "memory");
        load_case(0xcc003000u, w, 1, "hardware");
        store_case(0xcc008000u, w, 2, doubles[2], doubles[8], "hardware");
      }
    }
  }
  printf("%s: %d compared, %d failures\n", failures ? "FAILED" : "ok", compared, failures);
  return failures != 0;
}

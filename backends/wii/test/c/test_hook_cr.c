// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// The instruction hooks swhd_wii.py writes, in the plain form (plain_X) and with WII_SWHD_HOOK_LAZY_CR=1 (lazy_X), one
// after the other from the same random state: the same calls into the runtime with the same registers, the same
// context saved where an interrupt is taken inside the hook (its condition register included) and the same state after.
// cpu.cr itself isn't compared between crossings: the code's condition register is cpu.crb, and every crossing writes
// cpu.cr first. test_recomp_hook_cr.py generates HOOKS (both forms, and `hooks`).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "swhd/swhd_glue.h"

Cpu cpu;
GxPipe gx_pipe;
int gx_efb_pokes_waiting, interrupt_budget;
static int pending;  // 0 none, 1 taken and resumed, 2 the handler switches threads and this one comes back later.
static int polls;
static struct { int what; uint64_t value; Cpu saw; } calls[8];
static int call_count;
// `sees`: the callee may look at the condition register, so what it would read is part of the comparison.
static void called(int what, uint64_t value, int sees) {
  calls[call_count].what = what, calls[call_count].value = value;
  calls[call_count].saw = cpu;
  if (!sees) memset(calls[call_count].saw.cr, 0, sizeof cpu.cr);
  call_count++;
}
int interrupts_due_now(void) { return pending != 0; }
void poll_interrupts(void) {
  polls++;
  called(1, 0, 1);
  if (!pending) return;
  Cpu context = cpu;  // write_registers: cpu.cr is what the context keeps.
  memset(cpu.cr, 9, sizeof cpu.cr);
  memset(cpu.crb, 1, sizeof cpu.crb);  // The handler's own code, or another thread's.
  cpu.r[5] ^= 77;
  uint8_t their_bits[sizeof cpu.crb];
  memcpy(their_bits, cpu.crb, sizeof their_bits);
  cpu = context;                       // read_registers: cpu.cr comes back, crb stays the other's.
  memcpy(cpu.crb, their_bits, sizeof their_bits);
  if (pending == 2) cpu.cr[3] ^= 6;    // A context the game changed while it was away.
  pending = 0;
}
void interrupts_turned_on(void) { if (pending) poll_interrupts(); }
void decrementer_set(uint32_t v) { called(2, v, 0); }
void locked_cache_transfer(void) { called(3, cpu.spr[923], 0); }
void graphics_pipe_reset(void) { called(4, cpu.spr[921], 0); }
void guest_time_base_set(int high, uint32_t v) { called(5 + high, v, 0); }
void fpscr_mode_changed(uint32_t v) { called(7, v, 0); }
void system_call(uint32_t a) { called(8, a, 1); }
void dispatch(uint32_t a) { called(9, a, 1); cpu.cr[a & 7] ^= 5; }
uint32_t hw_read(uint32_t a, int b) { return 0; }
void hw_write(uint32_t a, uint32_t v, int b) {}
uint64_t guest_time_base(void) { return 0; }

typedef struct { const char *name; PpcFunc plain, lazy; } Hook;
#include HOOKS

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

int main(void) {
  int failures = 0, compared = 0, taken = 0;
  for (int h = 0; h < hook_count; h++) {
    for (int turn = 0; turn < 3000; turn++) {
      Cpu start;
      memset(&start, 0, sizeof start);
      for (int i = 0; i < 32; i++) {
        start.r[i] = (uint32_t)next();
        uint64_t bits = next();
        memcpy(&start.f[i], &bits, 8);
      }
      for (int i = 0; i < 32; i++) start.crb[i] = next() & 1;
      for (int i = 0; i < 8; i++) start.cr[i] = next() & 15;  // Stale, as SWHD's code leaves it.
      start.msr = next() & 1 ? 0x8000u : 0;
      start.fpscr = (uint32_t)next() & ~7u;
      start.spr[26] = (uint32_t)next() & ~3u, start.spr[27] = (uint32_t)next();
      int due = turn % 3;
      Cpu after[2];
      __typeof__(calls) made[2];
      int counts[2];
      for (int form = 0; form < 2; form++) {
        cpu = start, pending = due, call_count = 0, polls = 0;
        memset(calls, 0, sizeof calls);
        (form ? hooks[h].lazy : hooks[h].plain)(&cpu);
        counts[form] = call_count;
        memset(cpu.cr, 0, sizeof cpu.cr);
        after[form] = cpu;
        memcpy(made[form], calls, sizeof calls);
        taken += form && polls;
      }
      compared++;
      if (counts[0] != counts[1] || memcmp(&after[0], &after[1], sizeof cpu) || memcmp(made[0], made[1], sizeof calls)) {
        if (failures++ < 5) printf("FAIL %s, interrupt %d\n", hooks[h].name, due);
      }
    }
  }
  if (!taken) printf("FAIL no interrupt was taken\n"), failures++;
  printf("%d hooks, %d states, %d interrupts taken, %d failures\n", hook_count, compared, taken, failures);
  return failures != 0;
}

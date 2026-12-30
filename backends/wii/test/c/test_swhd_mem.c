// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// SWHD's guest-memory accessors (swhd/swhd_ppc.h) against cpu.h's, which emit.py's code uses: the same bytes in
// guest memory, the same values back, the same hardware calls (address, value, size) in the same order, the same
// write-gather pipe appends. Built by test_recomp_swhd.py with and without -DWII_SWHD_MEM_INLINE (the build option
// that gives SWHD's code its own inline accessors). Synthetic addresses and values only.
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

// The hardware: every call logged; a read answers from the address and size, so a wrong size or address shows.
typedef struct { char kind; uint32_t address, value; int bytes; } Call;
static Call log_[4096];
static int logged;
uint32_t hw_read(uint32_t a, int b) {
  uint32_t v = (a * 2654435761u) ^ (uint32_t)b;
  if (logged < 4096) log_[logged++] = (Call){'r', a, v, b};
  return b == 1 ? v & 0xff : b == 2 ? v & 0xffff : v;
}
void hw_write(uint32_t a, uint32_t v, int b) {
  if (logged < 4096) log_[logged++] = (Call){'w', a, v, b};
}

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// Each address: MEM1, MEM2, the locked cache (0xe0000000 -> 0x20000000), cached and uncached mirrors, the hardware
// block (incl. the write-gather pipe 0xcc008000), the picture memory window (0xc8000000, hardware), ends of ranges.
static const uint32_t addresses[] = {
    0x80000000u, 0x80001234u, 0x817ffff8u, 0xc0003000u, 0x90000010u, 0x93fffff8u, 0xd0000020u, 0xe0000008u, 0xe0003ff8u,
    0xcc003000u, 0xcc008000u, 0xcd006c00u, 0xcd800000u, 0xc8000400u, 0x0c002004u, 0x00000100u, 0x10000040u};
enum { N = sizeof addresses / sizeof *addresses };

typedef struct { uint8_t bytes[64]; Call calls[64]; int ncalls; uint8_t pipe[32]; uint32_t pipe_used; uint64_t loaded; } Outcome;

// Bytes that differ, so a load in the wrong order or size shows, and the value's low word at the address itself, so
// a float load meets the NaNs in the value list.
static void region_reset(uint32_t a, uint64_t v) {
  if (is_hardware(a)) return;
  for (int i = 0; i < 16; i++) flat(a & ~7u)[i] = (uint8_t)(0x5a + 37 * i);
  wr32(a, (uint32_t)v);
}
static void capture(uint32_t a, Outcome* o, int first_call) {
  memset(o->bytes, 0, sizeof o->bytes);
  if (!is_hardware(a)) memcpy(o->bytes, flat(a & ~7u), 16);
  o->ncalls = logged - first_call;
  memcpy(o->calls, log_ + first_call, (size_t)o->ncalls * sizeof(Call));
  memcpy(o->pipe, gx_pipe.bytes, 32);
  o->pipe_used = gx_pipe.used;
}
static int same(const Outcome* x, const Outcome* y) {
  if (memcmp(x->bytes, y->bytes, sizeof x->bytes) || x->ncalls != y->ncalls || x->loaded != y->loaded) return 0;
  if (memcmp(x->pipe, y->pipe, 32) || x->pipe_used != y->pipe_used) return 0;
  for (int i = 0; i < x->ncalls; i++)
    if (x->calls[i].kind != y->calls[i].kind || x->calls[i].address != y->calls[i].address ||
        x->calls[i].value != y->calls[i].value || x->calls[i].bytes != y->calls[i].bytes)
      return 0;
  return 1;
}

// One access by SWHD's accessor (ours = 1) or cpu.h's (ours = 0): op 0-3 loads of 1/2/4/8 bytes, 4-7 stores,
// 8/9 single and double float loads, 10/11 float stores, 12-19 the stack forms (no check).
static uint64_t access_(int ours, int op, uint32_t a, uint64_t v) {
  double d;
  uint64_t bits = v;
  memcpy(&d, &bits, 8);
  switch (op) {
    case 0: return ours ? ld8(a) : (uint8_t)rd8(a);
    case 1: return ours ? ld16(a) : (uint16_t)rd16(a);
    case 2: return ours ? ld32(a) : rd32(a);
    case 3: return ours ? ld64(a) : rd64(a);
    case 4: if (ours) st8(a, (uint8_t)v); else wr8(a, (uint8_t)v); return 0;
    case 5: if (ours) st16(a, (uint16_t)v); else wr16(a, (uint16_t)v); return 0;
    case 6: if (ours) st32(a, (uint32_t)v); else wr32(a, (uint32_t)v); return 0;
    case 7: if (ours) st64(a, v); else wr64(a, v); return 0;
    case 8: { double r = ours ? ldf32(a) : single_to_double(rd32(a)); uint64_t u; memcpy(&u, &r, 8); return u; }
    case 9: { double r = ours ? ldf64(a) : as_double(rd64(a)); uint64_t u; memcpy(&u, &r, 8); return u; }
    case 10: if (ours) stf32(a, d); else wr32(a, double_to_single(d)); return 0;
    case 11: if (ours) stf64(a, d); else wr64(a, bits); return 0;
    case 12: return ours ? ld8s(a) : (uint8_t)rd8s(a);
    case 13: return ours ? ld16s(a) : (uint16_t)rd16s(a);
    case 14: return ours ? ld32s(a) : rd32s(a);
    case 15: return ours ? ld64s(a) : rd64s(a);
    case 16: if (ours) st8s(a, (uint8_t)v); else wr8s(a, (uint8_t)v); return 0;
    case 17: if (ours) st16s(a, (uint16_t)v); else wr16s(a, (uint16_t)v); return 0;
    case 18: if (ours) st32s(a, (uint32_t)v); else wr32s(a, (uint32_t)v); return 0;
    default: if (ours) st64s(a, v); else wr64s(a, v); return 0;
  }
}

int main(void) {
  if (mmap(GUEST_BASE, 0x40000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;
  static const uint64_t values[] = {0x0123456789abcdefull, 0xffffffffffffffffull, 0, 0x7f800001ull /* a NaN's bits */,
                                    0x3ff0000000000000ull, 0x7ff4000000000001ull /* a signalling double */, 0x80000000ull};
  int compared = 0, hardware_calls = 0;
  for (int pipe_on = 0; pipe_on < 2; pipe_on++) {
    for (int op = 0; op < 20; op++) {
      for (int i = 0; i < N; i++) {
        uint32_t a = addresses[i];
        if (op >= 12 && is_hardware(a)) continue;  // the stack is memory
        for (unsigned v = 0; v < sizeof values / sizeof *values; v++) {
          Outcome mine, theirs;
          for (int ours = 0; ours < 2; ours++) {
            Outcome* o = ours ? &mine : &theirs;
            region_reset(a, values[v]);
            memset(&gx_pipe, 0, sizeof gx_pipe);
            gx_pipe.on = pipe_on;
            gx_pipe.used = 4;  // a burst under way
            int first = logged = 0;
            o->loaded = access_(ours, op, a, values[v]);
            capture(a, o, first);
          }
          hardware_calls += mine.ncalls;
          compared++;
          CHECK(same(&mine, &theirs), "op %d at %08x value %016llx pipe %d: loaded %llx vs %llx, %d vs %d hardware calls",
                op, a, (unsigned long long)values[v], pipe_on, (unsigned long long)mine.loaded,
                (unsigned long long)theirs.loaded, mine.ncalls, theirs.ncalls);
        }
      }
    }
  }
  // The accessors went where they should: memory through the window, the hardware through hw_read / hw_write.
  CHECK(hardware_calls > 100, "only %d hardware calls: the hardware path is not exercised", hardware_calls);
  st32(0x80000400u, 0x11223344u);
  CHECK(rd32(0x80000400u) == 0x11223344u && flat(0x80000400u)[0] == 0x11, "st32 big-endian in the window");
  CHECK(ppc_ptr(0x80000400u) == flat(0x80000400u), "ppc_ptr is the window's address");
  ppc_dcbz(0x80000410u);
  CHECK(rd32(0x80000400u) == 0 && rd32(0x8000041cu) == 0, "dcbz clears the 32-byte line");
#ifdef WII_SWHD_MEM_INLINE
  printf("own accessors (WII_SWHD_MEM_INLINE): ");
#else
  printf("cpu.h's accessors: ");
#endif
  printf("%d accesses compared, %d hardware calls; %s (%d failures)\n", compared, hardware_calls, failures ? "FAILED" : "ok", failures);
  return failures != 0;
}

// The flat window (guest_memory.h, emit.py --flat-memory): the four quarters are one memory,
// the hardware block is reached by fault through hw_read and hw_write with the same values
// the checked accessors give, guard pages open in every quarter, and the decoder reads the
// arm64 forms translated code uses. arm64 only.
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cpu.h"
#include "memory_watch.h"

Cpu cpu;
static int failures;
#define CHECK_EQ(got, want) do { unsigned long long g = (got), w = (want); \
  if (g != w) { printf("FAILED line %d: %s = %llx, wanted %llx\n", __LINE__, #got, g, w); failures++; } } while (0)

static uint32_t reads, writes, read_value = 0x11223344u;
static uint32_t write_address[4], write_value[4];
static int write_bytes[4], read_bytes;
static uint32_t read_address;
uint32_t hw_read(uint32_t address, int bytes) {
  reads++;
  read_address = address, read_bytes = bytes;
  uint32_t value = read_value + (address & 4);  // So the two halves of a 64-bit read differ.
  return bytes == 4 ? value : bytes == 2 ? value & 0xffff : value & 0xff;
}
void hw_write(uint32_t address, uint32_t value, int bytes) {
  if (writes < 4) write_address[writes] = address, write_value[writes] = value, write_bytes[writes] = bytes;
  writes++;
}
void gap_hit(const char *id, uint32_t detail) { (void)id, (void)detail; }

static int resolves;
static void fill_held(uint32_t physical) {
  (void)physical;
  resolves++;
  watch_release(0x80400000u, 0x3000u);
}

int main(void) {
  guest_flat = 1;
  guest_memory_init();

  // One memory at every quarter, flat and checked accessors alike.
  wr32u(0x80001000u, 0xdeadbeefu);
  CHECK_EQ(rd32u(0x00001000u), 0xdeadbeefu);
  CHECK_EQ(rd32u(0xc0001000u), 0xdeadbeefu);
  CHECK_EQ(rd32u(0x40001000u), 0xdeadbeefu);
  CHECK_EQ(rd32(0x80001000u), 0xdeadbeefu);
  CHECK_EQ(rd16u(0xc0001002u), 0xbeef);
  CHECK_EQ(rd8u(0x00001001u), 0xad);
  CHECK_EQ(mem1[0x1000], 0xde);
  wr64u(0xd0000010u, 0x0102030405060708ull);
  CHECK_EQ(rd64u(0x90000010u), 0x0102030405060708ull);
  CHECK_EQ(rd32(0x10000014u), 0x05060708u);
  wr32u(0xe0000100u, 0xcafef00du);  // The locked cache.
  CHECK_EQ(rd32u(0x20000100u), 0xcafef00du);
  CHECK_EQ(guest_mmio_faults(), 0);

  // The hardware, by fault: the values the checked accessors give.
  CHECK_EQ(rd32u(0xcc003000u), 0x11223344u);
  CHECK_EQ(read_address, 0xcc003000u);
  CHECK_EQ(read_bytes, 4);
  CHECK_EQ(rd16u(0xcd006c00u), 0x3344u);
  CHECK_EQ(rd8u(0x0c003001u), 0x44u);
  CHECK_EQ(read_address, 0x0c003001u);  // The address as the game gave it.
  read_value = 0x0000f001u;
  CHECK_EQ((uint32_t)(int16_t)rd16u(0xcc002000u), 0xfffff001u);
  CHECK_EQ((uint32_t)(int8_t)rd8u(0xcc002000u), 0x1u);
  read_value = 0x11223340u;
  CHECK_EQ(rd64u(0xcc006400u), 0x1122334011223344ull);  // Two reads, as rd64 makes.
  CHECK_EQ(rd32u(0xc8001234u), 0x11223344u);  // The picture memory is hardware too (address bit 2 set).
  CHECK_EQ(reads, 8);
  wr16u(0xcd006c00u, 0x12345u);
  CHECK_EQ(write_address[0], 0xcd006c00u);
  CHECK_EQ(write_value[0], 0x2345u);
  CHECK_EQ(write_bytes[0], 2);
  wr32u(0xcc008000u, 0xa1b2c3d4u);
  CHECK_EQ(write_value[1], 0xa1b2c3d4u);
  CHECK_EQ(write_bytes[1], 4);
  wr64u(0xcc008000u, 0x0102030405060708ull);
  CHECK_EQ(write_value[2], 0x01020304u);
  CHECK_EQ(write_value[3], 0x05060708u);
  CHECK_EQ(write_address[3], 0xcc008004u);
  writes = 0;
  wr8u(0xcc008000u, 0x1ff);
  CHECK_EQ(write_value[0], 0xffu);
  CHECK_EQ(write_bytes[0], 1);
  CHECK_EQ(guest_mmio_faults(), 11);  // A 64-bit access is one fault.
  CHECK_EQ(mem1[0x1000], 0xde);  // Nothing landed in memory.

  // A stray page opens at every quarter: written through one, read through another.
  CHECK_EQ(rd32u(0x81900000u), 0);
  wr32u(0x81900004u, 7);
  CHECK_EQ(rd32u(0x01900004u), 7);
  CHECK_EQ(rd32u(0xc1900004u), 7);

  // A watched page is watched at every quarter.
  watch_set_resolver(fill_held);
  CHECK_EQ(watch_hold(0x80400000u, 0x3000u), 1);
  wr32u(0xc0401000u, 5);  // Another quarter than the one the hold named.
  CHECK_EQ(resolves, 1);
  CHECK_EQ(rd32u(0x80401000u), 5);

  // The decoder, on the forms compilers write (encodings from the assembler).
  GuestMmioAccess a;
  CHECK_EQ(guest_mmio_decode(0xb8624820u, &a), 1);  // ldr w0, [x1, w2, uxtw]
  CHECK_EQ(a.load && a.bytes == 4 && !a.sign && !a.wide && a.index && a.rm == 2 && a.extend == 2 && a.shift == 0, 1);
  CHECK_EQ(guest_mmio_decode(0x79400c83u, &a), 1);  // ldrh w3, [x4, #6]
  CHECK_EQ(a.bytes == 2 && a.offset == 6 && a.rt == 3 && a.rn == 4 && !a.index, 1);
  CHECK_EQ(guest_mmio_decode(0x789fecc5u, &a), 1);  // ldrsh x5, [x6, #-2]!
  CHECK_EQ(a.sign && a.wide && a.pre && a.offset == -2, 1);
  CHECK_EQ(guest_mmio_decode(0x38001507u, &a), 1);  // strb w7, [x8], #1
  CHECK_EQ(!a.load && a.bytes == 1 && a.post && a.offset == 1, 1);
  CHECK_EQ(guest_mmio_decode(0xf82b7949u, &a), 1);  // str x9, [x10, x11, lsl #3]
  CHECK_EQ(a.bytes == 8 && a.extend == 3 && a.shift == 3, 1);
  CHECK_EQ(guest_mmio_decode(0xb85fc1acu, &a), 1);  // ldur w12, [x13, #-4]
  CHECK_EQ(a.offset == -4 && !a.pre && !a.post, 1);
  CHECK_EQ(guest_mmio_decode(0x38f0c9eeu, &a), 1);  // ldrsb w14, [x15, w16, sxtw]
  CHECK_EQ(a.sign && !a.wide && a.extend == 6, 1);
  CHECK_EQ(guest_mmio_decode(0xb9800a51u, &a), 1);  // ldrsw x17, [x18, #8]
  CHECK_EQ(a.sign && a.wide && a.bytes == 4 && a.offset == 8, 1);
  CHECK_EQ(guest_mmio_decode(0xb8355a93u, &a), 1);  // str w19, [x20, w21, uxtw #2]
  CHECK_EQ(a.shift == 2, 1);
  CHECK_EQ(guest_mmio_decode(0xbd400020u, &a), 0);  // ldr s0, [x1]: not ours
  CHECK_EQ(guest_mmio_decode(0xf9800020u, &a), 0);  // prfm
  CHECK_EQ(guest_mmio_decode(0x29400440u, &a), 0);  // ldp w0, w1, [x2]

  // The forms the handler meets only from other compilers, on a register file.
  uint64_t r[32] = {0};
  uintptr_t base = (uintptr_t)GUEST_BASE;
  read_value = 0x0000f001u;
  r[6] = base + 0xcc002002u;
  CHECK_EQ(guest_mmio_apply(0x789fecc5u, r, base + 0xcc002000u), 1);  // ldrsh x5, [x6, #-2]!
  CHECK_EQ(r[5], (uint64_t)(int64_t)(int16_t)0x01f0);  // The bytes f0 01, read as little-endian, then sign-extended.
  CHECK_EQ(r[6], base + 0xcc002000u);
  read_value = 0x00000080u;
  r[15] = base + 0xcc002004u, r[16] = 0xffffffffu;  // w16 = -1, sign-extended.
  CHECK_EQ(guest_mmio_apply(0x38f0c9eeu, r, base + 0xcc002003u), 1);  // ldrsb w14, [x15, w16, sxtw]
  CHECK_EQ(r[14], 0xffffff80u);  // Sign-extended into 32 bits only.
  r[8] = base + 0xcc008000u, r[7] = 0x1ab;
  writes = 0;
  CHECK_EQ(guest_mmio_apply(0x38001507u, r, base + 0xcc008000u), 1);  // strb w7, [x8], #1
  CHECK_EQ(write_value[0], 0xabu);
  CHECK_EQ(r[8], base + 0xcc008001u);
  CHECK_EQ(guest_mmio_apply(0x38001507u, r, base + 0xcc008004u), 0);  // Not the access that faulted.

  printf(failures ? "" : "ok\n");
  // An access across the window's end crashes, even with page 0 watched (it once opened that
  // page and faulted again forever). Run in a child, with an alarm for the old hang.
  watch_set_resolver(fill_held);
  CHECK_EQ(watch_hold(0x80000000u, 0x1000u), 1);
  fflush(stdout);
  pid_t child = fork();
  if (child == 0) {
    alarm(5);
    (void)rd32u(0xfffffffeu);
    _exit(0);
  }
  int status = 0;
  waitpid(child, &status, 0);
  CHECK_EQ(WIFSIGNALED(status) && (WTERMSIG(status) == SIGSEGV || WTERMSIG(status) == SIGBUS), 1);
  return failures != 0;
}

// The guest's memory: one window at a fixed host address, indexed by the guest address
// with its top two bits cleared. That mask is what makes 0x80000000 and 0xc0000000 the
// same memory as 0x00000000, as on a Wii. A fixed address lets translated code reach
// memory with no pointer to load first.
//
//   0x00000000-0x017fffff  MEM1, 24 MiB
//   0x08000000-0x0fffffff  hardware: the picture memory, the registers and Hollywood.
//                          Never touched through the window: rd32 and friends send it
//                          to hw_read and hw_write.
//   0x10000000-0x13ffffff  MEM2, 64 MiB
//   0x20000000-0x20003fff  the processor's locked cache, 16 KiB (0xe0000000)
//
// The rest is guard pages. Every part starts on a 64 KiB boundary, so the layout holds
// with 4 KiB pages (the Mac) and 16 KiB pages (the Raspberry Pi 5) alike.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef __SWITCH__
#include <sys/mman.h>
#endif

#if defined(__SWITCH__)
// Horizon (backends/wii/platform/switch): the window's place is found at run time, as the
// address space is laid out per process, so translated code reaches it through a pointer.
extern uint8_t *guest_window;
#define GUEST_BASE_ADDRESS ((unsigned long long)(uintptr_t)guest_window)
#elif defined(__x86_64__)
#define GUEST_BASE_ADDRESS 0x100000000000ull  // 16 TiB, clear of where macOS and Linux place programs.
#elif defined(__aarch64__) && defined(__APPLE__)
#define GUEST_BASE_ADDRESS 0x8000000000ull    // 512 GiB, above Darwin's shared cache.
#elif defined(__aarch64__)
#define GUEST_BASE_ADDRESS 0x1000000000ull    // 64 GiB, reachable with the 39-bit address spaces some kernels use.
#else
#error "no guest memory address chosen for this processor"
#endif

#if defined(__SWITCH__) && defined(WII_RECOMP_CONST_BASE)
// The window never moves once it is open, before any translated code runs. Read as a
// constant, the compiler keeps it in a register across the guest's byte stores, which it
// otherwise must assume could change it (one load per access instead of one per function).
// For the title's code only; nx_guest_memory.c writes the same variable. Off by default.
extern uint8_t *const guest_window_fixed __asm__("guest_window");
#define GUEST_BASE guest_window_fixed
#elif defined(__SWITCH__)
#define GUEST_BASE guest_window
#else
#define GUEST_BASE ((uint8_t *)GUEST_BASE_ADDRESS)
#endif
#ifdef _WIN32
// On Windows a title's library can't name a variable in the console directly, so the
// processor state and the interrupt count sit at a fixed address too, 256 MiB past the
// window's end (win_compat.c makes it; cpu.h names what's there).
#define HOST_STATE_ADDRESS (GUEST_BASE_ADDRESS + 0x50000000ull)
#define HOST_STATE_BYTES 0x10000u
#endif
#define GUEST_WINDOW (1ull << 30)
#define GUEST_GUARD (1ull << 16)  // Past the end, for an 8-byte access that starts in the last bytes.
#define MEM1_START 0x00000000u
#define MEM1_SIZE (24u << 20)
#define MEM2_START 0x10000000u
#define MEM2_SIZE (64u << 20)
#define LOCKED_CACHE_PHYSICAL 0x20000000u
#define LOCKED_CACHE_START 0xe0000000u
#define LOCKED_CACHE_SIZE 0x4000u

extern uint8_t *mem1;
extern uint8_t *mem2;

// The flat window (a title translated with emit.py --flat-memory, which says so with the
// symbol wii_recomp_title_flat): 4 GiB, the 1 GiB above mapped at each quarter onto the
// same memory, so a guest address needs no mask, and the hardware block left unmapped in
// each, so it needs no check either: an access there faults, and guest_memory.c's handler
// decodes the host instruction and does it through hw_read or hw_write. arm64 only.
extern int guest_flat;  // Defined in memory_watch.c, which every build with a window links.
#define GUEST_FLAT_WINDOW (4ull << 30)
#define GUEST_QUARTER (1ull << 30)
unsigned long guest_mmio_faults(void);  // Hardware accesses the handler has done so far.
// The handler's decoding of an arm64 load or store (guest_memory.c), for tests.
typedef struct {
  int load, bytes, sign, wide, rt, rn, rm, index, extend, shift, pre, post;
  int64_t offset;
} GuestMmioAccess;
int guest_mmio_decode(uint32_t word, GuestMmioAccess *access);
int guest_mmio_apply(uint32_t word, uint64_t registers[32], uintptr_t at);
uint64_t guest_mmio_bytes_loaded(uint32_t address, int bytes);
void guest_mmio_bytes_stored(uint32_t address, uint64_t raw, int bytes);

// (kirbyyoshicpu) A title translated with WII_CPU_MODEL=yoshi (translate/yoshicpu.py; it says so with the symbol
// wii_recomp_title_yoshi_mem): loads and stores the translation shows can't reach the hardware skip the hardware test.
// The window's hardware block (0x08000000-0x0fffffff: the registers and the picture memory) must stay unmapped, so
// one the rules missed faults instead of reading or writing plain memory: the runtime refuses such a title unless
// guest_hardware_block_closed() says so. The Mac's fault handler does a missed access through hw_read / hw_write and
// logs it ("yoshi-mmio", the verify run); WII_YOSHI_STRICT=1 makes it a crash there too, as on the Switch.
extern int guest_yoshi_mem;  // Defined in memory_watch.c (with guest_flat).
int guest_hardware_block_closed(void);  // 1: no page of the window's hardware block can be read or written.
void guest_yoshi_check(void);           // Stops the program (exit 11) for a yoshi title if the block isn't closed.

// Reserves the window and opens its three memories, all zero. Calling it again starts
// them over at zero, which tests use. Stops the program if the address is taken. Files
// that ask for strict POSIX (threads.c) don't see MAP_ANON on macOS, and don't need this.
#if defined(__SWITCH__)
void guest_memory_reserve(void);  // platform/switch/src/nx_guest_memory.c
#elif defined(MAP_ANON) || defined(MAP_ANONYMOUS)
#ifndef MAP_ANON
#define MAP_ANON MAP_ANONYMOUS
#endif
static inline void guest_memory_reserve(void) {
  int reserved = mem1 == GUEST_BASE;  // Shared by every file, unlike a static here would be.
  size_t size = GUEST_WINDOW + GUEST_GUARD;
  if (reserved) munmap(GUEST_BASE, size);
  int flags = MAP_PRIVATE | MAP_ANON;
#ifdef MAP_NORESERVE
  flags |= MAP_NORESERVE;
#endif
#ifdef MAP_FIXED_NOREPLACE
  flags |= reserved ? MAP_FIXED : MAP_FIXED_NOREPLACE;
#else
  if (reserved) flags |= MAP_FIXED;  // Otherwise the address is a hint, checked below.
#endif
  void *at = mmap(GUEST_BASE, size, PROT_NONE, flags, -1, 0);
  if (at != (void *)GUEST_BASE) {
    fprintf(stderr, "guest memory: can't reserve 1 GiB at %#llx, something else is there\n", GUEST_BASE_ADDRESS);
    exit(1);
  }
  const uint32_t parts[][2] = {{MEM1_START, MEM1_SIZE}, {MEM2_START, MEM2_SIZE}, {LOCKED_CACHE_PHYSICAL, LOCKED_CACHE_SIZE}};
  for (int i = 0; i < 3; i++) {
    if (mprotect(GUEST_BASE + parts[i][0], parts[i][1], PROT_READ | PROT_WRITE)) {
      perror("guest memory");
      exit(1);
    }
  }
  mem1 = GUEST_BASE + MEM1_START;
  mem2 = GUEST_BASE + MEM2_START;
}
#endif

// The runtime's part (guest_memory.c): the reservation, plus a handler that opens a guard
// page a game touches and names it in gaps.txt, so a stray access is reported, not fatal.
void guest_memory_init(void);
void guest_memory_report(void);  // Names the guard pages opened since the last call.

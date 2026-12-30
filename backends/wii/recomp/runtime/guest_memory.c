// The runtime's side of the guest memory window (guest_memory.h): the reservation, and
// what happens when a game reads or writes where a Wii has no memory.
//
// A Wii would raise a DSI exception there, which retail games only use to stop. Before
// the window existed such an access fell through to the hardware registers' store and
// went on, so this keeps going too: the handler opens a zero page at that address and
// the access is retried. The address is named in gaps.txt as cpu.dsi_isi, so it's never
// silent. The handler only calls mprotect and stores to a fixed array, both safe in a
// signal handler. A fault anywhere outside the window is a real crash and goes on to
// whatever handler was there before.
//
// In GameCube mode, the 32 MB from 0x7e000000, which some GameCube games map through
// page tables of their own, is plain memory from the start, as Dolphin's fake VMEM is
// when it doesn't model the memory management unit.
#define VIRTUAL_MEMORY 0x3e000000u  // 0x7e000000, with the window's top two bits cleared.
#define VIRTUAL_MEMORY_SIZE (32u << 20)
#ifdef _WIN32
// Windows: the same, with a vectored exception handler in place of the signal handler.
// It runs first for every access violation in the program, on the thread that faulted.
#include <windows.h>
#undef interface
#include <stdatomic.h>
#include <stdio.h>

#include "gaps.h"
#include "guest_memory.h"
#include "memory_watch.h"

uint8_t *mem1;
uint8_t *mem2;

enum { OPENED_KEPT = 64 };
static uint32_t opened[OPENED_KEPT];
static atomic_uint opened_count;
static unsigned reported;
static int log_faults;

static void say_crash(EXCEPTION_POINTERS *fault) {
  void *pc = fault->ExceptionRecord->ExceptionAddress;
  char module[MAX_PATH] = "?";
  HMODULE base = 0;
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, pc, &base)) {
    GetModuleFileNameA(base, module, sizeof module);
  }
  fprintf(stderr, "crash: a fault at %#llx, instruction %p\ncrash: in %s at offset %#llx\n",
          (unsigned long long)fault->ExceptionRecord->ExceptionInformation[1], pc, module,
          (unsigned long long)((uintptr_t)pc - (uintptr_t)base));
  fflush(stderr);
}

static LONG CALLBACK on_fault(EXCEPTION_POINTERS *fault) {
  if (fault->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  uintptr_t at = (uintptr_t)fault->ExceptionRecord->ExceptionInformation[1], base = (uintptr_t)GUEST_BASE;
  if (at < base || at >= base + GUEST_WINDOW + GUEST_GUARD) {
    say_crash(fault);
    return EXCEPTION_CONTINUE_SEARCH;
  }
  if (watch_fault((uint64_t)(at - base))) return EXCEPTION_CONTINUE_EXECUTION;
  uintptr_t page = at & ~(uintptr_t)4095;
  if (!VirtualAlloc((void *)page, 4096, MEM_COMMIT, PAGE_READWRITE)) {
    say_crash(fault);
    return EXCEPTION_CONTINUE_SEARCH;
  }
  if (log_faults) fprintf(stderr, "guard page opened at 0x%08x\n", (uint32_t)(at - base));
  unsigned slot = atomic_fetch_add(&opened_count, 1);
  if (slot < OPENED_KEPT) opened[slot] = (uint32_t)(at - base);
  return EXCEPTION_CONTINUE_EXECUTION;
}

void guest_memory_init(void) {
  if (guest_flat) {
    fprintf(stderr, "stop: this title was translated for the flat memory window, which Windows doesn't have yet\n");
    exit(10);
  }
  guest_yoshi_check();  // (kirbyyoshicpu) Windows has no check of the hardware block: a yoshi title stops.
  guest_memory_reserve();
  log_faults = getenv("WII_RECOMP_GUARD_LOG") != 0;
  watch_start(4096);
  AddVectoredExceptionHandler(1, on_fault);
}

int guest_hardware_block_closed(void) { return 0; }
void guest_yoshi_check(void) {
  if (guest_yoshi_mem) {
    fprintf(stderr, "stop: this title was translated with WII_CPU_MODEL=yoshi, which needs the window's hardware block "
            "checked unmapped (not done on Windows)\n");
    exit(11);
  }
}

void guest_memory_open_virtual(void) {
  if (!VirtualAlloc(GUEST_BASE + VIRTUAL_MEMORY, VIRTUAL_MEMORY_SIZE, MEM_COMMIT, PAGE_READWRITE)) {
    fprintf(stderr, "guest memory: can't open the virtual memory window (error %lu)\n", GetLastError());
  }
}

void guest_memory_report(void) {
  unsigned count = atomic_load(&opened_count);
  while (reported < count && reported < OPENED_KEPT) gap_hit("cpu.dsi_isi", opened[reported++]);
  if (count > OPENED_KEPT && reported == OPENED_KEPT) {
    gap_hit("limit.guard_pages_opened", count);
    reported++;
  }
}
#else
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>

#include "gaps.h"
#include "guest_memory.h"
#include "memory_watch.h"

uint8_t *mem1;
uint8_t *mem2;

uint32_t hw_read(uint32_t address, int bytes);  // hardware.c (cpu.h)
void hw_write(uint32_t address, uint32_t value, int bytes);
static void write_hex(char *to, uint64_t value);
static _Atomic unsigned long mmio_faults;
unsigned long guest_mmio_faults(void) { return atomic_load_explicit(&mmio_faults, memory_order_relaxed); }

// The window's quarters that hold the same memory: one, or four when flat.
static int quarters(void) { return guest_flat ? 4 : 1; }

static int protect_everywhere(uint32_t physical, size_t bytes, int prot) {
  int failed = 0;
  for (int q = 0; q < quarters(); q++) failed |= mprotect(GUEST_BASE + q * GUEST_QUARTER + physical, bytes, prot);
  return failed;
}

// The flat window (guest_memory.h): a 1 GiB file of memory mapped at each quarter of 4 GiB.
// Shared mappings of one file, so a write through any quarter is seen through all of them.
static int flat_file = -1;
static void reserve_flat(void) {
  size_t size = GUEST_FLAT_WINDOW + GUEST_GUARD;
  int again = mem1 == GUEST_BASE;
  if (again) munmap(GUEST_BASE, size);
  if (flat_file >= 0) close(flat_file);  // A fresh file each time: all zero again, as tests want.
#ifdef __APPLE__
  char name[48];
  snprintf(name, sizeof name, "/wii-recomp-memory-%d", (int)getpid());
  flat_file = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
  shm_unlink(name);
#else
  flat_file = memfd_create("wii-recomp-memory", 0);
#endif
  if (flat_file < 0 || ftruncate(flat_file, (off_t)GUEST_QUARTER)) {
    perror("guest memory: the flat window's memory");
    exit(1);
  }
  int flags = MAP_PRIVATE | MAP_ANON;
#ifdef MAP_FIXED_NOREPLACE
  flags |= again ? MAP_FIXED : MAP_FIXED_NOREPLACE;
#else
  if (again) flags |= MAP_FIXED;
#endif
  if (mmap(GUEST_BASE, size, PROT_NONE, flags, -1, 0) != (void *)GUEST_BASE) {
    fprintf(stderr, "guest memory: can't reserve 4 GiB at %#llx, something else is there\n", GUEST_BASE_ADDRESS);
    exit(1);
  }
  for (int q = 0; q < 4; q++) {
    if (mmap(GUEST_BASE + q * GUEST_QUARTER, GUEST_QUARTER, PROT_NONE, MAP_SHARED | MAP_FIXED, flat_file, 0) == MAP_FAILED) {
      perror("guest memory: mapping the flat window");
      exit(1);
    }
  }
  const uint32_t parts[][2] = {{MEM1_START, MEM1_SIZE}, {MEM2_START, MEM2_SIZE}, {LOCKED_CACHE_PHYSICAL, LOCKED_CACHE_SIZE}};
  for (int i = 0; i < 3; i++) {
    if (protect_everywhere(parts[i][0], parts[i][1], PROT_READ | PROT_WRITE)) {
      perror("guest memory");
      exit(1);
    }
  }
  mem1 = GUEST_BASE + MEM1_START;
  mem2 = GUEST_BASE + MEM2_START;
}

#if defined(__aarch64__)
// The hardware by fault (flat window): the host load or store that touched the hardware
// block is decoded and done through hw_read or hw_write, then the thread goes on after it.
// Translated code reaches the window with single loads and stores of its own size
// (volatile, cpu.h), so the integer forms are all that's met: unsigned offset, unscaled,
// pre- and post-index, and register offset. A guest value is big-endian in the window, so
// a load gets the bytes the hardware's value has in memory, and a store gives them.
int guest_mmio_decode(uint32_t word, GuestMmioAccess *access) {
  memset(access, 0, sizeof *access);
  if ((word & 0x3b000000u) != 0x38000000u && (word & 0x3b000000u) != 0x39000000u) return 0;  // Not a load/store register.
  if (word & (1u << 26)) return 0;  // SIMD and floating point: not used for the window.
  uint32_t size = word >> 30, opc = (word >> 22) & 3;
  access->bytes = 1 << size;
  access->rt = word & 31;
  access->rn = (word >> 5) & 31;
  if (opc == 0) access->load = 0;
  else if (opc == 1) access->load = 1;
  else if (size == 3 || (size == 2 && opc == 3)) return 0;  // PRFM, or no such form.
  else if (opc == 2 && size == 2) { access->load = 1; access->sign = 1; access->wide = 1; }  // LDRSW
  else { access->load = 1; access->sign = 1; access->wide = opc == 2; }  // LDRSB/LDRSH to X (2) or W (3).
  if (!access->sign) access->wide = size == 3;
  if (word & (1u << 24)) {  // Unsigned offset, scaled.
    access->offset = (int64_t)((word >> 10) & 0xfff) << size;
    return 1;
  }
  if (word & (1u << 21)) {  // Register offset.
    if (((word >> 10) & 3) != 2) return 0;
    access->index = 1;
    access->rm = (word >> 16) & 31;
    access->extend = (word >> 13) & 7;
    access->shift = (word >> 12) & 1 ? size : 0;
    if (access->extend != 2 && access->extend != 3 && access->extend != 6 && access->extend != 7) return 0;
    return 1;
  }
  int64_t imm9 = (int64_t)((word >> 12) & 0x1ff);
  if (imm9 & 0x100) imm9 -= 0x200;
  switch ((word >> 10) & 3) {
    case 0: access->offset = imm9; return 1;                      // Unscaled (LDUR, STUR).
    case 1: access->offset = imm9; access->post = 1; return 1;    // Post-index.
    case 3: access->offset = imm9; access->pre = 1; return 1;     // Pre-index.
    default: return 0;                                            // Unprivileged forms: not ours.
  }
}

#ifdef __APPLE__
static uint64_t *register_slot(ucontext_t *thread, int n) {
  return n == 31 ? (uint64_t *)&thread->uc_mcontext->__ss.__sp : n == 30 ? (uint64_t *)&thread->uc_mcontext->__ss.__lr
       : n == 29 ? (uint64_t *)&thread->uc_mcontext->__ss.__fp : (uint64_t *)&thread->uc_mcontext->__ss.__x[n];
}
static uint64_t *program_counter(ucontext_t *thread) { return (uint64_t *)&thread->uc_mcontext->__ss.__pc; }
#else
static uint64_t *register_slot(ucontext_t *thread, int n) {
  return n == 31 ? (uint64_t *)&thread->uc_mcontext.sp : (uint64_t *)&thread->uc_mcontext.regs[n];
}
static uint64_t *program_counter(ucontext_t *thread) { return (uint64_t *)&thread->uc_mcontext.pc; }
#endif

uint64_t guest_mmio_bytes_loaded(uint32_t address, int bytes) {
  switch (bytes) {
    case 1: return hw_read(address, 1) & 0xff;
    case 2: return __builtin_bswap16((uint16_t)hw_read(address, 2));
    case 4: return __builtin_bswap32(hw_read(address, 4));
    default: return __builtin_bswap64((uint64_t)hw_read(address, 4) << 32 | hw_read(address + 4, 4));  // As rd64 reads it.
  }
}

void guest_mmio_bytes_stored(uint32_t address, uint64_t raw, int bytes) {
  switch (bytes) {
    case 1: hw_write(address, (uint32_t)raw & 0xff, 1); break;
    case 2: hw_write(address, __builtin_bswap16((uint16_t)raw), 2); break;
    case 4: hw_write(address, __builtin_bswap32((uint32_t)raw), 4); break;
    default: {
      uint64_t value = __builtin_bswap64(raw);
      hw_write(address, (uint32_t)(value >> 32), 4);
      hw_write(address + 4, (uint32_t)value, 4);
    }
  }
}

// Does one decoded load or store at host address `at` on a register file (31 = sp), as the
// faulting instruction would have. 0 if the instruction isn't one or isn't the access at `at`.
int guest_mmio_apply(uint32_t word, uint64_t registers[32], uintptr_t at) {
  GuestMmioAccess access;
  if (!guest_mmio_decode(word, &access)) return 0;
  uint64_t base = registers[access.rn], address = base;
  if (access.index) {
    uint64_t index = access.rm == 31 ? 0 : registers[access.rm];  // Register 31 is zero as an index.
    if (access.extend == 2) index = (uint32_t)index;                         // UXTW
    else if (access.extend == 6) index = (uint64_t)(int64_t)(int32_t)index;  // SXTW
    address += index << access.shift;
  } else if (!access.post) {
    address += (uint64_t)access.offset;
  }
  if (address != at && !(access.bytes == 8 && address + 4 == at)) return 0;
  uint32_t guest = (uint32_t)(address - (uint64_t)(uintptr_t)GUEST_BASE);
  if (!guest_flat) guest |= 0xc0000000u;  // (kirbyyoshicpu) the masked window: the hardware as the game addresses it
  if (access.load) {
    uint64_t raw = guest_mmio_bytes_loaded(guest, access.bytes);
    if (access.sign) raw = (uint64_t)(access.bytes == 1 ? (int64_t)(int8_t)raw : access.bytes == 2 ? (int64_t)(int16_t)raw : (int64_t)(int32_t)raw);
    if (!access.wide) raw = (uint32_t)raw;
    if (access.rt != 31) registers[access.rt] = raw;  // Register 31 is the zero register here.
  } else {
    guest_mmio_bytes_stored(guest, access.rt == 31 ? 0 : registers[access.rt], access.bytes);
  }
  if (access.pre || access.post) registers[access.rn] = base + (uint64_t)access.offset;
  return 1;
}

// (kirbyyoshicpu) The yoshi verify log: each host instruction that reached the hardware unchecked, once, with the
// title function it is in (dladdr: not meant for a signal handler, but this is a verify run, and the faulting thread
// is guest code that holds no lock of the loader's). WII_YOSHI_HW_FUNCS takes the s_XXXXXXXX names it prints.
enum { YOSHI_SEEN = 1024 };
static uint64_t yoshi_seen[YOSHI_SEEN];
static _Atomic unsigned yoshi_seen_count;
static void yoshi_note(uint64_t pc, uintptr_t at) {
  unsigned n = atomic_load(&yoshi_seen_count);
  for (unsigned i = 0; i < n && i < YOSHI_SEEN; i++)
    if (yoshi_seen[i] == pc) return;
  unsigned slot = atomic_fetch_add(&yoshi_seen_count, 1);
  if (slot < YOSHI_SEEN) yoshi_seen[slot] = pc;
  Dl_info where = {0};
  const char *name = dladdr((void *)(uintptr_t)pc, &where) && where.dli_sname ? where.dli_sname : "?";
  char line[256];
  // The offset in the title (atos -o title.dylib -l 0 <offset>): an inlined leaf (si_) is named by its caller here,
  // and the leaf is what WII_YOSHI_HW_FUNCS must list.
  unsigned long long offset = where.dli_fbase ? (unsigned long long)(pc - (uint64_t)(uintptr_t)where.dli_fbase) : 0;
  int k = snprintf(line, sizeof line, "yoshi-mmio %08x at %#llx in %s (offset %#llx)\n",
                   (uint32_t)(at - (uintptr_t)GUEST_BASE) | 0xc0000000u, (unsigned long long)pc, name, offset);
  if (k > 0 && write(2, line, (size_t)k) < 0) {}
}

static int mmio_log = -1;
static int do_mmio(ucontext_t *thread, uintptr_t at) {
  uint64_t *pc = program_counter(thread), registers[32];
  for (int n = 0; n < 32; n++) registers[n] = *register_slot(thread, n);
  if (!guest_mmio_apply(*(const uint32_t *)(uintptr_t)*pc, registers, at)) return 0;
  for (int n = 0; n < 32; n++) *register_slot(thread, n) = registers[n];
  *pc += 4;
  atomic_fetch_add_explicit(&mmio_faults, 1, memory_order_relaxed);
  if (guest_yoshi_mem && !guest_flat) yoshi_note(*pc - 4, at);
  if (mmio_log < 0) mmio_log = getenv("WII_RECOMP_MMIO_LOG") != 0;
  if (mmio_log) {  // WII_RECOMP_MMIO_LOG: each access, so a hot one can be found and given a checked form.
    uint32_t guest = (uint32_t)(at - (uintptr_t)GUEST_BASE);
    char line[] = "mmio 00000000 at 0x0000000000000000\n";
    for (int i = 0; i < 8; i++) line[12 - i] = "0123456789abcdef"[(guest >> (i * 4)) & 15];
    write_hex(line + 19, *pc - 4);
    if (write(2, line, sizeof line - 1) < 0) {}
  }
  return 1;
}
#endif

enum { OPENED_KEPT = 64 };
static uint32_t opened[OPENED_KEPT];  // Guest addresses of opened pages, in the order they were opened.
static atomic_uint opened_count;
static unsigned reported;
static struct sigaction before_segv, before_bus;
static uintptr_t page_size;
static int log_faults;
static int yoshi_strict;  // WII_YOSHI_STRICT=1 (kirbyyoshicpu)

static void write_hex(char *to, uint64_t value) {
  for (int i = 0; i < 16; i++) to[15 - i] = "0123456789abcdef"[(value >> (i * 4)) & 15];
}

// Says where a real crash happened, as a signal handler may, before passing it on.
static void say_crash(siginfo_t *info, void *context) {
  char line[] = "crash: a fault at 0x0000000000000000, instruction 0x0000000000000000, handler 0x0000000000000000\n";
  uint64_t pc = 0;
#if defined(__APPLE__) && defined(__x86_64__)
  pc = ((ucontext_t *)context)->uc_mcontext->__ss.__rip;
#elif defined(__APPLE__) && defined(__aarch64__)
  pc = ((ucontext_t *)context)->uc_mcontext->__ss.__pc;
#elif defined(__linux__) && defined(__x86_64__)
  pc = (uint64_t)((ucontext_t *)context)->uc_mcontext.gregs[REG_RIP];
#elif defined(__linux__) && defined(__aarch64__)
  pc = ((ucontext_t *)context)->uc_mcontext.pc;
#endif
  write_hex(line + 20, (uint64_t)(uintptr_t)info->si_addr);
  write_hex(line + 52, pc);
  write_hex(line + 80, (uint64_t)(uintptr_t)say_crash);  // Where this program is loaded, to look the instruction up.
  if (write(2, line, sizeof line - 1) < 0) {}
  // Which library and function. dladdr isn't meant for signal handlers, but the program
  // is stopping anyway, and this names the place.
  Dl_info where;
  if (dladdr((void *)(uintptr_t)pc, &where) && where.dli_fname) {
    char offset[17] = {0};
    write_hex(offset, pc - (uint64_t)(uintptr_t)where.dli_fbase);
    const char *parts[] = {"crash: in ", where.dli_fname, " at offset 0x", offset, ", ", where.dli_sname ? where.dli_sname : "?", "\n"};
    for (int i = 0; i < 7; i++) if (write(2, parts[i], strlen(parts[i])) < 0) {}
  }
}

static void pass_on(int signal, siginfo_t *info, void *context) {
  say_crash(info, context);
  struct sigaction *before = signal == SIGBUS ? &before_bus : &before_segv;
  if (before->sa_flags & SA_SIGINFO && before->sa_sigaction) {
    before->sa_sigaction(signal, info, context);
  } else if (before->sa_handler != SIG_IGN && before->sa_handler != SIG_DFL && before->sa_handler) {
    before->sa_handler(signal);
  } else {
    // The default action: let the access fault again with nothing in the way.
    sigaction(signal, before, 0);
  }
}

static void on_fault(int signal, siginfo_t *info, void *context) {
  uintptr_t at = (uintptr_t)info->si_addr, base = (uintptr_t)GUEST_BASE;
  if (at < base || at >= base + (guest_flat ? GUEST_FLAT_WINDOW : GUEST_WINDOW) + GUEST_GUARD) {
    pass_on(signal, info, context);
    return;
  }
  if (guest_flat && at - base >= GUEST_FLAT_WINDOW) {  // Past the window's end (an access across 0xffffffff): a crash, not a watched page.
    pass_on(signal, info, context);
    return;
  }
  uint64_t physical = guest_flat ? (at - base) & (GUEST_QUARTER - 1) : at - base;
  if (watch_fault(physical)) return;
  if (guest_yoshi_mem && !guest_flat && ((uint32_t)physical & 0x38000000u) == 0x08000000u) {
    // (kirbyyoshicpu) an unchecked access the translation's rules missed: done here (verify), never a guard page
#if defined(__aarch64__)
    if (!yoshi_strict && do_mmio(context, at)) return;
#endif
    pass_on(signal, info, context);
    return;
  }
  if (guest_flat && at - base < GUEST_FLAT_WINDOW && ((uint32_t)physical & 0x38000000u) == 0x08000000u) {
#if defined(__aarch64__)
    if (do_mmio(context, at)) return;
#endif
    pass_on(signal, info, context);  // The hardware with something the handler can't decode: a real crash.
    return;
  }
  uintptr_t page = at & ~(page_size - 1);
  if (guest_flat ? (at - base >= GUEST_FLAT_WINDOW || protect_everywhere((uint32_t)physical & ~(uint32_t)(page_size - 1), page_size, PROT_READ | PROT_WRITE))
                 : mprotect((void *)page, page_size, PROT_READ | PROT_WRITE)) {
    pass_on(signal, info, context);
    return;
  }
  if (log_faults) {  // WII_RECOMP_GUARD_LOG: each page as it opens, written as a signal handler may.
    char line[40] = "guard page opened at 0x00000000\n";
    uint32_t guest = (uint32_t)(at - base);
    for (int i = 0; i < 8; i++) line[30 - i] = "0123456789abcdef"[(guest >> (i * 4)) & 15];
    if (write(2, line, 32) < 0) {}
  }
  unsigned slot = atomic_fetch_add(&opened_count, 1);
  if (slot < OPENED_KEPT) opened[slot] = (uint32_t)(at - base);
}

// (kirbyyoshicpu) Is every page of the window's hardware block closed (no read, no write)? The masked window only.
#if defined(__APPLE__)
int guest_hardware_block_closed(void) {
  mach_vm_address_t at = (mach_vm_address_t)(uintptr_t)(GUEST_BASE + 0x08000000u);
  const mach_vm_address_t end = at + 0x08000000u;
  while (at < end) {
    mach_vm_address_t region = at;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    kern_return_t kr = mach_vm_region(mach_task_self(), &region, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info,
                                      &count, &object);
    if (kr == KERN_INVALID_ADDRESS) return 1;  // Nothing mapped from here on.
    if (kr != KERN_SUCCESS) return 0;
    if (region >= end) return 1;
    if (info.protection & (VM_PROT_READ | VM_PROT_WRITE)) return 0;
    at = region + size;
  }
  return 1;
}
#elif defined(__linux__)
int guest_hardware_block_closed(void) {
  uintptr_t lo = (uintptr_t)(GUEST_BASE + 0x08000000u), hi = lo + 0x08000000u;
  FILE *maps = fopen("/proc/self/maps", "r");
  if (!maps) return 0;
  char line[512];
  int closed = 1;
  while (fgets(line, sizeof line, maps)) {
    unsigned long a, b;
    char prot[5] = {0};
    if (sscanf(line, "%lx-%lx %4s", &a, &b, prot) != 3) continue;
    if (b > lo && a < hi && (prot[0] == 'r' || prot[1] == 'w')) closed = 0;
  }
  fclose(maps);
  return closed;
}
#else
int guest_hardware_block_closed(void) { return 0; }
#endif

void guest_yoshi_check(void) {
  if (!guest_yoshi_mem) return;
  if (guest_flat || !guest_hardware_block_closed()) {
    fprintf(stderr, "stop: this title was translated with WII_CPU_MODEL=yoshi (unchecked accesses), and the window's "
            "hardware block 0x08000000-0x0fffffff is %s: a missed hardware access would be plain memory\n",
            guest_flat ? "the flat window's" : "not closed");
    exit(11);
  }
  fprintf(stderr, "yoshi: the window's hardware block is closed (a missed hardware access faults)\n");
}

void guest_memory_init(void) {
#if !defined(__aarch64__)
  if (guest_flat) {
    fprintf(stderr, "stop: this title was translated for the flat memory window, which needs an arm64 processor\n");
    exit(10);
  }
#endif
  if (guest_flat) reserve_flat();
  else guest_memory_reserve();
  guest_yoshi_check();
  yoshi_strict = getenv("WII_YOSHI_STRICT") && !strcmp(getenv("WII_YOSHI_STRICT"), "1");
  page_size = (uintptr_t)sysconf(_SC_PAGESIZE);
  log_faults = getenv("WII_RECOMP_GUARD_LOG") != 0;
  watch_start((unsigned long)page_size);
  struct sigaction action;
  memset(&action, 0, sizeof action);
  action.sa_sigaction = on_fault;
  action.sa_flags = SA_SIGINFO | SA_NODEFER;
  sigemptyset(&action.sa_mask);
  sigaction(SIGSEGV, &action, &before_segv);
  sigaction(SIGBUS, &action, &before_bus);  // macOS reports a protected page as SIGBUS.
}

void guest_memory_open_virtual(void) {
  if (protect_everywhere(VIRTUAL_MEMORY, VIRTUAL_MEMORY_SIZE, PROT_READ | PROT_WRITE)) perror("guest memory: the virtual memory window");
}

void guest_memory_report(void) {
  unsigned count = atomic_load(&opened_count);
  while (reported < count && reported < OPENED_KEPT) gap_hit("cpu.dsi_isi", opened[reported++]);
  if (count > OPENED_KEPT && reported == OPENED_KEPT) {
    gap_hit("limit.guard_pages_opened", count);
    reported++;
  }
}
#endif

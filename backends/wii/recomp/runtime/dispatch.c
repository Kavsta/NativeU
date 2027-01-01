// Finds the code for a guest address. Translated code runs directly. Anything else, such
// as a module loaded at run time, runs under the interpreter.
#include <stdio.h>
#include <stdlib.h>

#include "cpu.h"
#include "apploader.h"
#include "console.h"
#include "dispatch.h"
#include "interp.h"
#include "modules.h"
#include "profile.h"
#include "title.h"

void unimplemented(uint32_t address, const char *name) {
  fprintf(stderr, "stop: %s at %08x, return address %08x\n", name, address, cpu.lr);
  exit(3);
}

// Indirect calls are frequent, so every code address gets a direct slot.
#define CODE_START 0x80000000u
#define CODE_WORDS 0x600000u
static void (*code_slots[CODE_WORDS])(void);
// For a slot a module's function filled: the module's number plus one. Games load one
// module over another at the same address (Mario Party 9's minigame and its instructions
// screen), and a slot left from the module that was there before would run its code.
static uint16_t slot_module[CODE_WORDS];

// Modules can also be linked in MEM2. Keep MEM1's direct table and allocate MEM2
// a page at a time: an empty 64 MiB bank must not cost another full dispatch table.
#define CODE_MEM2_START 0x90000000u
#define MEM2_WORDS (0x04000000u / 4)
#define PAGE_WORD_BITS 10
#define PAGE_WORDS (1u << PAGE_WORD_BITS)
typedef struct {
  GuestFunction run[PAGE_WORDS];
  uint16_t module[PAGE_WORDS];
} CodePage;
static CodePage *mem2_slots[MEM2_WORDS / PAGE_WORDS];

static GuestFunction *code_slot(uint32_t address, uint16_t **module, int create) {
  if (address & 3) return 0;
  uint32_t word = (address - CODE_START) >> 2;
  if (word < CODE_WORDS) {
    *module = &slot_module[word];
    return &code_slots[word];
  }
  word = (address - CODE_MEM2_START) >> 2;
  if (word >= MEM2_WORDS) return 0;
  CodePage **page = &mem2_slots[word >> PAGE_WORD_BITS];
  if (!*page && create) {
    *page = calloc(1, sizeof **page);
    if (!*page) { fprintf(stderr, "stop: no room for MEM2 dispatch page\n"); exit(4); }
  }
  if (!*page) return 0;
  unsigned at = word & (PAGE_WORDS - 1);
  *module = &(*page)->module[at];
  return &(*page)->run[at];
}

void fill_code_slots(void) {
  for (int i = 0; i < title->function_count; i++) {
    uint16_t *module;
    GuestFunction *slot = code_slot(title->functions[i].address, &module, 1);
    if (slot) { *slot = title->functions[i].run; *module = 0; }
  }
}

static GuestFunction search_table(uint32_t address) {
  int low = 0, high = title->function_count - 1;
  while (low <= high) {
    int middle = (low + high) / 2;
    uint32_t found = title->functions[middle].address;
    if (found == address) return title->functions[middle].run;
    if (found < address) low = middle + 1; else high = middle - 1;
  }
  return 0;
}

GuestFunction translated_at(uint32_t address) {
  uint16_t *module;
  GuestFunction *slot = code_slot(address, &module, 0);
  if (slot && *slot && (!*module || modules_still_bound(*module - 1))) return *slot;
  return search_table(address);
}

// Addresses seen so far. If this ever fills, logging stops and the game runs on.
#define LOG_SLOTS (1u << 16)
static uint32_t logged[LOG_SLOTS];
static uint32_t logged_count;

static void log_once(uint32_t address) {
  uint32_t at = (address >> 2) * 2654435761u >> 16;
  while (logged[at]) {
    if (logged[at] == address) return;
    at = (at + 1) & (LOG_SLOTS - 1);
  }
  if (logged_count >= LOG_SLOTS - 1) return;
  logged_count++;
  logged[at] = address;
  fprintf(stderr, "interpreting %08x (return address %08x)\n", address, cpu.lr);
  // Kept for the translator, which treats each one as a function start next time: in the
  // title's own folder (profile.h), unless WII_RECOMP_DISCOVERED names one file.
  static FILE *discovered;
  static int opened;
  if (!opened) {
    opened = 1;
    char path[4096];
    const char *chosen = getenv("WII_RECOMP_DISCOVERED");
    if (!chosen && title_data_path("discovered.txt", path, sizeof path)) chosen = path;
    if (chosen) discovered = fopen(chosen, "a");
  }
  if (discovered) {
    fprintf(discovered, "%08x\n", address);
    fflush(discovered);
  }
}

void dispatch_register(uint32_t address, GuestFunction run) {
  uint16_t *module;
  GuestFunction *slot = code_slot(address, &module, 1);
  if (!slot) {
    fprintf(stderr, "stop: a module's code at %08x is outside aligned Wii memory\n", address);
    exit(4);
  }
  *slot = run;
  *module = 0;
}

void dispatch_register_module(uint32_t address, GuestFunction run, int module) {
  dispatch_register(address, run);
  uint16_t *owner;
  code_slot(address, &owner, 0);
  *owner = (uint16_t)(module + 1);
}

void dispatch_forget_module(uint32_t address, int module) {
  uint16_t *owner;
  GuestFunction *slot = code_slot(address, &owner, 0);
  if (slot && *owner == module + 1) *slot = 0, *owner = 0;
}

// RSO linkers use absolute jump stubs when a relative branch cannot reach the
// imported function (e.g. from MEM2 to MEM1). Accept only these exact instruction
// sequences, and re-read them on each call so an unlinked/reused stub is not cached.
uint32_t dispatch_trampoline_target(uint32_t address) {
  if ((address & 3) || !((address - CODE_START <= 0x01800000u - 24) ||
                        (address - CODE_MEM2_START <= 0x04000000u - 24))) return 0;
  uint32_t at = address;
  int saved = rd32(at) == 0x91810004u;  // stw r12,4(r1)
  if (saved) at += 4;
  uint32_t high = rd32(at), low = rd32(at + 4);
  if ((high & 0xffff0000u) != 0x3d800000u ||  // lis r12,high
      (low & 0xffff0000u) != 0x398c0000u ||  // addi r12,r12,low
      rd32(at + 8) != 0x7d8903a6u) return 0;  // mtctr r12
  at += 12;
  if (saved) {
    if (rd32(at) != 0x81810004u) return 0;  // lwz r12,4(r1)
    at += 4;
  }
  if (rd32(at) != 0x4e800420u) return 0;  // bctr, leaves LR alone
  return ((high & 0xffffu) << 16) + (uint32_t)(int32_t)(int16_t)low;
}

static int run_native_trampoline(uint32_t address) {
  if (!dispatch_trampoline_target(address)) return 0;
  POLL();
  // An interrupt may have linked or unlinked code. Resolve again after the poll.
  uint32_t target = dispatch_trampoline_target(address);
  GuestFunction run = target ? translated_at(target) : 0;
  if (!run) return 0;
  if (rd32(address) == 0x91810004u) {
    // Preserve even the scratch store: the caller may read it after returning.
    wr32s(cpu.r[1] + 4, cpu.r[12]);
    cpu.r[12] = target;
    cpu.ctr = cpu.r[12];
    cpu.r[12] = rd32s(cpu.r[1] + 4);
  } else {
    cpu.r[12] = target;
    cpu.ctr = target;
  }
  run();
  return 1;
}

static __attribute__((noinline)) void run_untranslated(uint32_t address) {
  // Code reached with address translation off, as by the rfi into real mode that the
  // GameCube SDK's memory-mapping set-up makes: with flat memory, a physical address
  // holds the same code as its cached address in MEM1 or MEM2. Low memory isn't code, so
  // a call through a null pointer still stops below.
  if (((address >> 28 == 0 && address >= 0x3100u) || address >> 28 == 1) && host(address | 0x80000000u)) {
    dispatch(address | 0x80000000u);
    return;
  }
  if (run_native_trampoline(address)) return;
  // A module the program just linked, or a disc's apploader, translated ahead of time.
  if (modules_bind(address) || apploader_bind(address)) {
    GuestFunction run = translated_at(address);
    if (run) {
      run();
      return;
    }
  }
  console_hand_over(address);  // The Wii Menu starting the disc's game.
  if (getenv("WII_RECOMP_NATIVE_ONLY")) {
    fprintf(stderr, "stop: no native code at %08x (return address %08x), and the interpreter is off\n", address, cpu.lr);
    exit(4);
  }
  log_once(address);
  interpret(address);
}

void dispatch(uint32_t address) {
  uint16_t *module;
  GuestFunction *slot = code_slot(address, &module, 0);
  if (slot && *slot) {
    if (!*module || modules_still_bound(*module - 1)) {
      (*slot)();
      return;
    }
  }
  GuestFunction run = search_table(address);
  if (run) {
    run();
    return;
  }
  run_untranslated(address);
}

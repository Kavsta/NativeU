// Loads a title's native code. The console is one program; each title's translated code
// is a library beside it or inside its disc image, and it only runs on the console it
// was built for, with the program it was translated from.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#undef interface
#define RTLD_NOW 0
#define RTLD_LOCAL 0
static void *dlopen(const char *path, int mode) { (void)mode; return LoadLibraryA(path); }
static void *dlsym(void *library, const char *name) { return (void *)GetProcAddress(library, name); }
static const char *dlerror(void) {
  static char text[64];
  snprintf(text, sizeof text, "Windows error %lu", GetLastError());
  return text;
}
#else
#include <dlfcn.h>
#endif

#include "hardware.h"
#include "title.h"

const Title *title;
int gx_fifo_defers_interrupts;  // Read by gx_fifo.c.
int title_counts_work;
#define CHARGES_SYMBOL "wii_recomp_title_charges"  // In a library whose code counts its cycles (emit.py).
#define DEFER_SYMBOL "wii_recomp_title_defers_interrupts"  // Interrupts wait for the next check (gx_fifo.c).
#define FLAT_SYMBOL "wii_recomp_title_flat"  // In a library whose code uses the flat window (guest_memory.h).
#define YOSHI_SYMBOL "wii_recomp_title_yoshi_mem"  // WII_CPU_MODEL=yoshi: unchecked accesses (guest_memory.h).

uint64_t title_check(const uint8_t *data, unsigned long length) {
  uint64_t value = 0xcbf29ce484222325ull;
  for (unsigned long i = 0; i < length; i++) value = (value ^ data[i]) * 0x100000001b3ull;
  return value;
}

static const Title *open_library(const char *path, void **opened) {
  void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!library) {
    fprintf(stderr, "stop: can't load the title's native code: %s\n", dlerror());
    exit(10);
  }
  const Title *found = dlsym(library, TITLE_SYMBOL);
  if (!found) {
    fprintf(stderr, "stop: %s isn't a title's native code\n", path);
    exit(10);
  }
  if (found->interface != TITLE_INTERFACE) {
    fprintf(stderr, "stop: %s was built for another version of the console (%016llx, this is %016llx); build it again\n", path,
            (unsigned long long)found->interface, (unsigned long long)TITLE_INTERFACE);
    exit(10);
  }
  if (opened) *opened = library;
  return found;
}

const Title *title_open(const char *path) { return open_library(path, 0); }

static void *title_library;
// (kirbysmooth) A symbol of the running title's library, or 0 (entry-hook pointers: swhd_ppc.h).
void *title_symbol(const char *name) { return title_library ? dlsym(title_library, name) : 0; }

void title_load(const char *path) {
  void *library;
  title = open_library(path, &library);
  title_library = library;
  title_counts_work = dlsym(library, CHARGES_SYMBOL) != 0;
  guest_flat = dlsym(library, FLAT_SYMBOL) != 0;
  guest_yoshi_mem = dlsym(library, YOSHI_SYMBOL) != 0;
  const int *crb_at = dlsym(library, "wii_recomp_title_cpu_crb_at");  // (kirbyyoshicpu) the title's Cpu layout
#ifdef WII_CPU_LAYOUT_YOSHI
  if (!crb_at) {
    fprintf(stderr, "stop: this console has the Cpu layout WII_CPU_LAYOUT_YOSHI and the title doesn't say its own\n");
    exit(10);
  }
#endif
  if (crb_at && *crb_at != (int)offsetof(Cpu, crb)) {
    fprintf(stderr, "stop: the title's Cpu layout (crb at %d) isn't this console's (%d): build both with or without "
            "WII_CPU_LAYOUT_YOSHI\n", *crb_at, (int)offsetof(Cpu, crb));
    exit(10);
  }
  if (guest_yoshi_mem) fprintf(stderr, "yoshi: memory model on (unchecked accesses where the translation shows no hardware)\n");
  gx_fifo_defers_interrupts = dlsym(library, DEFER_SYMBOL) != 0;
  fprintf(stderr, "title %08x-%08x: %d native functions%s%s\n", title->title_high, title->title_low, title->function_count,
          title_counts_work ? ", which count their work" : "", guest_flat ? ", flat memory window" : "");
}

void title_verify_program(const uint8_t *data, unsigned long length) {
  uint64_t check = title_check(data, length);
  if (check != title->program_check) {
    fprintf(stderr, "stop: the program isn't the one this native code was translated from (%016llx, expected %016llx)\n",
            (unsigned long long)check, (unsigned long long)title->program_check);
    exit(10);
  }
}

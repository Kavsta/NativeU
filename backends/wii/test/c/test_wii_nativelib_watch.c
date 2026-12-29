// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// The Wii native-function library's memory and string rows (swhd/wii_nativelib.h, batch mem1) on the runtime's real
// memory (guest_memory.c, memory_watch.c): a host block copy into a watched page, or out of a held one, does what the
// translation's single stores and loads do there (the page faults, is opened or filled, and the access is done
// again), and a body never opens a guard page. Run by test_recomp_wii_nativelib.py.
#include <stdio.h>
#include <string.h>

#include "swhd/swhd_ppc.h"
#include "swhd/wii_nativelib.h"
#include "memory_watch.h"

Cpu cpu;
GxPipe gx_pipe;
int gx_efb_pokes_waiting;
uint32_t hw_read(uint32_t a, int b) { (void)a; (void)b; return 0; }
void hw_write(uint32_t a, uint32_t v, int b) { (void)a; (void)v; (void)b; }
static int gaps;
void gap_hit(const char* id, uint32_t detail) { (void)id; (void)detail; gaps++; }

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define HELD 0x80400000u
#define HELD_BYTES 0x10000u
static int resolves;
static void fill_held(uint32_t physical) {
  (void)physical;
  resolves++;
  watch_release(HELD, HELD_BYTES);
  memset(host(HELD), 0x5a, HELD_BYTES);
}
static Cpu regs(uint32_t r3, uint32_t r4, uint32_t r5) {
  Cpu c; memset(&c, 0, sizeof c);
  c.r[1] = 0x80300000u; c.r[3] = r3; c.r[4] = r4; c.r[5] = r5;
  return c;
}

// The watch's count of a range after `how` wrote it: 0 the translation's stores (st8), 1 the row
static uint64_t written(int fill, uint32_t to, uint32_t from, uint32_t n, int how) {
  watch_next_frame(); watch_next_frame();  // never "busy": two frames without a write between
  uint64_t before = watch_range(to, n), read_before = watch_range(from, n);
  CHECK(before != WATCH_NONE && read_before != WATCH_NONE, "watched");
  if (how == 0) for (uint32_t i = 0; i < n; i++) st8(to + i, fill ? 0x77 : ld8(from + i));
  else {
    Cpu c = regs(to, fill ? 0x77 : from, n);
    CHECK((fill ? nl_c_memset(&c) : nl_c_memmove(&c)) == 1, "the body took it");
  }
  CHECK(watch_count(from, n) == read_before, "a read leaves a watched page alone");
  CHECK(watch_count(to, n) == WATCH_NONE, "a written page is no longer watched");
  return watch_range(to, n) - before;
}

int main(void) {
  guest_memory_init();
  static const uint32_t sizes[] = {1, 24, 64, 100, 5000, 0x9000, 0x10000};
  const uint32_t from = 0x90100000u, to = 0x80500010u, to2 = 0x80600010u;
  for (uint32_t i = 0; i < 0x10000u; i++) st8(from + i, (uint8_t)(i * 7 + (i >> 8)));
  for (int fill = 0; fill < 2; fill++)
    for (unsigned k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
      const uint32_t n = sizes[k];
      const uint64_t game = written(fill, to, from, n, 0), row = written(fill, to2, from, n, 1);
      CHECK(game && game == row, "%s of %u: the pages' counts go up by %llu, the translation's stores by %llu",
            fill ? "memset" : "memmove", n, (unsigned long long)row, (unsigned long long)game);
      CHECK(!memcmp(host(to), host(to2), n), "the same bytes");
    }

  // A held range is filled by the first access, a body's too: from it, into it, and by the string rows.
  watch_set_resolver(fill_held);
  CHECK(watch_hold(HELD, HELD_BYTES), "held");
  Cpu c = regs(to, HELD + 0x3FF0u, 0x5000);
  CHECK(nl_c_memmove(&c) == 1 && resolves == 1 && ld8(to) == 0x5a && ld8(to + 0x4FFF) == 0x5a, "copied out of a held range");
  watch_hold(HELD, HELD_BYTES);
  c = regs(HELD + 0x100u, from, 40);
  CHECK(nl_c_memmove(&c) == 1 && resolves == 2 && ld8(HELD + 0xFF) == 0x5a && !memcmp(host(HELD + 0x100u), host(from), 40) &&
        ld8(HELD + 0x100u + 40) == 0x5a, "copied into a held range");
  watch_hold(HELD, HELD_BYTES);
  c = regs(HELD + 0x200u, 0, 0x4000);
  CHECK(nl_c_memset(&c) == 1 && resolves == 3 && ld8(HELD + 0x1FF) == 0x5a && ld8(HELD + 0x200u) == 0 && ld8(HELD + 0x4200u) == 0x5a, "filled a held range");
  // A string that ends at the held range's edge leaves it held; one that runs on fills it.
  memset(host(HELD - 32), 'a', 32); st8(HELD - 1, 0);
  st8(to + 31, 0); memset(host(to), 'a', 31);
  watch_hold(HELD, HELD_BYTES);
  for (uint32_t at = 32; at; at--) {
    c = regs(HELD - at, 0, 0);
    CHECK(nl_c_strlen(&c) == 1 && c.r[3] == at - 1 && resolves == 3, "strlen up to a held page");
    c = regs(HELD - at, to + 32 - at, 0);
    CHECK(nl_c_strcmp(&c) == 1 && c.r[3] == 0 && resolves == 3, "strcmp up to a held page");
    c = regs(to + 32 - at, HELD - at, at + 9);
    CHECK(nl_c_strncmp(&c) == 1 && c.r[3] == 0 && resolves == 3, "strncmp up to a held page");
  }
  CHECK(watch_held(HELD, HELD_BYTES), "still held");
  st8(HELD - 1, 'a');
  c = regs(HELD - 3, from, 0);
  st8(from, 'a'); st8(from + 1, 'a'); st8(from + 2, 'a'); st8(from + 3, 0);
  CHECK(nl_c_strcmp(&c) == 1 && resolves == 4 && c.r[3] == 0x5a, "strcmp into a held page");
  watch_set_resolver(0);

  // Past a memory's end there are guard pages: a body hands back and opens none.
  memset(host(0x817FFF00u), 'x', 0x100); memset(host(0x93FFFF00u), 'x', 0x100);
  static const uint32_t ends[] = {0x81800000u, 0x94000000u};
  for (int e = 0; e < 2; e++) {
    const uint32_t end = ends[e];
    c = regs(end - 16, from, 16); CHECK(nl_c_memmove(&c) == 1, "the last bytes");
    c = regs(end - 16, from, 17); CHECK(nl_c_memmove(&c) == 0, "one past");
    c = regs(from, end - 100, 101); CHECK(nl_c_memmove(&c) == 0, "one past (source)");
    c = regs(end - 100, 0, 101); CHECK(nl_c_memset(&c) == 0, "one past (fill)");
    memset(host(end - 64), 'x', 64);
    c = regs(end - 9, 0, 0); CHECK(nl_c_strlen(&c) == 0, "a string that goes past");
    c = regs(end - 9, end - 9, 0); CHECK(nl_c_strcmp(&c) == 0, "two of them");
    c = regs(end - 9, end - 9, 9); CHECK(nl_c_strncmp(&c) == 1 && c.r[3] == 0, "nine bytes that touch the end");
    c = regs(end - 9, end - 9, 10); CHECK(nl_c_strncmp(&c) == 0, "ten");
    st8(end - 1, 0);
    c = regs(end - 9, 0, 0); CHECK(nl_c_strlen(&c) == 1 && c.r[3] == 8, "a string that ends with the memory");
  }
  guest_memory_report();
  CHECK(gaps == 0, "%d guard pages were opened", gaps);
  printf(failures ? "%d failures\n" : "all passed\n", failures);
  return failures != 0;
}

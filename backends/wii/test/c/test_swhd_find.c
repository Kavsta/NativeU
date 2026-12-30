// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// swhd_glue_title.h's function lookup for a site cache's miss (swhd_find): with WII_SWHD_FIND_CACHE (a table by
// address in front of the search) every address gives the same function as the plain binary search, found or not,
// also where many addresses share a slot. Run by test_recomp_swhd.py with and without the option. Synthetic table.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "swhd/swhd_glue.h"

Cpu cpu;
GxPipe gx_pipe;
int gx_efb_pokes_waiting;
int interrupt_budget;
void poll_interrupts(void) {}
void dispatch(uint32_t a) { (void)a; }
void unimplemented(uint32_t a, const char* n) { (void)a; (void)n; }
void trap_taken(uint32_t a) { (void)a; }
uint64_t guest_time_base(void) { return 0; }
uint32_t hw_read(uint32_t a, int b) { (void)a; (void)b; return 0; }
void hw_write(uint32_t a, uint32_t v, int b) { (void)a; (void)v; (void)b; }

// 3000 functions, each entry a distinct (never called) pointer, so a wrong entry shows.
#define COUNT 3000
SwhdEntry table_[COUNT];
#define swhd_table table_
const int swhd_table_count = COUNT;
#include "swhd/swhd_glue_title.h"
#undef swhd_table

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; if (failures < 20) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static PpcFunc reference(uint32_t a) {
  for (int i = 0; i < COUNT; i++)
    if (table_[i].address == a) return table_[i].run;
  return 0;
}

int main(void) {
  // Addresses 4-aligned and spread like a program's functions, some exactly 4 * 8192 apart (one slot each).
  for (int i = 0; i < COUNT; i++) {
    table_[i].address = 0x80004000u + (uint32_t)i * (i % 7 == 0 ? 0x8000u : 0x34u) + (uint32_t)(i % 7 == 0 ? i * 0x8000u : 0);
  }
  // sort by address (the generated table is sorted)
  for (int i = 1; i < COUNT; i++)
    for (int j = i; j > 0 && table_[j - 1].address > table_[j].address; j--) {
      SwhdEntry t = table_[j]; table_[j] = table_[j - 1]; table_[j - 1] = t;
    }
  for (int i = 1; i < COUNT; i++)
    if (table_[i].address == table_[i - 1].address) table_[i].address += 4 * COUNT * 3 + 4 * (uint32_t)i;
  for (int i = 1; i < COUNT; i++)
    for (int j = i; j > 0 && table_[j - 1].address > table_[j].address; j--) {
      SwhdEntry t = table_[j]; table_[j] = table_[j - 1]; table_[j - 1] = t;
    }
  // each entry's run pointer: a distinct fake value (never called), so the lookup's answer names the entry
  for (int i = 0; i < COUNT; i++) table_[i].run = (PpcFunc)(uintptr_t)(0x1000 + 16 * i);
#ifdef WII_SWHD_FIND_PAIRS
  // (kirbyicache) pairs keep a function as its offset from swhd_pair_anchor: near ones (both signs), and every 13th
  // more than 32 bits away (never kept, still found). Address 0 (not a function) looked up while every slot is empty.
  CHECK(swhd_find(0) == 0, "address 0 found in an empty table");
  for (int i = 0; i < COUNT; i++) {
    uintptr_t near = (uintptr_t)swhd_pair_anchor + (uintptr_t)(intptr_t)(16 * (i - COUNT / 2) + 8);
    table_[i].run = (PpcFunc)(i % 13 == 5 ? near + ((uintptr_t)1 << 33) : near);
  }
#endif
  unsigned seed = 12345, looked = 0;
  for (int round = 0; round < 200000; round++) {
    seed = seed * 1103515245u + 12345u;
    uint32_t a;
    if (seed % 3) a = table_[(seed >> 8) % COUNT].address;               // a function
    else if (seed % 5) a = table_[(seed >> 8) % COUNT].address + 4;      // inside one: not found
    else a = table_[(seed >> 8) % COUNT].address + 4u * 8192u;           // a slot neighbour
    PpcFunc got = swhd_find(a), want = reference(a);
    CHECK(got == want, "address %08x: %p, the table says %p", a, (void*)got, (void*)want);
    looked++;
  }
#ifdef WII_SWHD_FIND_PAIRS
  int used = 0;
  for (unsigned i = 0; i < SWHD_FIND_SLOTS; i++) used += swhd_find_pair[i] != 0;
  printf("cache hits possible: %d pair slots in use; ", used);
  CHECK(used > 1000, "only %d slots used", used);
  CHECK(swhd_find(0) == 0, "address 0 found");
#ifdef WII_SWHD_COUNT
  // a second lookup of a kept function is a hit: no search
  for (int i = 0; i < COUNT; i++) {
    if (i % 13 == 5) continue;
    swhd_find(table_[i].address);
    unsigned long searched = swhd_n[SWHD_N_FIND_SEARCH];
    CHECK(swhd_find(table_[i].address) == table_[i].run && swhd_n[SWHD_N_FIND_SEARCH] == searched, "entry %d searched again", i);
  }
#endif
#elif defined(WII_SWHD_FIND_CACHE)
  int used = 0;
  for (unsigned i = 0; i < SWHD_FIND_SLOTS; i++) used += swhd_find_slot[i] != 0;
  printf("cache hits possible: %d slots in use; ", used);
  CHECK(used > 1000, "only %d slots used", used);
#endif
  printf("%u lookups; %s (%d failures)\n", looked, failures ? "FAILED" : "ok", failures);
  return failures != 0;
}

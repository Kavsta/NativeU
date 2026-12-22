// Switch: the guest memory window on Horizon (guest_memory.h's Switch branch).
//
// A Wii needs only 88 MiB behind its 1 GiB window: MEM1 (24 MiB), MEM2 (64 MiB) and the
// locked cache (16 KiB), plus 32 MiB of fake virtual memory in GameCube mode. So unlike the
// Wii U port (svcMapPhysicalMemory, which needs an NSP's system resource), each part is taken
// from the heap and moved into a reserved stretch of the stack region with svcMapMemory, which
// a plain NRO may call. The rest of the window stays unmapped: a stray access is a crash, not
// a zero page as on the Mac. TODO(switch): the libnx exception handler could open zero pages
// on hardware, as guest_memory.c's signal handler does (Ryujinx ends the process instead).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "../../../recomp/runtime/guest_memory.h"
#include "nx_wii.h"

uint8_t *guest_window;
uint8_t *mem1;
uint8_t *mem2;

static VirtmemReservation *reservation;
static int virtual_open;

// Moves `bytes` of fresh zeroed heap to window offset `at`. 0 on success.
static int map_part(uint32_t at, uint32_t bytes) {
  uint32_t rounded = (bytes + 0xfffu) & ~0xfffu;
  void *source = aligned_alloc(0x1000, rounded);
  if (!source) {
    nx_wii_log("guest memory: no heap for %u KiB at %08x", rounded >> 10, at);
    return -1;
  }
  memset(source, 0, rounded);
  Result rc = svcMapMemory(guest_window + at, source, rounded);
  if (R_FAILED(rc)) {
    nx_wii_log("guest memory: svcMapMemory %08x +%u KiB failed (%#x)", at, rounded >> 10, rc);
    free(source);
    return -1;
  }
  return 0;  // The heap block is never freed: its pages now belong to the window.
}

void guest_memory_reserve(void) {
  if (guest_window) {
    // Tests start over at zero; the parts stay where they are.
    memset(guest_window + MEM1_START, 0, MEM1_SIZE);
    memset(guest_window + MEM2_START, 0, MEM2_SIZE);
    memset(guest_window + LOCKED_CACHE_PHYSICAL, 0, LOCKED_CACHE_SIZE);
    return;
  }
  size_t size = GUEST_WINDOW + GUEST_GUARD;
  virtmemLock();
  void *at = virtmemFindStack(size, 0x10000);
  if (at) reservation = virtmemAddReservation(at, size);
  virtmemUnlock();
  if (!at || !reservation) {
    nx_wii_log("stop: no room for the 1 GiB guest window in the stack region");
    exit(1);
  }
  guest_window = at;
  if (map_part(MEM1_START, MEM1_SIZE) || map_part(MEM2_START, MEM2_SIZE) || map_part(LOCKED_CACHE_PHYSICAL, LOCKED_CACHE_SIZE)) {
    nx_wii_log("stop: the guest memory couldn't be mapped");
    exit(1);
  }
  mem1 = guest_window + MEM1_START;
  mem2 = guest_window + MEM2_START;
  nx_wii_log("guest memory: window %p, MEM1 + MEM2 + locked cache mapped", (void *)guest_window);
}

void guest_memory_init(void) { guest_memory_reserve(); }

// GameCube mode's 32 MB at 0x7e000000 (guest_memory.c).
void guest_memory_open_virtual(void) {
  if (virtual_open) return;
  if (map_part(0x3e000000u, 32u << 20)) nx_wii_log("guest memory: the virtual memory window failed");
  else virtual_open = 1;
}

void guest_memory_report(void) {}

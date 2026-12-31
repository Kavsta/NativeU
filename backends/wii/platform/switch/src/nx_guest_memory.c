// SPDX-License-Identifier: MPL-2.0
// Switch: the guest memory window on Horizon (guest_memory.h's Switch branch).
//
// A Wii needs only 88 MiB behind its 1 GiB window: MEM1 (24 MiB), MEM2 (64 MiB) and the
// locked cache (16 KiB), plus 32 MiB of fake virtual memory in GameCube mode. So unlike the
// Wii U port (svcMapPhysicalMemory, which needs an NSP's system resource), each part is taken
// from the heap and moved into a reserved stretch of the stack region with svcMapMemory, which
// a plain NRO may call (or into the code region, where the stack region is too small). The rest of the window stays unmapped: a stray access is a crash, not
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
// Where the window lives: the stack region (svcMapMemory, any NRO), or, when that has no room for
// 1 GiB (a game's process under the nxremote agent), the code region with the pages moved by
// svcMapProcessCodeMemory and made read/write (the SWHD fork's technique; needs the process handle).
static int in_code_region;
static Handle self = INVALID_HANDLE;

// The process's own handle: the loader's, or one we send to ourselves over a session (the kernel
// copies the CUR_PROCESS_HANDLE pseudo handle into a real one), as the homebrew ABI may give none.
static Handle received_self = INVALID_HANDLE;
static void receive_self(void *arg) {
  Handle session = (Handle)(uintptr_t)arg;
  void *tls = armGetTls();
  HipcMetadata none = {0};
  hipcMakeRequest(tls, none);
  s32 index = 0;
  if (R_SUCCEEDED(svcReplyAndReceive(&index, &session, 1, INVALID_HANDLE, UINT64_MAX))) {
    HipcParsedRequest request = hipcParseRequest(tls);
    if (request.meta.num_copy_handles == 1) received_self = request.data.copy_handles[0];
  }
  svcCloseHandle(session);
}

static Handle own_process(void) {
  Handle given = envGetOwnProcessHandle();
  if (given != INVALID_HANDLE && given) return given;
  Handle server = INVALID_HANDLE, client = INVALID_HANDLE;
  if (R_FAILED(svcCreateSession(&server, &client, 0, 0))) return INVALID_HANDLE;
  Thread thread;
  if (R_FAILED(threadCreate(&thread, receive_self, (void *)(uintptr_t)server, NULL, 0x4000, 0x2c, -2))) {
    svcCloseHandle(server), svcCloseHandle(client);
    return INVALID_HANDLE;
  }
  threadStart(&thread);
  HipcMetadata meta = {0};
  meta.num_copy_handles = 1;
  hipcMakeRequest(armGetTls(), meta).copy_handles[0] = CUR_PROCESS_HANDLE;
  svcSendSyncRequest(client);
  svcCloseHandle(client);
  threadWaitForExit(&thread);
  threadClose(&thread);
  return received_self;
}

enum { BIG_BLOCK = 0x200000 };
static int align_2m;

// Moves `bytes` of fresh zeroed heap to window offset `at`. 0 on success.
static int map_part(uint32_t at, uint32_t bytes) {
  uint32_t rounded = (bytes + 0xfffu) & ~0xfffu;
  // NX_WII_RAM_ALIGN_2M=1: a part of whole 2 MiB pieces comes from heap on a 2 MiB line (and the window sits on
  // one, below), so the kernel can map it in 2 MiB blocks where the heap behind it is in one piece: fewer TLB
  // misses over the guest's 88 MiB. Whether it does, and what that is worth, only hardware timing shows.
  size_t line = align_2m && rounded >= BIG_BLOCK && !(rounded & (BIG_BLOCK - 1)) ? BIG_BLOCK : 0x1000;
  void *source = aligned_alloc(line, rounded);
  if (!source) {
    nx_wii_log("guest memory: no heap for %u KiB at %08x", rounded >> 10, at);
    return -1;
  }
  memset(source, 0, rounded);
  Result rc;
  if (in_code_region) {
    rc = svcMapProcessCodeMemory(self, (u64)(guest_window + at), (u64)source, rounded);
    if (R_SUCCEEDED(rc)) {
      rc = svcSetProcessMemoryPermission(self, (u64)(guest_window + at), rounded, Perm_Rw);
      // (review 12-31) The pages are still moved away: give them back before the heap block is freed, and keep
      // (leak) the block if even that fails, rather than free memory the window still maps.
      if (R_FAILED(rc) && R_FAILED(svcUnmapProcessCodeMemory(self, (u64)(guest_window + at), (u64)source, rounded))) {
        nx_wii_log("guest memory: code-region permission %08x +%u KiB failed (%#x) and the pages can't be moved back: "
                   "their heap is kept", at, rounded >> 10, rc);
        return -1;
      }
    }
  } else {
    rc = svcMapMemory(guest_window + at, source, rounded);
  }
  if (R_FAILED(rc)) {
    nx_wii_log("guest memory: %s %08x +%u KiB failed (%#x)", in_code_region ? "code-region map" : "svcMapMemory", at,
               rounded >> 10, rc);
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
  // NX_WII_WINDOW=code takes the code region at once (to test that path where the stack region has room).
  const char *where = getenv("NX_WII_WINDOW");
  void *at = 0;
  const char *big = getenv("NX_WII_RAM_ALIGN_2M");
  align_2m = big && !strcmp(big, "1");
  size_t slack = align_2m ? BIG_BLOCK : 0;  // Room to start the window on a 2 MiB line.
  if (!where || strcmp(where, "code")) {
    virtmemLock();
    at = virtmemFindStack(size + slack, 0x10000);
    if (at) reservation = virtmemAddReservation(at, size + slack);
    virtmemUnlock();
  }
  if (!at || !reservation) {
    // No room there: the code region, if the kernel lets this process move its own pages.
    if (envIsSyscallHinted(0x77) && envIsSyscallHinted(0x73)) self = own_process();
    if (self != INVALID_HANDLE) {
      virtmemLock();
      at = virtmemFindCodeMemory(size + slack, 0x10000);
      if (at) reservation = virtmemAddReservation(at, size + slack);
      virtmemUnlock();
      in_code_region = at && reservation;
    }
    if (!in_code_region) {
      nx_wii_log("stop: no room for the 1 GiB guest window in the stack region, and the code region can't be used "
                 "(svcMapProcessCodeMemory %s, process handle %s)", envIsSyscallHinted(0x77) ? "allowed" : "not allowed",
                 self != INVALID_HANDLE ? "found" : "not found");
      exit(1);
    }
    nx_wii_log("guest memory: the stack region has no room; window in the code region");
  }
  if (align_2m) {
    at = (void *)(((uintptr_t)at + BIG_BLOCK - 1) & ~(uintptr_t)(BIG_BLOCK - 1));
    nx_wii_log("guest memory: window and its large parts on 2 MiB lines (NX_WII_RAM_ALIGN_2M=1)");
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

// (kirbyyoshicpu) A title translated with WII_CPU_MODEL=yoshi skips the hardware test where the translation shows no
// hardware: an access its rules missed must fault, not reach memory. Every byte of the window's hardware block
// (0x08000000-0x0fffffff: the registers at 0xcc/0xcd and the picture memory at 0xc8) must be unmapped; the locked
// cache (0x20000000, the game's 0xe0000000) and MEM1 / MEM2 stay ordinary memory, mapped by map_part.
int guest_hardware_block_closed(void) {
  if (!guest_window) return 0;
  u64 at = (u64)(uintptr_t)(guest_window + 0x08000000u), end = at + 0x08000000u;
  while (at < end) {
    MemoryInfo info;
    u32 page = 0;
    if (R_FAILED(svcQueryMemory(&info, &page, at))) return 0;
    if (info.type != MemType_Unmapped || (info.perm & (Perm_R | Perm_W))) return 0;
    if (info.addr + info.size <= at) return 0;
    at = info.addr + info.size;
  }
  return 1;
}

void guest_yoshi_check(void) {
  if (!guest_yoshi_mem) return;
  if (!guest_hardware_block_closed()) {
    nx_wii_log("stop: this title was translated with WII_CPU_MODEL=yoshi (unchecked accesses), and the window's hardware "
               "block 0x08000000-0x0fffffff is not unmapped: a missed hardware access would be plain memory");
    exit(11);
  }
  nx_wii_log("yoshi: memory model on; the window's hardware block is unmapped (a missed hardware access crashes)");
}

void guest_memory_init(void) {
  guest_memory_reserve();
  guest_yoshi_check();
}

// GameCube mode's 32 MB at 0x7e000000 (guest_memory.c).
void guest_memory_open_virtual(void) {
  if (virtual_open) return;
  if (map_part(0x3e000000u, 32u << 20)) nx_wii_log("guest memory: the virtual memory window failed");
  else virtual_open = 1;
}

void guest_memory_report(void) {}

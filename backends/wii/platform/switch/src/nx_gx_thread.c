// SPDX-License-Identifier: MPL-2.0
// Switch: the graphics commands thread's place on Horizon (recomp/runtime/gx_fifo.c asks).
// NX_WII_GX_THREAD=1 runs the commands (GX decode and deko3d) on a thread of their own, on
// NX_WII_GX_CORE (default 2; only a core in the process's mask and not the game's), at the
// game thread's priority. Off by default: the commands then run on the game's thread.
// The thread sleeps on a user-mode event when the ring is empty, woken by new commands or
// handed work only while it sleeps, and never longer than the runtime's short time limit.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "nx_wii.h"

static int game_core = -1, game_priority = -1, core = -1, asked_ok;
static u64 mask;

// The core the graphics thread will take if NX_WII_GX_THREAD=1, before the game's thread is
// known (it can't take the game's core either way); -1 when it isn't asked for.
int nx_wii_planned_gx_core(uint64_t core_mask) {
  const char *asked = getenv("NX_WII_GX_THREAD");
  if (!asked || strcmp(asked, "1")) return -1;
  return nx_wii_gx_core(getenv("NX_WII_GX_CORE"), core_mask, -1, 0);
}

// Asked on the game's thread. No core of its own to have: the commands stay on the game's thread.
int nx_gx_thread_wanted(void) {
  const char *asked = getenv("NX_WII_GX_THREAD");
  if (!asked || strcmp(asked, "1")) return 0;
  game_core = (int)svcGetCurrentProcessorNumber();
  s32 priority = 0;
  if (R_SUCCEEDED(svcGetThreadPriority(&priority, CUR_THREAD_HANDLE))) game_priority = priority;
  svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
  core = nx_wii_gx_core(getenv("NX_WII_GX_CORE"), mask, game_core, &asked_ok);
  if (core < 0) {
    nx_wii_log("gx thread: no core besides the game's (%d) in mask %#llx: commands stay on the game's thread", game_core,
               (unsigned long long)mask);
    return 0;
  }
  return 1;
}

void nx_gx_thread_placed(void) {
  const char *asked = getenv("NX_WII_GX_CORE");
  Result placed = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core), priority = 0;
  if (game_priority >= 0) priority = svcSetThreadPriority(CUR_THREAD_HANDLE, (u32)game_priority);
  if (asked && *asked && !asked_ok) nx_wii_log("gx thread: NX_WII_GX_CORE=%s isn't a free core in mask %#llx", asked, (unsigned long long)mask);
  if (R_FAILED(placed)) nx_wii_log("gx thread: core %d refused (%#x): it shares the game's core", core, placed);
  char audio[16] = "as started";
  if (nx_wii_audio_core_placed >= 0) snprintf(audio, sizeof audio, "%d", nx_wii_audio_core_placed);
  nx_wii_log("threads: game core %d prio %#x | gx core %d (now on %u, set %#x) prio %#x (%#x) | sound output core %s | mask %#llx",
             game_core, game_priority, core, svcGetCurrentProcessorNumber(), placed, game_priority, priority, audio,
             (unsigned long long)mask);
}

static UEvent idle;
static _Atomic int idle_ready, idle_asleep;

void nx_gx_idle_start(void) {
  ueventCreate(&idle, true);
  atomic_store(&idle_ready, 1);
}

void nx_gx_idle_wait(uint64_t nanoseconds) {
  if (!atomic_load(&idle_ready)) {
    svcSleepThread((s64)nanoseconds);
    return;
  }
  atomic_store_explicit(&idle_asleep, 1, memory_order_seq_cst);
  waitSingle(waiterForUEvent(&idle), nanoseconds);
  atomic_store_explicit(&idle_asleep, 0, memory_order_seq_cst);
}

// One signal a sleep: the first waker takes the asleep mark, so the bursts that follow before the
// thread is running again don't each signal (ueventSignal locks the event's mutex, which the waking
// thread holds: hw9's HW profile had 6 % of the game's thread in that unlock and the wake call).
void nx_gx_idle_wake(void) {
  if (atomic_load_explicit(&idle_ready, memory_order_relaxed) && atomic_load_explicit(&idle_asleep, memory_order_relaxed)
      && atomic_exchange_explicit(&idle_asleep, 0, memory_order_seq_cst))
    ueventSignal(&idle);
}

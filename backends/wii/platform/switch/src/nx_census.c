// SPDX-License-Identifier: MPL-2.0
// The console's side of nx_census.h (the line itself is nx_portable.c's nx_census_format).
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "nx_census.h"
#include "nx_remote.h"
#include "nx_wii.h"

int nx_census_on;
static _Atomic uint64_t ticks[NX_CENSUS_KINDS], count[NX_CENSUS_KINDS], bytes[NX_CENSUS_KINDS];
static uint64_t window_start;
static unsigned frames;
static _Atomic unsigned pictures;  // Shown since the start, census on or off (nx_clocks.c, nx_sampler.c).

unsigned nx_census_pictures(void) { return atomic_load_explicit(&pictures, memory_order_relaxed); }

uint64_t nx_census_start(void) { return nx_census_on ? armGetSystemTick() : 0; }

// The pipe's kinds come thousands of times a picture: timing each cost the prof arm 2.6 ms a
// picture of the game's thread (hw9 HW profile). Each is counted; one in NX_CENSUS_PIPE_EVERY is
// timed, and its time counts that many times.
static unsigned pipe_turn;
uint64_t nx_census_start_pipe(void) {
  if (!nx_census_on || ++pipe_turn % NX_CENSUS_PIPE_EVERY) return 0;
  return armGetSystemTick();
}
void nx_census_add_pipe(int kind, uint64_t start, uint64_t amount) {
  if (!nx_census_on || kind < 0 || kind >= NX_CENSUS_KINDS) return;
  if (start) atomic_fetch_add_explicit(&ticks[kind], (armGetSystemTick() - start) * NX_CENSUS_PIPE_EVERY, memory_order_relaxed);
  atomic_fetch_add_explicit(&count[kind], 1, memory_order_relaxed);
  atomic_fetch_add_explicit(&bytes[kind], amount, memory_order_relaxed);
}

void nx_census_add(int kind, uint64_t start, uint64_t amount) {
  if (!nx_census_on || kind < 0 || kind >= NX_CENSUS_KINDS) return;
  if (start) atomic_fetch_add_explicit(&ticks[kind], armGetSystemTick() - start, memory_order_relaxed);
  atomic_fetch_add_explicit(&count[kind], 1, memory_order_relaxed);
  atomic_fetch_add_explicit(&bytes[kind], amount, memory_order_relaxed);
}

static void clock_rate(PcvModuleId module, const char *name, char *out, size_t size) {
  ClkrstSession session;
  u32 hz = 0;
  if (hosversionAtLeast(8, 0, 0) && R_SUCCEEDED(clkrstOpenSession(&session, module, 3))) {
    if (R_FAILED(clkrstGetClockRate(&session, &hz))) hz = 0;
    clkrstCloseSession(&session);
  } else if (!hosversionAtLeast(8, 0, 0)) {
    if (R_FAILED(pcvGetClockRate(module, &hz))) hz = 0;
  }
  size_t used = strlen(out);
  if (hz) snprintf(out + used, size - used, " %s %u MHz", name, hz / 1000000);
  else snprintf(out + used, size - used, " %s unknown", name);
}

void nx_census_begin(void) {
  const char *value = getenv("NX_WII_CENSUS");
  nx_census_on = value && *value && *value != '0';
  if (!nx_census_on) return;
  char line[160] = "census: clocks";
  int opened = hosversionAtLeast(8, 0, 0) ? R_SUCCEEDED(clkrstInitialize()) : R_SUCCEEDED(pcvInitialize());
  if (opened) {
    clock_rate(PcvModuleId_CpuBus, "CPU", line, sizeof line);
    clock_rate(PcvModuleId_GPU, "GPU", line, sizeof line);
    clock_rate(PcvModuleId_EMC, "memory", line, sizeof line);
    if (hosversionAtLeast(8, 0, 0)) clkrstExit();
    else pcvExit();
  } else {
    strcat(line, " unknown (no clock service)");
  }
  u64 mask = 0;
  svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
  nx_wii_log("%s, core mask %#llx", line, (unsigned long long)mask);
  window_start = armGetSystemTick();
}

void nx_census_thread(const char *name) {
  nx_sampler_register(name);  // NX_WII_PROF_S: every named thread is sampled.
  nx_remote_thread_named(name);  // The remote debug hang word stops the game's thread.
  if (!nx_census_on) return;
  s32 priority = 0;
  svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
  nx_wii_log("census: thread %s on core %d, priority %#x", name, (int)svcGetCurrentProcessorNumber(), (unsigned)priority);
}

void nx_census_frame(void) {
  atomic_fetch_add_explicit(&pictures, 1, memory_order_relaxed);
  if (!nx_census_on) return;
  frames++;
  uint64_t now = armGetSystemTick();
  double hz = (double)armGetSystemTickFreq();
  if ((double)(now - window_start) < 5 * hz) return;
  NxCensusTotals totals;
  for (int k = 0; k < NX_CENSUS_KINDS; k++) {
    totals.ticks[k] = atomic_exchange_explicit(&ticks[k], 0, memory_order_relaxed);
    totals.count[k] = atomic_exchange_explicit(&count[k], 0, memory_order_relaxed);
    totals.bytes[k] = atomic_exchange_explicit(&bytes[k], 0, memory_order_relaxed);
  }
  char line[640];
  nx_census_format(&totals, frames, (double)(now - window_start) / hz, hz, line, sizeof line);
  nx_wii_log("%s, game thread on core %d", line, (int)svcGetCurrentProcessorNumber());
  frames = 0;
  window_start = now;
}

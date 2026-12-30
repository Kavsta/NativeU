// SPDX-License-Identifier: MPL-2.0
// Switch: clocks for test arms, as the Yoshi fork's YEXP_GPU_MHZ / YEXP_LOAD_BOOST (swhd-base
// yexp_clock_switch.cpp, yexp_load_boost_switch.cpp). All off unless asked:
//   NX_WII_GPU_MHZ=<step>   the GPU held at an official step (nx_wii_gpu_step_khz: 307.2 is the
//                           handheld default, 384 a common test base, 460.8 the test top)
//   NX_WII_CPU_MHZ=<mhz>    the CPU held at 1020, 1224 or 1581 (nx_wii_cpu_step_mhz)
//   NX_WII_LOAD_BOOST=1|2   the console's own boost mode (FastLoad: CPU 1785, GPU 76.8) while booting,
//                           2 also while no picture comes (nx_wii_boost_step)
// Set through clkrst (8.0.0+) or pcv, and set again every 2 s by a thread of their own (the system
// puts a clock back on a performance change), never while the boost is on. What the clocks were
// is put back when the program leaves (atexit), with the boost off. Each change is logged.
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "nx_census.h"
#include "nx_wii.h"

typedef struct {
  const char *name;
  PcvModuleId id;
  PcvModule old_id;
  uint32_t want, saved;  // Hz.
  int logs;
} Held;

static Held gpu = {"GPU", PcvModuleId_GPU, PcvModule_GPU, 0, 0, 0}, processor = {"CPU", PcvModuleId_CpuBus, PcvModule_CpuBus, 0, 0, 0};
static NxBoost boost;
static Thread thread;
static int running, boost_failed;
static _Atomic int stopping;

static Result rate(const Held *held, uint32_t *get, uint32_t set) {
  Result rc;
  if (hosversionAtLeast(8, 0, 0)) {
    if (R_FAILED(rc = clkrstInitialize())) return rc;
    ClkrstSession session;
    if (R_SUCCEEDED(rc = clkrstOpenSession(&session, held->id, 3))) {
      rc = get ? clkrstGetClockRate(&session, get) : clkrstSetClockRate(&session, set);
      clkrstCloseSession(&session);
    }
    clkrstExit();
    return rc;
  }
  if (R_FAILED(rc = pcvInitialize())) return rc;
  rc = get ? pcvGetClockRate(held->old_id, get) : pcvSetClockRate(held->old_id, set);
  pcvExit();
  return rc;
}

static uint32_t read_mhz(const Held *held) {
  uint32_t hz = 0;
  return R_SUCCEEDED(rate(held, &hz, 0)) ? hz / 1000000 : 0;
}

// Sets the held clock again if it isn't what was asked; the first few changes are logged.
static void hold(Held *held, const char *why) {
  if (!held->want) return;
  uint32_t now = 0;
  if (R_FAILED(rate(held, &now, 0)) || now == held->want) return;
  Result rc = rate(held, 0, held->want);
  if (held->logs++ < 6) {
    nx_wii_log("clocks: %s was %u kHz, set %u kHz (%s): rc %#x, now %u MHz", held->name, now / 1000, held->want / 1000, why, rc,
               read_mhz(held));
  }
}

static void boost_mode(int on, unsigned pictures) {
  Result rc = appletSetCpuBoostMode(on ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
  if (R_FAILED(rc) && on) boost_failed++;
  nx_wii_log("clocks: load boost %s at picture %u (rc %#x): CPU %u MHz GPU %u MHz", on ? "on" : "off", pictures, rc,
             read_mhz(&processor), read_mhz(&gpu));
}

static void clock_thread(void *unused) {
  (void)unused;
  uint64_t start = armGetSystemTick();
  double tick_hz = (double)armGetSystemTickFreq();
  for (unsigned beat = 0; !atomic_load(&stopping); beat++) {
    unsigned pictures = nx_census_pictures();
    int change = boost_failed < 3 ? nx_wii_boost_step(&boost, (double)(armGetSystemTick() - start) / tick_hz, pictures) : 0;
    if (change) boost_mode(change > 0, pictures);
    if (!boost.on && (change < 0 || beat % 20 == 0)) {
      hold(&gpu, change < 0 ? "after the boost" : "held");
      hold(&processor, change < 0 ? "after the boost" : "held");
    }
    svcSleepThread(100000000ll);
  }
}

// Also the remote exit's (nx_remote_nx.c), before the process ends: once.
void nx_clocks_put_back(void) {
  static _Atomic int once;
  if (!running || atomic_exchange(&once, 1)) return;
  atomic_store(&stopping, 1);
  threadWaitForExit(&thread);
  threadClose(&thread);
  running = 0;
  if (boost.on) appletSetCpuBoostMode(ApmCpuBoostMode_Normal), boost.on = 0;
  Held *each[2] = {&gpu, &processor};
  for (int i = 0; i < 2; i++) {
    if (!each[i]->want || !each[i]->saved) continue;
    Result rc = rate(each[i], 0, each[i]->saved);
    nx_wii_log("clocks: %s put back to %u kHz: rc %#x, now %u MHz", each[i]->name, each[i]->saved / 1000, rc, read_mhz(each[i]));
  }
}

void nx_clocks_start(void) {
  const char *gpu_word = getenv("NX_WII_GPU_MHZ"), *cpu_word = getenv("NX_WII_CPU_MHZ"), *boost_word = getenv("NX_WII_LOAD_BOOST");
  uint32_t gpu_khz = nx_wii_gpu_step_khz(gpu_word), cpu_mhz = nx_wii_cpu_step_mhz(cpu_word);
  if (gpu_word && *gpu_word && !gpu_khz) {
    nx_wii_log("clocks: NX_WII_GPU_MHZ=%s refused: an official step up to 460.8 only (76.8 153.6 230.4 307.2 384 460.8)", gpu_word);
  }
  if (cpu_word && *cpu_word && !cpu_mhz) {
    nx_wii_log("clocks: NX_WII_CPU_MHZ=%s refused: 1020, 1224 or 1581 only (1785 is the load boost's, NX_WII_LOAD_BOOST)", cpu_word);
  }
  nx_wii_boost_init(&boost, boost_word, 0);
  if (boost_word && *boost_word && !boost.mode) nx_wii_log("clocks: NX_WII_LOAD_BOOST=%s refused: 0, 1 or 2", boost_word);
  if (!gpu_khz && !cpu_mhz && !boost.mode) return;
  gpu.want = gpu_khz * 1000u;
  processor.want = cpu_mhz * 1000000u;
  Held *each[2] = {&gpu, &processor};
  for (int i = 0; i < 2; i++) {
    if (!each[i]->want) continue;
    if (R_FAILED(rate(each[i], &each[i]->saved, 0)) || !each[i]->saved) {
      nx_wii_log("clocks: the %s clock can't be read (no clock service?): not set", each[i]->name);
      each[i]->want = 0;
      continue;
    }
    nx_wii_log("clocks: %s read %u kHz; holding %u kHz (put back when the program leaves)", each[i]->name, each[i]->saved / 1000,
               each[i]->want / 1000);
    if (!boost.mode) hold(each[i], "at the start");
  }
  if (boost.mode) nx_wii_log("clocks: NX_WII_LOAD_BOOST=%d: FastLoad while booting (%u pictures, at most 90 s)%s", boost.mode,
                             boost.boot_pictures, boost.mode == 2 ? " and while no picture comes for 1 s (at most 30 s at a time)" : "");
  u64 mask = 0;
  svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
  int core = nx_wii_side_core("auto", mask, -1, -1);
  if (R_SUCCEEDED(threadCreate(&thread, clock_thread, 0, 0, 0x4000, 0x2c, core >= 0 ? core : -2)) && R_SUCCEEDED(threadStart(&thread))) {
    running = 1;
    atexit(nx_clocks_put_back);
  } else {
    nx_wii_log("clocks: no thread to hold them: put back now");
    for (int i = 0; i < 2; i++) {
      if (each[i]->want && each[i]->saved) rate(each[i], 0, each[i]->saved);
    }
  }
}

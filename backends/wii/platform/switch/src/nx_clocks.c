// SPDX-License-Identifier: MPL-2.0
// Switch: clocks for test arms, as the Yoshi fork's YEXP_GPU_MHZ / YEXP_LOAD_BOOST (swhd-base
// yexp_clock_switch.cpp, yexp_load_boost_switch.cpp). All off unless asked:
//   NX_WII_GPU_MHZ=<step>   the GPU held at an official step (nx_wii_gpu_step_khz: 307.2 is the
//                           handheld default, 384 a common test base, 460.8 the test top)
//   NX_WII_CPU_MHZ=<mhz>    the CPU held at 1020, 1224 or 1581 (nx_wii_cpu_step_mhz)
//   NX_WII_LOAD_BOOST=1|2   the console's own boost mode (FastLoad: CPU 1785, GPU 76.8) while booting,
//                           2 also while no picture comes (nx_wii_boost_step)
//   NX_WII_CPU_BOOST=stage|load|either   (kirbysmooth) the CPU at 1224 MHz only while runtime/smooth.c asks: in the
//                           title's boost stages (its bosses), under sustained load, or both; the held or found
//                           clock otherwise. Every change is logged; a crash puts the clocks back too.
// Set through clkrst (8.0.0+) or pcv, and set again every 2 s by a thread of their own (the system
// puts a clock back on a performance change), never while the boost is on. What the clocks were
// is put back when the program leaves (atexit), with the boost off. Each change is logged.
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "../../../recomp/runtime/smooth.h"
#include "../../../recomp/runtime/smooth_logic.h"
#include "nx_census.h"
#include "nx_wii.h"

#define CPU_BOOST_HZ 1224000000u  // The only step the boost may ask for.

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
// (kirbysmooth) The boost: asked by the game's thread, set by the clock thread.
static _Atomic int cpu_boost_asked, crash_asked, crash_done;
static int cpu_boost_set, cpu_boost_ever, cpu_boost_fails;
static uint32_t cpu_base_want;  // What NX_WII_CPU_MHZ holds (0: nothing held, the clock found at the start).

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

static void cpu_boost_ask(int on) { atomic_store(&cpu_boost_asked, on != 0); }

// The boost as asked: on = 1224 MHz held; off = the held clock again, or the clock found at the start, set once.
static void cpu_boost_follow(unsigned pictures) {
  int asked = atomic_load(&cpu_boost_asked);
  if (asked == cpu_boost_set || boost.on) return;
  uint32_t to = asked ? CPU_BOOST_HZ : cpu_base_want ? cpu_base_want : processor.saved;
  Result rc = rate(&processor, 0, to);
  if (R_FAILED(rc)) {  // Not taken as done: tried again at the next beat, and the put-back still knows of the boost.
    if (cpu_boost_fails++ < 6) nx_wii_log("clocks: CPU boost %s at picture %u: set %u kHz FAILED: rc %#x", asked ? "on" : "off", pictures, to / 1000, rc);
    return;
  }
  cpu_boost_set = asked;
  if (asked) cpu_boost_ever = 1;
  processor.want = asked ? CPU_BOOST_HZ : cpu_base_want;
  nx_wii_log("clocks: CPU boost %s at picture %u: set %u kHz: rc %#x, now %u MHz", asked ? "on" : "off", pictures, to / 1000, rc,
             read_mhz(&processor));
}

static void put_back_now(const char *why) {
  if (boost.on) appletSetCpuBoostMode(ApmCpuBoostMode_Normal), boost.on = 0;
  Held *each[2] = {&gpu, &processor};
  for (int i = 0; i < 2; i++) {
    // The CPU also when a boost was ever set and nothing is held (a failed "off" must not leave it boosted).
    if ((!each[i]->want && !(each[i] == &processor && cpu_boost_ever)) || !each[i]->saved) continue;
    Result rc = rate(each[i], 0, each[i]->saved);
    nx_wii_log("clocks: %s put back to %u kHz%s: rc %#x, now %u MHz", each[i]->name, each[i]->saved / 1000, why, rc, read_mhz(each[i]));
  }
}

static void clock_thread(void *unused) {
  (void)unused;
  uint64_t start = armGetSystemTick();
  double tick_hz = (double)armGetSystemTickFreq();
  for (unsigned beat = 0; !atomic_load(&stopping); beat++) {
    if (atomic_load(&crash_asked)) {  // A crash elsewhere: this thread holds none of its locks.
      put_back_now(" (after a crash)");
      atomic_store(&crash_done, 1);
      return;
    }
    unsigned pictures = nx_census_pictures();
    cpu_boost_follow(pictures);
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
  if (atomic_load(&crash_done)) return;  // The crash's way put them back already.
  put_back_now("");
}

// From a crash or abort handler (nx_remote_nx.c), on the crashed thread: the clock thread puts the clocks back
// (the crashed thread may hold a lock the clock services need); waits for it for at most 0.5 s.
void nx_clocks_crash_put_back(void) {
  if (!running || atomic_exchange(&crash_asked, 1)) return;
  for (int i = 0; i < 50 && !atomic_load(&crash_done); i++) svcSleepThread(10000000ll);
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
  const char *cpu_boost_word = getenv("NX_WII_CPU_BOOST");
  if (!cpu_boost_word || !*cpu_boost_word) cpu_boost_word = getenv("WII_RECOMP_CPU_BOOST");  // smooth.c reads either
  int cpu_boost = smooth_boost_when(cpu_boost_word) != SMOOTH_BOOST_OFF;
  if (cpu_boost && cpu_mhz * 1000000u >= CPU_BOOST_HZ) {
    nx_wii_log("clocks: NX_WII_CPU_BOOST=%s: the CPU is held at %u MHz already: no boost", cpu_boost_word, cpu_mhz);
    cpu_boost = 0;
  }
  if (!gpu_khz && !cpu_mhz && !boost.mode && !cpu_boost) return;
  gpu.want = gpu_khz * 1000u;
  processor.want = cpu_base_want = cpu_mhz * 1000000u;
  Held *each[2] = {&gpu, &processor};
  for (int i = 0; i < 2; i++) {
    if (!each[i]->want && !(each[i] == &processor && cpu_boost)) continue;
    if (R_FAILED(rate(each[i], &each[i]->saved, 0)) || !each[i]->saved) {
      nx_wii_log("clocks: the %s clock can't be read (no clock service?): not set", each[i]->name);
      each[i]->want = 0;
      if (each[i] == &processor) cpu_boost = 0;
      continue;
    }
    if (each[i] == &processor && cpu_boost && each[i]->saved >= CPU_BOOST_HZ) {  // Never a step down called a boost.
      nx_wii_log("clocks: CPU found at %u kHz, at or above the boost's %u kHz: no boost", each[i]->saved / 1000, CPU_BOOST_HZ / 1000);
      cpu_boost = 0;
      if (!each[i]->want) continue;
    }
    if (!each[i]->want) {  // The boost alone: nothing held until smooth.c asks.
      nx_wii_log("clocks: CPU read %u kHz; NX_WII_CPU_BOOST=%s: %u kHz while asked, %u kHz otherwise (put back when the program "
                 "leaves or crashes)", each[i]->saved / 1000, cpu_boost_word, CPU_BOOST_HZ / 1000, each[i]->saved / 1000);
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
    if (cpu_boost) smooth_boost_apply = cpu_boost_ask;
  } else {
    nx_wii_log("clocks: no thread to hold them: put back now");
    for (int i = 0; i < 2; i++) {
      if (each[i]->want && each[i]->saved) rate(each[i], 0, each[i]->saved);
    }
  }
}

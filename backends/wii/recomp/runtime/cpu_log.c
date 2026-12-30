// WII_RECOMP_CPU_LOG=1: once a second, beside the fps line, the processor time each of
// the console's busy threads used per frame shown in that second, as
//   cpu game <ms/frame> commands <ms/frame> frames <n>
// "game" is the thread the translated program runs on (all of its guest threads), so it is
// what code generation changes move; "commands" is the graphics thread, when there is one.
// A capped game shows its frame rate and its cost under the cap, so builds can be compared
// at 60 fps. Off, nothing is read and nothing is printed.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif
#ifdef __SWITCH__
#include <switch.h>
#endif

#include "cpu_log.h"
#include "gx_zones.h"

// guest_memory.c's count of hardware accesses by fault, where it's linked; none otherwise.
__attribute__((weak)) unsigned long guest_mmio_faults(void) { return 0; }

static int wanted = -1;
static pthread_t threads[CPU_LOG_ROLES];
#ifdef __SWITCH__
static Handle handles[CPU_LOG_ROLES];  // Horizon counts a thread's time by its kernel handle.
#endif
static int known[CPU_LOG_ROLES];
static double last_seconds[CPU_LOG_ROLES];

int cpu_log_wanted(void) {
  if (wanted < 0) {
    const char *value = getenv("WII_RECOMP_CPU_LOG");
    wanted = value && *value && *value != '0';
  }
  return wanted;
}

void cpu_log_thread(int role) {
  // The same two threads are the zones' (gx_zones.h): the game's from game code, the graphics thread's from parsing.
  if (role == CPU_LOG_GAME) gx_zones_thread(ZONE_GAME);
  if (role == CPU_LOG_COMMANDS) gx_zones_thread(ZONE_GX_PARSE);
  if (role < 0 || role >= CPU_LOG_ROLES || !cpu_log_wanted()) return;
  threads[role] = pthread_self();
#ifdef __SWITCH__
  handles[role] = threadGetCurHandle();
#endif
  known[role] = 1;
}

// Seconds of processor time a thread has used, or -1 where the system can't say.
static double thread_seconds(int role) {
  if (!known[role]) return -1;
#if defined(__APPLE__)
  mach_port_t port = pthread_mach_thread_np(threads[role]);
  thread_basic_info_data_t info;
  mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
  if (thread_info(port, THREAD_BASIC_INFO, (thread_info_t)&info, &count) != KERN_SUCCESS) return -1;
  return info.user_time.seconds + info.system_time.seconds + (info.user_time.microseconds + info.system_time.microseconds) / 1e6;
#elif defined(__linux__)
  clockid_t clock;
  struct timespec used;
  if (pthread_getcpuclockid(threads[role], &clock) || clock_gettime(clock, &used)) return -1;
  return (double)used.tv_sec + used.tv_nsec / 1e9;
#elif defined(__SWITCH__)
  u64 ticks = 0;  // On every core (sub-id -1), in system ticks (19.2 MHz).
  if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, handles[role], UINT64_MAX))) return -1;
  return (double)ticks / (double)armGetSystemTickFreq();
#else
  return -1;  // Windows: not yet.
#endif
}

double cpu_log_ms_per_frame(double before, double now, unsigned frames) {
  if (before < 0 || now < before || !frames) return -1;
  return (now - before) * 1000.0 / frames;
}

void cpu_log_second(unsigned frames) {
  if (!cpu_log_wanted()) return;
  double per_frame[CPU_LOG_ROLES];
  for (int role = 0; role < CPU_LOG_ROLES; role++) {
    double now = thread_seconds(role);
    per_frame[role] = last_seconds[role] > 0 ? cpu_log_ms_per_frame(last_seconds[role], now, frames) : -1;
    last_seconds[role] = now;
  }
  // Hardware accesses done by the flat window's fault handler, this second (0 otherwise).
  static unsigned long mmio_before;
  unsigned long mmio = guest_mmio_faults();
  fprintf(stderr, "cpu game %.3f commands %.3f frames %u mmio %lu\n", per_frame[CPU_LOG_GAME], per_frame[CPU_LOG_COMMANDS], frames,
          mmio - mmio_before);
  mmio_before = mmio;
}


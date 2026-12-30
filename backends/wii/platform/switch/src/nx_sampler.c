// SPDX-License-Identifier: MPL-2.0
// Switch: a function sampler for the program's own threads, as swhd-base's
// platform/thread_sampler_switch.cpp (no debug rights needed: a thread of this process is paused
// with svcSetThreadActivity, its registers read with svcGetThreadContext3, and resumed).
//   NX_WII_PROF_S=<seconds>       1-120: sample that long (off without it)
//   NX_WII_PROF_AFTER=<pictures>  start once the game has shown that many (default 0), or "slow":
//                                 once it has run at 1-29 pictures a second for 5 s (nx_prof_slow)
//   NX_WII_PROF_CORE=<n|auto>     the sampler's core (default auto: 0, else 3)
// Every thread named through nx_census_thread (main, game, gx, sound output) is sampled about
// once a millisecond: pc, lr, the frame records inside its stack, and for the game thread the
// guest's call chain from r1 (return addresses tagged, see nx_prof_guest_chain). Nothing is
// allocated or locked while a thread is paused. The samples are kept in memory (at most
// SAMPLE_BYTES; sampling stops early when full) and written at the end to the run folder as
// prof-samples.txt (YEXPPROFT1, swhd-base's text: tools/wii_prof.py turns it into a table
// against the build's ELF). One log line says what was taken, and the game thread's processor
// time per picture over the same pictures.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "../../../recomp/runtime/cpu.h"
#include "nx_census.h"
#include "nx_wii.h"

// The program's base as loaded: the start of the code mapping that holds this file's code. (switch.ld's
// __start__ is an absolute 0, not moved with the program: the Ryujinx rig wrote "base 0".)
static uint64_t program_base(void) {
  MemoryInfo info;
  u32 page;
  if (R_FAILED(svcQueryMemory(&info, &page, (u64)(uintptr_t)&program_base))) return 0;
  return info.addr;
}

enum { MAX_THREADS = 12, MAX_FRAMES = 40, HOST_FRAMES = 24, SAMPLE_BYTES = 24 << 20 };
typedef struct {
  Handle handle;
  char tag[16];
  int guest;  // The game thread: its guest chain is read too.
} Target;

static Target targets[MAX_THREADS];
static _Atomic int target_count;
static Mutex registering;
static double seconds;
static unsigned after;
static int wanted;
static Thread thread;
static _Atomic int stop, finished;  // The program leaving: what's sampled so far is written (sampler_stop).

void nx_sampler_register(const char *tag) {
  if (!wanted) return;
  mutexLock(&registering);
  int n = atomic_load(&target_count);
  if (n < MAX_THREADS) {
    targets[n].handle = threadGetCurHandle();
    snprintf(targets[n].tag, sizeof targets[n].tag, "%s", tag);
    targets[n].guest = !strcmp(tag, "game");
    atomic_store(&target_count, n + 1);
  }
  mutexUnlock(&registering);
}

// A guest word, if it's in guest memory (MEM1 or MEM2).
static int guest_word(uint32_t address, uint32_t *value) {
  uint32_t physical = address & 0x3fffffffu;
  if (!(physical + 4 <= MEM1_SIZE || (physical >= MEM2_START && physical - MEM2_START + 4 <= MEM2_SIZE))) return 0;
  uint32_t raw;
  memcpy(&raw, GUEST_BASE + physical, 4);
  *value = __builtin_bswap32(raw);
  return 1;
}

typedef struct {
  uint64_t samples, failed, paused_ticks, worst_ticks;
  Result last_error;
} Totals;

// One thread's sample appended at `at` ({u32 thread, u32 count, u64 frames[count]}); its size, 0 if none.
static size_t sample(int i, uint8_t *at, Totals *totals) {
  Handle handle = targets[i].handle;
  uint64_t begin = armGetSystemTick();
  Result rc = svcSetThreadActivity(handle, ThreadActivity_Paused);
  if (R_FAILED(rc)) {
    totals->failed++, totals->last_error = rc;
    return 0;
  }
  ThreadContext context;
  rc = svcGetThreadContext3(&context, handle);
  for (int tries = 0; R_FAILED(rc) && tries < 50; tries++) {  // The pause takes hold at the thread's next switch.
    svcSleepThread(0);
    rc = svcGetThreadContext3(&context, handle);
  }
  uint64_t frames[MAX_FRAMES];
  uint32_t count = 0;
  if (R_SUCCEEDED(rc)) {
    MemoryInfo stack;
    u32 page;
    uint64_t low = 0, high = 0;
    if (R_SUCCEEDED(svcQueryMemory(&stack, &page, context.sp))) low = stack.addr, high = stack.addr + stack.size;
    count = nx_prof_host_chain(context.pc.x, context.lr, context.fp, low, high, frames, HOST_FRAMES);
    if (targets[i].guest) count = nx_prof_guest_chain(cpu.r[1], guest_word, 0x80000000u, 0x81800000u, frames, count, MAX_FRAMES);
  }
  svcSetThreadActivity(handle, ThreadActivity_Runnable);
  uint64_t ticks = armGetSystemTick() - begin;
  totals->paused_ticks += ticks;
  if (ticks > totals->worst_ticks) totals->worst_ticks = ticks;
  if (R_FAILED(rc)) {
    totals->failed++, totals->last_error = rc;
    return 0;
  }
  uint32_t head[2] = {(uint32_t)i, count};
  memcpy(at, head, sizeof head);
  memcpy(at + sizeof head, frames, count * sizeof *frames);
  totals->samples++;
  return sizeof head + count * sizeof *frames;
}

static uint64_t thread_ticks(Handle handle) {
  u64 ticks = 0;
  if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, handle, UINT64_MAX))) return 0;
  return ticks;
}

static void write_file(const uint8_t *data, size_t bytes, int threads, uint64_t base) {
  char path[320];
  snprintf(path, sizeof path, "%s/prof-samples.txt", nx_wii_out_dir);
  FILE *file = fopen(path, "w");
  if (!file) {
    nx_wii_log("prof: can't write %s", path);
    return;
  }
  static char line[MAX_FRAMES * 20 + 32];
  fprintf(file, "YEXPPROFT1 %d\n", threads);
  for (int i = 0; i < threads; i++) fprintf(file, "%s\n", targets[i].tag);
  fprintf(file, "base %llx\n", (unsigned long long)base);
  for (size_t at = 0; at + 8 <= bytes;) {
    uint32_t head[2];
    memcpy(head, data + at, sizeof head);
    uint64_t frames[MAX_FRAMES];
    memcpy(frames, data + at + 8, head[1] * sizeof *frames);
    at += 8 + head[1] * sizeof *frames;
    if (nx_prof_record_text(line, sizeof line, head[0], frames, head[1], base) > 0) fputs(line, file);
  }
  fclose(file);
  nx_wii_log("prof: %s written", path);
}

static void sampler(void *unused) {
  (void)unused;
  if (after == NX_PROF_AFTER_SLOW) {
    unsigned seconds_seen[5] = {0}, last = nx_census_pictures();
    for (unsigned beat = 0;; beat++) {
      svcSleepThread(1000000000ll);
      if (atomic_load(&stop)) goto out;
      unsigned now = nx_census_pictures();
      seconds_seen[beat % 5] = now - last;
      last = now;
      if (beat >= 4 && nx_prof_slow(now, seconds_seen)) break;
    }
  } else {
    while (nx_census_pictures() < after) {
      if (atomic_load(&stop)) goto out;
      svcSleepThread(100000000ll);
    }
  }
  int threads = atomic_load(&target_count);
  uint8_t *data = malloc(SAMPLE_BYTES);
  if (!data || !threads) {
    nx_wii_log("prof: nothing to sample (%d threads%s)", threads, data ? "" : ", no memory");
    free(data);
    goto out;
  }
  int game = -1;
  for (int i = 0; i < threads; i++) {
    if (targets[i].guest) game = i;
  }
  Totals totals = {0};
  size_t used = 0;
  double tick_hz = (double)armGetSystemTickFreq();
  uint64_t start = armGetSystemTick(), game_start = game >= 0 ? thread_ticks(targets[game].handle) : 0;
  uint64_t thread_start[MAX_THREADS];  // Each sampled thread's running time, for its ms a picture.
  for (int i = 0; i < threads; i++) thread_start[i] = thread_ticks(targets[i].handle);
  unsigned first_picture = nx_census_pictures();
  int full = 0;
  nx_wii_log("prof: sampling %d threads for %.0f s from picture %u", threads, seconds, first_picture);
  while ((double)(armGetSystemTick() - start) / tick_hz < seconds && !full && !atomic_load(&stop)) {
    svcSleepThread(1000000ll);
    for (int i = 0; i < threads; i++) {
      if (used + 8 + MAX_FRAMES * 8 > SAMPLE_BYTES) {
        full = 1;
        break;
      }
      used += sample(i, data + used, &totals);
    }
  }
  double took = (double)(armGetSystemTick() - start) / tick_hz;
  unsigned pictures = nx_census_pictures() - first_picture;
  uint64_t game_used = game >= 0 ? thread_ticks(targets[game].handle) - game_start : 0;
  nx_wii_log("prof: %llu samples in %.1f s (%u pictures)%s, %llu failed (last %#x), paused %.1f us a sample (worst %.0f us); "
             "game thread %.1f ms of processor a picture",
             (unsigned long long)totals.samples, took, pictures, full ? ", memory full: stopped early" : "", (unsigned long long)totals.failed,
             totals.last_error, totals.samples ? (double)totals.paused_ticks * 1e6 / tick_hz / (double)(totals.samples + totals.failed) : 0.0,
             (double)totals.worst_ticks * 1e6 / tick_hz, pictures ? (double)game_used * 1000.0 / tick_hz / pictures : 0.0);
  // Every sampled thread's own line (the GX thread's table needs its ms too: wii_prof.py --thread gx --log).
  for (int i = 0; i < threads; i++) {
    char line[160];
    if (nx_prof_thread_ms_text(line, sizeof line, targets[i].tag, thread_ticks(targets[i].handle) - thread_start[i], tick_hz, pictures) > 0)
      nx_wii_log("%s", line);
  }
  write_file(data, used, threads, program_base());
  free(data);
out:
  atomic_store(&finished, 1);
}

// At exit: a sampling cut short is written as it stands (at most 3 s waited for).
static void sampler_stop(void) {
  atomic_store(&stop, 1);
  for (int i = 0; i < 300 && !atomic_load(&finished); i++) svcSleepThread(10000000ll);
}

void nx_sampler_start(void) {
  mutexInit(&registering);
  if (!nx_prof_words(getenv("NX_WII_PROF_S"), getenv("NX_WII_PROF_AFTER"), &seconds, &after)) {
    const char *asked = getenv("NX_WII_PROF_S");
    if (asked && *asked && strcmp(asked, "0")) nx_wii_log("prof: NX_WII_PROF_S=%s refused: 1 to 120 seconds", asked);
    return;
  }
  wanted = 1;
  u64 mask = 0;
  svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
  const char *core_word = getenv("NX_WII_PROF_CORE");
  int core = nx_wii_side_core(core_word && *core_word ? core_word : "auto", mask, -1, -1);
  // Above the threads it samples, so a round starts when it's due; it sleeps between rounds.
  if (R_FAILED(threadCreate(&thread, sampler, 0, 0, 0x10000, 0x2a, core >= 0 ? core : -2)) || R_FAILED(threadStart(&thread))) {
    nx_wii_log("prof: no sampler thread");
    wanted = 0;
    return;
  }
  atexit(sampler_stop);
  if (after == NX_PROF_AFTER_SLOW) nx_wii_log("prof: NX_WII_PROF_S=%.0f once the game runs slow, sampler on core %d", seconds, core);
  else nx_wii_log("prof: NX_WII_PROF_S=%.0f from picture %u, sampler on core %d", seconds, after, core);
}

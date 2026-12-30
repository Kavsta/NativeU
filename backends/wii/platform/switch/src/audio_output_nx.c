// SPDX-License-Identifier: MPL-2.0
// Switch: sound out through audout. The mixer runs at the Wii's 32 kHz (audio.h) and audout
// only takes 48 kHz, so a thread pulls 2 samples for every 3 it sends, in between linearly.
// TODO(switch): audren with a 32 kHz voice would leave the resampling to the system DSP.
// NX_WII_AUDIO_CORE=<0-3> runs this thread on that core above the game's priority, and
// NX_WII_AUDIO_BUFFERS=<2-8> queues more 30 ms buffers (nx_wii_audio_plan). Off by default.
// NX_WII_AUDIO_CORE=auto: core 0 (the main thread's, which only polls the pads), else 3, never
// the graphics thread's (NX_WII_GX_THREAD=1) nor core 1, where the game's thread starts.
#include <malloc.h>
#include <stdio.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "../../../recomp/runtime/audio.h"
#include "nx_census.h"
#include "nx_wii.h"

enum { OUT_RATE = 48000, IN_FRAMES = AUDIO_FRAME_SAMPLES * 10, OUT_FRAMES = IN_FRAMES * 3 / 2, MAX_BUFFERS = 8 };
_Static_assert(AUDIO_SAMPLE_RATE == 32000 && AUDIO_CHANNELS == 2, "the resampler is written for 32 kHz stereo");

// The AX mix's worker (WII_RECOMP_MIX_WORKER=1, ax.c): NX_WII_MIX_CORE (default 0; a core the process has and
// not the game's), priority 0x2c: under the sound output (0x2b), over the game's thread (0x3b).
extern void (*ax_worker_placed)(void);
static void mix_worker_placed(void) {
  u64 mask = 0;
  svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
  const char *word = getenv("NX_WII_MIX_CORE");
  int core = nx_wii_mix_core(word, mask, 1);
  Result placed = core >= 0 ? svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core) : 0;
  Result priority = svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2c);
  nx_census_thread("mix");
  nx_wii_log("sound: AX mix worker on core %d (%#x), priority 0x2c (%#x)%s", core, placed, priority,
             word && *word && core < 0 ? " (NX_WII_MIX_CORE not usable: left where it started)" : "");
}

static AudioOutBuffer buffers[MAX_BUFFERS];
static NxAudioPlan plan;
int nx_wii_audio_core_placed = -1;


static void *output_thread(void *unused) {
  (void)unused;
  static int16_t pulled[IN_FRAMES * 2];
  int16_t last[2] = {0, 0};
  int next = 0;
  nx_census_thread("sound output");
  if (plan.core >= 0) {
    // Above the game thread (libnx's 0x3b) and off its core, so a buffer is queued when it's due.
    Result core = svcSetThreadCoreMask(CUR_THREAD_HANDLE, plan.core, 1u << plan.core);
    Result priority = svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2b);
    if (R_SUCCEEDED(core)) nx_wii_audio_core_placed = plan.core;
    nx_wii_log("sound: output thread on core %d (%#x), priority 0x2b (%#x), %d buffers of 30 ms", plan.core, core, priority,
               plan.buffers);
  }
  for (;;) {
    AudioOutBuffer *released = 0;
    u32 count = 0;
    if (next >= plan.buffers) audoutWaitPlayFinish(&released, &count, UINT64_MAX);
    AudioOutBuffer *buffer = next < plan.buffers ? &buffers[next++] : released;
    if (!buffer) continue;
    audio_pull(pulled, IN_FRAMES);
    nx_resample_32_to_48(pulled, IN_FRAMES, last, (int16_t *)buffer->buffer);
    audoutAppendAudioOutBuffer(buffer);
  }
  return 0;
}

int audio_output_open(void) {
  Result rc = audoutInitialize();
  if (R_SUCCEEDED(rc)) rc = audoutStartAudioOut();
  if (R_FAILED(rc)) {
    nx_wii_log("sound: audout didn't start (%#x)", rc);
    return 0;
  }
  u64 mask = 0;
  svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
  const char *core_word = getenv("NX_WII_AUDIO_CORE");
  char automatic[8];
  if (core_word && !strcmp(core_word, "auto")) {
    snprintf(automatic, sizeof automatic, "%d", nx_wii_side_core("auto", mask, 1, nx_wii_planned_gx_core(mask)));
    core_word = automatic;
  }
  nx_wii_audio_plan(core_word, getenv("NX_WII_AUDIO_BUFFERS"), mask, &plan);
  // The mix on its worker answers a little later: one more 30 ms buffer queued as a cushion, unless set.
  const char *mix = getenv("WII_RECOMP_MIX_WORKER");
  if (mix && !strcmp(mix, "1")) {
    ax_worker_placed = mix_worker_placed;
    const char *asked = getenv("NX_WII_AUDIO_BUFFERS");
    if ((!asked || !*asked) && plan.buffers < MAX_BUFFERS) plan.buffers++;
    nx_wii_log("sound: mix worker on: %d output buffers", plan.buffers);
  }
  size_t bytes = (OUT_FRAMES * 2 * sizeof(int16_t) + 0xfff) & ~(size_t)0xfff;
  for (int i = 0; i < plan.buffers; i++) {
    void *data = memalign(0x1000, bytes);
    if (!data) return 0;
    memset(data, 0, bytes);
    buffers[i] = (AudioOutBuffer){.next = NULL, .buffer = data, .buffer_size = bytes,
                                  .data_size = OUT_FRAMES * 2 * sizeof(int16_t), .data_offset = 0};
  }
  pthread_t thread;
  return pthread_create(&thread, 0, output_thread, 0) == 0;
}

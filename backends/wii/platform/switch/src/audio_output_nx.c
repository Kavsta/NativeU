// Switch: sound out through audout. The mixer runs at the Wii's 32 kHz (audio.h) and audout
// only takes 48 kHz, so a thread pulls 2 samples for every 3 it sends, in between linearly.
// TODO(switch): audren with a 32 kHz voice would leave the resampling to the system DSP.
// NX_WII_AUDIO_CORE=<0-3> runs this thread on that core above the game's priority, and
// NX_WII_AUDIO_BUFFERS=<2-8> queues more 30 ms buffers (nx_wii_audio_plan). Off by default.
#include <malloc.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "../../../recomp/runtime/audio.h"
#include "nx_census.h"
#include "nx_wii.h"

enum { OUT_RATE = 48000, IN_FRAMES = AUDIO_FRAME_SAMPLES * 10, OUT_FRAMES = IN_FRAMES * 3 / 2, MAX_BUFFERS = 8 };
_Static_assert(AUDIO_SAMPLE_RATE == 32000 && AUDIO_CHANNELS == 2, "the resampler is written for 32 kHz stereo");

static AudioOutBuffer buffers[MAX_BUFFERS];
static NxAudioPlan plan;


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
  nx_wii_audio_plan(getenv("NX_WII_AUDIO_CORE"), getenv("NX_WII_AUDIO_BUFFERS"), mask, &plan);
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

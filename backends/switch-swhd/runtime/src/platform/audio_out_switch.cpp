// SwitchWakerHD (this fork): audout, the console's sound output, behind audio_out.cpp's marked hook
// (audio_out_switch.h).
#include "audio_out_switch.h"

#include <switch.h>

#include <cstdlib>
#include <thread>

#include "../audio_health.h"  // (base/p9audio) counters, YEXP_AUDIO_PRIO, YEXP_AUDOUT_DRAIN
#include "../runtime.h"
#include "host.h"

namespace audio_switch {
namespace {
void (*g_pull)(int16_t*, uint32_t) = nullptr;

// audout plays 48 kHz stereo s16 natively: a thread keeps four page-aligned buffers queued
// (scbl-nx) SCBL_AUDOUT_FRAMES (64-1024, default 128): each buffer's size. Four queued buffers are this much latency
// on top of the ring's (WWHD_AUDIO_LATENCY_MS): with 1024 that was 85 ms, and every sound came ~200 ms after
// what it belongs to (Sam's landing, doors), 2026-12-01
const uint32_t kBufferFrames = [] {
    const char* e = getenv("SCBL_AUDOUT_FRAMES");
    const int n = e && atoi(e) > 0 ? atoi(e) : 128;
    return uint32_t(n < 64 ? 64 : n > 1024 ? 1024 : n) & ~15u;
}();
void audout_thread() {
    host::raise_thread_priority();
    // (base/p9audio) YEXP_AUDIO_PRIO: above the render thread (audio_health.h)
    if (const int p = audiohealth::prio_word(getenv("YEXP_AUDIO_PRIO")))
        LOG("[audio] YEXP_AUDIO_PRIO: audout thread at priority 0x%X: %s", p, host::set_audio_priority(p) ? "ok" : "refused");
    YEXP_MARK_THREAD(yexp::kRoleAudio, "audout");
    AudioOutBuffer bufs[4]{};
    for (auto& b : bufs) {
        const size_t size = (kBufferFrames * 4 + 0xFFF) & ~size_t(0xFFF);  // (audout: address and size page-aligned)
        b.buffer = aligned_alloc(0x1000, size);
        b.buffer_size = size;
        b.data_size = kBufferFrames * 4;
        g_pull((int16_t*)b.buffer, kBufferFrames);
        armDCacheFlush(b.buffer, b.buffer_size);
        audoutAppendAudioOutBuffer(&b);
    }
    // (base/p9audio) YEXP_AUDOUT_DRAIN (default on, =0 off): libnx's wait takes one released buffer per signal; after a
    // late wake the others stayed released and the device queue lost depth for good. Take every released buffer.
    const bool drain = audiohealth::drain_word(getenv("YEXP_AUDOUT_DRAIN"));
    if (!drain) LOG("[audio] YEXP_AUDOUT_DRAIN=0: one released buffer per wake (the old loop)");
    const uint64_t queue_ns = uint64_t(4) * kBufferFrames * 1000000000ull / 48000;
    uint64_t last = armTicksToNs(armGetSystemTick());
    for (;;) {
        AudioOutBuffer* released = nullptr;
        u32 count = 0;
        if (R_FAILED(audoutWaitPlayFinish(&released, &count, UINT64_MAX)) || !released) continue;
        const uint32_t extra = audiohealth::refill_released(
            released, drain, 4,
            [](AudioOutBuffer* b) {
                g_pull((int16_t*)b->buffer, kBufferFrames);
                armDCacheFlush(b->buffer, b->buffer_size);
                audoutAppendAudioOutBuffer(b);
            },
            [](AudioOutBuffer*& b) {
                u32 n = 0;
                b = nullptr;
                return R_SUCCEEDED(audoutGetReleasedAudioOutBuffer(&b, &n)) && n && b;
            });
        const uint64_t now = armTicksToNs(armGetSystemTick());
        audiohealth::window().out_refill(now - last, queue_ns, extra);
        last = now;
    }
}
}  // namespace

bool start(void (*pull)(int16_t* out, uint32_t frames)) {
    if (R_FAILED(audoutInitialize()) || R_FAILED(audoutStartAudioOut())) {
        LOG("[audio] audout unavailable");
        return false;
    }
    g_pull = pull;
    std::thread(audout_thread).detach();
    LOG("[audio] audout started (%u Hz, %u channels; 4 buffers of %u frames: %.1f ms, SCBL_AUDOUT_FRAMES)",
        audoutGetSampleRate(), audoutGetChannelCount(), kBufferFrames, 4 * kBufferFrames / 48.0);
    return true;
}
}  // namespace audio_switch

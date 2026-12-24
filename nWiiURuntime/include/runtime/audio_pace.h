// nxbest3 (2026-12-22): device-paced AX production (NWIIU_AUDIO_DEVICE_CLOCK=1), generic (Mac, Switch, any title).
//
// The AX frames (144 samples = 3 ms each; each one runs the guest's AX frame callbacks + the mix) used to be queued
// per swap either from the swap count (800 samples per vblank: too little when a frame is slow, too much when it
// is fast) or from elapsed wall time (NWIIU_AUDIO_WALL_CLOCK=1: up to 33 AX frames = 91 callbacks per swap once a
// frame takes 100 ms; on Switch hardware that alone cost ~11 ms of a 48 ms main-thread frame plus the mixing).
// Here the audio device is the clock, as in MK8 Deluxe (atk SoundThread fed by audren) and the "-nx" ports' fixed
// deadline pump: per swap, produce only what refills the device queue to the target, at most `cap` AX frames.
// When the game falls behind, the device plays silence for the missing part and that time is dropped: the next
// swap again fills only to the target. No catch-up storm, bounded cost per swap.
//   NWIIU_AUDIO_DEVICE_CLOCK=1        on (default off)
//   NWIIU_AUDIO_DEVICE_TARGET_MS=64   queue level to refill to (16..250)
//   NWIIU_AUDIO_DEVICE_CAP=8          AX frames per swap at most (1..64; 8 = 24 ms of audio)
// The guest's AX callbacks still run on the guest thread (the cooperative scheduler owns every guest thread); this
// paces how many are queued, the device thread itself (SDL on the Mac, the audout pump on the Switch) only plays.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace nwii::runtime::audiopace {

inline constexpr uint32_t kAxFrameSamples = 144;  // per channel, 48 kHz

struct Config {
    bool on{false};
    uint32_t target_samples{64 * 48};
    uint32_t cap_frames{8};
};

inline Config parse(const char* on, const char* target_ms, const char* cap) {
    Config c;
    c.on = on != nullptr && on[0] == '1';
    if (target_ms != nullptr) {
        long ms = std::strtol(target_ms, nullptr, 10);
        ms = ms < 16 ? 16 : ms > 250 ? 250 : ms;
        c.target_samples = static_cast<uint32_t>(ms) * 48;
    }
    if (cap != nullptr) {
        long n = std::strtol(cap, nullptr, 10);
        c.cap_frames = static_cast<uint32_t>(n < 1 ? 1 : n > 64 ? 64 : n);
    }
    return c;
}

// AX frames to queue this swap, from the samples (per channel) the device still has queued.
inline uint32_t frames_to_queue(const Config& c, uint32_t queued_samples) {
    if (queued_samples >= c.target_samples) return 0;
    const uint32_t deficit = c.target_samples - queued_samples;
    const uint32_t frames = (deficit + kAxFrameSamples - 1) / kAxFrameSamples;
    return frames < c.cap_frames ? frames : c.cap_frames;
}

// nxaudio3 (2026-12-23): adaptive device pacing, NWIIU_AUDIO_DEVICE_ADAPT=1 (with DEVICE_CLOCK=1; default off).
// Why: frames_to_queue() refills only to a fixed 64 ms target, at most 8 AX frames (24 ms) per swap. The frames a swap
// queues are made during the next frame and reach the device at the next swap, so the device drains one whole swap
// interval T in between: with T > target (Switch hardware: 5-15 fps = 65-200 ms) the device runs dry every frame
// (hw21: 80 % of the buffers short, music choppy at every fps the console reaches).
// Here the queue target follows the measured swap interval (fast attack, slow release) and each swap produces what
// the device will play until the next landing plus the refill to the target:
//   est    = swap interval estimate (peak-hold, decays 1/8 per swap)
//   target = clamp(est + margin + est/4, base target, max)
//   frames = ceil((min(target + est, max) - queued) / 144), at most cap
// Production then runs at real-time rate whatever the frame rate (cost: the AX mix per real second, ~0.1 ms host per
// AX frame on HW = ~3.5 % of a core) and the queue never falls below about target - T (= the margin). The margin
// covers what the reported queue holds but the pump cannot use: two audout buffers in the device (43 ms) and the
// 1024-frame (21 ms) pop granule, so 64 ms + est/4 for frame-time jitter. Latency grows with T (~270 ms at 6 fps,
// ~470 ms at 4 fps);
// a stall longer than the queue still underruns (the pump's concealment covers 50 ms).
//   NWIIU_AUDIO_DEVICE_ADAPT=1            on
//   NWIIU_AUDIO_ADAPT_MAX_MS=800          queue ceiling (100..1300; the Switch ring holds 1365 ms). 4 fps with
//                                         +-30 % frame jitter needs ~2 x 325 + 64 + 81 ms
//   NWIIU_AUDIO_ADAPT_MARGIN_MS=64        fixed headroom over the interval estimate, + est/4 (5..200)
//   NWIIU_AUDIO_ADAPT_CAP=160             AX frames per swap at most (8..250; the runtime ring holds 256)
struct AdaptConfig {
    bool on{false};
    uint32_t max_samples{800 * 48};
    uint32_t margin_samples{64 * 48};
    uint32_t cap_frames{160};
};

inline AdaptConfig parse_adapt(const char* on, const char* max_ms, const char* margin_ms, const char* cap) {
    AdaptConfig a;
    a.on = on != nullptr && on[0] == '1';
    if (max_ms != nullptr) {
        long v = std::strtol(max_ms, nullptr, 10);
        v = v < 100 ? 100 : v > 1300 ? 1300 : v;
        a.max_samples = static_cast<uint32_t>(v) * 48;
    }
    if (margin_ms != nullptr) {
        long v = std::strtol(margin_ms, nullptr, 10);
        v = v < 5 ? 5 : v > 200 ? 200 : v;
        a.margin_samples = static_cast<uint32_t>(v) * 48;
    }
    if (cap != nullptr) {
        long v = std::strtol(cap, nullptr, 10);
        a.cap_frames = static_cast<uint32_t>(v < 8 ? 8 : v > 250 ? 250 : v);
    }
    return a;
}

class Adaptive {
public:
    // interval_ns: wall time since the previous call (0 on the first call); queued_samples: device queue now
    // (per channel). Returns the AX frames to queue this swap.
    uint32_t frames(const Config& base, const AdaptConfig& a, uint64_t interval_ns, uint32_t queued_samples) {
        uint64_t iv = interval_ns / 1'000'000ull * 48 + (interval_ns % 1'000'000ull) * 48 / 1'000'000ull;
        if (iv > a.max_samples) iv = a.max_samples;  // a long stall: count it as the ceiling, then decay
        const uint32_t s = static_cast<uint32_t>(iv);
        if (interval_ns == 0) {
        } else if (s >= est_) {
            est_ = s;
        } else {
            est_ -= (est_ - s) / 8;
        }
        const uint32_t margin = a.margin_samples + est_ / 4;
        uint32_t target = est_ + margin;
        if (target < base.target_samples) target = base.target_samples;
        if (target > a.max_samples) target = a.max_samples;
        target_ = target;
        uint32_t want = target + est_;
        if (want > a.max_samples) want = a.max_samples;
        if (want < target) want = target;
        if (queued_samples >= want) return last_ = 0;
        const uint32_t deficit = want - queued_samples;
        uint32_t n = (deficit + kAxFrameSamples - 1) / kAxFrameSamples;
        if (n > a.cap_frames) n = a.cap_frames;
        return last_ = n;
    }
    uint32_t estimate_samples() const { return est_; }
    uint32_t target_samples() const { return target_; }
    uint32_t last_frames() const { return last_; }

private:
    uint32_t est_{0};
    uint32_t target_{0};
    uint32_t last_{0};
};

// Beat-line totals for the Switch log (written on the guest thread, read by the beat: relaxed is enough).
struct AdaptStats {
    std::atomic<uint64_t> swaps{0};
    std::atomic<uint64_t> frames{0};
    std::atomic<uint32_t> target_ms{0};
    std::atomic<uint32_t> estimate_ms{0};
    std::atomic<uint32_t> queued_ms{0};
};
inline AdaptStats& adapt_stats() {
    static AdaptStats s;
    return s;
}

}  // namespace nwii::runtime::audiopace

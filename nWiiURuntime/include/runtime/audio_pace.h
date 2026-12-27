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

// kavintake (2026-12-24): bounded catch-up for the adaptive pacer, NWIIU_AUDIO_ADAPT_BOUND=1 (with DEVICE_CLOCK=1 +
// DEVICE_ADAPT=1; default off). Why (Kavsta STAGE-67 audio investigation, Color Splash EU on Switch HW): Adaptive
// raises its estimate at once on a long swap and asks for est + target, up to ADAPT_CAP (160 = 480 ms of guest audio)
// per swap. Every AX frame runs guest callbacks (and the game's stream decoding behind them), so a slow swap
// requests more guest work, which makes the next swap slower: a feedback loop. HW: ~77 AX requests/swap at 2.6 fps vs
// 11 at 30 fps in Ryujinx, with whole-run guest instructions per AX request about equal (~350k): the 6x guest work
// gap follows the AX requests. The word:
//   per swap at most ceil(min(interval, BOUND_MS) / 3 ms) + CATCHUP AX frames: production never exceeds real time over
//   the last interval and covers at most BOUND_MS of it. At >= 1000 / BOUND_MS fps nothing changes but the size of the
//   refill bursts (synthetic: 30 fps with 0-2 swaps of render lag, no underrun either way, bursts 34 -> 16 frames).
//   Below that the device plays less than real time (underrun / concealment) instead of the guest doing more work
//   per frame (10 fps: 63 % of real time at BOUND_MS=50). HW decides BOUND_MS (A/B 33 / 50 / 100).
// Optional, TRANSIT=1 (measure first, Kavsta's own caveat): also count audio popped into render-thread commands but
// not yet put to the device, and finished AX frames not yet popped, as queued. Synthetic: it removes the double fill
// (bursts 97 -> 33 at 10 fps with 2 swaps of lag) but the Adaptive target was tuned on the device queue alone, so
// with lag it under-fills (73 % vs 89 % of real time). The beat line reports transit_ms either way.
//   NWIIU_AUDIO_ADAPT_BOUND=1             on
//   NWIIU_AUDIO_ADAPT_BOUND_MS=50         real-time coverage per swap at most (10..1000)
//   NWIIU_AUDIO_ADAPT_CATCHUP=4           AX frames above that, for refill after a short stall (0..64)
//   NWIIU_AUDIO_ADAPT_TRANSIT=1           (with BOUND=1) count transit + ready audio as queued
struct BoundConfig {
    bool on{false};
    uint32_t cover_samples{50 * 48};
    uint32_t catchup_frames{4};
    bool transit{false};
};

inline BoundConfig parse_bound(const char* on, const char* bound_ms, const char* catchup,
                               const char* transit = nullptr) {
    BoundConfig b;
    b.on = on != nullptr && on[0] == '1' && on[1] == '\0';
    if (bound_ms != nullptr) {
        long v = std::strtol(bound_ms, nullptr, 10);
        v = v < 10 ? 10 : v > 1000 ? 1000 : v;
        b.cover_samples = static_cast<uint32_t>(v) * 48;
    }
    if (catchup != nullptr) {
        long v = std::strtol(catchup, nullptr, 10);
        b.catchup_frames = static_cast<uint32_t>(v < 0 ? 0 : v > 64 ? 64 : v);
    }
    b.transit = b.on && transit != nullptr && transit[0] == '1' && transit[1] == '\0';
    return b;
}

// Samples (per channel) the device will get without new AX work: device queue + transit + (ready + owed) frames.
inline uint32_t in_flight_samples(uint32_t device_samples, uint32_t transit_samples, uint32_t ready_frames,
                                  uint32_t owed_frames) {
    const uint64_t n = uint64_t{device_samples} + transit_samples +
                       (uint64_t{ready_frames} + owed_frames) * kAxFrameSamples;
    return n > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(n);
}

// Caps the frames Adaptive asked for. interval_ns 0 (first swap): CATCHUP frames only (no start-up burst).
inline uint32_t bound_frames(const BoundConfig& b, uint64_t interval_ns, uint32_t frames) {
    if (!b.on) return frames;
    uint64_t iv = interval_ns / 1'000'000ull * 48 + (interval_ns % 1'000'000ull) * 48 / 1'000'000ull;
    if (iv > b.cover_samples) iv = b.cover_samples;
    const uint64_t allowed = (iv + kAxFrameSamples - 1) / kAxFrameSamples + b.catchup_frames;
    return frames < allowed ? frames : static_cast<uint32_t>(allowed);
}

// Render-thread transit (samples per channel): added when the guest thread moves audio into a command, removed when
// the render thread puts it to the device. Saturates at 0 (a put without a matching add never wraps).
class Transit {
public:
    void add(uint32_t samples) { n_.fetch_add(samples, std::memory_order_relaxed); }
    void remove(uint32_t samples) {
        uint32_t cur = n_.load(std::memory_order_relaxed);
        while (!n_.compare_exchange_weak(cur, cur > samples ? cur - samples : 0u, std::memory_order_relaxed)) {
        }
    }
    uint32_t get() const { return n_.load(std::memory_order_relaxed); }

private:
    std::atomic<uint32_t> n_{0};
};

// nxaudio4 (2026-12-23): direct servicing, NWIIU_AUDIO_DIRECT=1 (with DEVICE_CLOCK=1; default off).
// Why (HW 12-23 with ADAPT=1): sound continuous in scenes, but (1) gaps at transitions: a load runs for seconds with
// no swap, and swaps were the only point that queued AX frames and pushed the mixed audio; (2) stutter at the 6-10 fps
// world map / levels with uneven frame times: the mixed frames reached the device only through the render thread
// (carried in the swap command), one or two render frames late, so one long frame drained the whole queue; (3) "pacing
// up and down": each swap queued 50-100 AX frames in one burst, run back to back, while on the console one AX frame
// (one interrupt, one frame callback that wakes the game's sound thread) comes every 3 ms.
// Here the scheduler's interrupt boundary (next to the guest alarms, Machine::run) is a service point every
// `period` of wall time, whether or not the game swaps: the guest thread pops the mixed frames straight into the
// device ring (one producer: swaps take the same path, nothing is carried by the render thread) and queues a few AX
// frames (at most `cap` per point = small bursts, interleaved with the guest's sound thread) to refill to the target.
//   gap    = wall time between service points (a host-blocking call, e.g. a file read or an inline shader build, is
//            a point-free gap), peak-held for 10 s (re-armed by any gap >= 7/8 of the peak), then released over ~4 s
//   target = clamp(margin + gap + gap/4, floor, max); in a LOAD-BLOCK episode at least `load floor` (pre-buffer)
//   frames = ceil((target - queued - owed) / 144), at most cap
// No rate change anywhere: the device plays at 48 kHz exactly; a gap longer than the queue underruns (concealment).
//   NWIIU_AUDIO_DIRECT=1                on
//   NWIIU_AUDIO_DIRECT_PERIOD_MS=6      service point spacing (2..50)
//   NWIIU_AUDIO_DIRECT_CAP=6            AX frames per point at most (1..64; 6 per 6 ms = 3x real time to catch up)
//   NWIIU_AUDIO_DIRECT_FLOOR_MS=160     queue target floor (40..800)
//   NWIIU_AUDIO_DIRECT_LOAD_MS=500      target floor while a LOAD-BLOCK episode is open (0 = off, ..1200)
//   (NWIIU_AUDIO_ADAPT_MAX_MS / _MARGIN_MS shared with ADAPT: ceiling 800, margin 64)
// nxaudio5 (2026-12-23):
//   NWIIU_AUDIO_DIRECT_PERIOD_MS=P without _CAP: cap = max(6, P) AX frames (keeps the 3x real-time catch-up rate;
//                                       a longer period with cap 6 would starve: 6 x 3 ms per 20 ms < real time)
//   NWIIU_AUDIO_DIRECT_GAP_CAP_MS=G     point-free gaps longer than G count as G (0 = off). With the transition fade
//                                       / stall loop on (nx/audio_transition.h) a load-length gap is a transition the
//                                       pump handles; letting it raise the target held ~800 ms of latency for 10 s.
struct DirectConfig {
    bool on{false};
    uint64_t period_ns{6'000'000};
    uint32_t cap_frames{6};
    uint32_t floor_samples{160 * 48};
    uint32_t load_floor_samples{500 * 48};
    uint64_t gap_cap_ns{0};
};

inline DirectConfig parse_direct(const char* on, const char* period_ms, const char* cap, const char* floor_ms,
                                 const char* load_ms) {
    DirectConfig d;
    d.on = on != nullptr && on[0] == '1';
    auto clampl = [](const char* s, long lo, long hi) {
        long v = std::strtol(s, nullptr, 10);
        return v < lo ? lo : v > hi ? hi : v;
    };
    if (period_ms != nullptr) d.period_ns = static_cast<uint64_t>(clampl(period_ms, 2, 50)) * 1'000'000ull;
    if (cap != nullptr) d.cap_frames = static_cast<uint32_t>(clampl(cap, 1, 64));
    else if (d.period_ns / 1'000'000ull > d.cap_frames) d.cap_frames = static_cast<uint32_t>(d.period_ns / 1'000'000ull);
    if (floor_ms != nullptr) d.floor_samples = static_cast<uint32_t>(clampl(floor_ms, 40, 800)) * 48;
    if (load_ms != nullptr) d.load_floor_samples = static_cast<uint32_t>(clampl(load_ms, 0, 1200)) * 48;
    return d;
}
inline void parse_direct_gap_cap(DirectConfig& d, const char* gap_cap_ms) {
    if (gap_cap_ms == nullptr) return;
    long v = std::strtol(gap_cap_ms, nullptr, 10);
    v = v < 0 ? 0 : v > 5000 ? 5000 : v;
    d.gap_cap_ns = static_cast<uint64_t>(v) * 1'000'000ull;
}

class Direct {
public:
    // gap_ns: wall time since the previous service point (0 on the first); queued_samples: device queue + AX frames
    // still owed by the guest (per channel); loading: a LOAD-BLOCK episode is open. Returns the AX frames to queue.
    uint32_t frames(const DirectConfig& d, const AdaptConfig& a, uint64_t gap_ns, uint32_t queued_samples,
                    bool loading) {
        if (d.gap_cap_ns != 0 && gap_ns > d.gap_cap_ns) gap_ns = d.gap_cap_ns;  // nxaudio5
        uint64_t g = gap_ns / 1'000'000ull * 48 + (gap_ns % 1'000'000ull) * 48 / 1'000'000ull;
        if (g > a.max_samples) g = a.max_samples;
        const uint32_t s = static_cast<uint32_t>(g);
        const uint64_t ms = gap_ns / 1'000'000ull < 2000 ? gap_ns / 1'000'000ull : 2000;
        if (gap_ns == 0) {
        } else if (s >= est_ * 7 / 8) {  // a gap near the peak re-arms the hold
            if (s > est_) est_ = s;
            held_ms_ = 0;
        } else if (held_ms_ < kHoldMs) {
            held_ms_ += static_cast<uint32_t>(ms);  // hold the peak for kHoldMs of wall time
        } else {
            // then release proportional to elapsed time: (est - s) * gap / 4 s; never stuck by rounding
            uint32_t dec = static_cast<uint32_t>(static_cast<uint64_t>(est_ - s) * ms / 4000);
            if (dec == 0) dec = 1;
            est_ -= dec;
        }
        uint32_t target = a.margin_samples + est_ + est_ / 4;
        if (target < d.floor_samples) target = d.floor_samples;
        if (loading && target < d.load_floor_samples) target = d.load_floor_samples;
        if (target > a.max_samples) target = a.max_samples;
        target_ = target;
        if (queued_samples >= target) return last_ = 0;
        uint32_t n = (target - queued_samples + kAxFrameSamples - 1) / kAxFrameSamples;
        if (n > d.cap_frames) n = d.cap_frames;
        return last_ = n;
    }
    uint32_t estimate_samples() const { return est_; }
    uint32_t target_samples() const { return target_; }
    uint32_t last_frames() const { return last_; }
    static constexpr uint32_t kHoldMs = 10'000;

private:
    uint32_t est_{0};
    uint32_t target_{0};
    uint32_t last_{0};
    uint32_t held_ms_{0};
};

// nxaudiofix (2026-12-26, fableaudio plan item 2): real-time tick with a fixed latency, NWIIU_AUDIO_DIRECT_TICK=1
// (with DIRECT=1; default off). Direct sizes its refill from a peak-held gap estimate and a load floor, so the target
// swings 160 -> 500 -> 800 ms and production follows the swings (up to 3x real time, then under real time): the sound
// runs ahead and behind the picture ("pacing up and down"). As in the native titles (MK8D nn::atk: the renderer clock
// is the only clock, a missed frame is skipped, never caught up) Tick produces exactly real time:
//   due    = floor(wall since the first point / 3 ms) - frames already requested
//   due    beyond the target's depth (160 ms; at least 30 ms): the device underran for that time, so the older ticks
//          are skipped and counted (skipped_frames), never made up. A shorter gap is covered by the queue and made up
//          at <= 1.5x (a 30 ms bound, as first designed, skipped ticks after every 40 ms frame spike the queue covered)
//   trim   level = queue (device + owed) + due frames; more than 24 ms above the target: one due frame is skipped this point;
//          more than 24 ms below: one frame beyond due (the queue is filled back at <= 1 frame per point)
//   frames = min(due +- trim, max(3, 1.5 x the time since the previous point))  (1.5x real time at most)
// The target is fixed (NWIIU_AUDIO_DIRECT_FLOOR_MS, default 160): no load floor, no gap hold. DirectGuard's
// owed >= cap rule still applies after this; commit() books what was really queued.
class Tick {
public:
    static constexpr uint64_t kFrameNs = kAxFrameSamples * 1'000'000ull / 48;  // 3 ms
    static constexpr uint32_t kMaxBehind = 10;                                 // 30 ms floor
    static constexpr uint32_t kMaxPerPoint = 3;
    static constexpr uint32_t kTrimSamples = 24 * 48;
    uint32_t frames(uint64_t now_ns, uint32_t queued_samples, uint32_t target_samples) {
        if (start_ns_ == 0) start_ns_ = now_ns == 0 ? 1 : now_ns;
        const uint64_t ticks = now_ns > start_ns_ ? (now_ns - start_ns_) / kFrameNs : 0;
        uint64_t due = ticks > booked_ ? ticks - booked_ : 0;
        // a gap the queue covered is made up (the device played queued audio); beyond the queue's depth the device
        // underran and that time is gone: skip it, never make it up
        const uint64_t behind = target_samples / kAxFrameSamples > kMaxBehind ? target_samples / kAxFrameSamples : kMaxBehind;
        if (due > behind) {
            skipped_ += due - behind;
            booked_ += due - behind;
            due = behind;
        }
        real_due_ = due;
        // the level the queue will have once the due ticks are made: independent of how long the last gap was
        const uint64_t level = uint64_t{queued_samples} + due * kAxFrameSamples;
        if (level > target_samples + kTrimSamples && due > 0) {
            ++skipped_;  // shrink latency by one frame: this tick is never made
            ++booked_;
            --due;
            real_due_ = due;
            ++trims_down_;
        } else if (level + kTrimSamples < target_samples) {
            ++due;  // one frame beyond real time, not booked against the clock (commit books real_due_ at most)
            ++trims_up_;
        }
        // ceiling: never queue past target + 24 ms. When the device does not drain (audout not started yet, a stalled
        // pump) the due ticks are skipped instead of piling up (rig aufix3: the queue filled the 1.4 s ring at boot)
        const uint64_t room = queued_samples < target_samples + kTrimSamples
            ? (target_samples + kTrimSamples - queued_samples) / kAxFrameSamples : 0;
        if (due > room) {
            const uint64_t over = due - room;
            const uint64_t real_over = over < real_due_ ? over : real_due_;
            skipped_ += real_over;
            booked_ += real_over;
            real_due_ -= real_over;
            due = room;
        }
        // at most 1.5x the time since the previous point (>= 3 frames): with 6 ms points that is 3 frames; a point
        // after a 17 ms gap may make 8 (a flat cap of 3 fell under real time once points came every 9+ ms)
        const uint64_t gap = last_ns_ != 0 && now_ns > last_ns_ ? now_ns - last_ns_ : 0;
        last_ns_ = now_ns;
        uint64_t cap = gap * 3 / 2 / kFrameNs;
        if (cap < kMaxPerPoint) cap = kMaxPerPoint;
        return last_ = static_cast<uint32_t>(due < cap ? due : cap);
    }
    // frames really queued this point: the clock advances by them, but never by the trim's extra frame
    void commit(uint32_t queued) { booked_ += queued < real_due_ ? queued : real_due_; }
    uint64_t skipped_frames() const { return skipped_; }
    uint64_t trims_up() const { return trims_up_; }
    uint64_t trims_down() const { return trims_down_; }

private:
    uint64_t start_ns_{0};
    uint64_t booked_{0};
    uint64_t skipped_{0};
    uint64_t trims_up_{0}, trims_down_{0};
    uint64_t real_due_{0};
    uint64_t last_ns_{0};
    uint32_t last_{0};
};

// nxaudiodirect (2026-12-24, fablepace brief B): DIRECT on the parallel scheduler of the best line.
// Where the point runs: only on the host worker that serves Cafe core 0 (with NWIIU_GUEST_CORES=2 that is the
// Cafe 0+2 worker; with one host thread it is the only worker). Main's worker (Cafe core 1) is the thread that
// blocks in host calls (render-ring waits, swap pacing), so a point there stops whenever main stalls; the Cafe 0+2
// worker keeps its rounds (idle parks wake every 2 ms) and so keeps producing while main's frame swings 50 -> 83 ms.
// The swap stays a point too (main's worker, under the gate like the scheduler point: one producer at a time).
inline bool point_worker(uint8_t worker_cores) { return (worker_cores & 1u) != 0; }

// Backlog guard (the audio4 rig freeze under SIGSTOP throttle: AX frames piled up faster than the guest ran them).
//   - never queue while the guest still owes >= cap AX frames (owed stays below 2 x cap);
//   - slow guest: 5 consecutive 200 ms windows (1 s) in which the guest made < 90 % of real time while owing >= cap
//     frames switch to 25 % of real time for at least 1.5 s; then normal-rate windows probe again. Windows longer
//     than 4 x 200 ms (a host block, a load) give no verdict. One short window is not enough: a guest that makes
//     1.25 x while running but waits 0-40 ms per frame dips under 90 % in single windows and keeps up overall
//     (nx_audio_direct_test rate 1.25 underran with a one-window rule).
//   NWIIU_AUDIO_DIRECT_SLOW=0   switch the slow-guest rate off (the owed >= cap rule always holds)
struct GuardConfig {
    bool slow_on{true};
    uint64_t window_ns{200'000'000};
    uint32_t min_pct{90};
    uint32_t slow_pct{25};
    uint64_t slow_ns{1'500'000'000};
    uint32_t behind_windows{5};
};
inline GuardConfig parse_guard(const char* slow) {
    GuardConfig g;
    g.slow_on = !(slow != nullptr && slow[0] == '0');
    return g;
}

class DirectGuard {
public:
    // now_ns / gap_ns: this point's time and the gap since the previous point; made: AX frames the guest finished
    // since the previous point; owed: AX frames queued to the guest and not begun; want: Direct::frames.
    uint32_t limit(const GuardConfig& g, const DirectConfig& d, uint64_t now_ns, uint64_t gap_ns, uint32_t made,
                   uint32_t owed, uint32_t want) {
        if (win_start_ == 0) win_start_ = now_ns;
        win_made_ += made;
        const uint64_t span = now_ns - win_start_;
        if (span >= g.window_ns) {
            if (span <= g.window_ns * 4) {
                const uint64_t real_frames = span / (kAxFrameSamples * 1'000'000ull / 48);  // 3 ms per AX frame
                const bool behind = g.slow_on && uint64_t{win_made_} * 100 < real_frames * g.min_pct &&
                                    owed >= d.cap_frames;
                behind_run_ = behind ? behind_run_ + 1 : 0;
                if (behind_run_ >= g.behind_windows || (slow_ && behind)) {
                    if (!slow_) ++slow_entries_;
                    slow_ = true;
                    slow_until_ = now_ns + g.slow_ns;
                } else if (slow_ && now_ns >= slow_until_) {
                    slow_ = false;
                    behind_run_ = 0;
                }
            } else {
                behind_run_ = 0;
            }
            win_start_ = now_ns;
            win_made_ = 0;
        }
        if (owed >= d.cap_frames) {
            ++backlog_skips_;
            return 0;
        }
        if (!slow_) {
            credit_ = 0;
            return want;
        }
        // 25 % of real time over the gap, carried as a fraction (in 1/1000 frames)
        credit_ += gap_ns * g.slow_pct / 100 / (kAxFrameSamples * 1'000ull / 48);
        if (credit_ > uint64_t{d.cap_frames} * 1000) credit_ = uint64_t{d.cap_frames} * 1000;
        uint32_t n = static_cast<uint32_t>(credit_ / 1000);
        if (n > want) n = want;
        credit_ -= uint64_t{n} * 1000;
        return n;
    }
    bool slow() const { return slow_; }
    uint64_t slow_entries() const { return slow_entries_; }
    uint64_t backlog_skips() const { return backlog_skips_; }

private:
    uint64_t win_start_{0};
    uint32_t win_made_{0};
    bool slow_{false};
    uint32_t behind_run_{0};
    uint64_t slow_until_{0};
    uint64_t credit_{0};
    uint64_t slow_entries_{0};
    uint64_t backlog_skips_{0};
};

// Beat-line totals for the Switch log (written on the guest thread, read by the beat: relaxed is enough).
struct AdaptStats {
    std::atomic<uint64_t> swaps{0};
    std::atomic<uint64_t> frames{0};
    std::atomic<uint32_t> target_ms{0};
    std::atomic<uint32_t> estimate_ms{0};
    std::atomic<uint32_t> queued_ms{0};
    std::atomic<uint32_t> transit_ms{0};  // kavintake: render-thread audio not yet put (BOUND=1 only)
    std::atomic<uint64_t> points{0};       // nxaudio4: direct service points (swaps included)
    std::atomic<uint64_t> point_frames{0};
    std::atomic<uint32_t> max_gap_ms{0};   // longest point-free gap since the last beat (the beat resets it)
    std::atomic<uint64_t> service_ns{0};   // nxaudio5: host time inside the direct service (pop+push, controller, queueing)
    std::atomic<uint64_t> backlog_skips{0};  // nxaudiodirect: points that queued nothing because owed >= cap
    std::atomic<uint64_t> slow_entries{0};   // nxaudiodirect: slow-guest episodes (25 % rate)
    std::atomic<uint64_t> skipped_cb{0};     // nxaudiodirect: scheduler points deferred while a callback was borrowed
    std::atomic<uint64_t> meter_drop_ms{0};
    std::atomic<uint64_t> tick_skipped_ms{0};  // nxaudiofix: real-time ticks skipped (TICK=1; never made up)  // nxaudiofix: audio the wp12 cushion Meter dropped (total; 0 = none)
};
inline AdaptStats& adapt_stats() {
    static AdaptStats s;
    return s;
}

}  // namespace nwii::runtime::audiopace

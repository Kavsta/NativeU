// Host audio output: underrun accounting and a jitter cushion (wp12).
//
// The runtime produces Cafe audio on the guest/render side and hands it to the
// host stream once per swap (or once per recorded frame on the render thread).
// The host device pulls on its own thread at a fixed rate. Without headroom in
// the stream, any frame longer than one device period (a shader build burst,
// a hitch, a load) leaves the device with nothing to play: an audible gap
// ("judder"). Small production/consumption rate mismatches (800 samples per
// 59.94 Hz vblank = 47952 Hz against a 48000 Hz device) drain the stream the
// same way, a little at a time.
//
// NWIIU_AUDIO_CUSHION_MS=<ms> (default off): keep about <ms> of audio queued in
// the host stream. Policy (pure, unit-tested in audio_out_test):
//   * first put, and the first put after the device starved: pad silence in
//     front so the stream holds at least the cushion afterwards (one gap at
//     most per starvation, never a run of tiny gaps);
//   * drift: playback rate is nudged by at most +-0.5 % (inaudible) while the
//     queue is above 2x / below 1/2 of the cushion, so the cushion holds
//     against small rate mismatches and catch-up bursts drain away;
//   * the queue never grows past a hard ceiling (4x cushion + one put): a put
//     that would exceed it is dropped (bounded latency).
// NWIIU_AUDIO_STATS=1 (diagnostic) prints one AUDIO-OUT line per wall second:
// device underruns/starved ms (from the stream's get callback), queued ms
// min/max, longest gap between puts, padded/dropped ms and the rate ratio.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime::audioout {

// 48 kHz, stereo, s16.
constexpr uint32_t kBytesPerMs = 48 * 2 * 2;
constexpr uint32_t kFrameBytes = 4;

inline uint32_t parse_cushion_ms(const char* value) {
    if (value == nullptr || *value == 0) return 0;
    char* end = nullptr;
    const unsigned long ms = std::strtoul(value, &end, 10);
    if (end == value || *end != 0) return 0;
    return static_cast<uint32_t>(std::min<unsigned long>(ms, 500));
}

// nxaudiofix (12-26): device-paced production (NWIIU_AUDIO_DEVICE_CLOCK=1, runtime/audio_pace.h) sizes the queue
// itself (DIRECT: 160-800 ms). The cushion's hard ceiling (4x cushion + one put) would then drop most puts once the
// queue passes 240 ms (cushion 60), so audio was made at up to 2.3x real time and thrown away in 3 ms slices: the
// Switch "too fast / stuttery" sound. The cushion only applies without the device clock.
inline uint32_t effective_cushion_ms(uint32_t cushion_ms, bool device_clock) { return device_clock ? 0 : cushion_ms; }

struct PutPlan {
    uint32_t pad_bytes = 0;   // silence to put before the data
    bool drop = false;        // skip this put (hard ceiling)
    float ratio = 1.0f;       // playback frequency ratio to set
};

class Meter {
public:
    explicit Meter(uint32_t cushion_ms = 0) : cushion_(cushion_ms * kBytesPerMs) {}

    uint32_t cushion_bytes() const { return cushion_.load(std::memory_order_relaxed); }
    uint32_t ceiling_bytes(uint32_t put_bytes) const { return cushion_bytes() * 4 + put_bytes; }

    // macyoshi-tvaudio (audio_route.h): the output device changed and wants another cushion. Producer thread. A larger
    // cushion is padded up to on the next put (one gap at the route change, not a run of underruns after it).
    void set_cushion_ms(uint32_t ms) {
        const uint32_t bytes = std::min<uint32_t>(ms, 500) * kBytesPerMs;
        const uint32_t old = cushion_.exchange(bytes, std::memory_order_relaxed);
        if (bytes > old) repad_ = true;
        if (bytes == 0) ratio_ = 1.0f;  // no cushion, no nudging
        else if (bytes < old) ratio_ = 1.005f;  // drain to the smaller cushion (released once at or below it)
    }

    float ratio() const { return ratio_; }

    // macyoshi-tvaudio: one AUDIO-UNDERRUN line when the device starved since the last line, at most every
    // `interval_ns` (the first one at once). Empty when nothing is due. Producer thread.
    std::string underrun_line(int64_t now_ns, int64_t interval_ns = 10'000'000'000) {
        const uint64_t underruns = underruns_.load(std::memory_order_relaxed);
        if (underruns == report_underruns_) return {};
        if (report_ns_ != 0 && now_ns - report_ns_ < interval_ns) return {};
        const uint64_t starved = starved_bytes_.load(std::memory_order_relaxed);
        char line[256];
        std::snprintf(line, sizeof line, "AUDIO-UNDERRUN total=%llu (+%llu) starved_ms=%.1f (+%.1f) cushion_ms=%u",
                      static_cast<unsigned long long>(underruns),
                      static_cast<unsigned long long>(underruns - report_underruns_), ms(starved),
                      ms(starved - report_starved_), cushion_bytes() / kBytesPerMs);
        report_underruns_ = underruns;
        report_starved_ = starved;
        report_ns_ = now_ns;
        return line;
    }

    // Device side (host audio thread): `additional` = bytes the stream lacked
    // for this pull, `total` = bytes pulled. Pulls before the first put are
    // the device starting up, not underruns.
    void on_pull(int additional, int total) {
        if (!started_.load(std::memory_order_acquire) || total <= 0) return;
        pulled_bytes_.fetch_add(static_cast<uint64_t>(total), std::memory_order_relaxed);
        if (additional <= 0) return;
        starved_bytes_.fetch_add(static_cast<uint64_t>(additional), std::memory_order_relaxed);
        // A resampling stream (ratio != 1) may ask for a few look-ahead frames
        // beyond what it consumes; more than 16 frames short is a real gap.
        if (additional > 64) {
            underruns_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // Producer side: called before putting `bytes` with `queued` bytes still
    // in the stream at `now_ns`.
    PutPlan plan_put(uint32_t bytes, uint32_t queued, int64_t now_ns) {
        PutPlan plan;
        if (last_put_ns_ != 0 && now_ns > last_put_ns_) {
            max_gap_ns_ = std::max<int64_t>(max_gap_ns_, now_ns - last_put_ns_);
        }
        last_put_ns_ = now_ns;
        min_queued_ = std::min(min_queued_, queued);
        max_queued_ = std::max(max_queued_, queued);
        const uint64_t underruns = underruns_.load(std::memory_order_relaxed);
        const bool starved = underruns != underruns_seen_;
        underruns_seen_ = underruns;
        const bool first = !started_.load(std::memory_order_relaxed);
        started_.store(true, std::memory_order_release);
        const uint32_t cushion = cushion_bytes();
        const bool repad = repad_;
        repad_ = false;
        if (cushion == 0) {
            put_bytes_ += bytes;
            return plan;
        }
        if (queued + bytes > ceiling_bytes(bytes)) {
            plan.drop = true;
            dropped_bytes_ += bytes;
        } else {
            if ((first || starved || repad) && queued + bytes < cushion) {
                plan.pad_bytes = (cushion - queued - bytes) / kFrameBytes * kFrameBytes;
                padded_bytes_ += plan.pad_bytes;
            }
            put_bytes_ += bytes;
        }
        const uint32_t after = plan.drop ? queued : queued + plan.pad_bytes + bytes;
        if (after > cushion * 2) {
            ratio_ = 1.005f;
        } else if (after < cushion / 2) {
            ratio_ = 0.995f;
        } else if ((ratio_ > 1.0f && after <= cushion) || (ratio_ < 1.0f && after >= cushion)) {
            ratio_ = 1.0f;  // back at the target: stop nudging (hysteresis)
        }
        plan.ratio = ratio_;
        return plan;
    }

    // One stats line per wall second (or `force`); empty when not yet due.
    std::string stats_line(int64_t now_ns, bool force = false) {
        if (stat_ns_ == 0) {
            stat_ns_ = now_ns;
            return {};
        }
        if (!force && now_ns - stat_ns_ < 1'000'000'000) return {};
        const double secs = static_cast<double>(now_ns - stat_ns_) / 1e9;
        stat_ns_ = now_ns;
        const uint64_t underruns = underruns_.load(std::memory_order_relaxed);
        const uint64_t starved = starved_bytes_.load(std::memory_order_relaxed);
        const uint64_t pulled = pulled_bytes_.load(std::memory_order_relaxed);
        char line[512];
        std::snprintf(line, sizeof line,
            "AUDIO-OUT underruns=%llu (+%llu) starved_ms=%.1f (+%.1f) queued_ms=%.1f..%.1f "
            "put_gap_max_ms=%.1f put_ms/s=%.0f pulled_ms/s=%.0f pad_ms=%.1f drop_ms=%.1f ratio=%.3f "
            "cushion_ms=%u",
            static_cast<unsigned long long>(underruns),
            static_cast<unsigned long long>(underruns - stat_underruns_),
            ms(starved), ms(starved - stat_starved_),
            min_queued_ == UINT32_MAX ? 0.0 : ms(min_queued_), ms(max_queued_),
            static_cast<double>(max_gap_ns_) / 1e6,
            ms(put_bytes_ - stat_put_) / secs, ms(pulled - stat_pulled_) / secs,
            ms(padded_bytes_), ms(dropped_bytes_), static_cast<double>(ratio_),
            cushion_bytes() / kBytesPerMs);
        stat_underruns_ = underruns;
        stat_starved_ = starved;
        stat_put_ = put_bytes_;
        stat_pulled_ = pulled;
        min_queued_ = UINT32_MAX;
        max_queued_ = 0;
        max_gap_ns_ = 0;
        return line;
    }

    uint64_t underruns() const { return underruns_.load(std::memory_order_relaxed); }
    uint64_t padded_bytes() const { return padded_bytes_; }
    uint64_t dropped_bytes() const { return dropped_bytes_; }

private:
    static double ms(uint64_t bytes) { return static_cast<double>(bytes) / kBytesPerMs; }

    std::atomic<uint32_t> cushion_;
    bool repad_ = false;
    std::atomic<bool> started_{false};
    std::atomic<uint64_t> underruns_{0};
    std::atomic<uint64_t> starved_bytes_{0};
    std::atomic<uint64_t> pulled_bytes_{0};
    uint64_t underruns_seen_ = 0;
    uint64_t put_bytes_ = 0;
    uint64_t padded_bytes_ = 0;
    uint64_t dropped_bytes_ = 0;
    float ratio_ = 1.0f;
    int64_t last_put_ns_ = 0;
    int64_t max_gap_ns_ = 0;
    uint32_t min_queued_ = UINT32_MAX;
    uint32_t max_queued_ = 0;
    int64_t stat_ns_ = 0;
    uint64_t stat_underruns_ = 0;
    uint64_t stat_starved_ = 0;
    uint64_t stat_put_ = 0;
    uint64_t stat_pulled_ = 0;
    uint64_t report_underruns_ = 0;
    uint64_t report_starved_ = 0;
    int64_t report_ns_ = 0;
};

}  // namespace nwii::runtime::audioout

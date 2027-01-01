// asa-audio-1231: AX diagnostics (logging only, default off).
//
// NWIIU_AUDIO_STATS=1 (with the AUDIO-OUT line of runtime/audio_out.h): AxGap measures the wall time between two
// finished AX frames (TV final mix captured for the host). A guest thread that stalls (a scene load, a long frame)
// stops AX production; the gap shows how long. `ax_gap_max_ms` = longest gap in the stats window,
// `ax_gaps_50ms` = gaps over 50 ms since start (a swap-paced burst of AX frames has gaps of one swap, ~17-33 ms).
//
// NWIIU_AUDIO_MIX_TRACE=1: the mix as the game set it, to compare dialog and music levels with what reaches the
// host. One `AX-MIX` line per ~1 s of AX frames: RMS in dBFS of every TV channel (L R Ls Rs C Sub), both DRC
// (GamePad) devices (4 channels each) and the three TV aux sends (each = the sum of its 6 channels), plus the host
// output L/R. Mix columns are pre-clamp bus values (can read above 0 dB); the window is counted in host frames, so
// mix and host columns cover about the same span. One `AX-VOICE` line
// whenever a playing voice's routing changes (volume, TV / DRC main-bus gains, aux sends); a voice slot that stops
// is forgotten, so the next sound in it prints again. At most kMaxVoiceLines lines per process (the cap never resets).
#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace nwii::runtime::audiodiag {

class AxGap {
public:
    static constexpr int64_t kLongNs = 50'000'000;
    void record(int64_t now_ns) {
        const int64_t prev = last_.exchange(now_ns, std::memory_order_relaxed);
        if (prev == 0 || now_ns <= prev) return;
        const int64_t gap = now_ns - prev;
        int64_t seen = max_.load(std::memory_order_relaxed);
        while (gap > seen && !max_.compare_exchange_weak(seen, gap, std::memory_order_relaxed)) {}
        if (gap > kLongNs) long_.fetch_add(1, std::memory_order_relaxed);
    }
    // Longest gap since the last take (ns); resets the window.
    int64_t take_max() { return max_.exchange(0, std::memory_order_relaxed); }
    uint64_t long_gaps() const { return long_.load(std::memory_order_relaxed); }

private:
    std::atomic<int64_t> last_{0};
    std::atomic<int64_t> max_{0};
    std::atomic<uint64_t> long_{0};
};

inline AxGap& ax_gap() {
    static AxGap gap;
    return gap;
}

// RMS of `sum_sq` over `count` samples as dBFS against int16 full scale; -99 for silence / nothing.
inline double dbfs(double sum_sq, uint64_t count) {
    if (count == 0 || !(sum_sq > 0)) return -99.0;
    const double rms = std::sqrt(sum_sq / static_cast<double>(count));
    const double db = 20.0 * std::log10(rms / 32768.0);
    return db < -99.0 ? -99.0 : db;
}

// Energy per channel over a window of AX frames. Channel groups: TV 6, DRC0 4, DRC1 4, aux A/B/C (TV, summed
// over channels) = the voice mix (main bus); host out L/R; DRC final mix L/R (after the game's DRC final-mix
// callback: what the GamePad speaker would play; the host does not play it). A game that mixes in software
// (Unity) writes its sound in the final-mix callback, so the voice-mix columns can be silent while out is not.
struct MixEnergy {
    static constexpr size_t kTv = 0, kDrc0 = 6, kDrc1 = 10, kAux = 14, kOut = 17, kDrcFinal = 19, kCount = 21;
    std::array<double, kCount> sum{};
    uint64_t samples = 0;        // per channel, mix side
    uint64_t out_samples = 0;    // per channel, host side
    uint64_t drcf_samples = 0;   // per channel, DRC final mix
    uint32_t frames = 0;

    void add(size_t channel, double value) { sum[channel] += value * value; }
    std::string line() const {
        char buf[600];
        const auto d = [&](size_t c) {
            return dbfs(sum[c], c >= kDrcFinal ? drcf_samples : c >= kOut ? out_samples : samples);
        };
        std::snprintf(buf, sizeof buf,
            "AX-MIX frames=%u tv_db=%.1f,%.1f,%.1f,%.1f,%.1f,%.1f drc0_db=%.1f,%.1f,%.1f,%.1f "
            "drc1_db=%.1f,%.1f,%.1f,%.1f aux_db=%.1f,%.1f,%.1f out_db=%.1f,%.1f drcfinal_db=%.1f,%.1f",
            frames, d(0), d(1), d(2), d(3), d(4), d(5), d(6), d(7), d(8), d(9), d(10), d(11), d(12), d(13),
            d(14), d(15), d(16), d(17), d(18), d(19), d(20));
        return buf;
    }
};

// Routing of one voice as the game set it: volume, TV main-bus gains per channel, DRC0 main-bus gains,
// TV aux A/B/C sends summed over channels. Gains are AX 1.15 (0x8000 = 1.0).
struct VoiceRoute {
    uint16_t volume = 0;
    std::array<uint16_t, 6> tv{};
    std::array<uint16_t, 4> drc{};
    std::array<uint32_t, 3> aux{};
    bool operator==(const VoiceRoute&) const = default;
};

inline std::string voice_line(uint32_t index, uint16_t format, uint32_t rate_hz, const VoiceRoute& r) {
    char buf[320];
    std::snprintf(buf, sizeof buf,
        "AX-VOICE v=%u fmt=%04X rate=%u vol=%04X tv=%04X,%04X,%04X,%04X,%04X,%04X drc0=%04X,%04X,%04X,%04X "
        "aux=%X,%X,%X",
        index, format, rate_hz, r.volume, r.tv[0], r.tv[1], r.tv[2], r.tv[3], r.tv[4], r.tv[5], r.drc[0], r.drc[1],
        r.drc[2], r.drc[3], r.aux[0], r.aux[1], r.aux[2]);
    return buf;
}

// Remembers the last printed route per voice; `changed` is true (and stores it) when a voice's route differs from
// the last printed one, at most kMaxVoiceLines times in total.
template <size_t N>
class VoiceLog {
public:
    static constexpr uint32_t kMaxVoiceLines = 4000;
    bool changed(size_t index, const VoiceRoute& route) {
        if (index >= N || printed_ >= kMaxVoiceLines) return false;
        if (seen_[index] && last_[index] == route) return false;
        seen_[index] = true;
        last_[index] = route;
        ++printed_;
        return true;
    }
    void forget(size_t index) {
        if (index < N) seen_[index] = false;
    }
    uint32_t printed() const { return printed_; }

private:
    std::array<VoiceRoute, N> last_{};
    std::array<bool, N> seen_{};
    uint32_t printed_ = 0;
};

}  // namespace nwii::runtime::audiodiag

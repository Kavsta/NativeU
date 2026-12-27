#pragma once
// nxbest3 (2026-12-22): single-producer / single-consumer ring of stereo s16 frames between the runtime (producer:
// SDL_PutAudioStreamData on the render/guest side) and the audout pump thread (consumer). Pure, unit tested
// (tests/nx_audio_ring_test.cpp). The pump never waits for data: a short ring is played out with silence and the
// missing time is dropped (no catch-up later); a full ring drops the newest input (bounded latency).
// nxaudio2: optional underrun concealment (set_conceal): the missing part repeats the last ~30 ms of real audio as a
// seam-crossfaded loop (bounded to ~50 ms, then a 10 ms fade to silence) and crossfades back into real data.

#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nwii::nx::audio {

class Ring {
public:
    explicit Ring(uint32_t frames) : data_(static_cast<size_t>(round_up(frames)) * 2, 0), mask_(round_up(frames) - 1) {}
    uint32_t capacity() const { return mask_ + 1; }
    uint32_t queued() const {
        return static_cast<uint32_t>(head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire));
    }
    // Producer: copies up to `frames` stereo frames, returns how many fit.
    uint32_t push(const int16_t* src, uint32_t frames) {
        const uint64_t head = head_.load(std::memory_order_relaxed);
        const uint64_t tail = tail_.load(std::memory_order_acquire);
        const uint32_t room = capacity() - static_cast<uint32_t>(head - tail);
        const uint32_t n = frames < room ? frames : room;
        for (uint32_t i = 0; i < n; ++i) {
            const size_t at = static_cast<size_t>((head + i) & mask_) * 2;
            data_[at] = src[i * 2];
            data_[at + 1] = src[i * 2 + 1];
        }
        head_.store(head + n, std::memory_order_release);
        dropped_ += frames - n;
        return n;
    }
    // nxaudio5: producer position (frames ever pushed); the consumer sees whether anything arrived since its last look.
    uint64_t head() const { return head_.load(std::memory_order_acquire); }
    // nxaudio5 consumer: pops up to `frames` real frames (no concealment, no fill, no gain), returns how many.
    uint32_t pop_real(int16_t* out, uint32_t frames) {
        const uint64_t tail = tail_.load(std::memory_order_relaxed);
        const uint64_t head = head_.load(std::memory_order_acquire);
        const uint32_t have = static_cast<uint32_t>(head - tail);
        const uint32_t n = frames < have ? frames : have;
        for (uint32_t i = 0; i < n; ++i) {
            const size_t at = static_cast<size_t>((tail + i) & mask_) * 2;
            out[i * 2] = data_[at];
            out[i * 2 + 1] = data_[at + 1];
        }
        tail_.store(tail + n, std::memory_order_release);
        return n;
    }
    // nxaudio5 consumer: drops up to `frames` of the oldest queued frames, returns how many.
    uint32_t discard(uint32_t frames) {
        const uint64_t tail = tail_.load(std::memory_order_relaxed);
        const uint64_t head = head_.load(std::memory_order_acquire);
        const uint32_t have = static_cast<uint32_t>(head - tail);
        const uint32_t n = frames < have ? frames : have;
        tail_.store(tail + n, std::memory_order_release);
        return n;
    }
    // Consumer: fills `frames` stereo frames, the part the ring cannot give with silence (or, with set_conceal(true),
    // with repeated recent audio, see conceal_*). `gain` scales (0..1). Returns the real frames.
    uint32_t pop_fill(int16_t* out, uint32_t frames, float gain = 1.0f) {
        const uint64_t tail = tail_.load(std::memory_order_relaxed);
        const uint64_t head = head_.load(std::memory_order_acquire);
        const uint32_t have = static_cast<uint32_t>(head - tail);
        const uint32_t n = frames < have ? frames : have;
        for (uint32_t i = 0; i < n; ++i) {
            const size_t at = static_cast<size_t>((tail + i) & mask_) * 2;
            out[i * 2] = data_[at];
            out[i * 2 + 1] = data_[at + 1];
        }
        tail_.store(tail + n, std::memory_order_release);
        if (conceal_) {
            if (n > 0 && conc_active_) {  // real data is back: crossfade the loop into it
                const uint32_t x = n < kXfade ? n : kXfade;
                for (uint32_t k = 0; k < x; ++k) {
                    int16_t c[2];
                    conc_sample(conc_pos_ + k, c);
                    const float t = static_cast<float>(k + 1) / static_cast<float>(x + 1);
                    out[k * 2] = static_cast<int16_t>(c[0] * (1.0f - t) + out[k * 2] * t);
                    out[k * 2 + 1] = static_cast<int16_t>(c[1] * (1.0f - t) + out[k * 2 + 1] * t);
                }
            }
            if (n > 0) {
                // nxaudio3: real data after a gap starts a new history. Keeping the pre-gap tail spliced the stale
                // audio onto the new data inside the loop source, so the next concealment clicked at the splice
                // (full-scale steps in the adaptive-pacing simulation, nx_audio_adapt_test).
                if (conc_active_) hist_n_ = 0;
                conc_active_ = false;
                hist_push(out, n);  // note: the first kXfade frames are blended, harmless for a loop source
            }
        }
        if (n < frames) {
            ++underruns_;
            const uint32_t miss = frames - n;
            if (conceal_ && hist_n_ > 0) {
                if (!conc_active_) {
                    conc_active_ = true;
                    conc_pos_ = 0;
                    conc_last_[0] = hist_[(hist_n_ - 1) * 2];
                    conc_last_[1] = hist_[(hist_n_ - 1) * 2 + 1];
                }
                for (uint32_t k = 0; k < miss; ++k, ++conc_pos_) {
                    int16_t c[2];
                    conc_sample(conc_pos_, c);
                    out[(n + k) * 2] = c[0];
                    out[(n + k) * 2 + 1] = c[1];
                    if (conc_pos_ >= kMaxConceal + kFadeOut) ++silent_frames_;
                    else ++concealed_frames_;
                }
            } else {
                std::memset(out + static_cast<size_t>(n) * 2, 0, static_cast<size_t>(miss) * 4);
                silent_frames_ += miss;
            }
        }
        if (gain < 1.0f) {
            for (uint32_t i = 0; i < frames * 2; ++i) out[i] = scale(out[i], gain);
        }
        return n;
    }
    void set_conceal(bool on) { conceal_ = on; }
    bool conceal() const { return conceal_; }
    uint64_t concealed_frames() const { return concealed_frames_; }
    // Concealment tunables (frames at 48 kHz): loop period, seam crossfade, bound, fade-out after the bound.
    static constexpr uint32_t kPeriod = 1440, kXfade = 240, kMaxConceal = 2400, kFadeOut = 480, kStartRamp = 32;
    uint64_t underruns() const { return underruns_; }
    uint64_t silent_frames() const { return silent_frames_; }
    uint64_t dropped() const { return dropped_; }

private:
    static constexpr uint32_t kHist = kPeriod + kXfade;
    void hist_push(const int16_t* in, uint32_t n) {
        if (hist_.empty()) hist_.assign(static_cast<size_t>(kHist) * 2, 0);
        if (n >= kHist) {
            std::memcpy(hist_.data(), in + static_cast<size_t>(n - kHist) * 2, static_cast<size_t>(kHist) * 4);
            hist_n_ = kHist;
            return;
        }
        const uint32_t keep = hist_n_ + n > kHist ? kHist - n : hist_n_;
        if (keep > 0)
            std::memmove(hist_.data(), hist_.data() + static_cast<size_t>(hist_n_ - keep) * 2, static_cast<size_t>(keep) * 4);
        std::memcpy(hist_.data() + static_cast<size_t>(keep) * 2, in, static_cast<size_t>(n) * 4);
        hist_n_ = keep + n;
    }
    // Concealment signal at frame `pos` since the loss began: loop of the last kPeriod frames whose first kXfade
    // frames blend with the kXfade frames that followed the loop (seam continuity); starts with a short ramp from the
    // last real sample; after kMaxConceal it fades to silence over kFadeOut.
    void conc_sample(uint32_t pos, int16_t* c) const {
        const uint32_t h = hist_n_;
        // nxaudio3: a short history (real data just resumed after a gap) shrinks the seam crossfade with the loop
        // (xf <= period). With the fixed 240-frame crossfade a loop shorter than 240 frames never finished its
        // blend and jumped at every wrap (full-scale clicks at a 30 % producer rate, nx_audio_adapt_test).
        const uint32_t xf = h / 2 < kXfade ? h / 2 : kXfade;
        const uint32_t period = xf >= 2 ? (h - xf < kPeriod ? h - xf : kPeriod) : 0;
        if (period == 0) { c[0] = conc_last_[0]; c[1] = conc_last_[1]; return; }
        const uint32_t s = h - period - xf;  // start of the loop segment (h >= period + xf by construction)
        const uint32_t idx = pos % period;
        float l, r;
        if (idx < xf) {
            const float t = static_cast<float>(idx + 1) / static_cast<float>(xf + 1);
            l = hist_[(s + idx) * 2] * t + hist_[(s + period + idx) * 2] * (1.0f - t);
            r = hist_[(s + idx) * 2 + 1] * t + hist_[(s + period + idx) * 2 + 1] * (1.0f - t);
        } else {
            l = hist_[(s + idx) * 2];
            r = hist_[(s + idx) * 2 + 1];
        }
        if (pos < kStartRamp) {
            const float u = static_cast<float>(pos + 1) / static_cast<float>(kStartRamp + 1);
            l = conc_last_[0] * (1.0f - u) + l * u;
            r = conc_last_[1] * (1.0f - u) + r * u;
        }
        float a = 1.0f;
        if (pos >= kMaxConceal) a = pos >= kMaxConceal + kFadeOut ? 0.0f : 1.0f - static_cast<float>(pos - kMaxConceal) / kFadeOut;
        c[0] = static_cast<int16_t>(l * a);
        c[1] = static_cast<int16_t>(r * a);
    }
    bool conceal_{false}, conc_active_{false};
    uint32_t conc_pos_{0}, hist_n_{0};
    int16_t conc_last_[2]{};
    std::vector<int16_t> hist_;
    uint64_t concealed_frames_{};
    static uint32_t round_up(uint32_t n) {
        uint32_t p = 256;
        while (p < n) p <<= 1;
        return p;
    }
    static int16_t scale(int16_t v, float gain) {
        if (gain >= 1.0f) return v;
        if (gain <= 0.0f) return 0;
        return static_cast<int16_t>(static_cast<float>(v) * gain);
    }
    std::vector<int16_t> data_;
    uint32_t mask_;
    std::atomic<uint64_t> head_{0}, tail_{0};
    uint64_t underruns_{}, silent_frames_{};  // consumer only
    uint64_t dropped_{};                      // producer only
};

}  // namespace nwii::nx::audio

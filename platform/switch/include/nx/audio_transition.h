#pragma once
// nxaudio5 (2026-12-23): clean transitions on the audout pump (consumer side), default off.
// Why (USER HW 12-23, "audio test 2" = NWIIU_AUDIO_DIRECT): sound during loads between title / hub / level is still
// bad. The guest does not make real-time audio while it loads (host-blocking reads, inline shader builds, long
// frames), so the ring runs dry again and again: the old pump then played partial bursts with ~50 ms concealment
// loops in between (choppy, repeated fragments). A retail game either keeps its (loading) music going or is quiet.
// Two modes, both a state machine on the pump (one call per 1024-frame audout buffer, 21.3 ms):
//   NWIIU_AUDIO_TRANSITION_FADE=1  starving -> fade out (raised cosine, ~120 ms, on real queued audio), silence while
//                                  the guest is not producing in real time, fade in (~100 ms) once it has been
//                                  steady again for ~200 ms (and no LOAD-BLOCK episode is open).
//   NWIIU_AUDIO_STALL_LOOP=1       starving -> equal-power crossfade (250 ms) into a loop of the last ~6 s of real
//                                  output (seam crossfaded too), until the guest is steady again, then an equal-power
//                                  crossfade back to live audio. Music-like loading tracks keep playing. Wins over FADE.
// "Starving" = after this buffer fewer than LOW_MS would stay queued and the producer pushed nothing for STALL_MS, or
// the ring cannot fill this buffer at all. In a LOAD-BLOCK episode (hint) the low mark is HINT_LOW_MS (earlier,
// longer fades) and the fade-in waits for the episode to close. While quiet/looping the pump still consumes the
// ring at 48 kHz (dropping the live trickle: no partial bursts), so nothing piles up; at the resume the queue is
// trimmed to KEEP_MS (sound is not seconds behind the picture). Never a step: every envelope is continuous and
// monotone; when the ring runs dry inside a fade the last real sample is held (DC) under the envelope.
// Words (ms, all NWIIU_AUDIO_TRANSITION_*): _FADE_OUT_MS 120 / _FADE_IN_MS 100 (short dips in play), _FADE_OUT_LOAD_MS
//   800 / _FADE_IN_LOAD_MS 1500 (load episodes, retail profile refaudio 12-23), _LOW_MS 0 (no lookahead in play),
//   _HINT_LOW_MS 500, _STALL_MS 60, _RESUME_MS 200, _RESUME_LEVEL_MS 60, _SHORT_MS 300, _KEEP_MS 150,
//   _QUIET_DRAIN_PCT 25, _PROBE_MS 400, _PROBE_EVERY_MS 1500; NWIIU_AUDIO_STALL_LOOP_MS 6000, _XFADE_MS 250.
// Superseded by the code below where the text above differs: steady play fades only on a real underrun (over the
// ring's concealment); load fades use the real queued audio and a held sample, never a repeat.
// Pure (no libnx): unit tested in tests/nx_audio_transition_test.cpp.

#include "nx/audio_ring.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace nwii::nx::audio {

enum class TransitionMode : uint8_t { off = 0, fade = 1, loop = 2 };

struct TransitionConfig {
    TransitionMode mode{TransitionMode::off};
    uint32_t fade_out{120 * 48};
    uint32_t fade_in{100 * 48};
    uint32_t fade_out_load{800 * 48};  // retail (refaudio 12-23): ~800 ms out when leaving a scene, 1500 ms in after
    uint32_t fade_in_load{1500 * 48};  // a load (MK8D / Crafted World captures)
    uint32_t short_quiet{300 * 48};
    // while quiet the ring is drained at QUIET_DRAIN_PCT of real time (the producer then makes only that much: a
    // guest that cannot keep up is not flooded with inaudible AX frames, rig 12-23 nxa5C: all guest time went to
    // audio at the title), except in a probe window (PROBE_MS every PROBE_EVERY_MS, no load episode) at full rate,
    // which is where steady production is detected
    uint32_t quiet_drain_pct{25};
    uint32_t probe{400 * 48};
    uint32_t probe_every{1500 * 48};
    uint32_t low{0};
    uint32_t hint_low{500 * 48};
    uint32_t stall{60 * 48};
    uint32_t resume_hold{200 * 48};
    uint32_t resume_level{60 * 48};
    uint32_t keep{150 * 48};
    uint32_t loop_len{6000 * 48};
    uint32_t loop_xfade{250 * 48};
};

// get(name) -> value or nullptr (std::getenv on the console, a map in tests)
template <class Get>
TransitionConfig parse_transition(Get get) {
    TransitionConfig c;
    auto on = [&](const char* k) { const char* v = get(k); return v != nullptr && v[0] == '1'; };
    auto ms = [&](const char* k, uint32_t& dst, long lo, long hi) {
        const char* v = get(k);
        if (v == nullptr) return;
        long x = std::strtol(v, nullptr, 10);
        x = x < lo ? lo : x > hi ? hi : x;
        dst = static_cast<uint32_t>(x) * 48;
    };
    if (on("NWIIU_AUDIO_TRANSITION_FADE")) c.mode = TransitionMode::fade;
    if (on("NWIIU_AUDIO_STALL_LOOP")) c.mode = TransitionMode::loop;
    ms("NWIIU_AUDIO_TRANSITION_FADE_OUT_MS", c.fade_out, 5, 1000);
    ms("NWIIU_AUDIO_TRANSITION_FADE_IN_MS", c.fade_in, 5, 1000);
    ms("NWIIU_AUDIO_TRANSITION_FADE_OUT_LOAD_MS", c.fade_out_load, 5, 3000);
    ms("NWIIU_AUDIO_TRANSITION_FADE_IN_LOAD_MS", c.fade_in_load, 5, 5000);
    ms("NWIIU_AUDIO_TRANSITION_SHORT_MS", c.short_quiet, 0, 5000);
    ms("NWIIU_AUDIO_TRANSITION_LOW_MS", c.low, 0, 1000);
    ms("NWIIU_AUDIO_TRANSITION_PROBE_MS", c.probe, 0, 5000);
    ms("NWIIU_AUDIO_TRANSITION_PROBE_EVERY_MS", c.probe_every, 100, 60000);
    if (const char* v = get("NWIIU_AUDIO_TRANSITION_QUIET_DRAIN_PCT")) {
        long x = std::strtol(v, nullptr, 10);
        c.quiet_drain_pct = static_cast<uint32_t>(x < 0 ? 0 : x > 100 ? 100 : x);
    }
    ms("NWIIU_AUDIO_TRANSITION_HINT_LOW_MS", c.hint_low, 0, 1000);
    ms("NWIIU_AUDIO_TRANSITION_STALL_MS", c.stall, 0, 2000);
    ms("NWIIU_AUDIO_TRANSITION_RESUME_MS", c.resume_hold, 0, 5000);
    ms("NWIIU_AUDIO_TRANSITION_RESUME_LEVEL_MS", c.resume_level, 0, 1000);
    ms("NWIIU_AUDIO_TRANSITION_KEEP_MS", c.keep, 20, 1000);
    ms("NWIIU_AUDIO_STALL_LOOP_MS", c.loop_len, 500, 20000);
    ms("NWIIU_AUDIO_STALL_LOOP_XFADE_MS", c.loop_xfade, 20, 1000);
    if (c.loop_xfade * 4 > c.loop_len) c.loop_xfade = c.loop_len / 4;
    return c;
}

class Transition {
public:
    enum class State : uint8_t { play = 0, out = 1, quiet = 2, in = 3 };
    static constexpr uint32_t kMinRamp = 64;     // shortest envelope (frames), also over a held DC sample
    static constexpr uint32_t kMinLoop = 24000;  // 500 ms of history at least, else the loop mode fades instead

    explicit Transition(const TransitionConfig& c) : c_(c) {
        if (c_.mode == TransitionMode::loop) hist_.assign(static_cast<size_t>(hist_cap()) * 2, 0);
    }
    const TransitionConfig& config() const { return c_; }

    // Fills `out` (frames stereo s16) from the ring. hint = a load episode is open. Returns the real frames taken.
    uint32_t pop(Ring& r, int16_t* out, uint32_t frames, bool hint) {
        if (tmp_.size() < static_cast<size_t>(frames) * 2) tmp_.assign(static_cast<size_t>(frames) * 2, 0);
        const uint64_t h = r.head();
        const uint32_t pushed_frames = static_cast<uint32_t>(h - last_head_);
        const bool pushed = h != last_head_;
        last_head_ = h;
        idle_ = pushed ? 0 : idle_ + frames;
        clock_ += frames;
        const uint32_t q = r.queued();
        const bool looping = c_.mode == TransitionMode::loop;
        switch (state_) {
        case State::play: {
            // steady play: only a real underrun (the ring cannot fill this buffer) starts a fade (no false alarms);
            // in a load episode: as soon as the producer has stopped for STALL_MS with less than HINT_LOW queued
            const bool dry = q < frames;
            const bool early = (hint ? q < frames + c_.hint_low : (c_.low > 0 && q < frames + c_.low)) && idle_ >= c_.stall;
            if (dry || early) {
                uint32_t len = looping ? c_.loop_xfade : c_.fade_out;
                if (hint && !looping) {  // a load: fade on the real audio still queued, up to FADE_OUT_LOAD_MS
                    const uint32_t lq = q < c_.fade_out_load ? q : c_.fade_out_load;
                    if (lq > len) len = lq;
                }
                recent_dips_ = clock_ - last_dip_ < 2 * 48000 ? recent_dips_ + 1 : 1;
                last_dip_ = clock_;
                begin_out(len);
                load_ = hint;
                quiet_len_ = 0;
            }
            break;
        }
        case State::out:
            if (hint) load_ = true;
            // a short dip (no load episode): the producer is back with a healthy queue: turn around at once
            if (!load_ && pushed && q >= frames + c_.resume_level) begin_in(looping ? c_.loop_xfade : c_.fade_in);
            break;
        case State::quiet: {
            if (hint) load_ = true;
            const bool was_probing = probing_;
            probing_ = !hint && quiet_len_ % c_.probe_every < c_.probe;
            quiet_len_ += frames;
            // steady = over the probe the producer pushed >= 90 % of what the pump used (a queue that piled up while
            // draining slowly says nothing about the rate: rig nxa5C2 resumed on it and pumped 25 times at the title)
            if (probing_ && !was_probing && q > c_.keep) {  // a probe measures the producer, not the backlog
                trimmed_ += r.discard(q - c_.keep);
            }
            const uint32_t qn = r.queued();
            if (!probing_ || !was_probing || qn < frames + c_.resume_level) { steady_ = 0; probe_pushed_ = 0; }
            else { steady_ += frames; probe_pushed_ += pushed_frames; }
            const bool rate_ok = static_cast<uint64_t>(probe_pushed_) * 10 >= static_cast<uint64_t>(steady_) * 9;
            // after a load, a long stall or repeated dips: wait for RESUME_MS of steady production; a short dip
            // resumes as soon as the queue is back
            const bool settle = load_ || quiet_len_ > c_.short_quiet || recent_dips_ >= 2;
            if (steady_ > 0 && (settle ? steady_ >= c_.resume_hold && rate_ok : true)) {
                const uint32_t keep = c_.keep > c_.resume_level + frames ? c_.keep : c_.resume_level + frames;
                if (qn > keep) trimmed_ += r.discard(qn - keep);
                uint32_t len = load_ ? c_.fade_in_load : c_.fade_in;
                if (looping && len < c_.loop_xfade) len = c_.loop_xfade;
                begin_in(len);
            }
            break;
        }
        case State::in:
            if (q < frames) begin_out(looping ? c_.loop_xfade : c_.fade_out);  // ran dry again inside the fade-in
            break;
        }
        uint32_t n = 0;
        if (state_ == State::quiet) {
            uint32_t drain = frames;
            if (!probing_) {
                drain_acc_ += frames * c_.quiet_drain_pct;
                drain = drain_acc_ / 100;
                drain_acc_ -= drain * 100;
            }
            n = r.discard(drain);
            dropped_live_ += n;
            for (uint32_t k = 0; k < frames; ++k) emit(out, k, 0, 0, 1.0f);
            quiet_frames_ += frames;
            return n;
        }
        // real audio; what is missing is the ring's concealment (a short crossfaded loop of the last real audio,
        // faded out after ~60 ms) when it is on, else the last real sample held: always under a falling envelope
        // a load fade never repeats audio (refaudio 12-23: zero buffers in loads): held sample instead of the loop
        const bool conceal = r.conceal() && !load_;
        n = conceal ? r.pop_fill(tmp_.data(), frames) : r.pop_real(tmp_.data(), frames);
        if (state_ == State::play && n == frames) {  // the common case: real audio, unity gain
            for (uint32_t k = 0; k < frames; ++k) {
                out[k * 2] = tmp_[k * 2];
                out[k * 2 + 1] = tmp_[k * 2 + 1];
            }
            if (looping) hist_push(tmp_.data(), frames);
            last_[0] = out[(frames - 1) * 2];
            last_[1] = out[(frames - 1) * 2 + 1];
            return n;
        }
        for (uint32_t k = 0; k < frames; ++k) {
            int16_t l, rr;
            if (k < n || conceal) { l = tmp_[k * 2]; rr = tmp_[k * 2 + 1]; last_[0] = l; last_[1] = rr; }
            else { l = last_[0]; rr = last_[1]; }
            if (state_ == State::out) {
                w_ += dw_;
                if (w_ >= 1.0f) { w_ = 1.0f; state_ = State::quiet; ++fades_out_; quiet_len_ = 0; steady_ = 0; }
            } else if (state_ == State::in) {
                w_ -= dw_;
                if (w_ <= 0.0f) { w_ = 0.0f; state_ = State::play; ++fades_in_; load_ = false; }
            } else if (state_ == State::quiet) {
                w_ = 1.0f;
            }
            emit(out, k, l, rr, w_);
            if (state_ == State::play && looping && k < n) hist_push(&tmp_[k * 2], 1);
        }
        return n;
    }

    State state() const { return state_; }
    float weight() const { return w_; }  // 0 = live only, 1 = quiet / loop only
    uint64_t fades_out() const { return fades_out_; }
    uint64_t fades_in() const { return fades_in_; }
    uint64_t quiet_frames() const { return quiet_frames_; }
    uint64_t dropped_live() const { return dropped_live_; }
    uint64_t trimmed() const { return trimmed_; }
    uint64_t aborts() const { return aborts_; }
    uint64_t loops() const { return loops_; }
    bool loop_active() const { return loop_len_ > 0; }

private:
    uint32_t hist_cap() const { return c_.loop_len + c_.loop_xfade + 4096; }
    void begin_out(uint32_t len) {
        if (len < kMinRamp) len = kMinRamp;
        const float remaining = 1.0f - w_;  // from play: 1; from a fade-in that ran dry: what is left
        dw_ = remaining / static_cast<float>(len);
        if (state_ == State::in) ++aborts_;
        if (state_ == State::play && c_.mode == TransitionMode::loop) {
            start_loop();
            seg_start_ = hw_;  // the history after this gap is a new segment: a loop never spans the splice
        }
        state_ = State::out;
        steady_ = 0;
    }
    void begin_in(uint32_t len) {
        if (len < kMinRamp) len = kMinRamp;
        dw_ = w_ / static_cast<float>(len);
        if (state_ == State::out) ++aborts_;
        state_ = State::in;
        if (w_ <= 0.0f) { state_ = State::play; loop_len_ = 0; }
    }
    // loop source = the last L frames of real output; the last xs frames of the loop blend (equal power) into the
    // xs frames that preceded the loop start, so the wrap from the end back to the start is continuous
    void start_loop() {
        const uint64_t seg = hw_ - seg_start_;  // contiguous real output since the last gap
        const uint64_t avail64 = seg < hist_cap() - 2048 ? seg : hist_cap() - 2048;
        const uint32_t avail = static_cast<uint32_t>(avail64);
        loop_len_ = 0;
        if (avail < kMinLoop) return;  // too little history: plain fade
        uint32_t xs = c_.loop_xfade;
        if (xs > avail / 4) xs = avail / 4;
        uint32_t len = c_.loop_len;
        if (len + xs > avail) len = avail - xs;
        loop_len_ = len;
        loop_xs_ = xs;
        loop_end_ = hw_;
        loop_pos_ = 0;
        ++loops_;
    }
    void hist_sample(uint64_t abs, float& l, float& r) const {
        const size_t at = static_cast<size_t>(abs % hist_cap()) * 2;
        l = hist_[at];
        r = hist_[at + 1];
    }
    void loop_sample(float& l, float& r) {
        const uint64_t a = loop_end_ - loop_len_;
        const uint32_t j = loop_pos_;
        hist_sample(a + j, l, r);
        if (j >= loop_len_ - loop_xs_) {
            const float t = (static_cast<float>(j - (loop_len_ - loop_xs_)) + 0.5f) / static_cast<float>(loop_xs_);
            float pl, pr;
            hist_sample(a + j - loop_len_, pl, pr);
            const float cw = std::cos(t * 1.5707963f), sw = std::sin(t * 1.5707963f);
            l = l * cw + pl * sw;
            r = r * cw + pr * sw;
        }
        if (++loop_pos_ >= loop_len_) loop_pos_ = 0;
    }
    void hist_push(const int16_t* in, uint32_t n) {
        const uint32_t cap = hist_cap();
        for (uint32_t i = 0; i < n; ++i, ++hw_) {
            const size_t at = static_cast<size_t>(hw_ % cap) * 2;
            hist_[at] = in[i * 2];
            hist_[at + 1] = in[i * 2 + 1];
        }
    }
    static int16_t clamp16(float v) {
        return static_cast<int16_t>(v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : std::lrint(v));
    }
    // w: 0 = live, 1 = quiet (fade: raised cosine) / loop (equal power)
    void emit(int16_t* out, uint32_t k, int16_t l, int16_t r, float w) {
        if (loop_len_ > 0) {
            float zl, zr;
            loop_sample(zl, zr);
            const float cw = std::cos(w * 1.5707963f), sw = std::sin(w * 1.5707963f);
            out[k * 2] = clamp16(l * cw + zl * sw);
            out[k * 2 + 1] = clamp16(r * cw + zr * sw);
            if (state_ == State::play) loop_len_ = 0;  // the crossfade back finished: the loop is done
            return;
        }
        const float g = 0.5f * (1.0f + std::cos(w * 3.14159265f));
        out[k * 2] = clamp16(l * g);
        out[k * 2 + 1] = clamp16(r * g);
    }

    TransitionConfig c_;
    State state_{State::quiet};  // start quiet: the first audio fades in (never a step from the silent device)
    float w_{1.0f}, dw_{0.0f};
    uint64_t last_head_{0};
    uint32_t idle_{0}, steady_{0}, quiet_len_{0}, recent_dips_{0};
    uint64_t clock_{0}, last_dip_{0};
    bool load_{false}, probing_{false};
    uint32_t drain_acc_{0}, probe_pushed_{0};
    int16_t last_[2]{};
    std::vector<int16_t> tmp_;
    std::vector<int16_t> hist_;
    uint64_t hw_{0}, seg_start_{0};
    uint32_t loop_len_{0}, loop_xs_{0}, loop_pos_{0};
    uint64_t loop_end_{0};
    uint64_t fades_out_{}, fades_in_{}, quiet_frames_{}, dropped_live_{}, trimmed_{}, aborts_{}, loops_{};
};

}  // namespace nwii::nx::audio

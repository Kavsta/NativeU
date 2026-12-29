// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/steady) licence TBD by USER.
//
// YEXP_DYNRES_STEADY=1: a dynamic-resolution controller tuned for a steady frame rate (backend.cpp DynamicRes uses
// it instead of its own rules when the word is on; without the word nothing here runs). Pure logic, no deko3d, so
// the host test (tools/swhdbase/test_dynres_steady.cpp) can drive it with synthetic GPU-time traces.
//
// Input: one number per sampled frame, the GPU's busy time for that frame (ms, the GPU's waits for the next submit
// taken out: a CPU-bound frame does not look GPU-bound), and the game's swap interval (budget 16.67 ms x interval).
// Rules:
//   - smoothing: an exponential average; a sample is clamped to spikeClamp x the average first, so one spike moves
//     the average a little and only a run of heavy frames moves it a lot
//   - step down: the raw sample AND the average over budget x downFrac for downNeed samples in a row; the new scale
//     aims at budget x landFrac with pixelShare of the GPU time scaling with the pixel count, at most maxDown and at
//     least one grid step at a time
//   - step up: one upStep at a time, only if the average predicted at the larger scale stays under budget x upFrac
//     for upNeed samples in a row, and upHold samples after the last step down
//   - hysteresis: downFrac > upFrac (with the default 0.95 / 0.82 a step up lands at least ~13 % under the down line)
//   - settle: settle samples ignored after every change (render targets resampled, the queue draining)
//   - no oscillation: a step down within flipWindow samples of a step up goes at least back to the scale the step
//     up came from (lower if the model says so), doubles upHold (up to upHoldMax) and makes
//     the undone scale a ceiling for ceilingHold samples (a scene whose cost does not follow the pixel model, e.g. a
//     cliff, is not retried every upHold); calmReset samples without a step down bring upHold back to upHoldMin
//   - bounds: lo <= scale <= hi, every scale a multiple of grid (rounded), changes from outside (a profile) restart
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace steadyres {

struct Config {
    double frameMs = 1000.0 / 60.0;  // the budget of one vblank; x the game's swap interval
    double downFrac = 0.95;
    double upFrac = 0.82;
    double landFrac = 0.86;
    double alpha = 0.35;
    double spikeClamp = 1.5;
    double pixelShare = 0.8;  // NativeU's same-scene HW evidence: the main pass ~80 % pixel-scaled
    float lo = 0.6f, hi = 0.875f;
    float grid = 0.025f;
    float maxDown = 0.10f;
    float upStep = 0.025f;
    int downNeed = 2;
    int upNeed = 4;
    int settle = 2;
    int upHoldMin = 6, upHoldMax = 96;
    int flipWindow = 12;
    int calmReset = 180;
    int ceilingHold = 600;  // after a flip, no step up to the undone scale (or above) for this many samples
};

enum class Why { None, Invalid, Settling, Restart, Down, Up, AtFloor, AtTop };

inline const char* why_name(Why w) {
    switch (w) {
    case Why::None: return "hold";
    case Why::Invalid: return "no sample";
    case Why::Settling: return "settling";
    case Why::Restart: return "restart";
    case Why::Down: return "GPU over budget";
    case Why::Up: return "GPU time to spare";
    case Why::AtFloor: return "at the lowest scale";
    case Why::AtTop: return "at the top scale";
    }
    return "?";
}

struct Decision {
    float scale = 1.0f;  // the scale to use from now on (== the current one: no change)
    Why why = Why::None;
    double avgMs = 0;    // the smoothed GPU busy after this sample (at the returned scale)
    double budgetMs = 0;
};

// the GPU busy a frame would have at scale `to`, measured `busy` at scale `from`
inline double predict(double busy, float from, float to, double pixelShare) {
    if (!(from > 0.0f)) return busy;
    const double r = double(to) / double(from);
    return busy * ((1.0 - pixelShare) + pixelShare * r * r);
}

// the nearest multiple of `grid` (scales are kept on the grid so a step is always a whole number of grid steps)
inline float on_grid(float s, float grid) { return float(std::lround(double(s) / double(grid))) * grid; }

class Controller {
public:
    Controller() = default;
    explicit Controller(const Config& c) : c_(c) {}
    const Config& config() const { return c_; }
    void set_range(float lo, float hi) {
        c_.lo = std::min(lo, hi);
        c_.hi = hi;
    }
    int up_hold() const { return upHold_; }
    float ceiling() const { return ceiling_; }

    // forget everything (a new profile, a lockstep run, dynamic resolution switched): the next sample restarts
    void reset() { started_ = false; }

    // one sampled frame: its GPU busy (ms, idle gaps out), the game's swap interval, the scale in use now, and the
    // scale the sampled frame was rendered at (0: the current one). The renderer reads a sample one period late,
    // so a frame rendered before a change is carried to the current scale with the pixel model first
    Decision sample(double busyMs, uint32_t interval, float current, float measuredAt = 0.0f) {
        Decision d;
        const uint32_t n = std::clamp<uint32_t>(interval, 1, 4);
        const double budget = c_.frameMs * double(n);
        d.scale = current;
        d.budgetMs = budget;
        if (!(busyMs > 0.0) || !std::isfinite(busyMs)) {
            d.why = Why::Invalid;
            d.avgMs = avg_;
            return d;
        }
        if (measuredAt > 0.0f && std::fabs(measuredAt - current) > 1e-4f)
            busyMs = predict(busyMs, measuredAt, current, c_.pixelShare);
        // a new interval, or a scale this controller did not set (a profile, the menu): start again
        if (!started_ || n != interval_ || std::fabs(current - last_) > 1e-4f) {
            started_ = true;
            interval_ = n;
            last_ = current;
            avg_ = busyMs;
            over_ = room_ = 0;
            settle_ = c_.settle;
            sinceUp_ = sinceDown_ = 1 << 20;
            ceiling_ = upFrom_ = 0;
            d.why = Why::Restart;
            d.avgMs = avg_;
            return d;
        }
        sinceUp_++;
        sinceDown_++;
        sinceCeiling_++;
        if (sinceDown_ >= c_.calmReset) upHold_ = c_.upHoldMin;
        avg_ += c_.alpha * (std::min(busyMs, avg_ * c_.spikeClamp) - avg_);
        d.avgMs = avg_;
        if (settle_ > 0) {
            settle_--;
            over_ = room_ = 0;
            d.why = Why::Settling;
            return d;
        }
        const double downLine = budget * c_.downFrac;
        over_ = busyMs > downLine && avg_ > downLine ? over_ + 1 : 0;
        if (over_ >= c_.downNeed) {
            over_ = room_ = 0;
            if (current <= c_.lo + 1e-4f) {
                d.why = Why::AtFloor;
                return d;
            }
            // the pixel factor that brings the average to budget x landFrac
            const double want = budget * c_.landFrac / avg_;
            const double f = (want - (1.0 - c_.pixelShare)) / c_.pixelShare;
            float s = f > 0.0 ? float(double(current) * std::sqrt(f)) : 0.0f;
            s = std::max(s, current - c_.maxDown);
            s = std::min(s, current - c_.grid);
            s = std::floor(s / c_.grid + 1e-3f) * c_.grid;  // down to the grid
            s = std::max(s, c_.lo);
            if (sinceUp_ <= c_.flipWindow && upFrom_ > 0 && upFrom_ < current) {
                // a step up undone: at least back to the scale it came from (it held); lower if the model says so
                // (a real load jump at the same time)
                upHold_ = std::min(upHold_ * 2, c_.upHoldMax);
                ceiling_ = current;
                sinceCeiling_ = 0;
                s = std::max(std::min(s, upFrom_), c_.lo);
            }
            return change(d, s, Why::Down, sinceDown_);
        }
        if (current >= c_.hi - 1e-4f) {
            room_ = 0;
            d.why = Why::AtTop;
            return d;
        }
        const float next = std::min(c_.hi, on_grid(current + c_.upStep, c_.grid));
        const double predicted = predict(avg_, current, next, c_.pixelShare);
        room_ = predicted < budget * c_.upFrac && busyMs <= downLine ? room_ + 1 : 0;
        const bool capped = ceiling_ > 0 && next >= ceiling_ - 1e-4f && sinceCeiling_ < c_.ceilingHold;
        if (room_ >= c_.upNeed && sinceDown_ >= upHold_ && !capped) {
            room_ = 0;
            upFrom_ = current;
            return change(d, next, Why::Up, sinceUp_);
        }
        return d;
    }

private:
    Decision change(Decision d, float s, Why why, int& since) {
        avg_ = predict(avg_, last_, s, c_.pixelShare);
        last_ = s;
        settle_ = c_.settle;
        over_ = room_ = 0;
        since = 0;
        d.scale = s;
        d.why = why;
        d.avgMs = avg_;
        return d;
    }
    Config c_;
    bool started_ = false;
    uint32_t interval_ = 1;
    float last_ = 0;
    double avg_ = 0;
    int over_ = 0, room_ = 0, settle_ = 0;
    int sinceUp_ = 1 << 20, sinceDown_ = 1 << 20, sinceCeiling_ = 1 << 20;
    float ceiling_ = 0;  // a scale a step up reached and had to undo (0: none)
    float upFrom_ = 0;   // the scale the last step up started from
    int upHold_ = Config{}.upHoldMin;
};

// ---- the words
// YEXP_DYNRES_STEADY: "1" on; nullptr, "", "0" or anything else off
inline bool on_from_env(const char* e) { return e && e[0] == '1' && e[1] == 0; }
// YEXP_DYNRES_SAMPLE=<frames>: the GPU sampling period while the controller runs (default 11: odd, so frames of
// both parities are seen; 5..60: a sample is read one period later and the renderer keeps kFrames = 4 frames in
// flight, so a shorter period could read timestamps the GPU has not written yet)
constexpr uint32_t kSampleDefault = 11, kSampleMin = 5, kSampleMax = 60;
inline uint32_t sample_period_from_env(const char* e) {
    if (!e || !*e) return kSampleDefault;
    char* end = nullptr;
    const long v = strtol(e, &end, 10);
    if (end == e || *end) return kSampleDefault;
    return uint32_t(std::clamp<long>(v, kSampleMin, kSampleMax));
}
// YEXP_DYNRES_FRAME_MS=<ms>: the budget of one vblank (default 16.667; 0.5..40, the rig uses a tiny one to force steps:
// Ryujinx's GPU timestamps give ~1.3 ms a frame in 1-1)
inline double frame_ms_from_env(const char* e) {
    const double def = 1000.0 / 60.0;
    if (!e || !*e) return def;
    char* end = nullptr;
    const double v = strtod(e, &end);
    if (end == e || *end || !std::isfinite(v)) return def;
    return std::clamp(v, 0.5, 40.0);
}

}  // namespace steadyres

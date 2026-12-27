#pragma once
// nxscalectl: NWIIU_NX_RENDER_SCALE=auto[:min[:max]] (default off), a two-way render-scale controller for the
// 1280x720 scene, and NWIIU_NX_UI_NATIVE (default on with auto, off otherwise): the colour buffer that only
// composes the frame and draws the UI stays at 1280x720.
//
// Ownership: the frame target (vblank interval) belongs to the game and to the cadence governor
// (NWIIU_NX_CADENCE, frame_target.h). This controller only reads it (publish_intervals) and moves the scale:
//   down one notch: the GPU is the wall, window GPU >= 0.85 x current target and >= main-thread CPU
//   up one notch:   300 swaps with GPU < 0.6 x current target AND the next notch still predicted to fit
//                   0.85 x the GAME's interval, so the governor can always return to it
// At most one step per 10 s; a switch of the interval restarts the measurement; an up that had to be undone
// within 60 s doubles the wait for the next one.
//
// Pure logic + the few shared atomics. Unit tested: tests/dynres_test.cpp.
#include "runtime/rt_scale.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nwii::runtime::dynres {

inline constexpr double kVblankMs = 16.68335;
inline constexpr std::array<double, 4> kNotches{0.625, 0.75, 0.875, 1.0};

struct Word {
    bool on = false;
    double min = 0.625, max = 1.0;
};
inline bool notch_value(std::string_view t, double& out) {
    for (const auto& [name, v] : {std::pair{"0.625", 0.625}, {"0.75", 0.75}, {"0.875", 0.875}, {"1", 1.0},
                                  {"1.0", 1.0}})
        if (t == name) {
            out = v;
            return true;
        }
    return false;
}
inline Word parse(const char* text) {
    if (text == nullptr) return {};
    const auto f = rtscale::split(text, ':');
    if (f.empty() || f.size() > 3 || f[0] != "auto") return {};
    Word w;
    if (f.size() > 1 && !notch_value(f[1], w.min)) return {};
    if (f.size() > 2 && !notch_value(f[2], w.max)) return {};
    if (w.min > w.max) return {};
    w.on = true;
    return w;
}

// The controller's 1280x720 rule, last in the list (NWIIU_RT_SCALE rules before it win). scale 1 = a 1:1 rule.
inline rtscale::Rule scene_rule(double scale) {
    rtscale::Rule r;
    r.w = 1280;
    r.h = 720;
    r.controller = true;
    const int eighths = static_cast<int>(std::lround(scale * 8));
    switch (eighths) {
    case 5: r.up = 5, r.down = 8; break;
    case 6: r.up = 3, r.down = 4; break;
    case 7: r.up = 7, r.down = 8; break;
    default: break;
    }
    return r;
}
inline void set_scene_rule(std::vector<rtscale::Rule>& rules, double scale) {
    const rtscale::Rule r = scene_rule(scale);
    if (!rules.empty() && rules.back().controller)
        rules.back() = r;
    else
        rules.push_back(r);
}

struct Sample {
    double wall_ms = 0.0, gpu_ms = 0.0, main_ms = 0.0;
    uint32_t interval_now = 2;   // the current frame target (governor or game)
    uint32_t interval_base = 2;  // the game's own interval (where the governor returns to)
};

class Controller {
public:
    static constexpr int kWindow = 30, kUpSwaps = 300, kMaxUpSwaps = 2400;
    static constexpr double kMinStepMs = 10000.0, kUndoMs = 60000.0;
    Controller() = default;
    Controller(double min, double max) : min_(index_of(min)), max_(index_of(max)) {
        at_ = std::clamp(1, min_, max_);
    }
    double scale() const { return kNotches[static_cast<size_t>(at_)]; }
    uint64_t steps() const { return steps_; }
    double busy_pct() const { return busy_pct_; }  // last window: GPU / current target
    double main_ms() const { return main_ms_; }
    // One presented frame. True = the scale changed.
    bool on_swap(const Sample& s) {
        if (s.wall_ms > 250.0) {  // a load: not a frame
            restart();
            up_count_ = 0;
            return false;
        }
        since_step_ms_ += s.wall_ms;
        since_up_ms_ += s.wall_ms;
        const uint32_t now = std::clamp<uint32_t>(s.interval_now, 1, 4);
        const uint32_t base = std::clamp<uint32_t>(s.interval_base, 1, now);
        if (now != now_ || base != base_) {
            now_ = now;
            base_ = base;
            restart();
            up_count_ = 0;
        }
        gpu_sum_ += s.gpu_ms;
        main_sum_ += s.main_ms;
        if (++n_ < kWindow) return false;
        const double gpu = gpu_sum_ / n_, main = main_sum_ / n_;
        restart();
        if (!(gpu > 0.0)) {  // no GPU reading
            up_count_ = 0;
            return false;
        }
        const double budget = now_ * kVblankMs;
        busy_pct_ = 100.0 * gpu / budget;
        main_ms_ = main;
        const bool may = since_step_ms_ >= kMinStepMs;
        if (gpu >= 0.85 * budget && gpu >= main) {
            up_count_ = 0;
            if (!may || at_ <= min_) return false;
            if (last_was_up_ && since_up_ms_ < kUndoMs) up_need_ = std::min(up_need_ * 2, kMaxUpSwaps);
            --at_;
            last_was_up_ = false;
            return stepped();
        }
        if (at_ < max_ && gpu < 0.6 * budget) {
            // about 2/3 of GPU time follows the pixel count
            const double r = kNotches[static_cast<size_t>(at_ + 1)] / scale();
            const double next = gpu * (1.0 / 3.0 + 2.0 / 3.0 * r * r);
            if (next < 0.85 * base_ * kVblankMs) {
                up_count_ = std::min(up_count_ + kWindow, kMaxUpSwaps);
                if (up_count_ < up_need_ || !may) return false;
                ++at_;
                last_was_up_ = true;
                since_up_ms_ = 0.0;
                return stepped();
            }
        }
        up_count_ = 0;
        return false;
    }

private:
    static int index_of(double v) {
        int best = 0;
        for (int i = 0; i < static_cast<int>(kNotches.size()); ++i)
            if (std::fabs(kNotches[static_cast<size_t>(i)] - v) < std::fabs(kNotches[static_cast<size_t>(best)] - v))
                best = i;
        return best;
    }
    void restart() {
        n_ = 0;
        gpu_sum_ = main_sum_ = 0.0;
    }
    bool stepped() {
        ++steps_;
        since_step_ms_ = 0.0;
        up_count_ = 0;
        return true;
    }
    int at_{1}, min_{0}, max_{3}, n_{0}, up_count_{0}, up_need_{kUpSwaps};
    uint32_t now_{2}, base_{2};
    double gpu_sum_{0}, main_sum_{0}, busy_pct_{0}, main_ms_{0};
    double since_step_ms_{kMinStepMs}, since_up_ms_{0};
    bool last_was_up_{false};
    uint64_t steps_{0};
};

// UI at native: which scan-source colour buffers may stay 1280x720. A buffer qualifies when, over 120 scan
// copies, it was drawn into and never with a downscaled (scene) depth buffer and never took part in a copy that
// its size would break. Any later conflict puts it back to scaled for good.
class UiNative {
public:
    enum class Change { none, native, scaled };
    static constexpr uint32_t kScans = 120;
    void note_draw(const void* color, bool with_scaled_depth) {
        if (color != last_ || with_scaled_depth != last_depth_) {  // draws come in runs
            auto& e = map_[color];
            e.drawn = true;
            e.conflict = e.conflict || with_scaled_depth;
            last_ = color;
            last_depth_ = with_scaled_depth;
        }
    }
    void note_conflict(const void* color) { map_[color].conflict = true; }
    // At a TV scan copy of `color` (any stable id of the guest buffer; note_draw uses the same).
    Change on_scan(const void* color) {
        auto& e = map_[color];
        if (e.native && e.conflict) {
            e.native = false;
            return Change::scaled;
        }
        if (!e.native && !e.conflict && ++e.scans >= kScans && e.drawn) {
            e.native = true;
            return Change::native;
        }
        return Change::none;
    }
    bool is_native(const void* color) const {
        const auto it = map_.find(color);
        return it != map_.end() && it->second.native;
    }
    // The texture behind an id was re-created: carry what was learnt to the new id.
    void rekey(const void* from, const void* to) {
        const auto it = map_.find(from);
        if (it == map_.end()) return;
        const Entry e = it->second;
        map_.erase(it);
        map_[to] = e;
        last_ = nullptr;
    }
    bool conflicted(const void* color) const {
        const auto it = map_.find(color);
        return it != map_.end() && it->second.conflict;
    }

private:
    struct Entry {
        uint32_t scans{0};
        bool drawn{false}, conflict{false}, native{false};
    };
    std::unordered_map<const void*, Entry> map_;
    const void* last_{nullptr};
    bool last_depth_{false};
};

// nxscalectl NWIIU_NX_GPU_PASS counters the shim cannot see (it gets copies without their reason).
struct RendererCounts {
    std::atomic<uint64_t> rt_snapshot{0}, depth_snapshot{0}, clears{0};
};
inline RendererCounts& renderer_counts() {
    static RendererCounts c;
    return c;
}

// ---- shared with the platform and the guest thread ----
using BusyFn = uint64_t (*)();  // cumulative GPU busy ns (Switch: the shim's submit timestamps)
inline std::atomic<BusyFn>& busy_source() {
    static std::atomic<BusyFn> f{nullptr};
    return f;
}
inline std::atomic<uint64_t>& main_cpu_ns() {  // main thread CPU time at its last swap
    static std::atomic<uint64_t> v{0};
    return v;
}
inline std::atomic<uint32_t>& intervals() {  // low byte now, next byte base
    static std::atomic<uint32_t> v{2u | (2u << 8)};
    return v;
}
inline void publish_intervals(uint32_t now, uint32_t base) {
    intervals().store((now & 0xFFu) | ((base & 0xFFu) << 8), std::memory_order_relaxed);
}

}  // namespace nwii::runtime::dynres

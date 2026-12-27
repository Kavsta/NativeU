// kavintake: NWIIU_AUDIO_ADAPT_BOUND (runtime/audio_pace.h: BoundConfig, bound_frames, in_flight_samples, Transit).
// Synthetic timelines only (48 kHz samples, 144-sample AX frames):
//   - feedback model: each AX frame asked for at a swap costs the next frame c ms of guest time
//     (T = base + c * frames). Adaptive alone bursts to 100+ frames per swap; with the bound the frames per swap stay
//     at most ceil(BOUND_MS / 3) + CATCHUP and frame time stays far lower;
//   - render-thread lag: audio sits in commands for two swaps before the device sees it; counting transit keeps
//     production at real time, the device-queue-only count over-produces.
#undef NDEBUG
#include "runtime/audio_pace.h"

#include <cstdio>
#include <cstdlib>
#include <deque>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

using namespace nwii::runtime::audiopace;

namespace {

struct FeedbackResult {
    double mean_frame_ms{};
    uint32_t max_frames{};
    uint32_t hit_cap{};
};

// base_ms of game work + cost_ms per AX frame requested at the previous swap.
FeedbackResult run_feedback(bool bound_on, double base_ms, double cost_ms, int swaps) {
    const Config base = parse("1", nullptr, nullptr);
    const AdaptConfig adapt = parse_adapt("1", nullptr, nullptr, nullptr);
    const BoundConfig bound = parse_bound(bound_on ? "1" : nullptr, nullptr, nullptr);
    Adaptive ctl;
    double device = 0;  // samples queued in the device
    uint32_t last = 0;
    FeedbackResult r;
    double total = 0;
    for (int i = 0; i < swaps; ++i) {
        const double t_ms = base_ms + cost_ms * last;
        const double play = t_ms * 48.0;
        device = device > play ? device - play : 0;
        device += last * double(kAxFrameSamples);  // last swap's frames were made during this frame
        const uint64_t iv_ns = i == 0 ? 0 : static_cast<uint64_t>(t_ms * 1e6);
        uint32_t n = ctl.frames(base, adapt, iv_ns, static_cast<uint32_t>(device));
        n = bound_frames(bound, iv_ns, n);
        last = n;
        if (n > r.max_frames) r.max_frames = n;
        if (n == adapt.cap_frames) ++r.hit_cap;
        if (i >= swaps / 2) total += t_ms;
    }
    r.mean_frame_ms = total / (swaps - swaps / 2);
    return r;
}

struct LagResult {
    double produced_ratio{};  // AX samples made / real time
    double underrun_pct{};
    uint32_t max_frames{};
};

// Render lag: frames made at swap k reach the device `lag` swaps later. Steady interval t_ms.
LagResult run_lag(const BoundConfig& bound, double t_ms, int lag, int swaps) {
    const Config base = parse("1", nullptr, nullptr);
    const AdaptConfig adapt = parse_adapt("1", nullptr, nullptr, nullptr);
    Adaptive ctl;
    Transit transit;
    std::deque<uint32_t> ring;
    double device = 0, produced = 0, under = 0;
    const double play = t_ms * 48.0;
    LagResult r;
    for (int i = 0; i < swaps; ++i) {
        const bool scored = i >= 50;
        if (scored && device < play) under += play - device;
        device = device > play ? device - play : 0;
        if (static_cast<int>(ring.size()) > lag) {
            device += ring.front();
            transit.remove(ring.front());
            ring.pop_front();
        }
        const uint64_t iv_ns = i == 0 ? 0 : static_cast<uint64_t>(t_ms * 1e6);
        const uint32_t have = bound.transit ? in_flight_samples(static_cast<uint32_t>(device), transit.get(), 0, 0)
                                            : static_cast<uint32_t>(device);
        const uint32_t n = bound_frames(bound, iv_ns, ctl.frames(base, adapt, iv_ns, have));
        if (scored) {
            produced += n * double(kAxFrameSamples);
            if (n > r.max_frames) r.max_frames = n;
        }
        ring.push_back(n * kAxFrameSamples);
        transit.add(n * kAxFrameSamples);
    }
    const double real = (swaps - 50) * play;
    r.produced_ratio = produced / real;
    r.underrun_pct = 100.0 * under / real;
    return r;
}

}  // namespace

int main() {
    {   // parsing
        const BoundConfig off = parse_bound(nullptr, nullptr, nullptr);
        require(!off.on && off.cover_samples == 50 * 48 && off.catchup_frames == 4, "defaults");
        require(!parse_bound("0", nullptr, nullptr).on && !parse_bound("11", nullptr, nullptr).on, "only 1 = on");
        const BoundConfig b = parse_bound("1", "5", "99");
        require(b.on && b.cover_samples == 10 * 48 && b.catchup_frames == 64, "clamped low ms / high catch-up");
        require(parse_bound("1", "5000", "-3").cover_samples == 1000 * 48, "clamped high ms");
        require(parse_bound("1", nullptr, "-3").catchup_frames == 0, "clamped catch-up 0");
    }
    {   // bound_frames
        const BoundConfig off{};
        require(bound_frames(off, 400'000'000, 160) == 160, "off: identity");
        const BoundConfig b = parse_bound("1", nullptr, nullptr);
        require(bound_frames(b, 0, 160) == 4, "first swap: catch-up only");
        require(bound_frames(b, 33'333'333, 160) == 12 + 4, "30 fps: real time (11.1 -> 12) + 4");
        require(bound_frames(b, 33'333'333, 9) == 9, "never raises a smaller request");
        require(bound_frames(b, 400'000'000, 160) == 17 + 4, "2.5 fps: 50 ms coverage (17) + 4");
    }
    {   // in-flight sum
        require(in_flight_samples(1000, 288, 2, 3) == 1000 + 288 + 5 * 144, "device + transit + frames");
        require(in_flight_samples(0xFFFFFFF0u, 0xFFFFu, 0, 0) == 0xFFFFFFFFu, "saturates");
        Transit t;
        t.add(300);
        t.remove(100);
        require(t.get() == 200, "transit add/remove");
        t.remove(1000);
        require(t.get() == 0, "transit saturates at 0");
    }
    {   // feedback loop: 30 ms base, 2.4 ms guest work per AX frame (80 % of real time at real-time production)
        const FeedbackResult loop = run_feedback(false, 30.0, 2.4, 400);
        const FeedbackResult bounded = run_feedback(true, 30.0, 2.4, 400);
        std::printf("feedback: adapt-only mean %.1f ms max %u cap-hits %u | bounded mean %.1f ms max %u\n",
                    loop.mean_frame_ms, loop.max_frames, loop.hit_cap, bounded.mean_frame_ms, bounded.max_frames);
        require(loop.max_frames >= 100, "adapt-only: catch-up bursts of 100+ AX frames per swap (the loop)");
        require(bounded.max_frames <= 21, "bounded: at most ceil(50 / 3) + 4 frames per swap");
        require(bounded.mean_frame_ms < loop.mean_frame_ms * 0.7, "bounded: frame time well below adapt-only");
        // cheap audio (fast game): the bound changes nothing measurable
        const FeedbackResult cheap = run_feedback(false, 16.0, 0.05, 400);
        const FeedbackResult cheap_b = run_feedback(true, 16.0, 0.05, 400);
        require(cheap_b.mean_frame_ms <= cheap.mean_frame_ms + 0.5, "cheap audio: no slowdown from the bound");
    }
    {   // 30 fps with 0..2 swaps of render lag: the bound costs no audio, only shrinks refill bursts
        const BoundConfig off{};
        const BoundConfig on = parse_bound("1", nullptr, nullptr);
        for (int lag = 0; lag <= 2; ++lag) {
            const LagResult a = run_lag(off, 33.333, lag, 300);
            const LagResult b = run_lag(on, 33.333, lag, 300);
            std::printf("30 fps lag %d: off under %.1f%% max %u | bound under %.1f%% max %u\n", lag, a.underrun_pct,
                        a.max_frames, b.underrun_pct, b.max_frames);
            require(b.underrun_pct < 0.5, "30 fps + bound: no underrun");
            require(b.max_frames <= 16 && b.max_frames <= a.max_frames, "30 fps + bound: bursts at most 16 frames");
        }
    }
    {   // 10 fps, 2 swaps of lag: bound trades audio for bounded guest work (by design)
        const LagResult off = run_lag(BoundConfig{}, 100.0, 2, 300);
        const LagResult on = run_lag(parse_bound("1", nullptr, nullptr), 100.0, 2, 300);
        const LagResult wide = run_lag(parse_bound("1", "1000", "64"), 100.0, 2, 300);
        const LagResult transit = run_lag(parse_bound("1", "1000", "64", "1"), 100.0, 2, 300);
        std::printf("10 fps lag 2: off made %.2f max %u | bound50 made %.2f max %u | wide made %.2f max %u | "
                    "wide+transit made %.2f max %u\n", off.produced_ratio, off.max_frames, on.produced_ratio,
                    on.max_frames, wide.produced_ratio, wide.max_frames, transit.produced_ratio, transit.max_frames);
        require(on.max_frames <= 21 && off.max_frames > 60, "10 fps: bound caps the 97-frame double-fill bursts");
        require(on.produced_ratio > 0.55 && on.produced_ratio < 0.70, "10 fps: BOUND_MS=50 makes ~63 % of real time");
        require(transit.max_frames < wide.max_frames / 2, "transit count removes the double fill");
        require(!parse_bound(nullptr, nullptr, nullptr, "1").transit, "TRANSIT needs BOUND=1");
    }
    std::puts("audio_pace_bound_test OK");
    return 0;
}

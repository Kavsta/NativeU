// nxaudiofix: audiopace::Tick (NWIIU_AUDIO_DIRECT_TICK=1), real-time AX production with a fixed latency.
// Synthetic guest timelines: hw56-like service-point spacing (mostly 4-9 ms, waits of 6-14 ms, 1.5-3x frame spikes),
// 300 ms and 2 s host blocks; the device drains 48 kHz continuously.
#include "runtime/audio_pace.h"
#include "test_support.h"

#include <cstdint>
#include <random>
#include <vector>

namespace {
using namespace nwii::runtime::audiopace;

struct Result {
    std::vector<double> window_x;   // production / real time per 1 s window
    std::vector<bool> window_steady;
    double max_queue_err_ms{0};     // steady windows only
    double max_point_x{0};          // frames per point / (1.5 x gap), must stay <= 1 (beyond the 3-frame floor)
    uint64_t skipped{0};
    uint64_t blocked_beyond_ms{0};
    uint64_t underrun_ms{0};
};

Result simulate(uint32_t seed, bool blocks) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> small(4000, 9000);  // us
    std::uniform_real_distribution<double> u(0, 1);
    Tick tick;
    const uint32_t target = 160 * 48;
    Result r;
    const uint64_t end = 60'000'000'000ull;
    uint64_t now = 1'000'000'000ull, last = now;
    double queue = 0;               // samples per channel in the device
    uint64_t win_start = now, win_made = 0;
    uint64_t quiet_until = now + 3'000'000'000ull;  // settle after start / a block
    bool win_steady = true;
    while (now < end) {
        uint64_t gap_us = static_cast<uint64_t>(small(rng));
        const double p = u(rng);
        if (p < 0.06) gap_us = static_cast<uint64_t>(gap_us * (1.5 + 1.5 * u(rng)));   // frame spikes
        else if (p < 0.20) gap_us += 6000 + static_cast<uint64_t>(8000 * u(rng));     // main waits
        uint64_t block = 0;
        if (blocks && (now / 1'000'000'000ull) % 15 == 7 && now - last < 20'000'000ull && u(rng) < 0.02) block = 300'000;
        if (blocks && now > 40'000'000'000ull && now < 40'010'000'000ull) block = 2'000'000;
        gap_us += block;
        if (block) {
            r.blocked_beyond_ms += block / 1000 > 160 ? block / 1000 - 160 : 0;
            quiet_until = now + gap_us * 1000 + 3'000'000'000ull;
        }
        last = now;
        now += gap_us * 1000;
        // device drained the gap
        const double drain = static_cast<double>(gap_us) * 48.0 / 1000.0;
        if (queue < drain) { r.underrun_ms += static_cast<uint64_t>((drain - queue) / 48.0); queue = 0; }
        else queue -= drain;
        if (now < quiet_until) win_steady = false;
        const uint32_t n = tick.frames(now, static_cast<uint32_t>(queue), target);
        tick.commit(n);
        if (n > 3) {
            const double x = n * 3.0 / (1.5 * static_cast<double>(gap_us) / 1000.0);
            if (x > r.max_point_x) r.max_point_x = x;
        }
        queue += n * kAxFrameSamples;
        if (win_steady && now >= quiet_until) {  // queue level after this point's production
            const double err = (queue - target) / 48.0;
            const double a = err < 0 ? -err : err;
            if (a > r.max_queue_err_ms) r.max_queue_err_ms = a;
        }
        win_made += n;
        if (now - win_start >= 1'000'000'000ull) {
            r.window_x.push_back(static_cast<double>(win_made) * Tick::kFrameNs / static_cast<double>(now - win_start));
            r.window_steady.push_back(win_steady);
            win_start = now; win_made = 0; win_steady = now >= quiet_until;
        }
    }
    r.skipped = tick.skipped_frames();
    return r;
}
}  // namespace

int main() {
    for (uint32_t seed = 1; seed <= 5; ++seed) {
        const Result r = simulate(seed, true);
        test::require(r.max_point_x <= 1.0, "per point at most max(3 frames, 1.5x the gap)");
        size_t steady = 0;
        for (size_t i = 0; i < r.window_x.size(); ++i) {
            test::require(r.window_x[i] <= 1.55, "never more than 1.5x real time in any 1 s window");
            if (r.window_steady[i]) {
                ++steady;
                test::require(r.window_x[i] <= 1.02 && r.window_x[i] >= 0.98, "steady: production = real time (+-2 %)");
            }
        }
        test::require(steady > 20, "most windows are steady");
        test::require(r.max_queue_err_ms <= 30.0, "steady: queue after each point within 30 ms of the 160 ms target");
        // skipped ticks = blocked time beyond 30 ms (+ the few latency trims), never made up later
        const double skipped_ms = r.skipped * 3.0;
        test::require(skipped_ms + 60 >= r.blocked_beyond_ms && skipped_ms <= r.blocked_beyond_ms + 200,
                      "skipped time follows the blocks");
    }
    // no blocks: no underrun once settled, no skipped beyond the start trims
    const Result c = simulate(9, false);
    test::require(c.skipped * 3 <= 100, "no blocks: (almost) nothing skipped");
    // the pure clock: a 2 s gap books the queue's depth (160 ms = 53 frames) at most, the rest is skipped
    Tick t;
    test::require(t.frames(1'000'000'000ull, 160 * 48, 160 * 48) == 0, "first point: nothing due");
    const uint32_t a = t.frames(3'000'000'000ull, 0, 160 * 48);
    test::require(a == 53 && t.skipped_frames() == 666 - 53, "2 s gap: 160 ms due, the rest skipped");
    t.commit(a);
    test::require(t.frames(3'006'000'000ull, 160 * 48, 160 * 48) == 2, "then real time again (6 ms = 2 frames)");
    // trims: a high queue skips one due tick, a low queue adds one unbooked frame
    Tick h;
    h.frames(1'000'000'000ull, 0, 160 * 48);
    test::require(h.frames(1'006'000'000ull, 180 * 48, 160 * 48) == 1 && h.trims_down() == 1, "high queue: one of 2 due");
    Tick l;
    l.frames(1'000'000'000ull, 160 * 48, 160 * 48);
    const uint32_t lo = l.frames(1'006'000'000ull, 50 * 48, 160 * 48);
    test::require(lo == 3 && l.trims_up() == 1, "low queue: 2 due + 1 extra");
    l.commit(lo);
    test::require(l.frames(1'009'000'000ull, 160 * 48, 160 * 48) == 1, "the extra frame is not booked against the clock");
    // a device that does not drain (audout not started): the queue never passes target + 24 ms, the time is skipped
    Tick d;
    uint32_t q = 0;
    d.frames(1'000'000'000ull, q, 160 * 48);
    for (int i = 1; i <= 2000; ++i) {
        const uint32_t n = d.frames(1'000'000'000ull + i * 6'000'000ull, q, 160 * 48);
        d.commit(n);
        q += n * kAxFrameSamples;
        test::require(q <= (160 + 24) * 48 + kAxFrameSamples, "no drain: queue bounded by target + 24 ms");
    }
    test::require(d.skipped_frames() > 3500, "no drain: the time is skipped, not queued");
    return 0;
}

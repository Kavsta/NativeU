// Synthetic tests for the host audio output meter + jitter cushion (wp12).
// A simulated device pulls 1024-frame periods at 48 kHz (times the rate
// ratio); a simulated producer puts one swap of audio at a time.
#include "runtime/audio_out.h"
#include "test_support.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace {
using nwii::runtime::audioout::kBytesPerMs;
using nwii::runtime::audioout::Meter;
using nwii::runtime::audioout::parse_cushion_ms;
using nwii::runtime::audioout::effective_cushion_ms;

struct SimResult {
    uint64_t underruns = 0;
    double max_queue_ms = 0;
    double end_queue_ms = 0;
    uint64_t pads = 0;
};

// `period_ns` between puts of `frames_per_put` stereo frames; `hitch_at_s`
// (if >= 0) delays one put by `hitch_ms`; the producer is wall-clock (it
// catches up, as NWIIU_AUDIO_WALL_CLOCK does, capped at 100 ms) when
// `catch_up`, otherwise it loses the time (swap clock).
SimResult simulate(uint32_t cushion_ms, double seconds, int64_t period_ns, uint32_t frames_per_put,
                   double hitch_at_s = -1, int64_t hitch_ms = 0, bool catch_up = true) {
    Meter m(cushion_ms);
    SimResult r;
    double queued = 0;      // bytes in the host stream
    float ratio = 1.0f;
    const int64_t end = static_cast<int64_t>(seconds * 1e9);
    int64_t next_pull = 0;
    int64_t next_put = 1'000'000;  // the device starts before the first put
    bool hitched = false;
    uint64_t owed_frames = 0;
    while (next_pull < end || next_put < end) {
        if (next_pull <= next_put) {
            const double need = 4096.0 * ratio;
            const double additional = std::max(0.0, need - queued);
            m.on_pull(static_cast<int>(std::lround(additional)), static_cast<int>(std::lround(need)));
            queued = std::max(0.0, queued - need);
            next_pull += static_cast<int64_t>(1024.0 / 48000.0 * 1e9);
            continue;
        }
        int64_t now = next_put;
        uint64_t frames = frames_per_put;
        if (!hitched && hitch_at_s >= 0 && now >= static_cast<int64_t>(hitch_at_s * 1e9)) {
            hitched = true;
            now += hitch_ms * 1'000'000;
            if (catch_up) owed_frames = std::min<uint64_t>(hitch_ms, 100) * 48;
            next_put = now;
        }
        frames += owed_frames;
        owed_frames = 0;
        const uint32_t bytes = static_cast<uint32_t>(frames * 4);
        const auto plan = m.plan_put(bytes, static_cast<uint32_t>(queued), now);
        ratio = cushion_ms ? plan.ratio : 1.0f;
        if (plan.pad_bytes) ++r.pads;
        queued += plan.pad_bytes + (plan.drop ? 0 : bytes);
        r.max_queue_ms = std::max(r.max_queue_ms, queued / kBytesPerMs);
        next_put += period_ns;
    }
    r.underruns = m.underruns();
    r.end_queue_ms = queued / kBytesPerMs;
    return r;
}

constexpr int64_t kVblank = 16683350;  // 59.94 Hz

void test_parse() {
    test::require(parse_cushion_ms(nullptr) == 0 && parse_cushion_ms("") == 0 && parse_cushion_ms("x") == 0 &&
                      parse_cushion_ms("40ms") == 0,
                  "unset / bad cushion = off");
    test::require(parse_cushion_ms("60") == 60 && parse_cushion_ms("9000") == 500, "cushion ms, capped at 500");
}

void test_off_changes_nothing() {
    Meter m(0);
    for (int i = 0; i < 100; ++i) {
        const auto p = m.plan_put(3200, i % 3 == 0 ? 0 : 100000, i * kVblank);
        test::require(p.pad_bytes == 0 && !p.drop && p.ratio == 1.0f, "cushion off: plain put");
    }
}

void test_first_put_and_reprime() {
    Meter m(60);
    m.on_pull(4096, 4096);  // before the first put: device start-up, not an underrun
    test::require(m.underruns() == 0, "pulls before the first put are not underruns");
    auto p = m.plan_put(3200, 0, 1);
    test::require(p.pad_bytes == 60 * kBytesPerMs - 3200 && p.pad_bytes % 4 == 0 && !p.drop,
                  "first put primes the cushion (frame-aligned)");
    p = m.plan_put(3200, 60 * kBytesPerMs, 2);
    test::require(p.pad_bytes == 0, "no pad while the cushion holds");
    m.on_pull(40, 4096);  // resampler look-ahead shortfall
    test::require(m.underruns() == 0, "a few frames short is not an underrun");
    p = m.plan_put(3200, 60 * kBytesPerMs, 3);
    test::require(p.pad_bytes == 0, "no re-prime without an underrun");
    m.on_pull(4096, 4096);
    test::require(m.underruns() == 1, "an empty pull is an underrun");
    p = m.plan_put(3200, 0, 4);
    test::require(p.pad_bytes == 60 * kBytesPerMs - 3200, "first put after an underrun re-primes");
    p = m.plan_put(3200, 0, 5);
    test::require(p.pad_bytes == 0, "re-prime once per underrun, not every put");
}

void test_ceiling_drops() {
    Meter m(50);
    m.plan_put(3200, 0, 1);
    const auto p = m.plan_put(3200, 50 * kBytesPerMs * 4 + 1, 2);
    test::require(p.drop && m.dropped_bytes() == 3200 && p.ratio > 1.0f, "over the ceiling: dropped, rate up");
}

// 800 samples per 59.94 Hz swap = 47952 Hz against a 48 kHz device: the
// stream drains ~1 ms every 21 s. Without a cushion the device starves over
// and over; with one the +-0.5 % nudge holds it.
void test_rate_mismatch() {
    const auto off = simulate(0, 120, kVblank, 800);
    test::require(off.underruns > 100, "no cushion: a 47952 Hz producer starves a 48 kHz device");
    const auto on = simulate(50, 120, kVblank, 800);
    test::require(on.underruns == 0, "cushion 50: no underrun in 120 s at 47952 Hz");
    test::require(on.end_queue_ms > 15 && on.max_queue_ms < 110, "the queue stays around the cushion");
}

// Wall-clock production with one 80 ms frame (a shader build burst): a 100 ms
// cushion rides it out; without one it starves.
void test_hitch() {
    const int64_t period = 16'666'667;  // wall-clock production: exactly 800 frames per 16.67 ms
    const auto off = simulate(0, 30, period, 800, 10.0, 80);
    test::require(off.underruns >= 1, "no cushion: an 80 ms frame starves the device");
    const auto on = simulate(100, 30, period, 800, 10.0, 80);
    test::require(on.underruns == 0 && on.pads == 1, "cushion 100: an 80 ms frame plays through");
    // A longer stall than the cushion: one underrun, one re-prime, then clean again.
    const auto lng = simulate(60, 60, period, 800, 10.0, 250);
    test::require(lng.underruns >= 1 && lng.underruns <= 12 && lng.pads == 2,
                  "longer stall: one starvation episode, re-primed once");
    // Catch-up bursts (wall clock produces the missed 100 ms in one put) drain back.
    test::require(lng.end_queue_ms < 125, "catch-up burst drains back towards the cushion");
}

void test_stats_line() {
    Meter m(40);
    test::require(m.stats_line(1'000).empty(), "first call arms the stats clock");
    m.plan_put(3200, 0, 2'000);
    m.on_pull(4096, 4096);
    m.on_pull(4096, 4096);
    const auto line = m.stats_line(1'000'002'000);
    test::require(line.find("AUDIO-OUT underruns=2 (+2)") == 0 && line.find("cushion_ms=40") != std::string::npos,
                  "stats line: underruns, cushion");
    test::require(m.stats_line(1'500'000'000).empty(), "one line per wall second");
}
// nxaudiofix (12-26): with device-paced production (NWIIU_AUDIO_DEVICE_CLOCK=1) the producer keeps the queue at its
// own 160-800 ms target; a cushion's 4x ceiling (240 ms at 60) then drops a large share of every put. The cushion is
// off whenever the device clock is on; without it the cushion behaves as before.
void test_cushion_off_with_device_clock() {
    test::require(effective_cushion_ms(60, true) == 0, "device clock on: no cushion");
    test::require(effective_cushion_ms(60, false) == 60, "device clock off: cushion kept");
    test::require(effective_cushion_ms(0, false) == 0, "no cushion stays none");
    // the old drop: 60 ms cushion, a producer holding 500 ms queued loses every put
    Meter m(effective_cushion_ms(60, false));
    test::require(m.plan_put(576, 500 * kBytesPerMs, 1).drop, "cushion 60: a 500 ms queue drops the put");
    Meter d(effective_cushion_ms(60, true));
    test::require(!d.plan_put(576, 500 * kBytesPerMs, 1).drop && d.dropped_bytes() == 0, "device clock: nothing dropped");
}

// asa-audio-1231: a title whose level runs at 30-37 fps (ASA level 1 on the Mac). The swap clock queues 800 samples per
// swap whatever the frame took, so at 30 fps half of real time is produced: the device starves on every pull window.
// Wall-clock production (1600 samples per 33.4 ms frame) with a 60 ms cushion plays clean.
void test_low_fps_swap_clock() {
    const int64_t frame30 = 2 * kVblank;
    const auto swap_clock = simulate(0, 30, frame30, 800, -1, 0, false);
    test::require(swap_clock.underruns > 300, "swap clock at 30 fps: the device starves all the time");
    const auto swap_cushion = simulate(60, 30, frame30, 800, -1, 0, false);
    test::require(swap_cushion.underruns > 200 && swap_cushion.pads > 200,
                  "a cushion cannot hide a 50 % production deficit (a silence re-prime ~8 times a second)");
    const auto wall = simulate(60, 30, 33'333'333, 1600);  // wall clock: elapsed time x 48 kHz, 1600 per 33.3 ms
    test::require(wall.underruns == 0, "wall clock + cushion 60 at 30 fps: no underrun");
    // 37 fps (27 ms frames), wall clock: 1296 samples per frame
    const auto wall37 = simulate(60, 30, 27'000'000, 1296);
    test::require(wall37.underruns == 0, "wall clock + cushion 60 at 37 fps: no underrun");
}
}  // namespace

int main() {
    test_cushion_off_with_device_clock();
    test_parse();
    test_off_changes_nothing();
    test_first_put_and_reprime();
    test_ceiling_drops();
    test_rate_mismatch();
    test_hitch();
    test_stats_line();
    test_low_fps_swap_clock();
    return 0;
}

// nxaudio4: direct AX servicing (runtime/audio_pace.h, Direct; NWIIU_AUDIO_DIRECT=1) end to end with the audout pump
// ring (nx/audio_ring.h, concealment on), synthetic PCM, synthetic guest timelines (48 kHz sample clock):
//   - a guest frame = compute time (the scheduler passes its interrupt boundary: a service point every period) and
//     host-blocked time (a file read, a render-ring wait, an inline shader build: no scheduler point at all), then a
//     swap;
//   - the guest makes the owed AX frames at `rate` x real time while it computes, nothing while blocked;
//   - the pump pops 1024 frames every 1024 samples at exactly 48 kHz (audout).
// The nxaudio3 baseline (Adaptive, swap-only) is simulated on the same timelines: there the frames made during a
// frame reach the ring at the next swap plus the render thread's lag (they travel in the swap command).
// Checks (USER HW 12-23: gaps at transitions, stutter on the 6-7 fps world map with uneven frame times, "pacing up
// and down" in levels at 7-10 fps):
//   - tempo/pitch: the ring never drops (every made sample is played, in order) and, after warm-up, never underruns:
//     the output is the guest's sine played contiguously at the fixed 48 kHz (no inserted silence or loops, no
//     resampling anywhere = constant pitch and tempo);
//   - small bursts: at most cap AX frames per service point (vs 50-100 per swap before);
//   - stalls of 0.5-20 s with no swap: no underrun while the guest computes (loads), bounded queue (latency);
//   - a host block longer than the queue: one concealed gap, no click above the threshold, back to real data at once.
#undef NDEBUG
#include "nx/audio_ring.h"
#include "runtime/audio_pace.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <vector>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

namespace {
using namespace nwii::runtime::audiopace;
using nwii::nx::audio::Ring;

struct Lcg {
    uint32_t s;
    double next() { s = s * 1664525u + 1013904223u; return static_cast<double>(s >> 8) / 16777216.0; }
};

struct Frame {
    double compute_ms;
    double blocked_ms;  // at the end of the frame, before the swap (point-free)
    bool swap{true};    // false: a load stretch, no swap at the end
};

struct Result {
    uint64_t underruns{}, silent{}, concealed{}, dropped{};
    int max_step{};
    uint32_t max_point_frames{};
    uint32_t max_queued_ms{}, min_queued_ms{100000};
    uint32_t max_owed{};
    double resume_real_ms{-1};  // after the long host block: ms until real data plays again (-1 = no block)
};

// direct: Direct at points + swaps; else Adaptive at swaps, delivery after `lag_frames` swaps (render thread).
Result simulate(const std::function<Frame(int, Lcg&)>& timeline, double seconds, bool direct, double rate = 1.5,
                int lag_frames = 1, double warmup_s = 2.0, bool loading = false, double block_at_s = -1,
                double block_ms = 0) {
    const Config base = parse("1", nullptr, nullptr);
    const AdaptConfig ad = parse_adapt("1", nullptr, nullptr, nullptr);
    const DirectConfig dc = parse_direct("1", nullptr, nullptr, nullptr, nullptr);
    Adaptive actl;
    Direct dctl;
    DirectGuard guard;  // nxaudiodirect: the runtime applies the backlog guard after Direct
    const GuardConfig gcfg = parse_guard(nullptr);
    uint32_t made_since_point = 0;
    Ring ring(65536);
    ring.set_conceal(true);
    Lcg rng{777};
    const double total = seconds * 48000.0, warm = warmup_s * 48000.0;
    const double period = static_cast<double>(dc.period_ns) / 1e6 * 48.0;
    uint64_t gen = 0;
    uint32_t owed = 0;
    std::vector<int16_t> made;
    std::deque<std::pair<int, std::vector<int16_t>>> in_flight;  // baseline: (swaps until delivery, frames)
    std::vector<int16_t> buf(1024 * 2);
    int16_t prev = 0;
    bool have_prev = false, warmed = false;
    uint64_t u0 = 0, s0 = 0, c0 = 0;
    double credit = 0, now = 0, next_pop = 0, last_point = -1;
    Result r;
    int frame_no = 0;
    bool blocked_done = block_at_s < 0;
    double block_end = -1;
    auto make_until = [&](double t_end) {  // guest computes from `now` to t_end
        credit += rate * (t_end - now) / kAxFrameSamples;
        uint32_t m = static_cast<uint32_t>(credit);
        if (m > owed) m = owed;
        credit -= m;
        if (credit > 2.0) credit = 2.0;
        for (uint32_t f = 0; f < m * kAxFrameSamples; ++f, ++gen) {
            const auto v = static_cast<int16_t>(12000.0 * std::sin(2.0 * M_PI * 440.0 * static_cast<double>(gen) / 48000.0));
            made.push_back(v);
            made.push_back(v);
        }
        owed -= m;
        made_since_point += m;
    };
    auto pops_until = [&](double t) {
        while (next_pop <= t && next_pop < total) {
            if (!warmed && next_pop >= warm) { warmed = true; u0 = ring.underruns(); s0 = ring.silent_frames(); c0 = ring.concealed_frames(); }
            const uint32_t real = ring.pop_fill(buf.data(), 1024);
            if (block_end > 0 && r.resume_real_ms < 0 && next_pop >= block_end && real > 0)
                r.resume_real_ms = (next_pop - block_end) / 48.0;
            for (int i = 0; i < 1024; ++i) {
                const int16_t v = buf[i * 2];
                if (have_prev) { const int d = std::abs(v - prev); if (d > r.max_step) r.max_step = d; }
                prev = v;
                have_prev = true;
            }
            next_pop += 1024;
        }
    };
    auto queued_now = [&] { return ring.queued() + 2 * 1024; };
    auto note_queue = [&] {
        if (!warmed) return;
        const uint32_t q = queued_now() / 48;
        if (q > r.max_queued_ms) r.max_queued_ms = q;
        if (q < r.min_queued_ms) r.min_queued_ms = q;
    };
    auto point = [&](bool swap) {
        if (direct) {
            if (!made.empty()) ring.push(made.data(), static_cast<uint32_t>(made.size() / 2));
            made.clear();
            note_queue();
            const uint64_t gap = last_point < 0 ? 0 : static_cast<uint64_t>((now - last_point) / 48.0 * 1e6);
            last_point = now;
            const uint32_t want = dctl.frames(dc, ad, gap, queued_now() + owed * kAxFrameSamples, loading);
            const uint32_t n = guard.limit(gcfg, dc, static_cast<uint64_t>(now / 48.0 * 1e6) + 1, gap, made_since_point, owed, want);
            made_since_point = 0;
            if (n > r.max_point_frames) r.max_point_frames = n;
            owed += n;
        } else if (swap) {
            in_flight.emplace_back(lag_frames, std::move(made));
            made.clear();
            for (auto& f : in_flight) --f.first;
            while (!in_flight.empty() && in_flight.front().first < 0) {
                auto& v = in_flight.front().second;
                if (!v.empty()) ring.push(v.data(), static_cast<uint32_t>(v.size() / 2));
                in_flight.pop_front();
            }
            note_queue();
            const uint64_t gap = last_point < 0 ? 0 : static_cast<uint64_t>((now - last_point) / 48.0 * 1e6);
            last_point = now;
            const uint32_t n = actl.frames(base, ad, gap, queued_now() + owed * kAxFrameSamples);
            if (n > r.max_point_frames) r.max_point_frames = n;
            owed += n;
        }
        if (owed > r.max_owed) r.max_owed = owed;
    };
    while (now < total) {
        Frame f = timeline(frame_no++, rng);
        bool injected = false;
        if (!blocked_done && now >= block_at_s * 48000.0) {
            f.blocked_ms += block_ms;
            blocked_done = injected = true;
        }
        const double c_end = now + f.compute_ms * 48.0;
        while (true) {  // compute: a service point every period
            const double t = std::min(c_end, now + period);
            pops_until(t);
            make_until(t);
            now = t;
            if (now >= c_end) break;
            point(false);
        }
        if (f.blocked_ms > 0) {
            const double b_end = now + f.blocked_ms * 48.0;
            if (injected) block_end = b_end;
            pops_until(b_end);
            now = b_end;
        }
        if (f.swap) point(true);
        else if (direct) point(false);
    }
    r.underruns = ring.underruns() - u0;
    r.silent = ring.silent_frames() - s0;
    r.concealed = ring.concealed_frames() - c0;
    r.dropped = ring.dropped();
    return r;
}

void print(const char* name, const Result& r) {
    std::printf("%-34s underruns=%llu concealed_ms=%llu silent_ms=%llu dropped=%llu step=%d burst=%u queued_ms=%u..%u\n",
                name, static_cast<unsigned long long>(r.underruns), static_cast<unsigned long long>(r.concealed / 48),
                static_cast<unsigned long long>(r.silent / 48), static_cast<unsigned long long>(r.dropped), r.max_step,
                r.max_point_frames, r.min_queued_ms == 100000 ? 0 : r.min_queued_ms, r.max_queued_ms);
}

// timelines
Frame steady60(int, Lcg&) { return {16.6, 0}; }
// levels at 7-10 fps: 100-143 ms frames, of which 0-40 ms is a host wait at the swap (render-bound)
Frame ingame7to10(int, Lcg& g) {
    const double t = 100.0 + 43.0 * g.next();
    const double b = 40.0 * g.next();
    return {t - b, b};
}
// world map at ~6-7 fps with swings: frames of 100 ms and 400 ms in random order, host waits up to 150 ms
Frame map_swing(int, Lcg& g) {
    const double t = g.next() < 0.5 ? 100.0 : 400.0;
    const double b = (t > 200 ? 150.0 : 30.0) * g.next();
    return {t - b, b};
}
}  // namespace

int main() {
    // words
    {
        const DirectConfig off = parse_direct(nullptr, nullptr, nullptr, nullptr, nullptr);
        require(!off.on && off.period_ns == 6'000'000 && off.cap_frames == 6 && off.floor_samples == 160 * 48 &&
                    off.load_floor_samples == 500 * 48, "direct defaults");
        const DirectConfig hi = parse_direct("1", "999", "999", "9999", "9999");
        require(hi.on && hi.period_ns == 50'000'000 && hi.cap_frames == 64 && hi.floor_samples == 800 * 48 &&
                    hi.load_floor_samples == 1200 * 48, "direct clamps high");
        const DirectConfig lo = parse_direct("1", "0", "0", "0", "0");
        require(lo.period_ns == 2'000'000 && lo.cap_frames == 1 && lo.floor_samples == 40 * 48 && lo.load_floor_samples == 0,
                "direct clamps low");
    }
    // controller
    {
        const DirectConfig d = parse_direct("1", nullptr, nullptr, nullptr, nullptr);
        const AdaptConfig a = parse_adapt("1", nullptr, nullptr, nullptr);
        Direct c;
        require(c.frames(d, a, 0, 0, false) == 6, "starved: at most cap per point");
        require(c.target_samples() == 160 * 48, "floor target");
        require(c.frames(d, a, 6'000'000, 160 * 48, false) == 0, "at the target: nothing");
        require(c.frames(d, a, 6'000'000, 160 * 48 - 1, false) == 1, "refill rounds up");
        // a 200 ms point-free gap: fast attack, target = 64 + 200 + 50 ms
        c.frames(d, a, 200'000'000, 0, false);
        require(c.estimate_samples() == 200 * 48 && c.target_samples() == (64 + 250) * 48, "gap attack");
        // held for 10 s of 6 ms points, then released over seconds, down to the floor after ~30 s
        for (int i = 0; i < 1660; ++i) c.frames(d, a, 6'000'000, 0, false);
        require(c.estimate_samples() == 200 * 48, "peak held 10 s");
        for (int i = 0; i < 166; ++i) c.frames(d, a, 6'000'000, 0, false);
        require(c.estimate_samples() > 150 * 48 && c.estimate_samples() < 200 * 48, "then a slow release");
        for (int i = 0; i < 166 * 30; ++i) c.frames(d, a, 6'000'000, 0, false);
        require(c.target_samples() == 160 * 48, "released to the floor");
        // a LOAD-BLOCK episode: pre-buffer floor
        c.frames(d, a, 6'000'000, 0, true);
        require(c.target_samples() == 500 * 48, "load floor");
        // a 3 s block counts as the ceiling
        c.frames(d, a, 3'000'000'000ull, 0, false);
        require(c.target_samples() == 800 * 48, "ceiling");
    }

    // 60 fps, no blocks: no underruns, small bursts, low latency
    {
        const Result r = simulate(steady60, 10, true);
        print("direct 60fps", r);
        require(r.underruns == 0 && r.dropped == 0 && r.max_point_frames <= 6 && r.max_queued_ms <= 200, "60 fps");
    }
    // levels at 7-10 fps with host waits: baseline vs direct (USER: "pacing up and down with stutters")
    {
        const Result a = simulate(ingame7to10, 20, false);
        const Result d = simulate(ingame7to10, 20, true);
        print("adapt (nxaudio3) ingame 7-10 fps", a);
        print("direct ingame 7-10 fps", d);
        require(a.max_point_frames > 40, "baseline bursts: 50-100 AX frames per swap");
        require(d.underruns == 0 && d.dropped == 0, "7-10 fps: contiguous playback at 48 kHz (constant tempo/pitch)");
        require(d.max_point_frames <= 6, "7-10 fps: small bursts");
        require(d.max_queued_ms <= 350, "7-10 fps: bounded latency");
        // a slower sound path (the guest makes AX frames at exactly real time while it computes)
        const Result d1 = simulate(ingame7to10, 20, true, 1.25);
        print("direct ingame 7-10 fps rate 1.25", d1);
        require(d1.underruns == 0 && d1.dropped == 0, "7-10 fps at rate 1.25");
    }
    // world map: 100 <-> 400 ms swings with host waits up to 150 ms
    {
        // rate 2: the AX callbacks make 2 x real time while the guest computes (HW: ~0.1 ms per 3 ms AX frame,
        // so the limit is scheduling, not cost)
        const Result a = simulate(map_swing, 30, false, 2.0);
        const Result d = simulate(map_swing, 30, true, 2.0);
        print("adapt (nxaudio3) map 100<->400 ms", a);
        print("direct map 100<->400 ms", d);
        require(a.underruns > 0, "baseline: the map swings underrun (USER: map stuttery)");
        require(d.underruns == 0 && d.dropped == 0, "map swings: contiguous playback");
        require(d.max_queued_ms <= 500, "map swings: bounded latency");
        // a starved sound path (1.5 x while computing, ~1.2 x overall): far fewer gaps than the baseline
        const Result a15 = simulate(map_swing, 30, false, 1.5);
        const Result d15 = simulate(map_swing, 30, true, 1.5);
        print("adapt map rate 1.5", a15);
        print("direct map rate 1.5", d15);
        require(d15.concealed + d15.silent < (a15.concealed + a15.silent) / 4, "map, starved: 4x less gap time");
    }
    // transitions: 0.5-20 s with no swap while the guest computes (with 80 ms host reads every 300 ms)
    for (double stall_s : {0.5, 2.0, 5.0, 20.0}) {
        auto tl = [stall_s](int n, Lcg& g) -> Frame {
            if (n >= 40 && n < 40 + static_cast<int>(stall_s * 1000 / 300)) return {220, 80, false};  // the load, no swaps
            if (n == 40 + static_cast<int>(stall_s * 1000 / 300)) return {100, 0};
            return ingame7to10(n, g);
        };
        auto sw = [&](int n, Lcg& g) { return tl(n, g); };
        const Result a = simulate(sw, 10 + stall_s, false);
        const Result d = simulate(sw, 10 + stall_s, true);
        char name[64];
        std::snprintf(name, sizeof name, "adapt load %.1f s", stall_s);
        print(name, a);
        std::snprintf(name, sizeof name, "direct load %.1f s", stall_s);
        print(name, d);
        require(d.underruns == 0 && d.dropped == 0, "load window (guest computing, short reads): no gap");
        require(d.max_queued_ms <= 820, "load window: bounded latency");
    }
    // a host block longer than any queue (1.5 s, e.g. a big synchronous read): one concealed gap, no click, real
    // data again at the next pop after the guest is back
    {
        const Result d = simulate(ingame7to10, 12, true, 1.5, 1, 2.0, false, 6.0, 1500);
        print("direct host block 1.5 s", d);
        require(d.underruns > 0 && d.dropped == 0, "host block: underruns (nothing can run)");
        require(d.max_step <= 2400, "host block: no click above the threshold");
        require(d.resume_real_ms >= 0 && d.resume_real_ms <= 30, "host block: real audio within 30 ms of the resume");
    }
    // a LOAD-BLOCK episode pre-buffer covers a 400 ms host block that the 120 ms floor would not
    {
        const Result plain = simulate(ingame7to10, 12, true, 1.5, 1, 2.0, false, 6.0, 400);
        const Result pre = simulate(ingame7to10, 12, true, 1.5, 1, 2.0, true, 6.0, 400);
        print("direct 400 ms block", plain);
        print("direct 400 ms block, load floor", pre);
        require(pre.underruns == 0, "load floor pre-buffer covers a 400 ms block");
    }
    std::printf("nx_audio_direct_test OK\n");
    return 0;
}

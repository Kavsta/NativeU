// nxaudio3: adaptive device pacing (runtime/audio_pace.h, Adaptive) end to end with the audout pump ring
// (nx/audio_ring.h, concealment on), synthetic PCM. Simulated timeline in samples (48 kHz):
//   - the game swaps every T (jittered); at each swap the AX frames made since the last swap land in the ring,
//     then the controller decides how many AX frames to request for the next frame (queued = ring + 2 device buffers,
//     plus frames still owed by the guest);
//   - the guest makes at most `rate` x real time of AX frames per interval (rate 4: callbacks not starved; 0.3..1.0:
//     they compete with a busy main thread); what it could not make stays owed;
//   - the pump pops 1024 frames every 1024 samples (audout buffer release).
// Checks: no discontinuity above the threshold in the output (sine: real steps <= ~700), no underrun after warm-up
// with unstarved callbacks for 4..60 fps with +-30 % jitter, bounded owed frames, bounded latency; and the old fixed
// controller (frames_to_queue, 64 ms / 8 frames) underruns at the same fps (documents the hw21 failure).
#undef NDEBUG
#include "nx/audio_ring.h"
#include "runtime/audio_pace.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

namespace {
using namespace nwii::runtime::audiopace;
using nwii::nx::audio::Ring;

struct Result {
    uint64_t underruns_after_warmup{};
    uint64_t silent_frames_after_warmup{};
    int max_step{};
    uint32_t max_owed{};
    uint32_t max_queued{};
};

struct Lcg {
    uint32_t s;
    double next() { s = s * 1664525u + 1013904223u; return static_cast<double>(s >> 8) / 16777216.0; }
};

// interval_ms: mean swap interval; jitter: +-fraction; rate: guest AX throughput (1 = real time);
// adaptive: Adaptive vs the old frames_to_queue; stall_at_ms: one extra-long interval (ms, 0 = none).
Result simulate(double interval_ms, double jitter, double rate, bool adaptive, double stall_ms = 0,
                double seconds = 12.0) {
    const Config base = parse("1", nullptr, nullptr);
    const AdaptConfig ad = parse_adapt("1", nullptr, nullptr, nullptr);
    Adaptive ctl;
    Ring ring(65536);
    ring.set_conceal(true);
    Lcg rng{12345};
    const double total = seconds * 48000.0;
    const double warmup = 1.5 * 48000.0;
    double next_swap = 0, next_pop = 0;
    uint64_t gen_pos = 0;          // sample index of the synthetic sine the guest makes next
    uint32_t owed = 0;             // AX frames requested, not yet made
    std::vector<int16_t> made;     // made during this frame, lands at the next swap
    std::vector<int16_t> buf(1024 * 2);
    int16_t prev = 0;
    bool have_prev = false;
    double last_swap = -1;
    bool stalled = false;
    double credit = 0;
    Result r;
    uint64_t under0 = 0, silent0 = 0;
    bool warm = false;
    auto make = [&](uint32_t frames) {
        for (uint32_t f = 0; f < frames * kAxFrameSamples; ++f, ++gen_pos) {
            const auto v = static_cast<int16_t>(12000.0 * std::sin(2.0 * M_PI * 440.0 * static_cast<double>(gen_pos) / 48000.0));
            made.push_back(v);
            made.push_back(v);
        }
    };
    while (next_swap < total || next_pop < total) {
        if (next_pop <= next_swap) {
            if (!warm && next_pop >= warmup) { warm = true; under0 = ring.underruns(); silent0 = ring.silent_frames(); }
            ring.pop_fill(buf.data(), 1024);
            for (int i = 0; i < 1024; ++i) {
                const int16_t v = buf[i * 2];
                if (have_prev) { const int d = std::abs(v - prev); if (d > r.max_step) r.max_step = d; }
                prev = v;
                have_prev = true;
            }
            next_pop += 1024;
            continue;
        }
        // swap: what the guest made lands, then pacing for the next frame
        if (!made.empty()) ring.push(made.data(), static_cast<uint32_t>(made.size() / 2));
        made.clear();
        const uint32_t queued = ring.queued() + 2 * 1024;
        if (queued > r.max_queued) r.max_queued = queued;
        const uint64_t iv_ns = last_swap < 0 ? 0 : static_cast<uint64_t>((next_swap - last_swap) / 48.0 * 1e6);
        last_swap = next_swap;
        uint32_t n;
        if (adaptive) n = ctl.frames(base, ad, iv_ns, queued + owed * kAxFrameSamples);
        else n = frames_to_queue(base, queued);
        owed += n;
        if (owed > r.max_owed) r.max_owed = owed;
        double iv = interval_ms * (1.0 + jitter * (2.0 * rng.next() - 1.0));
        if (stall_ms > 0 && !stalled && next_swap > 6.0 * 48000.0) { iv = stall_ms; stalled = true; }
        // the guest makes up to rate x the interval worth of AX frames before the next swap
        credit += rate * iv * 48.0 / kAxFrameSamples;
        const uint32_t can = static_cast<uint32_t>(credit);
        const uint32_t m = owed < can ? owed : can;
        credit -= m;
        if (credit > 4.0) credit = 4.0;  // idle capacity does not bank
        make(m);
        owed -= m;
        next_swap += iv * 48.0;
    }
    r.underruns_after_warmup = ring.underruns() - under0;
    r.silent_frames_after_warmup = ring.silent_frames() - silent0;
    return r;
}
}  // namespace

int main() {
    // words
    const AdaptConfig off = parse_adapt(nullptr, nullptr, nullptr, nullptr);
    require(!off.on && off.max_samples == 800 * 48 && off.margin_samples == 64 * 48 && off.cap_frames == 160, "adapt defaults");
    const AdaptConfig cl = parse_adapt("1", "9999", "0", "9999");
    require(cl.on && cl.max_samples == 1300 * 48 && cl.margin_samples == 5 * 48 && cl.cap_frames == 250, "adapt clamps high");
    const AdaptConfig cl2 = parse_adapt("1", "1", "999", "1");
    require(cl2.max_samples == 100 * 48 && cl2.margin_samples == 200 * 48 && cl2.cap_frames == 8, "adapt clamps low");

    // controller basics
    {
        const Config base = parse("1", nullptr, nullptr);
        const AdaptConfig a = parse_adapt("1", nullptr, nullptr, nullptr);
        Adaptive c;
        // first call (no interval): fills to the base target
        require(c.frames(base, a, 0, 0) == (64 * 48 + 143) / 144, "first call: base target");
        // 60 fps: the target stays at the 64 ms floor, want = 64 + 16.7 ms
        for (int i = 0; i < 50; ++i) c.frames(base, a, 16'666'667, 64 * 48);
        require(c.target_samples() == 800 + 64 * 48 + 200, "60 fps: 16.7 + 64 + 4.2 ms");
        // 6 fps: fast attack to the interval, target = est + est/4
        c.frames(base, a, 166'666'667, 0);
        require(c.estimate_samples() == 8000 && c.target_samples() == 8000 + 64 * 48 + 2000, "6 fps: est 167 ms, target 272 ms");
        require(c.last_frames() == (8000 + 64 * 48 + 2000 + 8000 + 143) / 144, "starved at 6 fps: target + one interval");
        // slow release: one fast frame does not collapse the estimate
        c.frames(base, a, 16'666'667, 0);
        require(c.estimate_samples() > 7000, "slow release");
        // a 3 s stall counts as the 800 ms ceiling
        c.frames(base, a, 3'000'000'000ull, 0);
        require(c.estimate_samples() == 800 * 48 && c.target_samples() == 800 * 48, "stall: ceiling");
        require(c.frames(base, a, 100'000'000, 800 * 48) == 0, "full queue: nothing");
    }

    // old controller at hardware frame rates: the hw21 failure, reproduced
    {
        const Result old6 = simulate(166.7, 0.3, 1.0, false);
        std::printf("old 6 fps: underruns=%llu silent_ms=%llu max_step=%d\n",
                    static_cast<unsigned long long>(old6.underruns_after_warmup),
                    static_cast<unsigned long long>(old6.silent_frames_after_warmup / 48), old6.max_step);
        require(old6.underruns_after_warmup > 50, "old pacing underruns at 6 fps (hw21)");
    }

    // adaptive, guest callbacks not starved (can make 4x real time when owed): no underrun after warm-up from 60 down
    // to 4 fps, +-30 % jitter
    const double fps_list[] = {60, 30, 20, 15, 10, 8, 6, 5, 4};
    for (double fps : fps_list) {
        const Result r = simulate(1000.0 / fps, 0.3, 4.0, true);
        std::printf("adapt %4.0f fps: underruns=%llu silent_ms=%llu max_step=%d max_owed=%u max_queued_ms=%u\n", fps,
                    static_cast<unsigned long long>(r.underruns_after_warmup),
                    static_cast<unsigned long long>(r.silent_frames_after_warmup / 48), r.max_step, r.max_owed,
                    r.max_queued / 48);
        require(r.underruns_after_warmup == 0, "adaptive: no underrun (callbacks not starved)");
        require(r.max_step <= 2400, "adaptive: no discontinuity");
        require(r.max_queued <= 800 * 48 + 2 * 1024 + 160 * 144, "adaptive: latency bounded");
    }

    // adaptive, guest producer at 30..100 % of real time: never a discontinuity, owed frames bounded
    const double rates[] = {0.3, 0.5, 0.75, 0.9, 1.0};
    for (double rate : rates) {
        for (double fps : {30.0, 10.0, 6.0}) {
            const Result r = simulate(1000.0 / fps, 0.3, rate, true);
            std::printf("adapt rate %.2f %2.0f fps: underruns=%llu silent_ms=%llu max_step=%d max_owed=%u\n", rate, fps,
                        static_cast<unsigned long long>(r.underruns_after_warmup),
                        static_cast<unsigned long long>(r.silent_frames_after_warmup / 48), r.max_step, r.max_owed);
            require(r.max_step <= 2400, "adaptive, slow producer: no discontinuity above the threshold");
            require(r.max_owed <= 800 * 48 / 144 + 160, "adaptive, slow producer: owed frames bounded (no pile-up)");
        }
    }

    // one 800 ms stall in a 6 fps stream: underruns allowed (concealment + fade), no discontinuity, then recovers
    {
        const Result r = simulate(166.7, 0.3, 1.0, true, 800.0);
        std::printf("adapt 6 fps + 800 ms stall: underruns=%llu silent_ms=%llu max_step=%d\n",
                    static_cast<unsigned long long>(r.underruns_after_warmup),
                    static_cast<unsigned long long>(r.silent_frames_after_warmup / 48), r.max_step);
        require(r.max_step <= 2400, "stall: no discontinuity");
        require(r.silent_frames_after_warmup < 800 * 48, "stall: silence shorter than the stall");
    }
    std::printf("nx_audio_adapt_test: ok\n");
    return 0;
}

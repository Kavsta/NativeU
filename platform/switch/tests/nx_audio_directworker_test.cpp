// nxaudiodirect (2026-12-24, fablepace brief B): AUDIO_DIRECT on the best line, the service point on the Cafe 0+2
// host worker (runtime/audio_pace.h point_worker, DirectGuard) with the audout pump ring (nx/audio_ring.h,
// concealment on). Synthetic timelines on a 48 kHz sample clock, no game data.
//
// The 1581 MHz frames of hw56 (fablepace section 0): frame lengths step by whole vblanks (50 / 66.7 / 83.4 ms) and
// jump between them, with a 1.5-3x spike about once a second. Each frame ends with main's worker blocked in a host
// call (pace wait 6-14 ms, render-ring wait), the Cafe 0+2 worker keeps running rounds (and AX callbacks).
//   adapt   the best30 path: AX frames requested at the swap only (Adaptive, margin 64), mixed frames popped into the
//           swap command and put by the render thread one frame later;
//   main    DIRECT with the point on main's worker only (points stop while main is blocked);
//   worker  DIRECT with the point on the Cafe 0+2 worker (this change) + swap points.
// Checks:
//   - underruns under 50 -> 83 ms swings and spikes: adapt > 0, worker == 0;
//   - sample-exact: the right channel carries a frame index code; every played sample after warm-up is the next one
//     the guest made (no drop, no repeat, no inserted gap) = constant tempo and pitch at the fixed 48 kHz;
//   - negative control: one dropped AX frame breaks the sample-exact check (the check has teeth);
//   - guard: owed never reaches 2 x cap; a slow guest (makes 40 % of real time) is detected and the queueing rate
//     falls to ~25 % after 1 s; the normal timelines never enter the slow mode;
//   - point placement: only the worker whose core mask has Cafe core 0.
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
    double busy_ms;     // main computes (main's worker passes scheduler points)
    double blocked_ms;  // main's worker blocked in a host call before the swap (the Cafe 0+2 worker still runs)
};

enum class Mode { adapt, main_point, worker_point };

struct Result {
    uint64_t underruns{}, concealed{}, silent{}, dropped{};
    uint32_t max_burst{}, max_owed{}, max_queued_ms{};
    uint64_t played{};        // samples compared after warm-up
    bool exact{true};         // every played sample is the next one made
    uint64_t made_frames{}, requested_frames{};
    uint64_t slow_entries{}, backlog_skips{};
};

constexpr int16_t code(uint64_t g) { return static_cast<int16_t>(static_cast<int64_t>(g % 32749) - 16374); }
constexpr uint64_t decode(int16_t v) { return static_cast<uint64_t>(static_cast<int64_t>(v) + 16374); }

struct Sim {
    double rate = 1.5;            // AX frames made per real-time frame while a worker runs callbacks
    double seconds = 30, warmup_s = 3;
    int lag = 1;                  // adapt: render-thread lag in swaps
    int drop_frame_at = -1;       // negative control: this AX frame index is never pushed
    bool global_block = false;    // blocked_ms stops every worker (a host-wide stall), not only main
};

Result simulate(const std::function<Frame(int, Lcg&)>& timeline, Mode mode, const Sim& p) {
    const Config base = parse("1", nullptr, nullptr);
    const AdaptConfig ad = parse_adapt("1", nullptr, nullptr, nullptr);
    const DirectConfig dc = parse_direct("1", nullptr, nullptr, nullptr, nullptr);
    const GuardConfig gc = parse_guard(nullptr);
    Adaptive actl;
    Direct dctl;
    DirectGuard guard;
    Ring ring(65536);
    ring.set_conceal(true);
    Lcg rng{4242};
    const double total = p.seconds * 48000.0, warm = p.warmup_s * 48000.0;
    const double period = static_cast<double>(dc.period_ns) / 1e6 * 48.0;
    uint64_t gen = 0, frame_index = 0;
    uint32_t owed = 0, made_since_point = 0;
    std::vector<int16_t> made;
    std::deque<std::pair<int, std::vector<int16_t>>> in_flight;
    std::vector<int16_t> buf(1024 * 2);
    double credit = 0, now = 0, next_pop = 0, last_point = -1;
    bool warmed = false, have_last = false;
    uint64_t u0 = 0, c0 = 0, s0 = 0, last_code = 0;
    Result r;
    auto produce_until = [&](double t_end) {
        credit += p.rate * (t_end - now) / kAxFrameSamples;
        uint32_t m = static_cast<uint32_t>(credit);
        if (m > owed) m = owed;
        credit -= m;
        if (credit > 2.0) credit = 2.0;
        for (uint32_t f = 0; f < m; ++f, ++frame_index) {
            const bool drop = static_cast<int64_t>(frame_index) == p.drop_frame_at;
            for (uint32_t i = 0; i < kAxFrameSamples; ++i, ++gen) {
                if (drop) continue;
                const auto v = static_cast<int16_t>(12000.0 * std::sin(2.0 * M_PI * 440.0 * static_cast<double>(gen) / 48000.0));
                made.push_back(v);
                made.push_back(code(gen));
            }
        }
        owed -= m;
        made_since_point += m;
        r.made_frames += m;
    };
    auto pops_until = [&](double t) {
        while (next_pop <= t && next_pop < total) {
            if (!warmed && next_pop >= warm) {
                warmed = true;
                u0 = ring.underruns(); c0 = ring.concealed_frames(); s0 = ring.silent_frames();
            }
            const uint64_t ub = ring.underruns();
            const uint32_t real = ring.pop_fill(buf.data(), 1024);
            if (warmed) {
                // compare the real part (a short pop conceals after it; the underrun counter records that)
                for (uint32_t i = 0; i < real; ++i) {
                    const uint64_t c = decode(buf[i * 2 + 1]);
                    if (have_last && c != (last_code + 1) % 32749) r.exact = false;
                    last_code = c;
                    have_last = true;
                    ++r.played;
                }
                if (ring.underruns() != ub) have_last = false;  // after a gap the stream restarts (exact already false via underruns)
            }
            next_pop += 1024;
        }
    };
    auto queued_now = [&] { return ring.queued() + 2 * 1024; };
    auto note = [&] {
        if (owed > r.max_owed) r.max_owed = owed;
        if (warmed && queued_now() / 48 > r.max_queued_ms) r.max_queued_ms = queued_now() / 48;
    };
    auto direct_point = [&] {
        if (!made.empty()) ring.push(made.data(), static_cast<uint32_t>(made.size() / 2));
        made.clear();
        const uint64_t gap = last_point < 0 ? 0 : static_cast<uint64_t>((now - last_point) / 48.0 * 1e6);
        last_point = now;
        const uint32_t want = dctl.frames(dc, ad, gap, queued_now() + owed * kAxFrameSamples, false);
        const uint32_t n = guard.limit(gc, dc, static_cast<uint64_t>(now / 48.0 * 1e6) + 1, gap, made_since_point, owed, want);
        made_since_point = 0;
        if (n > r.max_burst) r.max_burst = n;
        owed += n;
        r.requested_frames += n;
        note();
    };
    auto swap_point = [&] {
        if (mode != Mode::adapt) { direct_point(); return; }
        in_flight.emplace_back(p.lag, std::move(made));
        made.clear();
        for (auto& f : in_flight) --f.first;
        while (!in_flight.empty() && in_flight.front().first < 0) {
            auto& v = in_flight.front().second;
            if (!v.empty()) ring.push(v.data(), static_cast<uint32_t>(v.size() / 2));
            in_flight.pop_front();
        }
        const uint64_t gap = last_point < 0 ? 0 : static_cast<uint64_t>((now - last_point) / 48.0 * 1e6);
        last_point = now;
        const uint32_t n = actl.frames(base, ad, gap, queued_now() + owed * kAxFrameSamples);
        if (n > r.max_burst) r.max_burst = n;
        owed += n;
        r.requested_frames += n;
        note();
    };
    int frame_no = 0;
    while (now < total) {
        const Frame f = timeline(frame_no++, rng);
        // main computes: points every period on either worker (DIRECT), callbacks run
        const double c_end = now + f.busy_ms * 48.0;
        while (now < c_end) {
            const double t = std::min(c_end, now + period);
            pops_until(t);
            produce_until(t);
            now = t;
            if (now < c_end && mode != Mode::adapt) direct_point();
        }
        // main's worker blocked: the Cafe 0+2 worker keeps its rounds unless the stall is host-wide
        const double b_end = now + f.blocked_ms * 48.0;
        while (now < b_end) {
            const double t = std::min(b_end, now + period);
            pops_until(t);
            if (!p.global_block) produce_until(t);
            now = t;
            if (now < b_end && mode == Mode::worker_point && !p.global_block) direct_point();
        }
        swap_point();
    }
    r.underruns = ring.underruns() - u0;
    r.concealed = ring.concealed_frames() - c0;
    r.silent = ring.silent_frames() - s0;
    r.dropped = ring.dropped();
    if (r.underruns != 0) r.exact = false;
    r.slow_entries = guard.slow_entries();
    r.backlog_skips = guard.backlog_skips();
    return r;
}

void print(const char* name, const Result& r) {
    std::printf("%-40s underruns=%llu concealed_ms=%llu silent_ms=%llu exact=%d played_s=%.1f burst=%u owed_max=%u "
                "queued_max_ms=%u slow=%llu skips=%llu\n",
                name, static_cast<unsigned long long>(r.underruns), static_cast<unsigned long long>(r.concealed / 48),
                static_cast<unsigned long long>(r.silent / 48), r.exact ? 1 : 0, static_cast<double>(r.played) / 48000.0,
                r.max_burst, r.max_owed, r.max_queued_ms, static_cast<unsigned long long>(r.slow_entries),
                static_cast<unsigned long long>(r.backlog_skips));
}

// 1581 MHz in a level (hw56): vblank-stepped frames that jump 50 <-> 66.7 <-> 83.4 ms, a 1.5-3x spike ~1/s;
// the tail of each frame is main's host wait (pace 6-14 ms, plus render waits on the longer frames).
Frame pace1581(int n, Lcg& g) {
    static const double steps[3] = {50.05, 66.73, 83.42};
    static int level = 0;
    if (n == 0) level = 0;
    const double u = g.next();
    if (u < 0.25) level = level == 0 ? 2 : 0;          // the 50 -> 83 jump (and back)
    else if (u < 0.45) level = (level + 1) % 3;
    double t = steps[level];
    if (g.next() < 0.06) t *= 1.5 + 1.5 * g.next();     // spike frames (interval_est 109-155 ms)
    const double wait = 6.0 + 8.0 * g.next() + (t > 90 ? 0.5 * (t - 90) : 0.0);
    return {t - wait, wait};
}
// the same plus a 300 ms host block of main every ~5 s (an inline shader build, a synchronous read on main)
Frame pace1581_hitch(int n, Lcg& g) {
    Frame f = pace1581(n, g);
    if (n % 80 == 79) f.blocked_ms += 300.0;
    return f;
}
// steady 50 ms frames (the guard must stay quiet)
Frame steady50(int, Lcg& g) { const double w = 6.0 + 4.0 * g.next(); return {50.05 - w, w}; }
}  // namespace

int main() {
    // point placement
    {
        require(point_worker(0b001) && point_worker(0b101) && point_worker(0b111), "the worker that serves Cafe core 0");
        require(!point_worker(0b010) && !point_worker(0b100) && !point_worker(0), "not main's worker, not core 2 alone");
    }
    // guard unit
    {
        const DirectConfig d = parse_direct("1", nullptr, nullptr, nullptr, nullptr);
        const GuardConfig g = parse_guard(nullptr);
        require(g.slow_on && !parse_guard("0").slow_on && parse_guard("1").slow_on, "NWIIU_AUDIO_DIRECT_SLOW word");
        DirectGuard q;
        uint64_t t = 1'000'000'000;
        require(q.limit(g, d, t, 0, 0, 0, 6) == 6, "nothing owed: Direct's answer");
        require(q.limit(g, d, t += 6'000'000, 6'000'000, 0, 6, 6) == 0, "owed >= cap: nothing");
        require(q.limit(g, d, t += 6'000'000, 6'000'000, 6, 5, 6) == 6, "owed below cap: Direct's answer");
        require(q.backlog_skips() == 1 && !q.slow(), "one skip, not slow");
        // a slow guest: makes 1 frame per 6 ms point (50 % of real time) while owing >= cap
        DirectGuard s;
        uint64_t asked = 0, t2 = 1'000'000'000;
        for (int i = 0; i < 34 * 4; ++i) s.limit(g, d, t2 += 6'000'000, 6'000'000, 1, 6, 6);
        require(!s.slow(), "four behind windows: not yet slow");
        for (int i = 0; i < 40; ++i) s.limit(g, d, t2 += 6'000'000, 6'000'000, 1, 6, 6);
        require(s.slow() && s.slow_entries() == 1, "slow guest detected after five 200 ms windows (1 s)");
        for (int i = 0; i < 200; ++i) asked += s.limit(g, d, t2 += 6'000'000, 6'000'000, 1, 0, 6);  // 1.2 s
        // 25 % of real time = 0.5 frames per 6 ms point
        require(asked >= 95 && asked <= 105, "slow mode queues 25 % of real time");
        for (int i = 0; i < 100; ++i) s.limit(g, d, t2 += 6'000'000, 6'000'000, 2, 0, 6);  // keeps up, 0.6 s
        require(!s.slow(), "after 1.5 s a window that keeps up ends the slow mode");
        require(s.limit(g, d, t2 += 6'000'000, 6'000'000, 2, 0, 6) == 6, "normal rate again");
        // a long window (host block) gives no verdict
        DirectGuard b;
        b.limit(g, d, 1'000'000'000, 0, 0, 6, 6);
        b.limit(g, d, 3'000'000'000ull, 2'000'000'000ull, 0, 6, 6);
        require(!b.slow(), "a 2 s window (host block) is no slow verdict");
        // word off: no slow mode, the owed rule stays
        DirectGuard o;
        const GuardConfig off = parse_guard("0");
        uint64_t t3 = 1'000'000'000;
        for (int i = 0; i < 400; ++i) o.limit(off, d, t3 += 6'000'000, 6'000'000, 1, 6, 6);
        require(!o.slow() && o.limit(off, d, t3 += 6'000'000, 6'000'000, 0, 6, 6) == 0, "SLOW=0: owed rule only");
    }

    Sim p;
    // the hw56 1581 swings: old (best30 adapt) vs main-only points vs the Cafe 0+2 worker point
    {
        const Result a = simulate(pace1581, Mode::adapt, p);
        const Result m = simulate(pace1581, Mode::main_point, p);
        const Result w = simulate(pace1581, Mode::worker_point, p);
        print("adapt (best30) 1581 swings", a);
        print("direct, point on main's worker", m);
        print("direct, point on the Cafe 0+2 worker", w);
        require(a.underruns > 0, "baseline: 50 -> 83 ms swings + spikes underrun the per-swap path");
        require(w.underruns == 0 && w.dropped == 0, "worker point: no underrun under the swings");
        require(w.exact && w.played > 25 * 48000, "worker point: sample-exact contiguous playback");
        require(w.max_burst <= 6, "worker point: bursts <= cap");
        require(w.max_owed < 12, "worker point: owed < 2 x cap");
        require(w.max_queued_ms <= 260, "worker point: bounded latency");
        require(w.slow_entries == 0, "worker point: no false slow-guest episode");
        // the sound path at exactly 1.1 x real time while running: still no gap with the worker point
        Sim q = p;
        q.rate = 1.1;
        const Result w11 = simulate(pace1581, Mode::worker_point, q);
        print("direct worker, rate 1.1", w11);
        require(w11.underruns == 0 && w11.exact, "worker point at rate 1.1: contiguous");
    }
    // main's worker blocked 300 ms now and then: a point on main's worker underruns, the Cafe 0+2 worker does not
    {
        const Result m = simulate(pace1581_hitch, Mode::main_point, p);
        const Result w = simulate(pace1581_hitch, Mode::worker_point, p);
        print("direct main point, 300 ms main blocks", m);
        print("direct worker point, 300 ms main blocks", w);
        require(m.underruns > 0, "main point: a 300 ms main block outlasts the queue");
        require(w.underruns == 0 && w.exact, "worker point: main's blocks do not stop production");
    }
    // steady frames: all three contiguous (no regression where the per-swap path already works)
    {
        const Result a = simulate(steady50, Mode::adapt, p);
        const Result w = simulate(steady50, Mode::worker_point, p);
        print("adapt steady 50 ms", a);
        print("direct worker steady 50 ms", w);
        require(w.underruns == 0 && w.exact && w.slow_entries == 0, "steady: worker point contiguous, guard quiet");
    }
    // negative control: one dropped AX frame must break the sample-exact check
    {
        Sim n = p;
        n.drop_frame_at = 3000;  // ~9 s in
        const Result w = simulate(pace1581, Mode::worker_point, n);
        print("NEG direct worker, one AX frame dropped", w);
        require(w.underruns == 0 && !w.exact, "negative control: a dropped frame is caught by the exact check");
    }
    // slow guest (0.4 x real time): the guard caps the backlog and drops to the slow rate
    {
        Sim s = p;
        s.rate = 0.4;
        const Result w = simulate(pace1581, Mode::worker_point, s);
        print("direct worker, slow guest 0.4x", w);
        require(w.max_owed < 12, "slow guest: owed bounded (no AX backlog, the rig freeze)");
        require(w.slow_entries >= 1, "slow guest: slow mode entered");
        require(w.requested_frames <= w.made_frames + 12, "slow guest: never more queued than made + 2 x cap");
    }
    // host-wide stall (nothing runs, e.g. a big synchronous read): both direct placements equal, bounded
    {
        Sim h = p;
        h.global_block = true;
        const Result w = simulate(steady50, Mode::worker_point, h);
        print("direct worker, host-wide waits", w);
        require(w.underruns == 0, "host-wide 6-10 ms waits stay inside the queue");
    }
    std::printf("nx_audio_directworker_test OK\n");
    return 0;
}

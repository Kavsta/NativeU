// nxaudio5: transition fade / stall loop on the audout pump (nx/audio_transition.h) end to end with the direct AX
// producer (runtime/audio_pace.h Direct, NWIIU_AUDIO_DIRECT=1) on synthetic guest timelines (48 kHz sample clock):
//   - a guest frame = compute (a service point every period: the owed AX frames are made at `rate` x real time and
//     pushed) + host-blocked time (no point at all) + a swap;
//   - a transition = S seconds of mostly host-blocked frames (the guest makes ~15-25 % of real time, in bursts),
//     with or without the LOAD-BLOCK hint, then a jittery resume (100-400 ms frames for 2 s), then 7-10 fps play;
//   - the pump pops 1024 frames every 1024 samples (audout).
// Checks (USER HW 12-23: transitions choppy, stuttering, repeated fragments):
//   - no click: no sample step above 1.5 x the signal's own largest step + 200 (sine, DC, music-like);
//   - monotone envelopes (DC signal: every buffer's output is monotone, every value within [0, DC]);
//   - fade: silence during the stall (no partial bursts, no concealment loops: no fade-in before the stall ends);
//   - loop: never silent during the stall (RMS of every 100 ms window >= 1/4 of the signal's);
//   - bounded latency after the resume (queue <= keep + 2 buffers right after the fade-in) and a prompt resume;
//   - steady play (7-10 fps, map 100<->400 ms swings, HW-like 100-330 ms frames with render waits): no fade at all;
//   - the old pump (ring fill + 50 ms concealment) on the same timelines: clicks / gap episodes (before/after table).
// Also prints the steady-play underruns of the direct producer at FLOOR 160 vs 250 and PERIOD 6 vs 20 (HW frame
// swings of hw29: 100-330 ms frames, render waits 24-66 ms).
#undef NDEBUG
#include "nx/audio_ring.h"
#include "nx/audio_transition.h"
#include "runtime/audio_pace.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

namespace {
using namespace nwii::runtime::audiopace;
using namespace nwii::nx::audio;

struct Lcg {
    uint32_t s;
    double next() { s = s * 1664525u + 1013904223u; return static_cast<double>(s >> 8) / 16777216.0; }
};
struct Frame { double compute_ms, blocked_ms; };

enum class Sig { sine, dc, music };
struct Source {
    Sig sig;
    uint64_t n{0};
    double ph[3]{}, f0{220.0};
    int16_t next() {
        const uint64_t i = n++;
        if (sig == Sig::dc) return 10000;
        if (sig == Sig::sine) return static_cast<int16_t>(12000.0 * std::sin(2.0 * M_PI * 440.0 * static_cast<double>(i) / 48000.0));
        // music-like: a phase-continuous melody (new note every 250 ms) with 3 harmonics and a slow tremolo
        static const double notes[8] = {220.0, 246.9, 261.6, 293.7, 329.6, 293.7, 261.6, 196.0};
        const double f = notes[(i / 12000) % 8];
        double v = 0;
        for (int h = 0; h < 3; ++h) {
            ph[h] += 2.0 * M_PI * f * (h + 1) / 48000.0;
            if (ph[h] > 2.0 * M_PI) ph[h] -= 2.0 * M_PI;
            v += std::sin(ph[h]) / (h + 1);
        }
        const double trem = 0.8 + 0.2 * std::sin(2.0 * M_PI * 3.0 * static_cast<double>(i) / 48000.0);
        return static_cast<int16_t>(6500.0 * v * trem);
    }
};
int natural_step(Sig s) {
    Source a{s};
    int prev = a.next(), m = 0;
    for (int i = 0; i < 48000 * 3; ++i) { const int v = a.next(); m = std::max(m, std::abs(v - prev)); prev = v; }
    return m;
}
double natural_rms(Sig s) {
    Source a{s};
    double e = 0;
    for (int i = 0; i < 48000 * 2; ++i) { const double v = a.next(); e += v * v; }
    return std::sqrt(e / (48000.0 * 2));
}

struct Opts {
    Sig sig{Sig::sine};
    TransitionMode mode{TransitionMode::fade};  // off = the old pump (ring fill + concealment)
    double rate{1.5};
    double seconds{20};
    double stall_at_s{6}, stall_s{0};           // transition window (0 = none)
    bool hint{true};                            // LOAD-BLOCK episode open during the transition
    double steady_fps_lo_ms{100}, steady_fps_hi_ms{143}, steady_wait_ms{40};
    bool map_swing{false}, hw29{false};
    uint32_t floor_ms{160}, period_ms{6}, gap_cap_ms{250};
    double ax_cost_ms{0};  // > 0: an AX frame costs this much guest compute (audio first, the game gets the rest)
    bool slow_all{false};  // the whole run is one compute-bound stretch (no host blocks): a guest too slow for audio
    std::map<std::string, std::string> words;   // extra transition words
};
struct Result {
    int max_step{};
    uint64_t clicks{};             // steps above the threshold
    uint64_t underruns{};          // pump buffers with missing real data (old pump) / starving entries
    uint64_t gap_episodes{};       // old pump: runs of underrun buffers; new: fades out
    uint64_t fades_out{}, fades_in{}, aborts{}, loops{};
    uint64_t fade_in_during_stall{};
    uint64_t nonzero_quiet{};      // fade: non-zero samples while quiet
    double resume_delay_ms{-1};    // transition end -> fade-in start
    uint32_t queue_after_resume_ms{0};
    double min_rms_window_stall{1e9};  // loop: lowest 100 ms RMS inside the stall
    bool monotone{true}, in_range{true};
    uint64_t steady_fades{};       // fades out outside the transition window (+1 s after)
    uint64_t stall_ax{};           // AX frames requested from the guest during the transition (its audio work)
    double game_ms{};              // ax_cost mode: guest compute left for the game (after 3 s)
};

Result run(const Opts& o) {
    const AdaptConfig ad = parse_adapt("1", nullptr, nullptr, nullptr);
    char fl[16], pe[16];
    std::snprintf(fl, sizeof fl, "%u", o.floor_ms);
    std::snprintf(pe, sizeof pe, "%u", o.period_ms);
    DirectConfig dc = parse_direct("1", pe, nullptr, fl, nullptr);
    char gc[16];
    std::snprintf(gc, sizeof gc, "%u", o.gap_cap_ms);
    parse_direct_gap_cap(dc, gc);
    Direct ctl;
    Ring ring(65536);
    ring.set_conceal(true);  // the pump keeps the concealment on (the transition fades over it)
    std::map<std::string, std::string> w = o.words;
    if (o.mode == TransitionMode::fade) w["NWIIU_AUDIO_TRANSITION_FADE"] = "1";
    if (o.mode == TransitionMode::loop) w["NWIIU_AUDIO_STALL_LOOP"] = "1";
    const TransitionConfig tc = parse_transition([&](const char* k) -> const char* {
        auto it = w.find(k);
        return it == w.end() ? nullptr : it->second.c_str();
    });
    Transition tr(tc);
    Source src{o.sig};
    Lcg rng{4242};
    const int thr = natural_step(o.sig) * 3 / 2 + 200;
    const double total = o.seconds * 48000.0;
    const double t_s0 = o.stall_at_s * 48000.0, t_s1 = (o.stall_at_s + o.stall_s) * 48000.0;
    const double t_jit1 = t_s1 + 2.0 * 48000.0;
    const double period = static_cast<double>(dc.period_ns) / 1e6 * 48.0;
    std::vector<int16_t> made, buf(1024 * 2);
    double credit = 0, now = 0, next_pop = 0, last_point = -1;
    uint32_t owed = 0;
    int prev = 0;
    bool have_prev = false, in_under = false;
    Transition::State prev_state = Transition::State::quiet;
    double win_e = 0;
    uint32_t win_n = 0;
    bool resumed = false;
    Result r;
    auto in_stall = [&](double t) { return o.stall_s > 0 && t >= t_s0 && t < t_s1; };
    auto make_until = [&](double t_end) {
        if (o.ax_cost_ms > 0) {  // shared compute: the owed AX frames first, the game gets what is left
            const double dt_ms = (t_end - now) / 48.0;
            credit += dt_ms / o.ax_cost_ms;
            uint32_t m = static_cast<uint32_t>(credit);
            if (m > owed) m = owed;
            credit -= m;
            if (credit > 1.0) credit = 1.0;
            for (uint32_t f = 0; f < m * kAxFrameSamples; ++f) { const int16_t v = src.next(); made.push_back(v); made.push_back(v); }
            owed -= m;
            const double left = dt_ms - m * o.ax_cost_ms;
            if (now > 3 * 48000.0 && left > 0) r.game_ms += left;
            return;
        }
        credit += o.rate * (t_end - now) / kAxFrameSamples;
        uint32_t m = static_cast<uint32_t>(credit);
        if (m > owed) m = owed;
        credit -= m;
        if (credit > 2.0) credit = 2.0;
        for (uint32_t f = 0; f < m * kAxFrameSamples; ++f) { const int16_t v = src.next(); made.push_back(v); made.push_back(v); }
        owed -= m;
    };
    auto pops_until = [&](double t) {
        while (next_pop <= t && next_pop < total) {
            const bool hint = o.hint && in_stall(next_pop);
            uint32_t real;
            if (o.mode == TransitionMode::off) {
                real = ring.pop_fill(buf.data(), 1024);
            } else {
                real = tr.pop(ring, buf.data(), 1024, hint);
            }
            const bool under = real < 1024;
            if (o.mode == TransitionMode::off) {
                if (under && next_pop > 48000) { ++r.underruns; if (!in_under) ++r.gap_episodes; }
                in_under = under;
            }
            // per-buffer checks
            bool inc = true, dec = true;
            for (int i = 0; i < 1024; ++i) {
                const int v = buf[i * 2];
                if (have_prev) {
                    const int d = std::abs(v - prev);
                    if (d > r.max_step) r.max_step = d;
                    if (d > thr && next_pop > 48000) ++r.clicks;
                    if (i > 0) { if (v > prev) dec = false; if (v < prev) inc = false; }
                }
                if (o.sig == Sig::dc && (v < 0 || v > 10000)) r.in_range = false;
                prev = v;
                have_prev = true;
                if (in_stall(next_pop + i)) {
                    win_e += static_cast<double>(v) * v;
                    if (++win_n == 4800) {
                        const double rms = std::sqrt(win_e / 4800.0);
                        if (next_pop > t_s0 + 0.5 * 48000.0 && rms < r.min_rms_window_stall) r.min_rms_window_stall = rms;
                        win_e = 0;
                        win_n = 0;
                    }
                }
            }
            if (o.sig == Sig::dc && !inc && !dec) r.monotone = false;
            if (o.mode != TransitionMode::off) {
                const auto st = tr.state();
                if (st == Transition::State::quiet && o.mode == TransitionMode::fade)
                    for (int i = 0; i < 2048; ++i) r.nonzero_quiet += buf[i] != 0 && prev_state == Transition::State::quiet;
                if (prev_state == Transition::State::quiet && st != Transition::State::quiet) {
                    if (in_stall(next_pop)) ++r.fade_in_during_stall;
                    if (!resumed && o.stall_s > 0 && next_pop >= t_s1) {
                        resumed = true;
                        r.resume_delay_ms = (next_pop - t_s1) / 48.0;
                        r.queue_after_resume_ms = ring.queued() / 48;  // after the trim + this buffer
                    }
                }
                prev_state = st;
            }
            next_pop += 1024;
        }
    };
    auto queued_now = [&] { return ring.queued() + 2 * 1024; };
    auto point = [&] {
        if (!made.empty()) ring.push(made.data(), static_cast<uint32_t>(made.size() / 2));
        made.clear();
        const uint64_t gap = last_point < 0 ? 0 : static_cast<uint64_t>((now - last_point) / 48.0 * 1e6);
        last_point = now;
        const uint32_t want = ctl.frames(dc, ad, gap, queued_now() + owed * kAxFrameSamples, o.hint && in_stall(now));
        if (in_stall(now)) r.stall_ax += want;  // AX frames requested from the guest (its audio work if it can)
        owed += want;
    };
    while (now < total) {
        Frame f;
        if (o.slow_all) {
            f = {200.0, 0.0};
        } else if (in_stall(now)) {
            const double b = 300.0 + 300.0 * rng.next();  // a big read / inline build: nothing runs
            f = {60.0 * rng.next() + 20.0, b};
        } else if (o.stall_s > 0 && now >= t_s1 && now < t_jit1) {
            const double t = 100.0 + 300.0 * rng.next();  // jittery resume
            f = {t * 0.6, t * 0.4};
        } else if (o.hw29) {  // hw29: 100-330 ms frames, render waits 24-66 ms, the odd 150 ms wait
            const double t = 100.0 + 230.0 * rng.next();
            const double b = rng.next() < 0.1 ? 150.0 : 24.0 + 42.0 * rng.next();
            f = {t - b, b};
        } else if (o.map_swing) {
            const double t = rng.next() < 0.5 ? 100.0 : 400.0;
            const double b = (t > 200 ? 150.0 : 30.0) * rng.next();
            f = {t - b, b};
        } else {
            const double t = o.steady_fps_lo_ms + (o.steady_fps_hi_ms - o.steady_fps_lo_ms) * rng.next();
            const double b = o.steady_wait_ms * rng.next();
            f = {t - b, b};
        }
        const double c_end = now + f.compute_ms * 48.0;
        while (true) {
            const double t = std::min(c_end, now + period);
            pops_until(t);
            make_until(t);
            now = t;
            point();
            if (now >= c_end) break;
        }
        const double b_end = now + f.blocked_ms * 48.0;
        pops_until(b_end);
        now = b_end;
        point();
    }
    if (o.mode != TransitionMode::off) {
        r.fades_out = tr.fades_out();
        r.fades_in = tr.fades_in();
        r.aborts = tr.aborts();
        r.loops = tr.loops();
    }
    return r;
}

const char* mname(TransitionMode m) { return m == TransitionMode::off ? "old" : m == TransitionMode::fade ? "fade" : "loop"; }
void print(const char* name, const Opts& o, const Result& r) {
    std::printf("%-28s %-4s step=%5d clicks=%4llu gaps=%3llu under=%4llu fo=%llu fi=%llu ab=%llu loops=%llu fi_in_stall=%llu "
                "resume_ms=%.0f q_after_ms=%u min_rms=%.0f stall_ax=%llu\n",
                name, mname(o.mode), r.max_step, static_cast<unsigned long long>(r.clicks),
                static_cast<unsigned long long>(r.gap_episodes), static_cast<unsigned long long>(r.underruns),
                static_cast<unsigned long long>(r.fades_out), static_cast<unsigned long long>(r.fades_in),
                static_cast<unsigned long long>(r.aborts), static_cast<unsigned long long>(r.loops),
                static_cast<unsigned long long>(r.fade_in_during_stall), r.resume_delay_ms, r.queue_after_resume_ms,
                r.min_rms_window_stall > 1e8 ? 0.0 : r.min_rms_window_stall, static_cast<unsigned long long>(r.stall_ax));
}
}  // namespace

int main() {
    // words
    {
        auto none = [](const char*) -> const char* { return nullptr; };
        const TransitionConfig off = parse_transition(none);
        require(off.mode == TransitionMode::off && off.fade_out == 120 * 48 && off.fade_in == 100 * 48 &&
                    off.resume_hold == 200 * 48 && off.loop_xfade == 250 * 48, "transition defaults");
        std::map<std::string, std::string> w{{"NWIIU_AUDIO_TRANSITION_FADE", "1"}, {"NWIIU_AUDIO_STALL_LOOP", "1"},
                                             {"NWIIU_AUDIO_TRANSITION_FADE_OUT_MS", "99999"},
                                             {"NWIIU_AUDIO_STALL_LOOP_MS", "1"}};
        const TransitionConfig both = parse_transition([&](const char* k) -> const char* {
            auto it = w.find(k);
            return it == w.end() ? nullptr : it->second.c_str();
        });
        require(both.mode == TransitionMode::loop, "stall loop wins over fade");
        require(both.fade_out == 1000 * 48 && both.loop_len == 500 * 48 && both.loop_xfade == 125 * 48,
                "clamps + xfade <= loop/4");
        const DirectConfig d20 = parse_direct("1", "20", nullptr, nullptr, nullptr);
        require(d20.cap_frames == 20, "period 20 without cap: cap 20 (3x real time)");
        const DirectConfig d20c = parse_direct("1", "20", "8", nullptr, nullptr);
        require(d20c.cap_frames == 8, "explicit cap wins");
        DirectConfig g = parse_direct("1", nullptr, nullptr, nullptr, nullptr);
        parse_direct_gap_cap(g, "250");
        Direct c;
        const AdaptConfig a = parse_adapt("1", nullptr, nullptr, nullptr);
        c.frames(g, a, 3'000'000'000ull, 0, false);
        require(c.estimate_samples() == 250 * 48, "gap cap: a 3 s gap counts as 250 ms");
    }
    // unit: a dry ring at start fades in once the producer is steady, never a step
    {
        TransitionConfig tc;
        tc.mode = TransitionMode::fade;
        Transition t(tc);
        Ring r(65536);
        std::vector<int16_t> out(2048), in(2048);
        for (int i = 0; i < 2048; ++i) in[i] = 8000;
        t.pop(r, out.data(), 1024, false);
        require(t.state() == Transition::State::quiet || t.state() == Transition::State::out, "empty ring: not playing");
        int prev = 0, maxd = 0;
        for (int b = 0; b < 60; ++b) {
            r.push(in.data(), 1024);
            r.push(in.data(), 1024);  // 2x real time until the queue is up
            t.pop(r, out.data(), 1024, false);
            for (int i = 0; i < 1024; ++i) { maxd = std::max(maxd, std::abs(out[i * 2] - prev)); prev = out[i * 2]; }
            if (r.queued() > 20000) r.discard(r.queued() - 20000);
        }
        require(t.state() == Transition::State::play && t.fades_in() == 1, "steady producer: one fade-in to play");
        require(maxd < 8000 / 20, "fade-in: no step");
    }

    struct Row { const char* name; double stall_s; bool hint; };
    const Row rows[] = {{"stall 0.5 s (load hint)", 0.5, true}, {"stall 2 s (load hint)", 2, true},
                        {"stall 5 s (load hint)", 5, true},     {"stall 20 s (load hint)", 20, true},
                        {"stall 2 s (no hint)", 2, false},      {"stall 5 s (no hint)", 5, false}};
    std::printf("-- transitions: old pump vs fade vs loop (sine / music / DC)\n");
    for (const Row& row : rows) {
        for (Sig sig : {Sig::sine, Sig::music, Sig::dc}) {
            for (TransitionMode m : {TransitionMode::off, TransitionMode::fade, TransitionMode::loop}) {
                if (sig == Sig::dc && m == TransitionMode::loop) continue;
                Opts o;
                o.sig = sig;
                o.mode = m;
                o.stall_s = row.stall_s;
                o.hint = row.hint;
                o.seconds = o.stall_at_s + row.stall_s + 8.0;
                const Result r = run(o);
                char name[80];
                std::snprintf(name, sizeof name, "%s %s", row.name, sig == Sig::sine ? "sine" : sig == Sig::music ? "music" : "dc");
                print(name, o, r);
                if (m == TransitionMode::off) continue;
                require(r.clicks == 0, "transition: no click");
                require(r.in_range && r.monotone, "transition: monotone envelopes within range");
                require(r.fade_in_during_stall == 0, "transition: no partial bursts during the stall");
                require(r.fades_out >= 1 && r.fades_out <= 3, "transition: one fade out (at most a retry at the jittery resume)");
                require(r.resume_delay_ms >= 0 && r.resume_delay_ms <= 4000, "transition: resumes (jittery resume 2 s + next probe 1.5 s + hold)");
                require(r.queue_after_resume_ms <= 150u, "transition: stale audio trimmed at the resume (queue <= keep)");
                if (m == TransitionMode::fade) require(r.nonzero_quiet == 0, "fade: silence while quiet");
                if (m == TransitionMode::loop && row.stall_s >= 2)
                    require(r.loops >= 1 && r.min_rms_window_stall >= natural_rms(sig) / 4, "loop: never silent in the stall");
            }
        }
    }
    // a guest too slow for real-time audio (AX frames cost 1.5x their play time; title on the throttled rig 12-23):
    // the old pump keeps requesting audio and the game gets ~nothing; quiet with the slow drain leaves it most
    std::printf("-- slow guest (audio needs 150 %% of the guest): compute left for the game\n");
    {
        double game[2] = {0, 0};
        int i = 0;
        for (TransitionMode m : {TransitionMode::off, TransitionMode::fade}) {
            Opts o;
            o.mode = m;
            o.slow_all = true;
            o.ax_cost_ms = 4.5;
            o.seconds = 20;
            o.hint = false;
            const Result r = run(o);
            game[i++] = r.game_ms;
            std::printf("slow guest %-4s game_ms=%.0f of %.0f clicks=%llu fo=%llu fi=%llu\n", mname(m), r.game_ms, 17000.0,
                        static_cast<unsigned long long>(r.clicks), static_cast<unsigned long long>(r.fades_out),
                        static_cast<unsigned long long>(r.fades_in));
            if (m != TransitionMode::off) require(r.clicks == 0, "slow guest: no click");
        }
        require(game[1] >= 0.45 * 17000.0 && game[1] > 2.5 * game[0], "slow guest: quiet leaves >= 45 % of the guest to the game (no pumping)");
    }
    std::printf("-- steady play: no fade at all (fade and loop); old pump underruns for reference\n");
    struct Steady { const char* name; bool map, hw29; double rate; uint32_t floor_ms, period_ms; };
    const Steady st[] = {{"ingame 7-10 fps", false, false, 1.5, 160, 6},  {"map 100<->400 ms", true, false, 2.0, 160, 6},
                         {"hw29 100-330 ms floor160", false, true, 1.5, 160, 6},
                         {"hw29 100-330 ms floor250", false, true, 1.5, 250, 6},
                         {"hw29 floor250 period20", false, true, 1.5, 250, 20},
                         {"hw29 100-330 ms floor300", false, true, 1.5, 300, 6},
                         {"hw29 100-330 ms floor400", false, true, 1.5, 400, 6},
                         {"hw29 floor400 period20", false, true, 1.5, 400, 20},
                         {"hw29 floor160 period20", false, true, 1.5, 160, 20}};
    for (const Steady& s : st) {
        uint64_t old_gaps = 0;
        for (TransitionMode m : {TransitionMode::off, TransitionMode::fade, TransitionMode::loop}) {
            Opts o;
            o.mode = m;
            o.map_swing = s.map;
            o.hw29 = s.hw29;
            o.rate = s.rate;
            o.floor_ms = s.floor_ms;
            o.period_ms = s.period_ms;
            o.seconds = 30;
            o.stall_s = 0;
            const Result r = run(o);
            print(s.name, o, r);
            if (m == TransitionMode::off) { old_gaps = r.gap_episodes; continue; }
            require(r.clicks == 0, "steady: no click");
            // besides the start-up (empty ring at boot), a dip only where the old pump had a real gap: no false alarms
            require(r.fades_out <= 1 + old_gaps, "steady play: no fades without a real underrun (no pumping)");
        }
    }
    // a slow guest (rate 1.1 = just above real time while computing) on hw29 frames: how often each floor runs dry
    std::printf("-- hw29 frames, slow sound path (rate 1.1): floors x periods (old pump underruns = gaps the USER hears)\n");
    for (uint32_t fl : {160u, 250u, 400u}) {
        for (uint32_t pe : {6u, 20u}) {
            Opts o;
            o.mode = TransitionMode::off;
            o.hw29 = true;
            o.rate = 1.1;
            o.floor_ms = fl;
            o.period_ms = pe;
            o.seconds = 40;
            const Result r = run(o);
            char name[64];
            std::snprintf(name, sizeof name, "hw29 r1.1 floor%u period%u", fl, pe);
            print(name, o, r);
        }
    }
    std::printf("nx_audio_transition_test OK\n");
    return 0;
}

// nxcard: steady card pacing, ETA and the card's first-frame behaviour (synthetic counters, no SDL, no GPU).
#include "runtime/compile_progress.h"

#include <cstdio>
#include <string>

using namespace nwii::runtime::progress;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

int main() {
    // period: default 30 Hz, word clamps to 5..60, junk = default
    CHECK(card_period_ms(nullptr) == 33);
    CHECK(card_period_ms("") == 33);
    CHECK(card_period_ms("abc") == 33);
    CHECK(card_period_ms("60") == 16);
    CHECK(card_period_ms("1000") == 16);  // clamped to 60 Hz
    CHECK(card_period_ms("1") == 200);    // clamped to 5 Hz
    CHECK(card_period_ms("20") == 50);

    // delay: fast draw sleeps the rest of the period (steady rate); slow draw keeps duty <= 50 %; capped
    CHECK(card_delay_ms(3, 33) == 30);    // 3 ms draw -> 33 ms cadence
    CHECK(card_delay_ms(0, 33) == 33);
    CHECK(card_delay_ms(16, 33) == 17);
    CHECK(card_delay_ms(17, 33) == 17);   // cost > period - cost: sleep at least `cost`
    CHECK(card_delay_ms(30, 33) == 30);   // draw 30 ms -> sleep 30 ms (duty 50 %), ~16 Hz
    CHECK(card_delay_ms(60, 33) == 60);   // slow canvas: sleeps as long as it drew, never starves the workers
    CHECK(card_delay_ms(500, 33) == kCardMaxDelayMs);
    for (uint64_t c = 0; c < 400; ++c) {  // invariants over the whole range
        const uint64_t d = card_delay_ms(c, 33);
        CHECK(d >= 1 && d <= kCardMaxDelayMs);
        if (c <= kCardMaxDelayMs) CHECK(d >= c);  // duty <= 50 % while the cap does not bite
        if (c <= 16) CHECK(c + d == 33);          // fast draws: exact cadence
    }

    // ETA: linear, only after kEtaMinMs and some progress, never for done == total
    CHECK(eta_ms(0, 100, 5000) == 0);
    CHECK(eta_ms(10, 0, 5000) == 0);
    CHECK(eta_ms(100, 100, 5000) == 0);
    CHECK(eta_ms(10, 100, kEtaMinMs - 1) == 0);
    CHECK(eta_ms(10, 100, 2000) == 18000);  // 200 ms per item, 90 left
    CHECK(eta_ms(50, 100, 10000) == 10000);
    CHECK(format_eta(0).empty());
    CHECK(format_eta(1) == "0:01");
    CHECK(format_eta(42000) == "0:42");
    CHECK(format_eta(42001) == "0:43");
    CHECK(format_eta(725000) == "12:05");
    CHECK(format_eta(3729000) == "1:02:09");

    // the card from frame one: before the job has counted anything the overlay is not Hidden-by-error and the
    // view carries total 0 (the renderer forces Card mode with "preparing...")
    {
        Overlay o;
        Snapshot s;  // replay_total = 0
        View v = o.step(s, 1000);
        CHECK(v.total == 0 && v.eta_ms == 0);
        // job starts: counters appear, bar fraction 0, no ETA yet (no measurement)
        s.replay_total = 3676;
        v = o.step(s, 1100);
        CHECK(v.mode == Mode::Card && v.fraction == 0.0f && v.eta_ms == 0);
        // 10 % after 6.4 s of card time: eta = 6.4 s * 9 = 57.6 s
        s.replay_done = 368;
        v = o.step(s, 1100 + 6400);
        CHECK(v.mode == Mode::Card);
        CHECK(v.eta_ms > 50000 && v.eta_ms < 60000);
        // finishing: no ETA, the card lingers kCardHoldMs
        s.replay_done = s.replay_total;
        v = o.step(s, 1100 + 6400 + 100);
        CHECK(v.mode == Mode::Card && v.eta_ms == 0);
        v = o.step(s, 1100 + 6400 + 100 + kCardHoldMs + 1);
        CHECK(v.mode == Mode::Hidden);
    }
    // a phase change (scan -> build) restarts the ETA clock
    {
        Overlay o;
        Snapshot s;
        s.phase = kPhaseScan;
        s.scan_total = 100;
        s.scan_done = 50;
        View v = o.step(s, 100);
        v = o.step(s, 4100);
        CHECK(v.phase == kPhaseScan && v.eta_ms > 0);
        s.phase = kPhaseBuild;
        s.replay_total = 200;
        s.replay_done = 20;
        v = o.step(s, 4200);  // first frame of the build phase: clock just started
        CHECK(v.eta_ms == 0);
    }
    if (g_fail) { std::fprintf(stderr, "%d failures\n", g_fail); return 1; }
    std::puts("card_pacing_test ok");
    return 0;
}

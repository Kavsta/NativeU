#include "runtime/load_block.h"
#include "runtime/inline_why.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

using namespace nwii::runtime::loadblock;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static Config on() { Config c; c.enabled = true; return c; }
static Evidence ev(uint64_t t, uint64_t opens = 0, bool card = false) {
    Evidence e;
    e.now_ms = t;
    e.opens = opens;
    e.card = card;
    return e;
}

// Synthetic stream modelled on the recorded Yoshi logs: steady 60 fps play, a level load of
// ~40 distinct opens over 3 s at 30 fps, then play again.
static uint64_t play(Window& w, uint64_t t, uint64_t until, uint64_t frame_ms = 16, bool* ever = nullptr) {
    for (; t < until; t += frame_ms) {
        w.step(ev(t));
        if (ever != nullptr && w.active()) *ever = true;
    }
    return t;
}

int main() {
    {  // off: never active
        Window w;
        w.step(ev(0, 50, true));
        w.step(ev(500, 50, true));
        CHECK(!w.active());
    }
    {  // gameplay slow frames (the 19:53 USER collapse: 100 ms swaps for minutes) never open it
        Window w(on());
        bool ever = false;
        play(w, 0, 120000, 105, &ever);
        CHECK(!ever);
        CHECK(w.episodes() == 0);
        // and single huge stalls neither
        w.step(ev(125000));
        w.step(ev(127000));
        CHECK(!w.active());
    }
    {  // isolated opens in play (music stream change, one repeated archive) do not open it
        Window w(on());
        bool ever = false;
        uint64_t t = 0;
        for (int i = 0; i < 20; ++i) {
            t = play(w, t, t + 2000, 16, &ever);
            w.step(ev(t, 1));
            if (w.active()) ever = true;
            t += 16;
        }
        CHECK(!ever);
        // three opens spaced > burst_ms apart: still no
        w.step(ev(t, 2));
        t = play(w, t + 16, t + 1200, 16, &ever);
        w.step(ev(t, 2));
        CHECK(!w.active());
    }
    {  // level load: burst opens it, quiet + tail closes it after the first frames of the level
        Window w(on());
        uint64_t t = play(w, 0, 5000);
        CHECK(!w.active());
        for (int i = 0; i < 4; ++i) {  // 4 distinct opens within 100 ms
            w.step(ev(t, 1));
            t += 33;
        }
        CHECK(w.active());
        CHECK(w.episodes() == 1);
        CHECK(w.open_reason() == Reason::fs_burst);
        for (int i = 0; i < 90; ++i) {  // 3 s of load at 30 fps, an open every ~4 swaps
            w.step(ev(t, i % 4 == 0 ? 1 : 0));
            CHECK(w.active());
            t += 33;
        }
        // quiet: stays open quiet_ms, then tail_frames presented swaps
        uint64_t steps_open = 0;
        for (int i = 0; i < 200; ++i) {
            w.step(ev(t));
            if (w.active()) ++steps_open;
            t += 16;
        }
        CHECK(!w.active());
        CHECK(w.close_reason() == Reason::quiet);
        CHECK(steps_open >= 70 && steps_open <= 78);  // ~(750 - 33) / 16 quiet + 30 tail
        CHECK(w.episodes() == 1);
    }
    {  // a load whose opens all land in one long swap (game stalled loading) opens it
        Window w(on());
        w.step(ev(0));
        w.step(ev(2500, 12));
        CHECK(w.active());
    }
    {  // card showing opens and holds it; card off -> quiet + tail
        Window w(on());
        for (uint64_t t = 0; t < 3000; t += 16) w.step(ev(t, 0, true));
        CHECK(w.active());
        CHECK(w.open_reason() == Reason::card);
        play(w, 3000, 3700);
        CHECK(w.active());
        play(w, 3700, 6000);
        CHECK(!w.active());
        Config c = on();
        c.card = false;
        Window w2(c);
        for (uint64_t t = 0; t < 3000; t += 16) w2.step(ev(t, 0, true));
        CHECK(!w2.active());
    }
    {  // max_ms bounds one episode; re-arms only after the signals go quiet
        Config c = on();
        c.max_ms = 1000;
        Window w(c);
        uint64_t t = 0;
        for (; t < 2000; t += 16) w.step(ev(t, 1));  // endless opens
        CHECK(!w.active());
        CHECK(w.expired() == 1);
        CHECK(w.close_reason() == Reason::cap);
        for (; t < 2500; t += 16) w.step(ev(t, 1));
        CHECK(!w.active());  // still opening: stays spent
        t = play(w, t, t + 1000);
        CHECK(!w.active());
        for (int i = 0; i < 4; ++i) { w.step(ev(t, 1)); t += 16; }
        CHECK(w.active());
        CHECK(w.episodes() == 2);
    }
    {  // legacy gap trigger only behind its own word
        Config c = on();
        c.gap = true;
        Window w(c);
        w.step(ev(0));
        w.step(ev(400));
        CHECK(w.active());
        CHECK(w.open_reason() == Reason::gap);
    }
    {  // feed: repeats of recent paths and writes/failures do not count
        OpenFeed f;
        f.note_open("a");
        f.note_open("a");
        f.note_open("b");
        f.note_open("a");
        CHECK(f.distinct() == 2);
        for (int i = 0; i < 10; ++i) f.note_open(std::to_string(i));
        f.note_open("a");  // fell out of the recent ring: counts again
        CHECK(f.distinct() == 13);
        const uint64_t base = open_feed().distinct();
        note_fs_open("x.sav", "w", 0);
        note_fs_open("y.gfa", "r", -6);
        note_fs_open("z.gfa", "r", 0);
        CHECK(open_feed().distinct() == base + 1);
    }
    {  // env parsing
        std::map<std::string, std::string> env{{"NWIIU_LOAD_BLOCK", "1"},
                                               {"NWIIU_LOAD_BLOCK_BURST_OPENS", "6"},
                                               {"NWIIU_LOAD_BLOCK_QUIET_MS", "-5"},
                                               {"NWIIU_LOAD_BLOCK_TAIL_FRAMES", "12"},
                                               {"NWIIU_LOAD_BLOCK_MAX_MS", "junk"},
                                               {"NWIIU_LOAD_BLOCK_CARD", "0"}};
        auto get = [&](const char* k) -> const char* {
            auto it = env.find(k);
            return it == env.end() ? nullptr : it->second.c_str();
        };
        Config c = config_from_env(get);
        CHECK(c.enabled);
        CHECK(c.burst_opens == 6);
        CHECK(c.quiet_ms == 750);
        CHECK(c.tail_frames == 12);
        CHECK(c.max_ms == 20000);
        CHECK(!c.card);
        CHECK(!c.gap);
        env["NWIIU_LOAD_BLOCK_GAP"] = "1";
        env["NWIIU_LOAD_BLOCK_BURST_OPENS"] = "0";
        c = config_from_env(get);
        CHECK(c.gap);
        CHECK(c.burst_opens == 1);
        env["NWIIU_LOAD_BLOCK"] = "0";
        CHECK(!config_from_env(get).enabled);
    }
    {  // inltrans: load-window translate decision + in-line census (synthetic Yoshi-like load)
        namespace iw = nwii::runtime::inlinewhy;
        CHECK(iw::load_window_inline(true, false));
        CHECK(!iw::load_window_inline(true, true));
        CHECK(!iw::load_window_inline(false, false));
        CHECK(!iw::load_window_inline(false, true));
        CHECK(iw::flag_on("1") && iw::flag_on("2") && !iw::flag_on("0") && !iw::flag_on("") &&
              !iw::flag_on(nullptr));
        CHECK(std::strcmp(iw::name(iw::Reason::load_block), "load_block") == 0);
        CHECK(std::strcmp(iw::name(iw::Reason::count_), "?") == 0);
        // A level load (12 opens over 600 ms) then new-scene frames, one new shader per swap
        // for 99 swaps: word off = every in-window miss is in-line, word on = none is.
        for (const bool word : {false, true}) {
            Window w(on());
            iw::Counts counts;
            uint64_t t = 0, inline_n = 0, queued = 0, window_misses = 0;
            for (int i = 0; i < 12; ++i, t += 50) w.step(ev(t, 1));
            for (int swap = 0; swap < 99; ++swap, t += 33) {
                w.step(ev(t));
                if (w.active()) ++window_misses;
                if (iw::load_window_inline(w.active(), word)) {
                    ++inline_n;
                    counts.note(iw::Reason::load_block, 1);
                } else {
                    ++queued;
                }
            }
            CHECK(window_misses > 0 && window_misses < 99);  // the window closes (quiet + tail)
            CHECK(inline_n + queued == 99);
            CHECK(inline_n == (word ? 0 : window_misses));
            CHECK(counts.live(iw::Reason::load_block) == inline_n);
            CHECK(counts.live_total() == inline_n);
        }
        iw::Counts c;
        c.note(iw::Reason::load_block, 1);
        c.note(iw::Reason::load_block, 0);  // a memo/disk hit on the in-line path: call, no live
        c.note(iw::Reason::skip_cap, 1);
        c.note(iw::Reason::count_, 5);      // ignored
        CHECK(c.calls(iw::Reason::load_block) == 2 && c.live(iw::Reason::load_block) == 1);
        CHECK(c.live_total() == 2);
        CHECK(c.line(42) ==
              "SHADER-INLINE-WHY calls=0,0,2,1,0 live=0,0,1,1,0 "
              "reasons=async_off,memo_cap,load_block,skip_cap,ready_lost swap=42");
    }
    if (fails == 0) std::puts("load_block_test ok");
    return fails == 0 ? 0 : 1;
}

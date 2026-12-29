// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Host unit test of yexp/yexp_keys.h (synthetic data only): the chords (exit, frame mode toggle), the mode the game is
// given, the 30 mode data words both ways, the GPU step word.
//   c++ -std=c++20 runtime/tools/yexp_keys_test.cpp -o t && ./t
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "../src/yexp/yexp_keys.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

using namespace yexp::keys;
constexpr uint64_t kMs = 1000000ull;
// the console's bits (libnx HidNpadButton_*), written out so the test needs no libnx
constexpr uint64_t kL = 1u << 6, kR = 1u << 7, kZL = 1u << 8, kZR = 1u << 9, kPlus = 1u << 10, kMinus = 1u << 11, kA = 1u;

// polls every `every` ms from `t0` for `ms`, with `held`; returns the first non-None event's time (or 0)
static uint64_t hold(Chord& c, uint64_t held, uint64_t t0, uint64_t ms, uint64_t every, Chord::Event want) {
    for (uint64_t t = t0; t <= t0 + ms; t += every)
        if (c.step(held, t * kMs) == want) return t;
    return 0;
}

int main() {
    {  // the exit chord: Plus + Minus 2 s, slack 0.4 s
        Chord c{"Plus + Minus", kPlus | kMinus, 2000 * kMs, 400 * kMs};
        CHECK(c.step(kPlus, 0) == Chord::kNone);                 // one button is nothing
        CHECK(c.step(kPlus | kMinus | kA, 10 * kMs) == Chord::kDown);  // other buttons do not matter
        CHECK(c.held() && c.left_ns() == 2000 * kMs);
        CHECK(hold(c, kPlus | kMinus, 15, 2000, 5, Chord::kFired) == 2010);  // fires at exactly 2 s after the first poll
        CHECK(!c.held() && c.left_ns() == 0);
        CHECK(c.step(kPlus | kMinus, 2500 * kMs) == Chord::kNone);  // once per hold
        CHECK(c.step(0, 3000 * kMs) == Chord::kNone);                // let go after firing: quiet, re-armed
        CHECK(c.step(kPlus | kMinus, 3100 * kMs) == Chord::kDown);
    }
    {  // run 3's pattern: held 2.6 s with the old 3 s rule never fired; now it does
        Chord c{"Plus + Minus", kPlus | kMinus, 2000 * kMs, 400 * kMs};
        CHECK(hold(c, kPlus | kMinus, 0, 2555, 5, Chord::kFired) != 0);
    }
    {   // the chord counts wall time, not polls or frames: the same 2 s at a 30 fps poll (33 ms) and across the host's
        // long poll gaps (the rig logged up to 506 ms with no poll; a gap with the buttons still down keeps the count)
        Chord c{"Plus + Minus", kPlus | kMinus, 2000 * kMs, 400 * kMs};
        CHECK(hold(c, kPlus | kMinus, 0, 2100, 33, Chord::kFired) == 2013);
        Chord g{"Plus + Minus", kPlus | kMinus, 2000 * kMs, 400 * kMs};
        CHECK(g.step(kPlus | kMinus, 0) == Chord::kDown);
        CHECK(g.step(kPlus | kMinus, 506 * kMs) == Chord::kNone);
        CHECK(g.step(kPlus | kMinus, 1250 * kMs) == Chord::kNone);
        CHECK(g.step(kPlus | kMinus, 2001 * kMs) == Chord::kFired);
        Chord old{"Plus + Minus", kPlus | kMinus, 3000 * kMs, 250 * kMs};
        CHECK(hold(old, kPlus | kMinus, 0, 2555, 5, Chord::kFired) == 0);
    }
    {  // a slip shorter than the slack keeps the count; a longer one starts it again (and says let go)
        Chord c{"x", kPlus | kMinus, 2000 * kMs, 400 * kMs};
        CHECK(c.step(kPlus | kMinus, 0) == Chord::kDown);
        CHECK(c.step(kPlus | kMinus, 1000 * kMs) == Chord::kNone);
        CHECK(c.step(kPlus, 1300 * kMs) == Chord::kNone);           // 300 ms gap: within the slack
        CHECK(c.step(kPlus, 1400 * kMs) == Chord::kNone);           // exactly the slack: still held
        CHECK(c.step(kPlus | kMinus, 1350 * kMs) == Chord::kNone);
        CHECK(c.step(kPlus | kMinus, 2000 * kMs) == Chord::kFired);  // counted from 0
        Chord d{"x", kPlus | kMinus, 2000 * kMs, 400 * kMs};
        CHECK(d.step(kPlus | kMinus, 0) == Chord::kDown);
        CHECK(d.step(kPlus | kMinus, 1000 * kMs) == Chord::kNone);
        CHECK(d.step(0, 1300 * kMs) == Chord::kNone);
        CHECK(d.step(0, 1401 * kMs) == Chord::kLetGo && d.held_ns() == 0);
        CHECK(d.step(kPlus | kMinus, 1500 * kMs) == Chord::kDown);
        CHECK(d.step(kPlus | kMinus, 3000 * kMs) == Chord::kNone);   // 1.5 s since the new start
        CHECK(d.step(kPlus | kMinus, 3500 * kMs) == Chord::kFired);
    }
    {  // the toggle does not set off the exit chords and they do not set it off
        Chord toggle{"ZL + ZR + Minus", kZL | kZR | kMinus, 1000 * kMs, 400 * kMs};
        Chord exit1{"L + R + Plus + Minus", kL | kR | kPlus | kMinus, 1000 * kMs, 400 * kMs};
        Chord exit2{"Plus + Minus", kPlus | kMinus, 2000 * kMs, 400 * kMs};
        int toggles = 0, exits = 0;
        for (uint64_t t = 0; t <= 5000; t += 5) {
            toggles += toggle.step(kZL | kZR | kMinus, t * kMs) == Chord::kFired;
            exits += exit1.step(kZL | kZR | kMinus, t * kMs) == Chord::kFired;
            exits += exit2.step(kZL | kZR | kMinus, t * kMs) == Chord::kFired;
        }
        CHECK(toggles == 1 && exits == 0);  // held 5 s: one toggle only
        Chord toggle2{"ZL + ZR + Minus", kZL | kZR | kMinus, 1000 * kMs, 400 * kMs};
        for (uint64_t t = 0; t <= 3000; t += 5) toggles += toggle2.step(kL | kR | kPlus | kMinus, t * kMs) == Chord::kFired;
        CHECK(toggles == 1);
        // two separate holds: two toggles
        Chord t3{"ZL + ZR + Minus", kZL | kZR | kMinus, 1000 * kMs, 400 * kMs};
        int n = 0;
        for (uint64_t t = 0; t <= 1200; t += 5) n += t3.step(kZL | kZR | kMinus, t * kMs) == Chord::kFired;
        for (uint64_t t = 1205; t <= 2000; t += 5) n += t3.step(0, t * kMs) == Chord::kFired;
        for (uint64_t t = 2005; t <= 3200; t += 5) n += t3.step(kZL | kZR | kMinus, t * kMs) == Chord::kFired;
        CHECK(n == 2);
    }
    {   // handheld play (HW run T): libnx's npad bits (ZL 1<<8, ZR 1<<9, Minus 1<<11, as debug_server.cpp's static_assert),
        // the three pressed one after another, the left stick moving (its direction bits 16..19 come and go) and other
        // buttons pressed meanwhile: the toggle fires 1 s after the last of the three, once
        constexpr uint64_t kStickLLeft = 1u << 16, kStickLUp = 1u << 17, kDLeft = 1u << 12;
        Chord t{"ZL + ZR + Minus", kZL | kZR | kMinus, 1000 * kMs, 400 * kMs};
        int fired = 0;
        uint64_t at = 0;
        for (uint64_t ms = 0; ms <= 3000; ms += 4) {
            uint64_t h = 0;
            if (ms >= 100) h |= kMinus;
            if (ms >= 180) h |= kZL;
            if (ms >= 330) h |= kZR;
            if ((ms / 50) % 2) h |= kStickLLeft;
            if ((ms / 70) % 3 == 0) h |= kStickLUp;
            if (ms > 500 && ms < 700) h |= kDLeft | kA;
            if (t.step(h, ms * kMs) == Chord::kFired) fired++, at = ms;
        }
        CHECK(fired == 1 && at == 1332);
        CHECK(bits_down(0) == 0 && bits_down(kZL | kMinus) == 2 && bits_down(~0ull) == 64);
    }
    {  // the mode the game gets
        CHECK(mode_to_give(true, 0) == 1 && mode_to_give(false, 0) == 0);
        CHECK(mode_to_give(true, 1) == 1 && mode_to_give(false, 1) == 1);  // the title / maps ask 30 themselves
        CHECK(mode_to_give(true, 2) == 2);                                   // anything else is left alone
        CHECK(mode_fps(0) == 60 && mode_fps(3) == 60 && mode_fps(6) == 60 && mode_fps(1) == 30 && mode_fps(4) == 30);
        CHECK(mode_fps(2) == 20 && mode_fps(5) == 20 && mode_fps(7) == 0 && mode_fps(0xFFFFFFFF) == 0);
    }
    {  // the 30 mode data words, both ways, and only from the two known values
        const Word w{0x101EF910, 0x3C888889, 0x3D088889, "t"};
        CHECK(word_write(w, 0x3C888889, true) == 0x3D088889);
        CHECK(word_write(w, 0x3D088889, true) == 0);           // already
        CHECK(word_write(w, 0x3D088889, false) == 0x3C888889);  // back to 60
        CHECK(word_write(w, 0x3C888889, false) == 0);
        CHECK(word_write(w, 0, true) == 0 && word_write(w, 0, false) == 0);                    // not loaded yet
        CHECK(word_write(w, 0x12345678, true) == 0 && word_write(w, 0x12345678, false) == 0);  // another version
        // a toggle round trip leaves the shipped value
        uint32_t v = 0x3C888889;
        for (bool at30 : {true, true, false, true, false, false})
            if (uint32_t n = word_write(w, v, at30)) v = n;
        CHECK(v == 0x3C888889);
    }
    {  // scaled parameter words: learnt, doubled at 30, put back at 60, a reload at 30 rescaled, 0 left alone
        auto bits = [](float f) { uint32_t v; memcpy(&v, &f, 4); return v; };
        ScaledWord w{0x102B7334, 2.0f, "t"};
        uint32_t out = 0, mem = 0;
        CHECK(!w.step(mem, true, &out));                     // not loaded
        mem = bits(0.01f);
        CHECK(!w.step(mem, false, &out));                    // 60: nothing
        CHECK(w.step(mem, true, &out) && out == bits(0.02f));  // 30: doubled
        mem = out;
        CHECK(!w.step(mem, true, &out));                     // stays
        CHECK(w.step(mem, false, &out) && out == bits(0.01f));  // back
        mem = out;
        CHECK(!w.step(mem, false, &out));
        CHECK(w.step(mem, true, &out) && out == bits(0.02f));
        mem = bits(0.03f);                                    // the file loads again at 30 with another value
        CHECK(w.step(mem, true, &out) && out == bits(0.06f));
        mem = out;
        CHECK(w.step(mem, false, &out) && out == bits(0.03f));
        mem = bits(-0.5f);                                    // signs keep
        CHECK(w.step(mem, true, &out) && out == bits(-1.0f));
        ScaledWord one{0x1, 1.0f, "t"};
        CHECK(!one.step(bits(0.5f), true, &out));           // factor 1: no write
    }
    {  // YEXP_SHOT_CHORD: ZL + ZR + Plus 0.5 s; Minus down = nothing (exit / toggle chords own it)
        Chord c{"ZL + ZR + Plus", kZL | kZR | kPlus, 500 * kMs, 200 * kMs};
        auto in = [](uint64_t h) { return shot_chord_input(h, kMinus); };
        CHECK(c.step(in(kZL | kZR | kPlus), 0) == Chord::kDown);
        CHECK(c.step(in(kZL | kZR | kPlus), 499 * kMs) == Chord::kNone);
        CHECK(c.step(in(kZL | kZR | kPlus), 500 * kMs) == Chord::kFired);   // 0.5 s exactly
        CHECK(c.step(in(kZL | kZR | kPlus), 900 * kMs) == Chord::kNone);   // once per hold
        Chord d{"ZL + ZR + Plus", kZL | kZR | kPlus, 500 * kMs, 200 * kMs};
        CHECK(d.step(in(kZL | kZR | kPlus | kMinus), 0) == Chord::kNone);  // with Minus: never down
        CHECK(d.step(in(kZL | kZR | kPlus | kMinus), 600 * kMs) == Chord::kNone);
        CHECK(!d.held());
        CHECK(in(kZL | kZR | kPlus | kA) == (kZL | kZR | kPlus | kA));       // other buttons pass
        CHECK(in(kMinus) == 0 && in(0) == 0);
        Chord e{"ZL + ZR + Plus", kZL | kZR | kPlus, 500 * kMs, 200 * kMs};
        CHECK(e.step(in(kZL | kZR | kPlus), 0) == Chord::kDown);
        CHECK(e.step(in(kZL | kZR | kPlus | kMinus), 100 * kMs) == Chord::kNone);  // Minus joins: within the slack...
        CHECK(e.step(in(kZL | kZR | kPlus | kMinus), 400 * kMs) == Chord::kLetGo);  // ...then the hold is broken
        CHECK(shot_chord_on(nullptr) && shot_chord_on("1") && shot_chord_on("") && !shot_chord_on("0") && shot_chord_on("00"));
        char nm[32];
        CHECK(shot_name(nm, sizeof nm, 4711) == 13 && !strcmp(nm, "shot-4711.png"));
        CHECK(kUserShot < -1);  // never a second of YEXP_SHOT_AT_S, never the idle -1
        // (yexprect2) a route's shot: its own marker, a plain run-folder name ([A-Za-z0-9_.-], .png)
        CHECK(kRouteShot < -1 && kRouteShot != kUserShot);
        CHECK(route_shot_name(nm, sizeof nm, 2276) == 14 && !strcmp(nm, "route-2276.png"));
        CHECK(route_shot_name(nm, 8, 2276) == 14 && !strcmp(nm, "route-2"));  // (snprintf: cut, terminated)
    }
    {  // (yexptongue) a step count: rounded, at least 1, put back; a count of 0 or less left alone
        ScaledWord n{0x102B7228, 0.5f, "TNG_ints"};
        n.integer = true;
        uint32_t out = 0, mem = 0;
        CHECK(!n.step(mem, true, &out));                       // not loaded
        mem = 12;
        CHECK(n.step(mem, true, &out) && out == 6);            // 30: halved
        mem = out;
        CHECK(!n.step(mem, true, &out));                       // ours, still in place
        CHECK(n.step(mem, false, &out) && out == 12);          // back at 60
        mem = out;
        CHECK(!n.step(mem, false, &out));                      // the game's own at 60: nothing
        mem = 7;
        CHECK(n.step(mem, true, &out) && out == 4);            // 3.5 rounds away from zero
        n.written = 0;
        CHECK(!n.step(1, true, &out) && out == 1);              // 1 x 0.5 rounds back to 1: nothing to write
        n.written = 0;
        CHECK(!n.step(uint32_t(-5), true, &out));              // negative counts are not counts
        ScaledWord d{0x102B7228, 2.0f, "x"};
        d.integer = true;
        CHECK(d.step(0x7FFFFFF0u, true, &out) && out == 0x7FFFFFFFu);  // clamped, never wraps negative
        ScaledWord q{0x102B7228, 0.25f, "q"};
        q.integer = true;
        CHECK(q.step(1, true, &out) == false);                 // 0.25 -> at least 1 = unchanged: no write
        CHECK(q.step(3, true, &out) && out == 1);              // 0.75 rounds to 1
    }
    {  // (yexptongue) parse_rows
        ScaledWord r[4];
        CHECK(parse_rows("102B724C:2,102B7228:0.5i", r, 4, "env") == 2);
        CHECK(r[0].at == 0x102B724C && r[0].factor == 2.0f && !r[0].integer);
        CHECK(r[1].at == 0x102B7228 && r[1].factor == 0.5f && r[1].integer);
        CHECK(parse_rows("102B724C:2,zz", r, 4, "env") == 1);   // stops at the first malformed row
        CHECK(parse_rows("102B724C:2x,102B7228:2", r, 4, "env") == 0);  // junk after a factor
        CHECK(parse_rows("0FFFFFFC:2,102B7228:2", r, 4, "env") == 1 && r[0].at == 0x102B7228);  // code: dropped
        CHECK(parse_rows("102B7229:2", r, 4, "env") == 0);      // unaligned
        CHECK(parse_rows("102B7228:0,102B7228:8,102B7228:7.9", r, 4, "env") == 1 && r[0].factor == 7.9f);
        CHECK(parse_rows("102B7228:1,102B722C:1,102B7230:1", r, 2, "env") == 2);  // cap
        CHECK(parse_rows("", r, 4, "env") == 0 && parse_rows(nullptr, r, 4, "env") == 0);
    }
    {  // YEXP_GPU_MHZ
        CHECK(gpu_step_khz("460.8") == 460800 && gpu_step_khz("384") == 384000 && gpu_step_khz("384.0") == 384000);
        CHECK(gpu_step_khz("307.2") == 307200 && gpu_step_khz("768") == 768000 && gpu_step_khz("76.8") == 76800);
        CHECK(gpu_step_khz("460") == 0);      // whole MHz that is not a step: the old parse's 460 000 000 Hz
        CHECK(gpu_step_khz("844.8") == 0 && gpu_step_khz("921.6") == 0);  // above docked: never
        CHECK(gpu_step_khz("0") == 0 && gpu_step_khz("-384") == 0 && gpu_step_khz("") == 0 && gpu_step_khz(nullptr) == 0);
        CHECK(gpu_step_khz("384x") == 0 && gpu_step_khz("abc") == 0 && gpu_step_khz("1e9") == 0);
        CHECK(gpu_step_khz("460.80") == 460800 && gpu_step_khz("460.8001") == 460800);  // within 1 kHz of the step
        CHECK(gpu_step_khz("460.81") == 0);
        for (uint32_t s : kGpuStepsKhz) CHECK(s % 76800 == 0 && s <= 768000);
    }
    {  // (base/p8) YEXP_CPU_MHZ: 1020 / 1224 / 1581 only
        CHECK(cpu_step_khz("1020") == 1020000 && cpu_step_khz("1224") == 1224000 && cpu_step_khz("1581") == 1581000);
        CHECK(cpu_step_khz("1224.0") == 1224000);
        CHECK(cpu_step_khz("1428") == 0 && cpu_step_khz("1785") == 0 && cpu_step_khz("1963") == 0);  // not allowed held
        CHECK(cpu_step_khz("1020.5") == 0 && cpu_step_khz("") == 0 && cpu_step_khz(nullptr) == 0 && cpu_step_khz("x") == 0);
        CHECK(cpu_step_khz("1581MHz") == 0 && cpu_step_khz("-1224") == 0);
        CHECK(sizeof kCpuStepsKhz / sizeof kCpuStepsKhz[0] == 3);
    }
    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}

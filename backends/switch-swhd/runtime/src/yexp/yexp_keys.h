// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) The rules of the controller chords (exit, frame mode toggle), of the frame mode the game
// is given, and of the GPU clock word, without any console call: yexp_exit_switch.cpp, yexp_level30_switch.cpp and
// yexp_clock_switch.cpp use them, runtime/tools/yexp_keys_test.cpp tests them on the host.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>

namespace yexp::keys {

// Buttons held together for `need` ns. A gap of up to `slack` ns (a button that slips, a late poll) does not start the
// count again. After it fires it stays quiet until the buttons are let go (one toggle per hold).
struct Chord {
    const char* name;
    uint64_t mask, need, slack;
    uint64_t since = 0, last = 0;
    bool down = false, fired = false;
    enum Event { kNone, kDown, kLetGo, kFired };
    Event step(uint64_t held, uint64_t now) {
        if ((held & mask) == mask) {
            last = now;
            if (!down) {
                down = true;
                since = now;
                return kDown;
            }
            if (!fired && now - since >= need) {
                fired = true;
                return kFired;
            }
            return kNone;
        }
        if (down && now - last > slack) {
            down = false;
            const bool was = fired;
            fired = false;
            return was ? kNone : kLetGo;
        }
        return kNone;
    }
    bool held() const { return down && !fired; }
    uint64_t held_ns() const { return down ? last - since : 0; }
    uint64_t left_ns() const { return held_ns() >= need ? 0 : need - held_ns(); }
};

inline int bits_down(uint64_t m) {
    int n = 0;
    for (; m; m &= m - 1) n++;
    return n;
}

// YEXP_SHOT_CHORD: ZL + ZR + Plus held 0.5 s saves the next presented frame (the console's capture button
// does nothing in homebrew). Minus is the other chords' button (exit Plus + Minus, toggle ZL + ZR + Minus): while it is
// down the shot chord sees nothing, so one hold never fires two chords. `bits` are the chord's buttons, `minus` the veto.
// g_shot_second (yexp_exit_switch.cpp) holding this: the next picture is the user's (shot-<frame>.png); >= 0: YEXP_SHOT_AT_S
inline constexpr int kUserShot = -2;
// (yexprect2) g_shot_second holding this: the next picture is a route's `shot` (yexp_route.cpp), route-<frame>.png in the
// run folder. Before, route shots went to <home>/captures/<frame>/, so they were not beside the run's log.
inline constexpr int kRouteShot = -3;
inline uint64_t shot_chord_input(uint64_t held, uint64_t minus) { return (held & minus) ? 0 : held; }
// The word: on unless it is "0" (an arm's env may turn it off; the chord does nothing until it is held)
inline bool shot_chord_on(const char* word) { return !(word && word[0] == '0' && word[1] == '\0'); }
// The user picture's names: the swap / frame number it was presented on
inline int shot_name(char* out, size_t cap, unsigned long long frame) { return snprintf(out, cap, "shot-%llu.png", frame); }
inline int route_shot_name(char* out, size_t cap, unsigned long long frame) {
    return snprintf(out, cap, "route-%llu.png", frame);
}

// Frame modes of the game (setFrameMode 0x02BD98FC): 0/3/6 = 60 fps, 1/4 = 30, 2/5 = 20. requestFrameMode (0x02B38D54)
// knows only 0 and 1. With the level-30 word on, every request for 0 becomes 1; off, the game gets what it asked.
inline uint32_t mode_to_give(bool level30, uint32_t asked) { return level30 && asked == 0 ? 1u : asked; }
inline int mode_fps(uint32_t mode) {
    switch (mode) {
        case 0: case 3: case 6: return 60;
        case 1: case 4: return 30;
        case 2: case 5: return 20;
        default: return 0;
    }
}

// A data word that holds the 60 fps value the game shipped, and the value that gives the same result at 30 fps. The
// rule: it holds the 30 value exactly while the game runs at 30 fps, and is written only while it reads one of the two
// (another game version, or a parameter file not loaded yet, leaves it alone). Returns the value to write, or 0 for none.
struct Word { uint32_t at, shipped, at30; const char* what; };
inline uint32_t word_write(const Word& w, uint32_t now, bool at30) {
    if (at30 && now == w.shipped) return w.at30;
    if (!at30 && now == w.at30) return w.shipped;
    return 0;
}

// A parameter-file float whose value the game counts per step (a per-frame increment, or a speed compared with the
// per-frame velocity): at 30 fps it must be `factor` times the shipped value. The shipped value is learnt from the word
// itself (the parameter file writes it when a level loads; it may load again while the game runs at 30), so no value
// of one game version is built in. 0 (file not loaded) is left alone. Returns true and sets *out when it must be written.
// (yexptongue) integer = true: the word is a signed step count (a state's length in frames, compared with a per-step
// counter); at 30 fps it holds round(shipped x factor), at least 1 (a count of 0 or less is left alone).
struct ScaledWord {
    uint32_t at;
    float factor;
    const char* what;
    bool integer = false;
    uint32_t shipped = 0, written = 0;  // the game's own bits, and what was written over them
    bool step(uint32_t now, bool at30, uint32_t* out) {
        if (now == 0) return false;
        if (at30) {
            if (written && now == written) return false;  // ours, still in place
            uint32_t v;
            if (integer) {
                const int32_t n = int32_t(now);
                if (n <= 0) return false;
                long long k = llround(double(n) * factor);
                if (k < 1) k = 1;
                if (k > 0x7FFFFFFF) k = 0x7FFFFFFF;
                v = uint32_t(k);
            } else {
                float f;
                memcpy(&f, &now, 4);
                f *= factor;
                memcpy(&v, &f, 4);
            }
            shipped = now;
            written = v;
            *out = v;
            return v != now;
        }
        if (written && now == written) {  // back to the game's value
            *out = shipped;
            written = 0;
            return true;
        }
        written = 0;
        return false;
    }
};

// "<hex addr>:<factor>[i],..." (YEXP_JUMP30_ROWS, YEXP_TONGUE30_ROWS): rows of ScaledWord; a trailing 'i' marks a step
// count (integer). Rows outside guest data (< 0x10000000), unaligned, or with a factor outside (0, 8) are dropped; parsing
// stops at the first malformed row. Writes at most `cap` rows to `out`, returns how many.
inline int parse_rows(const char* e, ScaledWord* out, int cap, const char* what) {
    int n = 0;
    for (const char* p = e; p && *p && n < cap;) {
        char* end = nullptr;
        const unsigned long at = strtoul(p, &end, 16);
        if (end == p || *end != ':') break;
        const char* f = end + 1;
        const float factor = strtof(f, &end);
        if (end == f) break;
        bool integer = false;
        if (*end == 'i') integer = true, ++end;
        if (*end != ',' && *end != '\0') break;
        if (at >= 0x10000000ul && at <= 0xFFFFFFFCul && !(at & 3) && factor > 0 && factor < 8) {
            out[n] = ScaledWord{uint32_t(at), factor, what};
            out[n].integer = integer;
            ++n;
        }
        p = *end == ',' ? end + 1 : end;
    }
    return n;
}

// YEXP_GPU_MHZ: the official GPU steps of the Erista (Tegra X1) allowed here, in kHz, up to the docked 768.0.
inline constexpr uint32_t kGpuStepsKhz[] = {76800, 153600, 230400, 307200, 384000, 460800, 537600, 614400, 691200, 768000};
// "460.8" -> 460800 kHz; anything that is not exactly an official step (to 1 kHz) is refused: returns 0.
inline uint32_t gpu_step_khz(const char* text) {
    if (!text || !*text) return 0;
    char* end = nullptr;
    const double mhz = strtod(text, &end);
    if (end == text || *end != '\0' || !(mhz > 0) || mhz > 10000) return 0;
    const long long khz = llround(mhz * 1000.0);
    for (uint32_t s : kGpuStepsKhz)
        if (khz == (long long)s) return s;
    return 0;
}

// (base/p8) YEXP_CPU_MHZ: the CPU clocks allowed on the Erista for a held clock (official clocks only):
// 1020 (official handheld/docked), 1224, 1581. 1785 is FastLoad's (YEXP_LOAD_BOOST, loads only) and never held.
inline constexpr uint32_t kCpuStepsKhz[] = {1020000, 1224000, 1581000};
// "1224" -> 1224000 kHz; anything else is refused: returns 0.
inline uint32_t cpu_step_khz(const char* text) {
    if (!text || !*text) return 0;
    char* end = nullptr;
    const double mhz = strtod(text, &end);
    if (end == text || *end != '\0' || !(mhz > 0) || mhz > 10000) return 0;
    const long long khz = llround(mhz * 1000.0);
    for (uint32_t s : kCpuStepsKhz)
        if (khz == (long long)s) return s;
    return 0;
}

}  // namespace yexp::keys

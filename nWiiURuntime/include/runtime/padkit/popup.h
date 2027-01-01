// SPDX-License-Identifier: MPL-2.0
// (asa-look) The GamePad panel pop-up: holding one GamePad button (the title's word, e.g. YEXP_PAD_POPUP / NWIIU_PAD_POPUP
// = "X:2000") pops the GamePad picture up to the middle of the window at 80 % of its size, over the TV picture; the same
// hold puts it back where it was (its corner, or the layout it had). For a game whose GamePad is a control panel touched
// all the time (Affordable Space Adventures: the ship's console) on one screen.
//
// The held button never reaches the game while it is down: a hold that reaches the time is the toggle and nothing else;
// a shorter press reaches the game after its release, as a press of `pulse` (100 ms, a few game frames). So the game
// sees every short press of that button, late by the press's length: right for a button the game reads on release
// (ASA reads X only as "X released": InputHandler.GetHeatVentShortcut -> GetButtonXUp), wrong for one held in play.
// Same logic on the Switch (input_switch.cpp) and the Mac (NativeU cafe_runtime.cpp); this file is identical in both.
// (input-lib) Part of padkit, the shared input library (padkit.h); pad_popup.h forwards here. The code is unchanged.
// Pure logic, no platform headers: the host tests include it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace padpopup {

struct Config {
    uint32_t mask = 0;                       // one Wii U VPAD button bit; 0 = off
    uint64_t hold_ns = 0;                    // the hold that toggles
    uint64_t pulse_ns = 100'000'000ull;      // a short press's length as the game gets it
};

// The Wii U VPAD button bits (VPADStatus.hold): the same values as input.h / vpad_input.h.
inline uint32_t button_bit(const char* name, size_t len) {
    static const struct { const char* n; uint32_t bit; } kNames[] = {
        {"A", 0x8000},     {"B", 0x4000},      {"X", 0x2000},       {"Y", 0x1000},  {"Left", 0x0800},
        {"Right", 0x0400}, {"Up", 0x0200},     {"Down", 0x0100},    {"ZL", 0x0080}, {"ZR", 0x0040},
        {"L", 0x0020},     {"R", 0x0010},      {"Plus", 0x0008},    {"Minus", 0x0004},
        {"StickR", 0x00020000}, {"StickL", 0x00040000},
    };
    for (const auto& k : kNames)
        if (std::strlen(k.n) == len && std::memcmp(k.n, name, len) == 0) return k.bit;
    return 0;
}

// "<button>" (2000 ms) or "<button>:<ms>" with 300..10000 ms. Anything else (unset, "", "0", an unknown name, a bad
// time) is off: returns false and leaves c off.
inline bool parse(const char* word, Config& c) {
    c = Config{};
    if (!word) return false;
    const char* colon = std::strchr(word, ':');
    const size_t len = colon ? size_t(colon - word) : std::strlen(word);
    const uint32_t bit = button_bit(word, len);
    if (!bit) return false;
    uint64_t ms = 2000;
    if (colon) {
        const char* p = colon + 1;
        ms = 0;  // ("X:" reads 0: too short)
        for (; *p; ++p) {
            if (*p < '0' || *p > '9' || ms > 100000) return false;
            ms = ms * 10 + uint64_t(*p - '0');
        }
        if (ms < 300 || ms > 10000) return false;
    }
    c.mask = bit;
    c.hold_ns = ms * 1'000'000ull;
    return true;
}

// One per controller. apply() is fed every poll with the buttons held and a monotonic time; it returns the buttons the
// game gets and sets `toggled` on the one poll where a hold reaches the time.
struct Hold {
    bool down = false;          // the button is held (withheld from the game)
    bool fired = false;         // this hold toggled: its release sends nothing
    uint64_t since = 0;         // when this hold started
    uint64_t pulse_until = 0;   // a short press's release: the game gets the button until then

    uint32_t apply(const Config& c, uint32_t held, uint64_t now, bool& toggled) {
        toggled = false;
        if (held & c.mask) {
            if (!down) down = true, fired = false, since = now;
            if (!fired && now >= since && now - since >= c.hold_ns) fired = true, toggled = true;  // (a clock read late on another thread
            // can be older than `since`: never a toggle from that)
        } else if (down) {
            down = false;
            if (!fired) pulse_until = now + c.pulse_ns;
        }
        uint32_t out = held & ~c.mask;
        // (a press again within the pulse: the pulse runs out first, so two taps closer than `pulse` reach the game
        // as one; the new press is the next pulse after its own release)
        if (now < pulse_until) out |= c.mask;
        return out;
    }
    // how far the current hold is (0..1), for a hint; 0 when not held or already toggled
    float progress(const Config& c, uint64_t now) const {
        if (!c.mask || !down || fired || !c.hold_ns || now < since) return 0.0f;
        const uint64_t d = now - since;
        return d >= c.hold_ns ? 1.0f : float(double(d) / double(c.hold_ns));
    }
};

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
};
// The popped-up GamePad picture: its aspect kept, `fraction` of the window's width or height (whichever binds first),
// centred in the window.
inline Rect popped_rect(uint32_t pic_w, uint32_t pic_h, float win_w, float win_h, float fraction = 0.8f) {
    Rect r;
    if (!pic_w || !pic_h || !(win_w > 0) || !(win_h > 0) || !(fraction > 0)) return r;
    const float a = float(pic_w) / float(pic_h);
    float w = win_w * fraction, h = w / a;
    if (h > win_h * fraction) h = win_h * fraction, w = h * a;
    r.w = w;
    r.h = h;
    r.x = (win_w - w) / 2.0f;
    r.y = (win_h - h) / 2.0f;
    return r;
}

}  // namespace padpopup

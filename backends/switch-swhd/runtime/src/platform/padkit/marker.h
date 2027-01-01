// SPDX-License-Identifier: MPL-2.0
// padkit (input-lib): proof that a touch landed. (12-31 Switch HW report: "pop-up works, but not sure the touch is
// working on the pop-up".)
//  - Marker: a dot drawn on the panel where the GUEST gets the touch, fading out after the touch ends, so a player
//    sees where (and whether) a touch landed. Word <P>PAD_TOUCH_MARK, default on ("0" turns it off).
//  - touch_log: one line per touch-down: screen position -> panel position -> the guest's raw GamePad values, so a
//    hardware log proves the path.
// Pure logic, no platform headers; the glue draws the dot (at Marker::u, v of the panel's drawn rectangle).
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "pointer.h"

namespace padkit::marker {

// The word: unset / "" / "1" = on; "0" = off. Anything else is on too (a typo must not hide the proof).
inline bool word_on(const char* word) { return !(word && word[0] == '0' && word[1] == '\0'); }

struct Marker {
    static constexpr uint64_t kFadeNs = 400'000'000ull;   // how long the dot stays after the touch ends
    bool down = false;
    bool seen = false;         // a touch has been shown at all
    float u = 0, v = 0;        // 0..1 of the panel, where the guest got the last touch
    uint64_t released = 0;     // when it ended
    uint64_t downs = 0;        // touch-down count (the log line's number)

    // Every poll with the touch the guest gets. Returns true on a touch-down edge (write the log line then).
    bool update(const pointer::Touch& t, uint64_t now) {
        const bool edge = t.down && !down;
        if (t.down) u = pointer::clamp01(t.u), v = pointer::clamp01(t.v), seen = true;
        else if (down) released = now;
        if (edge) ++downs;
        down = t.down;
        return edge;
    }
    // The dot's opacity now: 1 while touching, fading to 0 over kFadeNs after; 0 = draw nothing.
    float alpha(uint64_t now) const {
        if (!seen) return 0.0f;
        if (down) return 1.0f;
        if (now < released) return 1.0f;   // (a clock read on another thread, a little older: still fresh)
        const uint64_t d = now - released;
        return d >= kFadeNs ? 0.0f : 1.0f - float(double(d) / double(kFadeNs));
    }
};

// "PAD-TOUCH #3 cursor screen 640.0,360.0 of 1280x720 -> panel 0.5000,0.5000 -> guest 2048,2048"
// source: "touch", "mouse" or "cursor"; a screen position that does not apply (the cursor has none) is given as < 0.
inline int touch_log(char* out, size_t size, uint64_t number, const char* source, float sx, float sy, float sw, float sh,
                     float u, float v) {
    uint16_t gx = 0, gy = 0;
    pointer::to_vpad_raw(u, v, gx, gy);
    if (sx < 0 || sy < 0 || !std::isfinite(sx) || !std::isfinite(sy))
        return std::snprintf(out, size, "PAD-TOUCH #%llu %s -> panel %.4f,%.4f -> guest %u,%u",
                             static_cast<unsigned long long>(number), source, double(u), double(v), unsigned(gx), unsigned(gy));
    return std::snprintf(out, size, "PAD-TOUCH #%llu %s screen %.1f,%.1f of %.0fx%.0f -> panel %.4f,%.4f -> guest %u,%u",
                         static_cast<unsigned long long>(number), source, double(sx), double(sy), double(sw), double(sh),
                         double(u), double(v), unsigned(gx), unsigned(gy));
}

}  // namespace padkit::marker

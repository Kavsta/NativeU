// SPDX-License-Identifier: MPL-2.0
// (game-pushmo) YEXP_VPAD_TOUCH=1: VPADRead hands the platform's GamePad touch (pad::State touch / tx / ty, 0..1 from top
// left) to the game. Before the word the touch panel always read "no touch", so no touch ever reached a game. Raw panel
// values as Cemu writes them (input/emulated/VPADController.cpp): x = tx * 3883 + 92, y = 4095 - ty * 3694 - 254,
// touch 1 + validity 0 (valid) while touched; on release touch 0 + validity 3 (invalid XY) and x / y keep the last touch
// (games of one engine read them after the release, Cemu's note). Exactly "1" is on. Pure logic, so the host test includes it.
#pragma once
#include <algorithm>
#include <cstdint>

namespace vpadtouch {
struct Raw {
    uint16_t x = 0, y = 0, touch = 0, validity = 3;
};
inline bool word_on(const char* e) { return e && e[0] == '1' && e[1] == 0; }
// last: the previous sample's raw values (x / y kept on release)
inline Raw sample(bool touched, float tx, float ty, const Raw& last) {
    Raw r;
    r.x = last.x;
    r.y = last.y;
    if (!touched || !(tx == tx) || !(ty == ty)) return r;  // (NaN: no touch)
    tx = std::clamp(tx, 0.0f, 1.0f);
    ty = std::clamp(ty, 0.0f, 1.0f);
    r.x = uint16_t(tx * 3883.0f + 92.0f);
    r.y = uint16_t(4095.0f - ty * 3694.0f - 254.0f);
    r.touch = 1;
    r.validity = 0;
    return r;
}
// The three touch panel entries of a VPADStatus (tpData 0x52, tpProcessed1 0x5A, tpProcessed2 0x62; big-endian u16 x, y,
// touch, validity), written into the status' bytes. Word off: only validity = 3 (invalid XY), the bytes before the word.
inline void write_panel(uint8_t* status, bool word, const Raw& r) {
    auto be16 = [](uint8_t* p, uint16_t v) { p[0] = uint8_t(v >> 8), p[1] = uint8_t(v); };
    for (unsigned tp = 0x52; tp <= 0x62; tp += 8) {
        if (word) {
            be16(status + tp + 0, r.x);
            be16(status + tp + 2, r.y);
            be16(status + tp + 4, r.touch);
        }
        be16(status + tp + 6, word ? r.validity : 3);
    }
}
}  // namespace vpadtouch

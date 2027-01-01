// SPDX-License-Identifier: MPL-2.0
// (game-pushmo) YEXP_TOUCH_ON_TV=1: while the single screen shows the TV picture, the console's touch screen still acts
// as the GamePad's, one to one. Only for a game whose GamePad picture MIRRORS the TV picture (Pushmo World: same picture
// on both in play, menus and the Studio editor take touch), so a touch on the TV picture is the same spot on the GamePad.
// Exactly "1" is on; anything else off (the touch screen then works only in the GamePad view, as before). The TV picture
// fills the 1280x720 panel (both pictures are 16:9). Pure logic, so the host test includes it.
#pragma once

namespace touchtv {
inline bool word_on(const char* e) { return e && e[0] == '1' && e[1] == 0; }
// panel pixels (0..1280 x 0..720, from top left) -> GamePad 0..1; false outside the panel
inline bool map(float x, float y, float& tx, float& ty) {
    constexpr float kW = 1280.0f, kH = 720.0f;
    if (!(x >= 0.0f && y >= 0.0f && x < kW && y < kH)) return false;  // (NaN is outside)
    tx = x / kW;
    ty = y / kH;
    return true;
}
// One touch goes to one picture: the GamePad corner (PiP) or the TV picture, chosen when the finger comes down and kept
// while it is held (a drag across the corner's edge does not jump; the corner rectangle read by the input thread can
// be momentarily empty while the render thread redraws it, which then only costs that one held sample). Fed once per
// poll: down = a finger is on the panel; corner_hit / cx, cy = gamepad_touch()'s answer for this sample; x, y = panel
// pixels. Returns whether the GamePad is touched, with tx / ty.
struct Latch {
    enum Target : unsigned char { kNone, kCorner, kTv } target = kNone;
    float tx = 0, ty = 0;  // the last position given (a held corner touch outside the corner keeps it)
};
inline bool route(Latch& l, bool down, bool corner_hit, float cx, float cy, float x, float y, float& tx, float& ty) {
    if (!down) {
        l.target = Latch::kNone;
        return false;
    }
    if (l.target == Latch::kNone) l.target = corner_hit ? Latch::kCorner : Latch::kTv;
    if (l.target == Latch::kCorner) {
        if (corner_hit) l.tx = cx, l.ty = cy;
    } else if (!map(x, y, l.tx, l.ty)) {
        return false;
    }
    tx = l.tx;
    ty = l.ty;
    return true;
}
// (asa) The GamePad corner (YEXP_GAMEPAD_PIP) without YEXP_TOUCH_ON_TV: a game whose GamePad shows a picture of its own
// (Affordable Space Adventures: the ship's console). Only a touch that starts in the corner is the GamePad's, kept while
// held as route() does; a touch that starts on the TV picture is nobody's until it is lifted.
inline bool route_corner(Latch& l, bool down, bool corner_hit, float cx, float cy, float& tx, float& ty) {
    if (!down) return l.target = Latch::kNone, false;
    if (l.target == Latch::kNone && corner_hit) l.target = Latch::kCorner;
    else if (l.target == Latch::kNone) l.target = Latch::kTv;
    if (l.target != Latch::kCorner) return false;
    if (corner_hit) l.tx = cx, l.ty = cy;
    tx = l.tx, ty = l.ty;
    return true;
}
}  // namespace touchtv

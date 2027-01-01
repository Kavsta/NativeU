// SPDX-License-Identifier: MPL-2.0
// (game-pushmo) host test of runtime/src/hle/vpad_touch.h (YEXP_VPAD_TOUCH): synthetic touches, no game data. The round
// trip uses system_stubs.cpp's calibration (VPADGetTPCalibratedPoint: x = (raw - 92) / 3883 * w, y = (4095 - raw - 254)
// / 3694 * h), so a touch at (tx, ty) lands on the same screen spot the game computes.
#include <cmath>
#include <cstdio>
#include <cstring>
#include "vpad_touch.h"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static int cal_x(const vpadtouch::Raw& r, int w) { return int(std::max<int>(r.x - 92, 0) / 3883.0 * w); }
static int cal_y(const vpadtouch::Raw& r, int h) { return int(std::max<int>(4095 - int(r.y) - 254, 0) / 3694.0 * h); }

int main() {
    using vpadtouch::Raw;
    using vpadtouch::sample;
    CHECK(vpadtouch::word_on("1"));
    CHECK(!vpadtouch::word_on(nullptr) && !vpadtouch::word_on("") && !vpadtouch::word_on("0") && !vpadtouch::word_on("11"));
    const Raw none;
    CHECK(none.x == 0 && none.y == 0 && none.touch == 0 && none.validity == 3);  // the first sample before any touch
    Raw r = sample(true, 0.0f, 0.0f, none);
    CHECK(r.x == 92 && r.y == 3841 && r.touch == 1 && r.validity == 0);
    r = sample(true, 1.0f, 1.0f, none);
    CHECK(r.x == 3975 && r.y == 147 && r.touch == 1 && r.validity == 0);
    r = sample(true, 0.5f, 0.25f, none);
    CHECK(std::abs(cal_x(r, 1280) - 640) <= 1 && std::abs(cal_y(r, 720) - 180) <= 1);
    CHECK(std::abs(cal_x(r, 854) - 427) <= 1 && std::abs(cal_y(r, 480) - 120) <= 1);
    r = sample(true, 0.1f, 0.9f, none);
    CHECK(std::abs(cal_x(r, 1280) - 128) <= 1 && std::abs(cal_y(r, 720) - 648) <= 1);
    const Raw held = sample(true, 0.3f, 0.6f, none);
    r = sample(false, 0.9f, 0.9f, held);  // release: x / y kept, touch 0, invalid
    CHECK(r.x == held.x && r.y == held.y && r.touch == 0 && r.validity == 3);
    r = sample(true, -2.0f, 5.0f, none);  // clamped to the panel
    CHECK(r.x == 92 && r.y == 147 && r.touch == 1);
    r = sample(true, NAN, 0.5f, held);
    CHECK(r.touch == 0 && r.validity == 3 && r.x == held.x);
    r = sample(true, 0.5f, NAN, held);
    CHECK(r.touch == 0 && r.validity == 3 && r.y == held.y);
    // the VPADStatus bytes (0xAC): word off = only validity 3 in the three entries, as before the word
    {
        unsigned char st[0xAC], want[0xAC];
        std::memset(st, 0, sizeof st);
        std::memset(want, 0, sizeof want);
        for (int tp = 0x52; tp <= 0x62; tp += 8) want[tp + 7] = 3;
        vpadtouch::write_panel(st, false, sample(true, 0.5f, 0.5f, none));
        CHECK(!std::memcmp(st, want, sizeof st));
        const Raw t = sample(true, 0.25f, 0.75f, none);  // x 1062 = 0x0426, y 1070 = 0x042E
        CHECK(t.x == 0x0426 && t.y == 0x042E);
        std::memset(st, 0, sizeof st);
        vpadtouch::write_panel(st, true, t);
        for (int tp = 0x52; tp <= 0x62; tp += 8) {
            const unsigned char e[8] = {0x04, 0x26, 0x04, 0x2E, 0x00, 0x01, 0x00, 0x00};  // big-endian x, y, touch 1, valid
            CHECK(!std::memcmp(st + tp, e, 8));
        }
        CHECK(st[0x51] == 0 && st[0x6A] == 0);  // nothing outside the three entries
        std::memset(st, 0, sizeof st);
        vpadtouch::write_panel(st, true, sample(false, 0, 0, t));  // release: last x / y, touch 0, invalid
        const unsigned char rel[8] = {0x04, 0x26, 0x04, 0x2E, 0x00, 0x00, 0x00, 0x03};
        CHECK(!std::memcmp(st + 0x52, rel, 8) && !std::memcmp(st + 0x62, rel, 8));
    }
    if (fails) { std::printf("%d checks failed\n", fails); return 1; }
    std::printf("vpad_touch: all checks passed\n");
    return 0;
}

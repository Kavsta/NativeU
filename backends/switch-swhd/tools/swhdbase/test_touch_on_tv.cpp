// SPDX-License-Identifier: MPL-2.0
// (game-pushmo) host test of runtime/src/platform/touch_on_tv.h (YEXP_TOUCH_ON_TV): synthetic touches, no game data.
#include <cmath>
#include <cstdio>
#include "touch_on_tv.h"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

int main() {
    CHECK(touchtv::word_on("1"));
    CHECK(!touchtv::word_on(nullptr) && !touchtv::word_on("") && !touchtv::word_on("0") && !touchtv::word_on("10") &&
          !touchtv::word_on("yes") && !touchtv::word_on("2"));
    float tx = -1, ty = -1;
    CHECK(touchtv::map(0, 0, tx, ty) && tx == 0.0f && ty == 0.0f);
    CHECK(touchtv::map(640, 360, tx, ty) && tx == 0.5f && ty == 0.5f);
    CHECK(touchtv::map(1279, 719, tx, ty) && tx < 1.0f && ty < 1.0f && tx > 0.999f && ty > 0.998f);
    CHECK(touchtv::map(320, 540, tx, ty) && tx == 0.25f && ty == 0.75f);  // x by the width, y by the height
    tx = ty = 7;
    CHECK(!touchtv::map(1280, 10, tx, ty) && !touchtv::map(10, 720, tx, ty) && !touchtv::map(-1, 10, tx, ty) &&
          !touchtv::map(10, -0.5f, tx, ty) && !touchtv::map(NAN, 10, tx, ty) && !touchtv::map(10, NAN, tx, ty));
    CHECK(tx == 7 && ty == 7);  // a touch outside leaves the old values
    // route: one target per touch, chosen at touch-down
    {
        touchtv::Latch l;
        CHECK(!touchtv::route(l, false, false, 0, 0, 0, 0, tx, ty) && l.target == touchtv::Latch::kNone);
        CHECK(touchtv::route(l, true, false, 0.9f, 0.9f, 640, 360, tx, ty) && tx == 0.5f && ty == 0.5f);  // TV
        CHECK(l.target == touchtv::Latch::kTv);
        CHECK(touchtv::route(l, true, true, 0.1f, 0.2f, 320, 540, tx, ty) && tx == 0.25f && ty == 0.75f);  // stays TV
        tx = ty = 7;
        CHECK(!touchtv::route(l, true, false, 0, 0, 1300, 10, tx, ty) && tx == 7 && ty == 7);  // TV, off the panel
        CHECK(!touchtv::route(l, false, true, 0.1f, 0.2f, 0, 0, tx, ty) && l.target == touchtv::Latch::kNone);  // release
        CHECK(touchtv::route(l, true, true, 0.1f, 0.2f, 1200, 700, tx, ty) && tx == 0.1f && ty == 0.2f);  // corner
        CHECK(l.target == touchtv::Latch::kCorner);
        CHECK(touchtv::route(l, true, true, 0.3f, 0.4f, 1210, 705, tx, ty) && tx == 0.3f && ty == 0.4f);  // drag in it
        CHECK(touchtv::route(l, true, false, 0, 0, 640, 360, tx, ty) && tx == 0.3f && ty == 0.4f);  // out of it: kept
        CHECK(!touchtv::route(l, false, false, 0, 0, 0, 0, tx, ty));
        CHECK(touchtv::route(l, true, false, 0, 0, 0, 0, tx, ty) && tx == 0.0f && ty == 0.0f && l.target == touchtv::Latch::kTv);
    }
    // (asa) route_corner: only touches that start in the corner; one that starts on the TV picture is nobody's
    {
        touchtv::Latch l;
        tx = ty = 7;
        CHECK(!touchtv::route_corner(l, false, false, 0, 0, tx, ty) && l.target == touchtv::Latch::kNone);
        CHECK(!touchtv::route_corner(l, true, false, 0.5f, 0.5f, tx, ty) && tx == 7 && ty == 7);  // starts on the TV
        CHECK(l.target == touchtv::Latch::kTv);
        CHECK(!touchtv::route_corner(l, true, true, 0.1f, 0.2f, tx, ty) && tx == 7);  // dragged into the corner: still not
        CHECK(!touchtv::route_corner(l, false, false, 0, 0, tx, ty) && l.target == touchtv::Latch::kNone);  // release
        CHECK(touchtv::route_corner(l, true, true, 0.1f, 0.2f, tx, ty) && tx == 0.1f && ty == 0.2f);  // starts in it
        CHECK(l.target == touchtv::Latch::kCorner);
        CHECK(touchtv::route_corner(l, true, true, 0.3f, 0.4f, tx, ty) && tx == 0.3f && ty == 0.4f);  // drag in it
        CHECK(touchtv::route_corner(l, true, false, 0.9f, 0.9f, tx, ty) && tx == 0.3f && ty == 0.4f);  // out of it: kept
        CHECK(!touchtv::route_corner(l, false, true, 0.5f, 0.5f, tx, ty) && l.target == touchtv::Latch::kNone);
    }
    if (fails) { std::printf("%d checks failed\n", fails); return 1; }
    std::printf("touch_on_tv: all checks passed\n");
    return 0;
}

// plantfix: NWIIU_NX_BADGE_PATCH pure logic (synthetic pictures only).
#include "nx/badge_patch.h"

#include <cstdio>
#include <cstdlib>

namespace {
using namespace nwii::nx;
using namespace nwii::nx::badgepatch;

void require(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        std::exit(1);
    }
}

// What the old path shows: the scan picture materialised, the badge fill blended on it, then (patch rule) the
// panel is opaque: so the reference here is "fill composited over black, copied opaque".
void test_env() {
    require(enabled_from_env(nullptr), "default on");
    require(enabled_from_env("1"), "1 on");
    require(!enabled_from_env("0"), "0 off");
}

void test_bounds() {
    const soft::Clip c{0, 0, 1280, 720};
    const Box b = bounds(1000.f, 650.f, 230.f, 34.f, c);
    require(b.x0 == 1000 && b.y0 == 650 && b.x1 >= 1230 && b.y1 >= 684, "rect bounds cover the rect");
    const Box clipped = bounds(1270.f, 710.f, 100.f, 100.f, c);
    require(clipped.x1 == 1280 && clipped.y1 == 720, "clipped to the window");
    soft::Vertex v[3] = {{10, 10, {}, 0, 0}, {20.5f, 12, {}, 0, 0}, {15, 30.2f, {}, 0, 0}};
    const Box g = bounds_of(v, 3, c);
    require(g.x0 == 10 && g.y0 == 10 && g.x1 >= 21 && g.y1 >= 31, "vertex bounds");
}

void test_badge_fits_card_does_not() {
    Patch p;
    require(!p.active(), "starts empty");
    const soft::Clip c{0, 0, 1280, 720};
    require(p.admit(1280, 720, bounds(1034, 670, 230, 34, c)), "a badge fits");
    require(p.admit(1280, 720, bounds(1050, 680, 16, 16, c)), "its spinner fits");
    require(p.active(), "dirty");
    const Box before = p.dirty();
    require(!p.admit(1280, 720, bounds(0, 0, 1280, 720, c)), "a full card does not fit");
    require(p.dirty().x0 == before.x0 && p.dirty().x1 == before.x1, "a refused draw changes nothing");
}

void test_draw_pack_merge_reset() {
    Patch p;
    const soft::Clip c{0, 0, 64, 32};
    const soft::Rect r{40, 20, 10, 6};
    require(p.admit(64, 32, bounds(r.x, r.y, r.w, r.h, c)), "admit");
    // the badge panel: alpha 215 over the patch's black base
    soft::fill_rect(p.canvas(), r, soft::Color{16 / 255.f, 16 / 255.f, 20 / 255.f, 215 / 255.f}, soft::Blend::blend, c);
    std::vector<uint8_t> packed;
    p.pack(packed);
    require(packed.size() == size_t(p.dirty().w()) * p.dirty().h() * 4, "packed size");
    for (size_t i = 3; i < packed.size(); i += 4) require(packed[i] == 255, "opaque");
    // reference: the same fill over a black opaque image
    soft::Image ref;
    ref.resize(64, 32);
    soft::clear(ref, soft::Color{0, 0, 0, 1});
    soft::fill_rect(ref, r, soft::Color{16 / 255.f, 16 / 255.f, 20 / 255.f, 215 / 255.f}, soft::Blend::blend, c);
    // a "game" window (scan materialised): merge copies exactly the dirty rect, opaque
    soft::Image win;
    win.resize(64, 32);
    soft::clear(win, soft::Color{0.2f, 0.6f, 0.9f, 1});
    const Box d = p.dirty();
    p.merge_into(win);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            const bool in = x >= d.x0 && x < d.x1 && y >= d.y0 && y < d.y1;
            const uint8_t* w = win.at(x, y);
            if (in) {
                require(std::memcmp(w, ref.at(x, y), 3) == 0, "inside: the badge over black");
            } else {
                require(w[0] == soft::to8(0.2f) && w[2] == soft::to8(0.9f), "outside: the game untouched");
            }
        }
    require(!p.active(), "merge resets");
    // after reset the canvas is black again (no ghost of the last badge next frame)
    require(p.admit(64, 32, Box{0, 0, 64, 32}), "small window: whole window fits the cap");
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            const uint8_t* q = p.canvas().at(x, y);
            require(q[0] == 0 && q[1] == 0 && q[2] == 0 && q[3] == 255, "black after reset");
        }
}

void test_resize_resets() {
    Patch p;
    require(p.admit(64, 32, Box{1, 1, 5, 5}), "admit");
    require(p.admit(128, 64, Box{2, 2, 3, 3}), "new window size");
    require(p.dirty().x0 == 2 && p.dirty().x1 == 3, "old dirty dropped on resize");
}
}  // namespace

int main() {
    test_env();
    test_bounds();
    test_badge_fits_card_does_not();
    test_draw_pack_merge_reset();
    test_resize_resets();
    std::puts("nx_badge_patch_test ok");
    return 0;
}

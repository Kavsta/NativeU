// NWIIU_WINDOW_* parsing and window geometry (window_placement.h). Pure
// functions, no display needed.
#undef NDEBUG
#include "runtime/window_placement.h"
#include "test_support.h"

using namespace nwii::runtime::window_placement;

int main() {
    test::require(!parse(nullptr, nullptr, nullptr, nullptr), "no env = no placement");
    test::require(!parse("", "", "0", nullptr), "empty/0 = no placement");

    auto s = parse("builtin:tl", "30", nullptr, nullptr);
    test::require(s && s->screen == "builtin" && s->corner == Corner::top_left && s->percent == 30,
                  "builtin:tl 30%");
    s = parse("main", nullptr, nullptr, "1");
    test::require(s && s->screen == "main" && s->corner == Corner::center && s->percent == 33 &&
                      s->on_top,
                  "screen without corner = center, default 33%");
    s = parse("1:br", "500", "1", nullptr);
    test::require(s && s->screen == "1" && s->corner == Corner::bottom_right && s->percent == 33 &&
                      s->fullscreen,
                  "index screen, bad percent ignored, fullscreen");
    s = parse(nullptr, "25", nullptr, nullptr);
    test::require(s && s->screen == "main" && s->corner == Corner::top_left && s->percent == 25,
                  "percent alone = main top-left");

    // 1512x949 usable laptop panel (menu bar at y=33), 30%, 16:9 source.
    const Rect usable{0, 33, 1512, 949};
    Rect r = compute(usable, 30, Corner::top_left, 1280, 720);
    test::require(r.w == 453 && r.h == 254 && r.x == 0 && r.y == 33 + 28, "top-left 30%");
    r = compute(usable, 30, Corner::bottom_right, 1280, 720);
    test::require(r.x == 1512 - 453 && r.y == 33 + 949 - 254, "bottom-right");
    r = compute(usable, 30, Corner::center, 1280, 720);
    test::require(r.x == (1512 - 453) / 2 && r.y == 33 + (949 - 254) / 2, "center");
    // tall-limited: wide screen, height bound wins, aspect kept
    r = compute({0, 0, 3000, 600}, 50, Corner::top_left, 1280, 720);
    test::require(r.h == 300 && r.w == 533, "height-bound keeps 16:9");
    // minimum size
    r = compute(usable, 1, Corner::top_left, 1280, 720);
    test::require(r.w == 320 && r.h == 180, "minimum 320x180");
    return 0;
}

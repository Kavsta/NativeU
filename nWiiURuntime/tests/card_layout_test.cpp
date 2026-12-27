// bootimg: the compile card is centred on the window with and without a boot picture (it must not sit low on it).
#include "runtime/card_layout.h"

#include <cmath>
#include <cstdio>

using namespace nwii::runtime::progress;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static void check_size(float W, float H) {
    for (bool bg : {false, true}) {
        const CardLayout l = card_layout(W, H, bg);
        CHECK(l.cx == W / 2);
        CHECK(l.cy == H / 2);
        CHECK(std::fabs((l.panel.x + l.panel.w / 2) - W / 2) < 0.01f);
        // panel block centre within 3 scale units of the window centre, never pushed low
        CHECK(std::fabs((l.panel.y + l.panel.h / 2) - H / 2) <= 3.0f * l.scale + 0.01f);
        CHECK(l.panel.y > 0 && l.panel.y + l.panel.h < H);
        CHECK(l.panel.w <= W * 0.62f + 0.01f);
    }
    // identical layout with and without the boot picture
    const CardLayout a = card_layout(W, H, false), b = card_layout(W, H, true);
    CHECK(a.cx == b.cx && a.cy == b.cy && a.scale == b.scale);
    CHECK(a.panel.x == b.panel.x && a.panel.y == b.panel.y && a.panel.w == b.panel.w && a.panel.h == b.panel.h);
    CHECK(card_anchor_y(H, true) == card_anchor_y(H, false));
}

int main() {
    check_size(1280, 720);
    check_size(1920, 1080);
    check_size(1280, 800);
    CHECK(card_layout(1280, 720, true).scale == 2.0f);
    CHECK(card_layout(1920, 1080, true).scale == 3.0f);
    if (g_fail == 0) std::printf("card_layout_test OK\n");
    return g_fail == 0 ? 0 : 1;
}

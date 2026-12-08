#include "runtime/sdl_present_geometry.h"
#include "test_support.h"

#include <cmath>

static void require_rect(SDL_FRect actual, SDL_FRect expected, const char* message) {
    const auto near = [](float a, float b) { return std::abs(a - b) < 0.01f; };
    test::require(near(actual.x, expected.x) && near(actual.y, expected.y) &&
                  near(actual.w, expected.w) && near(actual.h, expected.h), message);
}

int main() {
    using nwii::runtime::present_geometry::tv;
    require_rect(tv(1920, 1080), {0, 0, 1920, 1080}, "16:9 fills the drawable");
    require_rect(tv(1440, 900), {0, 45, 1440, 810}, "16:10 centers the picture vertically");
    require_rect(tv(3024, 1898), {0, 98.5f, 3024, 1701}, "Retina fullscreen preserves 16:9");
    require_rect(tv(2560, 1080), {320, 0, 1920, 1080}, "Ultrawide centers the picture horizontally");
    require_rect(tv(0, 900), {}, "Empty drawable produces an empty picture");
}

// Window title formatting: "NativeU - <Game>" prefix rules and the fps/ms suffix.
#include "runtime/window_title.h"
#include "test_support.h"

namespace {
using namespace nwii::runtime;

void test_base() {
    test::require(wintitle::base(nullptr) == "NativeU", "unset -> NativeU");
    test::require(wintitle::base("") == "NativeU", "empty -> NativeU");
    test::require(wintitle::base("Yoshi's Woolly World") == "NativeU - Yoshi's Woolly World",
                  "bare game name gets prefix");
    test::require(wintitle::base("NativeU - Paper Mario: Color Splash") ==
                      "NativeU - Paper Mario: Color Splash",
                  "already prefixed is kept");
    test::require(wintitle::base("NativeU") == "NativeU", "bare prefix kept");
    test::require(wintitle::base("NativeUnit") == "NativeU - NativeUnit", "prefix needs separator");
}

void test_fps() {
    const std::string b = wintitle::base("Mario Party 10");
    test::require(wintitle::with_fps(b, 60.0, 7) ==
                      "NativeU - Mario Party 10 | 60.0 fps | 16.7 ms | swap 7",
                  "fps suffix");
    test::require(wintitle::with_fps(b, 0.0, 1) == "NativeU - Mario Party 10 | 0.0 fps | 0.0 ms | swap 1",
                  "zero fps no divide");
    test::require(wintitle::with_fps(b, 60.0, 7, false) == b, "fps off = plain title");
}
}  // namespace

int main() {
    test_base();
    test_fps();
    return 0;
}

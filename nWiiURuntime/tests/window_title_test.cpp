#include "runtime/window_title.h"
#include <cstdio>
#include <cstring>
int main() {
    using nwii::runtime::window_title_or_default;
    if (std::strcmp(window_title_or_default(nullptr), "NativeU") != 0) { std::puts("default"); return 1; }
    if (std::strcmp(window_title_or_default("X"), "X") != 0) { std::puts("override"); return 1; }
    std::puts("window_title_test ok");
    return 0;
}

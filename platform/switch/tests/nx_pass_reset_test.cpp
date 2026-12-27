// kavintake: NWIIU_NX_STENCIL_RESET word (nx/pass_reset.h). Synthetic values only.
#undef NDEBUG
#include "nx/pass_reset.h"

#include <cstdio>
#include <cstdlib>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::passreset;
    require(!parse(nullptr), "unset = off");
    require(!parse(""), "empty = off");
    require(!parse("0"), "0 = off");
    require(!parse("10"), "10 = off");
    require(parse("1"), "1 = on");
    require(stencil_ref_at_pass_start(0x80, false) == 0x80, "off: previous pass reference kept (best24 behaviour)");
    require(stencil_ref_at_pass_start(0x80, true) == 0, "on: fresh pass starts at 0");
    require(stencil_ref_at_pass_start(0, true) == 0, "on: zero stays zero");
    std::puts("nx_pass_reset_test OK");
    return 0;
}

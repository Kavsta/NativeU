// nxpic: NWIIU_NX_BC_FORMATS parsing + the allowed() rule (nx/bc_mask.h), synthetic values.
#undef NDEBUG
#include "nx/bc_mask.h"

#include <cstdio>
#include <cstdlib>

using namespace nwii::nx::bcmask;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

int main() {
    require(parse(nullptr) == kAll && parse("") == kAll, "unset/empty -> all");
    require(parse("x") == kAll && parse("12z") == kAll, "junk -> all");
    require(parse("0") == 0, "0 -> none");
    require(parse("0x18") == (kBc4 | kBc5), "hex");
    require(parse("5") == (kBc1 | kBc3), "decimal");
    require(parse("0xFFFF") == kAll, "extra bits dropped");
    require(allowed(0, 0), "non-BC always allowed");
    require(allowed(kBc1 | kBc3, kBc3) && !allowed(kBc1 | kBc3, kBc4), "per format");
    std::printf("nx_bc_mask_test: PASS\n");
    return 0;
}

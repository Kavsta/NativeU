// nxdrawfast: nx/state_shadow.h (NWIIU_NX_STATE_REUSE) on synthetic state blocks.
#undef NDEBUG
#include "nx/state_shadow.h"

#include <cstdio>
#include <cstdlib>

using namespace nwii::nx::stateshadow;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

struct RasterS { uint32_t a, b; };
struct BlendS { uint8_t x[16]; };

int main() {
    require(!parse(nullptr) && !parse("0") && parse("1"), "word");
    Shadow s;
    RasterS r1{1, 2}, r2{1, 3};
    require(s.update(kRaster, &r1, sizeof r1), "first bind emits");
    require(!s.update(kRaster, &r1, sizeof r1), "same bytes skip");
    RasterS r1b = r1;  // another pipeline object with equal bytes
    require(!s.update(kRaster, &r1b, sizeof r1b), "equal bytes from another object skip");
    require(s.update(kRaster, &r2, sizeof r2), "changed bytes emit");
    require(!s.update(kRaster, &r2, sizeof r2), "new value is the bound one");
    require(s.skips[kRaster] == 3 && s.binds[kRaster] == 2, "counters");
    {  // slots are independent; size change emits
        BlendS b{};
        require(s.update(kBlend, &b, 8), "blend first");
        require(s.update(kBlend, &b, 16), "more targets = emit");
        require(!s.update(kBlend, &b, 16), "same targets skip");
        require(!s.update(kRaster, &r2, sizeof r2), "raster untouched by blend");
    }
    {  // forget one slot (another writer, e.g. hw alpha colour state), reset all (pass begin)
        uint32_t c = 7;
        require(s.update(kColor, &c, 4), "color first");
        s.forget(kColor);
        require(!s.valid(kColor) && s.update(kColor, &c, 4), "forgotten slot emits again");
        s.reset();
        for (int i = 0; i < kSlots; ++i) require(!s.valid(Slot(i)), "reset clears every slot");
        require(s.update(kRaster, &r2, sizeof r2), "after reset the same value emits");
    }
    {  // shader pair as pointer bytes
        const void* pair1[2] = {&r1, &r2};
        const void* pair2[2] = {&r1, &r1};
        require(s.update(kShaders, pair1, sizeof pair1) && !s.update(kShaders, pair1, sizeof pair1), "shader pair");
        require(s.update(kShaders, pair2, sizeof pair2), "fragment changed");
    }
    {  // zero-length block (no vertex attributes) is a value too
        require(s.update(kVtxAttrib, nullptr, 0) && !s.update(kVtxAttrib, nullptr, 0), "empty block");
    }
    require(s.total_skips() > 0 && s.total_binds() > s.total_skips(), "totals");
    std::puts("nx_state_shadow_test: ok");
    return 0;
}

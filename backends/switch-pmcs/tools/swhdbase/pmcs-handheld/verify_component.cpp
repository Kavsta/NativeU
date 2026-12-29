#include "latte_components.h"
#include "runtime/gx2_format.h"
#include <cassert>
#include <cstdio>
int main() {
    unsigned n=0;
    for (unsigned fmt=0; fmt!=4096; ++fmt)
        for (unsigned sel=0; sel!=8; ++sel) {
            assert(gfxdk::sampled_component(fmt,sel,false,true)==nwii::runtime::comp_sel_replicate(fmt&63,sel,1));
            assert(gfxdk::sampled_component(fmt,sel,true,true)==sel);
            assert(gfxdk::sampled_component(fmt,sel,false,false)==sel);
            n+=3;
        }
    std::printf("%u component checks passed\n",n);
}

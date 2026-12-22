// nxcount: dk command counters (pure part).
#undef NDEBUG
#include "nx/dk_count.h"

#include <cstdio>
#include <cstdlib>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::dkcount;
    auto& c = counters();
    cmd(); cmd(); cmd();
    uniform_push(256); uniform_push(64);
    ubo_bind(); pipeline_skip(); pipeline_skip();
    require(c.cmds == 3 && c.uniform_bytes == 320 && c.uniform_pushes == 2 && c.ubo_binds == 1 && c.pipeline_skips == 2,
            "counts");
    require(per_draw(320, 4) == 80.0, "per draw");
    require(per_draw(320, 0) == 0.0, "no draws");
    return 0;
}

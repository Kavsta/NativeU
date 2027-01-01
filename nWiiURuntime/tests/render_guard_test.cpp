// asa-popup-1231: runtime/render_guard.h (a GX2 event never takes the process down). The renderer side of the same
// fix (a 0-sized colour buffer drawn and cleared through the real Gx2Runtime + WiiURenderer: RENDER-SKIP, no abort,
// the next frames draw) is renderer_fake_gpu_badcb_test.
#include "runtime/render_guard.h"
#include "test_support.h"

#include <string>

namespace {
using namespace nwii::runtime::renderguard;

void test_max_side() {
    test::require(max_side(16384) == 16384 && max_side(8192) == 8192 && max_side(1) == 1, "reported sides kept");
    test::require(max_side(0) == kDefaultMaxSide && max_side(-1) == kDefaultMaxSide, "unknown = 16384");
    test::require(max_side((int64_t{1} << 20) + 1) == kDefaultMaxSide && max_side(int64_t{1} << 20) == (1u << 20),
                  "an absurd report is not trusted");
}

void test_target_size_ok() {
    test::require(target_size_ok(1, 1, 16384) && target_size_ok(1280, 720, 16384) &&
                      target_size_ok(16384, 16384, 16384),
                  "1..max on both sides");
    test::require(!target_size_ok(0, 720, 16384) && !target_size_ok(1280, 0, 16384) && !target_size_ok(0, 0, 16384),
                  "an empty side is refused");
    test::require(!target_size_ok(16385, 16, 16384) && !target_size_ok(16, 16385, 16384) &&
                      !target_size_ok(0xFFFFFFFFu, 1, 16384),
                  "a side over the renderer's limit is refused");
    test::require(target_size_ok(8192, 8192, 8192) && !target_size_ok(8193, 8192, 8192), "the limit is inclusive");
}

void test_target_failure() {
    const std::string a = target_failure(0, 720, 0x1A, 0x28000000, 0x10001000, "Texture dimensions can't be 0");
    test::require(a == "SDL GX2 color target 0x720 fmt=1A image=28000000 desc=10001000: Texture dimensions can't be 0",
                  "size, format, image, descriptor and SDL's reason");
    test::require(target_failure(1, 2, 3, 4, 5, nullptr).ends_with(": (no reason given)") &&
                      target_failure(1, 2, 3, 4, 5, "").ends_with(": (no reason given)"),
                  "an empty reason is named");
}

void test_skip_counter() {
    SkipCounter c;
    int logged = 0;
    for (int i = 1; i <= 5000; ++i) {
        const bool log = c.note();
        test::require(c.skipped == uint64_t(i), "every skip counted");
        test::require(log == (i <= 16 || i % 1024 == 0), "first 16, then every 1024th");
        logged += log;
    }
    test::require(logged == 16 + 4, "5000 skips = 20 lines");
}
}  // namespace

int main() {
    test_max_side();
    test_target_size_ok();
    test_target_failure();
    test_skip_counter();
    std::puts("render_guard_test ok");
    return 0;
}

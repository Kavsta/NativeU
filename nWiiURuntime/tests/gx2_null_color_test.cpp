// asa-mac-popup2-1231: runtime/gx2_null_color.h (a bound GX2ColorBuffer with no memory is no colour target).
// The renderer side (ASA's null buffer drawn next to a depth buffer through the real Gx2Runtime + WiiURenderer: no
// target from its words, the draw at the depth buffer's size) is renderer_fake_gpu_badcb_test.
#include "runtime/gx2_null_color.h"
#include "test_support.h"

namespace {
using namespace nwii::runtime::nullcb;

void test_is_null() {
    test::require(!is_null(0xF4000000u, 1280, 720, 0x1A) && !is_null(0x10000000u, 1, 1, 0x81A) &&
                      !is_null(0x10000000u, 16, 16, 0x0FFF),
                  "a real surface: image, size, a 12-bit format word");
    test::require(is_null(0, 1280, 720, 0x1A), "no image (ASA: imagePtr 0, CB_COLOR0_BASE 0)");
    test::require(is_null(0xF4000000u, 0, 720, 0x1A) && is_null(0xF4000000u, 1280, 0, 0x1A), "no size");
    test::require(is_null(0xF4000000u, 64, 64, 0x3F800000u) && is_null(0xF4000000u, 64, 64, 0x3EB7FFA1u) &&
                      is_null(0xF4000000u, 64, 64, 0x1000u),
                  "a format word that is no GX2SurfaceFormat (ASA: 1.0f, 0.36f)");
    test::require(is_null(0, 0, 0, 0x3F800000u), "ASA's words at the crash: 0x0 fmt=3F800000 image=0");
}

void test_null_surface_shape() {
    test::require(kWidth == 1 && kHeight == 1 && kFormat == 0x1A, "one 1x1 RGBA8 key for every null buffer");
    test::require(!is_null(0x10000000u, kWidth, kHeight, kFormat), "its size and format are a real surface's");
}

void test_log_policy() {
    test::require(log_this(1, true, 0) && log_this(7, true, kFreshLines - 1), "new words: logged");
    test::require(!log_this(8, true, kFreshLines), "new words past the cap: quiet");
    test::require(!log_this(2, false, 0) && !log_this(4095, false, 0), "the same words again: quiet");
    test::require(log_this(4096, false, 0) && log_this(8192, false, 99) && !log_this(4097, false, 0),
                  "every 4096th read is logged");
    const uint64_t a = signature(0x118F7468u, 0, 64, 64, 0x3F800000u);
    test::require(a == signature(0x118F7468u, 0, 64, 64, 0x3F800000u), "same words, same signature");
    test::require(a != signature(0x118F7469u, 0, 64, 64, 0x3F800000u) && a != signature(0x118F7468u, 1, 64, 64, 0x3F800000u) &&
                      a != signature(0x118F7468u, 0, 65, 64, 0x3F800000u) && a != signature(0x118F7468u, 0, 64, 65, 0x3F800000u) &&
                      a != signature(0x118F7468u, 0, 64, 64, 0x3EB7FFA1u),
                  "each word changes the signature");
}
}  // namespace

int main() {
    test_is_null();
    test_null_surface_shape();
    test_log_policy();
    std::printf("gx2_null_color_test: ok\n");
    return 0;
}

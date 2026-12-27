// best7x NWIIU_NX_GPU_TEST_MHZ parsing and clamping.
#undef NDEBUG
#include "nx/gpu_test_clock.h"

#include <cstdio>

using namespace nwii::nx::gputest;
static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    CHECK(parse_mhz(nullptr) == 0);
    CHECK(parse_mhz("") == 0);
    CHECK(parse_mhz("0") == 0);
    CHECK(parse_mhz("off") == 0);
    CHECK(parse_mhz("-5") == 0);
    CHECK(parse_mhz("768x") == 0);
    CHECK(parse_mhz("768") == 768);
    CHECK(parse_mhz("460") == 460);
    CHECK(parse_mhz("921") == 768);   // no overclock
    CHECK(parse_mhz("99999999999") == 768);
    CHECK(parse_mhz("10") == 76);
    CHECK(parse_mhz("768\n") == 768);
    CHECK(to_hz(768) == 768000000u);
    if (g_failures) { std::fprintf(stderr, "nx_gpu_test_clock_test: %d failures\n", g_failures); return 1; }
    std::puts("nx_gpu_test_clock_test ok");
    return 0;
}

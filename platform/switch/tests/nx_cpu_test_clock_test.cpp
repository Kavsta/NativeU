// nxcpuclk NWIIU_NX_CPU_TEST_MHZ: parsing, snapping, clamping, precedence.
#undef NDEBUG
#include "nx/cpu_test_clock.h"

#include <cstdio>
#include <initializer_list>

using namespace nwii::nx::cputest;
static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    // off
    CHECK(parse_mhz(nullptr) == 0);
    CHECK(parse_mhz("") == 0);
    CHECK(parse_mhz("0") == 0);
    CHECK(parse_mhz("off") == 0);
    CHECK(parse_mhz("-5") == 0);
    CHECK(parse_mhz("1326x") == 0);
    // valid Erista steps
    for (uint32_t r : {1020u, 1224u, 1326u, 1428u, 1581u, 1785u}) {
        char b[16];
        std::snprintf(b, sizeof b, "%u", static_cast<unsigned>(r));
        CHECK(parse_mhz(b) == r);
    }
    CHECK(parse_mhz("1326\n") == 1326);
    // snap to the nearest step
    CHECK(parse_mhz("1300") == 1326);
    CHECK(parse_mhz("1250") == 1224);
    CHECK(parse_mhz("1275") == 1224);  // tie: the lower step
    CHECK(parse_mhz("1683") == 1581);  // tie, not in the list
    CHECK(parse_mhz("1700") == 1785);
    // clamp
    CHECK(parse_mhz("1") == 1020);
    CHECK(parse_mhz("2091") == 1785);
    CHECK(parse_mhz("99999999999999999999") == 1785);
    CHECK(to_hz(1326) == 1326000000u);
    // precedence: the test word wins over NWIIU_NX_CPU_MHZ (both in Hz / MHz)
    CHECK(plain_word_mhz_hz(0, 1785000000u) == 1785000000u);
    CHECK(plain_word_mhz_hz(1326, 1785000000u) == 0);
    // load boost: may only raise the test clock
    CHECK(!needs_set(1326000000u, 1326000000u, false));
    CHECK(needs_set(1020000000u, 1326000000u, false));
    CHECK(needs_set(1785000000u, 1326000000u, false));
    CHECK(!needs_set(1785000000u, 1326000000u, true));
    CHECK(needs_set(1020000000u, 1326000000u, true));
    if (g_failures) { std::fprintf(stderr, "nx_cpu_test_clock_test: %d failures\n", g_failures); return 1; }
    std::puts("nx_cpu_test_clock_test ok");
    return 0;
}

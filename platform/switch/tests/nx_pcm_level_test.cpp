// best7 nxpcm: peak / loud-buffer counting on synthetic PCM.
#undef NDEBUG
#include "nx/pcm_level.h"

#include <cstdio>
#include <vector>

using namespace nwii::nx::pcm;
static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    std::vector<int16_t> zero(2048, 0), quiet(2048, 3), loud(2048, 0), neg(2048, 0);
    loud[700] = 9000;
    neg[5] = -32768;
    CHECK(peak_abs(zero.data(), zero.size()) == 0);
    CHECK(peak_abs(quiet.data(), quiet.size()) == 3);
    CHECK(peak_abs(loud.data(), loud.size()) == 9000);
    CHECK(peak_abs(neg.data(), neg.size()) == 32768);  // INT16_MIN does not overflow
    Level l;
    l.add(zero.data(), zero.size());
    l.add(quiet.data(), quiet.size());
    CHECK(l.buffers == 2 && l.loud == 0 && l.take_peak() == 3);
    l.add(loud.data(), loud.size());
    l.add(zero.data(), zero.size());
    CHECK(l.buffers == 4 && l.loud == 1);
    CHECK(l.take_peak() == 9000 && l.take_peak() == 0);
    if (g_failures) { std::fprintf(stderr, "nx_pcm_level_test: %d failures\n", g_failures); return 1; }
    std::puts("nx_pcm_level_test ok");
    return 0;
}

// plantfix: NWIIU_PIPELINE_KEY_LOG pure logic (synthetic keys only, no GPU, no game data).
#include "runtime/pipeline_key_log.h"
#include "test_support.h"

#include <string>

namespace {
using namespace nwii::runtime::pkeylog;

Key k(uint32_t vs, uint32_t ps, uint64_t fmt, uint64_t raster, uint32_t masks = 0, uint32_t mrt0 = 0) {
    Key key;
    key.vs = vs;
    key.ps = ps;
    key.blend = 0xa0010504;
    key.fmt = fmt;
    key.raster = raster;
    key.masks = masks;
    key.mrt[0] = mrt0;
    return key;
}

void test_env() {
    test::require(!enabled_from(nullptr) && !enabled_from("") && !enabled_from("0"), "off by default");
    test::require(enabled_from("1"), "1 = on");
}

void test_diff_fields() {
    test::require(diff_fields(k(1, 2, 3, 4), k(1, 2, 3, 4)).empty(), "equal keys: no diff");
    test::require(diff_fields(k(1, 2, 3, 4), k(1, 2, 3, 5)) == "raster", "raster only");
    test::require(diff_fields(k(1, 2, 3, 4), k(1, 2, 9, 4)) == "fmt", "fmt only");
    test::require(diff_fields(k(1, 2, 3, 4, 1), k(1, 2, 3, 4, 2, 7)) == "masks,mrt", "masks + mrt");
    test::require(diff_fields(k(1, 2, 3, 4), k(1, 7, 3, 4)) == "shaders", "other shaders");
}

void test_live_against_known() {
    Log log(8);
    test::require(log.note(k(1, 2, 3, 4), false).empty(), "prewarm keys are recorded, not printed");
    test::require(log.note(k(1, 2, 3, 4), true).empty(), "a known key is not a new variant");
    const std::string line = log.note(k(1, 2, 3, 0x14), true);
    test::require(line.find("PIPELINE-KEY live") == 0, "live line");
    test::require(line.find("diff=raster") != std::string::npos, "nearest differs in raster");
    test::require(line.find("rx=0000000000000010") != std::string::npos, "raster xor bits shown");
    const std::string fresh = log.note(k(5, 6, 3, 4), true);
    test::require(fresh.find("diff=new_shaders") != std::string::npos, "no same-shader key known");
    // nearest = fewest differing fields
    log.note(k(9, 9, 7, 8, 1), false);  // 2 fields away
    log.note(k(9, 9, 3, 7, 0), false);
    const std::string near = log.note(k(9, 9, 3, 7, 1), true);
    test::require(near.find("diff=masks") != std::string::npos, "nearest of two picked");
    const std::string sum = log.summary();
    test::require(sum.find("live=3") != std::string::npos && sum.find("raster=1") != std::string::npos &&
                      sum.find("new_shaders=1") != std::string::npos && sum.find("masks=1") != std::string::npos,
                  "summary counts: " + sum);
}

void test_line_cap() {
    Log log(2);
    int lines = 0;
    for (uint32_t i = 0; i < 10; ++i) lines += log.note(k(i, i, 0, 0), true).empty() ? 0 : 1;
    test::require(lines == 2, "at most cap lines");
    test::require(log.summary().find("live=10") != std::string::npos, "but every live key counted");
}
}  // namespace

int main() {
    test_env();
    test_diff_fields();
    test_live_against_known();
    test_line_cap();
    std::puts("pipeline_key_log_test ok");
    return 0;
}

#include "runtime/pipeline_use_log.h"
#include "test_support.h"

namespace {
using namespace nwii::runtime::pipeuse;

Key K(uint32_t lo, uint32_t hi, uint32_t blend) {
    return Key{lo, hi, blend, 0x1122334455667788ull, 0x8000000000000001ull, 3u,
               {1, 2, 3, 4, 5, 6, 7}};
}

void test_once_per_key() {
    UseLog log;
    test::require(log.note(K(1, 2, 3)), "first sight is new");
    test::require(!log.note(K(1, 2, 3)), "second sight is not");
    test::require(log.note(K(1, 2, 4)), "other blend word is a different pipeline");
    test::require(log.size() == 2, "two distinct");
}

void test_line_layout() {
    const auto line = format_line(K(0xAABBCCDD, 0x11223344, 0x55));
    test::require(line ==
                            "PIPELINE-USED hash=11223344aabbccdd blend=00000055 "
                            "fmt=1122334455667788 raster=8000000000000001 mrt=00000003 "
                            "b=00000001000000020000000300000004000000050000000600000007",
                        "line carries the record fields in list order");
}

void test_env_parse() {
    test::require(!env_enabled(nullptr) && !env_enabled("") && !env_enabled("0"), "off");
    test::require(env_enabled("1") && env_enabled("yes"), "on");
}
}  // namespace

int main() {
    test_once_per_key();
    test_line_layout();
    test_env_parse();
    return 0;
}

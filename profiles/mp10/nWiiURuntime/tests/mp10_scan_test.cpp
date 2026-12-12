#include "runtime/mp10_scan.h"
#include "test_support.h"

#include <algorithm>
#include <vector>

int main() {
    using namespace nwii::runtime;
    for (auto transfer : {ScanTransfer::none, ScanTransfer::encode, ScanTransfer::decode}) {
        for (size_t count : {0, 1, 15, 16, 17, 255, 256, 259, 854, 1280, 854 * 480 + 3, 1280 * 720}) {
            std::vector<uint8_t> src(count * 4 + 2);
            for (size_t i = 0; i < count; ++i) {
                for (size_t c = 0; c < 4; ++c)
                    src[1 + i * 4 + c] = static_cast<uint8_t>(i * 73 + c * 47);
            }
            const auto original = src;
            auto expected = src;
            scan_convert_rgba8(transfer, expected.data() + 1, count);
            std::vector<uint8_t> dst(src.size());
            stage_scan(transfer, src.data() + 1, dst.data() + 1, count);
            test::require(dst == expected && src == original, "exact staged scan and guard bytes");
        }
    }
}

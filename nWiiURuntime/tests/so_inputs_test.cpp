// sopack: NWSI stream-out input container (runtime/so_inputs.h). Synthetic data.
#include "runtime/so_inputs.h"
#include "test_support.h"

#include <cstdio>

namespace {
using namespace nwii::runtime;

soinputs::Entry entry(uint8_t seed, size_t regs, size_t vs, size_t fs) {
    soinputs::Entry e;
    for (size_t i = 0; i < regs; ++i) e.vs_regs.push_back(0x01000000u * seed + static_cast<uint32_t>(i));
    for (size_t i = 0; i < vs; ++i) e.vs.push_back(static_cast<uint8_t>(seed + i));
    for (size_t i = 0; i < fs; ++i) e.fs.push_back(static_cast<uint8_t>(seed * 3 + i));
    return e;
}

void test_round_trip() {
    const std::vector<soinputs::Entry> in{entry(1, 52, 64, 32), entry(2, 52, 8, 0), entry(3, 0, 0, 0)};
    const auto bytes = soinputs::write(in);
    const auto out = soinputs::read(bytes);
    test::require(out.has_value() && *out == in, "round trip keeps every entry exactly (regs, vs, fetch)");
    test::require(bytes[0] == 'N' && bytes[1] == 'W' && bytes[2] == 'S' && bytes[3] == 'I', "magic NWSI");
    const auto empty = soinputs::read(soinputs::write({}));
    test::require(empty.has_value() && empty->empty(), "empty container reads as zero entries");
}

void test_damage() {
    const std::vector<soinputs::Entry> in{entry(1, 52, 64, 32), entry(2, 52, 16, 8)};
    const auto bytes = soinputs::write(in);
    for (size_t cut = 0; cut < bytes.size(); ++cut) {
        const auto r = soinputs::read(std::span<const uint8_t>(bytes).first(cut));
        test::require(!r.has_value(), "every truncation is rejected (no partial read)");
    }
    auto extra = bytes;
    extra.push_back(0);
    test::require(!soinputs::read(extra).has_value(), "trailing bytes rejected");
    auto bad = bytes;
    bad[4] = 2;
    test::require(!soinputs::read(bad).has_value(), "unknown version rejected");
    bad = bytes;
    bad[0] = 'X';
    test::require(!soinputs::read(bad).has_value(), "bad magic rejected");
    bad = bytes;
    bad[12] = 0xFF;  // first entry's register count
    bad[13] = 0xFF;
    test::require(!soinputs::read(bad).has_value(), "absurd register count rejected");
    bad = bytes;
    bad[8] = 9;  // count larger than the entries present
    test::require(!soinputs::read(bad).has_value(), "count beyond the data rejected");
}
}  // namespace

int main() {
    test_round_trip();
    test_damage();
    std::printf("so_inputs_test: ok\n");
    return 0;
}

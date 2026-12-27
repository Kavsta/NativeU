// pmnx2: dmae_copy_bulk equals the DMAECopyMem word loop (all three endian modes, page straddles, chunk boundaries),
// declines overlaps and leaves the destination untouched.
#include "runtime/dmae_copy.h"
#include "test_support.h"

#include <cstdint>
#include <vector>

namespace {
using nwii::runtime::GmemMode;
using nwii::runtime::GuestMemory;
constexpr uint32_t kBase = 0x10000000;
constexpr uint32_t kSize = 0x60000;

GuestMemory make() {
    GuestMemory m(GmemMode::legacy);
    m.map(kBase, kSize, {true, true, false});
    for (uint32_t i = 0; i < kSize; ++i) m.write8(kBase + i, static_cast<uint8_t>(i * 7 + (i >> 8) * 3 + 1), 0);
    return m;
}

uint32_t ref_word(GuestMemory& m, uint32_t a, uint32_t endian) {
    uint32_t v = m.read32(a, 0);
    if (endian == 2) v = __builtin_bswap32(v);
    else if (endian == 1) v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
    return v;
}

void test_matches_word_loop() {
    for (uint32_t endian = 0; endian < 3; ++endian) {
        GuestMemory m = make();
        const uint32_t src = kBase + 0x0FF8, dst = kBase + 0x30010, words = 0x6007;  // > one 64 KiB chunk, odd page offsets
        std::vector<uint32_t> want(words);
        for (uint32_t i = 0; i < words; ++i) want[i] = ref_word(m, src + i * 4, endian);
        test::require(nwii::runtime::dmae_copy_bulk(m, dst, src, words, endian, 0), "bulk copy accepted");
        for (uint32_t i = 0; i < words; ++i)
            test::require(m.read32(dst + i * 4, 0) == want[i], "word equals the word loop");
    }
}

void test_overlap_declines() {
    GuestMemory m = make();
    const uint32_t before = m.read32(kBase + 0x104, 0);
    test::require(!nwii::runtime::dmae_copy_bulk(m, kBase + 0x104, kBase + 0x100, 256, 0, 0), "overlap: declined");
    test::require(m.read32(kBase + 0x104, 0) == before, "overlap: nothing written");
}
}  // namespace

int main() {
    test_matches_word_loop();
    test_overlap_declines();
    return 0;
}

#include "runtime/gx2_bcn.h"
#include "runtime/latte_tiling.h"
#include "runtime/mp10_texture.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace {

void check_linear_rgba8(uint32_t width, uint32_t height, uint32_t pitch,
                        bool bgra) {
    using namespace nwii::runtime;
    const size_t source_size = (size_t{height - 1} * pitch + width) * 4;
    std::vector<uint8_t> input(source_size + 2);
    for (size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<uint8_t>(i * 53 + i / 7);
    }
    const auto original = input;
    const auto source = std::span<const uint8_t>{input}.subspan(1, source_size);
    std::vector<uint8_t> result(size_t{width} * height * 4 + 2, 0xCC);
    const auto pixels = std::span<uint8_t>{result}.subspan(1, result.size() - 2);
    auto expected = result;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t offset = latte::tiled_offset(x, y, pitch, 1, 0, 4);
            const size_t out = (size_t{y} * width + x) * 4 + 1;
            expected[out] = source[offset + (bgra ? 2 : 0)];
            expected[out + 1] = source[offset + 1];
            expected[out + 2] = source[offset + (bgra ? 0 : 2)];
            expected[out + 3] = source[offset + 3];
        }
    }
    test::require(mp10_copy_linear_rgba8(source, pixels, width, height, pitch, bgra),
                  "copy visible rows");
    test::require(result == expected && input == original, "preserve texels and guard bytes");

    for (uint32_t map : {0x00010203u, 0x02010003u, 0x0501FF04u}) {
        auto reference = expected;
        auto fast = result;
        component_map_reference(map, reference.data() + 1, pixels.size(), 255);
        component_map_fast(map, fast.data() + 1, pixels.size(), 255);
        test::require(fast == reference, "preserve component map semantics after row copy");
    }

    test::require(!mp10_copy_linear_rgba8(source.first(source.size() - 1), pixels,
                                         width, height, pitch, bgra),
                  "short source requires scalar fallback");
    test::require(!mp10_copy_linear_rgba8(source, pixels.first(pixels.size() - 1),
                                         width, height, pitch, bgra),
                  "short destination requires scalar fallback");
    test::require(result == expected, "invalid spans preserve the destination");
}

template <size_t Bytes>
void check_tiled_blocks() {
    using namespace nwii::runtime;
    std::vector<uint8_t> input(32 * 16 * Bytes);
    for (size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<uint8_t>(i * 17 + i / 13);
    }
    const auto source = std::span<const uint8_t>{input};
    for (const uint32_t mode : {2, 4}) {
        for (const uint32_t swizzle : {0, 0x700}) {
            for (uint32_t by = 0; by < 9; ++by) {
                for (uint32_t bx = 0; bx < 21; ++bx) {
                    const auto offset = latte::tiled_offset(bx, by, 32, mode, swizzle, Bytes);
                    std::array<uint8_t, Bytes> scalar{};
                    for (size_t i = 0; i < Bytes; ++i) {
                        scalar[i] = input[offset + i];
                    }
                    const auto* block = mp10_texture_block<Bytes>(source, offset);
                    test::require(block && std::equal(scalar.begin(), scalar.end(), block),
                                  "raw block bytes match the scalar read at tiled offsets");
                }
            }
        }
    }
    test::require(mp10_texture_block<Bytes>(source, source.size() - Bytes) != nullptr,
                  "last complete block fits");
    test::require(mp10_texture_block<Bytes>(source, source.size() - Bytes + 1) == nullptr &&
                      mp10_texture_block<Bytes>(source, std::numeric_limits<uint32_t>::max()) == nullptr &&
                      mp10_texture_block<Bytes>({}, 0) == nullptr,
                  "short, wrapped, and unavailable blocks require scalar fallback");
}

} // namespace

int main() {
    for (bool bgra : {false, true}) {
        check_linear_rgba8(1, 1, 1, bgra);
        check_linear_rgba8(17, 5, 17, bgra);
        check_linear_rgba8(17, 5, 24, bgra);
    }
    std::vector<uint8_t> data(65536), output(333);
    nwii::runtime::mp10_texture_rows(333, data, [&](uint32_t i) { ++output[i]; });
    test::require(std::all_of(output.begin(), output.end(), [](auto n) { return n == 1; }),
                  "non-divisible row count covered exactly once");
    test::require_throws([&] {
        nwii::runtime::mp10_texture_rows(333, data, [](uint32_t i) {
            if (i == 85 || i == 230) throw std::runtime_error("bad texture row");
        });
    }, "bad texture row", "row failures propagated on calling thread");
    check_tiled_blocks<4>();
    check_tiled_blocks<8>();
    check_tiled_blocks<16>();
}

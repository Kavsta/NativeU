#include "runtime/latte_shader.h"
#include "test_support.h"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace {
std::vector<uint8_t> packet(std::initializer_list<uint32_t> words) {
    std::vector<uint8_t> bytes;
    for (auto w : words) {
        for (unsigned shift = 0; shift < 32; shift += 8) {
            bytes.push_back(static_cast<uint8_t>(w >> shift));
        }
    }
    return bytes;
}
} // namespace

int main() {
    using namespace nwii::runtime;
    constexpr uint32_t export_end = (0x28u << 23) | (1u << 28) |
        (1u << 21) | 0x80000688u;
    const auto vs = packet({3, 0xA0000000, 0x203C, export_end,
                            0, 0, 0x80000000, 0xD00});
    const auto fs = packet({2, 0x81800000, 0, 0x8A000000,
                            0x1C00A001, 0x27961000, 0xA0000, 0});
    // Sample into the coordinate register itself. Preserve Y and place
    // sampled blue, constant zero and constant one in X, Z and W.
    const auto ps = packet({2, 0x80800000, 0, export_end, 0x10,
        0xF0000000 | (2u << 9) | (7u << 12) | (4u << 15) | (5u << 18),
        0x10800000, 0});
    const auto result = translate_latte({{}, vs, {}, ps, fs, false, {}, true});
    const auto& glsl = result.fragment_glsl;
    const auto begin = glsl.find("vec4 texel = map_components(texture(tex0");
    test::require(begin != std::string::npos, "sample before modifying coordinates");
    const auto sample = glsl.substr(begin, glsl.find('}', begin) - begin);
    test::require(sample.find("R[0].x = texel.z;") != std::string::npos &&
                  sample.find("R[0].y =") == std::string::npos &&
                  sample.find("R[0].z = 0.0;") != std::string::npos &&
                  sample.find("R[0].w = 1.0;") != std::string::npos,
                  "respect TEX destination selectors after component mapping");
}

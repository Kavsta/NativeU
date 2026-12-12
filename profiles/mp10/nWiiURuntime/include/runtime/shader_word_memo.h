#pragma once
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace nwii::runtime {
// Cache a segment of the streaming hash, including the preceding hash state.
// A slot collision only causes recomputation. Keep copies, never guest pointers.
struct ShaderWordMemo {
    uint64_t incoming{}, result{};
    uint32_t size{};
    std::vector<uint8_t> regs, program;

    bool matches(uint64_t seed, uint32_t length, std::span<const uint8_t> descriptor,
                 std::span<const uint8_t> code) const {
        return seed == incoming && size == length &&
               std::ranges::equal(descriptor, regs) && std::ranges::equal(code, program);
    }

    void set(uint64_t seed, uint32_t length, std::span<const uint8_t> descriptor,
             std::span<const uint8_t> code, uint64_t hash) {
        regs.assign(descriptor.begin(), descriptor.end());
        program.assign(code.begin(), code.end());
        incoming = seed;
        size = length;
        result = hash;
    }
};
} // namespace nwii::runtime

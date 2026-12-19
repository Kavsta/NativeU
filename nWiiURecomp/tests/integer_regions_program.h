#pragma once

#include <array>
#include <cstdint>

namespace integer_test {
constexpr uint32_t text = 0x02000000;

constexpr uint32_t d(unsigned op, unsigned reg, unsigned base, int offset) {
    return (op << 26) | (reg << 21) | (base << 16) | static_cast<uint16_t>(offset);
}

// Equal bases put the accesses in address order, so moving the inputs
// towards a page boundary can fault each instruction in turn. A lower
// second base makes loads alias preceding stores of different widths.
constexpr std::array words{
    d(36, 3, 1, -4), d(42, 4, 2, 0), d(44, 4, 1, 2), d(40, 5, 2, 4),
    d(38, 6, 1, 6), d(34, 7, 2, 7), d(32, 8, 2, 8), d(32, 9, 1, 12),
};
}

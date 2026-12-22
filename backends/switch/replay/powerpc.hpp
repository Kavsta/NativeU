#pragma once

#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>

namespace nativeu::replay {

// Use only after proving a no-link direct branch or LR transfer with
// the specified BO. Caller owns polling, faults and instruction counts.
template<unsigned BO, unsigned BI, class Cpu>
void branch(Cpu& c, std::uint32_t destination) {
    static_assert((BO == 4 || BO == 12 || BO == 16 || BO == 20) && BI < 32);
    bool taken;
    if constexpr (BO == 16) taken = --c.ctr != 0;
    else if constexpr (BO == 20) taken = true;
    else taken = bool(c.cr[BI / 4] & (8u >> (BI % 4))) == (BO == 12);
    c.pc = taken ? destination & ~3u : c.pc + 4u;
}

// Signedness comes from the guest instruction. XER.SO propagates to CR.
template<unsigned Field, class Cpu, class T>
void compare(Cpu& c, T a, T b) {
    static_assert(Field < 8);
    static_assert(std::is_same_v<T, std::int32_t> || std::is_same_v<T, std::uint32_t>);
    c.cr[Field] = std::uint8_t((a < b ? 8u : a > b ? 4u : 2u) | ((c.xer >> 31) & 1u));
}

// Only for a validated, contiguous, nonaliasing guest span with no
// watchpoint, reservation, translation or budget boundary inside it.
template<bool Load, unsigned First, class Cpu>
bool register_span(Cpu& c, std::span<std::uint8_t> bytes) {
    static_assert(First < 32);
    if (bytes.size() < 4 * (32 - First)) return false;
    for (unsigned i = First; i < 32; ++i) {
        auto* ptr = bytes.data() + 4 * (i - First);
        std::uint32_t word;
        if constexpr (Load) std::memcpy(&word, ptr, 4);
        else word = c.gpr[i];
        if constexpr (std::endian::native == std::endian::little) word = __builtin_bswap32(word);
        if constexpr (Load) c.gpr[i] = word;
        else std::memcpy(ptr, &word, 4);
    }
    return true;
}

} // namespace nativeu::replay

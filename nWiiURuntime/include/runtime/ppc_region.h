#pragma once

#include "runtime/ppc_semantics.h"
#include <bit>
#include <cstdlib>
#include <cstring>
#include <type_traits>

namespace nwii::runtime::ppc::region {

// Sample the runtime override once, outside the individual memory operations.
template<class Context>
inline bool enabled(const Context& cpu) {
    static const bool on = [] {
        const char* value = std::getenv("NWIIU_NATIVE_REGIONS");
        return !value || (value[0] == '1' && !value[1]);
    }();
    if constexpr (requires { cpu.gqr[0]; }) {
        // Quantized formats and nonzero scales use the regular helpers.
        if (cpu.gqr[0] != 0) return false;
    }
    return on;
}

// No typed aliasing or alignment assumptions. The caller owns a checked
// same-page span. All transfers execute in the original guest order.
template<class Word>
inline Word big_endian(Word value) {
    if constexpr (std::endian::native == std::endian::little) {
        if constexpr (sizeof(Word) == 8) return __builtin_bswap64(value);
        else return __builtin_bswap32(value);
    }
    return value;
}

template<class Word>
inline Word read(const uint8_t* p) {
    Word word;
    std::memcpy(&word, p, sizeof word);
    return big_endian(word);
}

template<class Word>
inline void write(uint8_t* p, Word word) {
    word = big_endian(word);
    std::memcpy(p, &word, sizeof word);
}

template<unsigned Op, bool Single>
inline void transfer(CPUContext& cpu, uint32_t reg,
                     std::conditional_t<Op == 50 || Op == 56, const uint8_t*, uint8_t*> p) {
    static_assert(Op == 50 || Op == 54 || Op == 56 || Op == 60);
    auto& f = cpu.fpr[reg];
    if constexpr (Op == 50) {
        f[0] = read<uint64_t>(p);
    } else if constexpr (Op == 54) {
        write(p, f[0]);
    } else if constexpr (Op == 56) {
        const auto load = [](const uint8_t* ptr) {
            return static_cast<double>(std::bit_cast<float>(read<uint32_t>(ptr)));
        };
        f[0] = std::bit_cast<uint64_t>(load(p));
        f[1] = std::bit_cast<uint64_t>(Single ? 1.0 : load(p + 4));
    } else {
        const auto store = [](uint8_t* ptr, uint64_t bits) {
            const float value = static_cast<float>(std::bit_cast<double>(bits));
            write(ptr, std::bit_cast<uint32_t>(value));
        };
        store(p, f[0]);
        if constexpr (!Single) store(p + 4, f[1]);
    }
    cpu.pc += 4;
}

} // namespace nwii::runtime::ppc::region

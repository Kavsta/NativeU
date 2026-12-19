#pragma once

#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <type_traits>

namespace nwii::runtime::ppc::integer_region {

inline bool enabled() {
    static const bool on = [] {
        const char* opt = std::getenv("NWIIU_INTEGER_REGIONS");
        const char* threads = std::getenv("NWIIU_HOST_THREADS");
        return (!opt || std::strcmp(opt, "1") == 0) &&
               (!threads || std::strcmp(threads, "0") == 0);
    }();
    return on;
}

// Preflight every span before the first transfer. A successful region_span
// requires a touched, untraced, fully mapped fast page with all permissions.
// Its page check also proves that the exclusive end does not exceed 2^32.
// No pointer escapes the straight-line sequence or survives a loop edge.
template<bool Read, bool Write>
inline std::conditional_t<Write, uint8_t*, const uint8_t*>
probe(const CPUContext& cpu, GuestMemory& memory, uint32_t base,
      int32_t displacement, uint32_t size) {
    const int64_t start = int64_t{base} + displacement;
    if (!enabled() || cpu.reservation_valid || start < 0 || start > UINT32_MAX)
        return nullptr;
    return memory.region_span<Read, Write>(static_cast<uint32_t>(start), size);
}

// Use the same unaligned byte copies and endian conversion as GuestMemory.
// Different base registers can alias; never use restrict or stage loads
// ahead of stores. There are no faulting operations after a successful probe.
template<unsigned Op>
inline void transfer(CPUContext& cpu, uint32_t reg,
                     std::conditional_t<Op == 36 || Op == 38 || Op == 44,
                                        uint8_t*, const uint8_t*> p) {
    static_assert(Op == 32 || Op == 34 || Op == 36 || Op == 38 ||
                  Op == 40 || Op == 42 || Op == 44);
    auto& value = cpu.gpr[reg];
    if constexpr (Op == 32) {
        uint32_t raw;
        std::memcpy(&raw, p, sizeof raw);
        value = NWII_BSWAP32(raw);
    } else if constexpr (Op == 34) {
        value = *p;
    } else if constexpr (Op == 36) {
        const uint32_t raw = NWII_BSWAP32(value);
        std::memcpy(p, &raw, sizeof raw);
    } else if constexpr (Op == 38) {
        *p = static_cast<uint8_t>(value);
    } else if constexpr (Op == 44) {
        const uint16_t raw = NWII_BSWAP16(static_cast<uint16_t>(value));
        std::memcpy(p, &raw, sizeof raw);
    } else {
        uint16_t raw;
        std::memcpy(&raw, p, sizeof raw);
        const uint16_t half = NWII_BSWAP16(raw);
        if constexpr (Op == 42) value = static_cast<uint32_t>(static_cast<int16_t>(half));
        else value = half;
    }
    cpu.pc += 4;
}

} // namespace nwii::runtime::ppc::integer_region

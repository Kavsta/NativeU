#pragma once

#include <cstdint>

namespace nwii::runtime {

// Logical Cafe cores are independent of host worker indices. The RPX entry
// point, OS queries and GX2 initialization share this identity.
inline constexpr uint32_t kCafeCoreCount = 3;
inline constexpr uint32_t kCafeMainCore = 1;
inline constexpr uint8_t kCafeMainAffinity = 1u << kCafeMainCore;

} // namespace nwii::runtime

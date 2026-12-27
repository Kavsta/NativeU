#pragma once
// nxrdiet "hash": the uniform content hash (uniform_hash.h) by XXH3, whose long-input loop runs on NEON. Same use:
// equal bytes give equal values, a different value means the push is made.
#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include "runtime/third_party/xxhash.h"

#include <cstdint>

namespace nwii::nx::uhash {

inline uint64_t hash_xx(const void* data, uint32_t len, uint64_t seed = 0x9E3779B97F4A7C15ull) {
    return XXH3_64bits_withSeed(data, len, seed);
}
inline uint64_t sparse_hash_xx(const void* head, uint32_t head_len, uint32_t hole_len, const void* tail,
                               uint32_t tail_len) {
    const uint64_t h = hash_xx(head, head_len);
    return hash_xx(tail, tail_len, h ^ (uint64_t{hole_len} * 0x9E3779B97F4A7C15ull) ^ 0xA5A5A5A5u);
}

}  // namespace nwii::nx::uhash

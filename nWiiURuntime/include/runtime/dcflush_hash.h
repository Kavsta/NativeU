#pragma once
// pmcs-mac-swhdcpu 2027-01-01: NWIIU_DCFLUSH_HASH=<min bytes> (diagnostic, default off). Every DCFlushRange /
// DCStoreRange at least that long logs `DCFLUSH-HASH lr=.. addr=.. len=.. fnv=.. head=..` so two CPU tiers (block
// shards vs SWHD) can be compared on the data a guest thread published (decompressed assets, built structs).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace dcflush_hash {

// FNV-1a 64 over the bytes as they sit in guest order.
inline uint64_t fnv1a(const uint8_t* p, size_t n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 0x100000001B3ull;
    }
    return h;
}

// 0 = off. Parsed once by the caller (cached); negative / junk = off.
inline uint32_t parse_min(const char* raw) {
    if (raw == nullptr || *raw == '\0') return 0;
    char* end = nullptr;
    const long v = std::strtol(raw, &end, 0);
    if (end == raw || *end != '\0' || v <= 0) return 0;
    return v > 0x7FFFFFFF ? 0x7FFFFFFFu : static_cast<uint32_t>(v);
}

// One log line into buf (returns snprintf's length). head = up to 16 leading bytes, hex.
inline int format(char* buf, size_t cap, uint32_t lr, uint32_t addr, uint32_t len, const uint8_t* p, size_t n) {
    char head[33] = {0};
    const size_t k = n < 16 ? n : 16;
    for (size_t i = 0; i < k; ++i) std::snprintf(head + 2 * i, 3, "%02X", p[i]);
    return std::snprintf(buf, cap, "DCFLUSH-HASH lr=%08X addr=%08X len=%u fnv=%016llX head=%s", lr, addr, len,
                         static_cast<unsigned long long>(fnv1a(p, n)), head);
}

}  // namespace dcflush_hash

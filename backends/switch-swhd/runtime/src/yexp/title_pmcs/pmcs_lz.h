#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <algorithm>

// The EU loader supplies the full width size separately. E.g. the 20 MB map
// stores just its low 24 bits in the inner LZ11 header. No unbounded reads,
// no writes to guest memory until a complete member has been decoded.
namespace pmcs_lz {
inline bool matches(const uint8_t* p, size_t bytes, size_t len) {
    return bytes > 8 && len && p[0] == 0x13 && p[4] == 0x11 &&
           (p[5] | unsigned(p[6]) << 8 | unsigned(p[7]) << 16) == (len & 0xffffffu);
}
inline bool decode(const uint8_t* p, size_t bytes, uint8_t* out, size_t len) {
    if (!matches(p, bytes, len)) return false;
    const uint8_t* const end = p + bytes;
    p += 8;
    size_t used = 0;
    while (used < len) {
        if (p == end) return false;
        const unsigned flags = *p++;
        if (!flags && end-p >= 8 && len-used >= 8) {
            std::memcpy(out + used, p, 8);
            used += 8; p += 8;
            continue;
        }
        for (unsigned mask = 128; mask && used < len; mask >>= 1) {
            if (p == end) return false;
            const unsigned a = *p++;
            if (!(flags & mask)) { out[used++] = uint8_t(a); continue; }
            if (p == end) return false;
            unsigned b = *p++, n = (a >> 4) + 1, off = a;
            if (a < 32) {
                if (a < 16) {
                    n = 17 + ((a & 15) << 4) + (b >> 4);
                    off = b;
                } else {
                    if (p == end) return false;
                    off = *p++;
                    n = 273 + ((a & 15) << 12) + (b << 4) + (off >> 4);
                }
                if (p == end) return false;
                b = *p++;
            }
            const unsigned distance = ((off & 15) << 8) + b + 1;
            if (distance > used) return false;
            // The PPC loop clamps a final reference to the bytes remaining.
            const size_t count = std::min<size_t>(n, len - used);
            uint8_t* dst = out + used;
            if (distance == 1) std::memset(dst, dst[-1], count);
            else if (distance >= count) std::memcpy(dst, dst-distance, count);
            else {
                std::memcpy(dst, dst-distance, distance);
                for (size_t done = distance; done < count; done *= 2)
                    std::memcpy(dst + done, dst, std::min(count - done, done));
            }
            used += count;
        }
    }
    return true;
}
}

// nxlive49 (2026-12-26): SHOT for the Wi-Fi debug server. The presented picture (deko3d read-back of the swapchain
// image, the same read-back the NWIIU_NX_CAPTURE dumps use; never a desktop screenshot) box-downscaled and encoded as
// PNG (stored deflate blocks: no zlib, ~3 bytes/pixel) or binary PPM. At most one per second. Pure, host-tested.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace nwii::nx::shot {

inline constexpr uint64_t kMinIntervalMs = 1000;

// RGBA8 (w x h, rows tight) -> RGB8 at 1/f of each side (box average of f x f; edge blocks cut).
inline std::vector<uint8_t> downscale_rgb(const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t f, uint32_t& ow,
                                          uint32_t& oh) {
    if (f == 0) f = 1;
    ow = w / f;
    oh = h / f;
    std::vector<uint8_t> out(size_t{ow} * oh * 3);
    const uint32_t n = f * f;
    for (uint32_t y = 0; y < oh; ++y) {
        for (uint32_t x = 0; x < ow; ++x) {
            uint32_t s[3] = {0, 0, 0};
            for (uint32_t dy = 0; dy < f; ++dy) {
                const uint8_t* p = rgba + (size_t{y * f + dy} * w + size_t{x} * f) * 4;
                for (uint32_t dx = 0; dx < f; ++dx, p += 4) {
                    s[0] += p[0];
                    s[1] += p[1];
                    s[2] += p[2];
                }
            }
            uint8_t* o = &out[(size_t{y} * ow + x) * 3];
            o[0] = static_cast<uint8_t>((s[0] + n / 2) / n);
            o[1] = static_cast<uint8_t>((s[1] + n / 2) / n);
            o[2] = static_cast<uint8_t>((s[2] + n / 2) / n);
        }
    }
    return out;
}

inline std::vector<uint8_t> ppm(const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h) {
    char hdr[48];
    const int n = std::snprintf(hdr, sizeof hdr, "P6\n%u %u\n255\n", w, h);
    std::vector<uint8_t> out(hdr, hdr + n);
    out.insert(out.end(), rgb.begin(), rgb.end());
    return out;
}

inline uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0) {
    static const std::array<uint32_t, 256> t = [] {
        std::array<uint32_t, 256> a{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t v = i;
            for (int k = 0; k < 8; ++k) v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            a[i] = v;
        }
        return a;
    }();
    c = ~c;
    for (size_t i = 0; i < n; ++i) c = t[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}
inline uint32_t adler32(const uint8_t* p, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a = (a + p[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

inline void put_be32(std::vector<uint8_t>& o, uint32_t v) {
    o.push_back(uint8_t(v >> 24));
    o.push_back(uint8_t(v >> 16));
    o.push_back(uint8_t(v >> 8));
    o.push_back(uint8_t(v));
}
inline void chunk(std::vector<uint8_t>& o, const char* type, const std::vector<uint8_t>& data) {
    put_be32(o, static_cast<uint32_t>(data.size()));
    const size_t start = o.size();
    o.insert(o.end(), type, type + 4);
    o.insert(o.end(), data.begin(), data.end());
    put_be32(o, crc32(o.data() + start, o.size() - start));
}

// RGB8 -> PNG (colour type 2, filter 0 per row, zlib stream of stored blocks <= 65535 B).
inline std::vector<uint8_t> png(const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h) {
    std::vector<uint8_t> raw;
    raw.reserve(size_t{h} * (size_t{w} * 3 + 1));
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);
        const uint8_t* row = rgb.data() + size_t{y} * w * 3;
        raw.insert(raw.end(), row, row + size_t{w} * 3);
    }
    std::vector<uint8_t> z{0x78, 0x01};
    size_t off = 0;
    do {
        const size_t n = std::min<size_t>(65535, raw.size() - off);
        const bool last = off + n == raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(uint8_t(n));
        z.push_back(uint8_t(n >> 8));
        z.push_back(uint8_t(~n));
        z.push_back(uint8_t((~n) >> 8));
        z.insert(z.end(), raw.begin() + static_cast<long>(off), raw.begin() + static_cast<long>(off + n));
        off += n;
    } while (off < raw.size());
    put_be32(z, adler32(raw.data(), raw.size()));
    std::vector<uint8_t> o{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> ihdr;
    put_be32(ihdr, w);
    put_be32(ihdr, h);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk(o, "IHDR", ihdr);
    chunk(o, "IDAT", z);
    chunk(o, "IEND", {});
    return o;
}

// Rate limit: true when a new shot may start at now_ms (last = previous accepted, 0 = none).
inline bool shot_allowed(uint64_t last_ms, uint64_t now_ms) { return last_ms == 0 || now_ms >= last_ms + kMinIntervalMs; }

}  // namespace nwii::nx::shot

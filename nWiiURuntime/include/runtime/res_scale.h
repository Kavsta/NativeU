#pragma once

// pmload NWIIU_RES_SCALE=N: render the game's scene targets at N x the guest
// size (N = 2..4). Pure helpers, no SDL: unit tested in tests/res_scale_test.cpp.
//
// The renderer keeps working in GUEST pixels (surface sizes, viewport,
// scissor, guest readbacks); WiiUGpu::Texture carries a `scale` and the real
// GPU texture is width*scale x height*scale. Only targets whose guest size is
// on the allowlist are scaled (game profile): the scene colour / G-buffer /
// depth targets, never shadow maps, small effect targets or the GamePad
// target, because pixel-exact math (shadow texel offsets, gl_FragCoord users)
// would break. The Color Splash / WWHD shaders seen so far use neither
// gl_FragCoord nor texelFetch/textureSize (checked on the shader cache).
//
//   NWIIU_RES_SCALE=2                   on (1 / unset / junk = off)
//   NWIIU_RES_SCALE_TARGETS=1280x720    comma list of guest WxH to scale
//                                       (default 1280x720; WWHD 1920x1080)
//
// NWIIU_RT_SCALE (render-target redefine rule, the downscale side): see
// rt_scale.h. A Texture then carries `down` (GPU size = guest / down).

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace nwii::runtime::resscale {

struct Size {
    uint32_t w{}, h{};
    bool operator==(const Size&) const = default;
};

struct Config {
    uint32_t scale{1};
    std::vector<Size> targets{{1280, 720}};
    bool on() const { return scale > 1; }
};

// "2".."4" -> that; anything else (empty, 0, 1, 5, junk, negative) -> 1.
inline uint32_t parse_scale(const char* text) {
    if (text == nullptr || text[0] < '2' || text[0] > '4' || text[1] != '\0') {
        return 1;
    }
    return static_cast<uint32_t>(text[0] - '0');
}

// "1280x720,1920x1080": malformed entries are dropped; an empty / null /
// fully malformed list keeps `fallback`.
inline std::vector<Size> parse_targets(const char* text,
                                       std::vector<Size> fallback) {
    if (text == nullptr || text[0] == '\0') {
        return fallback;
    }
    std::vector<Size> out;
    const char* p = text;
    while (*p != '\0') {
        char* end = nullptr;
        errno = 0;
        const unsigned long long w = std::strtoull(p, &end, 10);
        bool good = end != p && errno != ERANGE && (*end == 'x' || *end == 'X') &&
                    p[0] != '-' && p[0] != '+';
        unsigned long long h = 0;
        if (good) {
            const char* q = end + 1;
            char* end2 = nullptr;
            errno = 0;
            h = std::strtoull(q, &end2, 10);
            good = end2 != q && errno != ERANGE && q[0] != '-' && q[0] != '+' &&
                   (*end2 == ',' || *end2 == '\0');
            end = end2;
        }
        if (good && w > 0 && h > 0 && w <= 16384 && h <= 16384) {
            out.push_back({static_cast<uint32_t>(w), static_cast<uint32_t>(h)});
        }
        // skip to the next entry
        while (*end != '\0' && *end != ',') {
            ++end;
        }
        p = *end == ',' ? end + 1 : end;
    }
    return out.empty() ? fallback : out;
}

template <class Getenv>
inline Config config_from_env(Getenv&& get) {
    Config c;
    c.scale = parse_scale(get("NWIIU_RES_SCALE"));
    c.targets = parse_targets(get("NWIIU_RES_SCALE_TARGETS"), c.targets);
    return c;
}

// Scale applied to a target of guest size w x h (1 = unscaled).
inline uint32_t scale_for(const Config& c, uint32_t w, uint32_t h) {
    if (!c.on()) {
        return 1;
    }
    for (const auto& t : c.targets) {
        if (t.w == w && t.h == h) {
            return c.scale;
        }
    }
    return 1;
}

// GPU texture extent of a guest extent: *up / down (never below 1).
inline uint32_t gpu_dim(uint32_t guest, uint32_t up, uint32_t down) {
    const uint32_t u = up == 0 ? 1 : up;
    const uint32_t d = down == 0 ? 1 : down;
    return std::max<uint32_t>(1, guest * u / d);
}

// Viewport / scissor rectangles are given in guest pixels.
struct RectF {
    float x{}, y{}, w{}, h{};
};
inline RectF scale_rect(RectF r, uint32_t s) {
    const float f = static_cast<float>(s);
    return {r.x * f, r.y * f, r.w * f, r.h * f};
}

struct RectI {
    int x{}, y{}, w{}, h{};
    bool operator==(const RectI&) const = default;
};
inline RectI scale_scissor(RectI r, uint32_t s) {
    const int k = static_cast<int>(s);
    return {r.x * k, r.y * k, r.w * k, r.h * k};
}

inline RectF scale_rect_f(RectF r, uint32_t up, uint32_t down) {
    const float f = static_cast<float>(up == 0 ? 1 : up) /
                    static_cast<float>(down == 0 ? 1 : down);
    return {r.x * f, r.y * f, r.w * f, r.h * f};
}
// Scissor edges: floor the origin, ceil the far edge (never loses a pixel row).
inline RectI scale_scissor_f(RectI r, uint32_t up, uint32_t down) {
    const uint32_t u = up == 0 ? 1 : up;
    const uint32_t d = down == 0 ? 1 : down;
    const int x0 = static_cast<int>(static_cast<int64_t>(r.x) * u / d);
    const int y0 = static_cast<int>(static_cast<int64_t>(r.y) * u / d);
    const int x1 = static_cast<int>((static_cast<int64_t>(r.x + r.w) * u + d - 1) / d);
    const int y1 = static_cast<int>((static_cast<int64_t>(r.y + r.h) * u + d - 1) / d);
    return {x0, y0, x1 - x0, y1 - y0};
}

// Point resample sw x sh -> dw x dh (any ratio, e.g. 3/4). Used for guest-size
// uploads into, and guest-size readbacks from, a downscaled target.
inline std::vector<uint8_t> resample_nearest(const uint8_t* src, uint32_t sw, uint32_t sh,
                                             uint32_t dw, uint32_t dh, uint32_t bpt) {
    std::vector<uint8_t> out(static_cast<size_t>(dw) * dh * bpt);
    for (uint32_t y = 0; y < dh; ++y) {
        const uint8_t* row =
            src + static_cast<size_t>(static_cast<uint64_t>(y) * sh / dh) * sw * bpt;
        uint8_t* dst = out.data() + static_cast<size_t>(y) * dw * bpt;
        for (uint32_t x = 0; x < dw; ++x) {
            std::memcpy(dst + static_cast<size_t>(x) * bpt,
                        row + static_cast<size_t>(static_cast<uint64_t>(x) * sw / dw) * bpt, bpt);
        }
    }
    return out;
}

// Keep the top-left w x h texels of a wider image (row pitch src_w texels).
inline std::vector<uint8_t> crop_rows(const std::vector<uint8_t>& src, uint32_t src_w,
                                      uint32_t w, uint32_t h, uint32_t bpt) {
    if (src_w == w) {
        return std::vector<uint8_t>(src.begin(),
                                    src.begin() + static_cast<size_t>(w) * h * bpt);
    }
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * bpt);
    for (uint32_t y = 0; y < h; ++y) {
        std::memcpy(out.data() + static_cast<size_t>(y) * w * bpt,
                    src.data() + static_cast<size_t>(y) * src_w * bpt,
                    static_cast<size_t>(w) * bpt);
    }
    return out;
}

// Nearest-neighbour upload: w*h texels of `bpt` bytes -> (w*s)*(h*s).
inline std::vector<uint8_t> upsample_nearest(const uint8_t* src, uint32_t w,
                                             uint32_t h, uint32_t bpt, uint32_t s) {
    std::vector<uint8_t> out(static_cast<size_t>(w) * s * h * s * bpt);
    for (uint32_t y = 0; y < h * s; ++y) {
        const uint8_t* row = src + static_cast<size_t>(y / s) * w * bpt;
        uint8_t* dst = out.data() + static_cast<size_t>(y) * w * s * bpt;
        for (uint32_t x = 0; x < w * s; ++x) {
            std::memcpy(dst + static_cast<size_t>(x) * bpt,
                        row + static_cast<size_t>(x / s) * bpt, bpt);
        }
    }
    return out;
}

// Any texel format: take the top-left texel of every s x s block (exact, no
// blending: raw float / packed formats cannot be averaged bytewise).
inline std::vector<uint8_t> reduce_point(const uint8_t* src, uint32_t w, uint32_t h,
                                         uint32_t bpt, uint32_t s) {
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * bpt);
    const size_t stride = static_cast<size_t>(w) * s * bpt;
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            std::memcpy(out.data() + (static_cast<size_t>(y) * w + x) * bpt,
                        src + static_cast<size_t>(y) * s * stride +
                            static_cast<size_t>(x) * s * bpt,
                        bpt);
        }
    }
    return out;
}

// RGBA8: mean of every s x s block (what a 1x render would have averaged).
inline std::vector<uint8_t> reduce_box_rgba8(const uint8_t* src, uint32_t w,
                                             uint32_t h, uint32_t s) {
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    const size_t stride = static_cast<size_t>(w) * s * 4;
    const uint32_t n = s * s;
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t acc[4] = {0, 0, 0, 0};
            for (uint32_t dy = 0; dy < s; ++dy) {
                for (uint32_t dx = 0; dx < s; ++dx) {
                    const uint8_t* p = src + (static_cast<size_t>(y) * s + dy) * stride +
                                       (static_cast<size_t>(x) * s + dx) * 4;
                    for (int c = 0; c < 4; ++c) {
                        acc[c] += p[c];
                    }
                }
            }
            uint8_t* o = out.data() + (static_cast<size_t>(y) * w + x) * 4;
            for (int c = 0; c < 4; ++c) {
                o[c] = static_cast<uint8_t>((acc[c] + n / 2) / n);
            }
        }
    }
    return out;
}

}  // namespace nwii::runtime::resscale

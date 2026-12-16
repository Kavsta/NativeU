#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

#include "runtime/gx2_format.h"
#include "runtime/gx2_surface_cache.h"

namespace nwii::runtime {

// ---- step 3: lazy readback -------------------------------------------------

enum class ReadbackPolicy : uint8_t {
    never,       // default (Cemu): RAM is never written back by the renderer
    invalidate,  // CPU-read invalidates over a gpu_valid surface
    always,      // every CPU/GPU invalidate over a gpu_valid surface
};

// NWIIU_RT_READBACK: unset / "never" / "0" -> never.
constexpr ReadbackPolicy parse_readback_policy(const char* value) {
    if (value == nullptr) {
        return ReadbackPolicy::never;
    }
    const std::string_view text(value);
    if (text == "invalidate") {
        return ReadbackPolicy::invalidate;
    }
    if (text == "always") {
        return ReadbackPolicy::always;
    }
    return ReadbackPolicy::never;
}

// GX2InvalidateMode bits (WUT gx2/enum.h).
constexpr uint32_t kInvalidateTexture = 0x02;
constexpr uint32_t kInvalidateColorBuffer = 0x10;
constexpr uint32_t kInvalidateDepthBuffer = 0x20;
constexpr uint32_t kInvalidateCpu = 0x40;

constexpr bool invalidate_signals_readback(ReadbackPolicy policy,
                                           uint32_t mode) {
    switch (policy) {
    case ReadbackPolicy::never: return false;
    case ReadbackPolicy::always:
        return (mode & (kInvalidateColorBuffer | kInvalidateDepthBuffer |
                        kInvalidateTexture)) != 0;
    case ReadbackPolicy::invalidate:
        return (mode & kInvalidateCpu) != 0 &&
               (mode & (kInvalidateColorBuffer | kInvalidateDepthBuffer |
                        kInvalidateTexture)) != 0;
    }
    return false;
}

// Safe on either side of the render queue. Surface ownership, format and
// overlap are only known once all preceding GPU commands have been processed.
constexpr bool readback_request_possible(ReadbackPolicy policy, uint32_t mode,
                                         uint32_t size) {
    return size != 0 && invalidate_signals_readback(policy, mode);
}

// NWIIU_RT_READBACK_FORMATS="1,7" (hex GX2 surface format ids, low 6 bits):
// restrict the readback to those formats (e.g. R8/RG8 paint masks), so a game
// that only needs a CPU copy of small mask targets does not pay for the large
// colour targets. Unset or empty: every supported format.
inline bool readback_format_allowed(const char* list, uint32_t format) {
    if (list == nullptr || list[0] == '\0') {
        return true;
    }
    const char* p = list;
    while (*p != '\0') {
        uint32_t v = 0;
        bool any = false;
        while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') ||
               (*p >= 'A' && *p <= 'F')) {
            const char c = *p++;
            v = v * 16 + static_cast<uint32_t>(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
            any = true;
        }
        if (any && v == (format & 0x3Fu)) {
            return true;
        }
        if (*p == ',') {
            ++p;
        } else if (*p != '\0' && !any) {
            ++p;
        }
    }
    return false;
}

// The host key identifies an attachment, while a CPU read targets a byte
// range. A nonzero view tag is slice+1, never the number of layers. A cube,
// volume or mip view cannot safely be written to the base of the allocation.
inline std::optional<Gx2ArraySlice> readback_range(const Gx2RtKey& key,
                                                   const SurfaceState& state) {
    if (!key[8]) return Gx2ArraySlice{key[0], key[4], key[6]};
    const auto layers = state.array_layers;
    if (layers < 2 || layers > 2048 || key[8] > layers || !key[4] ||
        key[4] % layers || uint64_t{key[0]} + key[4] > (1ull << 32)) {
        return {};
    }
    const auto slice = key[8] - 1;
    const auto bytes = key[4] / layers;
    return Gx2ArraySlice{key[0] + slice * bytes, bytes,
                         gx2_array_slice_swizzle(key[6], slice)};
}

// Keys to download for one GX2Invalidate(mode, buffer, size). size 0xFFFFFFFF
// is the full-range sentinel; size 0 carries no usable range. Only gpu_valid
// surfaces whose guest RAM is stale (!guest_valid) qualify, so a surface is
// read back once per rendering, not once per invalidate.
inline std::vector<Gx2RtKey> readback_set(const SurfaceCache& cache,
                                          ReadbackPolicy policy,
                                          uint32_t mode, uint32_t buffer,
                                          uint32_t size) {
    std::vector<Gx2RtKey> out;
    if (!readback_request_possible(policy, mode, size)) {
        return out;
    }
    for (const auto& [key, state] : cache.entries()) {
        if (!state.gpu_valid || state.guest_valid) {
            continue;
        }
        const auto range = readback_range(key, state);
        if (!range) continue;
        const uint64_t image = range->image;
        const uint64_t bytes = range->size ? range->size : 1;
        if (size == 0xFFFFFFFFu ||
            (image < uint64_t{buffer} + size && uint64_t{buffer} < image + bytes)) {
            out.push_back(key);
        }
    }
    return out;
}


// Bytes per element of the guest formats the readback can encode from an
// RGBA8 GPU target; 0 = not supported (HDR/float/sRGB targets would need the
// real-format targets of plan step 7).
constexpr uint32_t readback_bytes_per_element(uint32_t format) {
    switch (format & 0x3Fu) {
    case 0x01: return 1;  // R8
    case 0x07: return 2;  // RG8
    case 0x19:
    case 0x1A: return 4;  // RGBA8 (0x19 is stored B,G,R,A like the clear path)
    default: return 0;
    }
}

// Encodes `rgba` (width*height*4, row-major) into the guest surface layout.
// `offset(x, y, bytes_per_element)` returns the byte offset of a pixel in the
// guest image (linear or tiled; the renderer passes its tiled_offset).
// `out` is the guest image (image_size bytes) and is updated in place.
// Returns false when the format is unsupported or a pixel falls outside it.
template <typename OffsetFn>
bool encode_surface_pixels(const uint8_t* rgba, uint32_t width,
                           uint32_t height, uint32_t format,
                           std::vector<uint8_t>& out, OffsetFn offset) {
    const uint32_t bpe = readback_bytes_per_element(format);
    if (bpe == 0) {
        return false;
    }
    const bool swap_rb = (format & 0x3Fu) == 0x19;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t at = (size_t{y} * width + x) * 4;
            const size_t dst = offset(x, y, bpe);
            if (dst + bpe > out.size()) {
                return false;
            }
            const uint8_t r = rgba[at], g = rgba[at + 1], b = rgba[at + 2],
                          a = rgba[at + 3];
            switch (bpe) {
            case 1: out[dst] = r; break;
            case 2: out[dst] = r; out[dst + 1] = g; break;
            default:
                out[dst] = swap_rb ? b : r;
                out[dst + 1] = g;
                out[dst + 2] = swap_rb ? r : b;
                out[dst + 3] = a;
            }
        }
    }
    return true;
}

}  // namespace nwii::runtime

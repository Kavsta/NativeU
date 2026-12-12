#pragma once

#include "runtime/gx2_scan_convert.h"

#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace nwii::runtime {

inline bool fast_scan_enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("NWIIU_MP10_SCAN_FAST");
        return !value || *value != '0';
    }();
    return enabled;
}

// Use a small fixed worker count only for large, independent images.
inline size_t mp10_scan_bands(size_t texels) {
    static const bool enabled = [] {
        const char* value = std::getenv("NWIIU_MP10_SCAN_BANDS");
        return !value || value[0] != '0';
    }();
    return enabled && texels >= 256 * 1024 ? 4 : 1;
}

// A mapped GPU download is read-only. Encode directly into the staging image.
// Source and destination are distinct. Keep alpha and the exact scalar LUT.
inline void stage_scan_range(ScanTransfer transfer, const uint8_t* src, uint8_t* dst,
                       size_t texels) {
#if defined(__aarch64__)
    if (transfer == ScanTransfer::encode && texels >= 16) {
        const auto* table = srgb_encode_table().data();
        const auto a = vld1q_u8_x4(table);
        const auto b = vld1q_u8_x4(table + 64);
        const auto c = vld1q_u8_x4(table + 128);
        const auto d = vld1q_u8_x4(table + 192);
        const auto encode = [&](uint8x16_t v) {
            auto out = vqtbl4q_u8(a, v);
            out = vqtbx4q_u8(out, b, vsubq_u8(v, vdupq_n_u8(64)));
            out = vqtbx4q_u8(out, c, vsubq_u8(v, vdupq_n_u8(128)));
            return vqtbx4q_u8(out, d, vsubq_u8(v, vdupq_n_u8(192)));
        };
        for (; texels >= 16; texels -= 16, src += 64, dst += 64) {
            auto rgba = vld4q_u8(src);
            rgba.val[0] = encode(rgba.val[0]);
            rgba.val[1] = encode(rgba.val[1]);
            rgba.val[2] = encode(rgba.val[2]);
            vst4q_u8(dst, rgba);
        }
    }
#endif
    if (texels) {
        std::memcpy(dst, src, texels * 4);
        scan_convert_rgba8(transfer, dst, texels);
    }
}

inline void stage_scan(ScanTransfer transfer, const uint8_t* src, uint8_t* dst,
                       size_t texels) {
    if (!texels) return;
    const auto bands = transfer == ScanTransfer::none ? 1 : mp10_scan_bands(texels);
    parallel_bands(texels, bands, [&](size_t first, size_t end) {
        stage_scan_range(transfer, src + first * 4, dst + first * 4, end - first);
    });
}

} // namespace nwii::runtime

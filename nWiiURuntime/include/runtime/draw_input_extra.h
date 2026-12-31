#pragma once

// yoshiroll2: extra NWIIU_DRAW_INPUT_DUMP fields (diagnostic only, no word):
// - "fs":     fetch shader descriptor address, program size, FNV-1a 64 of the program bytes;
// - "fetch":  vertex inputs the cached translation uses ([semantic, buffer, offset, format,
//             num_format, signed, endian] each), and "fetch_live" = the same parsed from the
//             fetch program in memory now (a difference = a stale translation/fetch layout);
// - "vfb":    per vertex fetch block (fbN[]): block, guest address, guest size, vectors the
//             uniform image copies, FNV of the guest block (capped) ;
// - "so":     stream-out state at the draw (enabled, per buffer base/size/offset, draw mask).
// - "imin"/"imax"/"ihex" (NWIIU_DRAW_INPUT_DUMP_IDX=1, macyoshi-sponge 12-31): the index range of the
//             whole index buffer (index_stats) and its raw bytes, so a draw's vertex range can be
//             checked against each bound buffer's size / stride offline.
// Pure formatting; the renderer gathers the values.

#include "runtime/gx2_stream_out.h"
#include "runtime/latte_shader.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>

namespace nwii::runtime::inputextra {

struct FetchBlockInfo {
    uint32_t block{};
    uint32_t address{};
    uint32_t size{};
    uint32_t copied_vectors{};
    uint64_t fnv{};
    bool valid{};
};

inline std::string inputs_json(std::span<const LatteVertexInput> inputs) {
    std::string out = "[";
    char part[96];
    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& in = inputs[i];
        std::snprintf(part, sizeof(part), "%s[%u,%u,%u,%u,%u,%u,%u]", i ? "," : "", in.semantic,
                      in.buffer, in.offset, in.data_format, in.num_format,
                      in.is_signed ? 1u : 0u, in.endian);
        out += part;
    }
    return out + "]";
}

inline std::string fetch_shader_json(uint32_t descriptor, uint32_t size, uint64_t fnv) {
    char part[96];
    std::snprintf(part, sizeof(part), "{\"addr\":\"%08X\",\"size\":%u,\"fnv\":\"%016llx\"}",
                  descriptor, size, static_cast<unsigned long long>(fnv));
    return part;
}

inline std::string fetch_blocks_json(std::span<const FetchBlockInfo> blocks) {
    std::string out = "[";
    char part[160];
    for (size_t i = 0; i < blocks.size(); ++i) {
        const auto& b = blocks[i];
        std::snprintf(part, sizeof(part),
                      "%s{\"b\":%u,\"valid\":%u,\"addr\":\"%08X\",\"size\":%u,\"copied\":%u,"
                      "\"fnv\":\"%016llx\"}",
                      i ? "," : "", b.block, b.valid ? 1u : 0u, b.address, b.size,
                      b.copied_vectors, static_cast<unsigned long long>(b.fnv));
        out += part;
    }
    return out + "]";
}

inline std::string stream_out_json(const Gx2StreamOutState& so) {
    std::string out;
    char part[160];
    std::snprintf(part, sizeof(part), "{\"en\":%u,\"mask\":%u,\"buf\":[", so.enabled ? 1u : 0u,
                  so.draw_mask);
    out += part;
    for (uint32_t i = 0; i < kGx2StreamOutBuffers; ++i) {
        std::snprintf(part, sizeof(part), "%s[\"%08X\",%u,%u]", i ? "," : "", so.base[i],
                      so.size[i], so.offset[i]);
        out += part;
    }
    return out + "]}";
}

// Index range of a guest index buffer. index_type as GX2: 0 = u16 LE, 1 = u32 LE, 4 = u16 BE,
// anything else = u32 BE (gx2_draw_prep.h DrawDesc). empty = no complete index in `bytes`.
struct IndexStats {
    uint32_t min{};
    uint32_t max{};
    uint32_t count{};
    bool empty{true};
};
inline IndexStats index_stats(std::span<const uint8_t> bytes, uint32_t index_type) {
    const uint32_t isz = index_type == 0 || index_type == 4 ? 2u : 4u;
    const bool le = index_type == 0 || index_type == 1;
    IndexStats s{};
    for (size_t at = 0; at + isz <= bytes.size(); at += isz) {
        uint32_t v = 0;
        for (uint32_t k = 0; k < isz; ++k) {
            const uint32_t byte = bytes[at + (le ? isz - 1 - k : k)];
            v = (v << 8) | byte;
        }
        if (s.empty) {
            s.min = s.max = v;
            s.empty = false;
        } else {
            s.min = std::min(s.min, v);
            s.max = std::max(s.max, v);
        }
        ++s.count;
    }
    return s;
}
inline std::string index_stats_json(const IndexStats& s) {
    if (s.empty) return ",\"imin\":null,\"imax\":null";
    char part[64];
    std::snprintf(part, sizeof(part), ",\"imin\":%u,\"imax\":%u", s.min, s.max);
    return part;
}

}  // namespace nwii::runtime::inputextra

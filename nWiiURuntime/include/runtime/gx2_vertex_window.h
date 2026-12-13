#pragma once

#include <algorithm>
#include <cstdint>

namespace nwii::runtime {

// Half-open byte range of complete records. Indices already include base vertex.
// Constant streams and byte offsets within records are handled by the caller.
struct Gx2VertexWindow {
    uint32_t begin{}, end{};
};

constexpr Gx2VertexWindow gx2_vertex_window(uint32_t size, uint32_t stride,
                                            uint32_t first, uint32_t last,
                                            uint32_t extra = 0) {
    if (!stride || first > last || first >= size / stride) return {};
    const auto limit = std::min(last, size / stride - 1);
    const auto end = (limit + 1) * stride;
    return {first * stride, end + std::min(extra, size - end)};
}

} // namespace nwii::runtime

#pragma once

// GX2 stream-out (transform feedback) register state, following Cemu
// (GX2_Streamout.cpp + Latte LatteStreamoutGPU.cpp):
// - GX2SetStreamOutBuffer(i, buf): VGT_STRMOUT_BUFFER_BASE/SIZE_i from the
//   GX2StreamOutBuffer (dataPtr/size, or the GX2RBuffer when dataPtr is 0);
// - GX2SetStreamOutEnable(e): VGT_STRMOUT_EN;
// - GX2SetStreamOutContext(i, buf, mode): mode 1 resets the write offset to 0;
//   mode 0 ("continue from the saved context") leaves it unchanged, as Cemu
//   (its STRMOUT_BUFFER_UPDATE "from memory" form is a no-op there);
// - GX2SaveStreamOutContext(i, buf): stores the write offset at buf->ctxPtr;
// - a draw with stream-out on writes count * instances vertices of
//   `stride` bytes (GX2VertexShader +0x114) to every buffer the vertex shader
//   has a MEM_STREAMi_WRITE for, at base + offset, bounded by the buffer size,
//   and advances that buffer's offset by the bytes written.
// Pure logic; the renderer executes the writes.

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace nwii::runtime {

inline constexpr uint32_t kGx2StreamOutBuffers = 4;
inline constexpr uint32_t kGx2StreamOutBufferSize = 0x20;  // GX2StreamOutBuffer

// Display-list recording copies the GX2StreamOutBuffer argument (r4) of these
// calls: the struct may live on the caller's stack, while the replay runs later.
inline bool stream_out_payload_command(std::string_view name) {
    return name == "GX2SetStreamOutBuffer" || name == "GX2SetStreamOutContext" ||
           name == "GX2SaveStreamOutContext" || name == "GX2DrawStreamOut";
}

struct Gx2StreamOutState {
    bool enabled{};
    std::array<uint32_t, kGx2StreamOutBuffers> base{};    // guest address
    std::array<uint32_t, kGx2StreamOutBuffers> size{};    // bytes
    std::array<uint32_t, kGx2StreamOutBuffers> offset{};  // bytes written so far
    // The current draw (set before the draw event, consumed after it).
    uint32_t draw_mask{};  // buffers this draw writes
    uint32_t draw_vertices{};
    std::array<uint32_t, kGx2StreamOutBuffers> draw_stride{};  // bytes per vertex
    std::array<uint32_t, kGx2StreamOutBuffers> draw_address{};
    std::array<uint32_t, kGx2StreamOutBuffers> draw_bytes{};   // bounded by size
    bool operator==(const Gx2StreamOutState&) const = default;
};

// GX2StreamOutBuffer: +0 size, +4 dataPtr, +8 vertexStride, +0x0C GX2RBuffer
// {resFlags, elementSize, elementCount, ptr}, +0x1C ctxPtr.
struct Gx2StreamOutBufferDesc {
    uint32_t address{};
    uint32_t size{};
};
inline Gx2StreamOutBufferDesc gx2_stream_out_buffer(uint32_t size, uint32_t data_ptr,
                                                    uint32_t element_size,
                                                    uint32_t element_count,
                                                    uint32_t rbuffer_ptr) {
    if (data_ptr != 0) return {data_ptr, size};
    return {rbuffer_ptr, element_size * element_count};
}

// GX2DrawStreamOut(mode, buf): the vertex count is the bytes written so far
// (the context word GX2SaveStreamOutContext stored) over the buffer's vertex
// stride (VGT_STRMOUT_DRAW_OPAQUE_*), bounded by the buffer size.
inline uint32_t gx2_stream_out_draw_count(uint32_t filled, uint32_t size, uint32_t stride) {
    return stride == 0 ? 0u : std::min(filled, size) / stride;
}

// Plans the draw's writes; `write_mask` = the VS MEM_STREAM buffers,
// `strides` = GX2VertexShader streamOutVertexStride (bytes).
inline void gx2_stream_out_plan(Gx2StreamOutState& so, uint32_t write_mask,
                                const std::array<uint32_t, kGx2StreamOutBuffers>& strides,
                                uint32_t count, uint32_t instances) {
    so.draw_mask = 0;
    so.draw_vertices = 0;
    so.draw_bytes = {};
    so.draw_address = {};
    so.draw_stride = {};
    if (!so.enabled || write_mask == 0) return;
    const uint64_t vertices = uint64_t{count} * std::max<uint32_t>(1u, instances);
    so.draw_vertices = static_cast<uint32_t>(std::min<uint64_t>(vertices, 0xFFFFFFFFu));
    for (uint32_t i = 0; i < kGx2StreamOutBuffers; ++i) {
        if ((write_mask & (1u << i)) == 0) continue;
        so.draw_mask |= 1u << i;
        so.draw_stride[i] = strides[i] & ~3u;
        const uint64_t want = vertices * so.draw_stride[i];
        const uint32_t room = so.offset[i] >= so.size[i] ? 0u : so.size[i] - so.offset[i];
        so.draw_bytes[i] = static_cast<uint32_t>(std::min<uint64_t>(want, room));
        so.draw_address[i] = so.base[i] + so.offset[i];
    }
}

inline void gx2_stream_out_advance(Gx2StreamOutState& so) {
    for (uint32_t i = 0; i < kGx2StreamOutBuffers; ++i) {
        if ((so.draw_mask & (1u << i)) != 0) so.offset[i] += so.draw_bytes[i];
    }
    so.draw_mask = 0;
}

}  // namespace nwii::runtime

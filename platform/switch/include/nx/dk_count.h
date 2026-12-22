#pragma once
// nxcount: deko3d command counting. NX_DK_COUNT_MACROS (defined by nx_sdl_gpu.cpp after <deko3d.h>) wraps every
// recording call so each one bumps a relaxed counter; the counter is read into NxGpuStats. Pure counters here so
// the rate arithmetic is unit-tested on the Mac.
#include <atomic>
#include <cstdint>

namespace nwii::nx::dkcount {

struct Counters {
    std::atomic<uint64_t> cmds{0}, uniform_bytes{0}, uniform_pushes{0}, ubo_binds{0}, pipeline_skips{0};
    // nxdraw: shadow-cache drops (binds not emitted), pushes skipped as byte-equal, their bytes, and draw-path lock-free entries
    std::atomic<uint64_t> bind_skips{0}, uniform_skips{0}, uniform_bytes_saved{0}, nolock_entries{0}, nolock_fallbacks{0}, uniform_trim_saved{0};
};
inline Counters& counters() {
    static Counters c;
    return c;
}
inline void cmd() { counters().cmds.fetch_add(1, std::memory_order_relaxed); }
inline void uniform_push(uint32_t padded_bytes) {
    counters().uniform_bytes.fetch_add(padded_bytes, std::memory_order_relaxed);
    counters().uniform_pushes.fetch_add(1, std::memory_order_relaxed);
}
inline void ubo_bind() { counters().ubo_binds.fetch_add(1, std::memory_order_relaxed); }
inline void pipeline_skip() { counters().pipeline_skips.fetch_add(1, std::memory_order_relaxed); }

// Per-draw ratio, 0 when no draws.
inline double per_draw(uint64_t total, uint64_t draws) {
    return draws != 0 ? static_cast<double>(total) / static_cast<double>(draws) : 0.0;
}

}  // namespace nwii::nx::dkcount

#ifdef NX_DK_COUNT_MACROS
// Function-like macros do not re-expand themselves, so each wrapper calls the real deko3d function.
#define NXDK_WRAP(name) \
    template <class... A> inline auto nxdk_counted_##name(A... a) { ::nwii::nx::dkcount::cmd(); return name(a...); }
NXDK_WRAP(dkCmdBufBarrier) NXDK_WRAP(dkCmdBufBindRenderTargets) NXDK_WRAP(dkCmdBufSetViewports)
NXDK_WRAP(dkCmdBufSetScissors) NXDK_WRAP(dkCmdBufBindColorWriteState) NXDK_WRAP(dkCmdBufClearColor)
NXDK_WRAP(dkCmdBufClearColorFloat) NXDK_WRAP(dkCmdBufBindDepthStencilState) NXDK_WRAP(dkCmdBufClearDepthStencil)
NXDK_WRAP(dkCmdBufBindShaders) NXDK_WRAP(dkCmdBufBindRasterizerState) NXDK_WRAP(dkCmdBufBindColorState)
NXDK_WRAP(dkCmdBufBindBlendStates) NXDK_WRAP(dkCmdBufBindVtxAttribState) NXDK_WRAP(dkCmdBufBindVtxBufferState)
NXDK_WRAP(dkCmdBufSetDepthBias) NXDK_WRAP(dkCmdBufSetStencil) NXDK_WRAP(dkCmdBufSetBlendConst)
NXDK_WRAP(dkCmdBufBindVtxBuffer) NXDK_WRAP(dkCmdBufBindIdxBuffer) NXDK_WRAP(dkCmdBufBindTextures)
NXDK_WRAP(dkCmdBufDrawIndexed) NXDK_WRAP(dkCmdBufDraw) NXDK_WRAP(dkCmdBufBindStorageBuffer)
template <class... A> inline auto nxdk_counted_dkCmdBufBindUniformBuffer(A... a) {
    ::nwii::nx::dkcount::cmd();
    ::nwii::nx::dkcount::ubo_bind();
    return dkCmdBufBindUniformBuffer(a...);
}
NXDK_WRAP(dkCmdBufDispatchCompute) NXDK_WRAP(dkCmdBufCopyBufferToImage)
NXDK_WRAP(dkCmdBufCopyImageToBuffer) NXDK_WRAP(dkCmdBufCopyBuffer) NXDK_WRAP(dkCmdBufCopyImage)
NXDK_WRAP(dkCmdBufBlitImage) NXDK_WRAP(dkCmdBufBindImageDescriptorSet) NXDK_WRAP(dkCmdBufBindSamplerDescriptorSet)
#define dkCmdBufBarrier nxdk_counted_dkCmdBufBarrier
#define dkCmdBufBindRenderTargets nxdk_counted_dkCmdBufBindRenderTargets
#define dkCmdBufSetViewports nxdk_counted_dkCmdBufSetViewports
#define dkCmdBufSetScissors nxdk_counted_dkCmdBufSetScissors
#define dkCmdBufBindColorWriteState nxdk_counted_dkCmdBufBindColorWriteState
#define dkCmdBufClearColor nxdk_counted_dkCmdBufClearColor
#define dkCmdBufClearColorFloat nxdk_counted_dkCmdBufClearColorFloat
#define dkCmdBufBindDepthStencilState nxdk_counted_dkCmdBufBindDepthStencilState
#define dkCmdBufClearDepthStencil nxdk_counted_dkCmdBufClearDepthStencil
#define dkCmdBufBindShaders nxdk_counted_dkCmdBufBindShaders
#define dkCmdBufBindRasterizerState nxdk_counted_dkCmdBufBindRasterizerState
#define dkCmdBufBindColorState nxdk_counted_dkCmdBufBindColorState
#define dkCmdBufBindBlendStates nxdk_counted_dkCmdBufBindBlendStates
#define dkCmdBufBindVtxAttribState nxdk_counted_dkCmdBufBindVtxAttribState
#define dkCmdBufBindVtxBufferState nxdk_counted_dkCmdBufBindVtxBufferState
#define dkCmdBufSetDepthBias nxdk_counted_dkCmdBufSetDepthBias
#define dkCmdBufSetStencil nxdk_counted_dkCmdBufSetStencil
#define dkCmdBufSetBlendConst nxdk_counted_dkCmdBufSetBlendConst
#define dkCmdBufBindVtxBuffer nxdk_counted_dkCmdBufBindVtxBuffer
#define dkCmdBufBindIdxBuffer nxdk_counted_dkCmdBufBindIdxBuffer
#define dkCmdBufBindTextures nxdk_counted_dkCmdBufBindTextures
#define dkCmdBufDrawIndexed nxdk_counted_dkCmdBufDrawIndexed
#define dkCmdBufDraw nxdk_counted_dkCmdBufDraw
#define dkCmdBufBindStorageBuffer nxdk_counted_dkCmdBufBindStorageBuffer
#define dkCmdBufBindUniformBuffer nxdk_counted_dkCmdBufBindUniformBuffer
#define dkCmdBufDispatchCompute nxdk_counted_dkCmdBufDispatchCompute
#define dkCmdBufCopyBufferToImage nxdk_counted_dkCmdBufCopyBufferToImage
#define dkCmdBufCopyImageToBuffer nxdk_counted_dkCmdBufCopyImageToBuffer
#define dkCmdBufCopyBuffer nxdk_counted_dkCmdBufCopyBuffer
#define dkCmdBufCopyImage nxdk_counted_dkCmdBufCopyImage
#define dkCmdBufBlitImage nxdk_counted_dkCmdBufBlitImage
#define dkCmdBufBindImageDescriptorSet nxdk_counted_dkCmdBufBindImageDescriptorSet
#define dkCmdBufBindSamplerDescriptorSet nxdk_counted_dkCmdBufBindSamplerDescriptorSet
#endif

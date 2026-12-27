// A fake SDL_GPU device for host tests (the shape of the Switch deko3d shim, platform/switch/src/sdl_nx: the
// renderer and WiiUGpu talk SDL_GPU, the backend underneath is swapped). Include this in exactly ONE translation
// unit of a test executable: it DEFINES the SDL_GPU entry points WiiUGpu uses, and the static linker binds the
// executable's own references to them, ahead of SDL3's exports. SDL itself (window, software renderer, audio)
// stays the real library. Nothing is drawn: buffer / texture contents are kept in host memory, and every draw is
// appended to `fakegpu::log()` with what it binds (pipeline serial, buffer content hashes, texture serials,
// uniform hashes, draw arguments), so two runs of the same command stream can be compared draw by draw.
#pragma once
#include <set>
#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace fakegpu {

struct Obj {
    uint32_t kind{};
    uint64_t serial{};
    std::vector<uint8_t> bytes;  // buffers, transfer buffers (textures: none)
    std::vector<uint32_t> pitches;  // graphics pipelines: vertex buffer pitch by slot
    uint64_t content{};             // textures: hash of the uploads so far (re-uploads change it)
    uint32_t w{}, h{};
};
inline std::deque<Obj>& pool() {
    static std::deque<Obj> p;
    return p;
}
inline uint64_t& next_serial() {
    static uint64_t s = 0;
    return s;
}
template <class T>
T* make(uint32_t kind, size_t bytes = 0) {
    auto& o = pool().emplace_back();
    o.kind = kind;
    o.serial = ++next_serial();
    o.bytes.resize(bytes);
    return reinterpret_cast<T*>(&o);
}
template <class T>
Obj& obj(T* p) {
    return *reinterpret_cast<Obj*>(p);
}
inline uint64_t fnv(const void* p, size_t n, uint64_t h = 1469598103934665603ull) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// One recorded draw (the bound state at the draw call).
struct Draw {
    uint64_t pipeline{};
    uint64_t vertex_hash{}, index_hash{};
    uint64_t samplers{};  // texture serials + sampler serials, folded
    uint64_t uniforms{};  // hashes of the last vertex / fragment uniform pushes
    uint32_t indices{}, instances{}, first{};
    int32_t vertex_offset{};
    uint64_t ublock{};  // nxublock: bytes of the bound uniform ranges (0 = none bound)
    bool operator==(const Draw&) const = default;
};
struct State {
    std::vector<Draw> draws;
    uint64_t pipeline{}, samplers_v{}, samplers_f{}, uni_v{}, uni_f{};
    Obj* pipe_obj{};
    std::vector<SDL_GPUBufferBinding> vertex;  // by slot
    SDL_GPUBufferBinding index{};
    SDL_GPUIndexElementSize index_size{};
    std::set<uint32_t> pass_widths;  // nxscalectl: colour target widths drawn into
    uint64_t blits{};
    uint64_t pipelines_created{}, render_passes{}, submits{};
    // nxublock: uniform ranges bound at graphics slots 1..15 (renderer_fake_gpu_test's nx_gpu_bind_uniform_range);
    // per command buffer like every SDL_GPU binding. Folded into a draw's uniform hash only when any is set.
    struct UbBind {
        const uint8_t* p{};
        uint32_t size{};
    };
    std::array<std::array<UbBind, 16>, 2> ub{};
    uint64_t ub_binds{};
    uint64_t ub_null{};  // nxreview1225: binds of GPU address 0 (a real GPU faults on the first read)
    uint64_t ub_hash() const {
        uint64_t h = 0;
        for (int s = 0; s < 2; ++s)
            for (uint32_t i = 1; i < 16; ++i)
                if (ub[s][i].p != nullptr) h = fnv(ub[s][i].p, ub[s][i].size, h ^ (uint64_t(s) << 8 | i)) + 1;
        return h;
    }
};
inline State& log() {
    static State s;
    return s;
}
// Content of what an indexed draw reads: its indices, and per vertex buffer the elements [vertex_offset,
// vertex_offset + max index] at the pipeline's pitch (buffer ids and batch offsets do not enter the hash).
inline void draw_hashes(State& l, Uint32 count, Uint32 first, Sint32 vertex_offset, uint64_t& ih, uint64_t& vh) {
    ih = vh = 0;
    if (l.index.buffer == nullptr) return;
    const auto& ib = obj(l.index.buffer).bytes;
    const size_t es = l.index_size == SDL_GPU_INDEXELEMENTSIZE_16BIT ? 2 : 4;
    const size_t at = l.index.offset + size_t{first} * es;
    if (at + size_t{count} * es > ib.size()) return;
    uint32_t max_index = 0;
    std::vector<uint32_t> idx(count);
    for (Uint32 i = 0; i < count; ++i) {
        uint32_t v = 0;
        std::memcpy(&v, ib.data() + at + i * es, es);
        idx[i] = v;
        max_index = v > max_index ? v : max_index;
    }
    ih = fnv(idx.data(), idx.size() * 4);
    vh = 0xBEEFull;
    for (size_t slot = 0; slot < l.vertex.size() && l.pipe_obj != nullptr && slot < l.pipe_obj->pitches.size(); ++slot) {
        const auto& b = l.vertex[slot];
        if (b.buffer == nullptr) continue;
        const auto& vb = obj(b.buffer).bytes;
        const size_t pitch = l.pipe_obj->pitches[slot];
        const size_t lo = b.offset + size_t(int64_t{vertex_offset}) * pitch, hi = lo + (size_t{max_index} + 1) * pitch;
        vh = hi <= vb.size() ? fnv(vb.data() + lo, hi - lo, vh) : vh ^ 0xDEAD;
    }
}
inline uint64_t samplers_hash(const SDL_GPUTextureSamplerBinding* s, Uint32 n, Uint32 first) {
    uint64_t h = 0x5A3Bull ^ first;
    for (Uint32 i = 0; i < n; ++i) {
        const uint64_t v[3] = {s[i].texture ? obj(s[i].texture).serial : 0, s[i].texture ? obj(s[i].texture).content : 0,
                               s[i].sampler ? obj(s[i].sampler).serial : 0};
        h = fnv(v, sizeof v, h);
    }
    return h;
}

}  // namespace fakegpu

extern "C" {
SDL_GPUDevice* SDL_CreateGPUDevice(SDL_GPUShaderFormat, bool, const char*) { return fakegpu::make<SDL_GPUDevice>(1); }
void SDL_DestroyGPUDevice(SDL_GPUDevice*) {}
const char* SDL_GetGPUDeviceDriver(SDL_GPUDevice*) { return "fake"; }
SDL_PropertiesID SDL_GetGPUDeviceProperties(SDL_GPUDevice*) { return 0; }
bool SDL_GPUTextureSupportsFormat(SDL_GPUDevice*, SDL_GPUTextureFormat, SDL_GPUTextureType, SDL_GPUTextureUsageFlags) {
    return true;
}
SDL_GPUTextureFormat SDL_GetGPUTextureFormatFromPixelFormat(SDL_PixelFormat) {
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}
SDL_GPUCommandBuffer* SDL_AcquireGPUCommandBuffer(SDL_GPUDevice*) {
    fakegpu::log().ub = {};
    return fakegpu::make<SDL_GPUCommandBuffer>(2);
}
bool SDL_SubmitGPUCommandBuffer(SDL_GPUCommandBuffer*) {
    ++fakegpu::log().submits;
    return true;
}
SDL_GPUFence* SDL_SubmitGPUCommandBufferAndAcquireFence(SDL_GPUCommandBuffer*) {
    ++fakegpu::log().submits;
    return fakegpu::make<SDL_GPUFence>(3);
}
bool SDL_QueryGPUFence(SDL_GPUDevice*, SDL_GPUFence*) { return true; }
void SDL_ReleaseGPUFence(SDL_GPUDevice*, SDL_GPUFence*) {}
bool SDL_WaitForGPUFences(SDL_GPUDevice*, bool, SDL_GPUFence* const*, Uint32) { return true; }
bool SDL_WaitForGPUIdle(SDL_GPUDevice*) { return true; }
void SDL_PushGPUDebugGroup(SDL_GPUCommandBuffer*, const char*) {}
void SDL_PopGPUDebugGroup(SDL_GPUCommandBuffer*) {}

SDL_GPUBuffer* SDL_CreateGPUBuffer(SDL_GPUDevice*, const SDL_GPUBufferCreateInfo* info) {
    return fakegpu::make<SDL_GPUBuffer>(4, info->size);
}
void SDL_ReleaseGPUBuffer(SDL_GPUDevice*, SDL_GPUBuffer*) {}
SDL_GPUTransferBuffer* SDL_CreateGPUTransferBuffer(SDL_GPUDevice*, const SDL_GPUTransferBufferCreateInfo* info) {
    return fakegpu::make<SDL_GPUTransferBuffer>(5, info->size);
}
void SDL_ReleaseGPUTransferBuffer(SDL_GPUDevice*, SDL_GPUTransferBuffer*) {}
void* SDL_MapGPUTransferBuffer(SDL_GPUDevice*, SDL_GPUTransferBuffer* t, bool) {
    return fakegpu::obj(t).bytes.data();
}
void SDL_UnmapGPUTransferBuffer(SDL_GPUDevice*, SDL_GPUTransferBuffer*) {}
SDL_GPUTexture* SDL_CreateGPUTexture(SDL_GPUDevice*, const SDL_GPUTextureCreateInfo* info) {
    auto* t = fakegpu::make<SDL_GPUTexture>(6);
    fakegpu::obj(t).w = info->width;
    fakegpu::obj(t).h = info->height;
    return t;
}
void SDL_ReleaseGPUTexture(SDL_GPUDevice*, SDL_GPUTexture*) {}
SDL_GPUSampler* SDL_CreateGPUSampler(SDL_GPUDevice*, const SDL_GPUSamplerCreateInfo*) {
    return fakegpu::make<SDL_GPUSampler>(7);
}
void SDL_ReleaseGPUSampler(SDL_GPUDevice*, SDL_GPUSampler*) {}
SDL_GPUShader* SDL_CreateGPUShader(SDL_GPUDevice*, const SDL_GPUShaderCreateInfo*) {
    return fakegpu::make<SDL_GPUShader>(8);
}
void SDL_ReleaseGPUShader(SDL_GPUDevice*, SDL_GPUShader*) {}
SDL_GPUGraphicsPipeline* SDL_CreateGPUGraphicsPipeline(SDL_GPUDevice*, const SDL_GPUGraphicsPipelineCreateInfo* info) {
    ++fakegpu::log().pipelines_created;
    auto* p = fakegpu::make<SDL_GPUGraphicsPipeline>(9);
    const auto& vi = info->vertex_input_state;
    for (Uint32 i = 0; i < vi.num_vertex_buffers; ++i) {
        const auto& d = vi.vertex_buffer_descriptions[i];
        auto& pitches = fakegpu::obj(p).pitches;
        if (pitches.size() <= d.slot) pitches.resize(d.slot + 1);
        pitches[d.slot] = d.pitch;
    }
    return p;
}
void SDL_ReleaseGPUGraphicsPipeline(SDL_GPUDevice*, SDL_GPUGraphicsPipeline*) {}
SDL_GPUComputePipeline* SDL_CreateGPUComputePipeline(SDL_GPUDevice*, const SDL_GPUComputePipelineCreateInfo*) {
    return fakegpu::make<SDL_GPUComputePipeline>(10);
}
void SDL_ReleaseGPUComputePipeline(SDL_GPUDevice*, SDL_GPUComputePipeline*) {}

SDL_GPUCopyPass* SDL_BeginGPUCopyPass(SDL_GPUCommandBuffer*) { return fakegpu::make<SDL_GPUCopyPass>(11); }
void SDL_EndGPUCopyPass(SDL_GPUCopyPass*) {}
void SDL_UploadToGPUBuffer(SDL_GPUCopyPass*, const SDL_GPUTransferBufferLocation* src, const SDL_GPUBufferRegion* dst,
                           bool) {
    auto& s = fakegpu::obj(src->transfer_buffer).bytes;
    auto& d = fakegpu::obj(dst->buffer).bytes;
    if (src->offset + dst->size <= s.size() && dst->offset + dst->size <= d.size())
        std::memcpy(d.data() + dst->offset, s.data() + src->offset, dst->size);
}
void SDL_UploadToGPUTexture(SDL_GPUCopyPass*, const SDL_GPUTextureTransferInfo* src, const SDL_GPUTextureRegion* dst,
                            bool) {
    // content = the uploaded bytes (4 per texel, bounded by the transfer buffer), per region
    const auto& b = fakegpu::obj(src->transfer_buffer).bytes;
    const size_t n = size_t{dst->w} * dst->h * (dst->d ? dst->d : 1) * 4;
    const size_t lo = src->offset < b.size() ? src->offset : b.size();
    const size_t hi = lo + n <= b.size() ? lo + n : b.size();
    const uint64_t where[4] = {dst->mip_level, dst->layer, dst->x, dst->y};
    auto& t = fakegpu::obj(dst->texture);
    t.content = fakegpu::fnv(b.data() + lo, hi - lo, fakegpu::fnv(where, sizeof where, t.content));
}
void SDL_DownloadFromGPUBuffer(SDL_GPUCopyPass*, const SDL_GPUBufferRegion*, const SDL_GPUTransferBufferLocation*) {}
void SDL_DownloadFromGPUTexture(SDL_GPUCopyPass*, const SDL_GPUTextureRegion*, const SDL_GPUTextureTransferInfo*) {}
void SDL_CopyGPUTextureToTexture(SDL_GPUCopyPass*, const SDL_GPUTextureLocation*, const SDL_GPUTextureLocation*, Uint32,
                                 Uint32, Uint32, bool) {}
void SDL_GenerateMipmapsForGPUTexture(SDL_GPUCommandBuffer*, SDL_GPUTexture*) {}

SDL_GPUComputePass* SDL_BeginGPUComputePass(SDL_GPUCommandBuffer*, const SDL_GPUStorageTextureReadWriteBinding*, Uint32,
                                            const SDL_GPUStorageBufferReadWriteBinding*, Uint32) {
    return fakegpu::make<SDL_GPUComputePass>(12);
}
void SDL_EndGPUComputePass(SDL_GPUComputePass*) {}
void SDL_BindGPUComputePipeline(SDL_GPUComputePass*, SDL_GPUComputePipeline*) {}
void SDL_BindGPUComputeStorageBuffers(SDL_GPUComputePass*, Uint32, SDL_GPUBuffer* const*, Uint32) {}
void SDL_DispatchGPUCompute(SDL_GPUComputePass*, Uint32, Uint32, Uint32) {}
void SDL_PushGPUComputeUniformData(SDL_GPUCommandBuffer*, Uint32, const void*, Uint32) {}

SDL_GPURenderPass* SDL_BeginGPURenderPass(SDL_GPUCommandBuffer*, const SDL_GPUColorTargetInfo* colors, Uint32 n,
                                          const SDL_GPUDepthStencilTargetInfo*) {
    ++fakegpu::log().render_passes;
    if (n != 0 && colors[0].texture) fakegpu::log().pass_widths.insert(fakegpu::obj(colors[0].texture).w);
    return fakegpu::make<SDL_GPURenderPass>(13);
}
void SDL_EndGPURenderPass(SDL_GPURenderPass*) {}
void SDL_BlitGPUTexture(SDL_GPUCommandBuffer*, const SDL_GPUBlitInfo*) { ++fakegpu::log().blits; }  // nxscalectl
void SDL_BindGPUGraphicsPipeline(SDL_GPURenderPass*, SDL_GPUGraphicsPipeline* p) {
    fakegpu::log().pipeline = p ? fakegpu::obj(p).serial : 0;
    fakegpu::log().pipe_obj = p ? &fakegpu::obj(p) : nullptr;
}
void SDL_BindGPUVertexBuffers(SDL_GPURenderPass*, Uint32 first, const SDL_GPUBufferBinding* b, Uint32 n) {
    auto& v = fakegpu::log().vertex;
    if (v.size() < first + n) v.resize(first + n);
    for (Uint32 i = 0; i < n; ++i) v[first + i] = b[i];
}
void SDL_BindGPUIndexBuffer(SDL_GPURenderPass*, const SDL_GPUBufferBinding* b, SDL_GPUIndexElementSize size) {
    fakegpu::log().index = *b;
    fakegpu::log().index_size = size;
}
void SDL_BindGPUVertexSamplers(SDL_GPURenderPass*, Uint32 first, const SDL_GPUTextureSamplerBinding* s, Uint32 n) {
    fakegpu::log().samplers_v = fakegpu::samplers_hash(s, n, first);
}
void SDL_BindGPUFragmentSamplers(SDL_GPURenderPass*, Uint32 first, const SDL_GPUTextureSamplerBinding* s, Uint32 n) {
    fakegpu::log().samplers_f = fakegpu::samplers_hash(s, n, first);
}
void SDL_PushGPUVertexUniformData(SDL_GPUCommandBuffer*, Uint32 slot, const void* data, Uint32 length) {
    fakegpu::log().uni_v = fakegpu::fnv(data, length, slot);
}
void SDL_PushGPUFragmentUniformData(SDL_GPUCommandBuffer*, Uint32 slot, const void* data, Uint32 length) {
    fakegpu::log().uni_f = fakegpu::fnv(data, length, slot);
}
void SDL_SetGPUViewport(SDL_GPURenderPass*, const SDL_GPUViewport*) {}
void SDL_SetGPUScissor(SDL_GPURenderPass*, const SDL_Rect*) {}
void SDL_SetGPUStencilReference(SDL_GPURenderPass*, Uint8) {}
void SDL_SetGPUBlendConstants(SDL_GPURenderPass*, SDL_FColor) {}
void SDL_DrawGPUIndexedPrimitives(SDL_GPURenderPass*, Uint32 num_indices, Uint32 num_instances, Uint32 first_index,
                                  Sint32 vertex_offset, Uint32 first_instance) {
    auto& l = fakegpu::log();
    uint64_t ih = 0, vh = 0;
    fakegpu::draw_hashes(l, num_indices, first_index, vertex_offset, ih, vh);
    // first_index / vertex_offset are batch positions: only the content they select is compared
    l.draws.push_back({l.pipeline, vh, ih, l.samplers_v * 31 + l.samplers_f, l.uni_v * 31 + l.uni_f, num_indices,
                       num_instances, 0, 0, l.ub_hash()});
    (void)first_instance;
}
}  // extern "C"

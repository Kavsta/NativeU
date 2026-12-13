#pragma once

#include "runtime/resident_slab.h"
#include <SDL3/SDL.h>
#include <memory>
#include <utility>
#include <vector>

namespace nwii::runtime::rslab {

// pm30: a resident vector's GPU home: its own buffer (offset 0) or a
// range of a slab buffer (NWIIU_RESIDENT_SLAB); `keep` owns either.
struct ResidentVertexBuffer {
    std::shared_ptr<void> keep;  // dedicated buffer or slab region
    SDL_GPUBuffer* buffer{};
    uint32_t offset{};
    explicit operator bool() const { return buffer != nullptr; }
};
// pm30 NWIIU_RESIDENT_SLAB (resident_slab.h): slab buffers for resident
// vertex data. Render thread only. Shared so region holders that outlive
// the WiiUGpu members only touch the allocator (buffers are released in
// ~WiiUGpu before the device).
struct SlabPool {
    SDL_GPUDevice* device{};
    rslab::Allocator alloc;
    std::vector<SDL_GPUBuffer*> buffers;
    uint64_t dedicated{}, dedicated_bytes{};  // live entries outside slabs
    SlabPool(SDL_GPUDevice* d, const rslab::Config& c) : device(d), alloc(c) {}
    void free(const rslab::Region& r) {
        if (!alloc.free(r)) return;
        if (r.slab < buffers.size() && buffers[r.slab] != nullptr) {
            if (device != nullptr) SDL_ReleaseGPUBuffer(device, buffers[r.slab]);
            buffers[r.slab] = nullptr;
        }
    }
    void release_all() {
        for (auto*& b : buffers) {
            if (b != nullptr && device != nullptr) SDL_ReleaseGPUBuffer(device, b);
            b = nullptr;
        }
        device = nullptr;
    }
};
struct SlabHold {  // one region; returned when the last owner drops
    std::shared_ptr<SlabPool> pool;
    rslab::Region region;
    SlabHold(std::shared_ptr<SlabPool> p, rslab::Region r) : pool(std::move(p)), region(r) {}
    SlabHold(const SlabHold&) = delete;
    SlabHold& operator=(const SlabHold&) = delete;
    ~SlabHold() { pool->free(region); }
};
inline ResidentVertexBuffer allocate_slab(std::shared_ptr<SlabPool>& owner,
                                         SDL_GPUDevice* device, const rslab::Config& config,
                                         uint32_t size) {
    if (!owner) owner = std::make_shared<SlabPool>(device, config);
    auto& pool = *owner;
    if (pool.device == nullptr) return {};
    bool created = false;
    const auto region = pool.alloc.alloc(size, &created);
    if (!region) return {};
    auto hold = std::make_shared<SlabHold>(owner, *region);
    if (pool.buffers.size() <= region->slab) pool.buffers.resize(region->slab + 1, nullptr);
    if (created || pool.buffers[region->slab] == nullptr) {
        SDL_GPUBufferCreateInfo info{};
        info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        info.size = pool.alloc.config().slab_bytes;
        pool.buffers[region->slab] = SDL_CreateGPUBuffer(device, &info);
        if (pool.buffers[region->slab] == nullptr) {
            return {};
        }
    }
    ResidentVertexBuffer r;
    r.keep = std::move(hold);
    r.buffer = pool.buffers[region->slab];
    r.offset = region->offset;
    return r;
}

} // namespace nwii::runtime::rslab

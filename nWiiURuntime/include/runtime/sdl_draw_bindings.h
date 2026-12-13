#pragma once

#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

namespace nwii::runtime {

// Only immutable, already uploaded resources within one pass. Never cache
// guest addresses. A reused GPU allocation can have a new byte offset.
class SdlDrawBindings {
    using Buffer = SDL_GPUBufferBinding;
    using Sample = SDL_GPUTextureSamplerBinding;
    bool enabled_;
    std::vector<Buffer> vertices_;
    std::vector<Sample> vs_, ps_;
    Buffer index_{};

    static bool equal(Buffer a, Buffer b) {
        return a.buffer == b.buffer && a.offset == b.offset;
    }
    static bool equal(Sample a, Sample b) {
        return a.texture == b.texture && a.sampler == b.sampler;
    }

    template<class T, class Bind>
    void update(std::vector<T>& prev, std::span<const T> next, Bind bind) {
        if (next.empty()) return;
        uint32_t first = 0;
        auto end = static_cast<uint32_t>(next.size());
        if (enabled_) {
            if (prev.size() == next.size()) {
                while (first < end && equal(prev[first], next[first])) ++first;
                if (first == end) return;
                while (end > first && equal(prev[end - 1], next[end - 1])) --end;
                // The prefix and suffix already match the live bindings.
                std::copy(next.begin() + first, next.begin() + end, prev.begin() + first);
            } else {
                prev.assign(next.begin(), next.end());
            }
        }
        bind(first, next.data() + first, end - first);
    }

public:
    static bool configured() {
        const auto* value = std::getenv("NWIIU_GPU_REUSE_BINDINGS");
        return value && *value && *value != '0';
    }
    explicit SdlDrawBindings(bool enabled = configured()) : enabled_(enabled) {}

    void reset() {
        vertices_.clear();
        vs_.clear();
        ps_.clear();
        index_ = {};
    }

    template<class BindVertices, class BindIndex>
    void geometry(std::span<const Buffer> buffers, Buffer index,
                  BindVertices bind_vertices, BindIndex bind_index) {
        update(vertices_, buffers, bind_vertices);
        if (!enabled_ || !equal(index_, index)) {
            bind_index(&index);
            index_ = index;
        }
    }

    void geometry(SDL_GPURenderPass* pass, std::span<const Buffer> buffers, Buffer index) {
        geometry(buffers, index,
            [pass](uint32_t first, const Buffer* data, uint32_t count) {
                SDL_BindGPUVertexBuffers(pass, first, data, count);
            },
            [pass](const Buffer* data) {
                SDL_BindGPUIndexBuffer(pass, data, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            });
    }

    template<class Bind>
    void samplers(bool vertex, std::span<const Sample> textures, Bind bind) {
        update(vertex ? vs_ : ps_, textures, bind);
    }
};

} // namespace nwii::runtime

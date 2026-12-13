#pragma once

#include "runtime/submission_profile.h"
#include "runtime/gx2_raster_state.h"
#include "runtime/gx2_sampler.h"
#include "runtime/sdl_draw_bindings.h"
#include "runtime/prepared_submission.h"
#include "runtime/sdl_vertex_slab.h"
#include "runtime/mp10_indices.h"
#include "runtime/latte_shader.h"
#include "runtime/gpu_stream.h"

#ifdef NWIIU_ENABLE_METAL
#include "runtime/msl_convert.h"
#include "runtime/mp10_metal_stages.h"
#endif
#include <SDL3/SDL.h>
#include <cstdlib>
#include <string>

#include <array>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <map>
#include <list>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace nwii::runtime {

class WiiUGpu {
public:
    struct Texture {
        SDL_GPUTexture* handle{};
        uint32_t width{};
        uint32_t height{};
        bool depth{};
        uint32_t component_map{0x00010203u};
        SDL_GPUSampler* sampler{};
    };

    struct Raster {
        RasterState state;
        Texture depth;
        DepthClear clear;
        uint8_t stencil_reference{};
        std::optional<ViewportDraw> viewport;
        std::optional<ScissorDraw> scissor;
    };

    struct VertexStream {
        uint32_t location{};
        SDL_GPUVertexElementFormat format{};
        uint32_t pitch{};
        std::vector<uint8_t> data;
        bool per_instance{};
        std::shared_ptr<const std::vector<uint8_t>> cached;

        std::span<const uint8_t> bytes() const {
            return cached ? std::span<const uint8_t>{*cached} : std::span<const uint8_t>{data};
        }
    };

    struct RectVertex {
        std::array<uint32_t, 4> position{};
        std::array<uint32_t, 4> varying{};
    };

    using DrawStorage = PreparedDrawStorage<VertexStream, Texture>;
    using RectQuad = std::array<RectVertex, 4>;

private:
    // Published packets have no spans into the guest or the draw scratch
    // arena. Cached geometry is immutable, transient streams copy their data.
    struct DrawPacket : DrawStorage {
        SDL_GPUGraphicsPipeline* pipeline{};
        Texture target{};
        std::optional<Raster> raster;
        uint32_t instances{};
        Mp10IndexOwner owner;
        std::vector<uint32_t> indices;
    };
    using Submission = PreparedSubmission<DrawPacket>;
    std::unique_ptr<Submission> submission_;

    void cancel_pending() noexcept {
        if (!command_) {
            commands_in_batch_ = 0;
            batch_gate_.flushed();
            return;
        }
        end_raster_pass();
        SDL_CancelGPUCommandBuffer(command_);
        command_ = nullptr;
        commands_in_batch_ = 0;
        batch_gate_.flushed();
    }

public:
    WiiUGpu() {
        if (const auto* value = std::getenv("NWIIU_BATCH_FLUSH")) {
            char* end = nullptr;
            const auto limit = std::strtoul(value, &end, 10);
            if (*end == 0 && limit >= 1 && limit <= kMaxBatchOperations)
                batch_limit_ = static_cast<uint32_t>(limit);
        }
        // Opt-in natural-pass alignment. NWIIU_BATCH_FLUSH remains the soft
        // threshold; NWIIU_BATCH_PASS_ALIGN=1 selects the 512-op hard cap, or
        // a number selects an explicit cap clamped to [soft, 512].
        batch_pass_align_cap_ = static_cast<uint32_t>(stream::parse_pass_align(
            std::getenv("NWIIU_BATCH_PASS_ALIGN"), batch_limit_,
            kMaxBatchOperations));
        const auto* backend = std::getenv("NWIIU_GPU_BACKEND");
        const bool metal = backend && std::strcmp(backend, "metal") == 0;
#ifndef NWIIU_ENABLE_METAL
        if (metal) throw std::runtime_error("Metal backend was not built");
#else
        metal_ = metal;
#endif
        const char* debug = std::getenv("NWIIU_GPU_DEBUG");
        const bool validation = !debug || std::strcmp(debug, "0") != 0;
        device_ = SDL_CreateGPUDevice(metal ? SDL_GPU_SHADERFORMAT_MSL
                                            : SDL_GPU_SHADERFORMAT_SPIRV,
                                      validation, metal ? "metal" : "vulkan");
        if (device_ == nullptr) {
            fail("SDL_CreateGPUDevice");
        }
        if (std::getenv("NWIIU_GPU_FALLBACK_TRACE"))
            std::fprintf(stderr,
                         "GPU-CONFIG driver=%s batch=%u pass_align_cap=%u debug=%d\n",
                         SDL_GetGPUDeviceDriver(device_), batch_limit_,
                         batch_pass_align_cap_, validation);
        depth_format_ = SDL_GPUTextureSupportsFormat(
            device_, SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT, SDL_GPU_TEXTURETYPE_2D,
            SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)
            ? SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT
            : SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter = SDL_GPU_FILTER_LINEAR;
        info.mag_filter = SDL_GPU_FILTER_LINEAR;
        info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        sampler_ = SDL_CreateGPUSampler(device_, &info);
        if (sampler_ == nullptr) {
            SDL_DestroyGPUDevice(device_);
            device_ = nullptr;
            fail("SDL_CreateGPUSampler");
        }
        info.min_filter = info.mag_filter = SDL_GPU_FILTER_NEAREST;
        info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        depth_sampler_ = SDL_CreateGPUSampler(device_, &info);
        if (depth_sampler_ == nullptr) {
            SDL_ReleaseGPUSampler(device_, sampler_);
            SDL_DestroyGPUDevice(device_);
            device_ = nullptr;
            fail("SDL_CreateGPUSampler depth");
        }
#ifdef NWIIU_ENABLE_METAL
        if (metal_) stages_.start(device_);
#endif
    }

    // Present and pipeline creation stay on the caller. Only the encoder
    // thread accesses a live command buffer, including copies and readbacks.
    void start_submission(bool serial) {
        if (submission_ || command_) throw std::logic_error("GPU submission already active");
        submission_ = std::make_unique<Submission>([this](DrawPacket& p) {
            submission_profile::Scope<submission_profile::Encode> profile;
            encode_draw(p.pipeline, p.target, p.streams,
                        p.owner ? std::span<const uint32_t>(*p.owner)
                                : std::span<const uint32_t>(p.indices),
                        p.vertex, p.fragment, p.vertex_textures, p.textures,
                        p.raster ? &*p.raster : nullptr, p.instances, p.owner);
        }, [this]() noexcept { cancel_pending(); }, serial);
    }

    bool prepared() const { return submission_ != nullptr; }
    void stop_submission() noexcept { submission_.reset(); }

    void submit_pending() {
        if (submission_) submission_->sync([this] { flush(); });
        else flush();
    }

    void wait_idle() {
        submit_pending();
        if (!SDL_WaitForGPUIdle(device_)) {
            fail("SDL_WaitForGPUIdle");
        }
    }

    ~WiiUGpu() {
        submission_.reset();
#ifdef NWIIU_ENABLE_METAL
        stages_.stop();
#endif
        cancel_pending();
        SDL_WaitForGPUIdle(device_);
        for (const auto& [key, pipeline] : pipelines_) {
            static_cast<void>(key);
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        if (resident_buffers_) {
            std::fprintf(stderr,
                         "GPU-GEOMETRY-CACHE matches=%llu lookups=%llu reused_bytes=%llu resident_bytes=%zu entries=%zu\n",
                         static_cast<unsigned long long>(geometry_matches_),
                         static_cast<unsigned long long>(geometry_lookups_),
                         static_cast<unsigned long long>(geometry_reused_bytes_),
                         geometry_resident_bytes_, geometry_cache_.size());
        }
        if (merge_render_passes_) {
            std::fprintf(stderr, "GPU-RENDER-PASSES started=%llu reused=%llu\n",
                         static_cast<unsigned long long>(render_passes_started_),
                         static_cast<unsigned long long>(render_passes_reused_));
        }
        for (const auto& [hash, buffer] : geometry_cache_) {
            if (!buffer.slab.keep) SDL_ReleaseGPUBuffer(device_, buffer.handle);
        }
        geometry_cache_.clear();
        if (slab_pool_) slab_pool_->release_all();
        for (auto* sampler : pixel_samplers_) {
            if (sampler) SDL_ReleaseGPUSampler(device_, sampler);
        }
        SDL_ReleaseGPUSampler(device_, depth_sampler_);
        SDL_ReleaseGPUSampler(device_, sampler_);
        SDL_DestroyGPUDevice(device_);
    }

    WiiUGpu(const WiiUGpu&) = delete;
    WiiUGpu& operator=(const WiiUGpu&) = delete;

    Texture create_target(uint32_t width, uint32_t height,
                          std::span<const uint8_t> pixels = {}) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                     SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = width;
        info.height = height;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        auto* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            fail("SDL_CreateGPUTexture target");
        }
        Texture result{texture, width, height};
        if (!pixels.empty()) {
            upload(result, pixels);
        }
        return result;
    }

    // Textures are 2D and have a single mip level. Share the 3 x 3
    // address mode pairs and 2 x 2 min/mag filters across all texture views.
    SDL_GPUSampler* pixel_sampler(uint32_t word0) {
        const auto desc = decode_gx2_sampler(word0, 0, 0);
        const auto u = sampler_address(desc.clamp_x);
        const auto v = sampler_address(desc.clamp_y);
        const size_t key = (static_cast<size_t>(u) * 3 + static_cast<size_t>(v)) * 4 +
                           (desc.min_linear ? 2 : 0) + (desc.mag_linear ? 1 : 0);
        auto& result = pixel_samplers_[key];
        if (result) return result;
        const auto address = [](SamplerAddress mode) {
            switch (mode) {
            case SamplerAddress::repeat: return SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
            case SamplerAddress::mirrored_repeat:
                return SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT;
            default: return SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            }
        };
        SDL_GPUSamplerCreateInfo info{};
        info.address_mode_u = address(u);
        info.address_mode_v = address(v);
        info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        info.min_filter = desc.min_linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        info.mag_filter = desc.mag_linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        result = SDL_CreateGPUSampler(device_, &info);
        if (!result) fail("SDL_CreateGPUSampler pixel");
        return result;
    }

    Texture create_texture(uint32_t width, uint32_t height,
                           std::span<const uint8_t> pixels = {}, bool srgb = false) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = srgb ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
                           : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = width;
        info.height = height;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        auto* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            fail("SDL_CreateGPUTexture sampled");
        }
        Texture result{texture, width, height};
        if (!pixels.empty()) {
            upload(result, pixels);
        }
        return result;
    }

    // Queue only fresh immutable images. Updates, render targets and borrowed
    // spans continue to synchronize. release() drains outstanding host work.
    Texture create_sampled_image(uint32_t width, uint32_t height,
                                 std::vector<uint8_t>&& pixels, bool srgb) {
        static const bool enabled =
            raster_state_enabled(std::getenv("NWIIU_PREPARED_UPLOADS"));
        if (!enabled || !submission_ || pixels.empty())
            return create_texture(width, height, pixels, srgb);
        const auto image = create_texture(width, height, {}, srgb);
        try {
            submission_->upload(std::move(pixels),
                [this, image](std::span<const uint8_t> data) {
                    encode_upload(image, data);
                });
        } catch (...) {
            SDL_ReleaseGPUTexture(device_, image.handle);
            throw;
        }
        return image;
    }

    void copy_texture(Texture source, Texture destination) {
        auto encode = [&] { encode_copy_texture(source, destination); };
        if (submission_) submission_->sync(encode);
        else encode();
    }

private:
    void encode_copy_texture(Texture source, Texture destination) {
        align_before_boundary();
        end_raster_pass();
        auto* command = command_buffer();
        auto* pass = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureLocation src{source.handle, 0, 0, 0, 0, 0};
        const SDL_GPUTextureLocation dst{destination.handle, 0, 0, 0, 0, 0};
        SDL_CopyGPUTextureToTexture(pass, &src, &dst, source.width,
                                    source.height, 1, false);
        SDL_EndGPUCopyPass(pass);
        finish_operation();
    }

public:

    Texture create_depth_target(uint32_t width, uint32_t height) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = depth_format_;
        info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
                     SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = width;
        info.height = height;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        auto* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            fail("SDL_CreateGPUTexture depth target");
        }
        return {texture, width, height, true};
    }

    void clear_depth(Texture depth, const DepthClear& clear) {
        auto encode = [&] { encode_clear_depth(depth, clear); };
        if (submission_) submission_->sync(encode);
        else encode();
    }

private:
    void encode_clear_depth(Texture depth, const DepthClear& clear) {
        align_before_boundary();
        end_raster_pass();
        auto* command = command_buffer();
        const auto info = depth_target_info(depth, clear);
        auto* pass = SDL_BeginGPURenderPass(command, nullptr, 0, &info);
        SDL_EndGPURenderPass(pass);
        finish_operation();
    }

public:

    void upload(Texture texture, std::span<const uint8_t> pixels) {
        auto encode = [&] { encode_upload(texture, pixels); };
        if (submission_) submission_->sync(encode);
        else encode();
    }

private:
    void encode_upload(Texture texture, std::span<const uint8_t> pixels) {
        align_before_boundary();
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                         pixels.size());
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_MapGPUTransferBuffer texture");
        }
        std::memcpy(mapped, pixels.data(), pixels.size());
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        end_raster_pass();
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureTransferInfo source{
            transfer, 0, texture.width, texture.height};
        const SDL_GPUTextureRegion destination{
            texture.handle, 0, 0, 0, 0, 0, texture.width, texture.height, 1};
        SDL_UploadToGPUTexture(copy, &source, &destination, false);
        SDL_EndGPUCopyPass(copy);
        finish_operation();
        // no wait_idle(): SDL_GPU defers the release of an in-flight
        // transfer buffer until the copy has finished, and the queue orders
        // the copy before later draws. (A device-wide wait per upload was
        // ~10% of the title frame.)
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
    }

public:

    void release(Texture texture) {
        if (texture.handle != nullptr) {
            if (submission_) {
                try {
                    submission_->drain();
                } catch (...) {
                    // Stop the consumer before releasing resources on error.
                    submission_.reset();
                    throw;
                }
            }
            bindings_.reset();
            SDL_ReleaseGPUTexture(device_, texture.handle);
        }
    }

    void clear(Texture target, const std::array<float, 4>& color) {
        auto encode = [&] { encode_clear(target, color); };
        if (submission_) submission_->sync(encode);
        else encode();
    }

private:
    void encode_clear(Texture target, const std::array<float, 4>& color) {
        align_before_boundary();
        end_raster_pass();
        auto* command = command_buffer();
        const SDL_GPUColorTargetInfo info{
            target.handle, 0, 0,
            {color[0], color[1], color[2], color[3]},
            SDL_GPU_LOADOP_CLEAR, SDL_GPU_STOREOP_STORE,
            nullptr, 0, 0, false, false, 0, 0};
        auto* pass = SDL_BeginGPURenderPass(command, &info, 1, nullptr);
        SDL_EndGPURenderPass(pass);
        finish_operation();
    }

public:

    // Consume scratch arrays only after pipeline selection and validation.
    // Callers must rebuild scratch on the next draw, even after a fallback.
    void draw_prepared(const std::tuple<uint32_t, uint32_t, uint32_t>& key,
                       const LatteTranslation& translated, Texture target,
                       DrawStorage& data, std::span<const uint32_t> indices,
                       const Raster* raster, uint32_t instances, const Mp10IndexOwner& owner) {
        issue_draw(key, translated, target, data.streams, indices, data.vertex, data.fragment,
                   data.vertex_textures, data.textures, raster, instances, owner, &data);
    }

    void draw(const std::tuple<uint32_t, uint32_t, uint32_t>& key,
              const LatteTranslation& translated, Texture target,
              std::span<const VertexStream> streams,
              std::span<const uint32_t> indices,
              std::span<const uint32_t> vertex_uniforms,
              std::span<const uint32_t> fragment_uniforms,
              std::span<const Texture> vertex_sampled,
              std::span<const Texture> sampled, const Raster* raster = nullptr,
              uint32_t instances = 1, const Mp10IndexOwner& owner = {}) {
        issue_draw(key, translated, target, streams, indices, vertex_uniforms, fragment_uniforms,
                   vertex_sampled, sampled, raster, instances, owner, nullptr);
    }

private:
    void issue_draw(const std::tuple<uint32_t, uint32_t, uint32_t>& key,
              const LatteTranslation& translated, Texture target,
              std::span<const VertexStream> streams,
              std::span<const uint32_t> indices,
              std::span<const uint32_t> vertex_uniforms,
              std::span<const uint32_t> fragment_uniforms,
              std::span<const Texture> vertex_sampled,
              std::span<const Texture> sampled, const Raster* raster,
              uint32_t instances, const Mp10IndexOwner& owner,
              DrawStorage* transfer) {
        auto* pipeline = graphics_pipeline(key, translated, streams, raster);
        if (!submission_) {
            submission_profile::Scope<submission_profile::InlineEncode> profile;
            encode_draw(pipeline, target, streams, indices, vertex_uniforms,
                        fragment_uniforms, vertex_sampled, sampled, raster, instances, owner);
            return;
        }
        submission_->submit([&](DrawPacket& p) {
            p.pipeline = pipeline;
            p.target = target;
            if (raster) p.raster = *raster;
            else p.raster.reset();
            p.instances = instances;
            if (owner && owner->data() == indices.data() && owner->size() == indices.size()) {
                p.owner = owner;
            } else {
                p.owner.reset();
                p.indices.assign(indices.begin(), indices.end());
            }
            if (transfer) {
                p.exchange(*transfer);
            } else {
                p.streams.assign(streams.begin(), streams.end());
                p.vertex.assign(vertex_uniforms.begin(), vertex_uniforms.end());
                p.fragment.assign(fragment_uniforms.begin(), fragment_uniforms.end());
                p.vertex_textures.assign(vertex_sampled.begin(), vertex_sampled.end());
                p.textures.assign(sampled.begin(), sampled.end());
            }
        });
    }

private:
    void encode_draw(SDL_GPUGraphicsPipeline* pipeline, Texture target,
                     std::span<const VertexStream> streams,
                     std::span<const uint32_t> indices,
                     std::span<const uint32_t> vertex_uniforms,
                     std::span<const uint32_t> fragment_uniforms,
                     std::span<const Texture> vertex_sampled,
                     std::span<const Texture> sampled, const Raster* raster,
                     uint32_t instances, const Mp10IndexOwner& owner) {
        align_before_draw(target, raster);
        auto* command = command_buffer();
        GeometryUpload geometry(device_, vertex_bindings_, streams.size());
        prepare_geometry(command, streams, indices, geometry, owner);

        SDL_PushGPUVertexUniformData(
            command, 0, vertex_uniforms.data(),
            static_cast<uint32_t>(vertex_uniforms.size_bytes()));
        SDL_PushGPUFragmentUniformData(
            command, 0, fragment_uniforms.data(),
            static_cast<uint32_t>(fragment_uniforms.size_bytes()));
        const SDL_GPUColorTargetInfo color{
            target.handle, 0, 0, {}, SDL_GPU_LOADOP_LOAD,
            SDL_GPU_STOREOP_STORE, nullptr, 0, 0, false, false, 0, 0};
        auto* pass = raster_pass(command, color, target, raster);
        if (pipeline != bound_pipeline_) {
            SDL_BindGPUGraphicsPipeline(pass, pipeline);
            bindings_.reset();
            bound_pipeline_ = pipeline;
        }
        bindings_.geometry(pass, geometry.vertices, geometry.indices);
        bind_samplers(pass, vertex_sampled, sampled);
        SDL_DrawGPUIndexedPrimitives(pass, indices.size(), instances, 0, 0, 0);
        finish_draw();
        trim_geometry_cache();
    }

public:
    void draw_rects(
        const std::tuple<uint32_t, uint32_t, uint32_t>& key,
        const LatteTranslation& translated, Texture target,
        std::span<const VertexStream> streams,
        std::span<const RectQuad> rects,
        std::span<const uint32_t> base_vertex_uniforms,
        std::span<const uint32_t> fragment_uniforms,
        std::span<const Texture> vertex_sampled,
        std::span<const Texture> sampled, const Raster* raster = nullptr,
        uint32_t instances = 1) {
        auto encode = [&] {
            encode_draw_rects(key, translated, target, streams, rects,
                              base_vertex_uniforms, fragment_uniforms,
                              vertex_sampled, sampled, raster, instances);
        };
        if (submission_) {
            submission_->sync([&] {
                submission_profile::Scope<submission_profile::Encode> profile;
                encode();
            });
        } else {
            submission_profile::Scope<submission_profile::InlineEncode> profile;
            encode();
        }
    }

private:
    void encode_draw_rects(
        const std::tuple<uint32_t, uint32_t, uint32_t>& key,
        const LatteTranslation& translated, Texture target,
        std::span<const VertexStream> streams,
        std::span<const RectQuad> rects,
        std::span<const uint32_t> base_vertex_uniforms,
        std::span<const uint32_t> fragment_uniforms,
        std::span<const Texture> vertex_sampled,
        std::span<const Texture> sampled, const Raster* raster = nullptr,
        uint32_t instances = 1) {
        if (base_vertex_uniforms.size() < 8 * 4) {
            throw std::runtime_error("short GX2 rect vertex uniform table");
        }
        align_before_draw(target, raster);
        auto* pipeline = graphics_pipeline(key, translated, streams, raster);
        constexpr std::array<uint32_t, 6> quad_indices{0, 1, 2, 1, 2, 3};
        auto* command = command_buffer();
        GeometryUpload geometry(device_, vertex_bindings_, streams.size());
        prepare_geometry(command, streams, quad_indices, geometry);

        SDL_PushGPUFragmentUniformData(
            command, 0, fragment_uniforms.data(),
            static_cast<uint32_t>(fragment_uniforms.size_bytes()));
        const SDL_GPUColorTargetInfo color{
            target.handle, 0, 0, {}, SDL_GPU_LOADOP_LOAD,
            SDL_GPU_STOREOP_STORE, nullptr, 0, 0, false, false, 0, 0};
        auto* pass = raster_pass(command, color, target, raster);
        if (pipeline != bound_pipeline_) {
            SDL_BindGPUGraphicsPipeline(pass, pipeline);
            bindings_.reset();
            bound_pipeline_ = pipeline;
        }
        bindings_.geometry(pass, geometry.vertices, geometry.indices);
        bind_samplers(pass, vertex_sampled, sampled);

        std::vector<uint32_t> vertex_uniforms(base_vertex_uniforms.begin(),
                                              base_vertex_uniforms.end());
        for (const auto& rect : rects) {
            for (size_t vertex = 0; vertex < rect.size(); ++vertex) {
                std::copy(rect[vertex].position.begin(),
                          rect[vertex].position.end(),
                          vertex_uniforms.begin() + vertex * 4);
                std::copy(rect[vertex].varying.begin(),
                          rect[vertex].varying.end(),
                          vertex_uniforms.begin() + (4 + vertex) * 4);
            }
            SDL_PushGPUVertexUniformData(
                command, 0, vertex_uniforms.data(),
                static_cast<uint32_t>(vertex_uniforms.size() *
                                      sizeof(uint32_t)));
            SDL_DrawGPUIndexedPrimitives(pass, quad_indices.size(), instances, 0, 0,
                                         0);
        }
        finish_draw();
        trim_geometry_cache();
    }

public:

    std::vector<uint8_t> download(Texture texture) {
        if (!submission_) return encode_download(texture);
        std::vector<uint8_t> result;
        submission_->sync([&] { result = encode_download(texture); });
        return result;
    }

private:
    std::vector<uint8_t> encode_download(Texture texture) {
        align_before_boundary();
        end_raster_pass();
        const size_t size = static_cast<size_t>(texture.width) *
                            texture.height * 4;
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
                                         size);
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureRegion source{texture.handle, 0, 0, 0, 0, 0,
                                          texture.width, texture.height, 1};
        const SDL_GPUTextureTransferInfo destination{
            transfer, 0, texture.width, texture.height};
        SDL_DownloadFromGPUTexture(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);
        flush();
        if (!SDL_WaitForGPUIdle(device_)) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_WaitForGPUIdle");
        }
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_MapGPUTransferBuffer download");
        }
        std::vector<uint8_t> pixels(size);
        std::memcpy(pixels.data(), mapped, size);
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        return pixels;
    }

public:
    struct AsyncReadback {
        SDL_GPUTransferBuffer* transfer{};
        SDL_GPUFence* fence{};
        size_t size{};
    };

    void begin_download(Texture texture, AsyncReadback& read) {
        auto encode = [&] { encode_begin_download(texture, read); };
        if (submission_) submission_->sync(encode);
        else encode();
    }

private:
    void encode_begin_download(Texture texture, AsyncReadback& read) {
        align_before_boundary();
        if (read.fence != nullptr) {
            throw std::logic_error("scan readback is still in flight");
        }
        const size_t size = size_t{texture.width} * texture.height * 4;
        if (read.size != size) {
            auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, size);
            if (read.transfer != nullptr) {
                SDL_ReleaseGPUTransferBuffer(device_, read.transfer);
            }
            read.transfer = transfer;
            read.size = size;
        }
        end_raster_pass();
        auto* command = command_buffer();
        auto* pass = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureRegion source{texture.handle, 0, 0, 0, 0, 0,
                                          texture.width, texture.height, 1};
        const SDL_GPUTextureTransferInfo dest{read.transfer, 0, texture.width, texture.height};
        SDL_DownloadFromGPUTexture(pass, &source, &dest);
        SDL_EndGPUCopyPass(pass);
        command_ = nullptr;
        commands_in_batch_ = 0;
        batch_gate_.flushed();
        read.fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
        if (read.fence == nullptr) {
            fail("SDL_SubmitGPUCommandBufferAndAcquireFence");
        }
    }

public:

    bool download_ready(const AsyncReadback& read) const {
        return SDL_QueryGPUFence(device_, read.fence);
    }

    template <class Consume>
    void finish_download(AsyncReadback& read, Consume&& consume) {
        if (!SDL_QueryGPUFence(device_, read.fence)) {
            submission_profile::Scope<submission_profile::Fence> profile;
            if (!SDL_WaitForGPUFences(device_, true, &read.fence, 1))
                fail("SDL_WaitForGPUFences");
        }
        SDL_ReleaseGPUFence(device_, read.fence);
        read.fence = nullptr;
        const auto* pixels = static_cast<const uint8_t*>(
            SDL_MapGPUTransferBuffer(device_, read.transfer, false));
        if (pixels == nullptr) {
            fail("SDL_MapGPUTransferBuffer scan");
        }
        try {
            consume(std::span<const uint8_t>{pixels, read.size});
        } catch (...) {
            SDL_UnmapGPUTransferBuffer(device_, read.transfer);
            throw;
        }
        SDL_UnmapGPUTransferBuffer(device_, read.transfer);
    }

    void release_download(AsyncReadback& read) {
        if (read.fence != nullptr) {
            SDL_ReleaseGPUFence(device_, read.fence);
        }
        if (read.transfer != nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, read.transfer);
        }
        read = {};
    }

private:
    void bind_samplers(SDL_GPURenderPass* pass, std::span<const Texture> vertex,
                       std::span<const Texture> fragment) {
        const auto bind = [&](bool vs, std::span<const Texture> textures, auto apply) {
            if (textures.empty()) return;
            sampler_bindings_.clear();
            sampler_bindings_.reserve(textures.size());
            for (const auto& texture : textures)
                sampler_bindings_.push_back(sample_binding(texture));
            bindings_.samplers(vs, sampler_bindings_, [&](uint32_t first, const auto* data, uint32_t n) {
                apply(pass, first, data, n);
            });
        };
        bind(true, vertex, SDL_BindGPUVertexSamplers);
        bind(false, fragment, SDL_BindGPUFragmentSamplers);
    }

    struct GeometryUpload {
        SDL_GPUDevice* device;
        SDL_GPUCopyPass* copy{};
        std::vector<SDL_GPUBufferBinding>& vertices;
        SDL_GPUBufferBinding indices{};
        std::vector<SDL_GPUBuffer*> transient_buffers;
        std::vector<SDL_GPUTransferBuffer*> transfers;

        GeometryUpload(SDL_GPUDevice* owner, std::vector<SDL_GPUBufferBinding>& scratch,
                       size_t streams) : device(owner), vertices(scratch) {
            vertices.clear();
            vertices.reserve(streams);
        }
        ~GeometryUpload() {
            end_copy();
            for (auto* transfer : transfers) {
                SDL_ReleaseGPUTransferBuffer(device, transfer);
            }
            for (auto* buffer : transient_buffers) {
                SDL_ReleaseGPUBuffer(device, buffer);
            }
        }
        void end_copy() {
            if (copy != nullptr) {
                SDL_EndGPUCopyPass(copy);
                copy = nullptr;
            }
        }
    };

    struct ResidentBuffer {
        SDL_GPUBuffer* handle;
        SDL_GPUBufferUsageFlags usage;
        // The owner keeps the complete span alive, even after guest cache eviction.
        std::shared_ptr<const void> owner;
        std::span<const uint8_t> contents;
        std::list<uint64_t>::iterator recency;
        rslab::ResidentVertexBuffer slab;
    };

    // A small front cache keeps hot immutable owners off the hash-table path.
    // The owning map has stable addresses and evictions invalidate both indexes.
    const ResidentBuffer*& recent_geometry(const void* owner) {
        const auto key = reinterpret_cast<uintptr_t>(owner);
        return recent_buffers_[((key >> 4) ^ (key >> 16)) & (recent_buffers_.size() - 1)];
    }

    static uint64_t geometry_hash(SDL_GPUBufferUsageFlags usage,
                                  std::span<const uint8_t> data) {
        uint64_t hash = 14695981039346656037ull ^ usage ^ (uint64_t{data.size()} << 8);
        // Break the long multiply dependency into four independent lanes.
        // Cache hits still require an exact comparison of the entire buffer.
        static const bool parallel_hash = [] {
            const char* value = std::getenv("NWIIU_GEOMETRY_HASH4");
            return value && std::strcmp(value, "1") == 0;
        }();
        if (parallel_hash && data.size() >= 32) {
            uint64_t lanes[4]{hash, hash + 1, hash + 2, hash + 3};
            do {
                uint64_t words[4];
                std::memcpy(words, data.data(), sizeof(words));
                for (size_t i = 0; i < 4; ++i)
                    lanes[i] = (lanes[i] ^ words[i]) * 1099511628211ull;
                data = data.subspan(sizeof(words));
            } while (data.size() >= 32);
            for (auto lane : lanes) hash = (hash ^ lane) * 1099511628211ull;
        }
        while (data.size() >= sizeof(uint64_t)) {
            uint64_t word{};
            std::memcpy(&word, data.data(), sizeof(word));
            hash = (hash ^ word) * 1099511628211ull;
            data = data.subspan(sizeof(word));
        }
        for (const uint8_t byte : data) {
            hash = (hash ^ byte) * 1099511628211ull;
        }
        return hash;
    }

    SDL_GPUBufferBinding geometry_buffer(SDL_GPUCommandBuffer* command,
                                         GeometryUpload& upload,
                                         SDL_GPUBufferUsageFlags usage,
                                         std::span<const uint8_t> bytes,
                                         const std::shared_ptr<const void>& decoded = {}) {
        constexpr size_t max_cached_buffer = 2u << 20;
        const bool eligible = resident_buffers_ && !bytes.empty() &&
                              bytes.size() <= max_cached_buffer;
        uint64_t hash = 0;
        bool cache_miss = false;
        if (eligible) {
            ++geometry_lookups_;
            const auto reuse = [&](const ResidentBuffer& entry) {
                geometry_lru_.splice(geometry_lru_.end(), geometry_lru_, entry.recency);
                ++geometry_matches_;
                geometry_reused_bytes_ += bytes.size();
                return SDL_GPUBufferBinding{entry.handle, entry.slab.offset};
            };
            // Gx2VertexCache rechecks raw guest bytes on every draw. Its
            // immutable decoded vectors live until the last owner lets go.
            // Retaining that owner prevents pointer reuse after guest writes.
            if (decoded) {
                auto& entry = recent_geometry(decoded.get());
                if (!entry || entry->owner.get() != decoded.get()) {
                    const auto match = decoded_buffers_.find(decoded.get());
                    entry = match == decoded_buffers_.end() ? nullptr : match->second;
                }
                if (entry && entry->usage == usage && entry->contents.data() == bytes.data() &&
                    entry->contents.size() == bytes.size()) return reuse(*entry);
            }
            const auto match = [&](uint64_t key) -> const ResidentBuffer* {
                const auto found = geometry_cache_.find(key);
                cache_miss = found == geometry_cache_.end();
                if (cache_miss) return nullptr;
                const auto& entry = found->second;
                if (entry.usage != usage || entry.contents.size() != bytes.size() ||
                    std::memcmp(entry.contents.data(), bytes.data(), bytes.size()) != 0)
                    return nullptr;
                return &entry;
            };
            // Index draws often reuse large immutable buffers. Sample only to
            // locate a candidate, then compare every byte. A collision gets
            // the ordinary full hash, so both buffers can stay resident.
            if (usage == SDL_GPU_BUFFERUSAGE_INDEX && bytes.size() >= 512 &&
                mp10_fast_indices()) {
                hash = bytes.size() ^ 0x89fb8c67d5a9bc53ull;
                for (size_t i = 0; i < 8; ++i) {
                    uint64_t word;
                    std::memcpy(&word, bytes.data() + i * (bytes.size() - 8) / 7, 8);
                    hash = (hash ^ word) * 1099511628211ull;
                }
                if (const auto* entry = match(hash)) return reuse(*entry);
            }
            if (!cache_miss) {
                hash = geometry_hash(usage, bytes);
                if (const auto* entry = match(hash)) return reuse(*entry);
            }
        }
        if (upload.copy == nullptr) {
            end_raster_pass();
            upload.transient_buffers.reserve(upload.vertices.capacity() + 1);
            upload.transfers.reserve(upload.vertices.capacity() + 1);
            upload.copy = SDL_BeginGPUCopyPass(command);
        }
        // Pack immutable vertex streams only. An evicted region can be
        // reused by a later ordered copy, never by cycling the whole slab.
        auto slab = cache_miss && slab_cfg_.on && usage == SDL_GPU_BUFFERUSAGE_VERTEX
            ? rslab::allocate_slab(slab_pool_, device_, slab_cfg_, static_cast<uint32_t>(bytes.size()))
            : rslab::ResidentVertexBuffer{};
        auto [buffer, transfer] = upload_buffer(upload.copy, usage, bytes, slab);
        upload.transfers.push_back(transfer);
        if (!slab) upload.transient_buffers.push_back(buffer);
        if (cache_miss) {
            geometry_lru_.push_back(hash);
            try {
                const auto recency = std::prev(geometry_lru_.end());
                auto owner = decoded;
                if (!owner) {
                    auto copy = std::make_shared<const std::vector<uint8_t>>(bytes.begin(), bytes.end());
                    bytes = *copy;
                    owner = std::move(copy);
                }
                const auto entry = geometry_cache_.emplace(hash, ResidentBuffer{
                    buffer, usage, std::move(owner), bytes, recency, slab}).first;
                if (decoded) decoded_buffers_.emplace(decoded.get(), &entry->second);
            } catch (...) {
                geometry_cache_.erase(hash);
                geometry_lru_.pop_back();
                throw;
            }
            geometry_resident_bytes_ += bytes.size();
            if (!slab) upload.transient_buffers.pop_back();
        }
        return {buffer, slab.offset};
    }

    void prepare_geometry(SDL_GPUCommandBuffer* command,
                          std::span<const VertexStream> streams,
                          std::span<const uint32_t> indices, GeometryUpload& upload,
                          const Mp10IndexOwner& index_owner = {}) {
        for (const auto& stream : streams) {
            upload.vertices.push_back(
                geometry_buffer(command, upload, SDL_GPU_BUFFERUSAGE_VERTEX, stream.bytes(), stream.cached));
        }
        const auto index_bytes = std::span<const uint8_t>{
            reinterpret_cast<const uint8_t*>(indices.data()), indices.size_bytes()};
        // Expanded primitives and transient indices still use content matching.
        const bool owned = index_owner && index_owner->data() == indices.data() &&
                           index_owner->size() == indices.size();
        upload.indices = geometry_buffer(command, upload, SDL_GPU_BUFFERUSAGE_INDEX,
                                         index_bytes, owned ? index_owner : nullptr);
        upload.end_copy();
    }

    void trim_geometry_cache() {
        constexpr size_t max_resident_bytes = 64u << 20;
        constexpr size_t max_entries = 4096;
        while (geometry_resident_bytes_ > max_resident_bytes ||
               geometry_cache_.size() > max_entries) {
            const auto entry = geometry_cache_.find(geometry_lru_.front());
            auto& recent = recent_geometry(entry->second.owner.get());
            if (recent == &entry->second) recent = nullptr;
            decoded_buffers_.erase(entry->second.owner.get());
            geometry_resident_bytes_ -= entry->second.contents.size();
            // The draw has bound the buffer, so SDL retains it until GPU completion.
            bindings_.reset();
            if (!entry->second.slab.keep) SDL_ReleaseGPUBuffer(device_, entry->second.handle);
            geometry_cache_.erase(entry);
            geometry_lru_.pop_front();
        }
    }

    [[noreturn]] static void fail(const char* operation) {
        throw std::runtime_error(std::string{operation} + ": " +
                                 SDL_GetError());
    }

    SDL_GPUCommandBuffer* command_buffer() {
        if (command_ == nullptr) {
            command_ = SDL_AcquireGPUCommandBuffer(device_);
            if (command_ == nullptr) {
                fail("SDL_AcquireGPUCommandBuffer");
            }
        }
        return command_;
    }

    void finish_operation() {
        ++commands_in_batch_;
        const auto* why = batch_gate_.after_entry(
            0, commands_in_batch_,
            stream::BatchCaps{std::numeric_limits<size_t>::max(), batch_limit_,
                              batch_pass_align_cap_, 0});
        if (why != nullptr) {
            flush();
        }
    }

    void flush() {
        if (command_ == nullptr) {
            commands_in_batch_ = 0;
            batch_gate_.flushed();
            return;
        }
        end_raster_pass();
        auto* command = command_;
        command_ = nullptr;
        commands_in_batch_ = 0;
        batch_gate_.flushed();
        if (!SDL_SubmitGPUCommandBuffer(command)) {
            fail("SDL_SubmitGPUCommandBuffer");
        }
    }

    SDL_GPUCommandBuffer* command_{};
    size_t commands_in_batch_{};

    SDL_GPUTransferBuffer* transfer_buffer(SDL_GPUTransferBufferUsage usage,
                                            size_t size) {
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = usage;
        info.size = static_cast<uint32_t>(size);
        auto* transfer = SDL_CreateGPUTransferBuffer(device_, &info);
        if (transfer == nullptr) {
            fail("SDL_CreateGPUTransferBuffer");
        }
        return transfer;
    }

    std::pair<SDL_GPUBuffer*, SDL_GPUTransferBuffer*> upload_buffer(
        SDL_GPUCopyPass* copy, SDL_GPUBufferUsageFlags usage,
        std::span<const uint8_t> bytes, const rslab::ResidentVertexBuffer& slab) {
        SDL_GPUBufferCreateInfo buffer_info{};
        buffer_info.usage = usage;
        buffer_info.size = static_cast<uint32_t>(bytes.size());
        auto* buffer = slab ? slab.buffer : SDL_CreateGPUBuffer(device_, &buffer_info);
        if (buffer == nullptr) {
            fail("SDL_CreateGPUBuffer");
        }
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                         bytes.size());
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            if (!slab) SDL_ReleaseGPUBuffer(device_, buffer);
            fail("SDL_MapGPUTransferBuffer buffer");
        }
        std::memcpy(mapped, bytes.data(), bytes.size());
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        const SDL_GPUTransferBufferLocation source{transfer, 0};
        const SDL_GPUBufferRegion destination{
            buffer, slab.offset, static_cast<uint32_t>(bytes.size())};
        SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        return {buffer, transfer};
    }

    SDL_GPUTextureSamplerBinding sample_binding(Texture texture) const {
        auto* color_sampler = texture.sampler ? texture.sampler : sampler_;
        return {texture.handle, texture.depth ? depth_sampler_ : color_sampler};
    }

    static SDL_GPUDepthStencilTargetInfo depth_target_info(
        Texture target, const DepthClear& clear) {
        SDL_GPUDepthStencilTargetInfo info{};
        info.texture = target.handle;
        info.clear_depth = clear.depth_value;
        info.clear_stencil = clear.stencil_value;
        info.load_op = clear.depth ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        info.stencil_load_op = clear.stencil ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        info.store_op = info.stencil_store_op = SDL_GPU_STOREOP_STORE;
        return info;
    }

    void end_raster_pass() {
        if (raster_pass_ != nullptr) {
            SDL_EndGPURenderPass(raster_pass_);
            raster_pass_ = nullptr;
            bound_pipeline_ = nullptr;
            has_custom_viewport_ = has_custom_scissor_ = false;
        }
    }

    void finish_draw() {
        if (!merge_render_passes_) {
            end_raster_pass();
        }
        finish_operation();
    }

    // At the soft limit, keep extending the current pass. Submit before a
    // pass break so target, depth-clear, copy, upload and readback ordering
    // remains explicit. These checks only split command buffers; they never
    // change the draw/pass/resource order within the SDL GPU queue.
    void align_before_boundary() {
        if (batch_gate_.before_new_pass() != nullptr) flush();
    }

    void align_before_draw(Texture target, const Raster* raster) {
        if (!batch_gate_.due()) return;
        SDL_GPUTexture* depth = raster != nullptr && raster->state.has_depth
                                    ? raster->depth.handle : nullptr;
        const bool depth_clear = depth != nullptr && raster->clear.pending();
        if (!stream::continues_raster_pass(
                merge_render_passes_, raster_pass_ != nullptr, raster_color_,
                raster_depth_, target.handle, depth, depth_clear)) {
            flush();
        }
    }

    SDL_GPURenderPass* raster_pass(SDL_GPUCommandBuffer* command,
                                   const SDL_GPUColorTargetInfo& color,
                                   Texture target, const Raster* raster) {
        SDL_GPUDepthStencilTargetInfo depth{};
        if (raster != nullptr && raster->state.has_depth) {
            depth = depth_target_info(raster->depth, raster->clear);
        }
        const bool clear_depth_or_stencil = depth.texture != nullptr && raster->clear.pending();
        if (stream::continues_raster_pass(
                merge_render_passes_, raster_pass_ != nullptr, raster_color_,
                raster_depth_, color.texture, depth.texture,
                clear_depth_or_stencil)) {
            ++render_passes_reused_;
        } else {
            end_raster_pass();
            raster_pass_ = SDL_BeginGPURenderPass(command, &color, 1,
                                               depth.texture != nullptr ? &depth : nullptr);
            raster_color_ = color.texture;
            raster_depth_ = depth.texture;
            ++render_passes_started_;
        }
        auto* pass = raster_pass_;
        const bool custom_viewport = raster != nullptr && raster->viewport.has_value();
        const bool custom_scissor = raster != nullptr && raster->scissor.has_value();
        if (!custom_viewport && has_custom_viewport_) {
            const SDL_GPUViewport viewport{0, 0, static_cast<float>(target.width),
                                           static_cast<float>(target.height), 0, 1};
            SDL_SetGPUViewport(pass, &viewport);
        }
        if (!custom_scissor && has_custom_scissor_) {
            const SDL_Rect scissor{0, 0, static_cast<int>(target.width),
                                   static_cast<int>(target.height)};
            SDL_SetGPUScissor(pass, &scissor);
        }
        if (raster != nullptr) {
            if (raster->viewport) {
                const auto& view = *raster->viewport;
                const SDL_GPUViewport viewport{view.rect.x, view.rect.y, view.rect.w,
                                                view.rect.h, view.min_depth, view.max_depth};
                const auto& prev = last_viewport_;
                if (!has_custom_viewport_ || prev.x != viewport.x || prev.y != viewport.y ||
                    prev.w != viewport.w || prev.h != viewport.h ||
                    prev.min_depth != viewport.min_depth || prev.max_depth != viewport.max_depth) {
                    SDL_SetGPUViewport(pass, &viewport);
                    last_viewport_ = viewport;
                }
            }
            if (raster->scissor) {
                const auto& clip = *raster->scissor;
                const SDL_Rect scissor{clip.x, clip.y, clip.w, clip.h};
                if (!has_custom_scissor_ || !SDL_RectsEqual(&last_scissor_, &scissor)) {
                    SDL_SetGPUScissor(pass, &scissor);
                    last_scissor_ = scissor;
                }
            }
            if (raster->state.stencil_test) {
                SDL_SetGPUStencilReference(pass, raster->stencil_reference);
            }
        }
        has_custom_viewport_ = custom_viewport;
        has_custom_scissor_ = custom_scissor;
        return pass;
    }

    SDL_GPUGraphicsPipeline* graphics_pipeline(
        const std::tuple<uint32_t, uint32_t, uint32_t>& key,
        const LatteTranslation& translated,
        std::span<const VertexStream> streams, const Raster* raster) {
        const auto pipeline_key = std::pair{key, raster != nullptr
            ? pack_raster_key(raster->state) : uint64_t{0}};
        if (const auto found = pipelines_.find(pipeline_key);
            found != pipelines_.end()) {
            return found->second;
        }
        SDL_GPUShaderCreateInfo vertex_info{
            translated.vertex_spirv.size() * sizeof(uint32_t),
            reinterpret_cast<const uint8_t*>(translated.vertex_spirv.data()),
            "main", SDL_GPU_SHADERFORMAT_SPIRV, SDL_GPU_SHADERSTAGE_VERTEX,
            static_cast<uint32_t>(translated.vs_sampler_slots.size()), 0, 0, 1,
            0};
        SDL_GPUShaderCreateInfo fragment_info{
            translated.fragment_spirv.size() * sizeof(uint32_t),
            reinterpret_cast<const uint8_t*>(translated.fragment_spirv.data()),
            "main", SDL_GPU_SHADERFORMAT_SPIRV, SDL_GPU_SHADERSTAGE_FRAGMENT,
            static_cast<uint32_t>(translated.ps_sampler_slots.size()),
            0, 0, 1, 0};
        SDL_GPUShader* vertex{};
        SDL_GPUShader* fragment{};
#ifdef NWIIU_ENABLE_METAL
        Mp10MetalStages::Shader vertex_owner, fragment_owner;
        if (metal_) {
            vertex_owner = stages_.get(translated.vertex_spirv, translated.vertex_glsl,
                                       true, vertex_info.num_samplers, true);
            fragment_owner = stages_.get(translated.fragment_spirv, translated.fragment_glsl,
                                         false, fragment_info.num_samplers,
                                         raster && raster->state.has_depth);
            vertex = vertex_owner.get();
            fragment = fragment_owner.get();
        } else
#endif
        {
            vertex = SDL_CreateGPUShader(device_, &vertex_info);
            fragment = SDL_CreateGPUShader(device_, &fragment_info);
            if (!vertex || !fragment) {
                if (vertex) SDL_ReleaseGPUShader(device_, vertex);
                if (fragment) SDL_ReleaseGPUShader(device_, fragment);
                fail("SDL_CreateGPUShader");
            }
        }
        std::vector<SDL_GPUVertexBufferDescription> descriptions;
        std::vector<SDL_GPUVertexAttribute> attributes;
        descriptions.reserve(streams.size());
        attributes.reserve(streams.size());
        for (uint32_t slot = 0; slot < streams.size(); ++slot) {
            descriptions.push_back({
                slot, streams[slot].pitch,
                streams[slot].per_instance ? SDL_GPU_VERTEXINPUTRATE_INSTANCE
                                           : SDL_GPU_VERTEXINPUTRATE_VERTEX,
                0});
            attributes.push_back({streams[slot].location, slot,
                                  streams[slot].format, 0});
        }
        // blend state from the Latte CB_BLEND0_CONTROL word carried in
        // the pipeline key (bit31 = enabled). Cemu semantics: when separate
        // alpha blend is off the alpha factors/op follow the color ones.
        const auto latte_factor = [](uint32_t f) {
            switch (f) {
            case 0: return SDL_GPU_BLENDFACTOR_ZERO;
            case 1: return SDL_GPU_BLENDFACTOR_ONE;
            case 2: return SDL_GPU_BLENDFACTOR_SRC_COLOR;
            case 3: return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
            case 4: case 0xB: return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            case 5: case 0xC: return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            case 6: return SDL_GPU_BLENDFACTOR_DST_ALPHA;
            case 7: return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
            case 8: return SDL_GPU_BLENDFACTOR_DST_COLOR;
            case 9: return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR;
            case 0xA: return SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE;
            case 0xD: case 0x13: return SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
            case 0xE: case 0x14: return SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR;
            default: return SDL_GPU_BLENDFACTOR_ONE;
            }
        };
        const auto latte_op = [](uint32_t f) {
            switch (f) {
            case 1: return SDL_GPU_BLENDOP_SUBTRACT;
            case 2: return SDL_GPU_BLENDOP_MIN;
            case 3: return SDL_GPU_BLENDOP_MAX;
            case 4: return SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
            default: return SDL_GPU_BLENDOP_ADD;
            }
        };
        const uint32_t blend_word = std::get<2>(key);
        const bool blend_on = (blend_word & 0x80000000u) != 0;
        const uint32_t c_src = blend_word & 0x1F, c_op = (blend_word >> 5) & 7,
                       c_dst = (blend_word >> 8) & 0x1F;
        const bool separate = ((blend_word >> 29) & 1u) != 0;
        const uint32_t a_src = separate ? (blend_word >> 16) & 0x1F : c_src,
                       a_op = separate ? (blend_word >> 21) & 7 : c_op,
                       a_dst = separate ? (blend_word >> 24) & 0x1F : c_dst;
        SDL_GPUColorTargetDescription color{
            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
            {latte_factor(c_src), latte_factor(c_dst), latte_op(c_op),
             latte_factor(a_src), latte_factor(a_dst), latte_op(a_op),
             0, blend_on, false, 0, 0}};
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.vertex_input_state = {descriptions.data(),
                                   static_cast<uint32_t>(descriptions.size()),
                                   attributes.data(),
                                   static_cast<uint32_t>(attributes.size())};
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        info.rasterizer_state.enable_depth_clip = true;
        info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        info.target_info = {&color, 1, SDL_GPU_TEXTUREFORMAT_INVALID,
                            false, 0, 0, 0};
        if (raster != nullptr) {
            const auto& state = raster->state;
            color.blend_state.enable_color_write_mask = true;
            color.blend_state.color_write_mask = state.color_mask;
            info.rasterizer_state.cull_mode = state.cull == 1 ? SDL_GPU_CULLMODE_FRONT
                : state.cull == 2 ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_NONE;
            info.rasterizer_state.front_face = state.front_cw
                ? SDL_GPU_FRONTFACE_CLOCKWISE : SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
            if (state.has_depth) {
                const auto stencil = [](const StencilFace& face) {
                    return SDL_GPUStencilOpState{
                        static_cast<SDL_GPUStencilOp>(sdl_stencil_op_value(face.fail)),
                        static_cast<SDL_GPUStencilOp>(sdl_stencil_op_value(face.pass)),
                        static_cast<SDL_GPUStencilOp>(sdl_stencil_op_value(face.zfail)),
                        static_cast<SDL_GPUCompareOp>(sdl_compare_op_value(face.func)),
                    };
                };
                auto& ds = info.depth_stencil_state;
                ds.compare_op = static_cast<SDL_GPUCompareOp>(sdl_compare_op_value(state.depth_func));
                ds.back_stencil_state = stencil(state.back);
                ds.front_stencil_state = stencil(state.front);
                ds.compare_mask = state.stencil_compare_mask;
                ds.write_mask = state.stencil_write_mask;
                ds.enable_depth_test = state.depth_test;
                ds.enable_depth_write = state.depth_write;
                ds.enable_stencil_test = state.stencil_test;
                info.target_info.depth_stencil_format = depth_format_;
                info.target_info.has_depth_stencil_target = true;
            }
        }
        const auto start = std::getenv("NWIIU_SWAP_TIMINGS") ? SDL_GetTicksNS() : 0;
        auto* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (start) {
            const auto elapsed = SDL_GetTicksNS() - start;
            if (elapsed >= 2'000'000)
                std::fprintf(stderr, "MP10-PIPELINE ms=%.3f\n", elapsed / 1e6);
        }
#ifdef NWIIU_ENABLE_METAL
        if (!metal_)
#endif
        {
            SDL_ReleaseGPUShader(device_, vertex);
            SDL_ReleaseGPUShader(device_, fragment);
        }
        if (pipeline == nullptr) {
            fail("SDL_CreateGPUGraphicsPipeline");
        }
        pipelines_.emplace(pipeline_key, pipeline);
        return pipeline;
    }

    static constexpr uint32_t kMaxBatchOperations = 512;
    uint32_t batch_limit_{24};
    uint32_t batch_pass_align_cap_{};
    stream::BatchGate batch_gate_;
#ifdef NWIIU_ENABLE_METAL
    bool metal_{};
    Mp10MetalStages stages_;
#endif
    SDL_GPUDevice* device_{};
    SDL_GPUSampler* sampler_{};
    SDL_GPUSampler* depth_sampler_{};
    std::array<SDL_GPUSampler*, 36> pixel_samplers_{};
    SDL_GPUTextureFormat depth_format_{};
    const bool resident_buffers_{raster_state_enabled(std::getenv("NWIIU_GPU_RESIDENT_BUFFERS"))};
    const bool merge_render_passes_{raster_state_enabled(std::getenv("NWIIU_GPU_MERGE_PASSES"))};
    SDL_GPURenderPass* raster_pass_{};
    // A pipeline binding and dynamic viewport/scissor last for one pass.
    const rslab::Config slab_cfg_{rslab::parse(std::getenv("NWIIU_RESIDENT_SLAB"))};
    std::shared_ptr<rslab::SlabPool> slab_pool_;
    SdlDrawBindings bindings_;
    SDL_GPUGraphicsPipeline* bound_pipeline_{};
    SDL_GPUViewport last_viewport_{};
    SDL_Rect last_scissor_{};
    SDL_GPUTexture* raster_color_{};
    SDL_GPUTexture* raster_depth_{};
    bool has_custom_viewport_{}, has_custom_scissor_{};
    uint64_t render_passes_started_{}, render_passes_reused_{};
    std::vector<SDL_GPUBufferBinding> vertex_bindings_;
    std::vector<SDL_GPUTextureSamplerBinding> sampler_bindings_;
    std::list<uint64_t> geometry_lru_;
    std::unordered_map<uint64_t, ResidentBuffer> geometry_cache_;
    // unordered_map preserves entry addresses on rehash. Remove the secondary
    // index before erasing the owning entry in trim_geometry_cache().
    std::unordered_map<const void*, const ResidentBuffer*> decoded_buffers_;
    std::array<const ResidentBuffer*, 4096> recent_buffers_{};
    size_t geometry_resident_bytes_{};
    uint64_t geometry_matches_{}, geometry_lookups_{}, geometry_reused_bytes_{};
    std::map<std::pair<std::tuple<uint32_t, uint32_t, uint32_t>, uint64_t>,
             SDL_GPUGraphicsPipeline*>
        pipelines_;
};

} // namespace nwii::runtime

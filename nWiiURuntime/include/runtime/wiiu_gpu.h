#pragma once
#include "runtime/pipeline_key_log.h"
#include "runtime/dynres.h"
#include "runtime/feat_registry.h"
#include "runtime/rsw_view.h"
#include "runtime/key_less.h"
#include "runtime/render_bound.h"
#include "runtime/frame_timeline.h"

#include "runtime/frame_log.h"
#include "runtime/pipeline_use_log.h"
#include "runtime/frame_cost.h"
#include "runtime/cp_prof.h"
#include "runtime/uniform_direct.h"
#include "runtime/uniform_pool.h"
#include "runtime/uniform_regspan.h"
#include "runtime/ublock_bind.h"
#include "runtime/nx_alpha_fold.h"
#include "runtime/gpu_time.h"
#include "runtime/mtl_draw_direct.h"
#include "runtime/gx2_visibility.h"
#include "runtime/compile_progress.h"
#include "runtime/draw_skip.h"
#include "runtime/env_parse.h"
#include "runtime/gx2_mrt.h"
#include "runtime/gx2_poly_offset.h"
#include "runtime/gx2_format.h"
#include "runtime/gx2_texture_extent.h"
#include "runtime/res_scale.h"
#include "runtime/gx2_sampler.h"
#include "runtime/sdl_draw_bindings.h"
#include "runtime/prepared_submission.h"
#include "runtime/gx2_raster_state.h"
#include "runtime/gpu_stream.h"
#include "runtime/gpu_pass_trace.h"
#include "runtime/gpu_submit.h"
#include "runtime/resident_geometry.h"
#include "runtime/sdl_vertex_slab.h"
#include "runtime/tex_upload_batch.h"
#include "runtime/so_batch.h"
#include "runtime/draw_packet.h"
#include <unordered_map>
#include "runtime/latte_shader.h"
#include "runtime/latte_so_gather.h"
#include "runtime/msl_convert.h"
#include "runtime/msl_shgen.h"
#include "runtime/shader_async.h"
#include "runtime/shader_cache.h"
#include "runtime/spirv_lease.h"
#include "runtime/shader_optimizer.h"

#include <memory>
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <future>
#include <thread>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include "runtime/uniform_range.h"
#include <tuple>
#include <vector>

#if defined(__SWITCH__)
// nxrender R2b: Switch SDL_GPU shim (platform/switch nx_sdl_gpu.cpp) push of an
// image whose zero hole is not stored: head bytes, hole bytes, tail bytes.
// zero_hole = write zeros into the hole, else leave it unwritten.
void nx_gpu_vis_swap();  // nxvis NWIIU_NX_DRAW_VIS: a guest swap, from the recording thread
bool nx_gpu_push_uniform_sparse(SDL_GPUCommandBuffer* cb, int stage, uint32_t slot,
                                const void* head, uint32_t head_bytes, uint32_t hole_bytes,
                                const void* tail, uint32_t tail_bytes, bool zero_hole);
// nxregspan: push only the non-zero parts of a stage image (0 = not pushed, 1 = ok, 2 / 3 = verify equal / differs).
int nx_gpu_push_uniform_spans(SDL_GPUCommandBuffer* cb, int stage, uint32_t slot,
                              const nwii::runtime::regspan::Piece* pieces, int n, uint32_t length, const void* ref);
#endif
#if defined(__SWITCH__) || defined(NWIIU_UBLOCK_FAKE)
// nxublock step 1 (ublock_bind.h): bind a GPU range as uniform buffer `slot` (1..15) of a graphics stage
// (0 vertex, 1 fragment) for the following draws, and hand out GPU-visible memory for block slots. The Switch shim
// (nx_sdl_gpu.cpp) implements them; renderer_fake_gpu_test.cpp defines NWIIU_UBLOCK_FAKE and its own.
#define NWIIU_UBLOCK_RANGE_API 1
bool nx_gpu_bind_uniform_range(SDL_GPUCommandBuffer* cb, int stage, uint32_t slot, uint64_t gpu, uint32_t size);
uint8_t* nx_gpu_ublock_chunk(SDL_GPUDevice* device, uint32_t bytes, uint64_t* gpu);
// nxalphafold NWIIU_NX_ALPHA_FOLD (nx_alpha_fold.h): the fragment shader of `info` in its DKSH variant `variant`
// ("af" = alpha-test block folded, early_fragment_tests). A missing variant gives the plain shader, never an error.
#define NWIIU_NX_SHADER_VARIANT_API 1
SDL_GPUShader* nx_gpu_create_shader_variant(SDL_GPUDevice* device, const SDL_GPUShaderCreateInfo* info,
                                            const char* variant);
// nxrswview: a sampling-only view of `base` with a component swizzle (0-3 = R G B A, 4 = zero, 5 = one); released
// with SDL_ReleaseGPUTexture. Null = out of descriptors.
SDL_GPUTexture* nx_gpu_swizzle_view(SDL_GPUDevice* device, SDL_GPUTexture* base, const uint8_t swizzle[4]);
#endif

namespace nwii::runtime {

class WiiUGpu {
public:
    using PipelineKey =
        std::tuple<uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint32_t,
                   std::array<uint32_t, 7>>;
    // nxdrawpkt slot 4 NWIIU_NX_DRAW_PACKET (draw_packet.h pipe_slot): the draw site's stored pipeline. Set by the
    // renderer right before draw(); draw() consumes it for its first graphics_pipeline lookup (render thread only:
    // the active hint is thread-local, so prewarm / async workers never see it).
    struct PipeHint {
        drawpkt::PipeEntry<PipelineKey, SDL_GPUGraphicsPipeline>* entry{};
        drawpkt::SlotStats* stats{};
        bool verify{};
        uint32_t faults{};
    };
    void set_pipe_hint(const PipeHint& hint) { pipe_hint_ = hint; }
    // nxrender R2b NWIIU_NX_UNIFORM_SPARSE (Switch only): the renderer names
    // the zero hole of the next draw's stage images (unidirect::fetch_hole);
    // consumed by that draw (stream path) and cleared by every draw().
    bool uniform_sparse() const { return uni_sparse_ != unidirect::Sparse::Off; }
    void set_uniform_holes(unidirect::Hole vertex, unidirect::Hole fragment) {
        pending_hole_vs_ = vertex;
        pending_hole_fs_ = fragment;
    }
    // nxregspan NWIIU_NX_UNIFORM_REGSPAN: the register extent of the next draw's stage images (regspan::kWhole =
    // push them whole); consumed by that draw (stream path) and cleared by every draw().
    void set_uniform_regs(uint32_t vertex, uint32_t fragment, bool verify) {
        pending_regs_vs_ = vertex;
        pending_regs_fs_ = fragment;
        regspan_verify_ = verify;
    }
    // Verify: slots compared / found different since the last call.
    std::pair<uint64_t, uint64_t> take_regspan_checks() {
        return {std::exchange(regspan_checked_, 0), std::exchange(regspan_bad_, 0)};
    }
    // nxublock step 1 NWIIU_NX_UBLOCK_BIND=1 (stream path): the block ranges the next draw binds per stage; they
    // travel with that draw's staged uniform slot and are bound right after its push. Cleared by every draw().
    void set_ublock_binds(int stage, std::span<const ublock::UBind> binds) {
        pending_ubind_[stage & 1].assign(binds.begin(), binds.end());
    }
    static constexpr bool ublock_range_api() {
#if defined(NWIIU_UBLOCK_RANGE_API)
        return true;
#else
        return false;
#endif
    }
    // GPU-visible memory for block slots (ublock::ChunkBacking's provider)
    bool ublock_chunk(uint32_t bytes, uint8_t*& cpu, uint64_t& gpu) {
#if defined(NWIIU_UBLOCK_RANGE_API)
        cpu = nx_gpu_ublock_chunk(device_, bytes, &gpu);
        return cpu != nullptr;
#else
        (void)bytes, (void)cpu, (void)gpu;
        return false;
#endif
    }
    uint64_t ublock_binds_sent() const { return ublock_binds_sent_; }
    // nxrender R3 NWIIU_RESIDENT_INDEX=1 (default off, stream path): the next
    // draw's indices are this PREP-DRAW record's vector; they get one resident
    // GPU index buffer instead of a staging copy + upload every frame.
    bool resident_index() const { return resident_index_; }
    void set_index_owner(std::shared_ptr<const std::vector<uint32_t>> owner) {
        pending_index_owner_ = std::move(owner);
    }
    uint64_t uniform_sparse_saved_bytes() {
        const uint64_t v = uni_sparse_saved_;
        uni_sparse_saved_ = 0;
        return v;
    }
    // nucp S1 NWIIU_UNIFORM_DIRECT counters (render thread).
    struct UniformDirectStats {
        uint64_t dedup{}, skipped{};
        unipool::Stats pool{};  // nxL1A NWIIU_NX_UNIFORM_INPLACE
        size_t pool_kb{};
    };
    UniformDirectStats uniform_direct_stats() {
        UniformDirectStats s{uni_dedupe_vs_.hits + uni_dedupe_fs_.hits, uni_push_.skipped};
        uni_dedupe_vs_.hits = uni_dedupe_fs_.hits = 0;
        uni_push_.skipped = 0;
        if (uni_pool_) {
            s.pool = std::exchange(uni_pool_->stats(), unipool::Stats{});
            s.pool_kb = uni_pool_->bytes() >> 10;
        }
        return s;
    }
    // nxL1A NWIIU_NX_UNIFORM_INPLACE=1 (stream path + UNIFORM_DIRECT): the
    // renderer builds stage images in pooled buffers the batch keeps as they
    // are (no staging copy). nullptr = build into your own scratch.
    bool uniform_inplace() const { return uni_pool_ != nullptr; }
    unipool::Buf* uniform_scratch(int stage) {
        return uni_pool_ ? uni_pool_->scratch(stage) : nullptr;
    }
    void stage_settings(bool reuse, bool trace, uint32_t swap,
                        bool resident = false) {
        if (stage_reuse_ != reuse) vertex_stage_cache_.clear();
        if (resident_reuse_ != resident) resident_vertices_.clear();
        if (resident_reuse_ != resident) resident_indices_.clear();
        if (trace && !stage_trace_) stage_trace_batches_ = 0;
        stage_reuse_ = reuse; stage_trace_ = trace; stage_swap_ = swap;
        resident_reuse_ = resident;
    }
    void stage_frame_end() {
        // gbuf NWIIU_BATCH_PASS_ALIGN: a due batch never carries into the next frame.
        if (const char* why = gate_.at_frame_end()) flush(why);
        if (ds_agg_.n != 0) {  // nxdrawfast NWIIU_NX_DRAW_STAGES: one line per 300 swaps
            if (const auto line = ds_agg_.swap(stage_swap_); !line.empty()) framelog::print("%s\n", line.c_str());
        }
        rbound_sweep();  // nxrendergrow
        if (dd_.any() && ++dd_frames_ >= dd_report_) {  // macdirect
            dd_stats_.dropped += mtldd::metal::take_dropped();
            framelog::print("%s\n", mtldd::report_line(stage_swap_, dd_frames_, dd_, dd_stats_, dd_ring_).c_str());
            dd_stats_ = {};
            dd_frames_ = 0;
        }
        if (++gb_frames_ == 30) {
            if (copy_dedup_on()) {
                framelog::print("COPY-DEDUP swap=%u frames=30 skipped=%llu\n", stage_swap_,
                             (unsigned long long)copy_dedup_skipped_);
                copy_dedup_skipped_ = 0;
            }
            if (loadstore_on() || pass_align_cap() != 0 || ptrace_range_.on) {
                std::string why;
                for (const auto& [k, v] : flush_why_count_) {
                    why += ' ' + k + '=' + std::to_string(v);
                }
                framelog::print("GPU-FLUSH-WHY swap=%u frames=30%s\n", stage_swap_, why.c_str());
            }
            if (loadstore_on()) {
                framelog::print("RT-LOADSTORE swap=%u frames=30 passes=%llu color_att=%llu "
                             "color_dontcare=%llu depth_att=%llu depth_dontcare=%llu "
                             "stencil_dontcare=%llu\n",
                             stage_swap_, (unsigned long long)ls_.passes,
                             (unsigned long long)ls_.color_att, (unsigned long long)ls_.color_dc,
                             (unsigned long long)ls_.depth_att, (unsigned long long)ls_.depth_dc,
                             (unsigned long long)ls_.stencil_dc);
            }
            gb_frames_ = 0;
            ls_ = {};
            flush_why_count_.clear();
        }
        if (stage_reuse_ || stage_trace_ || resident_reuse_) {
            if (++stage_report_frames_ == 30) {
                const auto& v = vertex_stage_cache_.stats;
                framelog::print("GPU-STAGE swap=%u reuse=%u frames=30 batches=%llu draws=%llu passes=%llu uploaded=%llu vertex_requested=%llu repeated=%llu saved=%llu hits=%llu misses=%llu\n",
                    stage_swap_, stage_reuse_, (unsigned long long)stage_batches_,
                    (unsigned long long)stage_draws_, (unsigned long long)stage_passes_,
                    (unsigned long long)stage_uploaded_, (unsigned long long)v.requested,
                    (unsigned long long)v.repeated, (unsigned long long)v.saved,
                    (unsigned long long)v.hits, (unsigned long long)v.misses);
                const auto& r = resident_vertices_.stats;
                framelog::print("GPU-RESIDENT swap=%u enabled=%u frames=30 requested=%llu saved=%llu hits=%llu misses=%llu bypasses=%llu evictions=%llu bytes=%zu entries=%zu\n",
                    stage_swap_, resident_reuse_, (unsigned long long)r.requested,
                    (unsigned long long)r.saved, (unsigned long long)r.hits,
                    (unsigned long long)r.misses, (unsigned long long)r.bypasses,
                    (unsigned long long)r.evictions, resident_vertices_.bytes(),
                    resident_vertices_.size());
                if (slab_cfg_.on) {
                    // pm30: slab memory vs what the entries use; dedicated = entries
                    // outside slabs (too large / over the slab cap), page-rounded.
                    const auto& a = slab_pool_ ? slab_pool_->alloc.stats : rslab::Stats{};
                    framelog::print("GPU-RESIDENT-SLAB swap=%u slabs=%zu slab_mb=%.2f used_mb=%.2f dedicated=%llu dedicated_mb=%.2f created=%llu released=%llu too_large=%llu over_cap=%llu\n",
                        stage_swap_, slab_pool_ ? slab_pool_->alloc.live_slabs() : size_t{0},
                        (slab_pool_ ? slab_pool_->alloc.live_bytes() : 0) / 1048576.0,
                        (slab_pool_ ? slab_pool_->alloc.used_bytes() : 0) / 1048576.0,
                        (unsigned long long)(slab_pool_ ? slab_pool_->dedicated : 0),
                        (slab_pool_ ? slab_pool_->dedicated_bytes : 0) / 1048576.0,
                        (unsigned long long)a.slabs_created, (unsigned long long)a.slabs_released,
                        (unsigned long long)a.too_large, (unsigned long long)a.over_cap);
                }
                framelog::print("GPU-FLUSH-COST swap=%u frames=30 plan_ms=%.3f upload_ms=%.3f encode_ms=%.3f submit_ms=%.3f\n",
                    stage_swap_, flush_cost_.plan, flush_cost_.upload,
                    flush_cost_.encode, flush_cost_.submit);
                stage_report_frames_=0;stage_batches_=stage_draws_=stage_passes_=stage_uploaded_=0;
                vertex_stage_cache_.stats={};
                resident_vertices_.stats={};flush_cost_={};
            }
        } else {
            stage_report_frames_=0;stage_batches_=stage_draws_=stage_passes_=stage_uploaded_=0;
            vertex_stage_cache_.stats={};
            resident_vertices_.stats={};flush_cost_={};
        }
        stage_batch_in_frame_=0;
    }

    struct Texture {
        SDL_GPUTexture* handle{};
        uint32_t width{};
        uint32_t height{};
        HostFormat format{HostFormat::rgba8};
        uint8_t levels{1};  // pmvisual: >1 = GPU-generated mip chain
        // pmload NWIIU_RES_SCALE: the GPU texture is width*scale x height*scale;
        // width/height stay the GUEST size everywhere else in the renderer.
        uint8_t scale{1};
        // NWIIU_RT_SCALE (rt_scale.h): the GPU texture is width/down x height/down
        // (a render-side downscale such as a 1024 shadow map at 512). A 3/4
        // downscale has scale 3, down 4; `down > 1` always means downscaled.
        uint8_t down{1};
        // Integer supersample factor (NWIIU_RES_SCALE); 1 when downscaled.
        uint32_t supersample() const { return down > 1 ? 1u : scale; }
        uint32_t gw() const { return resscale::gpu_dim(width, scale, down); }
        uint32_t gh() const { return resscale::gpu_dim(height, scale, down); }
    };

    // Optional per-draw extras (pmfmt): colour targets 1..N for MRT passes
    // and one sampler per pixel sampler slot (nullptr = the default one).
    struct DrawExtras {
        std::span<const Texture> mrt;
        std::span<SDL_GPUSampler* const> ps_samplers;
        uint32_t first_instance;
        // macyoshi-sponge NWIIU_VS_SAMPLER: one per vertex sampler slot (nullptr = default)
        std::span<SDL_GPUSampler* const> vs_samplers;
        DrawExtras(std::span<const Texture> targets = {},
                   std::span<SDL_GPUSampler* const> samplers = {}, uint32_t base = 0,
                   std::span<SDL_GPUSampler* const> vertex_samplers = {})
            : mrt(targets), ps_samplers(samplers), first_instance(base),
              vs_samplers(vertex_samplers) {}
        SDL_GPUSampler* vs_sampler(size_t i, SDL_GPUSampler* fallback) const {
            return i < vs_samplers.size() && vs_samplers[i] != nullptr ? vs_samplers[i] : fallback;
        }
    };

    static SDL_GPUTextureFormat sdl_format(HostFormat f) {
        switch (f) {
        case HostFormat::rgba8_srgb: return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
        case HostFormat::rgba8_snorm: return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_SNORM;
        case HostFormat::r8: return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
        case HostFormat::rg8: return SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
        case HostFormat::r8_snorm: return SDL_GPU_TEXTUREFORMAT_R8_SNORM;
        case HostFormat::rg8_snorm: return SDL_GPU_TEXTUREFORMAT_R8G8_SNORM;
        case HostFormat::r16: return SDL_GPU_TEXTUREFORMAT_R16_UNORM;
        case HostFormat::rg16: return SDL_GPU_TEXTUREFORMAT_R16G16_UNORM;
        case HostFormat::rgba16: return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
        case HostFormat::r16f: return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
        case HostFormat::rg16f: return SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
        case HostFormat::rgba16f: return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
        case HostFormat::r32f: return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
        case HostFormat::rg32f: return SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
        case HostFormat::rgba32f: return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
        case HostFormat::r11g11b10f: return SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT;
        case HostFormat::rgb10a2: return SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;
        default: return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        }
    }
    static uint8_t texel_bytes(HostFormat f) {
        switch (f) {
        case HostFormat::r8: return 1;
        case HostFormat::rg8: case HostFormat::rg8_snorm: case HostFormat::r16:
        case HostFormat::r16f: return 2;
        case HostFormat::r8_snorm: return 1;
        case HostFormat::rg16: case HostFormat::rg16f: case HostFormat::r32f:
        case HostFormat::r11g11b10f: case HostFormat::rgb10a2: return 4;
        case HostFormat::rgba16: case HostFormat::rgba16f:
        case HostFormat::rg32f: return 8;
        case HostFormat::rgba32f: return 16;
        default: return 4;
        }
    }
    // Full mip chain length of a width x height image (pmvisual).
    static uint32_t mip_levels_for(uint32_t width, uint32_t height) {
        uint32_t levels = 1;
        for (uint32_t size = std::max(width, height); size > 1; size >>= 1) {
            ++levels;
        }
        return levels;
    }
    static bool is_rgba8_family(HostFormat f) {
        return f == HostFormat::rgba8 || f == HostFormat::rgba8_srgb ||
               f == HostFormat::rgba8_snorm;
    }

    // Sampler for a decoded GX2 sampler (cached per distinct state).
    SDL_GPUSampler* sampler_for(const Gx2SamplerDesc& d) {
        const uint64_t key = sampler_key(d);
        std::lock_guard lock(sampler_mutex_);
        if (const auto found = samplers_.find(key); found != samplers_.end()) {
            return found->second;
        }
        const auto address = [](SamplerClamp c) {
            switch (sampler_address(c)) {
            case SamplerAddress::repeat: return SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
            case SamplerAddress::mirrored_repeat:
                return SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT;
            default: return SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            }
        };
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter = d.min_linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        info.mag_filter = d.mag_linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        info.mipmap_mode = d.mip_filter == 2 ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR
                                             : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        info.address_mode_u = address(d.clamp_x);
        info.address_mode_v = address(d.clamp_y);
        info.address_mode_w = address(d.clamp_z);
        info.mip_lod_bias = d.lod_bias;
        info.min_lod = d.min_lod;
        info.max_lod = d.mip_filter == 0 ? d.min_lod : d.max_lod;
        if (d.max_aniso != 0) {
            info.enable_anisotropy = true;
            info.max_anisotropy =
                static_cast<float>(1u << std::min<uint32_t>(d.max_aniso, 4u));
        }
        auto* sampler = SDL_CreateGPUSampler(device_, &info);
        if (sampler == nullptr) {
            return nullptr;  // caller keeps the default sampler
        }
        samplers_.emplace(key, sampler);
        return sampler;
    }

    struct VertexStream {
        uint32_t location{};
        SDL_GPUVertexElementFormat format{};
        uint32_t pitch{};
        std::vector<uint8_t> data;
        // pmgmem NWIIU_VTX_VIEW: when set, the bytes live in the vertex
        // cache entry and `data` stays empty.
        std::shared_ptr<const std::vector<uint8_t>> view;
        std::span<const uint8_t> bytes() const {
            return view != nullptr ? std::span<const uint8_t>(*view)
                                   : std::span<const uint8_t>(data);
        }
        // yoshidraw2 NWIIU_SO_GPU: the decoded stream already lives in a GPU
        // buffer (stream-out gather); `data`/`view` stay empty.
        SDL_GPUBuffer* gpu_buffer{};
        uint32_t gpu_offset{};
        std::shared_ptr<SDL_GPUBuffer> gpu_hold;
    };

    struct RectVertex {
        std::array<uint32_t, 4> position{};
        std::array<uint32_t, 4> varying{};
    };

    using RectQuad = std::array<RectVertex, 4>;

    // pmrender (NWIIU_RASTER_STATE=1): per-draw raster state. `key` is the
    // pipeline-key word (gx2_raster_state.h), `depth` the attachment when the
    // key has one; the pass applies `clear` as its load op.
    struct Raster {
        uint64_t key{};
        Texture depth{};
        DepthClear clear{};
        std::optional<ViewportDraw> viewport;
        std::optional<ScissorDraw> scissor;
        uint8_t stencil_ref{};
        // wwhd5 NWIIU_BLEND_CONSTANT: GX2SetBlendConstantColor as the pass's
        // blend constants (CONSTANT_COLOR factors); nullopt = not sent.
        std::optional<std::array<float, 4>> blend_constant;
        // pmfix F1 (NWIIU_MRT_ACTIVE): packed per-target write masks of
        // attachments 1..7 (gx2_mrt.h pack_mrt_write_masks), 0 = legacy.
        uint32_t mrt_masks{};
        // pmfix3 (NWIIU_MRT_BLEND): packed blend words of attachments 1..7
        // (gx2_mrt.h pack_mrt_blend), all 0 = legacy (target 0's state).
        std::array<uint32_t, 7> mrt_blend{};
    };

    explicit WiiUGpu(bool optimize_fragments = spirvopt::enabled())
        : optimize_fragments_(optimize_fragments && spirvopt::available()) {
        backend_ = msl::selected_backend();
        // NWIIU_GPU_DEBUG=0: no SDL_GPU debug mode (SDL checks every call, and on
        // Vulkan asks for the validation layer when one is installed). Default on.
        const char* debug_env = std::getenv("NWIIU_GPU_DEBUG");
        const bool debug = debug_env == nullptr || envparse::flag(debug_env);
        device_ = backend_ == msl::Backend::metal
                      ? SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL, debug,
                                            "metal")
                      : SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, debug,
                                            "vulkan");
        if (device_ == nullptr) {
            fail("SDL_CreateGPUDevice");
        }
        // proof line: which SDL_GPU driver really runs (vulkan = MoltenVK on macOS)
        std::fprintf(stderr, "GPU-DEVICE driver=%s backend=%s (NWIIU_GPU_BACKEND=metal|vulkan)\n",
                     SDL_GetGPUDeviceDriver(device_), msl::backend_name(backend_));
        if (const char* warning = stream::pass_align_regs_warning(
                gpu_batch_mode() == 2 ? pass_align_cap() : 0,
                backend_ == msl::Backend::metal, msl::scalar_regs_enabled())) {
            std::fprintf(stderr, "%s\n", warning);
        }
        // pm-mfx: tools/sdl-patched exposes the Metal handles as device
        // properties; stock SDL has none (proof line for the vendored build).
        {
            const SDL_PropertiesID props = SDL_GetGPUDeviceProperties(device_);
            metal_device_ = SDL_GetPointerProperty(props, "SDL.gpu.device.metal.device", nullptr);
            metal_queue_ =
                SDL_GetPointerProperty(props, "SDL.gpu.device.metal.command_queue", nullptr);
            metal_texture_fn_ = reinterpret_cast<void* (*)(SDL_GPUTexture*)>(
                SDL_GetPointerProperty(props, "SDL.gpu.device.metal.texture_handle_fn", nullptr));
            const bool patched =
                metal_device_ != nullptr && metal_queue_ != nullptr && metal_texture_fn_ != nullptr;
            if (!patched) {
                metal_device_ = metal_queue_ = nullptr;
                metal_texture_fn_ = nullptr;
            }
            std::fprintf(stderr, "SDL-METAL-HANDLES patched=%d sdl=%d\n", patched ? 1 : 0,
                         SDL_GetVersion());
        }
        // cscombo3 NWIIU_GPU_TIME (diagnostic): per-frame Metal GPU time
        if (gputime::mode() != 0 || timeline::enabled()) gputime::install_metal_hook();
        dd_init();  // macdirect NWIIU_MTL_DRAW_DIRECT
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
        constexpr auto depth_usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
                                     SDL_GPU_TEXTUREUSAGE_SAMPLER;
        for (const auto candidate : {SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT,
                                     SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT}) {
            if (SDL_GPUTextureSupportsFormat(device_, candidate,
                                             SDL_GPU_TEXTURETYPE_2D,
                                             depth_usage)) {
                depth_format_ = candidate;
                break;
            }
        }
        const auto mode = rthread::parse_mode(std::getenv("NWIIU_PREPARED_SUBMIT"));
        if (gpu_batch_mode() == 1 && mode != rthread::Mode::off) {
            prepared_ = std::make_unique<BatchSubmission>([this](const RecordedBatch& b) {
                encode_records(b.bytes, b.stage, b.draws, b.subs, b.vertices, b.textures,
                               b.uniforms, b.words);
            }, []() noexcept {}, mode == rthread::Mode::serial);
        }
    }

    uint64_t prepared_batches() const { return prepared_ ? prepared_->submitted() : 0; }

    size_t pipeline_count() {
        std::lock_guard lock(pipelines_mutex_);
        return pipelines_.size();
    }

    bool depth_supported() const {
        return depth_format_ != SDL_GPU_TEXTUREFORMAT_INVALID;
    }

    // zlists4: NWIIU_PIPELINE_USE_LOG=1 logs each distinct pipeline the render thread asks for.
    void note_pipeline_use(const pipeuse::Key& pkey) {
        if (!pipeuse::enabled() || progress::t_replay_thread) return;
        if (pipeline_use_.note(pkey)) {
            std::fprintf(stderr, "%s\n", pipeuse::format_line(pkey).c_str());
        }
    }

    // Prewarm: build (and keep) the pipeline for a journal record. Safe from
    // worker threads. False when the driver rejected it.
    bool prewarm_pipeline(const shcache::PipelineRecord& record,
                          const LatteTranslation& translated) {
        std::vector<VertexStream> streams;
        streams.reserve(record.streams.size());
        for (const auto& d : record.streams) {
            VertexStream stream;
            stream.location = d.location;
            stream.format = static_cast<SDL_GPUVertexElementFormat>(d.format);
            stream.pitch = d.pitch;
            streams.push_back(std::move(stream));
        }
        const auto key = std::tuple<uint32_t, uint32_t, uint32_t>{
            static_cast<uint32_t>(record.pipeline_hash),
            static_cast<uint32_t>(record.pipeline_hash >> 32),
            record.blend_word};
        try {
            // pmprep: extended records carry the colour-format pack and the
            // raster word, so gate-on pipelines are rebuilt too.
            const auto formats = prewarm_target_formats(
                record.format_pack, unpack_raster_key(record.raster_key) ? record.mrt_masks : 0);
            graphics_pipeline(key, translated, streams, formats,
                              record.raster_key, record.mrt_masks,
                              record.mrt_blend, &record);
            return true;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "SHADER-PREWARM pipeline failed: %s\n",
                         error.what());
            return false;
        }
    }

    // Borrowed by the optional SDL GPU renderer. Destroy the renderer first.
    SDL_GPUDevice* device() const { return device_; }

    void wait_idle() {
        flush("idle");
        if (!SDL_WaitForGPUIdle(device_)) {
            fail("SDL_WaitForGPUIdle");
        }
    }

    ~WiiUGpu() {
        shader_async::shutdown_global();  // workers touch pipelines_/device_
        try {
            flush();
        } catch (...) {
        }
        prepared_.reset();
        SDL_WaitForGPUIdle(device_);
        // Resource deleters capture device_: release owners before destroying it.
        vb_pool_.clear();
        sog_jobs_.clear(); sog_gathers_.clear(); sog_segs_.clear(); sog_dst_.reset(); sog_pool_.clear();
        if (sog_gather_pipe_ != nullptr) SDL_ReleaseGPUComputePipeline(device_, sog_gather_pipe_);
        if (sog_up_ != nullptr) SDL_ReleaseGPUTransferBuffer(device_, sog_up_);
        if (sog_down_ != nullptr) SDL_ReleaseGPUTransferBuffer(device_, sog_down_);
        // macyoshi-gsbatch: the slot buffers' deleters release through device_ (before it goes)
        gsg_pending_ = {}; gsg_jobs_.clear(); gsg_holds_.clear(); gsg_slots_.clear();
        if (gsg_up_ != nullptr) SDL_ReleaseGPUTransferBuffer(device_, gsg_up_);
        resident_uploads_.clear();
        index_holds_.clear();
        resident_vertices_.clear();
        resident_indices_.clear();
        // pm30: slab buffers go before the device; regions still held elsewhere
        // only return to the allocator afterwards.
        if (slab_pool_) slab_pool_->release_all();
        if (batch_transfer_ != nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, batch_transfer_);
        }
        if (batch_buffer_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, batch_buffer_);
        }
        if (upl_tb_ != nullptr) {
            if (upl_map_ != nullptr) SDL_UnmapGPUTransferBuffer(device_, upl_tb_);
            SDL_ReleaseGPUTransferBuffer(device_, upl_tb_);
        }
        for (const auto& [key, pipeline] : pipelines_) {
            static_cast<void>(key);
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (const auto& [key, sampler] : samplers_) {
            static_cast<void>(key);
            SDL_ReleaseGPUSampler(device_, sampler);
        }
        for (const auto& [key, pipeline] : so_pipelines_) {
            static_cast<void>(key);
            SDL_ReleaseGPUComputePipeline(device_, pipeline);
        }
        if (so_in_ != nullptr) SDL_ReleaseGPUBuffer(device_, so_in_);
        so_main_.device = device_;
        so_main_.release(false);
        so_own_.release(true);
        if (so_out_ != nullptr) SDL_ReleaseGPUBuffer(device_, so_out_);
        SDL_ReleaseGPUSampler(device_, sampler_);
        SDL_DestroyGPUDevice(device_);
    }

    WiiUGpu(const WiiUGpu&) = delete;
    WiiUGpu& operator=(const WiiUGpu&) = delete;

    Texture create_target(uint32_t width, uint32_t height,
                          std::span<const uint8_t> pixels = {},
                          HostFormat format = HostFormat::rgba8,
                          uint32_t scale = 1, uint32_t down = 1) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = sdl_format(format);
        info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                     SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = resscale::gpu_dim(width, scale, down);
        info.height = resscale::gpu_dim(height, scale, down);
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        auto* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            fail("SDL_CreateGPUTexture target");
        }
        Texture result{texture, width, height, format, 1,
                       static_cast<uint8_t>(scale), static_cast<uint8_t>(down)};
        if (!pixels.empty() && is_rgba8_family(format)) {
            upload(result, pixels);
        }
        return result;
    }

    Texture create_depth_target(uint32_t width, uint32_t height,
                                uint32_t scale = 1, uint32_t down = 1) {
        if (!depth_supported()) {
            fail("no depth format");
        }
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = depth_format_;
        info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
                     SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = resscale::gpu_dim(width, scale, down);
        info.height = resscale::gpu_dim(height, scale, down);
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        auto* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            fail("SDL_CreateGPUTexture depth");
        }
        return Texture{texture, width, height, HostFormat::rgba8, 1,
                       static_cast<uint8_t>(scale), static_cast<uint8_t>(down)};
    }

    // wwhd4 NWIIU_DEPTH_ARRAY: a depth 2D array texture that is only sampled
    // and filled by copy_layer() from per-slice depth targets (same format).
    bool depth_array_supported() {
        if (depth_array_support_ == 0) {
            depth_array_support_ =
                depth_supported() &&
                        SDL_GPUTextureSupportsFormat(device_, depth_format_,
                                                     SDL_GPU_TEXTURETYPE_2D_ARRAY,
                                                     SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
                                                         SDL_GPU_TEXTUREUSAGE_SAMPLER)
                    ? 1
                    : 2;
        }
        return depth_array_support_ == 1;
    }
    Texture create_depth_array(uint32_t width, uint32_t height, uint32_t layers,
                               uint32_t scale = 1, uint32_t down = 1) {
        if (!depth_array_supported()) {
            fail("no depth array format");
        }
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
        info.format = depth_format_;
        info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
                     SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = resscale::gpu_dim(width, scale, down);
        info.height = resscale::gpu_dim(height, scale, down);
        info.layer_count_or_depth = layers;
        info.num_levels = 1;
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        auto* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            fail("SDL_CreateGPUTexture depth array");
        }
        return Texture{texture, width, height, HostFormat::rgba8, 1,
                       static_cast<uint8_t>(scale), static_cast<uint8_t>(down)};
    }

    // Standalone depth/stencil clear (a pending clear that must land before
    // the texture is sampled or released).
    void clear_depth(Texture depth, const DepthClear& clear) {
        if (!clear.pending() || depth.handle == nullptr) {
            return;
        }
        dynres::renderer_counts().clears.fetch_add(1, std::memory_order_relaxed);
        if (gpu_batch_mode() == 2) {
            if (const char* why = gate_.before_new_pass()) flush(why);
            stream_.add_clear_depth(depth.handle, clear);
            maybe_full();
            return;
        }
        auto* command = command_buffer();
        const auto info = depth_target_info(depth, clear);
        auto* pass = SDL_BeginGPURenderPass(command, nullptr, 0, &info);
        SDL_EndGPURenderPass(pass);
        submit(command);
    }

    Texture create_texture(uint32_t width, uint32_t height,
                           std::span<const uint8_t> pixels,
                           HostFormat format = HostFormat::rgba8,
                           uint32_t levels = 1, uint32_t scale = 1, uint32_t down = 1) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = sdl_format(format);
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = resscale::gpu_dim(width, scale, down);
        info.height = resscale::gpu_dim(height, scale, down);
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        if (levels > 1 && is_rgba8_family(format) &&
            SDL_GPUTextureSupportsFormat(device_, info.format, info.type,
                                         SDL_GPU_TEXTUREUSAGE_SAMPLER |
                                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)) {
            // pmvisual NWIIU_TEX_MIPS: level 0 is uploaded, the rest is
            // generated on the GPU (needs the colour-target usage).
            levels = std::min<uint32_t>(levels, mip_levels_for(width, height));
            info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER |
                         SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
            info.num_levels = levels;
        } else {
            levels = 1;
        }
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        auto* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            fail("SDL_CreateGPUTexture sampled");
        }
        Texture result{texture, width, height, format,
                       static_cast<uint8_t>(levels), static_cast<uint8_t>(scale),
                       static_cast<uint8_t>(down)};
        if (!pixels.empty() && is_rgba8_family(format)) {
            upload(result, pixels);
        }
        return result;
    }

    // An empty span seeds every layer from the same zeroed transfer slice.
    // GPU-backed views then overwrite the slices that have guest writes.
    Texture create_texture_array(uint32_t width, uint32_t height, uint32_t layers,
                                 std::span<const uint8_t> pixels,
                                 uint32_t levels = 1,
                                 HostFormat format = HostFormat::rgba8, bool volume = false) {
        if (!valid_layered_upload(width, height, layers, texel_bytes(format), volume))
            throw std::invalid_argument("invalid GPU layered texture extent");
        const size_t layer_bytes = static_cast<size_t>(width) * height * texel_bytes(format);
        if (!pixels.empty() && pixels.size() != layer_bytes * layers)
            throw std::invalid_argument("incomplete GPU layered texture upload");
        SDL_GPUTextureCreateInfo info{};
        info.type = volume ? SDL_GPU_TEXTURETYPE_3D : SDL_GPU_TEXTURETYPE_2D_ARRAY;
        info.format = sdl_format(format);
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = width;
        info.height = height;
        info.layer_count_or_depth = layers;
        info.num_levels = 1;
        if (levels > 1 &&
            SDL_GPUTextureSupportsFormat(device_, info.format, info.type,
                                         SDL_GPU_TEXTUREUSAGE_SAMPLER |
                                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)) {
            levels = std::min<uint32_t>(levels, mip_levels_for(width, height));
            info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER |
                         SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
            info.num_levels = levels;
        } else {
            levels = 1;
        }
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        auto* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            fail("SDL_CreateGPUTexture array");
        }
        Texture result{texture, width, height, format,
                       static_cast<uint8_t>(levels)};
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                         pixels.empty() ? layer_bytes : pixels.size());
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_MapGPUTransferBuffer array");
        }
        if (pixels.empty()) std::memset(mapped, 0, layer_bytes);
        else std::memcpy(mapped, pixels.data(), pixels.size());
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        for (uint32_t layer = 0; layer < layers; ++layer) {
            const SDL_GPUTextureTransferInfo source{
                transfer, pixels.empty() ? 0u : static_cast<uint32_t>(layer_bytes * layer), width, height};
            const SDL_GPUTextureRegion destination{
                texture, 0, volume ? 0u : layer, 0, 0, volume ? layer : 0u, width, height, 1};
            SDL_UploadToGPUTexture(copy, &source, &destination, false);
        }
        SDL_EndGPUCopyPass(copy);
        if (levels > 1) {
            SDL_GenerateMipmapsForGPUTexture(command, texture);
        }
        submit(command);
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        return result;
    }

    // GPU-to-GPU copy (same format, top-left region common to both). Used
    // to sample a render target that is also the draw's output without a
    // CPU round trip; the queue orders it before the following draw.
    void copy(Texture source, Texture destination,
              stream::CopyWhy why = stream::CopyWhy::unknown,
              uint32_t dst_layer = 0, uint32_t dst_mip = 0) {
        if (source.scale != destination.scale || source.down != destination.down) {
            // pmload: a scaled and an unscaled target never share a region copy
            // (the allowlist is by size, so same-size copies match).
            std::fprintf(stderr, "RES-SCALE copy skipped: scale %u/%u -> %u/%u\n",
                         source.scale, source.down, destination.scale, destination.down);
            if (ui_census != nullptr) {
                ui_census->note_conflict(source.handle);
                ui_census->note_conflict(destination.handle);
            }
            return;
        }
        if (why == stream::CopyWhy::rt_snapshot) dynres::renderer_counts().rt_snapshot.fetch_add(1, std::memory_order_relaxed);
        else if (why == stream::CopyWhy::depth_snapshot) dynres::renderer_counts().depth_snapshot.fetch_add(1, std::memory_order_relaxed);
        if (dst_mip >= destination.levels || dst_mip >= 32) {
            throw std::runtime_error("GPU copy destination mip out of range");
        }
        const uint32_t cw = std::min(source.gw(),
                                     std::max(1u, destination.gw() >> dst_mip));
        const uint32_t ch = std::min(source.gh(),
                                     std::max(1u, destination.gh() >> dst_mip));
        if (gpu_batch_mode() == 2) {
            if (const char* why = gate_.before_new_pass()) flush(why);
            if (dst_layer == 0 && dst_mip == 0 && copy_dedup_on() &&
                stream_.repeats_pending_copy(source.handle, destination.handle, cw, ch, copy_dedup_ds())) {
                ++copy_dedup_skipped_;
                return;
            }
            stream_.add_copy(source.handle, destination.handle, cw, ch, why, dst_layer, dst_mip);
            maybe_full();
            return;
        }
        flush_if_used(source.handle);
        flush_if_used(destination.handle);
        auto* command = command_buffer();
        auto* pass = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureLocation from{source.handle, 0, 0, 0, 0, 0};
        const bool volume = why == stream::CopyWhy::volume_slice;
        const SDL_GPUTextureLocation to{destination.handle, dst_mip, volume ? 0u : dst_layer,
                                        0, 0, volume ? dst_layer : 0u};
        SDL_CopyGPUTextureToTexture(pass, &from, &to, cw, ch, 1, false);
        SDL_EndGPUCopyPass(pass);
        submit(command);
    }

    // NWIIU_GPU_SYNC bit0: wait for idle after each stream flush; bit1: wait
    // for idle before each texture upload (diagnostics for CPU/GPU ordering).
    static uint32_t gpu_sync_bits() {
        static const uint32_t bits = [] {
            const char* v = std::getenv("NWIIU_GPU_SYNC");
            return v != nullptr ? static_cast<uint32_t>(std::strtoul(v, nullptr, 10)) : 0u;
        }();
        return bits;
    }

    // cscemu NWIIU_TEX_BC_NATIVE: native BCn sampled textures (Cemu-style:
    // the GPU decodes the blocks; the CPU only detiles). sdl_format() keeps
    // its RGBA8 fallback for BC host formats (other paths rely on it), so
    // the BC mapping lives here and is used by these functions only.
    static SDL_GPUTextureFormat sdl_bc_format(HostFormat f) {
        switch (f) {
        case HostFormat::bc1: return SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
        case HostFormat::bc1_srgb: return SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB;
        case HostFormat::bc3: return SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
        case HostFormat::bc3_srgb: return SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB;
        case HostFormat::bc4: return SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM;
        case HostFormat::bc5: return SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM;
        default: return SDL_GPU_TEXTUREFORMAT_INVALID;
        }
    }
    bool bc_supported(HostFormat f) {
        const SDL_GPUTextureFormat fmt = sdl_bc_format(f);
        if (fmt == SDL_GPU_TEXTUREFORMAT_INVALID) return false;
        const auto at = static_cast<size_t>(f);
        if (at >= bc_support_.size()) return false;
        if (bc_support_[at] == 0) {
            bc_support_[at] = SDL_GPUTextureSupportsFormat(device_, fmt, SDL_GPU_TEXTURETYPE_2D,
                                                           SDL_GPU_TEXTUREUSAGE_SAMPLER)
                                  ? 1
                                  : 2;
        }
        return bc_support_[at] == 1;
    }
    // levels[i] = level i as tightly packed row-major 4x4 blocks
    // (ceil(w_i/4) x ceil(h_i/4) blocks). Empty handle on failure.
    Texture create_bc_texture(uint32_t width, uint32_t height, HostFormat format,
                              const std::vector<std::vector<uint8_t>>& levels) {
        if (levels.empty() || !bc_supported(format)) return {};
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = sdl_bc_format(format);
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = width;
        info.height = height;
        info.layer_count_or_depth = 1;
        info.num_levels = static_cast<uint32_t>(
            std::min<size_t>(levels.size(), mip_levels_for(width, height)));
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        auto* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) return {};
        Texture result{texture, width, height, format, static_cast<uint8_t>(info.num_levels)};
        upload_bc_levels(result, levels);
        return result;
    }
    void upload_bc_levels(Texture texture, const std::vector<std::vector<uint8_t>>& levels) {
        flush_if_used(texture.handle, "upload");
        const uint32_t count =
            std::min<uint32_t>(static_cast<uint32_t>(levels.size()), texture.levels);
        size_t total = 0;
        for (uint32_t i = 0; i < count; ++i) total += levels[i].size();
        if (total == 0) return;
        ptrace_blit("upload_bc", texture.handle, total);
        {
            size_t staged = 0;
            for (uint32_t i = 0; i < count; ++i) staged += texbatch::align_up(levels[i].size());
            if (upl_begin(texture.handle, staged)) {
                for (uint32_t i = 0; i < count; ++i) {
                    const uint32_t lw = std::max<uint32_t>(1u, texture.width >> i);
                    const uint32_t lh = std::max<uint32_t>(1u, texture.height >> i);
                    upl_.add_copy(texture.handle, i, lw, lh,
                                  upl_put(levels[i].data(), levels[i].size()));
                }
                return;
            }
        }
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, total);
        auto* mapped = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, transfer, false));
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_MapGPUTransferBuffer bc");
        }
        size_t at = 0;
        for (uint32_t i = 0; i < count; ++i) {
            std::memcpy(mapped + at, levels[i].data(), levels[i].size());
            at += levels[i].size();
        }
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        at = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t lw = std::max<uint32_t>(1u, texture.width >> i);
            const uint32_t lh = std::max<uint32_t>(1u, texture.height >> i);
            const SDL_GPUTextureTransferInfo src{transfer, static_cast<uint32_t>(at), lw, lh};
            const SDL_GPUTextureRegion dst{texture.handle, i, 0, 0, 0, 0, lw, lh, 1};
            SDL_UploadToGPUTexture(copy, &src, &dst, false);
            at += levels[i].size();
        }
        SDL_EndGPUCopyPass(copy);
        submit(command);
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
    }

    // pmgrain NWIIU_TEX_GUEST_MIPS: level 0 plus the guest's own (authored)
    // mip levels 1..n, RGBA8 each, uploaded as they are (no generated mips).
    // Levels the texture has beyond the given ones are generated from the
    // last given level's chain (SDL generates the whole chain from level 0,
    // so the given levels are uploaded after it to replace the generated ones).
    void upload_levels(Texture texture, std::span<const uint8_t> level0,
                       const std::vector<std::vector<uint8_t>>& levels) {
        if (texture.scale > 1 || texture.down > 1 || levels.empty() || texture.levels <= 1) {
            upload(texture, level0);
            return;
        }
        const uint32_t count = std::min<uint32_t>(
            static_cast<uint32_t>(levels.size()), texture.levels - 1u);
        bool complete = count + 1u >= texture.levels;
        for (uint32_t i = 0; i < count; ++i) {
            const uint64_t lw = std::max<uint32_t>(1u, texture.width >> (i + 1));
            const uint64_t lh = std::max<uint32_t>(1u, texture.height >> (i + 1));
            if (levels[i].size() != lw * lh * 4) {
                upload(texture, level0);  // malformed: generated chain
                return;
            }
        }
        flush_if_used(texture.handle, "upload");
        if ((gpu_sync_bits() & 2u) != 0) {
            flush();
            SDL_WaitForGPUIdle(device_);
        }
        size_t total = level0.size();
        for (uint32_t i = 0; i < count; ++i) total += levels[i].size();
        ptrace_blit(complete ? "upload_levels" : "upload_levels+mip", texture.handle, total);
        {
            size_t staged = texbatch::align_up(level0.size());
            for (uint32_t i = 0; i < count; ++i) staged += texbatch::align_up(levels[i].size());
            if (upl_begin(texture.handle, staged)) {
                upl_.add_copy(texture.handle, 0, texture.width, texture.height,
                              upl_put(level0.data(), level0.size()));
                if (!complete) {
                    upl_.add_generate(texture.handle);
                }
                for (uint32_t i = 0; i < count; ++i) {
                    const uint32_t lw = std::max<uint32_t>(1u, texture.width >> (i + 1));
                    const uint32_t lh = std::max<uint32_t>(1u, texture.height >> (i + 1));
                    upl_.add_copy(texture.handle, i + 1u, lw, lh,
                                  upl_put(levels[i].data(), levels[i].size()),
                                  texbatch::Phase::after_mips);
                }
                return;
            }
        }
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, total);
        auto* mapped = static_cast<uint8_t*>(
            SDL_MapGPUTransferBuffer(device_, transfer, false));
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_MapGPUTransferBuffer levels");
        }
        std::memcpy(mapped, level0.data(), level0.size());
        size_t at = level0.size();
        for (uint32_t i = 0; i < count; ++i) {
            std::memcpy(mapped + at, levels[i].data(), levels[i].size());
            at += levels[i].size();
        }
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureTransferInfo src0{transfer, 0, texture.width,
                                              texture.height};
        const SDL_GPUTextureRegion dst0{texture.handle, 0, 0, 0, 0, 0,
                                        texture.width, texture.height, 1};
        SDL_UploadToGPUTexture(copy, &src0, &dst0, false);
        SDL_EndGPUCopyPass(copy);
        if (!complete) {
            // deeper levels the guest did not give: generated from level 0
            SDL_GenerateMipmapsForGPUTexture(command, texture.handle);
        }
        copy = SDL_BeginGPUCopyPass(command);
        at = level0.size();
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t lw = std::max<uint32_t>(1u, texture.width >> (i + 1));
            const uint32_t lh = std::max<uint32_t>(1u, texture.height >> (i + 1));
            const SDL_GPUTextureTransferInfo src{transfer, static_cast<uint32_t>(at),
                                                 lw, lh};
            const SDL_GPUTextureRegion dst{texture.handle, i + 1u, 0, 0, 0, 0,
                                           lw, lh, 1};
            SDL_UploadToGPUTexture(copy, &src, &dst, false);
            at += levels[i].size();
        }
        SDL_EndGPUCopyPass(copy);
        submit(command);
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
    }

    // NWIIU_NX_RENDER_SCALE: filtered whole-image stretch (a downscaled scene
    // target into the guest-size scan texture, which needs COLOR_TARGET usage).
    void blit_stretch(Texture source, Texture destination) {
        flush("blit");
        auto* command = command_buffer();
        SDL_GPUBlitInfo info{};
        info.source.texture = source.handle;
        info.source.w = source.gw();
        info.source.h = source.gh();
        info.destination.texture = destination.handle;
        info.destination.w = destination.gw();
        info.destination.h = destination.gh();
        info.load_op = SDL_GPU_LOADOP_DONT_CARE;
        info.filter = SDL_GPU_FILTER_LINEAR;
        SDL_BlitGPUTexture(command, &info);
        submit(command);
    }

    void upload(Texture texture, std::span<const uint8_t> pixels_in) {
        flush_if_used(texture.handle, "upload");
        // pmload: guest-size pixels into a scaled target (nearest).
        std::vector<uint8_t> scaled_pixels;
        std::span<const uint8_t> pixels = pixels_in;
        if (texture.down > 1) {
            // NWIIU_RT_SCALE: guest-size pixels into a downscaled target (point).
            scaled_pixels = resscale::resample_nearest(
                pixels_in.data(), texture.width, texture.height, texture.gw(), texture.gh(),
                static_cast<uint32_t>(pixels_in.size() /
                                      (static_cast<size_t>(texture.width) * texture.height)));
            pixels = scaled_pixels;
        } else if (texture.scale > 1) {
            scaled_pixels = resscale::upsample_nearest(
                pixels_in.data(), texture.width, texture.height,
                static_cast<uint32_t>(pixels_in.size() /
                                      (static_cast<size_t>(texture.width) * texture.height)),
                texture.scale);
            pixels = scaled_pixels;
        }
        if ((gpu_sync_bits() & 2u) != 0) {
            flush();
            SDL_WaitForGPUIdle(device_);
        }
        ptrace_blit(texture.levels > 1 ? "upload+mip" : "upload", texture.handle,
                    pixels.size());
        if (upl_begin(texture.handle, texbatch::align_up(pixels.size()))) {
            const size_t at = upl_put(pixels.data(), pixels.size());
            upl_.add_copy(texture.handle, 0, texture.gw(),
                          texture.gh(), at);
            if (texture.levels > 1) {
                upl_.add_generate(texture.handle);
            }
            return;
        }
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                         pixels.size());
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_MapGPUTransferBuffer texture");
        }
        std::memcpy(mapped, pixels.data(), pixels.size());
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureTransferInfo source{
            transfer, 0, texture.gw(), texture.gh()};
        const SDL_GPUTextureRegion destination{
            texture.handle, 0, 0, 0, 0, 0, texture.gw(),
            texture.gh(), 1};
        SDL_UploadToGPUTexture(copy, &source, &destination, false);
        SDL_EndGPUCopyPass(copy);
        if (texture.levels > 1) {
            SDL_GenerateMipmapsForGPUTexture(command, texture.handle);
        }
        submit(command);
        // no wait_idle(): SDL_GPU defers the release of an in-flight
        // transfer buffer until the copy has finished, and the queue orders
        // the copy before later draws. (A device-wide wait per upload was
        // ~10% of the title frame.)
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
    }

    void release(Texture texture) {
        drain_prepared();
        flush_if_used(texture.handle, "release");
        if (upl_.contains(texture.handle)) {
            flush_uploads();
        }
        if (texture.handle != nullptr) {
            swizzle_views_.release(texture.handle,
                                   [this](SDL_GPUTexture* view) { SDL_ReleaseGPUTexture(device_, view); });
            SDL_ReleaseGPUTexture(device_, texture.handle);
        }
    }

    void clear(Texture target, const std::array<float, 4>& color) {
        dynres::renderer_counts().clears.fetch_add(1, std::memory_order_relaxed);
        if (gpu_batch_mode() == 2) {
            if (const char* why = gate_.before_new_pass()) flush(why);
            stream_.add_clear(target.handle, color);
            maybe_full();
            return;
        }
        flush_if_used(target.handle);
        auto* command = command_buffer();
        const SDL_GPUColorTargetInfo info{
            target.handle, 0, 0,
            {color[0], color[1], color[2], color[3]},
            SDL_GPU_LOADOP_CLEAR, SDL_GPU_STOREOP_STORE,
            nullptr, 0, 0, false, false, 0, 0};
        auto* pass = SDL_BeginGPURenderPass(command, &info, 1, nullptr);
        SDL_EndGPURenderPass(pass);
        submit(command);
    }

    void set_query(const visibility::Token& q) { query_ = q; }
    // nxcull NWIIU_NX_DRAW_CULL=1: a guest query is open (its draws are never dropped).
    bool query_active() const { return bool(query_); }
    // nxcull: the renderer drops this draw's GPU call; the per-draw hints set for it are consumed
    // exactly as draw() would (none may leak into the next draw).
    void skip_draw() {
        pipe_hint_ = PipeHint{};
        pending_hole_vs_ = pending_hole_fs_ = {};
        pending_ubind_[0].clear(), pending_ubind_[1].clear();
        pending_index_owner_.reset();
    }

    // ---- draw submission (NWIIU_GPU_BATCH=1 records, flush() submits) ----
    dynres::UiNative* ui_census{};  // nxscalectl NWIIU_NX_UI_NATIVE (renderer-owned; null = off)
    void note_ui_draw(const Texture& target, const DrawExtras& extras, const Raster* raster) {
        const bool scaled_depth = raster != nullptr && raster->depth.handle != nullptr && raster->depth.down > 1;
        ui_census->note_draw(target.handle, scaled_depth);
        for (const auto& t : extras.mrt) ui_census->note_draw(t.handle, scaled_depth);
    }

    void draw(const std::tuple<uint32_t, uint32_t, uint32_t>& key,
              const LatteTranslation& translated, Texture target,
              std::span<const VertexStream> streams,
              std::span<const uint32_t> indices,
              std::span<const uint32_t> vertex_uniforms,
              std::span<const uint32_t> fragment_uniforms,
              std::span<const Texture> vertex_sampled,
              std::span<const Texture> sampled,
              const DrawExtras& extras = {},
              const Raster* raster = nullptr) {
        const PipeHintScope pipe_scope(pipe_hint_);  // nxdrawpkt slot 4
        if (ui_census != nullptr) note_ui_draw(target, extras, raster);
        const auto t0 = timing_now();
        if (gpu_batch_mode() == 2) {
            stream_draw(key, translated, target, streams, indices,
                        vertex_uniforms, fragment_uniforms, vertex_sampled,
                        sampled, extras, raster);
            pending_hole_vs_ = pending_hole_fs_ = {};
            pending_regs_vs_ = pending_regs_fs_ = regspan::kWhole;
            pending_ubind_[0].clear(), pending_ubind_[1].clear();
            pending_index_owner_.reset();
            timing_note(t0, false);
            return;
        }
        pending_hole_vs_ = pending_hole_fs_ = {};  // only the stream path stores compact images
        pending_regs_vs_ = pending_regs_fs_ = regspan::kWhole;
        pending_ubind_[0].clear(), pending_ubind_[1].clear();
        pending_index_owner_.reset();
        if (!gpu_batch_enabled() || !batchable(target, extras, raster)) {
            flush();  // keep order against already-recorded batched draws
            draw_immediate(key, translated, target, streams, indices,
                           vertex_uniforms, fragment_uniforms, vertex_sampled,
                           sampled, extras, raster);
            timing_note(t0, false);
            return;
        }
        auto* pipeline = graphics_pipeline(key, translated, streams, {}, 0);
        if (pipeline == nullptr) {  // NWIIU_SHADER_ASYNC: build pending, skip
            timing_note(t0, false);
            return;
        }
        Rec rec = begin_rec(pipeline, target, streams, vertex_sampled, sampled);
        const auto index_bytes = std::span<const uint8_t>{
            reinterpret_cast<const uint8_t*>(indices.data()),
            indices.size_bytes()};
        rec.index_offset = stage(index_bytes);
        rec.fragment_uniform = stage_uniform(fragment_uniforms, 1);
        rec.sub_first = static_cast<uint32_t>(subs_.size());
        subs_.push_back({stage_uniform(vertex_uniforms, 0),
                         static_cast<uint32_t>(indices.size()), extras.first_instance});
        rec.sub_count = 1;
        rec.has_vertex_uniform = true;
        recs_.push_back(rec);
        maybe_full();
        timing_note(t0, false);
    }

    void draw_rects(
        const std::tuple<uint32_t, uint32_t, uint32_t>& key,
        const LatteTranslation& translated, Texture target,
        std::span<const VertexStream> streams,
        std::span<const RectQuad> rects,
        std::span<const uint32_t> base_vertex_uniforms,
        std::span<const uint32_t> fragment_uniforms,
        std::span<const Texture> vertex_sampled,
        std::span<const Texture> sampled,
        const DrawExtras& extras = {},
        const Raster* raster = nullptr) {
        const auto t0 = timing_now();
        if (gpu_batch_mode() == 2) {
            stream_draw_rects(key, translated, target, streams, rects,
                              base_vertex_uniforms, fragment_uniforms,
                              vertex_sampled, sampled, extras, raster);
            pending_ubind_[0].clear(), pending_ubind_[1].clear();
            timing_note(t0, false);
            return;
        }
        pending_ubind_[0].clear(), pending_ubind_[1].clear();
        if (!gpu_batch_enabled() || !batchable(target, extras, raster)) {
            flush();  // keep order against already-recorded batched draws
            draw_rects_immediate(key, translated, target, streams, rects,
                                 base_vertex_uniforms, fragment_uniforms,
                                 vertex_sampled, sampled, extras, raster);
            timing_note(t0, false);
            return;
        }
        if (base_vertex_uniforms.size() < 8 * 4) {
            throw std::runtime_error("short GX2 rect vertex uniform table");
        }
        auto* pipeline = graphics_pipeline(key, translated, streams, {}, 0);
        if (pipeline == nullptr) {  // NWIIU_SHADER_ASYNC: build pending, skip
            timing_note(t0, false);
            return;
        }
        Rec rec = begin_rec(pipeline, target, streams, vertex_sampled, sampled);
        constexpr std::array<uint32_t, 6> quad_indices{0, 1, 2, 1, 2, 3};
        rec.index_offset = stage(std::span<const uint8_t>{
            reinterpret_cast<const uint8_t*>(quad_indices.data()),
            sizeof(quad_indices)});
        rec.fragment_uniform = stage_uniform(fragment_uniforms, 1);
        rec.sub_first = static_cast<uint32_t>(subs_.size());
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
            subs_.push_back({stage_uniform(vertex_uniforms, 0),
                             static_cast<uint32_t>(quad_indices.size()), extras.first_instance});
        }
        rec.sub_count = static_cast<uint32_t>(rects.size());
        rec.has_vertex_uniform = true;
        recs_.push_back(rec);
        maybe_full();
        timing_note(t0, false);
    }

    // Uploads the staged vertex/index/uniform data once and submits every
    // recorded draw in one command buffer, one render pass per run of draws
    // with the same target.
    // `why` names the trigger for the NWIIU_PASS_TRACE diagnostic only.
    void flush(const char* why = "ext") {
        flush_records(why, false);
        drain_prepared();
    }

private:
    void drain_prepared() {
        if (prepared_) prepared_->drain();
    }

    void flush_records(const char* why, bool overlap) {
        flush_why_ = why;
        flush_uploads();  // cspresent NWIIU_TEX_UPLOAD_BATCH: staged uploads first
        if (gpu_batch_mode() == 2) {
            flush_stream();
            return;
        }
        if (recs_.empty()) {
            return;
        }
        const auto t0 = timing_now();
        const size_t bytes = arena_.used();
        timing_draws_ += recs_.size();
        if (prepared_) {
            prepared_->submit([&](RecordedBatch& b) {
                b.bytes = bytes;
                b.stage.swap(stage_);
                b.draws.swap(recs_);
                b.subs.swap(subs_);
                b.vertices.swap(vb_pool_);
                b.textures.swap(tex_pool_);
                b.uniforms.swap(uniforms_);
                b.words.swap(uniform_words_);
            });
            if (!overlap) drain_prepared();
        } else {
            encode_records(bytes, stage_, recs_, subs_, vb_pool_, tex_pool_,
                           uniforms_, uniform_words_);
        }
        recs_.clear();
        subs_.clear();
        vb_pool_.clear();
        tex_pool_.clear();
        uniforms_.clear();
        uniform_words_.clear();
        ubinds_.clear();  // nxublock
        if (uni_pool_) uni_pool_->recycle();  // nxL1A: the batch's pooled images are dead
        uni_dedupe_vs_.reset();
        uni_dedupe_fs_.reset();
        vertex_stage_cache_.clear();
        arena_.reset();
        timing_note(t0, true);
    }

public:
    // ---- NWIIU_GPU_BATCH=2: recorded stream (gpu_stream.h) ----
    static stream::DynState dyn_state(const Raster* raster) {
        stream::DynState dyn;
        if (raster != nullptr && (raster->key >> 63) != 0) {
            dyn.viewport = raster->viewport;
            dyn.scissor = raster->scissor;
            dyn.stencil_ref = raster->stencil_ref;
            dyn.blend = raster->blend_constant;
        }
        return dyn;
    }

    stream::DrawRec stream_begin(SDL_GPUGraphicsPipeline* pipeline,
                                 Texture target,
                                 std::span<const VertexStream> streams,
                                 std::span<const Texture> vertex_sampled,
                                 std::span<const Texture> sampled,
                                 const DrawExtras& extras,
                                 const Raster* raster) {
        stream::DrawRec rec;
        rec.pipeline = pipeline;
        rec.colors[rec.color_count++] = target.handle;
        for (const auto& t : extras.mrt) {
            if (rec.color_count < stream::kMaxColor) {
                rec.colors[rec.color_count++] = t.handle;
            }
        }
        if (raster != nullptr && raster->depth.handle != nullptr) {
            rec.depth = raster->depth.handle;
            if ((raster->depth.gw() != target.gw() || raster->depth.gh() != target.gh()) &&
                (raster->depth.down > 1 || target.down > 1)) {
                static bool warned = false;  // NWIIU_RT_SCALE rule hit only one of colour / depth
                if (!warned) {
                    warned = true;
                    std::fprintf(stderr, "RT-SCALE colour %ux%u vs depth %ux%u differ (rule too narrow)\n",
                                 target.gw(), target.gh(), raster->depth.gw(), raster->depth.gh());
                }
            }
            rec.depth_clear = raster->clear;
            if (const auto info = unpack_raster_key(raster->key); info && (raster->key >> 63) != 0) {
                rec.ds_writes = stream::raster_writes_ds(*info);
            }
        }
        rec.dyn = dyn_state(raster);
        rec.width = target.gw();
        rec.height = target.gh();
        rec.scale = target.scale;
        rec.down = target.down;
        rec.vb_first = static_cast<uint32_t>(vb_pool_.size());
        rec.vb_count = static_cast<uint32_t>(streams.size());
        for (const auto& s : streams) {
            vb_pool_.push_back(stage_vertex(s));
        }
        rec.vs_first = static_cast<uint32_t>(stream_.tex_pool().size());
        rec.vs_count = static_cast<uint32_t>(vertex_sampled.size());
        for (size_t i = 0; i < vertex_sampled.size(); ++i) {
            stream_.push_tex(vertex_sampled[i].handle, extras.vs_sampler(i, sampler_));
        }
        rec.ps_first = static_cast<uint32_t>(stream_.tex_pool().size());
        rec.ps_count = static_cast<uint32_t>(sampled.size());
        for (size_t i = 0; i < sampled.size(); ++i) {
            auto* custom = i < extras.ps_samplers.size() ? extras.ps_samplers[i]
                                                         : nullptr;
            stream_.push_tex(sampled[i].handle,
                             custom != nullptr ? custom : sampler_);
        }
        return rec;
    }

    void stream_draw(const std::tuple<uint32_t, uint32_t, uint32_t>& key,
                     const LatteTranslation& translated, Texture target,
                     std::span<const VertexStream> streams,
                     std::span<const uint32_t> indices,
                     std::span<const uint32_t> vertex_uniforms,
                     std::span<const uint32_t> fragment_uniforms,
                     std::span<const Texture> vertex_sampled,
                     std::span<const Texture> sampled,
                     const DrawExtras& extras, const Raster* raster) {
        align_before_draw(target, extras, raster, vertex_sampled, sampled);
        cpprof::mark(cpprof::Align);
        auto* pipeline = graphics_pipeline(key, translated, streams,
                                           target_formats_list(target, extras).span(),
                                           raster ? raster->key : 0,
                                           raster ? raster->mrt_masks : 0,
                                           raster ? raster->mrt_blend
                                                  : std::array<uint32_t, 7>{});
        cpprof::mark(cpprof::Pipeline);
        if (pipeline == nullptr) {  // NWIIU_SHADER_ASYNC: build pending, skip
            cpprof::count(cpprof::PipeSkips);
            note_skipped_draw(raster);
            return;
        }
        auto rec = stream_begin(pipeline, target, streams, vertex_sampled,
                                sampled, extras, raster);
        if (take_gs_index(rec, indices)) {  // macyoshi-gsbatch: the GS kernel's triangle list, in place
            pending_index_owner_.reset();
        } else if (!stage_resident_index(rec, indices)) {
            rec.index_offset = stage(std::span<const uint8_t>{
                reinterpret_cast<const uint8_t*>(indices.data()),
                indices.size_bytes()});
            ++dd_stats_.idx_staged;
        } else {
            ++dd_stats_.idx_resident;
        }
        rec.fragment_uniform = stage_uniform_direct(fragment_uniforms, uni_dedupe_fs_, pending_hole_fs_, 1, pending_regs_fs_);
        rec.sub_first = static_cast<uint32_t>(subs_.size());
        subs_.push_back({stage_uniform_direct(vertex_uniforms, uni_dedupe_vs_, pending_hole_vs_, 0, pending_regs_vs_),
                         static_cast<uint32_t>(indices.size()), extras.first_instance, query_});
        rec.sub_count = 1;
        has_queries_ |= bool(query_);
        stream_.add_draw(rec);
        cpprof::count(cpprof::Recorded);
        cpprof::count(cpprof::VsUniBytes, vertex_uniforms.size_bytes());
        cpprof::count(cpprof::PsUniBytes, fragment_uniforms.size_bytes());
        cpprof::mark(cpprof::Record);
        maybe_full();
    }

    void stream_draw_rects(const std::tuple<uint32_t, uint32_t, uint32_t>& key,
                           const LatteTranslation& translated, Texture target,
                           std::span<const VertexStream> streams,
                           std::span<const RectQuad> rects,
                           std::span<const uint32_t> base_vertex_uniforms,
                           std::span<const uint32_t> fragment_uniforms,
                           std::span<const Texture> vertex_sampled,
                           std::span<const Texture> sampled,
                           const DrawExtras& extras, const Raster* raster) {
        if (base_vertex_uniforms.size() < 8 * 4) {
            throw std::runtime_error("short GX2 rect vertex uniform table");
        }
        align_before_draw(target, extras, raster, vertex_sampled, sampled);
        auto* pipeline = graphics_pipeline(key, translated, streams,
                                           target_formats_list(target, extras).span(),
                                           raster ? raster->key : 0,
                                           raster ? raster->mrt_masks : 0,
                                           raster ? raster->mrt_blend
                                                  : std::array<uint32_t, 7>{});
        if (pipeline == nullptr) {  // NWIIU_SHADER_ASYNC: build pending, skip
            note_skipped_draw(raster);
            return;
        }
        auto rec = stream_begin(pipeline, target, streams, vertex_sampled,
                                sampled, extras, raster);
        constexpr std::array<uint32_t, 6> quad_indices{0, 1, 2, 1, 2, 3};
        rec.index_offset = stage(std::span<const uint8_t>{
            reinterpret_cast<const uint8_t*>(quad_indices.data()),
            sizeof(quad_indices)});
        rec.fragment_uniform = stage_uniform(fragment_uniforms, 1);
        rec.sub_first = static_cast<uint32_t>(subs_.size());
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
            subs_.push_back({stage_uniform(vertex_uniforms, 0),
                             static_cast<uint32_t>(quad_indices.size()), extras.first_instance, query_});
        }
        rec.sub_count = static_cast<uint32_t>(rects.size());
        has_queries_ |= bool(query_);
        stream_.add_draw(rec);
        maybe_full();
    }

    void flush_stream() {
        if (stream_.empty()) {
            return;
        }
        cpprof::FlushScope cp_flush;
        const auto t0 = timing_now();
        const auto phase_now = [&] {
            return stage_trace_ ? std::chrono::steady_clock::now()
                                : std::chrono::steady_clock::time_point{};
        };
        const auto plan_start = phase_now();
        // nxdrawfast NWIIU_NX_DRAW_STAGES: flush phases + the encode split of 1 draw in n
        const bool ds_on = ds_agg_.n != 0;
        const auto ds_now = [ds_on] { return ds_on ? cpprof::now_ns() : uint64_t{0}; };
        uint64_t ds_t[5]{};  // plan, upload, encode, submit starts, end
        ds_t[0] = ds_now();
        stream::PlanStats stats;
        auto plan = stream::build_plan(stream_, &stats);
        if (loadstore_on()) {
            const auto ss = stream::apply_store_policy(stream_, plan);
            ls_.passes += stats.passes;
            ls_.color_dc += ss.color;
            ls_.depth_dc += ss.depth;
            ls_.stencil_dc += ss.stencil;
            for (const auto& step : plan) {
                if (step.kind != stream::StepKind::begin_pass) continue;
                const auto& r = stream_.draws()[step.draw];
                ls_.color_att += r.color_count;
                ls_.depth_att += r.depth != nullptr;
            }
        }
        if (loadstore_on() || pass_align_cap() != 0 || ptrace_range_.on) {
            ++flush_why_count_[flush_why_];
        }
        const auto upload_start = phase_now();
        ds_t[1] = ds_now();
        auto* command = command_buffer();
        encode_so_gpu(command);  // yoshidraw2: gathers before the draws that bind them
        encode_gs_gpu(command);  // macyoshi-gsbatch: GS kernels + splits before the draws that bind them
        const size_t bytes = arena_.used();
        if (ptrace_range_.contains(stage_swap_)) {
            std::fprintf(stderr, "PT swap=%u b=%u why=%s ent=%zu draws=%u bytes=%zu res=%zu\n",
                         stage_swap_, stage_batch_in_frame_, flush_why_, stream_.size(),
                         stats.draws, bytes, resident_uploads_.size());
            for (const auto& line : passtrace::format_plan(stream_, plan, ptrace_ids_)) {
                std::fprintf(stderr, "PT %s\n", line.c_str());
            }
        }
        if (bytes != 0) {
            ensure_batch_buffers(bytes);
            auto* mapped = static_cast<uint8_t*>(
                SDL_MapGPUTransferBuffer(device_, batch_transfer_, true));
            if (mapped == nullptr) {
                fail("SDL_MapGPUTransferBuffer batch");
            }
            std::memcpy(mapped, stage_.data(), bytes);
            SDL_UnmapGPUTransferBuffer(device_, batch_transfer_);
            gpuenc::TagScope enc_tag("arena");  // pm18 diag
            auto* copy_pass = SDL_BeginGPUCopyPass(command);
            const SDL_GPUTransferBufferLocation source{batch_transfer_, 0};
            const SDL_GPUBufferRegion destination{
                batch_buffer_, 0, static_cast<uint32_t>(bytes)};
            SDL_UploadToGPUBuffer(copy_pass, &source, &destination, true);
            for (const auto& upload : resident_uploads_) {
                const SDL_GPUTransferBufferLocation from{batch_transfer_, upload.offset};
                // pm30: a slab region is written in place (cycle=false): SDL's single
                // queue orders it after earlier commands that read a reused range.
                const SDL_GPUBufferRegion to{upload.buffer, upload.destination, upload.bytes};
                SDL_UploadToGPUBuffer(copy_pass, &from, &to, false);
            }
            SDL_EndGPUCopyPass(copy_pass);
        }
        const auto encode_start = phase_now();
        ds_t[2] = ds_now();
        const bool trace_batch = stage_trace_ && stage_trace_batches_ < 256;
        char group[128]{};
        if (trace_batch) {
            std::snprintf(group,sizeof(group),"GX2 swap=%u batch=%u bytes=%zu draws=%zu",
                          stage_swap_,stage_batch_in_frame_,bytes,stream_.draws().size());
            SDL_PushGPUDebugGroup(command,group);
            std::fprintf(stderr,"GPU-BATCH swap=%u batch=%u bytes=%zu draws=%zu steps=%zu\n",
                stage_swap_,stage_batch_in_frame_,bytes,stream_.draws().size(),plan.size());
            ++stage_trace_batches_;
        }
        const auto passes_before=stat_passes_;
        SDL_GPURenderPass* pass = nullptr;
        stream::BindState bound;
        SdlDrawBindings draw_bindings;
        std::vector<SDL_GPUBufferBinding> vb;
        std::vector<SDL_GPUTextureSamplerBinding> vs, ps;
        const auto color_info = [](SDL_GPUTexture* t, bool clear,
                                   const std::array<float, 4>& c,
                                   bool dont_store = false) {
            return SDL_GPUColorTargetInfo{
                t, 0, 0, {c[0], c[1], c[2], c[3]},
                clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD,
                dont_store ? SDL_GPU_STOREOP_DONT_CARE : SDL_GPU_STOREOP_STORE,
                nullptr, 0, 0, false, false, 0, 0};
        };
        bool counting = false;
        uni_push_.reset();
        for (const auto& step : plan) {
            // nucp S1: uniform push shadow lives within one render pass.
            if (step.kind != stream::StepKind::draw) uni_push_.reset();
            switch (step.kind) {
            case stream::StepKind::begin_pass: {
                if (has_queries_) {
                    // Arm only those passes that include a queried draw.
                    for (auto it = &step + 1; it != plan.data() + plan.size() &&
                         it->kind == stream::StepKind::draw; ++it) {
                        const auto& d = stream_.draws()[it->draw];
                        if (d.sub_count && subs_[d.sub_first].query) {
                            counting = true;
                            visibility::begin_pass();
                            break;
                        }
                    }
                }
                const auto& rec = stream_.draws()[step.draw];
                if(trace_batch) std::fprintf(stderr,
                    "GPU-PASS swap=%u batch=%u draw=%u target=%p pipeline=%p size=%ux%u colors=%u depth=%u\n",
                    stage_swap_,stage_batch_in_frame_,step.draw,rec.colors[0],rec.pipeline,
                    rec.width,rec.height,rec.color_count,rec.depth!=nullptr);
                std::array<SDL_GPUColorTargetInfo, 8> color{};
                for (uint32_t i = 0; i < rec.color_count; ++i) {
                    color[i] = color_info(
                        const_cast<SDL_GPUTexture*>(
                            static_cast<const SDL_GPUTexture*>(rec.colors[i])),
                        (step.color_clear_mask >> i) & 1u,
                        step.clear_colors[i],
                        ((step.color_dont_store_mask >> i) & 1u) != 0);
                }
                if (rec.depth != nullptr) {
                    Texture depth;
                    depth.handle = const_cast<SDL_GPUTexture*>(
                        static_cast<const SDL_GPUTexture*>(rec.depth));
                    const auto info = depth_target_info(depth, step.depth_clear,
                                                        step.depth_dont_store,
                                                        step.stencil_dont_store);
                    pass = SDL_BeginGPURenderPass(command, color.data(),
                                                  rec.color_count, &info);
                } else {
                    pass = SDL_BeginGPURenderPass(command, color.data(),
                                                  rec.color_count, nullptr);
                }
                if (dd_uni_) dd_pass_begin();  // macdirect: this pass's encoder
                if (nxmalloc::on())
                    bound.reset();  // nxmalloc: keep the vectors' capacity
                else
                    bound = stream::BindState{};
                ++stat_passes_;
                break;
            }
            case stream::StepKind::draw: {
                const bool ds_smp = ds_on && ds_smp_.tick();  // nxdrawfast: this draw is timed
                uint64_t ds_e[drawstages::kEnc]{};
                uint64_t ds_c = ds_smp ? cpprof::now_ns() : 0;
                const auto& rec = stream_.draws()[step.draw];
                const auto decision = stream::decide_binds(bound, stream_, rec);
                if (decision.pipeline) {
                    draw_bindings.reset();
                    SDL_BindGPUGraphicsPipeline(
                        pass, const_cast<SDL_GPUGraphicsPipeline*>(
                                  static_cast<const SDL_GPUGraphicsPipeline*>(
                                      rec.pipeline)));
                }
                if ((decision.dyn & stream::kDynViewport) != 0) {
                    SDL_GPUViewport viewport{0.0f, 0.0f,
                                             static_cast<float>(rec.width),
                                             static_cast<float>(rec.height),
                                             0.0f, 1.0f};
                    if (rec.dyn.viewport) {
                        const auto& v = *rec.dyn.viewport;
                        const auto r = resscale::scale_rect_f(
                            {v.rect.x, v.rect.y, v.rect.w, v.rect.h}, rec.scale, rec.down);
                        viewport = {r.x, r.y, r.w, r.h, v.min_depth, v.max_depth};
                    }
                    SDL_SetGPUViewport(pass, &viewport);
                }
                if ((decision.dyn & stream::kDynScissor) != 0) {
                    SDL_Rect rect{0, 0, static_cast<int>(rec.width),
                                  static_cast<int>(rec.height)};
                    if (rec.dyn.scissor) {
                        const auto& r = *rec.dyn.scissor;
                        const auto q = resscale::scale_scissor_f(
                            {r.x, r.y, r.w, r.h}, rec.scale, rec.down);
                        rect = {q.x, q.y, q.w, q.h};
                    }
                    SDL_SetGPUScissor(pass, &rect);
                }
                if ((decision.dyn & stream::kDynStencil) != 0) {
                    SDL_SetGPUStencilReference(pass, rec.dyn.stencil_ref);
                }
                if ((decision.dyn & stream::kDynBlend) != 0 && rec.dyn.blend) {
                    const auto& b = *rec.dyn.blend;
                    SDL_SetGPUBlendConstants(pass, SDL_FColor{b[0], b[1], b[2], b[3]});
                }
                vb.clear();
                for (uint32_t i = 0; i < rec.vb_count; ++i) {
                    const auto& binding = vb_pool_[rec.vb_first + i];
                    vb.push_back({binding.buffer ? binding.buffer : batch_buffer_,
                                  binding.offset});
                }
                draw_bindings.geometry(pass, vb,
                                       {rec.index_buffer ? static_cast<SDL_GPUBuffer*>(rec.index_buffer)
                                                         : batch_buffer_,
                                        rec.index_offset});
                const auto& tex = stream_.tex_pool();
                const auto& smp = stream_.smp_pool();
                if (decision.vs_samplers) {
                    vs.clear();
                    for (uint32_t i = 0; i < rec.vs_count; ++i) {
                        vs.push_back(
                            {const_cast<SDL_GPUTexture*>(
                                 static_cast<const SDL_GPUTexture*>(
                                     tex[rec.vs_first + i])),
                             const_cast<SDL_GPUSampler*>(
                                 static_cast<const SDL_GPUSampler*>(
                                     smp[rec.vs_first + i]))});
                    }
                    SDL_BindGPUVertexSamplers(pass, 0, vs.data(), vs.size());
                }
                if (decision.ps_samplers) {
                    ps.clear();
                    for (uint32_t i = 0; i < rec.ps_count; ++i) {
                        ps.push_back(
                            {const_cast<SDL_GPUTexture*>(
                                 static_cast<const SDL_GPUTexture*>(
                                     tex[rec.ps_first + i])),
                             const_cast<SDL_GPUSampler*>(
                                 static_cast<const SDL_GPUSampler*>(
                                     smp[rec.ps_first + i]))});
                    }
                    SDL_BindGPUFragmentSamplers(pass, 0, ps.data(), ps.size());
                }
                const auto ds_lap = [&](drawstages::EncStage st) {
                    if (!ds_smp) return;
                    const uint64_t t = cpprof::now_ns();
                    ds_e[st] += t - ds_c;
                    ds_c = t;
                };
                ds_lap(drawstages::Bind);
                if (dd_uni_) {  // macdirect: ring image bound by offset, else the push below
                    dd_uniform(command, 1, rec.fragment_uniform, uni_push_.fragment);
                } else if (!uniform_direct_ || uni_push_.need(uni_push_.fragment, rec.fragment_uniform)) {
                    push_uniform(command, 1, rec.fragment_uniform);
                }
                ds_lap(drawstages::Uniform);
                for (uint32_t i = 0; i < rec.sub_count; ++i) {
                    const auto& sub = subs_[rec.sub_first + i];
                    if (dd_uni_) {
                        dd_uniform(command, 0, sub.uniform, uni_push_.vertex);
                    } else if (!uniform_direct_ || uni_push_.need(uni_push_.vertex, sub.uniform)) {
                        push_uniform(command, 0, sub.uniform);
                    }
                    ds_lap(drawstages::Uniform);
                    if (counting) visibility::select(sub.query);
                    SDL_DrawGPUIndexedPrimitives(pass, sub.index_count, 1, 0,
                                                 0, sub.first_instance);
                    ds_lap(drawstages::Draw);
                }
                if (ds_smp) ds_agg_.enc(ds_e);
                break;
            }
            case stream::StepKind::end_pass:
                if (dd_pass_) dd_pass_end();
                SDL_EndGPURenderPass(pass);
                if (counting) { visibility::end_pass(); counting = false; }
                pass = nullptr;
                break;
            case stream::StepKind::clear_pass: {
                const auto info = color_info(
                    const_cast<SDL_GPUTexture*>(
                        static_cast<const SDL_GPUTexture*>(step.target)),
                    true, step.color);
                auto* p = SDL_BeginGPURenderPass(command, &info, 1, nullptr);
                SDL_EndGPURenderPass(p);
                ++stat_passes_;
                break;
            }
            case stream::StepKind::clear_depth_pass: {
                Texture depth;
                depth.handle = const_cast<SDL_GPUTexture*>(
                    static_cast<const SDL_GPUTexture*>(step.target));
                const auto info = depth_target_info(depth, step.depth_clear);
                auto* p = SDL_BeginGPURenderPass(command, nullptr, 0, &info);
                SDL_EndGPURenderPass(p);
                ++stat_passes_;
                break;
            }
            case stream::StepKind::copy: {
                gpuenc::TagScope enc_tag(passtrace::copy_why_name(step.copy_why));  // pm18 diag
                auto* cp = SDL_BeginGPUCopyPass(command);
                const SDL_GPUTextureLocation from{
                    const_cast<SDL_GPUTexture*>(
                        static_cast<const SDL_GPUTexture*>(step.target)),
                    0, 0, 0, 0, 0};
                const SDL_GPUTextureLocation to{
                    const_cast<SDL_GPUTexture*>(
                        static_cast<const SDL_GPUTexture*>(step.other)),
                    step.copy_dst_mip,
                    step.copy_why == stream::CopyWhy::volume_slice ? 0u : step.copy_dst_layer,
                    0, 0, step.copy_why == stream::CopyWhy::volume_slice ? step.copy_dst_layer : 0u};
                SDL_CopyGPUTextureToTexture(cp, &from, &to, step.copy_w,
                                            step.copy_h, 1, false);
                SDL_EndGPUCopyPass(cp);
                break;
            }
            }
        }
        if (trace_batch) SDL_PopGPUDebugGroup(command);
        const auto submit_start = phase_now();
        ds_t[3] = ds_now();
        submit(command);
        if (ds_on) {
            ds_t[4] = cpprof::now_ns();
            const uint64_t ph[drawstages::kFlush] = {ds_t[1] - ds_t[0], ds_t[2] - ds_t[1], ds_t[3] - ds_t[2],
                                                     ds_t[4] - ds_t[3]};
            ds_agg_.flush(ph, stats.draws, bytes);
        }
        if (stage_trace_) {
            const auto ms = [](auto a, auto b) {
                return std::chrono::duration<double, std::milli>(b - a).count();
            };
            flush_cost_.plan += ms(plan_start, upload_start);
            flush_cost_.upload += ms(upload_start, encode_start);
            flush_cost_.encode += ms(encode_start, submit_start);
            flush_cost_.submit += ms(submit_start, phase_now());
        }
        if (stage_reuse_ || stage_trace_ || resident_reuse_) {
            ++stage_batches_;stage_uploaded_+=bytes;stage_draws_+=stats.draws;
            stage_passes_+=stat_passes_-passes_before;
        }
        ++stage_batch_in_frame_;
        if ((gpu_sync_bits() & 1u) != 0) {
            SDL_WaitForGPUIdle(device_);  // NWIIU_GPU_SYNC=1 diagnostic
        }
        ++stat_submits_;
        stat_draws_ += stats.draws;
        timing_draws_ += stats.draws;
        stream_.clear();
        has_queries_ = false;
        subs_.clear();
        vb_pool_.clear();
        index_holds_.clear();
        gsg_holds_.clear();
        resident_uploads_.clear();
        uniforms_.clear();
        dd_batch_end();  // macdirect
        uniform_words_.clear();
        ubinds_.clear();  // nxublock
        if (uni_pool_) uni_pool_->recycle();  // nxL1A: the batch's pooled images are dead
        uni_dedupe_vs_.reset();
        uni_dedupe_fs_.reset();
        vertex_stage_cache_.clear();
        arena_.reset();
        gate_.flushed();
        timing_note(t0, true);
    }

    // Batching records only legacy draws: single RGBA8 target, default
    // samplers, no raster state. Anything else goes through the immediate
    // path (after a flush, so order is kept).
    static bool batchable(const Texture& target, const DrawExtras& extras,
                          const Raster* raster) {
        if (target.format != HostFormat::rgba8 || raster != nullptr || !extras.mrt.empty()) return false;
        for (auto* s : extras.ps_samplers) if (s != nullptr) return false;
        for (auto* s : extras.vs_samplers) if (s != nullptr) return false;
        return true;
    }

    static bool loadstore_on() {
        static const bool v = stream::parse_loadstore(std::getenv("NWIIU_RT_LOADSTORE"));
        return v;
    }
    static bool copy_dedup_on() {
        static const bool v = stream::parse_copy_dedup(std::getenv("NWIIU_COPY_DEDUP"));
        return v;
    }
    static bool copy_dedup_ds() {
        static const bool v = stream::parse_copy_dedup_ds(std::getenv("NWIIU_COPY_DEDUP"));
        return v;
    }
    static size_t pass_align_cap() {
        static const size_t v = stream::parse_pass_align(
            std::getenv("NWIIU_BATCH_PASS_ALIGN"), batch_flush_entries());
        return v;
    }
    // gbuf NWIIU_BATCH_PASS_ALIGN: a due batch is flushed before a draw that
    // would start a new render pass (never in the middle of one). Runs before
    // anything of the draw is staged (a flush resets the arena).
    void align_before_draw(const Texture& target, const DrawExtras& extras,
                           const Raster* raster, std::span<const Texture> vertex_sampled,
                           std::span<const Texture> sampled) {
        if (!gate_.due()) return;
        std::array<stream::Handle, stream::kMaxColor> colors{};
        uint32_t n = 0;
        colors[n++] = target.handle;
        for (const auto& t : extras.mrt) {
            if (n < stream::kMaxColor) colors[n++] = t.handle;
        }
        const bool has_depth = raster != nullptr && raster->depth.handle != nullptr;
        std::vector<stream::Handle> used;
        used.reserve(vertex_sampled.size() + sampled.size());
        for (const auto& t : vertex_sampled) used.push_back(t.handle);
        for (const auto& t : sampled) used.push_back(t.handle);
        if (!stream_.continues_last_pass({colors.data(), n},
                                         has_depth ? raster->depth.handle : nullptr,
                                         has_depth && raster->clear.pending(), used)) {
            flush("align");
        }
    }

    // gbuf NWIIU_PASS_TRACE: one PB line per blit-producing call in range.
    void ptrace_blit(const char* kind, const void* handle, size_t bytes) {
        if (!ptrace_range_.contains(stage_swap_)) return;
        std::fprintf(stderr, "PB swap=%u %s id=%u bytes=%zu\n", stage_swap_, kind,
                     ptrace_ids_.id(handle), bytes);
    }

    // nxrswview: the handle to bind for `base` sampled through `map` (cached; identity = base). Null = no view.
    SDL_GPUTexture* swizzled(SDL_GPUTexture* base, uint32_t map) {
#if defined(__SWITCH__) || defined(NWIIU_UBLOCK_FAKE)
        return swizzle_views_.get(base, map, [this](SDL_GPUTexture* b, const std::array<uint8_t, 4>& sel) {
            return nx_gpu_swizzle_view(device_, b, sel.data());
        });
#else
        return map == rsw::kIdentity ? base : nullptr;
#endif
    }

    // nxrswview verify: the map `view` of `base` was made for (identity when it is not one of its views).
    uint32_t swizzled_map(SDL_GPUTexture* base, SDL_GPUTexture* view) const {
        if (const auto* views = swizzle_views_.of(base))
            for (const auto& [map, v] : *views)
                if (v == view) return map;
        return rsw::kIdentity;
    }

    void flush_if_used(SDL_GPUTexture* handle, const char* why = "ref") {
        // nxrswview: a recorded draw may sample the texture through one of its views
        if (const auto* views = swizzle_views_.of(handle))
            for (const auto& view : *views) flush_if_used(view.second, why);
        drain_prepared();
        if (gpu_batch_mode() == 2) {
            if (stream_.references(handle)) {
                flush(why);
            }
            return;
        }
        if (recs_.empty() || handle == nullptr) {
            return;
        }
        for (const auto& rec : recs_) {
            if (rec.target.handle == handle) {
                flush();
                return;
            }
        }
        for (const auto texture : tex_pool_) {
            if (texture == handle) {
                flush();
                return;
            }
        }
    }

    void draw_immediate(const std::tuple<uint32_t, uint32_t, uint32_t>& key,
              const LatteTranslation& translated, Texture target,
              std::span<const VertexStream> streams,
              std::span<const uint32_t> indices,
              std::span<const uint32_t> vertex_uniforms,
              std::span<const uint32_t> fragment_uniforms,
              std::span<const Texture> vertex_sampled,
              std::span<const Texture> sampled,
              const DrawExtras& extras = {},
              const Raster* raster = nullptr) {
        auto* pipeline = graphics_pipeline(key, translated, streams,
                                           target_formats_list(target, extras).span(),
                                           raster ? raster->key : 0,
                                           raster ? raster->mrt_masks : 0,
                                           raster ? raster->mrt_blend
                                                  : std::array<uint32_t, 7>{});
        if (pipeline == nullptr) {  // NWIIU_SHADER_ASYNC: build pending, skip
            note_skipped_draw(raster);
            return;
        }
        std::vector<SDL_GPUBuffer*> buffers;
        std::vector<SDL_GPUTransferBuffer*> transfers;
        std::vector<SDL_GPUBufferBinding> vertex_bindings;
        buffers.reserve(streams.size() + 1);
        transfers.reserve(streams.size() + 1);
        vertex_bindings.reserve(streams.size());

        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        for (const auto& stream : streams) {
            auto [buffer, transfer] = upload_buffer(
                copy, SDL_GPU_BUFFERUSAGE_VERTEX, stream.bytes());
            buffers.push_back(buffer);
            transfers.push_back(transfer);
            vertex_bindings.push_back({buffer, 0});
        }
        const auto index_bytes = std::span<const uint8_t>{
            reinterpret_cast<const uint8_t*>(indices.data()),
            indices.size_bytes()};
        auto [index_buffer, index_transfer] = upload_buffer(
            copy, SDL_GPU_BUFFERUSAGE_INDEX, index_bytes);
        buffers.push_back(index_buffer);
        transfers.push_back(index_transfer);
        SDL_EndGPUCopyPass(copy);

        SDL_PushGPUVertexUniformData(
            command, 0, vertex_uniforms.data(),
            static_cast<uint32_t>(vertex_uniforms.size_bytes()));
        SDL_PushGPUFragmentUniformData(
            command, 0, fragment_uniforms.data(),
            static_cast<uint32_t>(fragment_uniforms.size_bytes()));
        std::array<SDL_GPUColorTargetInfo, 8> color{};
        const uint32_t color_count = fill_color_targets(color, target, extras);
        auto* pass = begin_draw_pass(command, color.data(), color_count, raster);
        SDL_BindGPUGraphicsPipeline(pass, pipeline);
        apply_raster_dynamic(pass, raster, target.scale, target.down);
        if (!vertex_bindings.empty()) {
            SDL_BindGPUVertexBuffers(pass, 0, vertex_bindings.data(),
                                     vertex_bindings.size());
        }
        const SDL_GPUBufferBinding index_binding{index_buffer, 0};
        SDL_BindGPUIndexBuffer(pass, &index_binding,
                               SDL_GPU_INDEXELEMENTSIZE_32BIT);
        std::vector<SDL_GPUTextureSamplerBinding> vertex_sampler_bindings;
        vertex_sampler_bindings.reserve(vertex_sampled.size());
        for (size_t i = 0; i < vertex_sampled.size(); ++i) {
            vertex_sampler_bindings.push_back(
                {vertex_sampled[i].handle, extras.vs_sampler(i, sampler_)});
        }
        if (!vertex_sampler_bindings.empty()) {
            SDL_BindGPUVertexSamplers(pass, 0, vertex_sampler_bindings.data(),
                                      vertex_sampler_bindings.size());
        }
        std::vector<SDL_GPUTextureSamplerBinding> sampler_bindings;
        sampler_bindings.reserve(sampled.size());
        for (size_t i = 0; i < sampled.size(); ++i) {
            auto* custom = i < extras.ps_samplers.size() ? extras.ps_samplers[i]
                                                         : nullptr;
            sampler_bindings.push_back(
                {sampled[i].handle, custom != nullptr ? custom : sampler_});
        }
        if (!sampler_bindings.empty()) {
            SDL_BindGPUFragmentSamplers(pass, 0, sampler_bindings.data(),
                                        sampler_bindings.size());
        }
        SDL_DrawGPUIndexedPrimitives(pass, indices.size(), 1, 0, 0, extras.first_instance);
        SDL_EndGPURenderPass(pass);
        submit(command);
        for (auto* transfer : transfers) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
        }
        for (auto* buffer : buffers) {
            SDL_ReleaseGPUBuffer(device_, buffer);
        }
    }

    void draw_rects_immediate(
        const std::tuple<uint32_t, uint32_t, uint32_t>& key,
        const LatteTranslation& translated, Texture target,
        std::span<const VertexStream> streams,
        std::span<const RectQuad> rects,
        std::span<const uint32_t> base_vertex_uniforms,
        std::span<const uint32_t> fragment_uniforms,
        std::span<const Texture> vertex_sampled,
        std::span<const Texture> sampled,
        const DrawExtras& extras = {},
        const Raster* raster = nullptr) {
        if (base_vertex_uniforms.size() < 8 * 4) {
            throw std::runtime_error("short GX2 rect vertex uniform table");
        }
        auto* pipeline = graphics_pipeline(key, translated, streams,
                                           target_formats_list(target, extras).span(),
                                           raster ? raster->key : 0,
                                           raster ? raster->mrt_masks : 0,
                                           raster ? raster->mrt_blend
                                                  : std::array<uint32_t, 7>{});
        if (pipeline == nullptr) {  // NWIIU_SHADER_ASYNC: build pending, skip
            note_skipped_draw(raster);
            return;
        }
        std::vector<SDL_GPUBuffer*> buffers;
        std::vector<SDL_GPUTransferBuffer*> transfers;
        std::vector<SDL_GPUBufferBinding> vertex_bindings;
        buffers.reserve(streams.size() + 1);
        transfers.reserve(streams.size() + 1);
        vertex_bindings.reserve(streams.size());

        constexpr std::array<uint32_t, 6> quad_indices{0, 1, 2, 1, 2, 3};
        const auto index_bytes = std::span<const uint8_t>{
            reinterpret_cast<const uint8_t*>(quad_indices.data()),
            sizeof(quad_indices)};
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        for (const auto& stream : streams) {
            auto [buffer, transfer] = upload_buffer(
                copy, SDL_GPU_BUFFERUSAGE_VERTEX, stream.bytes());
            buffers.push_back(buffer);
            transfers.push_back(transfer);
            vertex_bindings.push_back({buffer, 0});
        }
        auto [index_buffer, index_transfer] = upload_buffer(
            copy, SDL_GPU_BUFFERUSAGE_INDEX, index_bytes);
        buffers.push_back(index_buffer);
        transfers.push_back(index_transfer);
        SDL_EndGPUCopyPass(copy);

        SDL_PushGPUFragmentUniformData(
            command, 0, fragment_uniforms.data(),
            static_cast<uint32_t>(fragment_uniforms.size_bytes()));
        std::array<SDL_GPUColorTargetInfo, 8> color{};
        const uint32_t color_count = fill_color_targets(color, target, extras);
        auto* pass = begin_draw_pass(command, color.data(), color_count, raster);
        SDL_BindGPUGraphicsPipeline(pass, pipeline);
        apply_raster_dynamic(pass, raster, target.scale, target.down);
        if (!vertex_bindings.empty()) {
            SDL_BindGPUVertexBuffers(pass, 0, vertex_bindings.data(),
                                     vertex_bindings.size());
        }
        const SDL_GPUBufferBinding index_binding{index_buffer, 0};
        SDL_BindGPUIndexBuffer(pass, &index_binding,
                               SDL_GPU_INDEXELEMENTSIZE_32BIT);
        std::vector<SDL_GPUTextureSamplerBinding> vertex_sampler_bindings;
        vertex_sampler_bindings.reserve(vertex_sampled.size());
        for (size_t i = 0; i < vertex_sampled.size(); ++i) {
            vertex_sampler_bindings.push_back(
                {vertex_sampled[i].handle, extras.vs_sampler(i, sampler_)});
        }
        if (!vertex_sampler_bindings.empty()) {
            SDL_BindGPUVertexSamplers(pass, 0, vertex_sampler_bindings.data(),
                                      vertex_sampler_bindings.size());
        }
        std::vector<SDL_GPUTextureSamplerBinding> sampler_bindings;
        sampler_bindings.reserve(sampled.size());
        for (size_t i = 0; i < sampled.size(); ++i) {
            auto* custom = i < extras.ps_samplers.size() ? extras.ps_samplers[i]
                                                         : nullptr;
            sampler_bindings.push_back(
                {sampled[i].handle, custom != nullptr ? custom : sampler_});
        }
        if (!sampler_bindings.empty()) {
            SDL_BindGPUFragmentSamplers(pass, 0, sampler_bindings.data(),
                                        sampler_bindings.size());
        }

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
            SDL_DrawGPUIndexedPrimitives(pass, quad_indices.size(), 1, 0, 0,
                                         extras.first_instance);
        }
        SDL_EndGPURenderPass(pass);
        submit(command);
        for (auto* transfer : transfers) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
        }
        for (auto* buffer : buffers) {
            SDL_ReleaseGPUBuffer(device_, buffer);
        }
    }

    // Raw texel bytes in the texture's own format (pmfix TARGET_DUMP).
    // pmload: `full` keeps the GPU size (width*scale x height*scale) of a
    // NWIIU_RES_SCALE target; the default reduces to the guest size.
    std::vector<uint8_t> download_raw(Texture texture, bool full = false) {
        flush("download");
        ptrace_blit("download", texture.handle, 0);
        const uint32_t iw = texture.gw();
        const uint32_t ih = texture.gh();
        const size_t size = static_cast<size_t>(iw) * ih *
                            texel_bytes(texture.format);
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
                                         size);
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureRegion source{texture.handle, 0, 0, 0, 0, 0,
                                          iw, ih, 1};
        const SDL_GPUTextureTransferInfo destination{transfer, 0, iw, ih};
        SDL_DownloadFromGPUTexture(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);
        submit(command);
        if (!SDL_WaitForGPUIdle(device_)) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_WaitForGPUIdle");
        }
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_MapGPUTransferBuffer download_raw");
        }
        std::vector<uint8_t> bytes(size);
        std::memcpy(bytes.data(), mapped, size);
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        if (texture.down > 1 && !full) {
            return resscale::resample_nearest(bytes.data(), iw, ih, texture.width,
                                              texture.height, texel_bytes(texture.format));
        }
        if (texture.scale > 1 && !full) {
            return resscale::reduce_point(bytes.data(), texture.width,
                                          texture.height,
                                          texel_bytes(texture.format),
                                          texture.scale);
        }
        return bytes;
    }

    // pmspeed2 NWIIU_SCAN_ASYNC: readback in the texture's own format that
    // does not wait for the GPU. begin_ submits the copy with a fence;
    // ready_() polls it; finish_() waits if needed and hands the mapped bytes
    // to `consume` before releasing the buffers.
    struct AsyncRead {
        SDL_GPUTransferBuffer* transfer{};
        SDL_GPUFence* fence{};
        size_t size{};
        // pmload: reduce a scaled target to guest size on finish (scale > 1)
        uint32_t guest_w{}, guest_h{}, bpt{}, scale{1};
        uint32_t down{1}, gpu_w{}, gpu_h{};  // NWIIU_RT_SCALE: expand on finish
    };
    AsyncRead begin_download_raw_async(Texture texture, bool full = false) {
        flush("download");
        ptrace_blit("download_async", texture.handle, 0);
        AsyncRead read;
        const uint32_t iw = texture.gw();
        const uint32_t ih = texture.gh();
        if (texture.supersample() > 1 && !full) {
            read.guest_w = texture.width;
            read.guest_h = texture.height;
            read.bpt = texel_bytes(texture.format);
            read.scale = texture.scale;
        }
        if (texture.down > 1 && !full) {
            read.guest_w = texture.width;
            read.guest_h = texture.height;
            read.bpt = texel_bytes(texture.format);
            read.down = texture.down;
            read.gpu_w = iw;
            read.gpu_h = ih;
        }
        read.size = static_cast<size_t>(iw) * ih *
                    texel_bytes(texture.format);
        read.transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
                                        read.size);
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureRegion source{texture.handle, 0, 0, 0, 0, 0,
                                          iw, ih, 1};
        const SDL_GPUTextureTransferInfo destination{read.transfer, 0, iw, ih};
        SDL_DownloadFromGPUTexture(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);
        read.fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
        if (read.fence == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, read.transfer);
            fail("SDL_SubmitGPUCommandBufferAndAcquireFence");
        }
        return read;
    }
    bool async_read_ready(const AsyncRead& read) {
        return SDL_QueryGPUFence(device_, read.fence);
    }
    template <typename Consume>
    void finish_download_async(AsyncRead& read, Consume&& consume, uint64_t* fence_ns = nullptr) {
        const auto start = fence_ns ? framecost::now_ns() : 0;
        if (!SDL_WaitForGPUFences(device_, true, &read.fence, 1)) {
            fail("SDL_WaitForGPUFences");
        }
        if (fence_ns) *fence_ns += framecost::now_ns() - start;
        void* mapped = SDL_MapGPUTransferBuffer(device_, read.transfer, false);
        if (mapped == nullptr) {
            fail("SDL_MapGPUTransferBuffer async");
        }
        if (read.down > 1) {
            const auto expanded = resscale::resample_nearest(
                static_cast<const uint8_t*>(mapped), read.gpu_w, read.gpu_h,
                read.guest_w, read.guest_h, read.bpt);
            consume(expanded.data(), expanded.size());
        } else if (read.scale > 1) {
            const auto reduced = resscale::reduce_point(
                static_cast<const uint8_t*>(mapped), read.guest_w, read.guest_h,
                read.bpt, read.scale);
            consume(reduced.data(), reduced.size());
        } else {
            consume(static_cast<const uint8_t*>(mapped), read.size);
        }
        SDL_UnmapGPUTransferBuffer(device_, read.transfer);
        SDL_ReleaseGPUTransferBuffer(device_, read.transfer);
        SDL_ReleaseGPUFence(device_, read.fence);
        read = AsyncRead{};
    }

    // Raw texel bytes of a w x h region (pmfix3 TARGET_PROBE).
    std::vector<uint8_t> download_region_raw(Texture texture, uint32_t x, uint32_t y,
                                             uint32_t w, uint32_t h) {
        flush("download");
        ptrace_blit("download_region", texture.handle, 0);
        const uint32_t k = texture.supersample();
        const uint32_t dn = texture.down;
        const uint32_t up = texture.scale;
        const uint32_t gw = w, gh = h;
        if (dn > 1) {
            x = x * up / dn;
            y = y * up / dn;
            w = std::max(1u, w * up / dn);
            h = std::max(1u, h * up / dn);
        } else {
            x *= k;
            y *= k;
            w *= k;
            h *= k;
        }
        const size_t size = static_cast<size_t>(w) * h * texel_bytes(texture.format);
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, size);
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureRegion source{texture.handle, 0, 0, x, y, 0, w, h, 1};
        const SDL_GPUTextureTransferInfo destination{transfer, 0, w, h};
        SDL_DownloadFromGPUTexture(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);
        submit(command);
        if (!SDL_WaitForGPUIdle(device_)) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_WaitForGPUIdle");
        }
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_MapGPUTransferBuffer download_region_raw");
        }
        std::vector<uint8_t> bytes(size);
        std::memcpy(bytes.data(), mapped, size);
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        if (k > 1) {
            return resscale::reduce_point(bytes.data(), gw, gh,
                                          texel_bytes(texture.format), k);
        }
        if (dn > 1) {
            return resscale::resample_nearest(bytes.data(), w, h, gw, gh,
                                              texel_bytes(texture.format));
        }
        return bytes;
    }

    std::vector<uint8_t> download(Texture texture, bool full = false) {
        flush("download");
        ptrace_blit("download", texture.handle, 0);
        const uint32_t iw = texture.gw();
        const uint32_t ih = texture.gh();
        const size_t texels = static_cast<size_t>(iw) * ih;
        const size_t size = texels * texel_bytes(texture.format);
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
                                         size);
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTextureRegion source{texture.handle, 0, 0, 0, 0, 0,
                                          iw, ih, 1};
        const SDL_GPUTextureTransferInfo destination{transfer, 0, iw, ih};
        SDL_DownloadFromGPUTexture(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);
        submit(command);
        if (!SDL_WaitForGPUIdle(device_)) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_WaitForGPUIdle");
        }
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            fail("SDL_MapGPUTransferBuffer download");
        }
        std::vector<uint8_t> pixels;
        if (is_rgba8_family(texture.format)) {
            pixels.resize(size);
            std::memcpy(pixels.data(), mapped, size);
        } else {  // callers expect RGBA8 bytes
            pixels = texels_to_rgba8(texture.format,
                                     texel_bytes(texture.format),
                                     static_cast<const uint8_t*>(mapped), texels);
        }
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        if (texture.down > 1 && !full) {
            return resscale::resample_nearest(pixels.data(), iw, ih, texture.width,
                                              texture.height, 4);
        }
        if (texture.scale > 1 && !full) {
            return resscale::reduce_box_rgba8(pixels.data(), texture.width,
                                              texture.height, texture.scale);
        }
        return pixels;
    }

    // Stream-out (latte_shader.h translate_streamout_compute): runs the
    // kernel over `vertex_count` vertices and returns the first `out_dwords`
    // words of soOut. Synchronous (submit + fence wait): the caller writes the
    // words to guest memory before the next draw reads them. `key` names the
    // kernel (pipelines are cached by it). Throws on an SDL failure.
    SDL_GPUComputePipeline* so_pipeline(uint64_t key, const std::vector<uint32_t>& spirv) {
        return so_pipeline_on(device_, so_pipelines_, key, spirv);
    }
    SDL_GPUComputePipeline* so_pipeline_on(SDL_GPUDevice* dev,
                                           std::unordered_map<uint64_t, SDL_GPUComputePipeline*>& pipes,
                                           uint64_t key, const std::vector<uint32_t>& spirv) {
        auto it = pipes.find(key);
        if (it == pipes.end()) {
            const bool metal = backend_ == msl::Backend::metal;
            std::string text;
            if (metal) text = msl::spirv_to_msl(spirv, msl::Stage::compute, 0);
            SDL_GPUComputePipelineCreateInfo info{};
            info.code_size = metal ? text.size() : spirv.size() * sizeof(uint32_t);
            info.code = metal ? reinterpret_cast<const uint8_t*>(text.data())
                              : reinterpret_cast<const uint8_t*>(spirv.data());
            info.entrypoint = metal ? msl::kEntryPoint : "main";
            info.format = metal ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV;
            info.num_readonly_storage_buffers = 1;
            info.num_readwrite_storage_buffers = 1;
            info.num_uniform_buffers = 2;
            info.threadcount_x = kLatteStreamOutGroup;
            info.threadcount_y = 1;
            info.threadcount_z = 1;
            auto* pipeline = SDL_CreateGPUComputePipeline(dev, &info);
            if (pipeline == nullptr) {
                throw std::runtime_error(std::string("SDL_CreateGPUComputePipeline: ") +
                                         SDL_GetError());
            }
            it = pipes.emplace(key, pipeline).first;
        }
        return it->second;
    }

    // macyoshi-gs2 (gs_prep.h): a GS expand kernel's compute pipeline made behind the start card, on the device
    // its draws run on (own_queue = NWIIU_GS_EMU=1's own queue), so the first GS draw finds it in the cache.
    bool prewarm_so_pipeline(uint64_t key, const std::vector<uint32_t>& spirv, bool own_queue) {
        try {
            if (so_main_.device == nullptr) so_main_.device = device_;
            SoRes& r = own_queue ? so_own_res() : so_main_;
            return so_pipeline_on(r.device, r.pipelines, key, spirv) != nullptr;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "GS-PREP compute pipeline %016llx failed: %s\n", static_cast<unsigned long long>(key),
                         e.what());
            return false;
        }
    }

    // yoshidraw NWIIU_SO_BATCH (so_batch.h): the queued stream-out jobs in ONE
    // command buffer with ONE fence wait. Each job's inputs go to its own
    // pooled storage buffer (SDL storage bindings have no offset); all jobs
    // write one shared output buffer at the batch-absolute bases already in
    // their params (the kernel text is unchanged). Returns the first
    // `out_dwords` words of the output. Synchronous; throws on an SDL failure.
    // own_queue (NWIIU_SO_BATCH=2): on a second SDL_GPU device = its own
    // command queue, so the fence wait does not queue behind the frame's
    // render command buffers. Safe: stream-out reads only CPU-made inputs and
    // its results go back through the CPU.
    std::vector<uint32_t> run_stream_out_batch(std::span<const sobatch::Job> jobs,
                                               uint32_t out_dwords, bool own_queue = false) {
        if (so_main_.device == nullptr) so_main_.device = device_;
        SoRes& r = own_queue ? so_own_res() : so_main_;
        SDL_GPUDevice* const dev = r.device;
        std::vector<uint32_t> out(out_dwords);
        if (jobs.empty()) return out;
        std::vector<SDL_GPUComputePipeline*> pipes(jobs.size());
        for (size_t i = 0; i < jobs.size(); ++i) pipes[i] = so_pipeline_on(dev, r.pipelines, jobs[i].key, *jobs[i].spirv);
        std::vector<uint32_t> in_off(jobs.size()), in_len(jobs.size());
        uint64_t up_total = 0;
        for (size_t i = 0; i < jobs.size(); ++i) {
            in_off[i] = static_cast<uint32_t>(up_total);
            in_len[i] = std::max<uint32_t>(16u, static_cast<uint32_t>(jobs[i].input.size()));
            up_total += (uint64_t{in_len[i]} + 255u) & ~uint64_t{255u};
        }
        const uint32_t out_bytes = std::max<uint32_t>(16u, out_dwords * 4u);
        const auto grow_buf = [&](SDL_GPUBuffer*& buffer, uint32_t& cap, uint32_t need,
                                  SDL_GPUBufferUsageFlags usage) {
            if (buffer != nullptr && cap >= need) return;
            if (buffer != nullptr) SDL_ReleaseGPUBuffer(dev, buffer);
            cap = std::max<uint32_t>(need, 64u * 1024u);
            SDL_GPUBufferCreateInfo bi{};
            bi.usage = usage;
            bi.size = cap;
            buffer = SDL_CreateGPUBuffer(dev, &bi);
            if (buffer == nullptr) fail("SDL_CreateGPUBuffer stream-out batch");
        };
        const auto grow_xfer = [&](SDL_GPUTransferBuffer*& buffer, uint32_t& cap, uint64_t need,
                                   SDL_GPUTransferBufferUsage usage) {
            if (buffer != nullptr && cap >= need) return;
            if (buffer != nullptr) SDL_ReleaseGPUTransferBuffer(dev, buffer);
            cap = static_cast<uint32_t>(std::max<uint64_t>(need + need / 2, 256u * 1024u));
            SDL_GPUTransferBufferCreateInfo ti{};
            ti.usage = usage;
            ti.size = cap;
            buffer = SDL_CreateGPUTransferBuffer(dev, &ti);
            if (buffer == nullptr) fail("SDL_CreateGPUTransferBuffer stream-out batch");
        };
        if (r.in_pool.size() < jobs.size()) r.in_pool.resize(jobs.size());
        for (size_t i = 0; i < jobs.size(); ++i)
            grow_buf(r.in_pool[i].first, r.in_pool[i].second, in_len[i],
                     SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ);
        grow_buf(r.out, r.out_cap, out_bytes,
                 SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE);
        grow_xfer(r.up, r.up_cap, up_total, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD);
        grow_xfer(r.down, r.down_cap, out_bytes, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD);
        // The previous batch waited for its fence: both transfer buffers are idle.
        if (auto* mapped = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(dev, r.up, false))) {
            for (size_t i = 0; i < jobs.size(); ++i) {
                std::memset(mapped + in_off[i], 0, in_len[i]);
                if (!jobs[i].input.empty())
                    std::memcpy(mapped + in_off[i], jobs[i].input.data(), jobs[i].input.size());
            }
            SDL_UnmapGPUTransferBuffer(dev, r.up);
        } else {
            fail("SDL_MapGPUTransferBuffer stream-out batch");
        }
        auto* command = own_queue ? SDL_AcquireGPUCommandBuffer(dev) : command_buffer();
        if (command == nullptr) fail("SDL_AcquireGPUCommandBuffer stream-out batch");
        auto* copy = SDL_BeginGPUCopyPass(command);
        for (size_t i = 0; i < jobs.size(); ++i) {
            const SDL_GPUTransferBufferLocation from{r.up, in_off[i]};
            const SDL_GPUBufferRegion to{r.in_pool[i].first, 0, in_len[i]};
            SDL_UploadToGPUBuffer(copy, &from, &to, false);
        }
        SDL_EndGPUCopyPass(copy);
        const SDL_GPUStorageBufferReadWriteBinding rw{r.out, false, 0, 0, 0};
        auto* pass = SDL_BeginGPUComputePass(command, nullptr, 0, &rw, 1);
        for (size_t i = 0; i < jobs.size(); ++i) {
            const auto& job = jobs[i];
            SDL_BindGPUComputePipeline(pass, pipes[i]);
            SDL_BindGPUComputeStorageBuffers(pass, 0, &r.in_pool[i].first, 1);
            SDL_PushGPUComputeUniformData(command, 0, job.uniforms.data(),
                                          static_cast<uint32_t>(job.uniforms.size() * 4u));
            SDL_PushGPUComputeUniformData(command, 1, job.params.data(),
                                          static_cast<uint32_t>(sizeof job.params));
            SDL_DispatchGPUCompute(pass, (job.vertices + kLatteStreamOutGroup - 1) / kLatteStreamOutGroup,
                                   1, 1);
        }
        SDL_EndGPUComputePass(pass);
        copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUBufferRegion src{r.out, 0, out_bytes};
        const SDL_GPUTransferBufferLocation dst{r.down, 0};
        SDL_DownloadFromGPUBuffer(copy, &src, &dst);
        SDL_EndGPUCopyPass(copy);
        auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
        if (fence == nullptr) fail("SDL_SubmitGPUCommandBufferAndAcquireFence stream-out batch");
        const bool waited = SDL_WaitForGPUFences(dev, true, &fence, 1);
        SDL_ReleaseGPUFence(dev, fence);
        if (!waited) fail("SDL_WaitForGPUFences stream-out batch");
        const void* mapped = SDL_MapGPUTransferBuffer(dev, r.down, false);
        if (mapped == nullptr) fail("SDL_MapGPUTransferBuffer stream-out batch download");
        if (out_dwords != 0) std::memcpy(out.data(), mapped, size_t{out_dwords} * 4u);
        SDL_UnmapGPUTransferBuffer(dev, r.down);
        return out;
    }

    std::vector<uint32_t> run_stream_out(uint64_t key, const std::vector<uint32_t>& spirv,
                                         std::span<const uint32_t> vs_uniforms,
                                         std::span<const uint32_t, 12> params,
                                         std::span<const uint8_t> input,
                                         uint32_t vertex_count, uint32_t out_dwords) {
        SDL_GPUComputePipeline* const so_pipe = so_pipeline(key, spirv);
        const auto grow = [&](SDL_GPUBuffer*& buffer, uint32_t& cap, uint32_t need,
                              SDL_GPUBufferUsageFlags usage) {
            if (buffer != nullptr && cap >= need) return;
            if (buffer != nullptr) SDL_ReleaseGPUBuffer(device_, buffer);
            cap = std::max<uint32_t>(need, 64u * 1024u);
            SDL_GPUBufferCreateInfo bi{};
            bi.usage = usage;
            bi.size = cap;
            buffer = SDL_CreateGPUBuffer(device_, &bi);
            if (buffer == nullptr) fail("SDL_CreateGPUBuffer stream-out");
        };
        const uint32_t in_bytes = std::max<uint32_t>(16u, static_cast<uint32_t>(input.size()));
        const uint32_t out_bytes = std::max<uint32_t>(16u, out_dwords * 4u);
        grow(so_in_, so_in_cap_, in_bytes, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ);
        grow(so_out_, so_out_cap_, out_bytes,
             SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE);
        auto* up = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, in_bytes);
        auto* down = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, out_bytes);
        struct Release {
            SDL_GPUDevice* d; SDL_GPUTransferBuffer* a; SDL_GPUTransferBuffer* b;
            ~Release() { SDL_ReleaseGPUTransferBuffer(d, a); SDL_ReleaseGPUTransferBuffer(d, b); }
        } release{device_, up, down};
        if (void* mapped = SDL_MapGPUTransferBuffer(device_, up, false)) {
            std::memset(mapped, 0, in_bytes);
            if (!input.empty()) std::memcpy(mapped, input.data(), input.size());
            SDL_UnmapGPUTransferBuffer(device_, up);
        } else {
            fail("SDL_MapGPUTransferBuffer stream-out");
        }
        auto* command = command_buffer();
        auto* copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTransferBufferLocation from{up, 0};
        const SDL_GPUBufferRegion to{so_in_, 0, in_bytes};
        SDL_UploadToGPUBuffer(copy, &from, &to, true);
        SDL_EndGPUCopyPass(copy);
        SDL_PushGPUComputeUniformData(command, 0, vs_uniforms.data(),
                                      static_cast<uint32_t>(vs_uniforms.size_bytes()));
        SDL_PushGPUComputeUniformData(command, 1, params.data(),
                                      static_cast<uint32_t>(params.size_bytes()));
        const SDL_GPUStorageBufferReadWriteBinding rw{so_out_, true, 0, 0, 0};
        auto* pass = SDL_BeginGPUComputePass(command, nullptr, 0, &rw, 1);
        SDL_BindGPUComputePipeline(pass, so_pipe);
        SDL_BindGPUComputeStorageBuffers(pass, 0, &so_in_, 1);
        SDL_DispatchGPUCompute(pass, (vertex_count + kLatteStreamOutGroup - 1) / kLatteStreamOutGroup,
                               1, 1);
        SDL_EndGPUComputePass(pass);
        copy = SDL_BeginGPUCopyPass(command);
        const SDL_GPUBufferRegion src{so_out_, 0, out_bytes};
        const SDL_GPUTransferBufferLocation dst{down, 0};
        SDL_DownloadFromGPUBuffer(copy, &src, &dst);
        SDL_EndGPUCopyPass(copy);
        auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
        if (fence == nullptr) fail("SDL_SubmitGPUCommandBufferAndAcquireFence stream-out");
        const bool waited = SDL_WaitForGPUFences(device_, true, &fence, 1);
        SDL_ReleaseGPUFence(device_, fence);
        if (!waited) fail("SDL_WaitForGPUFences stream-out");
        std::vector<uint32_t> out(out_dwords);
        const void* mapped = SDL_MapGPUTransferBuffer(device_, down, false);
        if (mapped == nullptr) fail("SDL_MapGPUTransferBuffer stream-out download");
        if (out_dwords != 0) std::memcpy(out.data(), mapped, size_t{out_dwords} * 4u);
        SDL_UnmapGPUTransferBuffer(device_, down);
        return out;
    }


    // ---- yoshidraw2 NWIIU_SO_GPU (so_batch.h): GPU-resident stream-out ----
    // Queued jobs and gathers are encoded at the start of the next render
    // batch command buffer (flush_stream) or in the collect command buffer,
    // whichever comes first: both are ahead, on the one queue, of the draws
    // that bind the gathered streams. Nothing waits until so_gpu_collect
    // (the renderer's batch flush points), which downloads every segment's
    // records in one command buffer with one fence wait. Buffers come from a
    // pool and are reused only after a collect wait saw no holder left, so no
    // SDL cycling is needed (the deko3d shim has none for buffers).
    bool so_gpu_supported() const { return gpu_batch_mode() == 2; }
    void so_gpu_add(uint64_t key, const std::vector<uint32_t>* spirv, std::vector<uint32_t>&& uniforms,
                    const std::array<uint32_t, 12>& params, uint32_t rebased_mask,
                    std::vector<uint8_t>&& input, uint32_t vertices, uint32_t out_base,
                    uint32_t out_dwords, std::vector<sobatch::Gather>&& chain = {}) {
        sog_jobs_.push_back({key, spirv, std::move(uniforms), params, rebased_mask, std::move(input),
                             vertices, out_base, out_dwords, std::move(chain)});
    }
    // Reserves the decoded stream in a destination buffer, points `stream`
    // at it and queues the gather (g.src_dword batch-absolute).
    void so_gpu_gather(sobatch::Gather g, VertexStream& stream) {
        const uint32_t bytes = std::max<uint32_t>(4u, g.count * g.comps * 4u);
        const uint32_t need = (bytes + 255u) & ~255u;
        if (!sog_dst_ || sog_dst_used_ + need > sog_dst_cap_) {
            sog_dst_ = so_take(std::max<uint32_t>(need, 1u << 20),
                               SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
                               sog_dst_cap_);
            sog_dst_used_ = 0;
        }
        g.dst_dword = sog_dst_used_ / 4u;
        stream.gpu_buffer = sog_dst_.get();
        stream.gpu_offset = sog_dst_used_;
        stream.gpu_hold = sog_dst_;
        sog_dst_used_ += need;
        sog_gathers_.push_back({g, sog_dst_});
    }
    // The batch's records (out_dwords, batch-absolute), after one fence wait.
    std::vector<uint32_t> so_gpu_collect(uint32_t out_dwords) {
        std::vector<uint32_t> out(out_dwords);
        auto* command = command_buffer();
        encode_so_gpu(command);
        const uint32_t down_bytes = std::max<uint32_t>(16u, out_dwords * 4u);
        if (sog_down_ == nullptr || sog_down_cap_ < down_bytes) {
            if (sog_down_ != nullptr) SDL_ReleaseGPUTransferBuffer(device_, sog_down_);
            sog_down_cap_ = std::max<uint32_t>(down_bytes + down_bytes / 2, 256u * 1024u);
            SDL_GPUTransferBufferCreateInfo ti{};
            ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
            ti.size = sog_down_cap_;
            sog_down_ = SDL_CreateGPUTransferBuffer(device_, &ti);
            if (sog_down_ == nullptr) fail("SDL_CreateGPUTransferBuffer stream-out collect");
        }
        auto* copy = SDL_BeginGPUCopyPass(command);
        for (const auto& seg : sog_segs_) {
            const uint32_t end = std::min(seg.base + seg.dwords, out_dwords);
            if (end <= seg.base) continue;
            const SDL_GPUBufferRegion src{seg.out.get(), 0, (end - seg.base) * 4u};
            const SDL_GPUTransferBufferLocation dst{sog_down_, seg.base * 4u};
            SDL_DownloadFromGPUBuffer(copy, &src, &dst);
        }
        SDL_EndGPUCopyPass(copy);
        auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
        if (fence == nullptr) fail("SDL_SubmitGPUCommandBufferAndAcquireFence stream-out collect");
        const bool waited = SDL_WaitForGPUFences(device_, true, &fence, 1);
        SDL_ReleaseGPUFence(device_, fence);
        if (!waited) fail("SDL_WaitForGPUFences stream-out collect");
        if (out_dwords != 0 && !sog_segs_.empty()) {
            const void* mapped = SDL_MapGPUTransferBuffer(device_, sog_down_, false);
            if (mapped == nullptr) fail("SDL_MapGPUTransferBuffer stream-out collect");
            std::memcpy(out.data(), mapped, size_t{out_dwords} * 4u);
            SDL_UnmapGPUTransferBuffer(device_, sog_down_);
        }
        sog_segs_.clear();
        // Everything submitted before this wait is done: a buffer nobody
        // holds any more may be reused.
        for (auto& e : sog_pool_) e.idle = e.buf.use_count() == 1;
        return out;
    }
    // Error path: forget the queued work (the renderer dropped its batch).
    void so_gpu_drop() { sog_jobs_.clear(); sog_gathers_.clear(); sog_segs_.clear(); }
    struct SoGpuStats { uint64_t segments{}, gathers{}, pool{}, pool_bytes{}, chained{}, chain_gathers{}; };
    SoGpuStats so_gpu_stats() {
        SoGpuStats s = sog_stats_;
        s.pool = sog_pool_.size();
        for (const auto& e : sog_pool_) s.pool_bytes += e.cap;
        sog_stats_ = {};
        return s;
    }

    // ---- macyoshi-gsbatch NWIIU_GS_GPU_BATCH=1 (gx2_gs_emu.h): GS draws without a CPU round trip ----
    // gs_gpu_prepare holds the job for the next draw; stream_draw, when it records that draw, moves the job into
    // the batch and binds the job's records buffer (triangle list index_offset bytes in) as its index buffer.
    // encode_gs_gpu (top of flush_stream: the command buffer that holds the draw) uploads each job's input, runs
    // the kernel into the records buffer and splits the records into float4 planes with the gather kernel; the
    // draw's streams are those planes. A flush between prepare and the draw does not see the job. One slot
    // (in / out / planes) per job of a batch; a slot is reused by a later batch with cycle = true on every write,
    // so SDL hands out a fresh backing while an earlier batch is still in flight (nothing waits).
    struct GsGpuOut {
        std::shared_ptr<SDL_GPUBuffer> out;     // records, then the triangle list
        std::shared_ptr<SDL_GPUBuffer> planes;  // plane i at i * slots * 16 bytes
    };
    static constexpr size_t kGsGpuMaxJobs = 64;  // per batch; past it the caller takes the synchronous path
    bool gs_gpu_supported() const { return gpu_batch_mode() == 2; }
    bool gs_gpu_room() const { return gsg_jobs_.size() < kGsGpuMaxJobs && !gsg_pending_.tag; }
    // Builds (or finds) the kernel's and the gather's compute pipelines now, in the caller's try/catch: a
    // failure there skips the draw; encode_gs_gpu (inside flush_stream) then only finds them in the caches.
    void gs_gpu_pipelines(uint64_t key, const std::vector<uint32_t>& spirv) {
        if (so_main_.device == nullptr) so_main_.device = device_;
        so_pipeline_on(device_, so_main_.pipelines, key, spirv);
        so_gather_pipeline();
    }
    // `tag` = the index vector the draw will pass (its values are never read: the draw binds the GPU list).
    GsGpuOut gs_gpu_prepare(sobatch::Job&& job, uint32_t out_dwords, std::vector<sobatch::Gather>&& copies,
                            uint32_t plane_bytes, uint32_t index_offset, const std::vector<uint32_t>* tag) {
        if (so_main_.device == nullptr) so_main_.device = device_;
        size_t slot = 0;  // the lowest slot no job of the batch holds
        while (std::any_of(gsg_jobs_.begin(), gsg_jobs_.end(), [slot](const GsGpuJob& j) { return j.slot == slot; }))
            ++slot;
        if (gsg_slots_.size() <= slot) gsg_slots_.resize(slot + 1);
        GsGpuSlot& s = gsg_slots_[slot];
        const uint32_t in_len = std::max<uint32_t>(16u, static_cast<uint32_t>(job.input.size()));
        const uint32_t out_bytes = std::max<uint32_t>(16u, out_dwords * 4u);
        const auto grow = [this](std::shared_ptr<SDL_GPUBuffer>& b, uint32_t& cap, uint32_t need,
                                 SDL_GPUBufferUsageFlags usage) {
            if (b && cap >= need) return;
            SDL_GPUBufferCreateInfo bi{};
            bi.usage = usage;
            bi.size = std::max<uint32_t>(need + need / 2, 4096u);
            auto* raw = SDL_CreateGPUBuffer(device_, &bi);
            if (raw == nullptr) fail("SDL_CreateGPUBuffer GS batch");
            // the old one: SDL releases it once no submitted command buffer uses it
            b = std::shared_ptr<SDL_GPUBuffer>(raw, [dev = device_](SDL_GPUBuffer* p) { SDL_ReleaseGPUBuffer(dev, p); });
            cap = bi.size;
        };
        grow(s.in, s.in_cap, in_len, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ);
        grow(s.out, s.out_cap, out_bytes,
             SDL_GPU_BUFFERUSAGE_INDEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                 SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE);
        grow(s.planes, s.planes_cap, std::max<uint32_t>(16u, plane_bytes),
             SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE);
        gsg_pending_ = {GsGpuJob{std::move(job), std::move(copies), in_len, slot, s.in, s.out, s.planes},
                        index_offset, tag};
        return {s.out, s.planes};
    }
    // After the draw call: true = the draw was recorded with the job; else the job is forgotten (async
    // pipeline pending, fallback: nothing reads its output).
    bool gs_gpu_finish() {
        const bool unused = gsg_pending_.tag != nullptr;
        gsg_pending_ = {};
        if (unused) ++gsg_stats_.dropped;
        return !unused;
    }
    struct GsGpuStats { uint64_t queued{}, encoded{}, dropped{}, flushes{}, max_jobs{}; };
    GsGpuStats gs_gpu_stats() { GsGpuStats s = gsg_stats_; gsg_stats_ = {}; return s; }
    // Tests: the pending job joins the batch as if its draw was recorded.
    void gs_gpu_commit_for_test() {
        if (gsg_pending_.tag == nullptr) return;
        gsg_jobs_.push_back(std::move(gsg_pending_.job));
        gsg_pending_ = {};
    }
    // Tests: encode the batch's jobs in a command buffer of their own, then read back each {out, planes}
    // (out_dwords, plane_dwords) after one fence wait.
    struct GsGpuRead { GsGpuOut q; uint32_t out_dwords{}, plane_dwords{}; };
    std::vector<std::pair<std::vector<uint32_t>, std::vector<uint32_t>>> gs_gpu_run_for_test(
        std::span<const GsGpuRead> reads) {
        auto* command = SDL_AcquireGPUCommandBuffer(device_);
        if (command == nullptr) fail("SDL_AcquireGPUCommandBuffer GS batch test");
        encode_gs_gpu(command);
        uint64_t total = 16;
        for (const auto& r : reads) total += (uint64_t{r.out_dwords} + r.plane_dwords) * 4u;
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        ti.size = static_cast<uint32_t>(total);
        auto* down = SDL_CreateGPUTransferBuffer(device_, &ti);
        if (down == nullptr) fail("SDL_CreateGPUTransferBuffer GS batch test");
        auto* copy = SDL_BeginGPUCopyPass(command);
        uint32_t at = 0;
        for (const auto& r : reads) {
            const SDL_GPUBufferRegion a{r.q.out.get(), 0, r.out_dwords * 4u};
            const SDL_GPUTransferBufferLocation da{down, at};
            SDL_DownloadFromGPUBuffer(copy, &a, &da);
            at += r.out_dwords * 4u;
            const SDL_GPUBufferRegion b{r.q.planes.get(), 0, r.plane_dwords * 4u};
            const SDL_GPUTransferBufferLocation db{down, at};
            SDL_DownloadFromGPUBuffer(copy, &b, &db);
            at += r.plane_dwords * 4u;
        }
        SDL_EndGPUCopyPass(copy);
        auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
        if (fence == nullptr) fail("SDL_SubmitGPUCommandBufferAndAcquireFence GS batch test");
        SDL_WaitForGPUFences(device_, true, &fence, 1);
        SDL_ReleaseGPUFence(device_, fence);
        std::vector<std::pair<std::vector<uint32_t>, std::vector<uint32_t>>> out;
        const auto* mapped = static_cast<const uint8_t*>(SDL_MapGPUTransferBuffer(device_, down, false));
        if (mapped == nullptr) fail("SDL_MapGPUTransferBuffer GS batch test");
        at = 0;
        for (const auto& r : reads) {
            std::vector<uint32_t> o(r.out_dwords), pl(r.plane_dwords);
            std::memcpy(o.data(), mapped + at, o.size() * 4u);
            at += r.out_dwords * 4u;
            std::memcpy(pl.data(), mapped + at, pl.size() * 4u);
            at += r.plane_dwords * 4u;
            out.emplace_back(std::move(o), std::move(pl));
        }
        SDL_UnmapGPUTransferBuffer(device_, down);
        SDL_ReleaseGPUTransferBuffer(device_, down);
        return out;
    }

    // pm-mfx step 3 (tools/sdl-patched only; nullptr on stock SDL / Vulkan):
    // borrowed MTLDevice / MTLCommandQueue and the current MTLTexture of a target.
    void* metal_device() const { return metal_device_; }
    void* metal_queue() const { return metal_queue_; }
    void* metal_texture(const Texture& texture) const {
        return metal_texture_fn_ != nullptr && texture.handle != nullptr
                   ? metal_texture_fn_(texture.handle)
                   : nullptr;
    }

private:
    struct Rec {
        SDL_GPUGraphicsPipeline* pipeline{};
        Texture target{};
        uint32_t vb_first{}, vb_count{};
        uint32_t vs_first{}, vs_count{};
        uint32_t ps_first{}, ps_count{};
        uint32_t index_offset{};
        uint32_t fragment_uniform{};  // index into uniforms_ (slot)
        uint32_t sub_first{}, sub_count{};
        bool has_vertex_uniform{};
    };
    visibility::Token query_;
    bool has_queries_{};
    struct Sub {
        uint32_t uniform{};  // slot
        uint32_t index_count{};
        uint32_t first_instance{};
        visibility::Token query{};
    };
    struct UniformSlot {
        uint32_t first{};  // into uniform_words_
        uint32_t bytes{};  // full image bytes
        uint32_t hole_at{};     // nxrender R2b: words stored before the hole
        uint32_t hole_words{};  // 0 = stored whole
        uint32_t owner{unipool::kNone};  // nxL1A: pooled image (stored whole, hole included)
        uint32_t bind_first{}, bind_count{};  // nxublock: into ubinds_
        uint32_t reg_words{regspan::kWhole};  // nxregspan: the image's registers past this are zero
        const unirange::Hole* holes{nullptr};  // unisize: unread byte ranges of the image (renderer-owned storage)
        uint32_t nholes{0};
    };

    using Clock = std::chrono::steady_clock;
    static Clock::time_point timing_now() {
        return gpu_timing_enabled() ? Clock::now() : Clock::time_point{};
    }
    void timing_note(Clock::time_point t0, bool flushing) {
        if (!gpu_timing_enabled()) {
            return;
        }
        const double ms =
            std::chrono::duration<double, std::milli>(Clock::now() - t0)
                .count();
        if (flushing) {
            timing_flush_ms_ += ms;
        } else {
            timing_record_ms_ += ms;
            ++timing_calls_;
            if (timing_calls_ % 500 == 0) {
                std::fprintf(stderr,
                             "GPU-TIMING batch=%d calls=%llu record_ms/call=%.4f "
                             "flush_ms/call=%.4f (last 500: record=%.1f "
                             "flush=%.1f ms)\n",
                             gpu_batch_enabled() ? 1 : 0,
                             static_cast<unsigned long long>(timing_calls_),
                             timing_record_ms_ / timing_calls_,
                             timing_flush_ms_ / timing_calls_,
                             timing_record_ms_ - timing_last_record_,
                             timing_flush_ms_ - timing_last_flush_);
                if (gpu_batch_mode() == 2) {
                    std::fprintf(stderr,
                                 "GPU-STREAM draws=%llu passes=%llu submits=%llu\n",
                                 static_cast<unsigned long long>(stat_draws_),
                                 static_cast<unsigned long long>(stat_passes_),
                                 static_cast<unsigned long long>(stat_submits_));
                }
                timing_last_record_ = timing_record_ms_;
                timing_last_flush_ = timing_flush_ms_;
            }
        }
    }

    Rec begin_rec(SDL_GPUGraphicsPipeline* pipeline, Texture target,
                  std::span<const VertexStream> streams,
                  std::span<const Texture> vertex_sampled,
                  std::span<const Texture> sampled) {
        Rec rec;
        rec.pipeline = pipeline;
        rec.target = target;
        rec.vb_first = static_cast<uint32_t>(vb_pool_.size());
        rec.vb_count = static_cast<uint32_t>(streams.size());
        for (const auto& stream : streams) {
            vb_pool_.push_back(stage_vertex(stream));
        }
        rec.vs_first = static_cast<uint32_t>(tex_pool_.size());
        rec.vs_count = static_cast<uint32_t>(vertex_sampled.size());
        for (const auto& t : vertex_sampled) {
            tex_pool_.push_back(t.handle);
        }
        rec.ps_first = static_cast<uint32_t>(tex_pool_.size());
        rec.ps_count = static_cast<uint32_t>(sampled.size());
        for (const auto& t : sampled) {
            tex_pool_.push_back(t.handle);
        }
        return rec;
    }

    static bool same_samplers(const std::vector<SDL_GPUTexture*>& textures,
                              const Rec& a, const Rec& b, bool vertex) {
        const uint32_t af = vertex ? a.vs_first : a.ps_first;
        const uint32_t ac = vertex ? a.vs_count : a.ps_count;
        const uint32_t bf = vertex ? b.vs_first : b.ps_first;
        const uint32_t bc = vertex ? b.vs_count : b.ps_count;
        return ac == bc &&
               std::equal(textures.begin() + af, textures.begin() + af + ac,
                          textures.begin() + bf);
    }

    using SlabPool = rslab::SlabPool;
    using ResidentVertexBuffer = rslab::ResidentVertexBuffer;
    struct VertexBinding {
        SDL_GPUBuffer* buffer{}; // null selects the transient batch buffer
        uint32_t offset{};
        ResidentGeometryCache<ResidentVertexBuffer>::EntryPtr owner;
        std::shared_ptr<SDL_GPUBuffer> hold;  // yoshidraw2 NWIIU_SO_GPU gathered stream
    };
    struct RecordedBatch {
        size_t bytes{};
        std::vector<uint8_t> stage;
        std::vector<Rec> draws;
        std::vector<Sub> subs;
        std::vector<VertexBinding> vertices;
        std::vector<SDL_GPUTexture*> textures;
        std::vector<UniformSlot> uniforms;
        std::vector<uint32_t> words;
    };
    using BatchSubmission = PreparedSubmission<RecordedBatch, 1, 2>;
    std::unique_ptr<BatchSubmission> prepared_;

    // A complete legacy batch, including the staging area, belongs to one
    // thread until submit. Textures are released only after drain_prepared().
    void encode_records(size_t bytes, const std::vector<uint8_t>& stage,
                        const std::vector<Rec>& records, const std::vector<Sub>& subs,
                        const std::vector<VertexBinding>& vertices,
                        const std::vector<SDL_GPUTexture*>& textures,
                        const std::vector<UniformSlot>& slots,
                        const std::vector<uint32_t>& words) {
        const auto uniform_data = [&](uint32_t i) { return words.data() + slots[i].first; };
        const auto uniform_size = [&](uint32_t i) { return slots[i].bytes; };
        ensure_batch_buffers(bytes);
        auto* mapped = static_cast<uint8_t*>(
            SDL_MapGPUTransferBuffer(device_, batch_transfer_, true));
        if (mapped == nullptr) {
            fail("SDL_MapGPUTransferBuffer batch");
        }
        std::memcpy(mapped, stage.data(), bytes);
        SDL_UnmapGPUTransferBuffer(device_, batch_transfer_);
        auto* command = SDL_AcquireGPUCommandBuffer(device_);
        if (!command) fail("SDL_AcquireGPUCommandBuffer batch");
        gpuenc::TagScope enc_tag("arena");  // pm18 diag: blit ms by kind in GPU-ENC-WIN
        auto* copy_pass = SDL_BeginGPUCopyPass(command);
        const SDL_GPUTransferBufferLocation source{batch_transfer_, 0};
        const SDL_GPUBufferRegion destination{
            batch_buffer_, 0, static_cast<uint32_t>(bytes)};
        SDL_UploadToGPUBuffer(copy_pass, &source, &destination, true);
        SDL_EndGPUCopyPass(copy_pass);

        SDL_GPURenderPass* pass = nullptr;
        SDL_GPUTexture* pass_target = nullptr;
        SDL_GPUGraphicsPipeline* bound_pipeline = nullptr;
        const Rec* previous = nullptr;
        SdlDrawBindings draw_bindings;
        std::vector<SDL_GPUBufferBinding> vb;
        std::vector<SDL_GPUTextureSamplerBinding> vs, ps;
        for (const auto& rec : records) {
            const bool fresh =
                pass == nullptr ||
                !same_render_pass(pass_target, rec.target.handle);
            if (fresh) {
                if (pass != nullptr) {
                    SDL_EndGPURenderPass(pass);
                }
                const SDL_GPUColorTargetInfo color{
                    rec.target.handle, 0, 0, {}, SDL_GPU_LOADOP_LOAD,
                    SDL_GPU_STOREOP_STORE, nullptr, 0, 0, false, false, 0, 0};
                pass = SDL_BeginGPURenderPass(command, &color, 1, nullptr);
                pass_target = rec.target.handle;
                bound_pipeline = nullptr;
                previous = nullptr;
            }
            if (needs_bind(false, bound_pipeline, rec.pipeline) ||
                bound_pipeline == nullptr) {
                SDL_BindGPUGraphicsPipeline(pass, rec.pipeline);
                draw_bindings.reset();
                bound_pipeline = rec.pipeline;
            }
            vb.clear();
            for (uint32_t i = 0; i < rec.vb_count; ++i) {
                const auto& binding = vertices[rec.vb_first + i];
                vb.push_back({binding.buffer ? binding.buffer : batch_buffer_,
                              binding.offset});
            }
            draw_bindings.geometry(pass, vb, {batch_buffer_, rec.index_offset});
            if (rec.vs_count != 0 &&
                !(previous != nullptr && same_samplers(textures, *previous, rec, true))) {
                vs.clear();
                for (uint32_t i = 0; i < rec.vs_count; ++i) {
                    vs.push_back({textures[rec.vs_first + i], sampler_});
                }
                SDL_BindGPUVertexSamplers(pass, 0, vs.data(), vs.size());
            }
            if (rec.ps_count != 0 &&
                !(previous != nullptr && same_samplers(textures, *previous, rec, false))) {
                ps.clear();
                for (uint32_t i = 0; i < rec.ps_count; ++i) {
                    ps.push_back({textures[rec.ps_first + i], sampler_});
                }
                SDL_BindGPUFragmentSamplers(pass, 0, ps.data(), ps.size());
            }
            {
                const unirange::PushScope range_scope(slots[rec.fragment_uniform].holes,
                                                      slots[rec.fragment_uniform].nholes,
                                                      uniform_size(rec.fragment_uniform));
                SDL_PushGPUFragmentUniformData(
                    command, 0, uniform_data(rec.fragment_uniform),
                    uniform_size(rec.fragment_uniform));
            }
            for (uint32_t i = 0; i < rec.sub_count; ++i) {
                const auto& sub = subs[rec.sub_first + i];
                const unirange::PushScope range_scope(slots[sub.uniform].holes, slots[sub.uniform].nholes,
                                                      uniform_size(sub.uniform));
                SDL_PushGPUVertexUniformData(command, 0,
                                             uniform_data(sub.uniform),
                                             uniform_size(sub.uniform));
                SDL_DrawGPUIndexedPrimitives(pass, sub.index_count, 1, 0, 0,
                                             sub.first_instance);
            }
            previous = &rec;
        }
        if (pass != nullptr) {
            SDL_EndGPURenderPass(pass);
        }
        submit(command);
    }

    // nxrender R3: true = rec draws from a resident index buffer (created and
    // uploaded once per PREP-DRAW index vector, through resident_uploads_).
    bool stage_resident_index(stream::DrawRec& rec, std::span<const uint32_t> indices) {
        auto owner = std::move(pending_index_owner_);
        pending_index_owner_.reset();
        if (!resident_index_ || !owner || owner->empty() || owner->data() != indices.data() ||
            owner->size() != indices.size())
            return false;
        auto entry = resident_indices_.get(owner, [&] {
            const auto size = static_cast<uint32_t>(indices.size_bytes());
            ResidentVertexBuffer resource;
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
            info.size = size;
            auto* raw = SDL_CreateGPUBuffer(device_, &info);
            if (!raw) return ResidentVertexBuffer{};
            resource.keep = std::shared_ptr<SDL_GPUBuffer>(raw, [device = device_](SDL_GPUBuffer* buffer) {
                SDL_ReleaseGPUBuffer(device, buffer);
            });
            resource.buffer = raw;
            const auto offset = stage(std::span<const uint8_t>{
                reinterpret_cast<const uint8_t*>(indices.data()), indices.size_bytes()});
            resident_uploads_.push_back({resource.keep, resource.buffer, offset, 0, size});
            return resource;
        });
        if (!entry) return false;
        rec.index_buffer = entry->resource.buffer;
        rec.index_offset = entry->resource.offset;
        index_holds_.push_back(std::move(entry));
        return true;
    }
    // nxrendergrow NWIIU_NX_RENDER_BOUND=1|verify: every kSweepFrames frames drop
    // resident entries whose owner vector only the cache still holds (verify
    // counts them only). One "nxrbound:" line per 10 sweeps.
    void rbound_sweep() {
        const rbound::Mode m = rbound::mode();
        if (m == rbound::Mode::Off || ++rbound_frames_ < rbound::kSweepFrames) return;
        rbound_frames_ = 0;
        const bool dry = m == rbound::Mode::Verify;
        const auto v = resident_vertices_.sweep_orphans(dry);
        const auto i = resident_indices_.sweep_orphans(dry);
        rbound_v_ += v.entries; rbound_vb_ += v.bytes;
        rbound_i_ += i.entries; rbound_ib_ += i.bytes;
        feat::use(feat::render_bound_sweeps);  // featlog evidence
        feat::use(feat::render_bound_trims, v.entries + i.entries);
        if (++rbound_sweeps_ % 10 == 0) {
            framelog::print("nxrbound: swap=%u mode=%s rv_swept=%llu rv_swept_kb=%llu ri_swept=%llu "
                            "ri_swept_kb=%llu rv_entries=%zu rv_kb=%zu ri_entries=%zu ri_kb=%zu\n",
                            stage_swap_, rbound::name(m), (unsigned long long)rbound_v_,
                            (unsigned long long)(rbound_vb_ >> 10), (unsigned long long)rbound_i_,
                            (unsigned long long)(rbound_ib_ >> 10), resident_vertices_.size(),
                            resident_vertices_.bytes() >> 10, resident_indices_.size(),
                            resident_indices_.bytes() >> 10);
            rbound_v_ = rbound_vb_ = rbound_i_ = rbound_ib_ = 0;
        }
    }
    uint32_t rbound_frames_{};
    uint64_t rbound_sweeps_{}, rbound_v_{}, rbound_vb_{}, rbound_i_{}, rbound_ib_{};
    VertexBinding stage_vertex(const VertexStream& stream) {
        if (stream.gpu_buffer != nullptr) return {stream.gpu_buffer, stream.gpu_offset, {}, stream.gpu_hold};
        if (resident_reuse_ && gpu_batch_mode() == 2 && stream.view &&
            !stream.view->empty() && stream.view->size() % 4 == 0) {
            auto entry = resident_vertices_.get(stream.view, [&] {
                const auto size = static_cast<uint32_t>(stream.view->size());
                ResidentVertexBuffer resource = slab_cfg_.on
                    ? rslab::allocate_slab(slab_pool_, device_, slab_cfg_, size)
                    : ResidentVertexBuffer{};
                if (!resource) {
                    SDL_GPUBufferCreateInfo info{};
                    info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
                    info.size = size;
                    auto* raw = SDL_CreateGPUBuffer(device_, &info);
                    if (!raw) return ResidentVertexBuffer{};
                    resource.keep = std::shared_ptr<SDL_GPUBuffer>(raw,
                        [device = device_](SDL_GPUBuffer* buffer) {
                            SDL_ReleaseGPUBuffer(device, buffer);
                        });
                    resource.buffer = raw;
                    resource.offset = 0;
                    if (slab_pool_) {
                        ++slab_pool_->dedicated;
                        slab_pool_->dedicated_bytes += rslab::page_rounded(size);
                        resource.keep = std::make_shared<DedicatedHold>(
                            std::static_pointer_cast<SDL_GPUBuffer>(resource.keep),
                            slab_pool_, rslab::page_rounded(size));
                    }
                }
                const auto offset = stage(stream.bytes());
                resident_uploads_.push_back(
                    {resource.keep, resource.buffer, offset, resource.offset, size});
                return resource;
            });
            if (entry) return {entry->resource.buffer, entry->resource.offset, std::move(entry)};
        }
        const auto copy = [&] { return stage(stream.bytes()); };
        if (!(stage_reuse_ || stage_trace_) || !stream.view) return {nullptr, copy(), {}};
        return {nullptr, vertex_stage_cache_.stage(stream.view, stage_reuse_, copy), {}};
    }
    uint32_t stage(std::span<const uint8_t> bytes) {
        const size_t offset = arena_.alloc(bytes.size());
        if (stage_.size() < arena_.used()) {
            stage_.resize(std::max(arena_.used(), stage_.size() * 2));
        }
        if (!bytes.empty()) {
            std::memcpy(stage_.data() + offset, bytes.data(), bytes.size());
        }
        return static_cast<uint32_t>(offset);
    }

    // nucp S1 NWIIU_UNIFORM_DIRECT: a stage image byte-equal to the one staged
    // just before for that stage reuses its slot (the push is then skipped).
    // nxL1A: `stage` (0 vertex, 1 fragment) names the pooled scratch an
    // image built in place would be in (-1 = never pooled). Pool off = the
    // nucp S1 / nxrender R2b staging as before (unipool::stage_image).
    uint32_t stage_uniform_direct(std::span<const uint32_t> words, unidirect::StageDedupe& d,
                                  unidirect::Hole hole = {}, int stage = -1,
                                  uint32_t reg_words = regspan::kWhole) {
        // Range hints describe the original full image. Never attach them to
        // compact, pooled, direct or bind-backed uniforms.
        if (stage >= 0 && stage < 2 && pend_holes_[stage].n && !uni_pool_ &&
            uni_sparse_ == unidirect::Sparse::Off && !uniform_direct_ && !dd_uni_ &&
            reg_words == regspan::kWhole && pending_ubind_[stage].empty())
            return stage_uniform(words, stage);
        // macdirect NWIIU_MTL_DD_UNI: the image goes straight into the uniform ring (no staged copy)
        if (dd_uni_ && !dd_.verify && stage >= 0 && hole.words == 0 && reg_words == regspan::kWhole &&
            pending_ubind_[stage & 1].empty()) {
            if (const uint32_t slot = dd_stage(words, stage); slot != mtldd::Ref::kNone) return slot;
        }
        // nxublock: a byte-equal image is reused only with the same bind list
        if (stage >= 0 && d.last >= 0 && static_cast<size_t>(d.last) < uniforms_.size() &&
            !same_binds(uniforms_[static_cast<size_t>(d.last)], pending_ubind_[stage & 1]))
            d.reset();
        const size_t slots_before = uniforms_.size();
        const uint32_t slot = unipool::stage_image(uni_pool_.get(), stage, words, hole,
                                                   uni_sparse_ != unidirect::Sparse::Off, uniform_direct_, d,
                                                   uniforms_, uniform_words_, uni_sparse_saved_);
        // a reused slot keeps its own extent: the image is byte-equal, so that extent holds for it too
        if (uniforms_.size() != slots_before) uniforms_[slot].reg_words = reg_words;
        if (stage >= 0) attach_binds(slot, stage);
        if (dd_uni_ && dd_.verify && stage >= 0 && uniforms_.size() != slots_before) dd_shadow(slot, words);
        return slot;
    }
    uint32_t stage_uniform(std::span<const uint32_t> words, int stage = -1) {
        const uint32_t first = static_cast<uint32_t>(uniform_words_.size());
        uniform_words_.insert(uniform_words_.end(), words.begin(), words.end());
        uniforms_.push_back({first,
                             static_cast<uint32_t>(words.size_bytes())});
        // unisize NWIIU_UNIFORM_RANGE: the renderer announced the c[] vectors this stage's shader never reads,
        // for exactly this image (pointer + size); dedupe by image bytes is off in that mode.
        if (stage >= 0 && stage < 2 && !uniform_direct_ && pend_holes_[stage].n != 0 &&
            pend_holes_[stage].data == words.data() && pend_holes_[stage].bytes == words.size_bytes()) {
            uniforms_.back().holes = pend_holes_[stage].holes;
            uniforms_.back().nholes = pend_holes_[stage].n;
        }
        const auto slot = static_cast<uint32_t>(uniforms_.size() - 1);
        if (stage >= 0) attach_binds(slot, stage);
        return slot;
    }
    bool same_binds(const UniformSlot& u, std::span<const ublock::UBind> b) const {
        if (u.bind_count != b.size()) return false;
        return std::equal(b.begin(), b.end(), ubinds_.begin() + u.bind_first);
    }
    void attach_binds(uint32_t slot, int stage) {
        const auto& p = pending_ubind_[stage & 1];
        auto& u = uniforms_[slot];
        if (p.empty() || u.bind_count != 0) return;  // a reused slot already carries the same list
        u.bind_first = static_cast<uint32_t>(ubinds_.size());
        u.bind_count = static_cast<uint32_t>(p.size());
        ubinds_.insert(ubinds_.end(), p.begin(), p.end());
    }
    // nxublock: the slot's block ranges, right after its push (every push: a pass begin resets the push shadow, so
    // the first draw of a pass rebinds them as well)
    void bind_ublocks(SDL_GPUCommandBuffer* command, int stage, uint32_t slot) {
        const auto& u = uniforms_[slot];
        if (u.bind_count == 0) return;
#if defined(NWIIU_UBLOCK_RANGE_API)
        for (uint32_t i = 0; i < u.bind_count; ++i) {
            const auto& b = ubinds_[u.bind_first + i];
            nx_gpu_bind_uniform_range(command, stage, b.binding, b.gpu, b.size);
        }
#else
        (void)command, (void)stage;
#endif
        ublock_binds_sent_ += u.bind_count;
    }
    // unisize NWIIU_UNIFORM_RANGE: set by the renderer right before gpu draw()/draw_rects() for the image it
    // passes (stage 0 vertex, 1 fragment); clear_holes() right after.
public:
    void set_holes(int stage, const void* data, uint32_t bytes, const unirange::Hole* h, uint32_t n) {
        if (stage >= 0 && stage < 2) pend_holes_[stage] = {data, bytes, h, n};
    }
    void clear_holes() { pend_holes_[0] = {}; pend_holes_[1] = {}; }
private:
    struct PendHoles { const void* data{nullptr}; uint32_t bytes{0}; const unirange::Hole* holes{nullptr}; uint32_t n{0}; };
    PendHoles pend_holes_[2];
    // stage 0 = vertex, 1 = fragment. A compact slot goes to the Switch shim
    // as head + hole + tail; anywhere else it is expanded first.
    void push_uniform(SDL_GPUCommandBuffer* command, int stage, uint32_t slot) {
        push_uniform_image(command, stage, slot);
        bind_ublocks(command, stage, slot);
    }
    void push_uniform_image(SDL_GPUCommandBuffer* command, int stage, uint32_t slot) {
        const auto& u = uniforms_[slot];
        const ublock::PushScope ublock_push(u.bytes);  // nxublock: count + time while its census runs
        const bool whole = u.owner != unipool::kNone;  // nxL1A: pooled, stored with its hole
        if (u.reg_words != regspan::kWhole && push_uniform_spans(command, stage, slot, whole)) return;
        if (u.hole_words == 0) {
            const unirange::PushScope range_scope(u.holes, u.nholes, uni_size(slot));
            if (stage == 0)
                SDL_PushGPUVertexUniformData(command, 0, uni_bytes(slot), uni_size(slot));
            else
                SDL_PushGPUFragmentUniformData(command, 0, uni_bytes(slot), uni_size(slot));
            return;
        }
        const uint32_t* base = static_cast<const uint32_t*>(uni_bytes(slot));
        const uint32_t tail_words = u.bytes / 4 - u.hole_at - u.hole_words;
#if defined(__SWITCH__)
        if (nx_gpu_push_uniform_sparse(command, stage, 0, base, u.hole_at * 4, u.hole_words * 4,
                                       unipool::tail_of(base, u.hole_at, u.hole_words, whole), tail_words * 4,
                                       uni_sparse_ == unidirect::Sparse::Zero))
            return;
#endif
        if (whole) {  // the pooled image is complete (zero hole): push it as it is
            if (stage == 0)
                SDL_PushGPUVertexUniformData(command, 0, base, u.bytes);
            else
                SDL_PushGPUFragmentUniformData(command, 0, base, u.bytes);
            return;
        }
        unidirect::expand_compact(uni_expand_, {base, size_t{u.hole_at} + tail_words},
                                  {u.hole_at, u.hole_words});
        if (stage == 0)
            SDL_PushGPUVertexUniformData(command, 0, uni_expand_.data(),
                                         static_cast<uint32_t>(uni_expand_.size() * 4));
        else
            SDL_PushGPUFragmentUniformData(command, 0, uni_expand_.data(),
                                           static_cast<uint32_t>(uni_expand_.size() * 4));
    }
    // nxregspan: the slot as registers [0, extent) + the words up to the hole + the tail. false = not pushed.
    bool push_uniform_spans(SDL_GPUCommandBuffer* command, int stage, uint32_t slot, bool whole) {
        const auto& u = uniforms_[slot];
        const uint32_t* base = static_cast<const uint32_t*>(uni_bytes(slot));
        regspan::Piece pieces[regspan::kMaxPieces];
        const int n = regspan::make_pieces(base, u.bytes, u.hole_at, u.hole_words, whole, u.reg_words, pieces);
        if (n < 0) return false;
        const uint32_t* ref = nullptr;  // verify: the whole image
        if (regspan_verify_) {
            if (u.hole_words == 0 || whole) {
                ref = base;
            } else {
                unidirect::expand_compact(uni_expand_, {base, u.bytes / 4 - u.hole_words}, {u.hole_at, u.hole_words});
                ref = uni_expand_.data();
            }
        }
#if defined(__SWITCH__)
        const int r = nx_gpu_push_uniform_spans(command, stage, 0, pieces, n, u.bytes, ref);
        if (r == 0) return false;
        if (r >= 2) ++regspan_checked_, regspan_bad_ += r == 3;
#else
        // no Switch shim: the image the spans stand for, pushed whole
        regspan::compose(pieces, n, u.bytes, regspan_image_);
        if (ref != nullptr) {
            ++regspan_checked_;
            regspan_bad_ += std::memcmp(regspan_image_.data(), ref, u.bytes) != 0;
        }
        if (stage == 0)
            SDL_PushGPUVertexUniformData(command, 0, regspan_image_.data(), u.bytes);
        else
            SDL_PushGPUFragmentUniformData(command, 0, regspan_image_.data(), u.bytes);
#endif
        return true;
    }
    const void* uni_bytes(uint32_t slot) const {
        if (!dd_.verify && slot < dd_refs_.size() && dd_refs_[slot].ok()) return dd_ring_.cpu(dd_refs_[slot]);
        return unipool::slot_data(uni_pool_.get(), uniforms_, uniform_words_, slot);
    }

    // ---- macdirect NWIIU_MTL_DRAW_DIRECT (runtime/mtl_draw_direct.h) ----
    void dd_init() {
        if (!dd_.any() && dd_.mode == mtldd::Mode::Off) return;
        const char* why = "";
        bool metal = false;
        if (dd_.uni) {
            if (backend_ != msl::Backend::metal) why = "(uni off: backend is not metal)";
            else if (gpu_batch_mode() != 2) why = "(uni off: needs NWIIU_GPU_BATCH=2)";
            else if (!(metal = mtldd::metal::install())) why = "(uni off: no Metal hook)";
        }
        // tests (renderer_fake_gpu_test): heap segments on a device without Metal. No encoder is ever taken there,
        // so every ring image is pushed through SDL from the ring's bytes (the staging half of the path).
        const bool heap = dd_.uni && gpu_batch_mode() == 2 && std::getenv("NWIIU_MTL_DD_TEST_HEAP") != nullptr;
        if (heap) why = "(test heap segments)";
        dd_uni_ = dd_.uni && (metal || heap);
        if (dd_.idx) resident_index_ = true;
        mtldd::RingConfig cfg;
        cfg.seg_bytes = static_cast<uint32_t>(envparse::count_at_least(std::getenv("NWIIU_MTL_DD_SEG_MB"), 1, 4)) << 20;
        cfg.cap_bytes = uint64_t{envparse::count_at_least(std::getenv("NWIIU_MTL_DD_CAP_MB"), 8, 256)} << 20;
        if (cfg.seg_bytes < (1u << 20) || cfg.seg_bytes > (64u << 20)) cfg.seg_bytes = 4u << 20;
        dd_ring_ = mtldd::Ring(cfg, [this, heap](uint32_t bytes, void*& handle, uint8_t*& cpu) {
            if (!heap) return mtldd::metal::create_segment(bytes, handle, cpu);
            dd_heap_.push_back(std::make_unique<uint8_t[]>(bytes));
            handle = cpu = dd_heap_.back().get();
            return true;
        });
        std::fprintf(stderr, "%s seg_mb=%u cap_mb=%llu\n", mtldd::boot_line(dd_, metal, why).c_str(),
                     cfg.seg_bytes >> 20, static_cast<unsigned long long>(cfg.cap_bytes >> 20));
    }
    // One stage image into the ring. kNone = not taken (the caller stages it the legacy way).
    uint32_t dd_stage(std::span<const uint32_t> words, int stage) {
        const auto bytes = static_cast<uint32_t>(words.size_bytes());
        ++dd_stats_.images;
        auto& last = dd_last_[stage & 1];
        if (last.same(dd_ring_, words.data(), bytes)) {
            ++dd_stats_.same;
            return last.slot;
        }
        const mtldd::Ref ref = dd_ring_.alloc(bytes);
        if (!ref.ok()) {
            ++dd_stats_.declined;
            return mtldd::Ref::kNone;
        }
        std::memcpy(dd_ring_.cpu(ref), words.data(), bytes);
        uniforms_.push_back({0, bytes});
        const auto slot = static_cast<uint32_t>(uniforms_.size() - 1);
        dd_refs_.resize(uniforms_.size());
        dd_refs_[slot] = ref;
        last = {ref, bytes, slot};
        ++dd_stats_.ring;
        dd_stats_.ring_bytes += bytes;
        return slot;
    }
    // verify: the ring copy of a slot the legacy path staged
    void dd_shadow(uint32_t slot, std::span<const uint32_t> words) {
        const auto bytes = static_cast<uint32_t>(words.size_bytes());
        ++dd_stats_.images;
        const mtldd::Ref ref = dd_ring_.alloc(bytes);
        if (!ref.ok()) {
            ++dd_stats_.declined;
            return;
        }
        std::memcpy(dd_ring_.cpu(ref), words.data(), bytes);
        dd_refs_.resize(uniforms_.size());
        dd_refs_[slot] = ref;
        ++dd_stats_.ring;
        dd_stats_.ring_bytes += bytes;
    }
    void dd_pass_begin() {
        dd_pass_ = false;
        if (dd_.verify) return;
        dd_pass_ = mtldd::metal::pass_begin();
        if (!dd_pass_) ++dd_stats_.no_encoder;
    }
    void dd_pass_end() {
        mtldd::metal::pass_end();
        dd_pass_ = false;
    }
    // The draw's stage image: bound from the ring when the slot lives there, else pushed through SDL.
    void dd_uniform(SDL_GPUCommandBuffer* command, int stage, uint32_t slot, uint32_t& shadow) {
        const bool ringed = slot < dd_refs_.size() && dd_refs_[slot].ok();
        if (dd_pass_ && ringed && (dd_attached_ || (dd_attached_ = mtldd::metal::attach_completion(dd_ring_.batch())))) {
            const auto& ref = dd_refs_[slot];
            switch (mtldd::metal::bind(stage, dd_ring_.handle(ref), ref.offset)) {
            case mtldd::BindOp::Full: ++dd_stats_.bind_full; break;
            case mtldd::BindOp::Offset: ++dd_stats_.bind_offset; break;
            case mtldd::BindOp::None: ++dd_stats_.bind_none; break;
            }
            shadow = unidirect::PushShadow::kNone;  // a later SDL push of any slot is needed again
            return;
        }
        // SDL's path. A stage the ring owned must be pushed again (SDL's bind was dropped meanwhile).
        const bool retake = dd_pass_ && mtldd::metal::release(stage);
        if (retake) shadow = unidirect::PushShadow::kNone;
        if (!uniform_direct_ || uni_push_.need(shadow, slot)) {
            if (dd_.verify && ringed) {  // per-draw binding equality: ring bytes == pushed bytes
                const auto& u = uniforms_[slot];
                ++dd_stats_.checked;
                if (u.hole_words != 0 && u.owner == unipool::kNone) {
                    unidirect::expand_compact(uni_expand_, {static_cast<const uint32_t*>(uni_bytes(slot)),
                                                            size_t{u.bytes} / 4 - u.hole_words},
                                              {u.hole_at, u.hole_words});
                    dd_stats_.bad += std::memcmp(dd_ring_.cpu(dd_refs_[slot]), uni_expand_.data(), u.bytes) != 0;
                } else {
                    dd_stats_.bad += std::memcmp(dd_ring_.cpu(dd_refs_[slot]), uni_bytes(slot), u.bytes) != 0;
                }
            }
            push_uniform(command, stage, slot);
            ++dd_stats_.legacy_push;
        }
    }
    void dd_batch_end() {
        if (!dd_uni_) return;
        dd_ring_.completed(mtldd::metal::completed_serial());
        dd_ring_.end_batch(dd_attached_);
        dd_attached_ = false;
        dd_refs_.clear();
        dd_last_[0].reset();
        dd_last_[1].reset();
    }
    const mtldd::Words dd_{mtldd::words()};
    bool dd_uni_{};       // the uniform ring is live (Metal backend, stream path, hook installed)
    bool dd_pass_{};      // the pass being encoded has its encoder
    bool dd_attached_{};  // this flush's command buffer reports its completion
    std::vector<std::unique_ptr<uint8_t[]>> dd_heap_;  // NWIIU_MTL_DD_TEST_HEAP
    mtldd::Ring dd_ring_;
    std::vector<mtldd::Ref> dd_refs_;  // per uniforms_ slot: its ring image
    mtldd::LastImage dd_last_[2];
    mtldd::Stats dd_stats_;
    uint32_t dd_frames_{};
    const uint32_t dd_report_{static_cast<uint32_t>(envparse::count_at_least(std::getenv("NWIIU_MTL_DD_REPORT"), 1, 300))};
    uint32_t uni_size(uint32_t slot) const { return uniforms_[slot].bytes; }

    // pmspeed NWIIU_BATCH_FLUSH=<n> (BATCH=2 only, default 2048 = legacy): submit
    // the recorded stream every n entries so the GPU renders while the CPU
    // keeps recording the rest of the frame (without it the whole frame is
    // submitted at the scan copy and the GPU idles until then).
    static size_t batch_flush_entries() {
        static const size_t n = envparse::count_at_least(
            std::getenv("NWIIU_BATCH_FLUSH"), 8, BatchLimits{}.max_records);
        return n;
    }

    void maybe_full() {
        if (gpu_batch_mode() == 2) {
            static const size_t limit = [] {
                const char* v = std::getenv("NWIIU_GPU_BATCH_LIMIT");
                return v != nullptr ? static_cast<size_t>(std::strtoul(v, nullptr, 10)) : size_t{0};
            }();
            // gbuf NWIIU_BATCH_PASS_ALIGN (cap != 0): hard limits flush now; the
            // soft count only marks the batch due (flushed at the next entry
            // that starts a new pass, see align_before_draw, or at frame end).
            if (const char* why = gate_.after_entry(
                    arena_.used(), stream_.size(),
                    stream::BatchCaps{24u << 20, batch_flush_entries(), pass_align_cap(),
                                      limit})) {
                flush(why);
            }
            return;
        }
        if (batch_full(arena_.used(), recs_.size()) ||
            (prepared_ && recs_.size() >= batch_flush_entries())) {
            flush_records("limit", true);
        }
    }

    // cspresent NWIIU_TEX_UPLOAD_BATCH (tex_upload_batch.h). True = the
    // operation joins the staged batch (caller then upl_put()s its bytes and
    // records its copies); false = take the direct one-off path.
    bool upl_begin(SDL_GPUTexture* handle, size_t staged_bytes) {
        if (!upl_cfg_.on || handle == nullptr || (gpu_sync_bits() & 2u) != 0) {
            return false;
        }
        const auto admit = upl_.admit(handle, staged_bytes);
        if (admit == texbatch::Admit::direct) {
            ++upl_stats_.direct;
            return false;
        }
        if (admit == texbatch::Admit::submit_first) {
            ++upl_stats_.forced;
            flush_uploads();
        }
        if (upl_tb_ == nullptr) {
            upl_tb_ = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, upl_.capacity());
            std::fprintf(stderr, "TEX-UPLOAD-BATCH on staging=%zu MB\n", upl_.capacity() >> 20);
        }
        if (upl_map_ == nullptr) {
            // cycle=true: SDL_GPU rotates to another backing buffer while the
            // previous batch is still in flight (the staging ring).
            upl_map_ = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, upl_tb_, true));
            if (upl_map_ == nullptr) {
                fail("SDL_MapGPUTransferBuffer upload batch");
            }
        }
        upl_.begin_op(handle);
        ++upl_stats_.ops;
        return true;
    }
    size_t upl_put(const uint8_t* bytes, size_t size) {
        const size_t at = upl_.reserve(size);
        std::memcpy(upl_map_ + at, bytes, size);
        upl_stats_.bytes += size;
        return at;
    }
    void flush_uploads() {
        if (upl_.empty() || upl_flushing_) {
            return;
        }
        drain_prepared();
        upl_flushing_ = true;
        framecost::Scope cost(framecost::Texture);
        if (ptrace_range_.contains(stage_swap_)) {
            std::fprintf(stderr, "PB swap=%u texbatch copies=%zu mips=%zu\n", stage_swap_,
                         upl_.copies().size(), upl_.generate().size());
        }
        SDL_UnmapGPUTransferBuffer(device_, upl_tb_);
        upl_map_ = nullptr;
        auto* command = SDL_AcquireGPUCommandBuffer(device_);
        if (command == nullptr) {
            upl_flushing_ = false;
            fail("SDL_AcquireGPUCommandBuffer upload batch");
        }
        SDL_GPUCopyPass* copy = nullptr;
        for (const auto& step : texbatch::plan(upl_)) {
            if (step.kind == texbatch::StepKind::copy) {
                const auto& c = upl_.copies()[step.index];
                if (copy == nullptr) copy = SDL_BeginGPUCopyPass(command);
                const SDL_GPUTextureTransferInfo src{upl_tb_, static_cast<uint32_t>(c.offset),
                                                     c.width, c.height};
                const SDL_GPUTextureRegion dst{static_cast<SDL_GPUTexture*>(c.texture),
                                               c.level, 0, 0, 0, 0, c.width, c.height, 1};
                SDL_UploadToGPUTexture(copy, &src, &dst, false);
            } else {
                if (copy != nullptr) {
                    SDL_EndGPUCopyPass(copy);
                    copy = nullptr;
                }
                SDL_GenerateMipmapsForGPUTexture(
                    command, static_cast<SDL_GPUTexture*>(upl_.generate()[step.index]));
            }
        }
        if (copy != nullptr) SDL_EndGPUCopyPass(copy);
        upl_.clear();
        upl_flushing_ = false;
        submit(command);
        if (++upl_stats_.batches % 2000 == 0) {
            std::fprintf(stderr,
                         "TEX-UPLOAD-BATCH batches=%llu ops=%llu (%.1f/batch) MB=%.1f direct=%llu "
                         "forced=%llu\n",
                         static_cast<unsigned long long>(upl_stats_.batches),
                         static_cast<unsigned long long>(upl_stats_.ops),
                         double(upl_stats_.ops) / double(upl_stats_.batches),
                         double(upl_stats_.bytes) / (1 << 20),
                         static_cast<unsigned long long>(upl_stats_.direct),
                         static_cast<unsigned long long>(upl_stats_.forced));
        }
    }

    void ensure_batch_buffers(size_t bytes) {
        const size_t need = ring_capacity(bytes, 4u << 20);
        if (need <= batch_capacity_ && batch_buffer_ != nullptr) {
            return;
        }
        if (batch_transfer_ != nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, batch_transfer_);
        }
        if (batch_buffer_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, batch_buffer_);
        }
        batch_transfer_ =
            transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, need);
        SDL_GPUBufferCreateInfo info{};
        info.usage = SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_INDEX;
        info.size = static_cast<uint32_t>(need);
        batch_buffer_ = SDL_CreateGPUBuffer(device_, &info);
        if (batch_buffer_ == nullptr) {
            fail("SDL_CreateGPUBuffer batch");
        }
        batch_capacity_ = need;
    }

    // batch state (render thread only)
    std::vector<Rec> recs_;
    stream::Stream stream_;
    uint64_t stat_passes_{}, stat_submits_{}, stat_draws_{};
    std::vector<Sub> subs_;
    std::vector<VertexBinding> vb_pool_;
    std::vector<SDL_GPUTexture*> tex_pool_;
    std::vector<UniformSlot> uniforms_;
    std::vector<uint32_t> uniform_words_;
    bool uniform_direct_{unidirect::parse_mode(std::getenv("NWIIU_UNIFORM_DIRECT")) !=
                         unidirect::Mode::Off};
    unidirect::StageDedupe uni_dedupe_vs_, uni_dedupe_fs_;
    unidirect::PushShadow uni_push_;
    // nxrender R2b: Switch only (the Metal / Vulkan push needs the whole image).
#if defined(__SWITCH__)
    unidirect::Sparse uni_sparse_{unidirect::parse_sparse(std::getenv("NWIIU_NX_UNIFORM_SPARSE"))};
#else
    unidirect::Sparse uni_sparse_{unidirect::Sparse::Off};
#endif
    unidirect::Hole pending_hole_vs_{}, pending_hole_fs_{};
    uint32_t pending_regs_vs_{regspan::kWhole}, pending_regs_fs_{regspan::kWhole};  // nxregspan
    bool regspan_verify_{};
    uint64_t regspan_checked_{}, regspan_bad_{};
    std::vector<uint32_t> regspan_image_;
    std::array<std::vector<ublock::UBind>, 2> pending_ubind_;  // nxublock step 1
    std::vector<ublock::UBind> ubinds_;
    uint64_t ublock_binds_sent_{};
    uint64_t uni_sparse_saved_{};
    rsw::Views<SDL_GPUTexture*> swizzle_views_;  // nxrswview
    // nxL1A NWIIU_NX_UNIFORM_INPLACE=1: only with UNIFORM_DIRECT on the stream batch path
    // (the legacy prepared batch hands its words to another thread).
    std::unique_ptr<unipool::Pool> uni_pool_{
        unipool::env_on() && uniform_direct_ && gpu_batch_mode() == 2
            ? std::make_unique<unipool::Pool>(unipool::env_budget_bytes())
            : nullptr};
    std::vector<uint32_t> uni_expand_;
    std::vector<uint8_t> stage_;
    StageArena arena_;
    VertexStageCache vertex_stage_cache_;
    struct DedicatedHold {  // dedicated buffer while slabs are on (counted)
        std::shared_ptr<SDL_GPUBuffer> buffer;
        std::shared_ptr<SlabPool> pool;
        uint64_t bytes{};
        DedicatedHold(std::shared_ptr<SDL_GPUBuffer> b, std::shared_ptr<SlabPool> p, uint64_t n)
            : buffer(std::move(b)), pool(std::move(p)), bytes(n) {}
        DedicatedHold(const DedicatedHold&) = delete;
        DedicatedHold& operator=(const DedicatedHold&) = delete;
        ~DedicatedHold() {
            --pool->dedicated;
            pool->dedicated_bytes -= bytes;
        }
    };
    struct ResidentUpload {
        std::shared_ptr<void> keep;  // holds the buffer / region until encoded
        SDL_GPUBuffer* buffer{};
        uint32_t offset{}, destination{}, bytes{};
    };
    rslab::Config slab_cfg_{rslab::parse(std::getenv("NWIIU_RESIDENT_SLAB"))};
    std::shared_ptr<SlabPool> slab_pool_;
    // A fountain frame uses ~3,800 stream bindings; 2,048 entries thrashed
    // below 10 MiB. Keep two frames' identities while retaining the byte bound.
    ResidentGeometryCache<ResidentVertexBuffer> resident_vertices_{64u << 20, 8192};
    std::vector<ResidentUpload> resident_uploads_;
    // nxrender R3 NWIIU_RESIDENT_INDEX
    bool resident_index_{[] { const char* v = std::getenv("NWIIU_RESIDENT_INDEX"); return v && v[0] == '1'; }()};
    ResidentGeometryCache<ResidentVertexBuffer, uint32_t> resident_indices_{32u << 20, 8192};
    std::shared_ptr<const std::vector<uint32_t>> pending_index_owner_;
    std::vector<ResidentGeometryCache<ResidentVertexBuffer, uint32_t>::EntryPtr> index_holds_;
    bool resident_reuse_{};
    struct FlushCost { double plan{}, upload{}, encode{}, submit{}; } flush_cost_;
    drawstages::Agg ds_agg_{drawstages::every()};      // nxdrawfast NWIIU_NX_DRAW_STAGES (0 = off)
    drawstages::Sampler ds_smp_{drawstages::every()};
    bool stage_reuse_{},stage_trace_{};
    passtrace::Range ptrace_range_{passtrace::parse_range(std::getenv("NWIIU_PASS_TRACE"))};
    passtrace::Ids ptrace_ids_;
    const char* flush_why_{"ext"};
    stream::BatchGate gate_;  // gbuf: batch flush control (pass-align due state)
    uint32_t gb_frames_{};
    uint64_t copy_dedup_skipped_{};  // gbuf NWIIU_COPY_DEDUP, per 30 frames
    struct LoadStoreStats {
        uint64_t passes{}, color_att{}, depth_att{}, color_dc{}, depth_dc{}, stencil_dc{};
    } ls_;
    std::map<std::string, uint64_t> flush_why_count_;  // per 30 frames, gbuf diag
    uint32_t stage_swap_{},stage_batch_in_frame_{},stage_report_frames_{},stage_trace_batches_{};
    uint64_t stage_batches_{},stage_draws_{},stage_passes_{},stage_uploaded_{};
    SDL_GPUTransferBuffer* batch_transfer_{};
    // cspresent NWIIU_TEX_UPLOAD_BATCH
    texbatch::Config upl_cfg_{texbatch::parse(std::getenv("NWIIU_TEX_UPLOAD_BATCH"),
                                              std::getenv("NWIIU_TEX_UPLOAD_BATCH_MB"))};
    texbatch::Batch upl_{upl_cfg_.cap_bytes};
    SDL_GPUTransferBuffer* upl_tb_{};
    uint8_t* upl_map_{};
    bool upl_flushing_{};
    texbatch::Stats upl_stats_{};
    SDL_GPUBuffer* batch_buffer_{};
    size_t batch_capacity_{};
    double timing_record_ms_{}, timing_flush_ms_{}, timing_last_record_{},
        timing_last_flush_{};
    uint64_t timing_calls_{}, timing_draws_{};
    [[noreturn]] static void fail(const char* operation) {
        throw std::runtime_error(std::string{operation} + ": " +
                                 SDL_GetError());
    }

    static std::vector<HostFormat> target_formats(const Texture& target,
                                                  const DrawExtras& extras) {
        std::vector<HostFormat> formats{target.format};
        for (const auto& t : extras.mrt) {
            formats.push_back(t.format);
        }
        return formats;
    }

    // nxmalloc NWIIU_NX_MALLOC=1: the same formats without a heap vector per draw (inline up to 8 colours).
    struct TargetFormats {
        std::array<HostFormat, 8> inline_formats{};
        size_t count{};
        std::vector<HostFormat> heap;
        bool on_heap{};
        std::span<const HostFormat> span() const {
            return on_heap ? std::span<const HostFormat>{heap}
                           : std::span<const HostFormat>{inline_formats.data(), count};
        }
    };
    static TargetFormats target_formats_list(const Texture& target,
                                             const DrawExtras& extras) {
        TargetFormats f;
        if (!nxmalloc::on() || extras.mrt.size() + 1 > f.inline_formats.size()) {
            f.heap = target_formats(target, extras);
            f.on_heap = true;
            return f;
        }
        f.inline_formats[f.count++] = target.format;
        for (const auto& t : extras.mrt) f.inline_formats[f.count++] = t.format;
        return f;
    }

    static uint32_t fill_color_targets(std::array<SDL_GPUColorTargetInfo, 8>& out,
                                       const Texture& target,
                                       const DrawExtras& extras) {
        uint32_t count = 0;
        const auto add = [&](const Texture& t) {
            out[count++] = SDL_GPUColorTargetInfo{
                t.handle, 0, 0, {}, SDL_GPU_LOADOP_LOAD, SDL_GPU_STOREOP_STORE,
                nullptr, 0, 0, false, false, 0, 0};
        };
        add(target);
        for (const auto& t : extras.mrt) {
            if (count < out.size()) add(t);
        }
        return count;
    }

    SDL_GPUDepthStencilTargetInfo depth_target_info(Texture depth,
                                                    const DepthClear& clear,
                                                    bool depth_dont_store = false,
                                                    bool stencil_dont_store = false) {
        SDL_GPUDepthStencilTargetInfo info{};
        info.texture = depth.handle;
        info.clear_depth = clear.depth_value;
        info.load_op = clear.depth ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        info.store_op = depth_dont_store ? SDL_GPU_STOREOP_DONT_CARE : SDL_GPU_STOREOP_STORE;
        info.stencil_load_op =
            clear.stencil ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        info.stencil_store_op =
            stencil_dont_store ? SDL_GPU_STOREOP_DONT_CARE : SDL_GPU_STOREOP_STORE;
        info.clear_stencil = clear.stencil_value;
        return info;
    }

    SDL_GPURenderPass* begin_draw_pass(SDL_GPUCommandBuffer* command,
                                       const SDL_GPUColorTargetInfo* color,
                                       uint32_t color_count,
                                       const Raster* raster) {
        if (raster != nullptr && raster->depth.handle != nullptr) {
            const auto depth = depth_target_info(raster->depth, raster->clear);
            return SDL_BeginGPURenderPass(command, color, color_count, &depth);
        }
        return SDL_BeginGPURenderPass(command, color, color_count, nullptr);
    }

    void apply_raster_dynamic(SDL_GPURenderPass* pass, const Raster* raster,
                              uint32_t scale = 1, uint32_t down = 1) {
        if (raster == nullptr || (raster->key >> 63) == 0) {
            return;
        }
        if (raster->viewport) {
            const auto& v = *raster->viewport;
            const auto q = resscale::scale_rect_f(
                {v.rect.x, v.rect.y, v.rect.w, v.rect.h}, scale, down);
            const SDL_GPUViewport viewport{q.x, q.y, q.w, q.h, v.min_depth,
                                           v.max_depth};
            SDL_SetGPUViewport(pass, &viewport);
        }
        if (raster->scissor) {
            const auto& r = *raster->scissor;
            const auto q = resscale::scale_scissor_f({r.x, r.y, r.w, r.h}, scale, down);
            const SDL_Rect rect{q.x, q.y, q.w, q.h};
            SDL_SetGPUScissor(pass, &rect);
        }
        SDL_SetGPUStencilReference(pass, raster->stencil_ref);
        if (raster->blend_constant) {
            const auto& b = *raster->blend_constant;
            SDL_SetGPUBlendConstants(pass, SDL_FColor{b[0], b[1], b[2], b[3]});
        }
    }

    SDL_GPUCommandBuffer* command_buffer() {
        drain_prepared();
        // cspresent NWIIU_TEX_UPLOAD_BATCH: staged uploads go on the queue
        // before any other command buffer (same order as unbatched uploads).
        flush_uploads();
        auto* command = SDL_AcquireGPUCommandBuffer(device_);
        if (command == nullptr) {
            fail("SDL_AcquireGPUCommandBuffer");
        }
        return command;
    }

    void submit(SDL_GPUCommandBuffer* command) {
        if (!SDL_SubmitGPUCommandBuffer(command)) {
            fail("SDL_SubmitGPUCommandBuffer");
        }
    }

    SDL_GPUTransferBuffer* transfer_buffer(SDL_GPUTransferBufferUsage usage,
                                            size_t size) {
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = usage;
        // SDL requires four bytes even for a single R8 or R16 probe.
        // Only pad the allocation, keeping the transfer extent and host copy exact.
        if (size == 0 || size > UINT32_MAX) {
            throw std::invalid_argument("invalid GPU transfer buffer size");
        }
        info.size = std::max(4u, static_cast<uint32_t>(size));
        auto* transfer = SDL_CreateGPUTransferBuffer(device_, &info);
        if (transfer == nullptr) {
            fail("SDL_CreateGPUTransferBuffer");
        }
        return transfer;
    }

    std::pair<SDL_GPUBuffer*, SDL_GPUTransferBuffer*> upload_buffer(
        SDL_GPUCopyPass* copy, SDL_GPUBufferUsageFlags usage,
        std::span<const uint8_t> bytes) {
        SDL_GPUBufferCreateInfo buffer_info{};
        buffer_info.usage = usage;
        buffer_info.size = static_cast<uint32_t>(bytes.size());
        auto* buffer = SDL_CreateGPUBuffer(device_, &buffer_info);
        if (buffer == nullptr) {
            fail("SDL_CreateGPUBuffer");
        }
        auto* transfer = transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                         bytes.size());
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer);
            SDL_ReleaseGPUBuffer(device_, buffer);
            fail("SDL_MapGPUTransferBuffer buffer");
        }
        std::memcpy(mapped, bytes.data(), bytes.size());
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        const SDL_GPUTransferBufferLocation source{transfer, 0};
        const SDL_GPUBufferRegion destination{
            buffer, 0, static_cast<uint32_t>(bytes.size())};
        SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        return {buffer, transfer};
    }

    // pmasync: with NWIIU_SHADER_ASYNC=1 a render-thread miss queues the build
    // on the worker pool and returns nullptr (the caller skips the draw);
    // nullptr is never returned when the gate is off or after the skip cap.
    SDL_GPUGraphicsPipeline* graphics_pipeline(
        const std::tuple<uint32_t, uint32_t, uint32_t>& base_key,
        const LatteTranslation& translated,
        std::span<const VertexStream> streams,
        std::span<const HostFormat> formats, uint64_t raster_key,
        uint32_t mrt_masks = 0,
        std::array<uint32_t, 7> mrt_blend = {},
        const shcache::PipelineRecord* replay = nullptr) {
        PipeHint* hint = t_pipe_hint_;
        if (hint == nullptr || replay != nullptr) [[likely]]
            return graphics_pipeline_full(base_key, translated, streams, formats, raster_key, mrt_masks,
                                          mrt_blend, replay);
        t_pipe_hint_ = nullptr;  // the draw's first lookup only
        std::array<uint32_t, 7> blend = mrt_blend;  // the key graphics_pipeline_full looks up
        if (formats.size() > 1 && unpack_raster_key(raster_key)) {
            normalize_mrt_blend(blend, mrt_masks, formats.size());
        }
        const PipelineKey pkey{std::get<0>(base_key), std::get<1>(base_key), std::get<2>(base_key),
                               host_format_pack(formats.data(), formats.size()), raster_key, mrt_masks, blend};
        return drawpkt::pipe_slot(
            *hint->entry, pkey, *hint->stats, hint->verify,
            [&] {
                return graphics_pipeline_full(base_key, translated, streams, formats, raster_key, mrt_masks,
                                              mrt_blend, replay);
            },
            [&] { note_pipeline_use(pkey); },
            [&] {
                static int logged = 0;
                if (logged++ < 24)
                    std::fprintf(stderr, "pkt-mismatch slot=pipe what=pipeline shader=%08x%08x blend=%08x swap=%u\n",
                                 std::get<1>(base_key), std::get<0>(base_key), std::get<2>(base_key), stage_swap_);
            },
            hint->faults);
    }
    // nxdrawpkt slot 4: the hint draw() activates for the length of the call (thread-local).
    struct PipeHintScope {
        PipeHint use;
        explicit PipeHintScope(PipeHint& pending) : use(std::exchange(pending, PipeHint{})) {
            t_pipe_hint_ = use.entry != nullptr && use.stats != nullptr ? &use : nullptr;
        }
        ~PipeHintScope() { t_pipe_hint_ = nullptr; }
        PipeHintScope(const PipeHintScope&) = delete;
        PipeHintScope& operator=(const PipeHintScope&) = delete;
    };
    static inline thread_local PipeHint* t_pipe_hint_ = nullptr;
    PipeHint pipe_hint_{};  // render thread: set by the renderer, consumed by the next draw()
    SDL_GPUGraphicsPipeline* graphics_pipeline_full(
        const std::tuple<uint32_t, uint32_t, uint32_t>& base_key,
        const LatteTranslation& translated,
        std::span<const VertexStream> streams,
        std::span<const HostFormat> formats, uint64_t raster_key,
        uint32_t mrt_masks,
        std::array<uint32_t, 7> mrt_blend,
        const shcache::PipelineRecord* replay) {
        if (formats.size() > 1 && unpack_raster_key(raster_key)) {
            normalize_mrt_blend(mrt_blend, mrt_masks, formats.size());
        }
        if (!shader_async::enabled()) {
            return build_pipeline_or_skip(base_key, translated, streams, formats,
                                          raster_key, mrt_masks, mrt_blend, replay);
        }
        const uint64_t format_pack =
            host_format_pack(formats.data(), formats.size());
        const PipelineKey pkey{std::get<0>(base_key), std::get<1>(base_key),
                               std::get<2>(base_key), format_pack, raster_key,
                               mrt_masks, mrt_blend};
        const auto lookup = [&]() -> SDL_GPUGraphicsPipeline* {
            std::lock_guard lock(pipelines_mutex_);
            const auto found = pipelines_.find(pkey);
            return found != pipelines_.end() ? found->second : nullptr;
        };
        if (auto* hit = lookup()) {
            note_pipeline_use(pkey);
            return hit;
        }
        if (shader_async::on_worker_flag()) {
            return build_pipeline(base_key, translated, streams, formats,
                                  raster_key, mrt_masks, mrt_blend, replay);
        }
        uint64_t blend_fold = 0;
        for (const auto w : mrt_blend) {
            blend_fold = (blend_fold * 0x100000001B3ull) ^ w;
        }
        auto& queue = shader_async::queue();
        const shader_async::Key akey{
            shader_async::kKindPipeline,
            static_cast<uint64_t>(std::get<0>(base_key)) |
                static_cast<uint64_t>(std::get<1>(base_key)) << 32,
            static_cast<uint64_t>(std::get<2>(base_key)) |
                static_cast<uint64_t>(mrt_masks) << 32,
            format_pack, raster_key ^ blend_fold};
        if (!replay && !progress::t_replay_thread) {  // only enqueue live draws
            std::vector<VertexStream> stream_copy;
            stream_copy.reserve(streams.size());
            for (const auto& s : streams) {
                stream_copy.push_back({s.location, s.format, s.pitch, {}});
            }
            const std::vector<HostFormat> format_copy(formats.begin(),
                                                      formats.end());
            auto job = [this, base_key, translated_copy = translated,
                        stream_copy = std::move(stream_copy), format_copy,
                        raster_key, mrt_masks, mrt_blend] {
                progress::t_replay_thread = true;  // not a render-thread stall
                const uint64_t t0 = progress::now_ms();
                const size_t had = pipeline_count();
                pkey_live_flag() = true;  // plantfix key log: a live draw's build, on a worker
                build_pipeline(base_key, translated_copy, stream_copy,
                               format_copy, raster_key, mrt_masks, mrt_blend);
                pkey_live_flag() = false;
                const uint64_t ms = progress::now_ms() - t0;
                if (pipeline_count() != had) {  // S0: a real build, not a hit
                    progress::counters().live_async.fetch_add(
                        1, std::memory_order_relaxed);
                }
                if (ms > progress::kStallMs) {
                    std::fprintf(stderr,
                                 "SHADER-ASYNC pipeline %08x%08x blend=%08x "
                                 "ms=%llu\n",
                                 std::get<1>(base_key), std::get<0>(base_key),
                                 std::get<2>(base_key),
                                 static_cast<unsigned long long>(ms));
                }
            };
            switch (queue.request(akey, std::move(job),
                                  [&] { return lookup() != nullptr; })) {
            case shader_async::Verdict::skip:
            case shader_async::Verdict::failed:  // plantfix negative cache: no per-draw rebuild of a failed key
                return nullptr;
            case shader_async::Verdict::ready:
                if (auto* hit = lookup()) {
                    return hit;
                }
                break;
            case shader_async::Verdict::inline_build:
                break;
            }
        }
        // Prewarm worker or skip-cap fallback: build here, and tell the queue
        // so a draw that misses meanwhile skips instead of queueing a twin.
        const bool external = queue.begin_external(akey);
        struct Release {
            shader_async::Queue& q;
            const shader_async::Key& k;
            bool on;
            ~Release() {
                if (on) {
                    q.end_external(k);
                }
            }
        } release{queue, akey, external};
        return build_pipeline_or_skip(base_key, translated, streams, formats,
                                      raster_key, mrt_masks, mrt_blend, replay);
    }

    static bool pipeline_key_log_on() {
        static const bool on = pkeylog::enabled_from(std::getenv("NWIIU_PIPELINE_KEY_LOG"));
        return on;
    }
    static bool& pkey_live_flag() {
        static thread_local bool live = false;
        return live;
    }
    static void note_pipeline_key(const PipelineKey& k, bool live) {
        static std::mutex m;
        static pkeylog::Log log;
        pkeylog::Key key;
        key.vs = std::get<0>(k);
        key.ps = std::get<1>(k);
        key.blend = std::get<2>(k);
        key.fmt = std::get<3>(k);
        key.raster = std::get<4>(k);
        key.masks = std::get<5>(k);
        key.mrt = std::get<6>(k);
        std::string line, sum;
        {
            std::lock_guard lock(m);
            line = log.note(key, live);
            if (!line.empty() && (log.live() & 15) == 0) sum = log.summary();
        }
        if (!line.empty()) std::fprintf(stderr, "%s\n", line.c_str());
        if (!sum.empty()) std::fprintf(stderr, "%s\n", sum.c_str());
    }

    static bool pipeline_retry_on() {
        static const bool on = envparse::flag(std::getenv("NWIIU_PIPELINE_RETRY"));
        return on;
    }
    static bool skip_keeps_clear_on() {
        static const bool on = envparse::flag(std::getenv("NWIIU_SKIP_KEEPS_CLEAR"));
        return on;
    }

    // NWIIU_PIPELINE_RETRY=1: a build the driver refuses returns nullptr (the
    // draw is dropped) and is tried again after a growing pause; without it the
    // exception ends the game. Prewarm/replay builds keep the exception (they
    // count their own failures; the draw that needs the pipeline tries again here).
    SDL_GPUGraphicsPipeline* build_pipeline_or_skip(
        const std::tuple<uint32_t, uint32_t, uint32_t>& base_key,
        const LatteTranslation& translated,
        std::span<const VertexStream> streams,
        std::span<const HostFormat> formats, uint64_t raster_key,
        uint32_t mrt_masks, const std::array<uint32_t, 7>& mrt_blend,
        const shcache::PipelineRecord* replay) {
        if (!pipeline_retry_on() || replay != nullptr || progress::t_replay_thread) {
            return build_pipeline(base_key, translated, streams, formats,
                                  raster_key, mrt_masks, mrt_blend, replay);
        }
        const PipelineKey pkey{std::get<0>(base_key), std::get<1>(base_key),
                               std::get<2>(base_key),
                               host_format_pack(formats.data(), formats.size()),
                               raster_key, mrt_masks, mrt_blend};
        const uint64_t now = shader_async::steady_ms();
        if (!pipeline_retry_.may_try(pkey, now)) {
            // a worker may have built it meanwhile
            std::lock_guard lock(pipelines_mutex_);
            const auto found = pipelines_.find(pkey);
            return found != pipelines_.end() ? found->second : nullptr;
        }
        try {
            auto* pipeline = build_pipeline(base_key, translated, streams, formats,
                                            raster_key, mrt_masks, mrt_blend, replay);
            if (const uint32_t failures = pipeline_retry_.note_ok(pkey); failures != 0) {
                std::fprintf(stderr, "PIPELINE-RETRY ok vs=%08x ps=%08x after=%u\n",
                             std::get<0>(base_key), std::get<1>(base_key), failures);
            }
            return pipeline;
        } catch (const std::exception& error) {
            const uint64_t pause = pipeline_retry_.note_fail(pkey, shader_async::steady_ms());
            std::fprintf(stderr, "PIPELINE-RETRY failed vs=%08x ps=%08x next_ms=%llu: %s\n",
                         std::get<0>(base_key), std::get<1>(base_key),
                         static_cast<unsigned long long>(pause), error.what());
            return nullptr;
        }
    }

    // A draw is dropped (no pipeline yet). The depth/stencil clear it carried as
    // its load action must not go with it (NWIIU_SKIP_KEEPS_CLEAR=1).
    void note_skipped_draw(const Raster* raster) {
        if (raster == nullptr || !raster->clear.pending()) {
            return;
        }
        const bool keep = skip_keeps_clear_on();
        if (++skipped_clears_ <= 16) {
            std::fprintf(stderr, "DRAW-SKIP-CLEAR n=%u swap=%u depth=%d stencil=%d kept=%d\n",
                         skipped_clears_, stage_swap_, raster->clear.depth ? 1 : 0,
                         raster->clear.stencil ? 1 : 0, keep ? 1 : 0);
        }
        if (keep) {
            clear_depth(raster->depth, raster->clear);
        }
    }

    SDL_GPUGraphicsPipeline* build_pipeline(
        const std::tuple<uint32_t, uint32_t, uint32_t>& base_key,
        const LatteTranslation& translated,
        std::span<const VertexStream> streams,
        std::span<const HostFormat> formats, uint64_t raster_key,
        uint32_t mrt_masks = 0,
        const std::array<uint32_t, 7>& mrt_blend = {},
        const shcache::PipelineRecord* replay = nullptr) {
        framecost::Scope pipe_cost(framecost::Pipeline);
        const uint64_t format_pack =
            host_format_pack(formats.data(), formats.size());
        const PipelineKey pkey{std::get<0>(base_key), std::get<1>(base_key),
                               std::get<2>(base_key), format_pack, raster_key,
                               mrt_masks, mrt_blend};
        const auto& key = base_key;
        {
            std::lock_guard lock(pipelines_mutex_);
            if (const auto found = pipelines_.find(pkey);
                found != pipelines_.end()) {
                note_pipeline_use(pkey);
                return found->second;
            }
        }
        // The background tail of the tiered prewarm may be about to build exactly this pipeline:
        // wait for it (compile card) instead of compiling on demand, then look again.
        if (auto* tail_cache = shcache::ShaderCache::instance();
            tail_cache != nullptr && tail_cache->hold_for_prewarm_tail()) {
            std::lock_guard lock(pipelines_mutex_);
            if (const auto found = pipelines_.find(pkey); found != pipelines_.end()) {
                note_pipeline_use(pkey);
                return found->second;
            }
        }
        // plantfix NWIIU_PIPELINE_KEY_LOG=1: name the key field of each new live variant (diagnostics only).
        if (pipeline_key_log_on()) {
            note_pipeline_key(pkey, pkey_live_flag() || !progress::t_replay_thread);
        }
        // Miss: a live compile when this is the render thread (progress card /
        // stall counters); prewarm threads are excluded by t_replay_thread.
        progress::LiveScope live_compile(progress::LiveKind::pipeline);
        // NWIIU_SPIRV_LEASE=1 (Switch default): the translation's SPIR-V lives only while this pipeline builds.
        static const bool spirv_lease_on = [] {
            const char* v = std::getenv("NWIIU_SPIRV_LEASE");
            return v != nullptr && v[0] == '1';
        }();
        const spirvlease::Lease spirv_lease(
            translated,
            [](const std::array<uint64_t, 2>& k, LatteTranslation& out) {
                auto* cache = shcache::ShaderCache::instance();
                return cache != nullptr &&
                       cache->disk().load(shcache::ShaderKey{k[0], k[1]}, out) ==
                           shcache::ShaderDiskCache::Load::hit;
            },
            [](const std::array<uint64_t, 2>& k) {
                auto* cache = shcache::ShaderCache::instance();
                return cache != nullptr && cache->disk().has_translation(shcache::ShaderKey{k[0], k[1]});
            },
            spirv_lease_on);
        const bool metal = backend_ == msl::Backend::metal;
        const auto card_fragment = metal ? msl::color_splash_card_fragment(translated.fragment_spirv)
                                         : msl::ColorSplashCardFragment::none;
        const bool original_card_fragment = card_fragment != msl::ColorSplashCardFragment::none;
        const bool optimize_fragment = optimize_fragments_ && !original_card_fragment;
        // pm-silhouette narrowing (both backends): the injected
        // gl_FragDepth = FragCoord.z (NWIIU_DISCARD_FRAGDEPTH) stays only for
        // pipelines whose depth test is EQUAL/LEQUAL; elsewhere it is stripped
        // from the SPIR-V so the draw keeps early-Z (broad: 30 -> 20 fps).
        const auto raster_info = unpack_raster_key(raster_key);
        const bool has_depth_target = raster_info && raster_info->has_depth;
        const bool injected_depth =
            msl::fragdepth_is_fragcoord_z_only(translated.fragment_spirv);
        std::vector<uint32_t> stripped_fs;
        const std::vector<uint32_t>* fs_spirv = &translated.fragment_spirv;
        float fragdepth_bias = 0.0f;
        if (injected_depth) {
            static const bool need_write = [] {
                const char* v = std::getenv("NWIIU_FRAGDEPTH_NEED_WRITE");
                return v != nullptr && v[0] == '1';
            }();
            static const bool log_pipes = [] {
                const char* v = std::getenv("NWIIU_FRAGDEPTH_LOG");
                return v != nullptr && v[0] == '1';
            }();
            static const int color_mode = [] {
                const char* v = std::getenv("NWIIU_FRAGDEPTH_NEED_COLOR");
                return v == nullptr ? 0 : v[0] == '1' ? 1 : v[0] == '2' ? 2 : 0;
            }();
            bool color_write = !raster_info.has_value();  // no raster = default mask
            if (raster_info) {
                const size_t n = std::max<size_t>(formats.size(), 1);
                for (size_t i = 0; i < n && i < 8; ++i)
                    color_write = color_write ||
                                  packed_write_mask(mrt_masks, raster_info->color_mask,
                                                    static_cast<unsigned>(i)) != 0;
            }
            const bool keep = msl::keep_frag_depth(
                has_depth_target, true, has_depth_target && raster_info->depth_test,
                has_depth_target ? raster_info->depth_func : 0u,
                has_depth_target && raster_info->depth_write, need_write, color_write,
                color_mode);
            if (log_pipes) {
                std::fprintf(stderr,
                             "FRAGDEPTH-PIPE ps=%08x target=%d test=%d func=%u write=%d "
                             "color=%d keep=%d\n",
                             std::get<1>(base_key), has_depth_target ? 1 : 0,
                             has_depth_target && raster_info->depth_test ? 1 : 0,
                             has_depth_target ? unsigned(raster_info->depth_func) : 0u,
                             has_depth_target && raster_info->depth_write ? 1 : 0,
                             color_write ? 1 : 0, keep ? 1 : 0);
            }
            // NWIIU_FRAGDEPTH_BIAS=<c> (diagnostic arm, default off): instead of
            // the shader write, a kept pipeline gets a constant depth bias of c
            // (D32F units; -1 = one ulp nearer under LEQUAL) and keeps early-Z.
            static const float bias = [] {
                const char* v = std::getenv("NWIIU_FRAGDEPTH_BIAS");
                return v != nullptr ? static_cast<float>(std::atof(v)) : 0.0f;
            }();
            if (keep && bias != 0.0f) fragdepth_bias = bias;
            if (!keep || bias != 0.0f) {
                stripped_fs = msl::strip_injected_fragdepth(translated.fragment_spirv);
                fs_spirv = &stripped_fs;
            }
        }
        std::vector<uint32_t> folded_fs;
        if (latte_alpha_fold_enabled()) {  // every pipeline: no unspecialised constant
            const bool off = (raster_key >> 63) != 0 && (raster_key & kRasterKeyAlphaOff) != 0;
            folded_fs = msl::fold_alpha_test(*fs_spirv, !off, kLatteAlphaFoldSpecId);
            fs_spirv = &folded_fs;
        }
        // Preserve the existing injected-depth and alpha-test specialization
        // before optimization. Vertex position math remains untouched.
        std::filesystem::path msl_dir;
        if (metal) {
            if (auto* cache = shcache::ShaderCache::instance();
                cache != nullptr && !cache->read_only()) {
                msl_dir = cache->disk().dir();
            }
        }
        // csshaderlist S3: with NWIIU_SHADER_OPT_CACHE=1 the Metal path keys the
        // fragment MSL on the pre-optimizer SPIR-V and runs the optimizer only
        // on an MSL miss (fragment_msl filled here, the converter below skipped).
        const bool opt_cached = metal && optimize_fragment && !msl_dir.empty() &&
                                msl::opt_cache_enabled();
        std::string fragment_msl;
        if (opt_cached) {
            fragment_msl = msl::convert_cached_optimized(
                msl_dir, *fs_spirv, msl::Stage::fragment,
                static_cast<uint32_t>(translated.ps_sampler_slots.size()),
                has_depth_target, &spirvopt::optimize_fragment);
        }
        std::vector<uint32_t> optimized_fs;
        if (optimize_fragment && !opt_cached) {
            optimized_fs = spirvopt::optimize_fragment(*fs_spirv);
            fs_spirv = &optimized_fs;
        }
        std::string vertex_msl;
        std::optional<std::string> specialized_vs;
        if (metal) {
            const auto& dir = msl_dir;
            vertex_msl = msl::convert_cached(
                dir, translated.vertex_spirv, msl::Stage::vertex,
                static_cast<uint32_t>(translated.vs_sampler_slots.size()));
            // No depth attachment: Metal refuses a pipeline whose fragment
            // shader writes depth (a native Latte depth export too).
            if (!opt_cached) {
                fragment_msl = msl::convert_cached(
                    dir, *fs_spirv, msl::Stage::fragment,
                    static_cast<uint32_t>(translated.ps_sampler_slots.size()),
                    has_depth_target);
            }
            // NWIIU_MSL_OVERRIDE_DIR and NWIIU_MSL_SCALAR_REGS (+ the required list) match
            // the hash of the unsalted text; the NWIIU_METAL_COLD_SALT diag comment is added
            // below, after the static vertex specialization (which fingerprints the text too).
            // The exact-fingerprint vertex specialization runs BEFORE the generic scalar
            // rewrite (that rewrite changes the text, the fingerprint would no longer match).
            static const bool specialize_vertex =
                envparse::flag(std::getenv("NWIIU_MSL_STATIC_VS_REGS"));
            const auto vs_hash = std::get<0>(key);
            vertex_msl = msl::metal_vertex_text_passes_env(
                std::move(vertex_msl),
                specialize_vertex &&
                    (vs_hash == 0xe88edb54 || vs_hash == 0xca1e7d00 || vs_hash == 0xd43292a4),
                true, &specialized_vs);
            if (original_card_fragment) {
                if (auto override_source = msl::msl_override(fragment_msl)) {
                    fragment_msl = std::move(*override_source);
                }
            } else {
                fragment_msl = msl::metal_text_passes_env(std::move(fragment_msl), "ps", false);
            }
            // Late depth testing preserves the alpha-tested TV card face on Metal.
            // Write the incoming depth while keeping the existing comparison.
            if (card_fragment == msl::ColorSplashCardFragment::tv && has_depth_target &&
                raster_info->depth_test &&
                (raster_info->depth_func == 2 || raster_info->depth_func == 3)) {
                // The gray card face and its pre-pass can differ by a few depth
                // steps on Metal. Use the paper depth tolerance for LEQUAL.
                // EQUAL still needs the exact exported depth.
                fragment_msl = msl::with_incoming_fragment_depth(
                    std::move(fragment_msl), raster_info->depth_func == 3);
            } else if (injected_depth && has_depth_target && raster_info->depth_test &&
                       raster_info->depth_func == 3) {
                fragment_msl = msl::bias_paper_fragment_depth(std::move(fragment_msl));
            }
            // macshgen NWIIU_MSL_FRAG_PLAIN / NWIIU_MSL_FRAG_INLINE (default off): per-shader verified MSL text
            // passes, keyed by the hash of the text as it stands here (= the text SDL gets with the words off).
            const uint64_t shgen_hash = msl::msl_source_hash(fragment_msl);
            fragment_msl = msl::shgen::fragment_passes_env(std::move(fragment_msl), shgen_hash);
            // macvtx NWIIU_MSL_VERT_INLINE (default off, list only): same text pass on the vertex stage, keyed by the
            // hash of the vertex text as it stands here; the statically specialized VS has its own text and hash.
            const uint64_t shgen_vhash = msl::msl_source_hash(vertex_msl);  // hash first: the argument is moved
            vertex_msl = msl::shgen::vertex_passes_env(std::move(vertex_msl), shgen_vhash);
            if (specialized_vs) {
                const uint64_t shgen_shash = msl::msl_source_hash(*specialized_vs);
                *specialized_vs = msl::shgen::vertex_passes_env(std::move(*specialized_vs), shgen_shash);
            }
        }
        if (metal) {
            if (const char* salt = msl::cold_salt()) {  // diag: Metal compiler cache miss, last
                msl::apply_cold_salt(vertex_msl, salt);
                msl::apply_cold_salt(fragment_msl, salt);
                if (specialized_vs) msl::apply_cold_salt(*specialized_vs, salt);
            }
        }
        const SDL_GPUShaderCreateInfo vertex_info{
            metal ? vertex_msl.size()
                  : translated.vertex_spirv.size() * sizeof(uint32_t),
            metal ? reinterpret_cast<const uint8_t*>(vertex_msl.data())
                  : reinterpret_cast<const uint8_t*>(
                        translated.vertex_spirv.data()),
            metal ? msl::kEntryPoint : "main",
            metal ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV,
            SDL_GPU_SHADERSTAGE_VERTEX,
            static_cast<uint32_t>(translated.vs_sampler_slots.size()), 0, 0, 1,
            0};
        const SDL_GPUShaderCreateInfo fragment_info{
            metal ? fragment_msl.size()
                  : fs_spirv->size() * sizeof(uint32_t),
            metal ? reinterpret_cast<const uint8_t*>(fragment_msl.data())
                  : reinterpret_cast<const uint8_t*>(fs_spirv->data()),
            metal ? msl::kEntryPoint : "main",
            metal ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV,
            SDL_GPU_SHADERSTAGE_FRAGMENT,
            static_cast<uint32_t>(translated.ps_sampler_slots.size()),
            0, 0, 1, 0};
        // Live compilation can overlap the two independent Metal stages.
        // Journal replay already fans out and must not spawn nested workers.
        // Both sources and the device remain alive through get(). The default
        // async policy can defer execution if a worker cannot be started.
        static const bool parallel_metal =
            envparse::flag(std::getenv("NWIIU_METAL_PARALLEL_STAGES"));
        struct StageResult {
            SDL_GPUShader* shader;
            std::string error;
        };
        std::future<StageResult> pending_fragment;
        if (metal && parallel_metal && !progress::t_replay_thread &&
            !shader_async::on_worker_flag()) {
            pending_fragment = std::async([this, &fragment_info, caller = std::this_thread::get_id()] {
                // Deferred execution reuses the caller's SDL state. Only a
                // foreign worker owns the TLS it creates for this stage.
                struct Cleanup {
                    bool worker;
                    ~Cleanup() { if (worker) SDL_CleanupTLS(); }
                } cleanup{std::this_thread::get_id() != caller};
                auto* shader = SDL_CreateGPUShader(device_, &fragment_info);
                return StageResult{shader, shader ? "" : SDL_GetError()};
            });
        }
        SDL_GPUShader* vertex = nullptr;
        if (specialized_vs) {
            auto specialized_info = vertex_info;
            specialized_info.code = reinterpret_cast<const uint8_t*>(specialized_vs->data());
            specialized_info.code_size = specialized_vs->size();
            vertex = SDL_CreateGPUShader(device_, &specialized_info);
        }
        if (vertex == nullptr) vertex = SDL_CreateGPUShader(device_, &vertex_info);
        // Save the error before a serial or deferred call can overwrite it.
        const std::string vertex_error = vertex ? "" : SDL_GetError();
        // nxalphafold: alpha-off pipelines (raster bit 56 set under NWIIU_NX_ALPHA_FOLD) take the shim's `af`
        // DKSH variant of the SAME SPIR-V; the shim falls back to the plain DKSH when the variant is missing.
        const auto create_fragment = [&]() -> SDL_GPUShader* {
#if defined(NWIIU_NX_SHADER_VARIANT_API)
            if (!metal && nxaf::mode() != nxaf::Mode::off && (raster_key >> 63) != 0 &&
                (raster_key & kRasterKeyAlphaOff) != 0)
                return nx_gpu_create_shader_variant(device_, &fragment_info, "af");
#endif
            return SDL_CreateGPUShader(device_, &fragment_info);
        };
        const auto fragment_result = pending_fragment.valid() ? pending_fragment.get()
            : StageResult{create_fragment(), {}};
        auto* fragment = fragment_result.shader;
        if (vertex == nullptr || fragment == nullptr) {
            const std::string error = !vertex ? vertex_error :
                (fragment_result.error.empty() ? SDL_GetError() : fragment_result.error);
            if (vertex) SDL_ReleaseGPUShader(device_, vertex);
            if (fragment) SDL_ReleaseGPUShader(device_, fragment);
            throw std::runtime_error("SDL_CreateGPUShader: " + error);
        }
        std::vector<SDL_GPUVertexBufferDescription> descriptions;
        std::vector<SDL_GPUVertexAttribute> attributes;
        descriptions.reserve(streams.size());
        attributes.reserve(streams.size());
        for (uint32_t slot = 0; slot < streams.size(); ++slot) {
            descriptions.push_back({slot, streams[slot].pitch,
                                    SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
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
        const auto raster = unpack_raster_key(raster_key);
        // One blend description per colour target. mrt_blend[i-1] (pmfix3)
        // carries target i's own CB_BLENDi_CONTROL; 0 = target 0's state.
        const auto blend_for = [&](uint32_t legacy_word) {
            const bool blend_on = (legacy_word & 0x80000000u) != 0;
            const uint32_t c_src = legacy_word & 0x1F,
                           c_op = (legacy_word >> 5) & 7,
                           c_dst = (legacy_word >> 8) & 0x1F;
            const bool separate = ((legacy_word >> 29) & 1u) != 0;
            const uint32_t a_src = separate ? (legacy_word >> 16) & 0x1F : c_src,
                           a_op = separate ? (legacy_word >> 21) & 7 : c_op,
                           a_dst = separate ? (legacy_word >> 24) & 0x1F : c_dst;
            return std::tuple{latte_factor(c_src), latte_factor(c_dst),
                              latte_op(c_op),      latte_factor(a_src),
                              latte_factor(a_dst), latte_op(a_op), blend_on};
        };
        const uint32_t blend_word = std::get<2>(key);
        std::array<SDL_GPUColorTargetDescription, 8> color{};
        const uint32_t color_count = static_cast<uint32_t>(
            std::clamp<size_t>(formats.size(), 1, color.size()));
        for (uint32_t i = 0; i < color_count; ++i) {
            const auto [sc, dc, oc, sa, da, oa, on] = blend_for(
                i == 0 ? blend_word
                       : unpack_target_blend(mrt_blend[i - 1], blend_word));
            color[i] = SDL_GPUColorTargetDescription{
                sdl_format(formats.empty() ? HostFormat::rgba8 : formats[i]),
                {sc, dc, oc, sa, da, oa,
                 raster ? packed_write_mask(mrt_masks, raster->color_mask, i)
                        : uint8_t{0},
                 on,
                 raster.has_value(), 0, 0}};
        }
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.vertex_input_state = {descriptions.data(),
                                   static_cast<uint32_t>(descriptions.size()),
                                   attributes.data(),
                                   static_cast<uint32_t>(attributes.size())};
        // tphd-ingame NWIIU_PRIM_LINES: raster key bit 57 = line list.
        info.primitive_type = raster_key_lines(raster_key)
                                  ? SDL_GPU_PRIMITIVETYPE_LINELIST
                                  : SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        info.rasterizer_state.enable_depth_clip = true;
        info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        SDL_GPUTextureFormat depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        if (raster) {
            // NWIIU_RASTER_FLIP_FACE=1 flips winding if the Y convention of
            // the translated shaders turns out opposite to GX2's.
            static const bool flip_face = [] {
                const char* v = std::getenv("NWIIU_RASTER_FLIP_FACE");
                return v != nullptr && v[0] == '1';
            }();
            info.rasterizer_state.cull_mode =
                raster->cull == 1 ? SDL_GPU_CULLMODE_FRONT
                : raster->cull == 2 ? SDL_GPU_CULLMODE_BACK
                                    : SDL_GPU_CULLMODE_NONE;
            info.rasterizer_state.front_face =
                raster->front_cw != flip_face
                    ? SDL_GPU_FRONTFACE_CLOCKWISE
                    : SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
            // Latte clip space z in [-w,w] is remapped in the vertex shader;
            // geometry beyond the planes is clamped, not clipped (w<=0 is
            // still removed by the x/y planes).
            info.rasterizer_state.enable_depth_clip = false;
            {   // NWIIU_DEPTH_CLIP=1 (diagnostic): clip instead of clamp
                static const bool clip = [] {
                    const char* v = std::getenv("NWIIU_DEPTH_CLIP");
                    return v != nullptr && v[0] == '1';
                }();
                if (clip) info.rasterizer_state.enable_depth_clip = true;
            }
            if (raster->has_depth) {
                depth_format = depth_format_;
                const auto face = [](const StencilFace& f) {
                    SDL_GPUStencilOpState op{};
                    op.fail_op = static_cast<SDL_GPUStencilOp>(
                        sdl_stencil_op_value(f.fail));
                    op.pass_op = static_cast<SDL_GPUStencilOp>(
                        sdl_stencil_op_value(f.pass));
                    op.depth_fail_op = static_cast<SDL_GPUStencilOp>(
                        sdl_stencil_op_value(f.zfail));
                    op.compare_op = static_cast<SDL_GPUCompareOp>(
                        sdl_compare_op_value(f.func));
                    return op;
                };
                auto& ds = info.depth_stencil_state;
                uint8_t depth_func = raster->depth_func;
                {   // NWIIU_DEPTH_RELAX=1 diagnostic: EQUAL/LEQUAL -> ALWAYS
                    static const bool relax = [] {
                        const char* v = std::getenv("NWIIU_DEPTH_RELAX");
                        return v != nullptr && v[0] == '1';
                    }();
                    if (relax && (depth_func == 2 || depth_func == 3)) depth_func = 7;
                }
                ds.compare_op = static_cast<SDL_GPUCompareOp>(
                    sdl_compare_op_value(depth_func));
                ds.front_stencil_state = face(raster->front);
                ds.back_stencil_state = face(raster->back);
                ds.compare_mask = raster->stencil_compare_mask;
                ds.write_mask = raster->stencil_write_mask;
                ds.enable_depth_test = raster->depth_test;
                ds.enable_depth_write = raster->depth_write;
                ds.enable_stencil_test = raster->stencil_test;
                if (fragdepth_bias != 0.0f) {
                    info.rasterizer_state.enable_depth_bias = true;
                    info.rasterizer_state.depth_bias_constant_factor = fragdepth_bias;
                }
            }
        }
        // wwhd4 NWIIU_POLY_OFFSET: depth bias from the key's blend words 4..6
        if (poly_offset_enabled() && depth_format != SDL_GPU_TEXTUREFORMAT_INVALID &&
            !info.rasterizer_state.enable_depth_bias) {
            if (const auto bias = unpack_depth_bias(mrt_blend, color_count)) {
                info.rasterizer_state.enable_depth_bias = true;
                info.rasterizer_state.depth_bias_constant_factor = bias->constant;
                info.rasterizer_state.depth_bias_slope_factor = bias->slope;
                info.rasterizer_state.depth_bias_clamp = bias->clamp;
            }
        }
        info.target_info = {color.data(), color_count, depth_format,
                            depth_format != SDL_GPU_TEXTUREFORMAT_INVALID, 0,
                            0, 0};
        if (gpuenc::on()) {  // csgpu NWIIU_GPU_ENC: "vs/ps" tag for the Metal pipeline
            char tag[24];
            std::snprintf(tag, sizeof tag, "%08x/%08x", std::get<0>(key), std::get<1>(key));
            gpuenc::thread_pipe_tag() = tag;
        }
        // NWIIU_PIPELINE_FAIL_TEST=<n> (diagnostic): every n-th build is refused
        static drawskip::FailTest fail_test(static_cast<uint32_t>(
            envparse::count_at_least(std::getenv("NWIIU_PIPELINE_FAIL_TEST"), 1, 0)));
        const bool refuse = fail_test.hit();
        auto* pipeline = refuse ? nullptr : SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (refuse) SDL_SetError("NWIIU_PIPELINE_FAIL_TEST");
        if (gpuenc::on()) gpuenc::thread_pipe_tag().clear();
        SDL_ReleaseGPUShader(device_, vertex);
        SDL_ReleaseGPUShader(device_, fragment);
        if (pipeline == nullptr) {
            fail("SDL_CreateGPUGraphicsPipeline");
        }
        SDL_GPUGraphicsPipeline* result = pipeline;
        {
            std::lock_guard lock(pipelines_mutex_);
            const auto inserted = pipelines_.emplace(pkey, pipeline);
            if (!inserted.second) {  // prewarm and the draw raced: keep the first
                result = inserted.first->second;
            }
        }
        if (result != pipeline) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        note_pipeline_use(pkey);
        if (progress::log_live(live_compile.elapsed_ms()) &&
            !progress::t_replay_thread) {
            framelog::print("SHADER-LIVE pipeline %08x%08x blend=%08x ms=%llu "
                         "fmt=%016llx raster=%016llx\n",
                         std::get<1>(key), std::get<0>(key), std::get<2>(key),
                         static_cast<unsigned long long>(live_compile.elapsed_ms()),
                         static_cast<unsigned long long>(format_pack),
                         static_cast<unsigned long long>(raster_key));
        }
        if (auto* cache = shcache::ShaderCache::instance(); cache != nullptr) {
            std::vector<shcache::StreamDesc> descs;
            descs.reserve(streams.size());
            for (const auto& stream : streams) {
                descs.push_back({stream.location,
                                 static_cast<uint32_t>(stream.format),
                                 stream.pitch});
            }
            // pmprep: the extended journal carries format pack + raster word,
            // so every pipeline is journalled (legacy ones as zero words).
            // Journal the source identity on replay. Recording host placeholders
            // as fresh variants would duplicate list records on the next launch.
            cache->note_pipeline_ext(
                translated,
                (static_cast<uint64_t>(std::get<1>(key)) << 32) |
                    std::get<0>(key),
                std::get<2>(key), descs, replay ? replay->format_pack : format_pack,
                raster_key, mrt_masks, replay ? replay->mrt_blend : mrt_blend);
        }
        return result;
    }

    // Immutable per device: prewarm/render workers use the same variant and
    // cannot alias optimized and original entries in this device's PSO map.
    const bool optimize_fragments_;
    msl::Backend backend_{msl::Backend::vulkan};
    std::unordered_map<uint64_t, SDL_GPUComputePipeline*> so_pipelines_;
    SDL_GPUBuffer* so_in_{};
    SDL_GPUBuffer* so_out_{};
    uint32_t so_in_cap_{};
    uint32_t so_out_cap_{};
    // yoshidraw2 NWIIU_SO_GPU state (see so_gpu_add).
    struct SoGpuJob {
        uint64_t key{};
        const std::vector<uint32_t>* spirv{};
        std::vector<uint32_t> uniforms;
        std::array<uint32_t, 12> params{};
        uint32_t rebased_mask{};  // params[4 + b] holding a batch-absolute base
        std::vector<uint8_t> input;
        uint32_t vertices{};
        uint32_t out_base{}, out_dwords{};
        // NWIIU_SO_GPU chain: inputs gathered on the GPU from earlier jobs'
        // records (batch-absolute src, dst = dwords of this job's input buffer)
        std::vector<sobatch::Gather> chain;
    };
    struct SoGpuGather { sobatch::Gather g; std::shared_ptr<SDL_GPUBuffer> dst; };
    struct SoGpuSeg {
        std::shared_ptr<SDL_GPUBuffer> out;
        uint32_t base{}, dwords{};
        std::vector<std::shared_ptr<SDL_GPUBuffer>> inputs;
    };
    struct SoGpuPooled {
        std::shared_ptr<SDL_GPUBuffer> buf;
        uint32_t cap{};
        SDL_GPUBufferUsageFlags usage{};
        bool idle{};
    };
    std::vector<SoGpuJob> sog_jobs_;
    std::vector<SoGpuGather> sog_gathers_;
    std::vector<SoGpuSeg> sog_segs_;
    std::vector<SoGpuPooled> sog_pool_;
    std::shared_ptr<SDL_GPUBuffer> sog_dst_;
    uint32_t sog_dst_used_{}, sog_dst_cap_{};
    SDL_GPUTransferBuffer* sog_up_{};
    SDL_GPUTransferBuffer* sog_down_{};
    uint32_t sog_up_cap_{}, sog_down_cap_{};
    SDL_GPUComputePipeline* sog_gather_pipe_{};
    SoGpuStats sog_stats_;

    std::shared_ptr<SDL_GPUBuffer> so_take(uint32_t size, SDL_GPUBufferUsageFlags usage, uint32_t& cap) {
        for (auto& e : sog_pool_) {
            if (e.idle && e.usage == usage && e.cap >= size && e.buf.use_count() == 1) {
                e.idle = false;
                cap = e.cap;
                return e.buf;
            }
        }
        if (sog_pool_.size() >= 96) {  // drop idle extras (released once unused)
            std::erase_if(sog_pool_, [](const SoGpuPooled& e) { return e.idle && e.buf.use_count() == 1; });
        }
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = usage;
        bi.size = std::max<uint32_t>(size, 4096u);
        auto* raw = SDL_CreateGPUBuffer(device_, &bi);
        if (raw == nullptr) fail("SDL_CreateGPUBuffer stream-out gpu");
        std::shared_ptr<SDL_GPUBuffer> buf(raw, [dev = device_](SDL_GPUBuffer* b) { SDL_ReleaseGPUBuffer(dev, b); });
        sog_pool_.push_back({buf, bi.size, usage, false});
        cap = bi.size;
        return buf;
    }
    SDL_GPUComputePipeline* so_gather_pipeline() {
        if (sog_gather_pipe_ != nullptr) return sog_gather_pipe_;
        const auto& spirv = latte_so_gather_spirv();
        const bool metal = backend_ == msl::Backend::metal;
        std::string text;
        if (metal) text = msl::spirv_to_msl(spirv, msl::Stage::compute, 0);
        SDL_GPUComputePipelineCreateInfo info{};
        info.code_size = metal ? text.size() : spirv.size() * sizeof(uint32_t);
        info.code = metal ? reinterpret_cast<const uint8_t*>(text.data())
                          : reinterpret_cast<const uint8_t*>(spirv.data());
        info.entrypoint = metal ? msl::kEntryPoint : "main";
        info.format = metal ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV;
        info.num_readonly_storage_buffers = 1;
        info.num_readwrite_storage_buffers = 1;
        // 2 like the stream-out kernels: msl::spirv_to_msl numbers compute
        // buffers as [[buffer(0..1)]] uniforms (set 2), then set 0, then set 1.
        // With 1 the Metal kernel read its source from the destination and
        // wrote nowhere (Metal validation: missing buffer binding 3).
        info.num_uniform_buffers = 2;
        info.threadcount_x = kLatteSoGatherGroup;
        info.threadcount_y = 1;
        info.threadcount_z = 1;
        sog_gather_pipe_ = SDL_CreateGPUComputePipeline(device_, &info);
        if (sog_gather_pipe_ == nullptr)
            throw std::runtime_error(std::string("SDL_CreateGPUComputePipeline gather: ") + SDL_GetError());
        return sog_gather_pipe_;
    }
    // Encodes the queued jobs (one segment: own output buffer, the batch
    // range [base, base + dwords)) and then the queued gathers.
    void encode_so_gpu(SDL_GPUCommandBuffer* command) {
        if (!sog_jobs_.empty()) {
            SoGpuSeg seg;
            seg.base = sog_jobs_.front().out_base;
            const auto& last = sog_jobs_.back();
            seg.dwords = last.out_base + last.out_dwords - seg.base;
            uint32_t cap = 0;
            seg.out = so_take(std::max<uint32_t>(16u, seg.dwords * 4u),
                              SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE, cap);
            std::vector<uint32_t> in_off(sog_jobs_.size()), in_len(sog_jobs_.size());
            uint64_t total = 0;
            for (size_t i = 0; i < sog_jobs_.size(); ++i) {
                in_off[i] = static_cast<uint32_t>(total);
                in_len[i] = std::max<uint32_t>(16u, static_cast<uint32_t>(sog_jobs_[i].input.size()));
                total += (uint64_t{in_len[i]} + 255u) & ~uint64_t{255u};
                const SDL_GPUBufferUsageFlags in_usage =
                    sog_jobs_[i].chain.empty()
                        ? SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ
                        : (SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE);
                seg.inputs.push_back(so_take(in_len[i], in_usage, cap));
            }
            if (sog_up_ == nullptr || sog_up_cap_ < total) {
                if (sog_up_ != nullptr) SDL_ReleaseGPUTransferBuffer(device_, sog_up_);
                sog_up_cap_ = static_cast<uint32_t>(std::max<uint64_t>(total + total / 2, 256u * 1024u));
                SDL_GPUTransferBufferCreateInfo ti{};
                ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
                ti.size = sog_up_cap_;
                sog_up_ = SDL_CreateGPUTransferBuffer(device_, &ti);
                if (sog_up_ == nullptr) fail("SDL_CreateGPUTransferBuffer stream-out gpu");
            }
            // cycle: an earlier segment's upload may still be in flight (no wait since)
            auto* mapped = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, sog_up_, true));
            if (mapped == nullptr) fail("SDL_MapGPUTransferBuffer stream-out gpu");
            for (size_t i = 0; i < sog_jobs_.size(); ++i) {
                std::memset(mapped + in_off[i], 0, in_len[i]);
                if (!sog_jobs_[i].input.empty())
                    std::memcpy(mapped + in_off[i], sog_jobs_[i].input.data(), sog_jobs_[i].input.size());
            }
            SDL_UnmapGPUTransferBuffer(device_, sog_up_);
            auto* copy = SDL_BeginGPUCopyPass(command);
            for (size_t i = 0; i < sog_jobs_.size(); ++i) {
                const SDL_GPUTransferBufferLocation from{sog_up_, in_off[i]};
                const SDL_GPUBufferRegion to{seg.inputs[i].get(), 0, in_len[i]};
                SDL_UploadToGPUBuffer(copy, &from, &to, false);
            }
            SDL_EndGPUCopyPass(copy);
            const SDL_GPUStorageBufferReadWriteBinding rw{seg.out.get(), false, 0, 0, 0};
            SDL_GPUComputePass* pass = nullptr;
            for (size_t i = 0; i < sog_jobs_.size(); ++i) {
                auto& job = sog_jobs_[i];
                if (!job.chain.empty()) {
                    // chained inputs: gather from the producers' records (this
                    // segment's out, earlier in this command buffer, or an
                    // earlier segment) into this job's input buffer. A pass
                    // boundary orders it after the producers' dispatches.
                    if (pass != nullptr) { SDL_EndGPUComputePass(pass); pass = nullptr; }
                    const SDL_GPUStorageBufferReadWriteBinding rwi{seg.inputs[i].get(), false, 0, 0, 0};
                    auto* gpass = SDL_BeginGPUComputePass(command, nullptr, 0, &rwi, 1);
                    SDL_BindGPUComputePipeline(gpass, so_gather_pipeline());
                    for (const auto& g : job.chain) {
                        SDL_GPUBuffer* src = nullptr;
                        uint32_t src_base = 0;
                        if (g.src_dword >= seg.base && g.src_dword < seg.base + seg.dwords) {
                            src = seg.out.get();
                            src_base = seg.base;
                        } else {
                            for (const auto& s : sog_segs_)
                                if (g.src_dword >= s.base && g.src_dword < s.base + s.dwords) {
                                    src = s.out.get();
                                    src_base = s.base;
                                }
                        }
                        if (src == nullptr) throw std::runtime_error("stream-out chain source not encoded");
                        SDL_BindGPUComputeStorageBuffers(gpass, 0, &src, 1);
                        const std::array<uint32_t, 8> u{g.count, g.valid, g.src_dword - src_base, g.stride_dw,
                                                        g.comps, g.dst_dword, g.endian, g.dst_stride_dw};
                        SDL_PushGPUComputeUniformData(command, 0, u.data(), static_cast<uint32_t>(sizeof u));
                        SDL_DispatchGPUCompute(gpass, (g.count + kLatteSoGatherGroup - 1) / kLatteSoGatherGroup, 1, 1);
                        ++sog_stats_.chain_gathers;
                    }
                    SDL_EndGPUComputePass(gpass);
                    ++sog_stats_.chained;
                }
                if (pass == nullptr) pass = SDL_BeginGPUComputePass(command, nullptr, 0, &rw, 1);
                auto params = job.params;
                for (uint32_t b = 0; b < 4; ++b)
                    if ((job.rebased_mask & (1u << b)) != 0) params[4 + b] -= seg.base;
                SDL_BindGPUComputePipeline(pass, so_pipeline(job.key, *job.spirv));
                SDL_GPUBuffer* in = seg.inputs[i].get();
                SDL_BindGPUComputeStorageBuffers(pass, 0, &in, 1);
                SDL_PushGPUComputeUniformData(command, 0, job.uniforms.data(),
                                              static_cast<uint32_t>(job.uniforms.size() * 4u));
                SDL_PushGPUComputeUniformData(command, 1, params.data(), static_cast<uint32_t>(sizeof params));
                SDL_DispatchGPUCompute(pass, (job.vertices + kLatteStreamOutGroup - 1) / kLatteStreamOutGroup, 1, 1);
            }
            if (pass != nullptr) SDL_EndGPUComputePass(pass);
            sog_segs_.push_back(std::move(seg));
            sog_jobs_.clear();
            ++sog_stats_.segments;
        }
        if (sog_gathers_.empty()) return;
        auto* pipe = so_gather_pipeline();
        size_t i = 0;
        while (i < sog_gathers_.size()) {
            SDL_GPUBuffer* dst = sog_gathers_[i].dst.get();
            const SDL_GPUStorageBufferReadWriteBinding rw{dst, false, 0, 0, 0};
            auto* pass = SDL_BeginGPUComputePass(command, nullptr, 0, &rw, 1);
            SDL_BindGPUComputePipeline(pass, pipe);
            for (; i < sog_gathers_.size() && sog_gathers_[i].dst.get() == dst; ++i) {
                const auto& g = sog_gathers_[i].g;
                const SoGpuSeg* seg = nullptr;
                for (const auto& s : sog_segs_)
                    if (g.src_dword >= s.base && g.src_dword < s.base + s.dwords) seg = &s;
                if (seg == nullptr) throw std::runtime_error("stream-out gather source not encoded");
                SDL_GPUBuffer* src = seg->out.get();
                SDL_BindGPUComputeStorageBuffers(pass, 0, &src, 1);
                const std::array<uint32_t, 8> u{g.count, g.valid, g.src_dword - seg->base, g.stride_dw,
                                                g.comps, g.dst_dword, g.endian, g.dst_stride_dw};
                SDL_PushGPUComputeUniformData(command, 0, u.data(), static_cast<uint32_t>(sizeof u));
                SDL_DispatchGPUCompute(pass, (g.count + kLatteSoGatherGroup - 1) / kLatteSoGatherGroup, 1, 1);
                ++sog_stats_.gathers;
            }
            SDL_EndGPUComputePass(pass);
        }
        sog_gathers_.clear();
    }
    // ---- macyoshi-gsbatch state (gs_gpu_prepare) ----
    struct GsGpuSlot {
        std::shared_ptr<SDL_GPUBuffer> in, out, planes;
        uint32_t in_cap{}, out_cap{}, planes_cap{};
    };
    struct GsGpuJob {
        sobatch::Job job;
        std::vector<sobatch::Gather> copies;
        uint32_t in_len{};
        size_t slot{};
        std::shared_ptr<SDL_GPUBuffer> in, out, planes;  // the slot's buffers when prepared (a grow replaces them)
    };
    struct GsGpuPending {
        GsGpuJob job;
        uint32_t offset{};
        const std::vector<uint32_t>* tag{};
    };
    std::vector<GsGpuSlot> gsg_slots_;
    std::vector<GsGpuJob> gsg_jobs_;
    GsGpuPending gsg_pending_;
    std::vector<std::shared_ptr<SDL_GPUBuffer>> gsg_holds_;  // index buffers of the batch's recorded draws
    SDL_GPUTransferBuffer* gsg_up_{};
    uint32_t gsg_up_cap_{};
    GsGpuStats gsg_stats_;

    // stream_draw: the draw the pending GS job was prepared for (same index span) joins the batch with it.
    bool take_gs_index(stream::DrawRec& rec, std::span<const uint32_t> indices) {
        if (gsg_pending_.tag == nullptr || indices.data() != gsg_pending_.tag->data() ||
            indices.size() != gsg_pending_.tag->size())
            return false;
        rec.index_buffer = gsg_pending_.job.out.get();
        rec.index_offset = gsg_pending_.offset;
        gsg_holds_.push_back(gsg_pending_.job.out);
        gsg_jobs_.push_back(std::move(gsg_pending_.job));
        gsg_pending_ = {};
        ++gsg_stats_.queued;
        return true;
    }

    // The batch's GS jobs into `command`, ahead of the draws that bind their output.
    void encode_gs_gpu(SDL_GPUCommandBuffer* command) {
        if (gsg_jobs_.empty()) return;
        ++gsg_stats_.flushes;
        gsg_stats_.max_jobs = std::max<uint64_t>(gsg_stats_.max_jobs, gsg_jobs_.size());
        std::vector<uint32_t> in_off(gsg_jobs_.size());
        uint64_t total = 0;
        for (size_t i = 0; i < gsg_jobs_.size(); ++i) {
            in_off[i] = static_cast<uint32_t>(total);
            total += (uint64_t{gsg_jobs_[i].in_len} + 255u) & ~uint64_t{255u};
        }
        if (gsg_up_ == nullptr || gsg_up_cap_ < total) {
            if (gsg_up_ != nullptr) SDL_ReleaseGPUTransferBuffer(device_, gsg_up_);
            gsg_up_cap_ = static_cast<uint32_t>(std::max<uint64_t>(total + total / 2, 256u * 1024u));
            SDL_GPUTransferBufferCreateInfo ti{};
            ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            ti.size = gsg_up_cap_;
            gsg_up_ = SDL_CreateGPUTransferBuffer(device_, &ti);
            if (gsg_up_ == nullptr) fail("SDL_CreateGPUTransferBuffer GS batch");
        }
        // cycle: the previous batch's upload may still be in flight
        auto* mapped = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, gsg_up_, true));
        if (mapped == nullptr) fail("SDL_MapGPUTransferBuffer GS batch");
        for (size_t i = 0; i < gsg_jobs_.size(); ++i) {
            const auto& j = gsg_jobs_[i];
            std::memset(mapped + in_off[i], 0, j.in_len);
            if (!j.job.input.empty()) std::memcpy(mapped + in_off[i], j.job.input.data(), j.job.input.size());
        }
        SDL_UnmapGPUTransferBuffer(device_, gsg_up_);
        auto* copy = SDL_BeginGPUCopyPass(command);
        for (size_t i = 0; i < gsg_jobs_.size(); ++i) {
            const SDL_GPUTransferBufferLocation from{gsg_up_, in_off[i]};
            const SDL_GPUBufferRegion to{gsg_jobs_[i].in.get(), 0, gsg_jobs_[i].in_len};
            SDL_UploadToGPUBuffer(copy, &from, &to, true);
        }
        SDL_EndGPUCopyPass(copy);
        SDL_GPUComputePipeline* gather = so_gather_pipeline();
        for (auto& j : gsg_jobs_) {
            // the kernel: records + triangle list into the job's out (a fresh backing if an earlier batch's is busy)
            const SDL_GPUStorageBufferReadWriteBinding rw{j.out.get(), true, 0, 0, 0};
            auto* pass = SDL_BeginGPUComputePass(command, nullptr, 0, &rw, 1);
            SDL_BindGPUComputePipeline(pass, so_pipeline_on(device_, so_main_.pipelines, j.job.key, *j.job.spirv));
            SDL_GPUBuffer* in = j.in.get();
            SDL_BindGPUComputeStorageBuffers(pass, 0, &in, 1);
            SDL_PushGPUComputeUniformData(command, 0, j.job.uniforms.data(),
                                          static_cast<uint32_t>(j.job.uniforms.size() * 4u));
            SDL_PushGPUComputeUniformData(command, 1, j.job.params.data(), static_cast<uint32_t>(sizeof j.job.params));
            SDL_DispatchGPUCompute(pass, (j.job.vertices + kLatteStreamOutGroup - 1) / kLatteStreamOutGroup, 1, 1);
            SDL_EndGPUComputePass(pass);
            // the split: records -> float4 planes (the pass boundary orders it after the kernel)
            const SDL_GPUStorageBufferReadWriteBinding rwp{j.planes.get(), true, 0, 0, 0};
            auto* gpass = SDL_BeginGPUComputePass(command, nullptr, 0, &rwp, 1);
            SDL_BindGPUComputePipeline(gpass, gather);
            SDL_GPUBuffer* src = j.out.get();
            SDL_BindGPUComputeStorageBuffers(gpass, 0, &src, 1);
            for (const auto& g : j.copies) {
                const std::array<uint32_t, 8> u{g.count, g.valid, g.src_dword, g.stride_dw,
                                                g.comps, g.dst_dword, g.endian, g.dst_stride_dw};
                SDL_PushGPUComputeUniformData(command, 0, u.data(), static_cast<uint32_t>(sizeof u));
                SDL_DispatchGPUCompute(gpass, (g.count + kLatteSoGatherGroup - 1) / kLatteSoGatherGroup, 1, 1);
            }
            SDL_EndGPUComputePass(gpass);
            ++gsg_stats_.encoded;
        }
        gsg_jobs_.clear();
    }

    // yoshidraw SO batch resources, per device (main, or the own-queue device).
    struct SoRes {
        SDL_GPUDevice* device{};
        std::unordered_map<uint64_t, SDL_GPUComputePipeline*> pipelines;
        std::vector<std::pair<SDL_GPUBuffer*, uint32_t>> in_pool;
        SDL_GPUBuffer* out{};
        uint32_t out_cap{};
        SDL_GPUTransferBuffer* up{};
        SDL_GPUTransferBuffer* down{};
        uint32_t up_cap{};
        uint32_t down_cap{};
        void release(bool destroy_device) {
            if (device == nullptr) return;
            for (auto& [k, p] : pipelines) SDL_ReleaseGPUComputePipeline(device, p);
            for (auto& [b, c] : in_pool)
                if (b != nullptr) SDL_ReleaseGPUBuffer(device, b);
            if (out != nullptr) SDL_ReleaseGPUBuffer(device, out);
            if (up != nullptr) SDL_ReleaseGPUTransferBuffer(device, up);
            if (down != nullptr) SDL_ReleaseGPUTransferBuffer(device, down);
            *this = SoRes{device};
            if (destroy_device) {
                SDL_DestroyGPUDevice(device);
                device = nullptr;
            }
        }
    };
    SoRes so_main_;
    SoRes so_own_;
    SoRes& so_own_res() {
        if (so_own_.device == nullptr) {
            const bool metal = backend_ == msl::Backend::metal;
            so_own_.device = SDL_CreateGPUDevice(metal ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV,
                                                 false, metal ? "metal" : "vulkan");
            if (so_own_.device == nullptr) fail("SDL_CreateGPUDevice stream-out queue");
            std::fprintf(stderr, "SO-BATCH own-queue device driver=%s\n",
                         SDL_GetGPUDeviceDriver(so_own_.device));
        }
        return so_own_;
    }
    SDL_GPUDevice* device_{};
    void* metal_device_{};
    void* metal_queue_{};
    void* (*metal_texture_fn_)(SDL_GPUTexture*){};
    SDL_GPUSampler* sampler_{};
    std::mutex pipelines_mutex_;  // prewarm workers insert concurrently
    pipeuse::UseLog pipeline_use_;  // zlists4: NWIIU_PIPELINE_USE_LOG
    // (PipelineKey: public, above) emplace only, never erased or replaced while the device lives (nxdrawpkt slot 4)
    std::map<PipelineKey, SDL_GPUGraphicsPipeline*, KeyLess> pipelines_;
    drawskip::PipelineRetry<PipelineKey> pipeline_retry_;  // NWIIU_PIPELINE_RETRY
    uint32_t skipped_clears_{};  // dropped draws that carried a depth clear
    std::mutex sampler_mutex_;
    std::array<uint8_t, 32> bc_support_{};  // cscemu: 0 unknown, 1 yes, 2 no
    uint8_t depth_array_support_{};  // wwhd4: 0 unknown, 1 yes, 2 no
    std::map<uint64_t, SDL_GPUSampler*> samplers_;
    SDL_GPUTextureFormat depth_format_{SDL_GPU_TEXTUREFORMAT_INVALID};
};

} // namespace nwii::runtime

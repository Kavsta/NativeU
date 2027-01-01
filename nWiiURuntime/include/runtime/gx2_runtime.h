#pragma once
#include "runtime/state_archive.h"
#include <algorithm>
#include <array>
#include <atomic>
#include "runtime/gx2_stream_out.h"
#include "runtime/gx2_list_data.h"
#include "runtime/rbr_profile.h"
#include "runtime/dl_fastlane.h"  // nxcapdiet
#include "runtime/draw_packet.h"
#include "runtime/special_state.h"
#include "runtime/env_cache.h"
#include "runtime/env_parse.h"
#include "runtime/gx2_visibility.h"
#include "runtime/gx2_aperture_fast.h"
#include "runtime/swap_pacer.h"
#include "runtime/frame_target.h"
#include "runtime/display_list_arena.h"
#include "runtime/executor.h"
#include "runtime/hot_imports.h"
#include "runtime/gx2_sampler_value.h"
#include "runtime/gx2_vs_sampler.h"  // macyoshi-sponge NWIIU_VS_SAMPLER
#include "runtime/mem_ungated.h"
#include "runtime/dl_same.h"  // yoshiwaits NWIIU_NX_DL_SAME
#include <cstddef>
#include <functional>
#include <memory>
#include <map>

#include <span>
#include <vector>
#include <utility>
#include <cstdint>
#include <cstdlib>

namespace nwii::runtime {
namespace listxfer { struct Memo; }  // nxdlxfer (runtime/gx2_list_xfer.h)
class CafeRuntime;
class ExecutionImage;
class GuestMemory;
class Machine;

enum class Gx2Opcode : uint16_t {
    load_context = 1,
};

template <std::size_t Count> struct Gx2ScalarState {
    bool valid{};
    std::array<uint32_t, Count> args{};

    bool operator==(const Gx2ScalarState&) const = default;
};

struct Gx2ScanBufferState {
    bool valid{};
    uint32_t address{};
    uint32_t size{};
    uint32_t mode{};
    uint32_t format{};
    uint32_t buffering{};
    uint32_t width{};
    uint32_t height{};
    uint32_t pitch{};

    bool operator==(const Gx2ScanBufferState&) const = default;
};

struct Gx2AttribBufferState {
    bool valid{};
    uint32_t address{};
    uint32_t size{};
    uint32_t stride{};

    bool operator==(const Gx2AttribBufferState&) const = default;
};
struct Gx2UniformBlockState {
    bool valid{};
    uint32_t address{};
    uint32_t size{};

    bool operator==(const Gx2UniformBlockState&) const = default;
};


struct Gx2DrawState {
    bool valid{};
    bool indexed{};
    uint32_t mode{};
    uint32_t count{};
    uint32_t index_type{};
    uint32_t indices{};
    uint32_t offset{};
    uint32_t instances{};
    uint32_t base_instance{};

    bool operator==(const Gx2DrawState&) const = default;
};

struct Gx2DisplayListState {
    uint32_t address{};
    uint32_t capacity{};
    uint32_t size{};
    bool profiling{};

    bool operator==(const Gx2DisplayListState&) const = default;
};

struct Gx2DisplayListContext {
    bool active{};
    uint32_t address{};
    uint32_t capacity{};
    uint32_t size{};
    bool profiling{};
    std::array<Gx2DisplayListState, 4> stack{};
    uint32_t depth{};

    bool operator==(const Gx2DisplayListContext&) const = default;
};

struct Gx2InvalidateState {
    bool valid{};
    uint32_t count{};
    uint32_t mode{};
    uint32_t buffer{};
    uint32_t size{};
    uint32_t aligned_size{};

    bool operator==(const Gx2InvalidateState&) const = default;
};

struct Gx2InvalidateRecord {
    uint32_t mode{};
    uint32_t buffer{};
    uint32_t size{};
    bool operator==(const Gx2InvalidateRecord&) const = default;
};

// csrender stage 2b: a GX2 descriptor (GX2Surface / colour / depth buffer)
// copied by value when a surface request is queued, so a request executed
// later does not read a guest stack temporary that has changed since.
struct Gx2DescriptorCopy {
    static constexpr uint32_t kMaxBytes = 0xB0;  // >= depth buffer (0xAC)
    uint32_t address{};
    uint32_t size{};  // 0 = none
    std::array<uint8_t, kMaxBytes> bytes{};
    bool operator==(const Gx2DescriptorCopy&) const = default;
    bool covers(uint32_t at, uint32_t count) const {
        return size != 0 && at >= address &&
               uint64_t{at} + count <= uint64_t{address} + size;
    }
    uint32_t be32(uint32_t at) const {  // caller checked covers(at, 4)
        const uint8_t* p = bytes.data() + (at - address);
        return uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 |
               uint32_t{p[2]} << 8 | p[3];
    }
};
// The same temporary may be reused to bind different slots. Share tables
// between copies of the draw state until a later bind changes one slot.
class Gx2TextureBindings {
    using Table = std::array<Gx2DescriptorCopy, 32>;
    std::shared_ptr<Table> table_;
public:
    const Gx2DescriptorCopy* get(size_t slot, uint32_t address) const {
        if (!table_ || !address || slot >= table_->size()) return nullptr;
        const auto& item = (*table_)[slot];
        return item.address == address && item.size ? &item : nullptr;
    }
    void set(size_t slot, const Gx2DescriptorCopy& value) {
        if (!table_) table_ = std::make_shared<Table>();
        else if (table_.use_count() > 1) table_ = std::make_shared<Table>(*table_);
        table_->at(slot) = value;
    }
    // nxrbr0 state hash (gx2_state_regions.h): the bound copies; null = nothing ever bound.
    const Table* table() const { return table_.get(); }
    // nustate (savestate.h).
    NWII_STATE_FIELDS(table_)
    bool operator==(const Gx2TextureBindings& other) const {
        return table_ == other.table_ ||
               (table_ && other.table_ && *table_ == *other.table_);
    }
};

// A draw owns both register banks by value. All writes go through set(), so
// bytes beyond the high-water marks are always zero, even on a reused ring
// slot. Extents include holes and do not depend on the currently bound shaders.
class Gx2UniformBanks {
public:
    using Bank = std::array<uint32_t, 1024>;
    const Bank& vertex() const { return vertex_; }
    const Bank& pixel() const { return pixel_; }
    bool vertex_valid() const { return vertex_end_ != 0; }
    // nxregspan: every word at or past these is zero.
    uint32_t vertex_words() const { return vertex_end_ ? vertex_end_ - 1u : 0u; }
    uint32_t pixel_words() const { return pixel_end_ ? pixel_end_ - 1u : 0u; }
    bool pixel_valid() const { return pixel_end_ != 0; }
    void set(bool vertex, GuestMemory& memory, uint32_t offset, uint32_t count,
             uint32_t data, uint32_t pc);

    Gx2UniformBanks() = default;
    Gx2UniformBanks(const Gx2UniformBanks&) = default;
    Gx2UniformBanks& operator=(const Gx2UniformBanks& src) {
        if (this == &src) return *this;
        static const bool compact = envparse::flag(
            NWII_CACHED_GETENV("NWIIU_GX2_COMPACT_UNIFORMS"));
        if (compact) {
            assign(vertex_, vertex_end_, src.vertex_, src.vertex_end_);
            assign(pixel_, pixel_end_, src.pixel_, src.pixel_end_);
        } else {
            vertex_ = src.vertex_;
            pixel_ = src.pixel_;
        }
        vertex_end_ = src.vertex_end_;
        pixel_end_ = src.pixel_end_;
        return *this;
    }
    // nustate (savestate.h).
    NWII_STATE_FIELDS(vertex_end_, pixel_end_, vertex_, pixel_)
    bool operator==(const Gx2UniformBanks& b) const {
        return vertex_valid() == b.vertex_valid() && pixel_valid() == b.pixel_valid() &&
               vertex_ == b.vertex_ && pixel_ == b.pixel_;
    }

private:
    // Zero means invalid. An empty write is valid and has encoded end 1.
    uint16_t vertex_end_{}, pixel_end_{};
    Bank vertex_{}, pixel_{};
    static void assign(Bank& dst, unsigned old_end, const Bank& src, unsigned end) {
        const unsigned count = end ? end - 1 : 0;
        if (count) std::copy_n(src.begin(), count, dst.begin());
        if (old_end > count + 1)
            std::fill(dst.begin() + count, dst.begin() + (old_end - 1), 0u);
    }
};

// fableF2 REC: the per-Cafe-core display-list recorders inside Gx2State. With NWIIU_GX2_REC a core records into
// its slot without any lock (only the host thread serving that core touches it), so a whole-state copy must
// neither read nor write another core's recorder: copy-construct = value-initialise, copy-assign = no-op (also for
// moves). GX2Init clears them with reset(); save states go field by field (Gx2State::state_io, same bytes and
// schema as the former std::array<Gx2DisplayListContext, 3>). Equality ignores them (not part of the bind state).
// Each slot sits on its own cache line.
struct RecorderSlots {
    struct alignas(64) Slot {
        Gx2DisplayListContext v;
    };
    std::array<Slot, 3> slots{};

    RecorderSlots() = default;
    RecorderSlots(const RecorderSlots& other) : slots{} {
        if (plain_copy_for_test().load(std::memory_order_relaxed)) slots = other.slots;
    }
    RecorderSlots& operator=(const RecorderSlots& other) {
        if (this != &other && plain_copy_for_test().load(std::memory_order_relaxed)) slots = other.slots;
        return *this;
    }
    Gx2DisplayListContext& operator[](size_t core) { return slots[core].v; }
    const Gx2DisplayListContext& operator[](size_t core) const { return slots[core].v; }
    static constexpr size_t size() { return 3; }
    void reset() {
        for (auto& s : slots) s.v = {};
    }
    std::array<Gx2DisplayListContext, 3> to_array() const { return {slots[0].v, slots[1].v, slots[2].v}; }
    void from_array(const std::array<Gx2DisplayListContext, 3>& a) {
        for (size_t i = 0; i < 3; ++i) slots[i].v = a[i];
    }
    bool operator==(const RecorderSlots&) const { return true; }
    // Negative control of gx2_gate_rec_test: whole-state copies carry the recorders again (the pre-REC behaviour).
    static std::atomic<bool>& plain_copy_for_test() {
        static std::atomic<bool> v{false};
        return v;
    }
};

struct Gx2State {
    bool initialized{};
    uint32_t main_core_id{0xFFFFFFFFu};
    uint32_t command_buffer_base{};
    uint32_t command_buffer_size{};
    uint32_t app_io_stack_base{};
    uint32_t app_io_stack_size{0x1000};
    uint32_t argc{};
    uint32_t argv{};
    uint32_t profile_mode{};
    uint32_t toss_stage{};
    bool events_initialized{};
    bool flip_callback_installed{};
    bool command_buffer_pool_initialized{};
    bool default_state_initialized{};
    uint32_t flush_count{};
    uint64_t submitted_timestamp{};
    uint64_t retired_timestamp{};
    Gx2ScalarState<13> depth_stencil;
    Gx2ScalarState<6> stencil_mask;
    Gx2ScalarState<9> polygon_control;
    Gx2ScalarState<7> shader_mode;
    Gx2UniformBanks uniforms;
    std::array<Gx2UniformBlockState, 16> vertex_uniform_blocks{};
    std::array<Gx2UniformBlockState, 16> pixel_uniform_blocks{};
    Gx2ScalarState<4> color_control;
    std::array<Gx2ScalarState<8>, 8> blend_controls;
    std::array<Gx2ScalarState<2>, 8> color_buffers;
    uint32_t depth_buffer_address{};
    uint32_t primitive_restart_index{0xFFFFFFFF};
    Gx2ScalarState<8> stream_out_enable;
    Gx2ScalarState<8> tessellation;
    Gx2ScalarState<2> tessellation_limits;
    Gx2ScalarState<8> depth_only_control;
    Gx2ScalarState<8> cull_only_control;
    Gx2ScalarState<8> polygon_offset;
    Gx2ScalarState<8> point_limits;
    Gx2ScalarState<8> stencil_mask_reg;
    Gx2ScalarState<8> stream_out_buffer;
    Gx2ScalarState<8> stream_out_context;
    Gx2ScalarState<8> stream_out_save;
    Gx2StreamOutState stream_out;  // gx2_stream_out.h
    Gx2ScalarState<5> last_color_clear;
    uint64_t color_clear_count{};
    Gx2ScalarState<4> last_depth_stencil_clear;
    uint64_t depth_stencil_clear_count{};
    Gx2ScalarState<4> blend_constant;
    Gx2ScalarState<3> alpha_test;
    // GX2SetRasterizerClipControl[Ex] halfZClip (false = GL-style z in [-w,w])
    bool clip_half_z{};
    // Latte register mirrors used by the renderer pipeline blend state
    // (CB_BLEND0_CONTROL 0xA1E0, CB_COLOR_CONTROL 0xA202, CB_TARGET_MASK 0xA08E).
    uint32_t cb_blend0_control{0};
    // pmfix3 (NWIIU_MRT_BLEND): CB_BLENDn_CONTROL per colour target; bit n of
    // cb_blend_set = the game wrote target n (index 0 mirrors cb_blend0_control).
    std::array<uint32_t, 8> cb_blend_words{};
    uint8_t cb_blend_set{0};
    uint32_t cb_color_control{0x00CC0000};
    uint32_t cb_target_mask{0xF};
    Gx2ScalarState<8> target_channel_masks;
    Gx2ScalarState<2> alpha_to_mask;
    Gx2ScalarState<2> context_setup;
    Gx2ScalarState<6> viewport;
    Gx2ScalarState<4> scissor;
    uint32_t context_state_address{};
    Gx2ScanBufferState tv_scan_buffer;
    Gx2ScanBufferState drc_scan_buffer;
    bool tv_enabled{};
    bool drc_enabled{};
    Gx2ScalarState<2> last_scan_copy;
    uint64_t scan_copy_count{};
    Gx2ScalarState<2> tv_scale;
    Gx2ScalarState<2> drc_scale;
    Gx2ScalarState<2> default_allocator;
    Gx2ScalarState<2> special_state;
    // yoshicolour: on/off flag per GX2 special state id 0..8 (runtime/special_state.h).
    uint16_t special_flags{};
    uint32_t swap_interval{1};
    uint64_t vsync_wait_count{};
    uint32_t swap_count{};
    uint32_t flip_count{};
    uint64_t last_flip{};
    uint64_t last_vsync{};
    RecorderSlots display_lists;
    uint32_t vertex_shader_address{};
    uint32_t pixel_shader_address{};
    uint32_t fetch_shader_address{};
    uint32_t compute_shader_address{};
    Gx2ScalarState<2> drc_gamma;
    // tphd-gx2: GX2SetTVGamma (float bits), GX2SetAAMode, GX2Set/GetMiscParam
    // (hang state / response / reset-swap timeout / swaps out of sync),
    // GX2RSetAllocator (alloc, free function pointers).
    Gx2ScalarState<2> tv_gamma;
    uint32_t aa_mode{};
    std::array<uint32_t, 4> misc_params{};
    Gx2ScalarState<2> gx2r_allocator;
    Gx2TextureBindings vertex_bindings, pixel_bindings;
    std::array<uint32_t, 32> vertex_texture_addresses{};
    std::array<uint32_t, 32> pixel_texture_addresses{};
    std::array<Gx2AttribBufferState, 16> attribute_buffers{};
    uint64_t draw_count{};
    Gx2DrawState last_draw;
    std::array<uint32_t, 18> pixel_sampler_addresses{};
    // macyoshi-sponge NWIIU_VS_SAMPLER (gx2_vs_sampler.h): GX2SetVertexSampler's
    // sampler structs. Not in state_io (the save layout stays as it is): after a
    // load they are bound again by the game's next GX2SetVertexSampler, and an
    // unset slot reads through the default sampler as before.
    std::array<uint32_t, 18> vertex_sampler_addresses{};
    // macyoshi-gs NWIIU_GS_EMU (gx2_gs_emu.h): GX2SetGeometryShader's object and
    // GX2SetGeometryUniformBlock's blocks. Not in state_io (as the samplers
    // above): the game binds them again before its next GS draw.
    uint32_t geometry_shader_address{};
    // 1 = bound from a raw PM4 shader list (pm4::synth_geometry): GS mode without GX2SetShaderModeEx (Yoshi).
    uint32_t geometry_pm4{};
    std::array<Gx2UniformBlockState, 16> geometry_uniform_blocks{};
    Gx2InvalidateState last_invalidate;
    // Ring of the most recent GX2Invalidate calls (mode != 0), `invalidate_seq`
    // counts all of them; draw-prep memo/cache consume it (pmr2b).
    uint64_t invalidate_seq{};
    std::array<Gx2InvalidateRecord, 128> invalidate_ring{};

    // nustate (savestate.h): every member, in declaration order. As NWII_STATE_FIELDS, with the recorders walked
    // as the plain array they were (the local `display_lists` shadows the member: same field names, bytes, schema).
#define NWII_GX2_STATE_IO(...) nwii_ar.fields_named(#__VA_ARGS__, __VA_ARGS__)
    template <class NwiiStateAr>
    void state_io(NwiiStateAr& nwii_ar) {
        auto display_lists = this->display_lists.to_array();
        NWII_GX2_STATE_IO(initialized, main_core_id, command_buffer_base, command_buffer_size,
                      app_io_stack_base, app_io_stack_size, argc, argv, profile_mode, toss_stage,
                      events_initialized, flip_callback_installed,
                      command_buffer_pool_initialized, default_state_initialized, flush_count,
                      depth_stencil, stencil_mask, polygon_control, shader_mode, uniforms,
                      vertex_uniform_blocks, pixel_uniform_blocks, color_control, blend_controls,
                      color_buffers, depth_buffer_address, primitive_restart_index,
                      stream_out_enable, tessellation, tessellation_limits, depth_only_control,
                      cull_only_control, polygon_offset, point_limits, stencil_mask_reg,
                      stream_out_buffer, stream_out_context, stream_out_save, stream_out,
                      last_color_clear, color_clear_count, last_depth_stencil_clear,
                      depth_stencil_clear_count, blend_constant, alpha_test, clip_half_z,
                      cb_blend0_control, cb_blend_words, cb_blend_set, cb_color_control,
                      cb_target_mask, target_channel_masks, alpha_to_mask, context_setup,
                      viewport, scissor, context_state_address, tv_scan_buffer, drc_scan_buffer,
                      tv_enabled, drc_enabled, last_scan_copy, scan_copy_count, tv_scale,
                      drc_scale, default_allocator, special_state, swap_interval,
                      vsync_wait_count, swap_count, flip_count, last_flip, last_vsync,
                      display_lists, vertex_shader_address, pixel_shader_address,
                      fetch_shader_address, compute_shader_address, drc_gamma, tv_gamma, aa_mode,
                      misc_params, gx2r_allocator, vertex_bindings, pixel_bindings,
                      vertex_texture_addresses, pixel_texture_addresses, attribute_buffers,
                      draw_count, last_draw, pixel_sampler_addresses, last_invalidate,
                      invalidate_seq, invalidate_ring);
        // Format v4 (nxssflags): GX2SetSpecialState's flag word. Older states never carried it: off, as at boot.
        if (nwii_ar.version() >= 4)
            nwii_ar.fields_named("special_flags", special_flags);
        else if (nwii_ar.loading())
            special_flags = 0;
        if (nwii_ar.loading()) this->display_lists.from_array(display_lists);
    }
#undef NWII_GX2_STATE_IO
    bool operator==(const Gx2State&) const = default;
};

}  // namespace nwii::runtime
#include "runtime/gx2_context_regs.h"  // tphdgfx: needs Gx2State (above)
#include "runtime/rec_arena.h"  // nxrecalloc
#include "runtime/gx2_stage.h"  // nxstage
namespace nwii::runtime {

enum class Gx2Event {
    clear_color,
    draw,
    copy_scan_buffer,
    swap_scan_buffers,
    clear_depth_stencil,  // pmrender: depth/stencil clear recorded in last_depth_stencil_clear
};

using Gx2EventCallback = void (*)(void*, Gx2Event, const Gx2State&);

// Surface operations the renderer may take over (pmsurf). The runtime asks
// the hook on the render-owning thread before doing the guest-memory work;
// a true return means "handled on the GPU, skip the guest-memory path".
struct Gx2SurfaceOp {
    enum class Kind : uint8_t { invalidate, copy, clear, copy_depth, query };
    Kind kind{};
    uint32_t a{};     // invalidate: buffer; copy: source descriptor; clear: descriptor
    uint32_t b{};     // invalidate: size;   copy: destination descriptor (copy_depth: depth buffer -> texture surface)
    uint32_t mode{};  // invalidate: GX2InvalidateMode bits
    uint32_t sub_resource_args{};  // copy: r4|r5|r7|r8 (mip/slice args)
    // csrender stage 2b: what the guest-RAM fallback needs when it runs on
    // the render thread (clear colour words, the GX2 call's pc for faults).
    std::array<uint32_t, 4> color{};
    uint32_t pc{};
    visibility::Token query{};
};
using Gx2SurfaceHook = std::function<bool(const Gx2SurfaceOp&)>;

// Descriptor sizes a request reads (a, b) per kind; 0 = no descriptor.
inline std::array<uint32_t, 2> gx2_surface_op_descriptor_sizes(const Gx2SurfaceOp& op) {
    switch (op.kind) {
    case Gx2SurfaceOp::Kind::copy: return {0x74, 0x74};        // GX2Surface x2
    case Gx2SurfaceOp::Kind::copy_depth: return {0xAC, 0x74};  // depth buffer -> surface
    case Gx2SurfaceOp::Kind::clear: return {0x9C, 0};          // colour buffer
    case Gx2SurfaceOp::Kind::query:
    case Gx2SurfaceOp::Kind::invalidate: return {0, 0};
    }
    return {0, 0};
}

class Gx2Runtime {
public:
    explicit Gx2Runtime(ExecutionImage& image);
    Gx2Runtime(const Gx2Runtime&) = delete;
    Gx2Runtime& operator=(const Gx2Runtime&) = delete;
    Gx2Runtime(Gx2Runtime&&) = delete;
    Gx2Runtime& operator=(Gx2Runtime&&) = delete;

    void register_handlers(CafeRuntime& runtime);
    void attach_machine(Machine& machine) { machine_ = &machine; }
    // Wall-clock vblank pacing (NWIIU_SWAP_PACE=1 builds a real-clock pacer
    // lazily; tests inject one with a fake clock). nullptr = unpaced.
    void set_swap_pacer(std::unique_ptr<SwapPacer> pacer,
                        std::unique_ptr<GuestClockTie> tie = nullptr) {
        pacer_ = std::move(pacer);
        clock_tie_ = std::move(tie);
        pacer_resolved_ = true;
        attach_clock_tie();
    }
    SwapPacer* swap_pacer() { return pacer_.get(); }
    // nxcount: host time the guest spent in pacing sleeps (vsync/swap sleeps + idle jumps), ns since start.
    int64_t pace_wait_ns_total() const {
        return pace_sleep_ns_ + (clock_tie_ ? clock_tie_->idle_sleep_ns() : 0);
    }
    void attach_event_callback(void* context, Gx2EventCallback callback) {
        event_context_ = context;
        event_callback_ = callback;
    }
    // Host-thread mode: renderer events must run on the host main thread
    // (SDL/window). When set, notify() hands each event to this dispatcher,
    // which runs it there synchronously.
    void set_event_dispatch(
        std::function<void(const std::function<void()>&)> dispatch) {
        event_dispatch_ = std::move(dispatch);
    }
    // (NWIIU_ASYNC_RENDER=1): the renderer records events into its
    // own command ring on the calling guest thread instead of running them
    // through event_dispatch_. The machine's main-thread wait loops call
    // main_service() (render thread = SDL main thread consumes the ring) and
    // main_wake() whenever a main-thread wait predicate may have changed.
    void set_async_render(std::function<void(int)> service,
                          std::function<void()> wake) {
        main_service_ = std::move(service);
        main_wake_ = std::move(wake);
        async_render_ = static_cast<bool>(main_service_);
    }
    bool async_render() const { return async_render_; }
    // csrender NWIIU_RENDER_THREAD (live-read render thread, render_thread.h):
    // the renderer reads guest memory when it executes a queued event, so the
    // runtime fences the guest writes that could overtake queued events.
    // ticket() = commands submitted so far; wait(ticket, kind) blocks the
    // guest thread until that many are executed; request(op) runs a surface
    // hook on the render thread behind all queued events and returns its
    // result; completed() = commands executed so far (default: ticket(), i.e.
    // a renderer that is never behind). Only valid with set_async_render.
    void set_render_live(std::function<uint64_t()> ticket,
                         std::function<void(uint64_t, int)> wait,
                         Gx2SurfaceHook request,
                         std::function<uint64_t()> completed = {}) {
        // Leaving live mode: nothing is in flight any more.
        flush_replay_quarantine_all();
        live_completed_ = completed ? std::move(completed) : ticket;
        live_ticket_ = std::move(ticket);
        live_wait_ = std::move(wait);
        live_surface_ = std::move(request);
        render_live_ = static_cast<bool>(live_ticket_) &&
                       static_cast<bool>(live_wait_);
    }
    bool render_live() const { return render_live_; }
    // ddfast NWIIU_DD_FAST: the renderer's DrawDone fence (waits for what the
    // guest could observe, counts). Only used with RENDER_THREAD_FRAMES=0;
    // the swap fence never goes through it.
    void set_render_live_dd(std::function<void()> fence, bool log_callback = false) {
        live_dd_fence_ = std::move(fence);
        live_dd_cb_logged_ = !log_callback;
    }
    bool render_live_dd() const { return static_cast<bool>(live_dd_fence_); }
    // gx2async NWIIU_DD_SWAP=1 (dd_fast.h swap_ticket): the swap fence waits
    // for the previous frame + guest-visible commands instead of draining.
    // Only installed with DD_FAST=3 and RENDER_THREAD_FRAMES=0.
    void set_render_live_dd_swap(std::function<void()> fence) { live_dd_swap_fence_ = std::move(fence); }
    bool render_live_dd_swap() const { return static_cast<bool>(live_dd_swap_fence_); }
    // csrender stage 2b: the guest-RAM path of a surface request that was
    // queued without a wait and that the renderer did not handle (a
    // misprediction). Reads the descriptors from `descriptors` (by-value
    // copies taken at request time), everything else from guest memory.
    // Runs on the render thread; uses no guest-thread state (the lazy scan
    // path is off in async-render mode). Returns false for kinds without a
    // fallback (invalidate).
    bool apply_surface_fallback(const Gx2SurfaceOp& op,
                                const std::array<Gx2DescriptorCopy, 2>& descriptors);
    // csrender stage 3 (NWIIU_RENDER_THREAD_FRAMES, default 0): how many
    // frames of draws may still be queued when the frame fence (GX2DrawDone,
    // or GX2SwapScanBuffers in a frame without one) returns. 0 = drain (the
    // console's DrawDone). 1 = wait only for the frame before this one, so
    // the render thread overlaps the guest's next frame; only correct for a
    // title that does not rewrite draw inputs before they are executed
    // (NWIIU_RENDER_THREAD_VERIFY counts those).
    void set_render_live_frames(uint32_t frames) { live_frames_ = frames > 1 ? 1 : frames; }
    // Not installed in async-render mode (the guest thread must not touch
    // the GPU there); surface ops then always take the guest-memory path.
    void set_surface_hook(Gx2SurfaceHook hook) {
        surface_hook_ = std::move(hook);
    }
    void main_service(int timeout_us) const {
        if (main_service_) {
            main_service_(timeout_us);
        }
    }
    void main_wake() const {
        if (main_wake_) {
            main_wake_();
        }
    }
    uint32_t register_display_list_handler(std::string name,
                                           HleHandler handler);
    // nxstage NWIIU_NX_GX2_STAGE (gx2_stage.h)
    bool stage_active() const { return stage_mode_ != gx2stage::Mode::off; }
    void stage_flush(uint32_t core);
    void stage_mark(uint32_t core);
    void stage_report();
    bool record_display_list_command(uint32_t command,
                                     const CPUContext& cpu);
    // Called only after a successful guest memory copy. A complete recorded
    // command list travels with its bytes, independently of its old storage.
    void on_guest_copy(uint32_t destination, uint32_t source, uint32_t count);
    // pmstall NWIIU_HOT_IMPORT=copy: per-page map of the recorded display lists (hot_imports.h DlPageMap), kept under
    // the HLE gate wherever the table changes. dl_copy_clear: on_guest_copy(destination, source, count) would do
    // nothing (no recorded list on any page of either range), readable without the gate. Off (never enabled):
    // always false.
    void enable_dl_page_map();
    bool dl_copy_clear(uint32_t destination, uint32_t source, uint32_t count) const {
        return dl_pages_.clear_range(source, count) && dl_pages_.clear_range(destination, count);
    }
    const DlPageMap& dl_page_map() const { return dl_pages_; }
    bool copy_scan_buffer(uint32_t target, std::span<uint8_t> output) const;
    const Gx2State& state() const { return state_; }
    // nustate (savestate.h): GX2 HLE state (registers, contexts, recorded
    // display lists, replay arena, apertures, PM4 synthesis allocator). The
    // renderer is not saved: it rebuilds from guest memory + this state.
    void state_io(state::Archive& ar);
    // pmgmem NWIIU_SCAN_GUEST_LAZY=1: deferred guest scan-buffer writes are
    // applied before any host write/read that could observe them.
    void flush_lazy_scan_all();
    void flush_lazy_scan_overlapping(uint32_t address, uint32_t size);
    uint64_t lazy_scan_deferred() const { return lazy_scan_deferred_; }
    uint64_t scan_copy_fast_count() const { return scan_copy_fast_count_; }
    uint64_t lazy_scan_flushes() const { return lazy_scan_flushes_; }
    uint64_t scan_guest_skipped() const { return scan_guest_skipped_; }
    std::vector<std::pair<uint32_t, uint32_t>> take_texture_invalidates() {
        return std::exchange(pending_texture_invalidates_, {});
    }
    // A TEXTURE-mode GX2Invalidate with size 0 carries no usable range (the
    // pointer is a texture descriptor, not the image): consumers re-validate
    // every cached guest texture once.
    bool take_texture_recheck() {
        return std::exchange(pending_texture_recheck_, false);
    }

    // tphdgfx NWIIU_CONTEXT_REGS (gx2_context_regs.h); tests read the shadow.
    const gx2ctx::Shadow& context_shadow() const { return context_shadow_; }
    static bool context_regs_enabled() {
        const int o = context_regs_override();
        if (o >= 0) return o != 0;
        static const bool on = gx2ctx::enabled_from(std::getenv("NWIIU_CONTEXT_REGS"));
        return on;
    }
    static bool context_regs_targets() {
        static const bool on = gx2ctx::targets_from(std::getenv("NWIIU_CONTEXT_REGS"));
        return on;
    }
    static int& context_regs_override() {
        static int value = -1;
        return value;
    }

private:
    gx2ctx::Shadow context_shadow_;
    enum class PreparedCommand : uint8_t {
        generic, vertex_shader, pixel_shader, fetch_shader,
        vertex_uniforms, pixel_uniforms, vertex_block, pixel_block,
        vertex_texture, pixel_texture, attrib_buffer,
    };
    struct RecordedDisplayListCommand {
        uint32_t command{};
        std::array<uint32_t, 8> gpr{};
        std::array<uint64_t, 8> fpr{};
        std::array<uint32_t, 5> stack{};
        // nxrecalloc NWIIU_NX_GX2_REC_ARENA: allocated from the recording core's arena inside a recarena::Scope,
        // from the heap otherwise (stateless allocator; same bytes and schema in save states).
        std::vector<uint8_t, recarena::Alloc<uint8_t>> data;
        NWII_STATE_FIELDS(command, gpr, fpr, stack, data)
    };
    struct RecordedDisplayList {
        uint32_t size{};
        uint32_t capacity{};
        uint32_t replay_address{};
        uint32_t replay_capacity{};
        std::vector<RecordedDisplayListCommand> commands;
        uint64_t last_used{};  // swap count of the last record/replay
        uint32_t payload_size{};  // computed once at End, reserved at replay
        uint32_t indexless_payload_size{};
        uint32_t max_index_size{};
        uint64_t recorded_swap{};  // pm-prepdraw stage 0: swap of GX2EndDisplayList
        // csrender: commands submitted before this list was re-recorded over
        // its replay block; the first replay waits for them (0 = none).
        uint64_t live_barrier{};
        NWII_STATE_FIELDS(size, capacity, replay_address, replay_capacity, commands, last_used,
                          payload_size, indexless_payload_size, max_index_size, recorded_swap)
        // live_barrier is not saved: it is a render-ring ticket of the saving process (the
        // new renderer's ring starts at 0; a stale barrier parks the guest on its first replay).
        // nxL3 NWIIU_NX_DL_MEMO (not saved): the replay block that already holds this
        // recording's payload bytes, written by a complete earlier replay. A new recording
        // replaces the whole entry (memo_valid false again); every path that takes the block
        // away zeroes replay_address / replay_capacity, which no longer match.
        uint32_t memo_address{};
        uint32_t memo_capacity{};
        bool memo_valid{};
        // nxL3 NWIIU_GX2_GATE=draw: the list holds a command that is not an own/draw-tier
        // import (or calls another list), so its replay must hold the big gate.
        bool gate_big{};
        bool gate_checked{};  // gate_big computed for this recording (lazily, at the first call)
        // fableF2 NWIIU_GX2_SEG (not saved): run table, one byte per command (kSegOwn / kSegBig / kSegNested),
        // computed lazily at the first segmented replay; seg_gen counts the recordings stored at this address
        // (GX2EndDisplayList carries it over the entry replacement and adds one).
        std::vector<uint8_t> seg_run;
        bool seg_checked{};
        uint64_t seg_gen{};
        // yoshiwaits NWIIU_NX_DL_SAME (not saved): the previous replay of this recording (dl_same.h).
        dlsame::ListState dl_same;
        // nxrbr0 profile counters (not saved): this recording's identity (0 = not named yet), whether its
        // commands could be memoised at all (0 unknown, 1 yes, 2 no), and the bind state its last replay met.
        uint64_t rec_id{};
        // nxpktcache NWIIU_NX_PKT_STABLE=site (not saved): the packet identity of this address's list slot, kept
        // over a re-recording at the same address and a guest copy onto an address that held a list (0 = not
        // named yet). The renderer's slots compare their own inputs: an identity never decides a result.
        uint64_t pkt_site{};
        uint8_t xfer_static{};
        bool xfer_seen{};
        Gx2StateKey xfer_entry{};
        // nxdlxfer NWIIU_NX_DL_XFER=1|verify (not saved): the list transfer memo of this recording
        // (runtime/gx2_list_xfer.h) and whether it can have one (0 unknown, 1 yes, 2 no). Dies with the entry:
        // a new recording replaces the whole entry, a guest copy / save-state load resets both.
        std::shared_ptr<const listxfer::Memo> xfer_memo;
        uint8_t xfer_ok{};
        // nxrecarena2 NWIIU_NX_GX2_REC_ARENA (not saved): generation of this recording in the promotion FIFOs
        // (0 = not queued: heap payloads, guest copy, save-state load).
        uint64_t arena_gen{};
    };
    static constexpr uint8_t kSegOwn = 0, kSegBig = 1, kSegNested = 2;
    static constexpr uint32_t kSegMergeK = 8;      // own runs shorter than this join a neighbouring gated run
    static constexpr uint32_t kSegYieldEvery = 64;  // commands between seg_yield polls
    // fableF2 SEG: commands + run table of a recording replaced while a replay walks it (End at an address in
    // active_replay_lists_). Moved here, so the replay's pointers stay valid; emptied when no replay is active.
    struct SegPinned {
        std::vector<RecordedDisplayListCommand> commands;
        std::vector<uint8_t> seg_run;
    };
    std::vector<SegPinned> dl_seg_graveyard_;
    struct SegStats {  // cumulative (tests); the dlmemo line prints the delta per report
        uint64_t lists{}, runs{}, trades{}, trade_try{}, trade_window{}, yields{}, detached{}, foreign{};
        uint64_t windows{};  // every window of this runtime's owner (revalidation trigger)
        uint64_t stale_memo{};  // =check: a replaced recording left memo_valid after a replay (must stay 0)
    };
    // tests only (gx2_gate_seg_test negative controls)
    static std::atomic<bool>& seg_pin_disabled_for_test() {
        static std::atomic<bool> v{false};
        return v;
    }
    static std::atomic<bool>& seg_revalidate_disabled_for_test() {
        static std::atomic<bool> v{false};
        return v;
    }
    SegStats seg_stats_, seg_stats_reported_;
    void seg_build_runs(RecordedDisplayList& list);
    // =check: bind state before a window (recorders excluded by RecorderSlots; counters / invalidate ring
    // normalised before the compare).
    std::unique_ptr<Gx2State> seg_check_before_;
    uint32_t seg_foreign_logged_{};
    static void seg_hook_before(void* self);
    static void seg_hook_after(void* self);
    Gx2DisplayListContext& current_display_list();
    friend struct Gx2RuntimeTestAccess;
    bool replay_block_is_bound(uint32_t address, uint32_t capacity) const;
    void release_replay_block(uint32_t address, uint32_t capacity);
    void release_unbound_replay_blocks();
    void retire_stale_display_lists();
    // pmroute: give back the arena blocks of lists idle for > 2 swaps.
    size_t release_display_list_blocks_under_pressure(uint32_t skip_list);
    void copy_color_buffer_to_scan(uint32_t descriptor,
                                   const Gx2ScanBufferState& scan,
                                   uint32_t pc, int scan_target = -1);
    void apply_scan_copy(uint32_t image, uint32_t image_size,
                         const Gx2ScanBufferState& scan, bool bgra,
                         const std::vector<uint32_t>& table, uint32_t pc,
                         bool unscaled_width);
    void flush_lazy_scan_target(int index);
    static int scan_guest_lazy_level();
    void reserve_display_list_replay(RecordedDisplayList& list, uint32_t address, uint32_t pc,
                                     bool transient_indices = false);
    void report_replay_arena(bool failure, uint32_t failed_list = 0);
    void replay_display_list(uint32_t address, uint32_t size, uint32_t pc,
                             RecordedDisplayList* list = nullptr);
    void apply_prepared_command(PreparedCommand kind,
                                const RecordedDisplayListCommand& recorded,
                                uint32_t data_address, uint32_t pc);
    void refresh_prepared_replay();
    // Stream-out: plans the current draw's writes (gx2_stream_out.h) from the
    // bound vertex shader's MEM_STREAM writes and stream-out strides.
    void plan_stream_out(uint32_t count, uint32_t instances);
    // nxrbr0 NWIIU_NX_DRAW_PACKET / DL_XFER=profile: per draw, under the caller's lock. Null = both off.
    void rbr_draw() const;
    void notify(Gx2Event event) const {
        if (rbr_ && event == Gx2Event::draw) rbr_draw();
        if (event_callback_ != nullptr) {
            if (event_dispatch_ && !async_render_) {
                event_dispatch_([this, event] {
                    event_callback_(event_context_, event, state_);
                });
                return;
            }
            event_callback_(event_context_, event, state_);
        }
    }
    bool surface_op(const Gx2SurfaceOp& op) const {
        if (render_live_) {
            return live_surface_ ? live_surface_(op) : false;
        }
        if (!surface_hook_ || async_render_) {
            return false;
        }
        bool handled = false;
        if (event_dispatch_) {
            event_dispatch_([&] { handled = surface_hook_(op); });
        } else {
            handled = surface_hook_(op);
        }
        return handled;
    }
    Gx2SurfaceHook surface_hook_;
    std::function<void(const std::function<void()>&)> event_dispatch_;
    bool async_render_{};
    bool render_live_{};
    std::function<uint64_t()> live_ticket_;
    std::function<void(uint64_t, int)> live_wait_;
    std::function<void()> live_dd_fence_;  // ddfast
    std::function<void()> live_dd_swap_fence_;  // gx2async NWIIU_DD_SWAP
    bool live_dd_cb_logged_{true};
    Gx2SurfaceHook live_surface_;
    std::function<uint64_t()> live_completed_;
    // csrender F5: released replay blocks not yet safe to reuse (ticket order).
    struct QuarantinedBlock { uint64_t ticket; uint32_t capacity, address; };
    std::vector<QuarantinedBlock> replay_quarantine_;
    void free_replay_block(uint32_t capacity, uint32_t address);
    void flush_replay_quarantine(bool wait);
    void flush_replay_quarantine_all() {
        for (const auto& block : replay_quarantine_)
            arena_add_free(block.capacity, block.address);
        replay_quarantine_.clear();
    }
    // hitch2 NWIIU_DL_ARENA_FAST: replay-arena free blocks (see
    // display_list_arena.h). Off = the multimap below, unchanged.
    static bool dl_arena_fast();
    void arena_add_free(uint32_t capacity, uint32_t address) {
        if (dl_arena_fast()) fast_free_.add(address, capacity);
        else replay_free_blocks_.emplace(capacity, address);
    }
    size_t arena_free_count() const {
        return dl_arena_fast() ? fast_free_.size() : replay_free_blocks_.size();
    }
    template <typename Fn>
    void arena_for_each_free(Fn fn) const {
        if (dl_arena_fast()) fast_free_.for_each(fn);
        else for (const auto& [bytes, address] : replay_free_blocks_) fn(bytes, address);
    }
    uint32_t live_frames_{};
    uint64_t live_frame_ticket_{};   // commands submitted at the last frame fence
    bool live_frame_fenced_{};       // a frame fence ran since the last swap
    // asa: GX2GetRetiredTimeStamp is a non-blocking query on hardware; it fences only when
    // the guest spins on an unchanged answer (kRetiredSpinPolls in a row).
    uint64_t retired_poll_value_{~uint64_t{0}};
    uint32_t retired_poll_repeats_{};
    // Frame fence: GX2DrawDone, and GX2SwapScanBuffers when the frame had no
    // DrawDone. frames 0: everything queued. frames 1: the previous frame.
    void live_frame_fence(int kind, bool is_swap) {
        if (!render_live_) return;
        if (!is_swap && live_frames_ == 0 && live_dd_fence_) {
            live_dd_fence_();
            live_frame_fenced_ = true;
            return;
        }
        if (is_swap && live_frames_ == 0 && live_dd_swap_fence_) {
            live_dd_swap_fence_();
            live_frame_fenced_ = false;
            return;
        }
        const uint64_t now = live_ticket_();
        if (live_frames_ == 0) {
            live_wait_(now, kind);
        } else if (!is_swap || !live_frame_fenced_) {
            live_wait_(live_frame_ticket_, kind);
            live_frame_ticket_ = now;
        }
        live_frame_fenced_ = !is_swap;
    }
    std::function<void(int)> main_service_;
    std::function<void()> main_wake_;
    Machine* machine_{};
    struct GuestEvent { uint32_t function{}, data{}; };
    std::array<GuestEvent, 5> guest_events_{};
    void signal_guest_event(uint32_t event);
    SwapPacer* resolve_pacer();
    void pace_stats(uint64_t flips);
    std::unique_ptr<SwapPacer> pacer_;
    bool pacer_resolved_{};
    // nx30: NWIIU_NX_TARGET_FPS + NWIIU_FRAME_PIN_<fps> (runtime/frame_target.h). Off = one branch per swap.
    void frame_target_on_swap(GuestMemory& memory);
    // nxcadence: once per completed flip (a blocked swap re-runs the handler, so not at entry).
    void frame_target_on_flip(GuestMemory& memory);
    void frame_target_apply(GuestMemory& memory);
    bool cadence_setup(uint32_t n);
    uint32_t set_guest_swap_interval(uint32_t interval);
    int frame_target_state_{};  // 0 unresolved, 1 off, 2 on
    uint32_t frame_target_fps_{};
    uint32_t frame_target_floor_{1};
    bool frame_pinned_{};
    uint32_t guest_swap_interval_{1};
    std::vector<frametarget::Word> frame_pin_;
    frametarget::Stats frame_pin_stats_{};
    frametarget::Pace frame_pace_{};
    // nxcadence: rows for 30 / 20 / 15 fps (index N-2), the governor and its log window.
    std::vector<frametarget::Word> cadence_rows_[3];
    frametarget::KnownRows cadence_known_;
    frametarget::Cadence cadence_;
    frametarget::CadenceWindow cadence_window_;
    int cadence_mode_{};
    uint32_t cadence_row_n_{};  // interval whose row frame_pin_ holds
    bool cadence_has15_{};
    bool cadence_line_{};
    double frame_step_s_{};  // game seconds per flip of the selected row (cadence)
    int64_t cadence_wait_ns_{}, cadence_wait_seen_ns_{}, cadence_last_flip_ns_{};
    uint64_t cadence_up_{}, cadence_down_{}, cadence_late_seen_{}, cadence_flips_{};
    int64_t frame_pace_t0_ns_{};
    uint64_t frame_pace_last_log_{};
    int64_t pace_stat_wall_{};
    uint64_t pace_stat_flips_{};
    uint64_t pace_stat_vsyncs_{};
    uint64_t pace_stat_reads_{};
    int64_t pace_sleep_ns_{};
    uint64_t pace_swap_blocks_{};  // swaps that blocked the guest thread
    int64_t pace_stat_sleep_{};
    int64_t pace_stat_idle_{};
    std::unique_ptr<GuestClockTie> clock_tie_;
    void attach_clock_tie();
    int64_t pace_last_flip_wall_{};
    std::array<uint64_t, 5> pace_hist_{};
    uint64_t pace_stat_ticks_{};
    void* event_context_{};
    Gx2EventCallback event_callback_{};
    GuestMemory& memory_;
    Gx2State state_;
    std::vector<uint8_t> surface_scratch_;
    std::vector<uint8_t> scan_scratch_;
    uint64_t scan_copy_fast_count_{};  // heapscan: in-place scan copies (tests)
    using ScanKey = std::array<uint32_t, 10>;
    std::array<std::pair<ScanKey, std::shared_ptr<const std::vector<uint32_t>>>, 2>
        scan_tables_{};
    int scan_tables_next_{0};
    struct LazyScan {
        bool active{};
        uint32_t image{};
        uint32_t image_size{};
        bool bgra{};
        bool unscaled_width{};
        Gx2ScanBufferState scan;
        std::shared_ptr<const std::vector<uint32_t>> table;
        uint32_t pc{};
    };
    std::array<LazyScan, 2> lazy_scan_{};
    std::array<bool, 2> lazy_scan_sticky_{};
    // nxbest3 NWIIU_SCAN_GUEST_SKIP=1: the guest-memory scan copy is not made (the renderer presents from the GPU
    // target); the last descriptor per target is kept and copied once if the title asks for GX2GetLastFrame, after
    // which that target is eager again.
    std::array<uint32_t, 2> skip_scan_descriptor_{};
    std::array<bool, 2> skip_scan_sticky_{};
    uint64_t scan_guest_skipped_{};
    static bool scan_guest_skip_on();
    uint64_t lazy_scan_deferred_{};
    uint64_t lazy_scan_flushes_{};
    std::vector<HleHandler> display_list_handlers_;
    std::vector<PreparedCommand> display_list_prepared_commands_;
    bool prepared_replay_{};
    bool prepared_replay_trace_{};
    bool prepared_replay_diagnostics_{};
    bool registering_builtin_handlers_{};
    // NWIIU_EABI_STACK_ARGS (gx2_runtime.cpp parse_stack_arg_offset): byte
    // offset from r1 of the 9th integer argument (8 Cafe EABI, the default;
    // 40 legacy with NWIIU_EABI_STACK_ARGS=0).
    uint32_t stack_arg_offset_{8};
    // tphd-gx2 GX2AllocateTilingApertureEx / GX2FreeTilingAperture (Cemu
    // GX2_TilingAperture.cpp): a linear copy of one surface level in a private
    // guest window, written back on free when the CPU changed it.
    struct TilingAperture {
        bool used{};
        uint32_t address{};   // linear copy (guest)
        uint32_t size{};
        uint32_t image{};     // tiled level (guest)
        uint32_t image_size{};
        uint32_t pitch{}, width{}, height{}, mode{}, swizzle{}, bytes_per_element{};
        std::vector<uint8_t> handed_out;  // linear bytes as allocated
        NWII_STATE_FIELDS(used, address, size, image, image_size, pitch, width, height, mode,
                          swizzle, bytes_per_element, handed_out)
    };
    std::array<TilingAperture, 32> apertures_{};
    // tphd-perf NWIIU_APERTURE_FAST=1: plan + last-result de-tile
    // (gx2_aperture_fast.h); off = the per-pixel aperture_copy.
    aperture::Detiler aperture_detiler_;
    uint64_t aperture_stats_logged_{};
    std::string prepared_replay_control_;
    uint64_t prepared_replay_swap_{~uint64_t{0}};
    uint64_t prepared_replay_commands_{}, generic_replay_commands_{};
    std::vector<std::string> display_list_handler_names_;
    // gx2lean: which argument register carries the recorded payload address
    // (precomputed from the name; replaces per-command string compares).
    enum class PayloadArg : uint8_t { r3, indices_r6, uniforms_r5, surface_pair_r3_r6, depth_pair_r3_r4, r4 };
    std::vector<PayloadArg> display_list_payload_arg_;
    // nxpmlist NWIIU_NX_LIST_DATA=profile (runtime/gx2_list_data.h): command kind and write-back kind per command,
    // set at registration; the last report's snapshot.
    std::vector<uint8_t> display_list_ld_kind_;
    std::vector<uint8_t> display_list_ld_wb_;
    listdata::Snapshot listdata_last_{};
    uint64_t listdata_last_swap_{};
    // gx2lean replay: one scratch context per nesting depth (replays nest
    // through GX2CallDisplayList), reset per command instead of rebuilt.
    std::vector<std::unique_ptr<CPUContext>> replay_scratch_;
    // gx2lean record: capacity of the last finished recording per core, so
    // the next recording starts with room instead of growing from zero.
    std::array<size_t, 3> recording_capacity_hint_{};
    // gx2lean copydl: handler index by name for the PM4 shader-list path
    // (0 = not registered, else index + 1), filled on first use.
    std::map<std::string, uint32_t, std::less<>> display_list_index_by_name_;
    uint32_t display_list_index(std::string_view name);
    std::vector<uint8_t> display_list_stack_words_;
    std::vector<uint32_t> display_list_payload_bytes_;
    // fableF2 REC: per-core recorder buffers, one cache line per core (cores record in parallel without a lock).
    template <class T>
    struct PerCoreLines {
        struct alignas(64) Line {
            T v;
        };
        std::array<Line, 3> lines{};
        T& operator[](size_t core) { return lines[core].v; }
        const T& operator[](size_t core) const { return lines[core].v; }
        static constexpr size_t size() { return 3; }
        // save states: walked as the plain std::array<T, 3> they were (swapped out and back, no copy)
        void swap_with(std::array<T, 3>& a) {
            for (size_t i = 0; i < 3; ++i) std::swap(lines[i].v, a[i]);
        }
    };
    PerCoreLines<std::vector<RecordedDisplayListCommand>> recording_display_lists_;
    // nxstage: per-core staging streams, their counters, the check-mode mark (old records already compared)
    gx2stage::Mode stage_mode_{gx2stage::Mode::off};
    PerCoreLines<gx2stage::Stream> stage_streams_;
    PerCoreLines<gx2stage::Stats> stage_stats_;
    PerCoreLines<size_t> stage_mark_;
    gx2stage::Stats stage_prev_{};
    uint64_t stage_prev_swap_{};
    std::vector<gx2stage::Merge> display_list_stage_merge_;
    PerCoreLines<std::array<std::vector<RecordedDisplayListCommand>, 4>> recording_display_list_stack_;
    // nxrecalloc NWIIU_NX_GX2_REC_ARENA: emptied command vectors of replaced / dropped recordings (capacity kept)
    // and map nodes of dropped lists, so GX2EndDisplayList hands the recording buffer to the table, takes a grown
    // one back and inserts a new list address without the heap. Touched exactly where the list table is touched
    // (same lock: the GX2 lock with the GX2 gate, the big gate otherwise). Bounded; not saved.
    static constexpr size_t kRecVecPool = 64;
    static constexpr size_t kRecNodePool = 64;
    std::vector<std::vector<RecordedDisplayListCommand>> rec_vec_pool_;
    void rec_end_swap(std::vector<RecordedDisplayListCommand>& commands,
                      std::vector<RecordedDisplayListCommand>& finished);
    void rec_recycle(std::vector<RecordedDisplayListCommand>&& old);
    using RecordedLists = std::map<uint32_t, RecordedDisplayList>;
    RecordedLists recorded_display_lists_;
    std::vector<RecordedLists::node_type> rec_node_pool_;  // nxrecalloc (see rec_vec_pool_)
    RecordedDisplayList& rec_list_entry(uint32_t address);
    // nxrecarena2: young / old promotion FIFOs (runtime/rec_arena.h pump), touched where the list table is.
    recarena::AgeQueue rec_age_young_, rec_age_old_;
    uint64_t rec_arena_gen_{};
    void rec_age_stored(uint32_t address, RecordedDisplayList& entry);
    // nxmemfree NWIIU_NX_MEM_UNGATED (mem_ungated.h): pages that may hold a recorded list, for ungated copies.
    // Marked wherever a list enters the table; rebuilt from the table by retire + save-state load.
    memfree::Publication list_pages_;
    void mark_list_pages(uint32_t address, uint32_t size) {
        if (auto* p = list_pages_.pages()) p->mark(address, size);
    }
    void rebuild_list_pages() {
        if (auto* p = list_pages_.pages()) p->rebuild(recorded_display_lists_);
    }
public:
    // tests: the page map (nullptr with the word off)
    const memfree::ListPages* list_pages_for_test() const { return list_pages_.pages(); }
    void rebuild_list_pages_for_test() { rebuild_list_pages(); }
private:
    // Optional, producer-only lookup accelerator. The ordered map still owns
    // each list, including its payload and live barrier. Reassigning an existing
    // mapped value preserves its address. Erasure must go through erase_list.
    struct ListIndex {
        struct Entry {
            uint32_t address{};
            RecordedDisplayList* list{};
        };
        static constexpr unsigned bits = 13;
        std::array<Entry, 1u << bits> entries{};
        Entry& slot(uint32_t address) {
            // Mix before taking high bits so aligned lists share no fixed stride.
            return entries[(address * 0x9e3779b9u) >> (32 - bits)];
        }
    };
    std::unique_ptr<ListIndex> list_index_;
    RecordedDisplayList* find_list(uint32_t address) {
        auto* slot = list_index_ ? &list_index_->slot(address) : nullptr;
        if (slot && slot->address == address && slot->list) return slot->list;
        const auto it = recorded_display_lists_.find(address);
        if (it == recorded_display_lists_.end()) return nullptr;
        if (slot) *slot = {address, &it->second};
        return &it->second;
    }
    RecordedLists::iterator erase_list(RecordedLists::iterator it) {
        if (list_index_) {
            auto& slot = list_index_->slot(it->first);
            if (slot.address == it->first) slot = {};
        }
        const uint32_t address = it->first;  // pmstall: page map sync after the entry leaves the table
        if (recarena::active() != 0 && rec_node_pool_.size() < kRecNodePool) {
            // nxrecalloc: keep the node (and the commands buffer) for the next new list address
            const auto next = std::next(it);
            auto node = recorded_display_lists_.extract(it);
            rec_recycle(std::move(node.mapped().commands));
            node.mapped() = RecordedDisplayList{};
            if (rec_node_pool_.capacity() < kRecNodePool) rec_node_pool_.reserve(kRecNodePool);
            rec_node_pool_.push_back(std::move(node));
            dl_page_sync(address);
            return next;
        }
        auto next = recorded_display_lists_.erase(it);
        dl_page_sync(address);
        return next;
    }
    // pmstall: bring the page map in line with the table entry at `address` (present: its size, at least 1 byte).
    DlPageMap dl_pages_;
    std::map<uint32_t, uint32_t> dl_marked_;
    void dl_page_sync(uint32_t address) {
        if (!dl_pages_.enabled()) return;
        const auto it = recorded_display_lists_.find(address);
        const uint32_t now = it == recorded_display_lists_.end() ? 0u : std::max<uint32_t>(it->second.size, 1u);
        const auto marked = dl_marked_.find(address);
        const uint32_t was = marked == dl_marked_.end() ? 0u : marked->second;
        if (now == was) return;
        dl_pages_.add(address, now);  // add first: no window in which a covered page reads 0
        dl_pages_.remove(address, was);
        if (now == 0) dl_marked_.erase(marked);
        else dl_marked_[address] = now;
    }
    void dl_page_rebuild() {
        if (!dl_pages_.enabled()) return;
        dl_pages_.clear();
        dl_marked_.clear();
        for (const auto& [address, list] : recorded_display_lists_) dl_page_sync(address);
    }
    uint64_t last_display_list_gc_swap_{};
    uint64_t last_arena_class_report_swap_{};
    uint32_t arena_class_reports_{};
    std::vector<std::pair<uint32_t, uint32_t>> pending_texture_invalidates_;
    bool pending_texture_recheck_{};
    // Re-recorded lists may abandon a block while its descriptors remain bound.
    std::vector<std::pair<uint32_t, uint32_t>> retained_replay_blocks_;
    std::vector<uint32_t> active_replay_lists_;
    // zgfx3 NWIIU_SAMPLER_VALUE: call-time sampler word copies (gx2_sampler_value.h)
    SamplerValueState sampler_value_{};
    bool sampler_value_mapped_{};
    void sampler_value_census(uint32_t pc);
    uint32_t replay_data_cursor_{0x1000};
    bool transient_indices_{};
    uint32_t index_scratch_cursor_{};
    uint64_t stat_last_draws_{0};
    uint64_t stat_display_list_calls_{0};
    // pm-prepdraw stage 0 (NWIIU_DRAW_STATS): lists recorded / replayed since the
    // last DRAW-STATS line, and replays of a list recorded in an earlier swap.
    uint64_t stat_lists_recorded_{0};
    uint64_t stat_lists_replayed_{0};
    uint64_t stat_replays_older_{0};
    // nxrerec NWIIU_DL_RERECORD_ORPHAN=1 (default off): a re-recorded list whose
    // old replay block is still behind the render thread moves to a fresh block
    // instead of fencing (kFenceListRerecord). Counters for the DL-RERECORD line.
    // nxL3 NWIIU_NX_DL_MEMO=1|verify|check (default off): replays of an unchanged recording
    // skip the payload copy into its replay block (the bytes are already there), so the
    // block's write generation stays put and the nxgen store / scan memo / span signatures
    // can reuse what they captured from it. verify = compare where the memo would skip and
    // write anyway (no behaviour change); check = skip, but compare first and rewrite on a
    // mismatch. NWIIU_NX_DL_PREFETCH (default = on with the memo word): prefetch the next
    // recorded commands while a handler runs (hw40: 5.5 ms/f of cache misses on them).
    enum : uint8_t { kDlMemoOff = 0, kDlMemoFast = 1, kDlMemoVerify = 2, kDlMemoCheck = 3 };
    uint8_t dl_memo_mode_{};
    bool dl_prefetch_{};
    struct DlMemoStats {
        uint64_t lists{}, older{}, commands{}, data_commands{};
        uint64_t skip_lists{}, skip_bytes{}, write_lists{}, write_bytes{};
        uint64_t why_new{}, why_moved{}, why_transient{}, why_empty{};
        uint64_t checked{}, bad{};  // cumulative (verify / check)
        uint64_t gate_escalations{};
        uint64_t last_swap{};
        uint32_t logged{};
    } dl_memo_stats_;
    dlsame::Stats dl_same_stats_;  // yoshiwaits NWIIU_NX_DL_SAME (counters only)
    std::vector<uint8_t> dl_memo_scratch_;
    // nxdlxfer NWIIU_NX_DL_XFER=1|verify (default off; needs NWIIU_NX_DL_MEMO=1 or check).
    enum : uint8_t { kXferOff = 0, kXferFast = 1, kXferVerify = 2 };
    uint8_t xfer_mode_{kXferOff};
    int64_t xfer_cap_bytes_{};
    std::shared_ptr<std::atomic<int64_t>> xfer_bytes_;  // live memo memory
    // per recordable handler (index = command - 1): kXferSkip setter (patched), kXferRun uniform registers /
    // draws (run), kXferOther (list ineligible)
    enum : uint8_t { kXferSkip = 0, kXferRun = 1, kXferOther = 2 };
    std::vector<uint8_t> display_list_xfer_kind_;
    std::vector<uint8_t> display_list_xfer_payload_only_;  // 1 = reads guest memory at r3 unless a payload is there
    struct XferStats {
        uint64_t lists{}, fast{}, built{}, fail_dep{}, fail_static{}, fail_cap{}, verified{}, moved{};
        uint64_t skipped{}, ran{}, runs{};
        uint64_t bad{};    // verify: predicted state != walked state (cumulative)
        uint32_t logged{};
        uint64_t last_swap{};
    } xfer_stats_;
    std::vector<uint8_t> xfer_pred_;  // verify: predicted state bytes (sizeof(Gx2State), spans only)
    // nxcapdiet NWIIU_NX_DL_FASTLANE=profile (dl_fastlane.h; default off): what the list-call preamble does on an
    // xfer fast hit, one call in dlfast_sample_mask_ + 1 timed with the raw tick; "dlfast:" every 300 swaps.
    dlfast::Mode dlfast_mode_{dlfast::Mode::off};
    dlfast::Profile dlfast_;
    uint32_t dlfast_sample_mask_{63};
    void dlfast_report();
    bool xfer_list_ok(const RecordedDisplayList& list);
    void xfer_report();
    std::unique_ptr<RbrProfile> rbr_;                   // nxrbr0
    mutable std::vector<uint8_t> rbr_scratch_;          // nxrbr0: bytes of the state hash
    uint64_t rbr_last_swap_{};
    // nxdrawpkt NWIIU_NX_DRAW_PACKET=1|verify: publish the replayed command's site (drawpkt::t_site) for the
    // renderer's packets. Recording ids come from one counter for both nxrbr0 and the packets (never reused).
    bool site_on_{};
    uint64_t next_rec_id_{1};
    // nxpktcache NWIIU_NX_PKT_STABLE=site|1: sites by list slot (pkt_site), with counters for the pktsite line
    bool pkt_stable_site_{};
    uint64_t pkt_site_minted_{}, pkt_site_kept_rec_{}, pkt_site_kept_copy_{}, pkt_site_last_swap_{};
    uint64_t pkt_rec_new_{}, pkt_rec_copy_{};  // recordings / copies seen (both modes)
    void pkt_site_report();
    bool query_suppress_{};                             // nxrbr0: conditional render is dropping draws
    void dl_memo_report();
    void listdata_report();
    // nxL3: gx2gate kind per recordable handler (index = command - 1), for gate_big.
    std::vector<uint8_t> display_list_gate_kind_;
    bool list_needs_big_gate(const std::vector<RecordedDisplayListCommand>& commands);
    // nxgx2cap OFFGATE: what GX2CopyDisplayList's PM4 shader patch (apply_patched_shader_list) would do with the
    // guest buffer: 0 = nothing (the decode holds no uniform block and no context register: it returns before any
    // effect), 1 = only the NWIIU_DL_PATCH_SHADERS-unset hint (no gate needed), 2 = issues commands (big gate).
    int pm4_copy_would_issue(uint32_t list, uint32_t size, uint32_t pc);
    bool rerecord_orphan_{};
    uint64_t stat_rerecord_orphans_{0};
    uint64_t stat_rerecord_waits_{0};
    uint32_t stat_rerecord_last_{0};  // guest address of the last list that hit the barrier
    // Replay blocks released by re-recorded display lists: (address, size).
    // capacity -> address, allowing a best-fit lookup without a full scan.
    std::multimap<uint32_t, uint32_t> replay_free_blocks_;
    dlarena::FreeArena fast_free_;
};
} // namespace nwii::runtime

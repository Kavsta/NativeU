#include "runtime/feat_registry.h"
#include "runtime/dynres.h"
#include "runtime/bench_counters.h"
#include "runtime/nx_count.h"
#include "runtime/slice_probe.h"
#include "runtime/gx2_gate.h"
#include "runtime/spike_sample.h"
#include "runtime/cheats.h"
#include "runtime/dmae_copy.h"
#include "runtime/memory_watch.h"
#include "runtime/memory_commit.h"
#include "runtime/frame_timeline.h"
#include "runtime/frame_log.h"
#include "runtime/gx2_clear_fill.h"
#include "runtime/gx2_default_controls.h"
#include "runtime/title_config.h"
#include <cstdio>
#include <cstdlib>
#include "runtime/gx2_lean.h"
#include <iterator>
#include "runtime/env_cache.h"
#include "runtime/env_parse.h"
#include "runtime/gx2_scan_convert.h"
#include "runtime/tex_preload.h"
#include "runtime/flightrec.h"
#include "runtime/gx2_runtime.h"
#include "runtime/gx2_gs_emu.h"
#include "runtime/ctx_host_keep.h"
#include "runtime/gx2_state_regions.h"
#include "runtime/gx2_list_xfer.h"
#include "runtime/frame_spike.h"
#include "runtime/cafe_cores.h"
#include "runtime/gx2_uniform_words.h"
#include "runtime/gx2_sampler_init.h"
#include "runtime/gx2_context_regs.h"
#include "runtime/gx2_depth_array.h"
#include "runtime/gx2_format.h"
#include "runtime/gx2r_resources.h"
#include "runtime/gx2_shader_program.h"
#include "runtime/gx2_tile_copy.h"
#include "runtime/gx2_dl_sampler.h"
#include "runtime/gx2_blend_constant.h"
#include "runtime/gx2_poly_offset.h"
#include "runtime/render_thread.h"
#include "runtime/display_list_retire.h"
#include "runtime/dl_slow.h"
#include <time.h>
#include "runtime/env_profile.h"
#include "runtime/env_alias.h"
#include "runtime/load_overlay.h"
#include "runtime/gx2_state_regs.h"

#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/latte_surface.h"
#include "runtime/latte_tiling.h"
#include "runtime/memory.h"
#include "runtime/latte_shader.h"
#include "runtime/pm4_shader.h"
#include "runtime/gx2_tv_mode.h"
#include "runtime/machine.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <limits>
#include <array>
#include <map>
#include <unordered_map>
#include <optional>
#include <set>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include <cmath>
#include "runtime/write_gen.h"
#include "runtime/cap_census.h"
#include "runtime/frame_phases.h"  // nxcore2free
#include "runtime/timed_park.h"    // nxcore2free: late_skip / sleeper marks
#include <chrono>
#include <thread>


namespace {
// Set as the first statement of nwiiu_apply_env_profile(), before the profile
// is applied: was NWIIU_DL_ARENA_FAST in the launch environment?
bool g_dl_arena_env_preset = false;
// NWIIU_POLYOFS_LOG=1 (diagnostic): print each distinct polygon-offset call /
// enable triple once (we do not apply GX2 polygon offset; pm-silhouette check).
bool polyofs_log_on() {
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_POLYOFS_LOG");
        return v != nullptr && v[0] == '1';
    }();
    return on;
}
void polyofs_log(const char* what, const std::vector<double>& values) {
    static std::mutex m;
    static std::set<std::string> seen;
    std::string line = std::string("POLYOFS ") + what;
    for (const double v : values) {
        char b[32];
        std::snprintf(b, sizeof b, " %g", v);
        line += b;
    }
    std::lock_guard lock(m);
    if (seen.size() < 64 && seen.insert(line).second) std::fprintf(stderr, "%s\n", line.c_str());
}
// NWIIU_ALPHA_LOG_FROM=<draw_count> (diagnostic): trace alpha-test setters and
// PS binds for 1500 draws from there (pm-silhouette: pre-pass alpha state).
bool alpha_log_window(uint64_t draws) {
    static const uint64_t from = [] {
        const char* v = std::getenv("NWIIU_ALPHA_LOG_FROM");
        return v != nullptr ? std::strtoull(v, nullptr, 10) : ~0ull;
    }();
    return draws >= from && draws < from + 1500;
}
}  // namespace

namespace nwii::runtime {
void register_h264_decoder(CafeRuntime& runtime, Machine*& machine);
namespace {
constexpr uint32_t kDefaultCommandBufferSize = 0x400000;
constexpr uint32_t kMinimumCommandBufferSize = 0x2000;
constexpr uint32_t kDisplayListCommandTokenSize = 4;
// Cafe PPC spills begin after the stack linkage words.
constexpr uint32_t kCafeStackArgumentsOffset = 8;
constexpr uint32_t kDisplayListReplayScratch = 0x50000000;
constexpr uint32_t kDisplayListReplayScratchSize = 0x10000000;
constexpr uint32_t kDefaultAppIoStackSize = 0x1000;
constexpr uint32_t kContextStateSize = 0xA100;
constexpr uint32_t kColorBufferSize = 0x9C;
constexpr uint32_t kTextureSize = 0x9C;
constexpr uint32_t kCopySurfaceDescriptorSize = 0x74;
// The renderer's shared surface reader also reads the component map at +0x84.
constexpr uint32_t kCopySurfaceReplayStride = 0x90;
constexpr uint32_t kDepthBufferSize = 0xAC;
constexpr uint32_t kDepthReplayStride = (kDepthBufferSize + 15u) & ~15u;
constexpr uint32_t kContextProfilingOffset = 0x9800;
constexpr uint32_t kContextDisplayListSizeOffset = 0x9804;
constexpr uint32_t kContextDisplayListOffset = 0x9E00;
struct LatteColorFormat {
    uint32_t register_format;
    uint32_t bytes_per_element;
    uint32_t source_format;
};

std::optional<LatteColorFormat> color_format(uint32_t format) {
    switch (format & 0x3Fu) {
    case 0x01: return LatteColorFormat{1, 1, 1};
    case 0x02: return LatteColorFormat{2, 1, 1};
    case 0x05: return LatteColorFormat{5, 2, 0};
    case 0x06: return LatteColorFormat{6, 2, 1};
    case 0x07: return LatteColorFormat{7, 2, 1};
    case 0x08: return LatteColorFormat{8, 2, 1};
    case 0x0A: return LatteColorFormat{10, 2, 1};
    case 0x0B: return LatteColorFormat{11, 2, 1};
    case 0x0C: return LatteColorFormat{12, 2, 1};
    case 0x0D: return LatteColorFormat{13, 4, 0};
    case 0x0E: return LatteColorFormat{14, 4, 0};
    case 0x0F: return LatteColorFormat{15, 4, 0};
    case 0x10: return LatteColorFormat{16, 4, 1};
    case 0x11: return LatteColorFormat{17, 4, 0};
    case 0x16: return LatteColorFormat{22, 4, 1};
    case 0x19: return LatteColorFormat{27, 4, 1};
    case 0x1A: return LatteColorFormat{26, 4, 1};
    case 0x1B: return LatteColorFormat{25, 4, 1};
    case 0x1C: return LatteColorFormat{28, 8, 0};
    case 0x1D: return LatteColorFormat{29, 8, 0};
    case 0x1E: return LatteColorFormat{30, 8, 0};
    case 0x1F: return LatteColorFormat{31, 8, 0};
    case 0x20: return LatteColorFormat{32, 8, 1};
    case 0x22: return LatteColorFormat{34, 16, 0};
    case 0x23: return LatteColorFormat{35, 16, 0};
    default: return std::nullopt;
    }
}

bool supported_surface_mode(uint32_t mode) {
    return mode == 1 || mode == 2 || mode == 4 || mode == 16;
}

// pmgrain: shared addrlib element order (runtime/latte_tiling.h).
uint32_t surface_pixel_offset(uint32_t x, uint32_t y, uint32_t pitch,
                              uint32_t mode, uint32_t swizzle,
                              uint32_t bytes_per_element) {
    return latte::tile_legacy()
               ? latte::legacy_copy_offset(x, y, pitch, mode, swizzle,
                                           bytes_per_element)
               : latte::tiled_offset(x, y, pitch, mode, swizzle,
                                     bytes_per_element);
}

std::string surface_error_reason(const char* service,
                                 const LatteSurfaceError& error) {
    return std::string{"unsupported GX2 surface layout: service="} + service +
           " mode=" + std::to_string(error.mode) +
           " format=" + std::to_string(error.format) +
           " buffering=" + std::to_string(error.buffering) +
           " error=" + std::to_string(static_cast<unsigned>(error.code));
}
uint32_t read_be32(const GuestMemory& memory, uint32_t address, uint32_t pc) {
    try {
        return memory.read32(address, pc);
    } catch (const GuestFault&) {
        // A word may span separate valid mappings that the scalar word API
        // rejects. Preserve the original byte-wise behavior and fault location.
        return (static_cast<uint32_t>(memory.read8(address, pc)) << 24) |
               (static_cast<uint32_t>(memory.read8(address + 1, pc)) << 16) |
               (static_cast<uint32_t>(memory.read8(address + 2, pc)) << 8) |
               memory.read8(address + 3, pc);
    }
}

// csrender stage 2b: guest memory with by-value descriptor copies on top. A
// read entirely inside a copied descriptor is served from the copy; every
// other access (images, writes) goes to guest memory.
class DescriptorOverlayMemory {
public:
    DescriptorOverlayMemory(GuestMemory& live,
                            const std::array<Gx2DescriptorCopy, 2>& copies)
        : live_(live), copies_(copies) {}
    const Gx2DescriptorCopy* find(uint32_t address, uint32_t size) const {
        for (const auto& copy : copies_)
            if (copy.covers(address, size)) return &copy;
        return nullptr;
    }
    void validate_range(uint32_t address, uint32_t size, uint32_t pc,
                        MemoryAccess access) const {
        if (access == MemoryAccess::read && find(address, size) != nullptr) return;
        live_.validate_range(address, size, pc, access);
    }
    uint8_t read8(uint32_t address, uint32_t pc) const {
        if (const auto* copy = find(address, 1))
            return copy->bytes[address - copy->address];
        return live_.read8(address, pc);
    }
    uint32_t read32(uint32_t address, uint32_t pc) const {
        if (const auto* copy = find(address, 4)) return copy->be32(address);
        return live_.read32(address, pc);
    }
    void read_bytes(uint32_t address, std::span<uint8_t> output, uint32_t pc) const {
        live_.read_bytes(address, output, pc);
    }
    void write_bytes(uint32_t address, std::span<const uint8_t> input, uint32_t pc) {
        live_.write_bytes(address, input, pc);
    }
    void fill(uint32_t address, uint32_t size, std::span<const uint8_t> pattern,
              uint32_t pc) {
        live_.fill(address, size, pattern, pc);
    }
    template <class Fn>
    bool visit_bytes(uint32_t address, uint64_t size, uint32_t pc, Fn&& fn) const {
        return live_.visit_bytes(address, size, pc, static_cast<Fn&&>(fn));
    }

private:
    GuestMemory& live_;
    const std::array<Gx2DescriptorCopy, 2>& copies_;
};
uint32_t read_be32(const DescriptorOverlayMemory& memory, uint32_t address,
                   uint32_t pc) {
    return memory.read32(address, pc);
}

uint8_t unorm8(uint32_t bits) {
    const float value = std::bit_cast<float>(bits);
    if (!std::isfinite(value)) {
        return 0;
    }
    return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f +
                                0.5f);
}

template <class Memory>
void clear_color_surface(Memory& memory, uint32_t descriptor,
                         const std::array<uint32_t, 4>& color, uint32_t pc) {
    memory.validate_range(descriptor, kColorBufferSize, pc,
                          MemoryAccess::read);
    const uint32_t format = read_be32(memory, descriptor + 0x14, pc);
    const uint32_t image_size = read_be32(memory, descriptor + 0x20, pc);
    const uint32_t image = read_be32(memory, descriptor + 0x24, pc);
    const ClearFill fill = clear_fill(format, color);
    if (image == 0 || image_size == 0) {
        return;
    }
    if (fill == ClearFill::zero) {
        // A zero clear has the same all-zero byte representation across GX2
        // formats, including the formats that this CPU fallback cannot pack.
        memory.fill(image, image_size, std::array<uint8_t, 1>{0}, pc);
    } else if (fill == ClearFill::r32) {
        // WUT GX2_SURFACE_FORMAT_FLOAT_R32 (0x80E) is a one-channel 32-bit
        // float target. The clear value for its R channel is the first GX2
        // color argument; store that guest word in big-endian byte order.
        const std::array<uint8_t, 4> pixel{
            static_cast<uint8_t>(color[0] >> 24),
            static_cast<uint8_t>(color[0] >> 16),
            static_cast<uint8_t>(color[0] >> 8),
            static_cast<uint8_t>(color[0])};
        memory.fill(image, image_size, pixel, pc);
    } else if (fill == ClearFill::r8) {
        // GX2_SURFACE_FORMAT_UNORM_R8 stores only the red channel per pixel.
        memory.fill(image, image_size,
                    std::array<uint8_t, 1>{unorm8(color[0])}, pc);
    } else if (fill == ClearFill::rg8) {
        // GX2 two-channel 8-bit surfaces store the red and green values.
        memory.fill(image, image_size,
                    std::array<uint8_t, 2>{unorm8(color[0]),
                                           unorm8(color[1])},
                    pc);
    } else if (fill == ClearFill::rgba8 || fill == ClearFill::bgra8) {
        std::array<uint8_t, 4> pixel{
            unorm8(color[0]), unorm8(color[1]), unorm8(color[2]),
            unorm8(color[3])};
        if (fill == ClearFill::bgra8) {
            std::swap(pixel[0], pixel[2]);
        }
        memory.fill(image, image_size, pixel, pc);
    } else {
        static int logged = 0;
        if (logged++ < 8) {
            std::fprintf(stderr,
                         "GX2ClearColor skipped: desc=%08X format=%08X "
                         "image=%08X size=%08X\n",
                         descriptor, format, image, image_size);
        }
        return;
    }
}
void bind_uniform_block(
    GuestMemory& memory, uint32_t index, uint32_t size, uint32_t address,
    uint32_t pc,
    std::array<Gx2UniformBlockState, 16>& blocks) {
    if (index >= blocks.size()) {
        throw GuestFault("invalid GX2 uniform block", address, size, pc,
                         MemoryAccess::read);
    }
    if (size == 0) {
        // Twilight Princess HD unbinds a slot with (location, 0, NULL); on
        // hardware this only writes the resource registers (as Cemu).
        blocks[index] = {};
        return;
    }
    memory.validate_range(address, size, pc, MemoryAccess::read);
    blocks[index] = {true, address, size};
}

template <std::size_t Count>
void bind_texture(GuestMemory& memory, uint32_t descriptor, uint32_t unit,
                  uint32_t pc,
                  std::array<uint32_t, Count>& addresses,
                  Gx2TextureBindings& bindings, bool async_render) {
    if (unit >= addresses.size()) {
        throw GuestFault("invalid GX2 texture unit", unit, 4, pc,
                         MemoryAccess::read);
    }
    if (descriptor != 0) {
        memory.validate_range(descriptor, kTextureSize, pc,
                              MemoryAccess::read);
    }
    if (descriptor && NWII_CACHED_GETENV("NWIIU_TEXTURE_BIND_TRACE")) {
        std::fprintf(stderr, "TEX-BIND unit=%u descriptor=%08X image=%08X %ux%u format=%X\n",
                     unit, descriptor, memory.read32(descriptor + 0x24, pc),
                     memory.read32(descriptor + 4, pc), memory.read32(descriptor + 8, pc),
                     memory.read32(descriptor + 0x14, pc));
    }
    // GX2 sets texture registers immediately. Keep the image in guest memory.
    // The asynchronous capture paths use a separate image-range planner.
    static const bool by_value = [] {
        const char* v = std::getenv("NWIIU_TEXTURE_VALUE");
        return v && v[0] == '1' && !v[1];
    }();
    if (by_value && !async_render) {
        Gx2DescriptorCopy copy{};
        static_assert(kTextureSize <= Gx2DescriptorCopy::kMaxBytes);
        if (descriptor != 0) {
            copy.address = descriptor;
            copy.size = kTextureSize;
            memory.read_bytes(descriptor, std::span{copy.bytes}.first(kTextureSize), pc);
        }
        bindings.set(unit, copy);
    }
    addresses[unit] = descriptor;
}
void bind_attrib_buffer(GuestMemory& memory, uint32_t index, uint32_t size,
                        uint32_t stride, uint32_t address, uint32_t pc,
                        std::array<Gx2AttribBufferState, 16>& buffers) {
    if (index >= buffers.size()) {
        throw GuestFault("invalid GX2 attribute buffer", address, size, pc,
                         MemoryAccess::read);
    }
    if (size == 0) {
        // Twilight Princess HD clears a slot with (index, 0, stride, NULL);
        // like an empty uniform block this only writes registers (Cemu).
        buffers[index] = {};
        return;
    }
    {
        // sogpu: binding a vertex buffer is a GPU read (the draw fetches it on the
        // render thread, ordered after the SO job that wrote it), not guest CPU data
        // access. Replayed display lists (GX2DirectCallDisplayList, pc C00052A0) bind
        // stream-out outputs this way right after the SO draw (memory_watch.h).
        const WatchQuiet quiet;
        memory.validate_range(address, size, pc, MemoryAccess::read);
    }
    buffers[index] = {true, address, size, stride};
}
void bind_shader(GuestMemory& memory, uint32_t address, uint32_t bytes,
                  uint32_t pc, uint32_t& binding) {
    memory.validate_range(address, bytes, pc, MemoryAccess::read);
    binding = address;
}
void write_be16(GuestMemory& memory, uint32_t address, uint16_t value,
                uint32_t pc) {
    memory.write8(address, static_cast<uint8_t>(value >> 8), pc);
    memory.write8(address + 1, static_cast<uint8_t>(value), pc);
}
void write_be32(GuestMemory& memory, uint32_t address, uint32_t value,
                uint32_t pc) {
    memory.write8(address, static_cast<uint8_t>(value >> 24), pc);
    memory.write8(address + 1, static_cast<uint8_t>(value >> 16), pc);
    memory.write8(address + 2, static_cast<uint8_t>(value >> 8), pc);
    memory.write8(address + 3, static_cast<uint8_t>(value), pc);
}
void write_le32(GuestMemory& memory, uint32_t address, uint32_t value,
                uint32_t pc) {
    memory.write8(address, static_cast<uint8_t>(value), pc);
    memory.write8(address + 1, static_cast<uint8_t>(value >> 8), pc);
    memory.write8(address + 2, static_cast<uint8_t>(value >> 16), pc);
    memory.write8(address + 3, static_cast<uint8_t>(value >> 24), pc);
}
void clear_range(GuestMemory& memory, uint32_t address, uint32_t size,
                 uint32_t pc) {
    for (uint32_t offset = 0; offset < size; ++offset) {
        memory.write8(address + offset, 0, pc);
    }
}
// tphd-gx2 NWIIU_EABI_STACK_ARGS: the 9th and later integer arguments of an
// import are read where the Cafe (PPC EABI) caller stores them, r1+8, r1+12,
// ... Every call site of GX2SetDepthStencilControl, GX2SetPolygonControl and
// GX2CopySurfaceEx in Twilight Princess HD, Color Splash and Wind Waker HD
// stores them there (stw rN, 8..24(r1) before the bl); FSReadFileWithPos
// already reads its 9th argument at r1+8. Default on since upstream 203ec86
// made r1+8 unconditional; NWIIU_EABI_STACK_ARGS=0 keeps the legacy r1+40
// slots (the caller's locals: the front stencil fail op, the four back-face
// stencil ops and the point/line polygon-offset enable), for a title whose
// shipped pipeline list still carries those raster keys. Value = byte offset
// of argument 9.
uint32_t parse_stack_arg_offset(const char* value) {
    return value != nullptr && value[0] == '0' ? 40u : kCafeStackArgumentsOffset;
}

template <size_t Count>
std::array<uint32_t, Count> integer_arguments(const CPUContext& cpu,
                                              GuestMemory& memory,
                                              uint32_t stack_offset = kCafeStackArgumentsOffset) {
    std::array<uint32_t, Count> args{};
    constexpr size_t register_count = Count < 8 ? Count : 8;
    for (size_t index = 0; index < register_count; ++index) {
        args[index] = cpu.gpr[3 + index];
    }
    if constexpr (Count > 8) {
        constexpr uint32_t stack_bytes = (Count - 8) * sizeof(uint32_t);
        const auto stack_address =
            static_cast<uint64_t>(cpu.gpr[1]) + stack_offset;
        if (stack_address + stack_bytes > 0x100000000ull) {
            throw GuestFault("invalid Cafe stack argument area", cpu.gpr[1],
                             stack_bytes, cpu.pc, MemoryAccess::read);
        }
        memory.validate_range(static_cast<uint32_t>(stack_address), stack_bytes,
                              cpu.pc, MemoryAccess::read);
        for (size_t index = 8; index < Count; ++index) {
            args[index] = read_be32(
                memory,
                static_cast<uint32_t>(stack_address + (index - 8) * 4),
                cpu.pc);
        }
    }
    return args;
}
template <size_t Count>
std::array<uint32_t, Count> float_arguments(const CPUContext& cpu) {
    std::array<uint32_t, Count> args{};
    for (size_t index = 0; index < Count; ++index) {
        const auto value = std::bit_cast<double>(cpu.fpr[1 + index][0]);
        args[index] = std::bit_cast<uint32_t>(static_cast<float>(value));
    }
    return args;
}
void apply_default_state(Gx2State& state) {
    state.depth_stencil =
        {true, {1, 1, 1, 0, 0, 7, 2, 2, 2, 7, 2, 2, 2}};
    state.stencil_mask = {true, {0xFF, 0xFF, 1, 0xFF, 0xFF, 1}};
    state.polygon_control = {true, {0, 0, 0, 0, 2, 2, 0, 0, 0}};
    state.color_control = {true, {0xCC, 0, 0, 1}};
    for (uint32_t target = 0; target < state.blend_controls.size(); ++target) {
        state.blend_controls[target] =
            {true, {target, 4, 5, 0, 1, 4, 5, 0}};
    }
    state.blend_constant = {true, {0, 0, 0, 0}};
    state.alpha_test = {true, {0, 1, 0}};
    state.target_channel_masks =
        {true, {0xF, 0xF, 0xF, 0xF, 0xF, 0xF, 0xF, 0xF}};
    state.alpha_to_mask = {true, {0, 0}};
    state.default_state_initialized = true;
}

// Source: Decaf gx2_fetchshader.cpp GX2CalcFetchShaderSizeEx, NoTessellation
// path (the only fetch-shader type the WWHD title-screen trace reaches).
// Latte instruction sizes (latte_instructions.h): ControlFlowInst 8,
// VertexFetchInst 16.
uint32_t calc_fetch_shader_size(uint32_t attribs) {
    const uint32_t fetches = attribs;
    const uint32_t cf_insts = (fetches + 15u) / 16u + 1u;
    const uint32_t aligned = (8u * cf_insts + 15u) & ~15u;
    return 16u * fetches + aligned;
}

// Latte SQ instruction-word encoders and GX2 attribute-format tables, source-
// verified against Decaf gx2_fetchshader.cpp / gx2_format.cpp and
// latte_instructions.h / latte_enum_sq.h bit layouts.
constexpr uint32_t set_field(uint32_t word, uint32_t value, uint32_t shift,
                             uint32_t width) {
    const uint32_t mask = width >= 32u ? 0xFFFFFFFFu : ((1u << width) - 1u);
    return word | ((value & mask) << shift);
}

// GX2AttribFormat: low five bits select the component layout (gx2_enum.h
// GX2AttribFormatType); the high bits carry INTEGER/SIGNED/SCALED flags.
constexpr uint32_t kAttribInteger = 0x100;
constexpr uint32_t kAttribSigned = 0x200;
constexpr uint32_t kAttribScaled = 0x800;

uint32_t attrib_format_bits(uint32_t format, uint32_t pc) {
    switch (format & 0x1Fu) {
    case 0x00: case 0x01:
        return 8;
    case 0x02: case 0x03: case 0x04:
        return 16;
    case 0x05: case 0x06: case 0x07: case 0x08: case 0x09:
    case 0x0A: case 0x0B:
        return 32;
    case 0x0C: case 0x0D: case 0x0E: case 0x0F:
        return 64;
    case 0x10: case 0x11:
        return 96;
    case 0x12: case 0x13:
        return 128;
    default:
        throw GuestFault("invalid GX2 attribute format", format, 4, pc,
                         MemoryAccess::read);
    }
}

// SQ_DATA_FORMAT (latte_enum_sq.h) for each GX2AttribFormatType.
uint32_t attrib_data_format(uint32_t format, uint32_t pc) {
    switch (format & 0x1Fu) {
    case 0x00: return 1;   // FMT_8
    case 0x01: return 2;   // FMT_4_4
    case 0x02: return 5;   // FMT_16
    case 0x03: return 6;   // FMT_16_FLOAT
    case 0x04: return 7;   // FMT_8_8
    case 0x05: return 13;  // FMT_32
    case 0x06: return 14;  // FMT_32_FLOAT
    case 0x07: return 15;  // FMT_16_16
    case 0x08: return 16;  // FMT_16_16_FLOAT
    case 0x09: return 22;  // FMT_10_11_11_FLOAT
    case 0x0A: return 26;  // FMT_8_8_8_8
    // GX2 TYPE_10_10_10_2 is R10 G10 B10 A2 with R in the low bits: Latte
    // FMT_2_10_10_10 (0x19), as in Cemu's GX2 fetch-format table and in the
    // fetch microcode the games build themselves (Wind Waker HD: 0x19 in
    // every 10_10_10_2 attribute). 0x1B (FMT_10_10_10_2) is the reversed
    // packing, and the renderer has no vertex path for it.
    case 0x0B: return 25;  // FMT_2_10_10_10
    case 0x0C: return 29;  // FMT_32_32
    case 0x0D: return 30;  // FMT_32_32_FLOAT
    case 0x0E: return 31;  // FMT_16_16_16_16
    case 0x0F: return 32;  // FMT_16_16_16_16_FLOAT
    case 0x10: return 47;  // FMT_32_32_32
    case 0x11: return 48;  // FMT_32_32_32_FLOAT
    case 0x12: return 34;  // FMT_32_32_32_32
    case 0x13: return 35;  // FMT_32_32_32_32_FLOAT
    default:
        throw GuestFault("invalid GX2 attribute format", format, 4, pc,
                         MemoryAccess::read);
    }
}

// Format-implied SQ_ENDIAN (getAttribFormatSwapMode -> getSwapModeEndian,
// which is an identity map for None/8In16/8In32). Used when the attribute
// requests GX2EndianSwapMode::Default (3).
uint32_t attrib_format_endian(uint32_t format, uint32_t pc) {
    switch (format & 0x1Fu) {
    case 0x00: case 0x01: case 0x04: case 0x0A:
        return 0;  // SQ_ENDIAN::NONE
    case 0x02: case 0x03: case 0x07: case 0x08: case 0x0E: case 0x0F:
        return 1;  // SQ_ENDIAN::SWAP_8IN16
    case 0x05: case 0x06: case 0x09: case 0x0B: case 0x0C: case 0x0D:
    case 0x10: case 0x11: case 0x12: case 0x13:
        return 2;  // SQ_ENDIAN::SWAP_8IN32
    default:
        throw GuestFault("invalid GX2 attribute format", format, 4, pc,
                         MemoryAccess::read);
    }
}

// Source: Decaf gx2_fetchshader.cpp GX2InitFetchShaderEx, NoTessellation /
// Discrete path (the only fetch-shader configuration the WWHD title-screen
// trace reaches). Emits one VTX clause of vertex-fetch instructions plus a
// VTX_TC + RETURN control-flow clause, byte-identical to the deterministic
// program Decaf generates, and fills the GX2FetchShader struct per WUT.
void init_fetch_shader(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t fetch_shader = cpu.gpr[3];
    const uint32_t buffer = cpu.gpr[4];
    const uint32_t attrib_count = cpu.gpr[5];
    const uint32_t attribs = cpu.gpr[6];
    const uint32_t type = cpu.gpr[7];
    const uint32_t tess_mode = cpu.gpr[8];
    const uint32_t pc = cpu.pc;

    // GX2FetchShaderType::NoTessellation and GX2TessellationMode::Discrete are
    // both value 0; any other configuration is unimplemented and faults loudly
    // rather than emitting an unverified program (matches Decaf's decaf_abort).
    if (type != 0) {
        throw GuestFault("unsupported GX2 tessellated fetch-shader type", type,
                         4, pc, MemoryAccess::read);
    }
    if (tess_mode != 0) {
        throw GuestFault("unsupported GX2 fetch-shader tessellation mode",
                         tess_mode, 4, pc, MemoryAccess::read);
    }

    const uint32_t size = calc_fetch_shader_size(attrib_count);
    const uint32_t fetch_count = attrib_count;
    const uint32_t cf_count = (fetch_count + 15u) / 16u + 1u;
    const uint32_t cf_size = cf_count * 8u;
    const uint32_t fetch_offset = (cf_size + 15u) & ~15u;

    // Preflight every guest range before any write so a fault is atomic.
    memory.validate_range(fetch_shader, 0x20, pc, MemoryAccess::write);
    memory.validate_range(buffer, size, pc, MemoryAccess::write);
    if (attrib_count != 0) {
        memory.validate_range(attribs, attrib_count * 0x20u, pc,
                              MemoryAccess::read);
    }

    // Build the program into a staging buffer, committed only after all
    // attribute reads succeed (an invalid format faults mid-build, atomically).
    std::vector<uint32_t> words(size / 4u, 0u);
    uint32_t num_divisors = 0;
    std::array<uint32_t, 2> divisors{0, 0};

    uint32_t fetch_word = fetch_offset / 4u;
    for (uint32_t i = 0; i < attrib_count; ++i) {
        const uint32_t entry = attribs + i * 0x20u;
        const uint32_t location = read_be32(memory, entry + 0x00, pc);
        const uint32_t attr_buffer = read_be32(memory, entry + 0x04, pc);
        const uint32_t offset = read_be32(memory, entry + 0x08, pc);
        const uint32_t format = read_be32(memory, entry + 0x0C, pc);
        const uint32_t attr_type = read_be32(memory, entry + 0x10, pc);
        const uint32_t alu_divisor = read_be32(memory, entry + 0x14, pc);
        const uint32_t mask = read_be32(memory, entry + 0x18, pc);
        const uint32_t endian_swap = read_be32(memory, entry + 0x1C, pc);

        // Buffer 16 is a tessellation control channel with no emitted fetch;
        // the NoTessellation path never uses it, but skip it faithfully.
        if (attr_buffer == 16) {
            continue;
        }

        // SQ_VTX_WORD0: SEMANTIC fetch from a VS attribute resource
        // (BUFFER_ID = VS_ATTRIB_RESOURCE_0 + buffer - VS_TEX_RESOURCE_0).
        uint32_t word0 = 0;
        word0 = set_field(word0, 1u, 0, 5);                 // VTX_INST SEMANTIC
        word0 = set_field(word0, 0x140u + attr_buffer - 0xA0u, 8, 8);  // BUFFER_ID
        if (attr_type != 0) {
            // Per-instance fetch: select the divisor lane (SQ_SEL W/Y/Z) and
            // accumulate up to two custom divisors into the shader.
            uint32_t sel_x = 0;  // SQ_SEL::SEL_X
            if (alu_divisor == 1) {
                sel_x = 3;  // SEL_W
            } else if (num_divisors >= 1 && alu_divisor == divisors[0]) {
                sel_x = 1;  // SEL_Y
            } else if (num_divisors >= 2 && alu_divisor == divisors[1]) {
                sel_x = 2;  // SEL_Z
            } else if (num_divisors < divisors.size()) {
                divisors[num_divisors] = alu_divisor;
                if (num_divisors == 0) {
                    sel_x = 1;  // SEL_Y
                } else if (num_divisors == 1) {
                    sel_x = 2;  // SEL_Z
                }
                ++num_divisors;
            }
            word0 = set_field(word0, 1u, 5, 2);      // FETCH_TYPE INSTANCE_DATA
            word0 = set_field(word0, sel_x, 24, 2);  // SRC_SEL_X
        } else {
            // Per-vertex fetch: IndexMapNoTess[0] = { GPR 0, channel X }.
            word0 = set_field(word0, 0u, 16, 7);  // SRC_GPR
            word0 = set_field(word0, 0u, 24, 2);  // SRC_SEL_X = SEL_X
        }
        word0 = set_field(word0, attrib_format_bits(format, pc) / 8u - 1u, 26, 6);

        // SQ_VTX_WORD1 (shares the word with SQ_VTX_WORD1_GPR::DST_GPR).
        uint32_t word1 = 0;
        word1 = set_field(word1, location, 0, 7);          // DST_GPR
        word1 = set_field(word1, (mask >> 24) & 0x7u, 9, 3);   // DST_SEL_X
        word1 = set_field(word1, (mask >> 16) & 0x7u, 12, 3);  // DST_SEL_Y
        word1 = set_field(word1, (mask >> 8) & 0x7u, 15, 3);   // DST_SEL_Z
        word1 = set_field(word1, mask & 0x7u, 18, 3);          // DST_SEL_W
        word1 = set_field(word1, attrib_data_format(format, pc), 22, 6);
        uint32_t num_format = 0;  // SQ_NUM_FORMAT::NORM
        if (format & kAttribScaled) {
            num_format = 2;  // SCALED
        } else if (format & kAttribInteger) {
            num_format = 1;  // INT
        }
        const uint32_t format_comp = (format & kAttribSigned) ? 1u : 0u;
        word1 = set_field(word1, num_format, 28, 2);
        word1 = set_field(word1, format_comp, 30, 1);

        // SQ_VTX_WORD2: byte offset, endian swap, mega-fetch flag.
        uint32_t word2 = 0;
        word2 = set_field(word2, offset, 0, 16);
        const uint32_t endian = endian_swap == 3u
                                    ? attrib_format_endian(format, pc)
                                    : (endian_swap & 0x3u);
        word2 = set_field(word2, endian, 16, 2);  // ENDIAN_SWAP
        word2 = set_field(word2, 1u, 19, 1);       // MEGA_FETCH

        words[fetch_word + 0] = word0;
        words[fetch_word + 1] = word1;
        words[fetch_word + 2] = word2;
        words[fetch_word + 3] = 0;  // padding
        fetch_word += 4;
    }

    // VTX_TC control-flow clause: one per 16 vertex fetches (barrier is 0 on
    // the NoTessellation path).
    uint32_t cf_word = 0;
    for (uint32_t i = 0; i + 1 < cf_count && fetch_count != 0; ++i) {
        uint32_t fetches = 16u;
        if (fetch_count < (i + 1u) * 16u) {
            fetches = fetch_count % 16u;
        }
        uint32_t word0 = (fetch_offset + 16u * i * 16u) / 8u;  // ADDR (>> 3)
        uint32_t word1 = 0;
        word1 = set_field(word1, (fetches - 1u) & 0x7u, 10, 3);       // COUNT
        word1 = set_field(word1, ((fetches - 1u) >> 3) & 0x1u, 19, 1);  // COUNT_3
        word1 = set_field(word1, 3u, 23, 7);  // CF_INST VTX_TC
        words[cf_word + 0] = word0;
        words[cf_word + 1] = word1;
        cf_word += 2;
    }

    // Terminating RETURN control-flow instruction with a barrier.
    {
        uint32_t word1 = 0;
        word1 = set_field(word1, 0x14u, 23, 7);  // CF_INST RETURN
        word1 = set_field(word1, 1u, 31, 1);      // BARRIER
        words[cf_word + 0] = 0;
        words[cf_word + 1] = word1;
    }

    // Commit the program as little-endian Latte machine words.
    for (uint32_t i = 0; i < words.size(); ++i) {
        write_le32(memory, buffer + i * 4u, words[i], pc);
    }

    // Fill the GX2FetchShader struct (big-endian be2_val ABI). NoTessellation
    // uses 0 GPRs, so SQ_PGM_RESOURCES_FS::NUM_GPRS (bits 0-7) clears while any
    // other bits the caller left in the register are preserved.
    const uint32_t regs = read_be32(memory, fetch_shader + 0x04, pc);
    write_be32(memory, fetch_shader + 0x00, type, pc);          // type
    write_be32(memory, fetch_shader + 0x04, regs & ~0xFFu, pc);  // sq_pgm_resources_fs
    write_be32(memory, fetch_shader + 0x08, size, pc);          // size
    write_be32(memory, fetch_shader + 0x0C, buffer, pc);        // data
    write_be32(memory, fetch_shader + 0x10, attrib_count, pc);  // attribCount
    write_be32(memory, fetch_shader + 0x14, num_divisors, pc);  // numDivisors
    write_be32(memory, fetch_shader + 0x18, divisors[0], pc);   // divisors[0]
    write_be32(memory, fetch_shader + 0x1C, divisors[1], pc);   // divisors[1]
}

// Source: Decaf gx2_sampler.cpp GX2InitSampler + latte_registers_sq.h
// SQ_TEX_SAMPLER_WORD{0,1,2}_N bitfields. Packs the three deterministic
// Latte sampler-register words Decaf computes into the GX2Sampler struct
// (three be2_val<> words at offsets 0x00/0x04/0x08, struct size 0x0C).
void init_sampler(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t sampler = cpu.gpr[3];
    const uint32_t clamp_mode = cpu.gpr[4];    // GX2TexClampMode
    const uint32_t min_mag_filter = cpu.gpr[5];  // GX2TexXYFilterMode
    const uint32_t pc = cpu.pc;

    // WORD0: CLAMP_X/Y/Z (bits 0/3/6, 3 bits each) = clampMode;
    // XY_MAG_FILTER (bits 9-11), XY_MIN_FILTER (bits 12-14) = minMagFilter.
    // The GX2 enum values are stored verbatim (static_cast to the SQ enum).
    uint32_t word0 = 0;
    word0 = set_field(word0, clamp_mode, 0, 3);        // CLAMP_X
    word0 = set_field(word0, clamp_mode, 3, 3);        // CLAMP_Y
    word0 = set_field(word0, clamp_mode, 6, 3);        // CLAMP_Z
    word0 = set_field(word0, min_mag_filter, 9, 3);    // XY_MAG_FILTER
    word0 = set_field(word0, min_mag_filter, 12, 3);   // XY_MIN_FILTER
    // zgfx3 NWIIU_SAMPLER_INIT_DEFAULTS: Cemu's defaults (Z / MIP filter POINT,
    // TEX_ARRAY_OVERRIDE); off = the decaf words above.
    word0 |= sampler_init_default_bits(sampler_init_defaults_enabled());

    // WORD1: MAX_LOD (bits 10-19) = fixed_from_data<ufixed_4_6_t>(1023),
    // i.e. the raw 10-bit fixed-point representation 1023. MIN_LOD/LOD_BIAS 0.
    uint32_t word1 = 0;
    word1 = set_field(word1, 1023u, 10, 10);           // MAX_LOD

    // WORD2: TYPE (bit 31) = true.
    uint32_t word2 = 0;
    word2 = set_field(word2, 1u, 31, 1);               // TYPE

    // Preflight the full struct-out range so a fault is atomic (no write).
    memory.validate_range(sampler, 0x0C, pc, MemoryAccess::write);

    // be2_val<> words: big-endian, matching the GX2Sampler struct ABI.
    write_be32(memory, sampler + 0x00, word0, pc);
    write_be32(memory, sampler + 0x04, word1, pc);
    write_be32(memory, sampler + 0x08, word2, pc);
}

// Source: Decaf gx2_contextstate.cpp GX2GetContextStateDisplayList +
// gx2_contextstate.h GX2ContextState layout. Returns the address of the
// context state's shadow display list (struct offset 0x9E00) and its recorded
// size (offset 0x9804) through the two optional out-pointers. NULL out-
// pointers are skipped, matching Decaf's `if (outX)` guards.
void get_context_state_display_list(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t state = cpu.gpr[3];
    const uint32_t out_display_list = cpu.gpr[4];
    const uint32_t out_size = cpu.gpr[5];
    const uint32_t pc = cpu.pc;

    // Preflight every guest access before writing so a fault is atomic.
    if (out_display_list != 0) {
        memory.validate_range(out_display_list, 4, pc, MemoryAccess::write);
    }
    uint32_t size = 0;
    if (out_size != 0) {
        memory.validate_range(state + kContextDisplayListSizeOffset, 4, pc,
                              MemoryAccess::read);
        memory.validate_range(out_size, 4, pc, MemoryAccess::write);
        size = read_be32(memory, state + kContextDisplayListSizeOffset, pc);
    }

    if (out_display_list != 0) {
        write_be32(memory, out_display_list,
                   state + kContextDisplayListOffset, pc);
    }
    if (out_size != 0) {
        write_be32(memory, out_size, size, pc);
    }
}

// Decaf's R600 AddrLib ComputeHtileInfo for 8x8 blocks on Latte:
// 32 bits per block, 256x256 metadata tiles, 4 KiB size alignment.
void calc_depth_buffer_hiz_info(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t depth_buffer = cpu.gpr[3];
    const uint32_t out_size = cpu.gpr[4];
    const uint32_t out_alignment = cpu.gpr[5];
    const uint32_t pc = cpu.pc;
    const uint64_t pitch =
        (uint64_t{read_be32(memory, depth_buffer + 0x3C, pc)} + 0xFF) &
        ~uint64_t{0xFF};
    const uint64_t height =
        (uint64_t{read_be32(memory, depth_buffer + 0x08, pc)} + 0xFF) &
        ~uint64_t{0xFF};
    const uint64_t slices =
        read_be32(memory, depth_buffer + 0x0C, pc);
    if ((pitch != 0 &&
         height > std::numeric_limits<uint64_t>::max() / pitch) ||
        (pitch * height != 0 &&
         slices > std::numeric_limits<uint64_t>::max() / (pitch * height))) {
        throw GuestFault("GX2 HiZ size overflow", depth_buffer, 0xAC, pc,
                         MemoryAccess::read);
    }
    const uint64_t bytes = pitch * height * slices / 16;
    const uint64_t aligned = (bytes + 0xFFF) & ~uint64_t{0xFFF};
    if (aligned > std::numeric_limits<uint32_t>::max()) {
        throw GuestFault("GX2 HiZ size overflow", depth_buffer, 0xAC, pc,
                         MemoryAccess::read);
    }

    memory.validate_range(depth_buffer + 0x84, 4, pc, MemoryAccess::write);
    if (out_size != 0) {
        memory.validate_range(out_size, 4, pc, MemoryAccess::write);
    }
    if (out_alignment != 0) {
        memory.validate_range(out_alignment, 4, pc, MemoryAccess::write);
    }
    write_be32(memory, depth_buffer + 0x84,
               static_cast<uint32_t>(aligned), pc);
    if (out_size != 0) {
        write_be32(memory, out_size, static_cast<uint32_t>(aligned), pc);
    }
    if (out_alignment != 0) {
        write_be32(memory, out_alignment, 0x200, pc);
    }
}

// Source: Decaf gx2_surface.cpp GX2CalcSurfaceSizeAndAlignment. Reads the guest
// GX2Surface (WUT gx2/surface.h layout, size 0x74), computes the AddrLib size /
// alignment / pitch / resolved tile mode via latte_surface, and writes the
// computed fields back big-endian after validating the full struct range so a
// fault is atomic. Unreached tile-mode/format/feature combos throw a structured
// unsupported stop rather than guessing.
void calc_surface_size_and_alignment(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t address = cpu.gpr[3];
    const uint32_t pc = cpu.pc;

    LatteSurfaceDescriptor descriptor{
        read_be32(memory, address + 0x00, pc),  // dim
        read_be32(memory, address + 0x04, pc),  // width
        read_be32(memory, address + 0x08, pc),  // height
        read_be32(memory, address + 0x0C, pc),  // depth
        read_be32(memory, address + 0x10, pc),  // mipLevels
        read_be32(memory, address + 0x14, pc),  // format
        read_be32(memory, address + 0x18, pc),  // aa
        read_be32(memory, address + 0x1C, pc),  // use
        read_be32(memory, address + 0x30, pc),  // tileMode
        read_be32(memory, address + 0x34, pc),  // swizzle
    };

    const auto result = calculate_surface_size_and_alignment(descriptor);
    if (const auto* error = std::get_if<LatteSurfaceComputeError>(&result)) {
        throw GuestFault(
            std::string{"unsupported GX2 surface layout: "} +
                "dim=" + std::to_string(error->dim) +
                " format=" + std::to_string(error->format) +
                " aa=" + std::to_string(error->aa) +
                " tileMode=" + std::to_string(error->tile_mode) +
                " mipLevels=" + std::to_string(error->mip_levels) +
                " width=" + std::to_string(descriptor.width) +
                " height=" + std::to_string(descriptor.height) +
                " depth=" + std::to_string(descriptor.depth) +
                " use=" + std::to_string(descriptor.use) +
                " error=" + std::to_string(static_cast<unsigned>(error->code)),
            address, 0x74, pc, MemoryAccess::read);
    }
    const auto& layout = std::get<LatteSurfaceLayout>(result);
    // wwhd5 NWIIU_SURFACE_TRACE=<n> (diagnostic, default off): the first n
    // calls with the caller's lr, to find the code that picks a render size.
    {
        static const long trace_left_init = [] {
            const char* v = std::getenv("NWIIU_SURFACE_TRACE");
            return v != nullptr ? std::strtol(v, nullptr, 10) : 0L;
        }();
        static long trace_left = trace_left_init;
        if (trace_left > 0) {
            --trace_left;
            std::fprintf(stderr,
                         "GX2-SURFACE dim=%u %ux%ux%u mips=%u fmt=%X aa=%u use=%X tile=%u -> "
                         "size=%X align=%X pitch=%u lr=%08X\n",
                         descriptor.dim, descriptor.width, descriptor.height, descriptor.depth,
                         layout.mip_levels, descriptor.format, descriptor.aa, descriptor.use,
                         descriptor.tile_mode, layout.image_size, layout.alignment, layout.pitch,
                         cpu.lr);
        }
    }

    // Preflight the full struct range so no field is written on a fault.
    memory.validate_range(address, 0x74, pc, MemoryAccess::write);

    write_be32(memory, address + 0x10, layout.mip_levels, pc);   // mipLevels
    write_be32(memory, address + 0x20, layout.image_size, pc);   // imageSize
    write_be32(memory, address + 0x28, layout.mipmap_size, pc);  // mipmapSize
    write_be32(memory, address + 0x30, layout.tile_mode, pc);    // tileMode
    write_be32(memory, address + 0x34, layout.swizzle, pc);      // swizzle
    write_be32(memory, address + 0x38, layout.alignment, pc);    // alignment
    write_be32(memory, address + 0x3C, layout.pitch, pc);        // pitch
    for (size_t index = 0; index < layout.mip_level_offsets.size(); ++index) {
        write_be32(memory, address + 0x40 + static_cast<uint32_t>(index * 4),
                   layout.mip_level_offsets[index], pc);
    }
}
// The color copy scales; the depth copy preserves top-left coordinates.
// Each instantiation keeps two bounded geometry plans per caller thread.
template <bool Scaled>
bool copy_surface_from_table(const std::array<uint32_t, 13>& key,
                             std::span<const uint8_t> src_bytes,
                             std::span<uint8_t> dst_bytes,
                             uint32_t source_image, uint32_t pc,
                             const char* fault_reason) {
    const auto& [source_width, source_height, source_pitch, source_mode,
                 source_swizzle, source_image_size, destination_width,
                 destination_height, destination_pitch, destination_mode,
                 destination_swizzle, destination_image_size,
                 bytes_per_element] = key;
    if (NWII_CACHED_GETENV("NWIIU_SURFACE_COPY_TABLE") == nullptr ||
        uint64_t{destination_width} * destination_height > 2u * 1024u * 1024u)
        return false;
    // Cache geometry only: source/destination pixels remain freshly staged
    // on every call, including when the guest rewrites the same image.
    using Key = std::array<uint32_t, 13>;
    struct Plan {
        Key key{};
        std::vector<std::pair<uint32_t, uint32_t>> offsets;
        struct Run { uint32_t source, destination, bytes; };
        std::vector<Run> runs;
    };
    // Two bounded plans per caller thread; no cross-runtime shared state.
    static thread_local std::array<Plan, 2> plans;
    static thread_local unsigned next_plan = 0;
    Plan* plan = nullptr;
    for (auto& entry : plans) {
        if (entry.key == key && (!entry.offsets.empty() || !entry.runs.empty())) plan = &entry;
    }
    if (plan == nullptr) {
        Plan built;
        built.key = key;
        built.offsets.reserve(size_t{destination_width} * destination_height);
        for (uint32_t y = 0; y < destination_height; ++y) {
            const uint32_t sy = Scaled ? uint64_t{source_height} * y / destination_height : y;
            for (uint32_t x = 0; x < destination_width; ++x) {
                const uint32_t sx = Scaled ? uint64_t{source_width} * x / destination_width : x;
                const uint32_t src = surface_pixel_offset(
                    sx, sy, source_pitch, source_mode, source_swizzle,
                    bytes_per_element);
                const uint32_t dst = surface_pixel_offset(
                    x, y, destination_pitch, destination_mode,
                    destination_swizzle, bytes_per_element);
                if (uint64_t{src} + bytes_per_element > source_image_size ||
                    uint64_t{dst} + bytes_per_element > destination_image_size) {
                    throw GuestFault(fault_reason,
                                     source_image + src, bytes_per_element,
                                     pc, MemoryAccess::read);
                }
                built.offsets.emplace_back(src, dst);
            }
        }
        if (!Scaled || (source_width == destination_width &&
                        source_height == destination_height)) {
            // Equal-size color copies also preserve coordinates, so they can
            // use the same contiguous runs as depth copies.
            // Source bytes are immutable during this staged copy. Ordering by
            // destination joins physically adjacent tiled pixels while leaving
            // destination padding untouched.
            std::sort(built.offsets.begin(), built.offsets.end(),
                      [](const auto& a, const auto& b) { return a.second < b.second; });
            for (const auto& [src, dst] : built.offsets) {
                if (!built.runs.empty() &&
                    built.runs.back().source + built.runs.back().bytes == src &&
                    built.runs.back().destination + built.runs.back().bytes == dst) {
                    built.runs.back().bytes += bytes_per_element;
                } else {
                    built.runs.push_back({src, dst, bytes_per_element});
                }
            }
            built.offsets.clear();
            built.offsets.shrink_to_fit();
        }
        plan = &plans[next_plan];
        *plan = std::move(built);
        next_plan ^= 1;
    }
    if (!plan->runs.empty()) {
        for (const auto& run : plan->runs)
            std::memcpy(dst_bytes.data() + run.destination,
                        src_bytes.data() + run.source, run.bytes);
    } else if (bytes_per_element == 4) {
        for (const auto& [src, dst] : plan->offsets) {
            std::memcpy(dst_bytes.data() + dst, src_bytes.data() + src, 4);
        }
    } else {
        for (const auto& [src, dst] : plan->offsets) {
            std::memcpy(dst_bytes.data() + dst, src_bytes.data() + src, 2);
        }
    }
    return true;
}

// tphd-gx2: tiled guest bytes of one level of a GX2Surface (slice 0, no AA),
// for GX2AllocateTilingApertureEx and the generic GX2CopySurface path.
// nullopt = a layout the runtime does not
// tile (tile modes other than linear aligned / 1D / 2D thin1, slices, AA).
struct ApertureGeometry {
    uint32_t image{}, image_size{}, pitch{}, width{}, height{}, mode{}, swizzle{},
        bytes_per_element{};
};
// linear_special (zlists 12-08, the generic GX2CopySurface path only): also GX2
// LINEAR_SPECIAL (tile mode 16) surfaces, laid out like
// GX2CalcSurfaceSizeAndAlignment does (no padding at any level: pitch = level
// width in elements, size = width x height x element bytes). Twilight Princess HD
// copies a BC1 128x128 texture from LINEAR_SPECIAL into a 2D-tiled one (Gerudo
// Desert, debug save ZTP85 swap 2637); the tiling aperture keeps refusing them.
template <class Memory>
std::optional<ApertureGeometry> aperture_geometry(Memory& memory, uint32_t surface,
                                                  uint32_t level, uint32_t slice, uint32_t pc,
                                                  bool linear_special = false) {
    memory.validate_range(surface, kCopySurfaceDescriptorSize, pc, MemoryAccess::read);
    const uint32_t width = read_be32(memory, surface + 0x04, pc);
    const uint32_t height = read_be32(memory, surface + 0x08, pc);
    const uint32_t levels = std::max<uint32_t>(read_be32(memory, surface + 0x10, pc), 1);
    const uint32_t format = read_be32(memory, surface + 0x14, pc);
    const uint32_t aa = read_be32(memory, surface + 0x18, pc);
    const uint32_t image_size = read_be32(memory, surface + 0x20, pc);
    const uint32_t image = read_be32(memory, surface + 0x24, pc);
    const uint32_t mip_ptr = read_be32(memory, surface + 0x2C, pc);
    const uint32_t tile_mode = read_be32(memory, surface + 0x30, pc);
    const uint32_t swizzle = read_be32(memory, surface + 0x34, pc);
    const auto bits = gx2_surface_format_bits(format);
    if (aa != 0 || slice != 0 || level >= levels || level > 13 || !bits || *bits < 8 ||
        (*bits % 8) != 0 || (!width && !height) ||
        ((!width || !height) && !(linear_special && tile_mode == 16 && !level && image_size))) {
        return std::nullopt;
    }
    std::optional<LatteMipLevelLayout> layout;
    // A staging descriptor for a narrow mip may carry a shifted-down
    // extent of zero on one axis. It still stores one row/column.
    if (tile_mode == 16 && linear_special) {
        uint32_t w = std::max<uint32_t>(1u, width >> level), h = std::max<uint32_t>(1u, height >> level);
        if ((format & 0x3Fu) >= 0x31 && (format & 0x3Fu) <= 0x35) {  // BC: elements are 4x4 blocks
            w = 1u + (w - 1u) / 4u;
            h = 1u + (h - 1u) / 4u;
        }
        const uint64_t size = uint64_t{w} * h * (*bits / 8);
        if (size > std::numeric_limits<uint32_t>::max()) return std::nullopt;
        layout = LatteMipLevelLayout{16, w, w, h, static_cast<uint32_t>(size)};
    } else {
        layout = latte_mip_level_layout(tile_mode, format, width, height, level);
    }
    if (!layout) return std::nullopt;
    ApertureGeometry g;
    g.image = level == 0 ? image
              : level == 1 ? mip_ptr
                           : mip_ptr + read_be32(memory, surface + 0x40 + (level - 1) * 4, pc);
    g.image_size = level == 0 ? std::min(image_size, layout->size) : layout->size;
    // level 0: the descriptor's pitch (what GX2CalcSurfaceSizeAndAlignment wrote,
    // and what the legacy copy and the renderer use); deeper levels: AddrLib.
    const uint32_t descriptor_pitch = read_be32(memory, surface + 0x3C, pc);
    g.pitch = level == 0 && descriptor_pitch >= layout->width ? descriptor_pitch : layout->pitch;
    if (level == 0 && image_size != 0) g.image_size = image_size;
    g.width = layout->width;
    g.height = layout->height;
    g.mode = layout->tile_mode;
    g.swizzle = swizzle;
    g.bytes_per_element = *bits / 8;
    if (g.image == 0 || g.pitch < g.width) return std::nullopt;
    return g;
}

// A level-zero 3D surface can use 8x8x4 microtiles. Limit the mapping to
// one complete slice group so a write preserves neighbours and padding.
struct CopyPlane {
    ApertureGeometry g;
    uint32_t plane{};
    uint64_t offset(uint32_t x, uint32_t y) const {
        if (g.mode != 3)
            return surface_pixel_offset(x, y, g.pitch, g.mode, g.swizzle, g.bytes_per_element);
        const uint64_t tile = uint64_t{y >> 3} * (g.pitch >> 3) + (x >> 3);
        return (tile * 256 + plane * 64 + latte::micro_pixel_index(x, y, g.bytes_per_element))
               * g.bytes_per_element;
    }
};

template <class Memory>
std::optional<CopyPlane> copy_plane(Memory& memory, uint32_t surface, uint32_t level,
                                    uint32_t slice, uint32_t pc) {
    const auto field = [&](uint32_t offset) { return read_be32(memory, surface + offset, pc); };
    const uint32_t mode = field(0x30);
    // Cube faces and 2D array layers keep their depth at each mip. Tiled
    // layers rotate banks like the corresponding renderer texture views.
    const auto dim = field(0);
    if ((dim == 3 || dim == 5) && (mode == 16 || mode == 1 || mode == 2 || mode == 4)) {
        const uint32_t layers = std::max(dim == 3 ? 6u : 1u, field(0x0c));
        auto g = aperture_geometry(memory, surface, level, 0, pc, true);
        if (!g || layers > 2048 || slice >= layers) return std::nullopt;
        uint32_t size = g->image_size;
        if (level) {
            const uint32_t offset = level == 1 ? 0 : field(0x40 + (level - 1) * 4);
            const uint64_t total = uint64_t{size} * layers;
            if (!field(0x2c) || g->image < field(0x2c) ||
                total + offset > field(0x28)) return std::nullopt;
            size = static_cast<uint32_t>(total);
        }
        const auto view = gx2_array_view(g->image, size, layers, g->swizzle, slice, 1);
        if (!view) return std::nullopt;
        g->image = view->image;
        g->image_size = view->size;
        g->swizzle = view->swizzle;
        return CopyPlane{*g};
    }
    if (mode != 3 && slice == 0) {
        auto g = aperture_geometry(memory, surface, level, 0, pc, true);
        if (!g) return std::nullopt;
        return CopyPlane{*g};
    }
    if (level || field(0x18) || (mode != 16 && mode != 3 && mode != 2 && mode != 1) ||
        field(0) != 2 || slice >= field(0x0c)) return std::nullopt;
    uint32_t w = field(4), h = field(8);
    const uint32_t format = field(0x14), pitch = field(0x3c), image = field(0x24);
    const auto bits = gx2_surface_format_bits(format);
    if (!bits || *bits < 8 || *bits % 8 || !w || !h || !image) return std::nullopt;
    if ((format & 63) >= 0x31 && (format & 63) <= 0x35) {
        w = 1 + (w - 1) / 4;
        h = 1 + (h - 1) / 4;
    }
    const bool tiled = mode == 2 || mode == 3;
    if (pitch < w || (tiled && (pitch & 7))) return std::nullopt;
    const uint32_t thickness = mode == 3 ? 4 : 1, bpe = *bits / 8;
    const uint64_t rows = tiled ? ((uint64_t{h} + 7) & ~uint64_t{7}) : h;
    const uint64_t stride = uint64_t{pitch} * thickness * bpe;
    const uint32_t available = field(0x20);
    if (stride > available / rows) return std::nullopt;
    const uint32_t group = static_cast<uint32_t>(stride * rows);
    const uint64_t start = uint64_t{group} * (slice / thickness);
    if (start + group > available || image + start + group > (1ull << 32)) return std::nullopt;
    return CopyPlane{{image + static_cast<uint32_t>(start), group, pitch, w, h,
                      mode, field(0x34), bpe}, slice % thickness};
}

// tphd-gx2: GX2CopySurface for what the legacy path below refuses: any format
// whose element is a whole number of bytes (BC formats copy 4x4 blocks, same
// block size only), any 2D mip level, or level-zero volume slices, no AA,
// tile modes linear aligned / 1D / 2D thin1 / linear special (zlists). Nearest-texel scaling like the
// legacy loop; source and destination elements must have the same size.
// false = not handled (the caller still refuses the layout).
template <class Memory>
bool copy_surface_generic(Memory& memory, uint32_t source, uint32_t destination,
                          const std::array<uint32_t, 5>& args, uint32_t pc) {
    const auto from = copy_plane(memory, source, args[0], args[1], pc);
    const auto to = copy_plane(memory, destination, args[2], args[3], pc);
    if (!from || !to || from->g.bytes_per_element != to->g.bytes_per_element) return false;
    const auto* src = &from->g;
    const auto* dst = &to->g;
    const auto block = [&](uint32_t descriptor) {
        const uint32_t f = read_be32(memory, descriptor + 0x14, pc) & 0x3Fu;
        return f >= 0x31 && f <= 0x35;
    };
    const bool bc = block(source);
    if (bc != block(destination) ||
        (bc && (src->width != dst->width || src->height != dst->height))) {
        return false;
    }
    memory.validate_range(src->image, src->image_size, pc, MemoryAccess::read);
    memory.validate_range(dst->image, dst->image_size, pc, MemoryAccess::write);
    std::vector<uint8_t> src_bytes(src->image_size), dst_bytes(dst->image_size);
    memory.read_bytes(src->image, src_bytes, pc);
    memory.read_bytes(dst->image, dst_bytes, pc);
    const uint32_t bpe = src->bytes_per_element;
    if (bpe == 4 && src->mode == 4 && dst->mode == 4 && !latte::tile_legacy() &&
        src->width == dst->width && src->height == dst->height &&
        latte::copy_full_tiles32(src_bytes, dst_bytes, src->width, src->height,
                                 src->pitch, dst->pitch, src->swizzle, dst->swizzle)) {
        memory.write_bytes(dst->image, dst_bytes, pc);
        return true;
    }
    // In thin 8-bit tiles the three low address bits are x[2:0].
    // Walk contiguous spans without allocating a per-pixel address table.
    // The final short span must leave row padding and neighbouring tiles alone.
    if (bpe == 1 && !latte::tile_legacy() && src->width == dst->width &&
        src->height == dst->height && supported_surface_mode(src->mode) &&
        supported_surface_mode(dst->mode)) {
        const auto width = dst->width;
        for (uint32_t y = 0; y < dst->height; ++y) {
            for (uint32_t x = 0; x < width;) {
                const uint32_t length = std::min(8u, width - x);
                const uint64_t so = latte::tiled_offset(x, y, src->pitch, src->mode, src->swizzle, 1);
                const uint64_t d = latte::tiled_offset(x, y, dst->pitch, dst->mode, dst->swizzle, 1);
                if (so + length > src_bytes.size() || d + length > dst_bytes.size()) return false;
                if (length == 8) std::memcpy(dst_bytes.data() + d, src_bytes.data() + so, 8);
                else std::memcpy(dst_bytes.data() + d, src_bytes.data() + so, length);
                x += length;
            }
        }
        memory.write_bytes(dst->image, dst_bytes, pc);
        return true;
    }
    for (uint32_t y = 0; y < dst->height; ++y) {
        const uint32_t sy = static_cast<uint32_t>(uint64_t{src->height} * y / dst->height);
        for (uint32_t x = 0; x < dst->width; ++x) {
            const uint32_t sx = static_cast<uint32_t>(uint64_t{src->width} * x / dst->width);
            const uint64_t so = from->offset(sx, sy);
            const uint64_t d = to->offset(x, y);
            if (so + bpe > src_bytes.size() || d + bpe > dst_bytes.size()) return false;
            std::memcpy(dst_bytes.data() + d, src_bytes.data() + so, bpe);
        }
    }
    memory.write_bytes(dst->image, dst_bytes, pc);
    if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
        std::fprintf(stderr, "GX2_COPY_GENERIC src=%08X mip %u %ux%u dst=%08X mip %u %ux%u bpe=%u\n",
                     source, args[0], src->width, src->height, destination, args[2], dst->width,
                     dst->height, bpe);
    }
    return true;
}

// args = r4, r5, r7, r8, r9 of the GX2CopySurface call (mip / slice args;
// the legacy path needs all 0, other layouts go to copy_surface_generic; r9 is
// only traced).
// allow_generic=false: `args` is not the exact per-argument form (the csrender
// fallback only has the OR of the mip/slice args), so only the legacy layouts copy.
template <class Memory>
void copy_surface_values(Memory& memory, uint32_t source, uint32_t destination,
                         const std::array<uint32_t, 5>& args, uint32_t pc,
                         bool allow_generic = true) {
    constexpr uint32_t surface_size = 0x74;
    constexpr uint32_t tiled_1d_thin1 = 2;
    constexpr uint32_t tiled_2d_thin1 = 4;
    memory.validate_range(source, surface_size, pc, MemoryAccess::read);
    memory.validate_range(destination, surface_size, pc, MemoryAccess::read);

    const uint32_t source_width = read_be32(memory, source + 0x04, pc);
    const uint32_t source_height = read_be32(memory, source + 0x08, pc);
    const uint32_t destination_width =
        read_be32(memory, destination + 0x04, pc);
    const uint32_t destination_height =
        read_be32(memory, destination + 0x08, pc);
    const uint32_t source_format = read_be32(memory, source + 0x14, pc);
    const uint32_t destination_format =
        read_be32(memory, destination + 0x14, pc);
    const uint32_t source_aa = read_be32(memory, source + 0x18, pc);
    const uint32_t destination_aa =
        read_be32(memory, destination + 0x18, pc);
    const uint32_t source_image_size = read_be32(memory, source + 0x20, pc);
    const uint32_t destination_image_size =
        read_be32(memory, destination + 0x20, pc);
    const uint32_t source_image = read_be32(memory, source + 0x24, pc);
    const uint32_t destination_image =
        read_be32(memory, destination + 0x24, pc);
    const uint32_t source_mode = read_be32(memory, source + 0x30, pc);
    const uint32_t destination_mode =
        read_be32(memory, destination + 0x30, pc);
    const uint32_t source_swizzle = read_be32(memory, source + 0x34, pc);
    const uint32_t destination_swizzle =
        read_be32(memory, destination + 0x34, pc);
    const uint32_t source_pitch = read_be32(memory, source + 0x3C, pc);
    const uint32_t destination_pitch =
        read_be32(memory, destination + 0x3C, pc);

    uint32_t bytes_per_element = 0;
    switch (source_format & 0x3Fu) {
    case 0x07:
        bytes_per_element = 2;
        break;
    case 0x0E:
    case 0x16:
        bytes_per_element = 4;
        break;
    case 0x1A:
        bytes_per_element = 4;
        break;
    }

    if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
        std::fprintf(stderr,
                     "GX2_COPY_TRACE src=%08X dst=%08X args=%u/%u/%u/%u/%u\n"
                     " src=%ux%u fmt=%08X aa=%u image=%08X/%u mode=%u swz=%08X pitch=%u\n"
                     " dst=%ux%u fmt=%08X aa=%u image=%08X/%u mode=%u swz=%08X pitch=%u\n",
                     source, destination, args[0], args[1],
                     args[2], args[3], args[4], source_width,
                     source_height, source_format, source_aa, source_image,
                     source_image_size, source_mode, source_swizzle,
                     source_pitch, destination_width, destination_height,
                     destination_format, destination_aa, destination_image,
                     destination_image_size, destination_mode,
                     destination_swizzle, destination_pitch);
    }

    // A multisampled surface that is not GPU-resident (the renderer copies
    // resident ones on the GPU before reaching here) holds nothing the
    // renderer drew: it draws AA targets single-sampled on the host. There is
    // no meaningful guest-memory resolve/copy, so skip it instead of faulting.
    if (source_aa != 0 || destination_aa != 0) {
        static std::atomic<uint32_t> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
            std::fprintf(stderr,
                         "GX2-COPYSURFACE skipped: multisampled guest copy "
                         "src=%08X aa=%u dst=%08X aa=%u\n",
                         source, source_aa, destination, destination_aa);
        }
        return;
    }
    const auto supported_mode = supported_surface_mode;
    if (args[0] != 0 || args[1] != 0 || args[2] != 0 ||
        args[3] != 0 || bytes_per_element == 0 ||
        destination_format != source_format || source_aa != 0 ||
        destination_aa != 0 || source_width == 0 || source_height == 0 ||
        destination_width == 0 || destination_height == 0 ||
        !supported_mode(source_mode) || !supported_mode(destination_mode)) {
        if (allow_generic && copy_surface_generic(memory, source, destination, args, pc)) return;
        throw GuestFault("unsupported GX2CopySurface layout", source,
                         surface_size, pc, MemoryAccess::read);
    }

    const auto required_size = [bytes_per_element](
                                   uint32_t pitch, uint32_t height,
                                   uint32_t mode) -> uint64_t {
        if (pitch == 0 ||
            (mode == tiled_1d_thin1 && (pitch & 7u) != 0) ||
            (mode == tiled_2d_thin1 && (pitch & 31u) != 0)) {
            return std::numeric_limits<uint64_t>::max();
        }
        const uint64_t stored_height =
            mode == tiled_1d_thin1
                ? (static_cast<uint64_t>(height) + 7u) & ~uint64_t{7}
            : mode == tiled_2d_thin1
                ? (static_cast<uint64_t>(height) + 15u) & ~uint64_t{15}
                : height;
        return static_cast<uint64_t>(pitch) * stored_height *
               bytes_per_element;
    };
    if (source_pitch < source_width ||
        destination_pitch < destination_width ||
        required_size(source_pitch, source_height, source_mode) >
            source_image_size ||
        required_size(destination_pitch, destination_height,
                      destination_mode) > destination_image_size) {
        throw GuestFault("invalid GX2CopySurface image size", source,
                         surface_size, pc, MemoryAccess::read);
    }
    memory.validate_range(source_image, source_image_size, pc,
                          MemoryAccess::read);
    memory.validate_range(destination_image, destination_image_size, pc,
                          MemoryAccess::write);

    // stage both images in host buffers; the per-byte guest
    // read8/write8 (each with a permission check) dominated the title frame.
    std::vector<uint8_t> src_bytes(source_image_size);
    std::vector<uint8_t> dst_bytes(destination_image_size);
    memory.read_bytes(source_image, src_bytes, pc);
    memory.read_bytes(destination_image, dst_bytes, pc);
    if (bytes_per_element == 4 && source_mode == tiled_2d_thin1 &&
        destination_mode == tiled_2d_thin1 && !latte::tile_legacy() &&
        source_width == destination_width && source_height == destination_height &&
        latte::copy_full_tiles32(src_bytes, dst_bytes, source_width, source_height,
                                 source_pitch, destination_pitch, source_swizzle,
                                 destination_swizzle)) {
        memory.write_bytes(destination_image, dst_bytes, pc);
        return;
    }
    if (copy_surface_from_table<true>(
            {source_width, source_height, source_pitch, source_mode,
             source_swizzle, source_image_size, destination_width,
             destination_height, destination_pitch, destination_mode,
             destination_swizzle, destination_image_size, bytes_per_element},
            src_bytes, dst_bytes, source_image, pc,
            "GX2CopySurface pixel exceeds surface")) {
        memory.write_bytes(destination_image, dst_bytes, pc);
        return;
    }
    for (uint32_t y = 0; y < destination_height; ++y) {
        const uint32_t source_y = static_cast<uint32_t>(
            static_cast<uint64_t>(source_height) * y / destination_height);
        for (uint32_t x = 0; x < destination_width; ++x) {
            const uint32_t source_x = static_cast<uint32_t>(
                static_cast<uint64_t>(source_width) * x / destination_width);
            const uint32_t source_offset = surface_pixel_offset(
                source_x, source_y, source_pitch, source_mode, source_swizzle,
                bytes_per_element);
            const uint32_t destination_offset = surface_pixel_offset(
                x, y, destination_pitch, destination_mode,
                destination_swizzle, bytes_per_element);
            if (source_offset + bytes_per_element > source_image_size ||
                destination_offset + bytes_per_element >
                    destination_image_size) {
                throw GuestFault("GX2CopySurface pixel exceeds surface",
                                 source_image + source_offset,
                                 bytes_per_element, pc, MemoryAccess::read);
            }
            std::memcpy(dst_bytes.data() + destination_offset,
                        src_bytes.data() + source_offset, bytes_per_element);
        }
    }
    memory.write_bytes(destination_image, dst_bytes, pc);
}

void copy_surface(GuestMemory& memory, CPUContext& cpu) {
    copy_surface_values(memory, cpu.gpr[3], cpu.gpr[6],
                        {cpu.gpr[4], cpu.gpr[5], cpu.gpr[7], cpu.gpr[8], cpu.gpr[9]},
                        cpu.pc);
}

// Linear (row stride pitch * bpe) <-> tiled; elements outside `tiled` are skipped.
void aperture_copy(const ApertureGeometry& g, std::vector<uint8_t>& tiled,
                   std::vector<uint8_t>& linear, bool to_linear) {
    const uint32_t bpe = g.bytes_per_element;
    for (uint32_t y = 0; y < g.height; ++y) {
        for (uint32_t x = 0; x < g.width; ++x) {
            const uint64_t t = surface_pixel_offset(x, y, g.pitch, g.mode, g.swizzle, bpe);
            const uint64_t l = (uint64_t{y} * g.pitch + x) * bpe;
            if (t + bpe > tiled.size() || l + bpe > linear.size()) continue;
            if (to_linear) std::memcpy(linear.data() + l, tiled.data() + t, bpe);
            else std::memcpy(tiled.data() + t, linear.data() + l, bpe);
        }
    }
}

constexpr uint32_t kTilingApertureBase = 0xE8000000;  // DC-invalid window (OSIsAddressRangeDCValid)
constexpr uint32_t kTilingApertureSize = 0x02000000;  // 32 MB, as Cemu

// Cemu's GX2ConvertDepthBufferToTextureSurface copies the depth surface into a
// texture surface. Resolve the view to one plane before the layout-aware
// pixel copy. In-place usage transitions can cover multiple layers.
template <class Memory>
void convert_depth_values(Memory& memory, uint32_t depth_buffer,
                          uint32_t destination, uint32_t destination_mip,
                          uint32_t destination_slice, uint32_t pc) {
    constexpr uint32_t kSurfaceSize = 0x74;
    memory.validate_range(depth_buffer, kDepthBufferSize, pc,
                          MemoryAccess::read);
    memory.validate_range(destination, kSurfaceSize, pc, MemoryAccess::read);

    const uint32_t source_mip = read_be32(memory, depth_buffer + 0x74, pc);
    const uint32_t source_slice = read_be32(memory, depth_buffer + 0x78, pc);
    const uint32_t source_slices = std::max<uint32_t>(
        1u, read_be32(memory, depth_buffer + 0x7C, pc));
    const uint32_t source_width = read_be32(memory, depth_buffer + 0x04, pc);
    const uint32_t source_height = read_be32(memory, depth_buffer + 0x08, pc);
    const uint32_t destination_width =
        read_be32(memory, destination + 0x04, pc);
    const uint32_t destination_height =
        read_be32(memory, destination + 0x08, pc);
    const uint32_t source_format = read_be32(memory, depth_buffer + 0x14, pc);
    const uint32_t destination_format =
        read_be32(memory, destination + 0x14, pc);
    const uint32_t source_aa = read_be32(memory, depth_buffer + 0x18, pc);
    const uint32_t destination_aa =
        read_be32(memory, destination + 0x18, pc);
    uint32_t source_image_size =
        read_be32(memory, depth_buffer + 0x20, pc);
    uint32_t destination_image_size =
        read_be32(memory, destination + 0x20, pc);
    uint32_t source_image = read_be32(memory, depth_buffer + 0x24, pc);
    uint32_t destination_image =
        read_be32(memory, destination + 0x24, pc);
    const uint32_t source_mode = read_be32(memory, depth_buffer + 0x30, pc);
    const uint32_t destination_mode =
        read_be32(memory, destination + 0x30, pc);
    uint32_t source_swizzle =
        read_be32(memory, depth_buffer + 0x34, pc);
    uint32_t destination_swizzle =
        read_be32(memory, destination + 0x34, pc);
    const uint32_t source_pitch = read_be32(memory, depth_buffer + 0x3C, pc);
    const uint32_t destination_pitch =
        read_be32(memory, destination + 0x3C, pc);

    const auto source_bits = gx2_surface_format_bits(source_format);
    const auto destination_bits = gx2_surface_format_bits(destination_format);
    if (source_mip != 0 || destination_mip != 0 || source_aa != 0 ||
        destination_aa != 0 || source_width == 0 || source_height == 0 ||
        destination_width == 0 || destination_height == 0 ||
        destination_width > source_width ||
        destination_height > source_height || !source_bits ||
        !destination_bits || *source_bits != *destination_bits ||
        (*source_bits != 16 && *source_bits != 32) ||
        !supported_surface_mode(source_mode) ||
        !supported_surface_mode(destination_mode) || source_pitch < source_width ||
        destination_pitch < destination_width || source_image_size < *source_bits / 8 ||
        destination_image_size < *source_bits / 8 || source_image == 0 ||
        destination_image == 0) {
        throw GuestFault("unsupported GX2 depth-to-texture layout",
                         depth_buffer, kDepthBufferSize, pc,
                         MemoryAccess::read);
    }
    // Resolve the view before comparing addresses. Two array layers can
    // share the base pointer without naming the same storage.
    const auto select_layer = [&](uint32_t d, uint32_t first, uint32_t count,
                                  uint32_t& address, uint32_t& bytes, uint32_t& swizzle) {
        const uint32_t layers = read_be32(memory, d, pc) == kGx2SurfaceDim2DArray
                                    ? read_be32(memory, d + 0x0C, pc) : 1u;
        const auto layer = gx2_array_view(address, bytes, layers, swizzle, first, count);
        if (!layer) {
            throw GuestFault("invalid GX2 depth-to-texture view", d, kSurfaceSize,
                             pc, MemoryAccess::read);
        }
        address = layer->image;
        bytes = layer->size;
        swizzle = layer->swizzle;
    };
    select_layer(depth_buffer, source_slice, source_slices, source_image,
                 source_image_size, source_swizzle);
    select_layer(destination, destination_slice, source_slices, destination_image,
                 destination_image_size, destination_swizzle);
    const auto fits = [&](uint32_t pitch, uint32_t height, uint32_t bytes) {
        return uint64_t{pitch} * height <= bytes / (*source_bits / 8);
    };
    if (!fits(source_pitch, source_height, source_image_size) ||
        !fits(destination_pitch, destination_height, destination_image_size)) {
        throw GuestFault("short GX2 depth-to-texture view", depth_buffer,
                         kDepthBufferSize, pc, MemoryAccess::read);
    }
    if (source_image == destination_image && source_image_size == destination_image_size &&
        source_width == destination_width && source_height == destination_height &&
        source_format == destination_format && source_mode == destination_mode &&
        source_pitch == destination_pitch && source_swizzle == destination_swizzle) {
        // A change of usage on the very same layers needs no memory transfer.
        return;
    }
    // The range check above bounds both products by the allocation sizes.
    // Stage the entire destination so overlapping layer ranges cannot clobber
    // later input layers, and a bad layout never publishes a partial copy.
    const uint32_t input_size = source_image_size * source_slices;
    const uint32_t output_size = destination_image_size * source_slices;
    memory.validate_range(source_image, input_size, pc,
                          MemoryAccess::read);
    memory.validate_range(destination_image, output_size, pc,
                          MemoryAccess::write);
    std::vector<uint8_t> staged_source;
    std::span<const uint8_t> source_bytes;
    if (NWII_CACHED_GETENV("NWIIU_DEPTH_COPY_VIEW") != nullptr) {
        // Borrow only a complete contiguous source. Destination writes happen
        // after all pixel reads, so overlapping guest images remain safe.
        memory.visit_bytes(source_image, input_size, pc,
            [&](const uint8_t* data, size_t count) {
                if (count == input_size) source_bytes = {data, count};
            });
    }
    if (source_bytes.empty()) {
        staged_source.resize(input_size);
        memory.read_bytes(source_image, staged_source, pc);
        source_bytes = staged_source;
    }
    const uint32_t bytes_per_element = *source_bits / 8;
    std::vector<uint8_t> output(output_size);
    memory.read_bytes(destination_image, output, pc);
    for (uint32_t layer = 0; layer < source_slices; ++layer) {
        const uint32_t start = layer * source_image_size;
        const auto src_bytes = source_bytes.subspan(start, source_image_size);
        auto dst_bytes = std::span<uint8_t>(output).subspan(
            layer * destination_image_size, destination_image_size);
        const uint32_t src_swizzle = gx2_array_slice_swizzle(source_swizzle, layer);
        const uint32_t dst_swizzle = gx2_array_slice_swizzle(destination_swizzle, layer);
        if (source_width == destination_width && source_height == destination_height &&
            source_pitch == source_width && source_pitch == destination_pitch &&
            source_mode == destination_mode && src_swizzle == dst_swizzle &&
            uint64_t{source_width} * source_height * bytes_per_element == source_image_size &&
            source_image_size == destination_image_size) {
            std::memcpy(dst_bytes.data(), src_bytes.data(), source_image_size);
            continue;
        }
        if (copy_surface_from_table<false>(
                {source_width, source_height, source_pitch, source_mode,
                 src_swizzle, source_image_size, destination_width,
                 destination_height, destination_pitch, destination_mode,
                 dst_swizzle, destination_image_size, bytes_per_element},
                src_bytes, dst_bytes, source_image + start, pc,
                "GX2 depth-to-texture pixel exceeds surface")) {
            continue;
        }
        for (uint32_t y = 0; y < destination_height; ++y) {
            for (uint32_t x = 0; x < destination_width; ++x) {
                const uint32_t source_offset = surface_pixel_offset(
                    x, y, source_pitch, source_mode, src_swizzle,
                    bytes_per_element);
                const uint32_t destination_offset = surface_pixel_offset(
                    x, y, destination_pitch, destination_mode,
                    dst_swizzle, bytes_per_element);
                if (source_offset > source_image_size - bytes_per_element ||
                    destination_offset >
                        destination_image_size - bytes_per_element) {
                    throw GuestFault("GX2 depth-to-texture pixel exceeds surface",
                                     source_image + start + source_offset,
                                     bytes_per_element, pc, MemoryAccess::read);
                }
                std::memcpy(dst_bytes.data() + destination_offset,
                            src_bytes.data() + source_offset, bytes_per_element);
            }
        }
    }
    memory.write_bytes(destination_image, output, pc);
}

void convert_depth_buffer_to_texture_surface(GuestMemory& memory,
                                             CPUContext& cpu) {
    convert_depth_values(memory, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6],
                         cpu.pc);
}

// Source: Decaf gx2_texture.cpp GX2InitTextureRegs + latte_registers_sq.h
// SQ_TEX_RESOURCE_WORD{0,1,4,5,6}_N bit layouts / latte_enum_sq.h enum values.
// Packs the five deterministic Latte texture-resource register words from the
// guest GX2Texture (WUT gx2/texture.h, size 0x9C) and writes them back (plus
// the clamped minimum view/surface fields) big-endian after validating the
// full struct range so a fault is atomic. Pure register packing, no PM4/draw.
void init_texture_regs(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t address = cpu.gpr[3];
    const uint32_t pc = cpu.pc;
    if (address == 0 &&
        NWII_CACHED_GETENV("NWIIU_COLOR_TABLE_TRACE") != nullptr) {
        std::fprintf(stderr,
                     "COLOR_NULL_GX2_TEXTURE_REGS pc=%08X lr=%08X "
                     "r3=%08X r4=%08X r5=%08X r6=%08X\n",
                     pc, cpu.lr, address, cpu.gpr[4], cpu.gpr[5],
                     cpu.gpr[6]);
    }

    // This title's caller adds 4 to a null optional texture pointer. Treat
    // that derived value as a null texture instead of scribbling GX2 register
    // words into guest address 0x94, which later becomes a table offset.
    if (address == 4u) {
        if (NWII_CACHED_GETENV("NWIIU_COLOR_TABLE_TRACE") != nullptr) {
            std::fprintf(stderr,
                         "COLOR_SKIP_LOW_GX2_TEXTURE_REGS pc=%08X lr=%08X "
                         "address=%08X\n",
                         pc, cpu.lr, address);
        }
        return;
    }

    // Preflight the full struct range up front so a short/unbacked struct
    // faults before any field is read or written (atomic).
    memory.validate_range(address, 0x9C, pc, MemoryAccess::write);

    // Surface fields (WUT GX2Surface layout).
    const uint32_t dim = read_be32(memory, address + 0x00, pc);
    const uint32_t width = std::max<uint32_t>(
        1u, read_be32(memory, address + 0x04, pc));
    const uint32_t height = std::max<uint32_t>(
        1u, read_be32(memory, address + 0x08, pc));
    const uint32_t depth = std::max<uint32_t>(
        1u, read_be32(memory, address + 0x0C, pc));
    const uint32_t mip_levels = std::max<uint32_t>(
        1u, read_be32(memory, address + 0x10, pc));
    const uint32_t format = read_be32(memory, address + 0x14, pc);
    const uint32_t aa = read_be32(memory, address + 0x18, pc);
    const uint32_t use = read_be32(memory, address + 0x1C, pc);
    const uint32_t tile_mode = read_be32(memory, address + 0x30, pc);
    const uint32_t surface_pitch = read_be32(memory, address + 0x3C, pc);

    // GX2Texture view fields + compMap + incoming register words.
    const uint32_t view_first_mip = read_be32(memory, address + 0x74, pc);
    const uint32_t view_num_mips = std::max<uint32_t>(
        1u, read_be32(memory, address + 0x78, pc));
    const uint32_t view_first_slice = read_be32(memory, address + 0x7C, pc);
    const uint32_t view_num_slices = std::max<uint32_t>(
        1u, read_be32(memory, address + 0x80, pc));
    const uint32_t comp_map = read_be32(memory, address + 0x84, pc);
    const uint32_t word6_in = read_be32(memory, address + 0x98, pc);

    const uint32_t hw_format = format & 0x3Fu;

    // Word 0: DIM, TILE_MODE, TILE_TYPE, PITCH, TEX_WIDTH.
    uint32_t pitch = surface_pitch;
    if (hw_format >= 49u && hw_format <= 53u) {  // FMT_BC1..FMT_BC5
        pitch *= 4u;
    }
    pitch = std::max<uint32_t>(pitch, 8u);
    const uint32_t tile_type = (use & (1u << 2)) ? 1u : 0u;  // DepthBuffer
    uint32_t word0 = 0;
    word0 = set_field(word0, dim & 0x7u, 0, 3);            // DIM
    word0 = set_field(word0, tile_mode & 0xFu, 3, 4);      // TILE_MODE
    word0 = set_field(word0, tile_type, 7, 1);             // TILE_TYPE
    word0 = set_field(word0, (pitch / 8u) - 1u, 8, 11);    // PITCH
    word0 = set_field(word0, width - 1u, 19, 13);          // TEX_WIDTH

    // Word 1: TEX_HEIGHT, TEX_DEPTH, DATA_FORMAT.
    uint32_t tex_depth = 0;
    if (dim == 3u) {  // TextureCube
        tex_depth = (depth / 6u) - 1u;
    } else if (dim == 2u || dim == 7u || dim == 5u || dim == 4u) {
        tex_depth = depth - 1u;  // 3D / 2DMSAAArray / 2DArray / 1DArray
    }
    uint32_t word1 = 0;
    word1 = set_field(word1, height - 1u, 0, 13);          // TEX_HEIGHT
    word1 = set_field(word1, tex_depth, 13, 13);           // TEX_DEPTH
    word1 = set_field(word1, hw_format, 26, 6);            // DATA_FORMAT

    // Word 4: component/number format, endian, dst-select, base level.
    const uint32_t format_comp = (format & 0x200u) ? 1u : 0u;  // SIGNED
    uint32_t num_format = 0;  // NORM
    if (format & 0x800u) {
        num_format = 2;  // SCALED
    } else if (format & 0x100u) {
        num_format = 1;  // INT
    }
    const uint32_t force_degamma = (format & 0x400u) ? 1u : 0u;
    // getSurfaceFormatEndian: Decaf gx2_format.cpp sSurfaceFormatData endian
    // column is 0 for every format -> SQ_ENDIAN::NONE.
    uint32_t word4 = 0;
    word4 = set_field(word4, format_comp, 0, 2);   // FORMAT_COMP_X
    word4 = set_field(word4, format_comp, 2, 2);   // FORMAT_COMP_Y
    word4 = set_field(word4, format_comp, 4, 2);   // FORMAT_COMP_Z
    word4 = set_field(word4, format_comp, 6, 2);   // FORMAT_COMP_W
    word4 = set_field(word4, num_format, 8, 2);    // NUM_FORMAT_ALL
    word4 = set_field(word4, force_degamma, 11, 1);  // FORCE_DEGAMMA
    word4 = set_field(word4, 2u, 14, 2);           // REQUEST_SIZE
    word4 = set_field(word4, (comp_map >> 24) & 0x7u, 16, 3);  // DST_SEL_X
    word4 = set_field(word4, (comp_map >> 16) & 0x7u, 19, 3);  // DST_SEL_Y
    word4 = set_field(word4, (comp_map >> 8) & 0x7u, 22, 3);   // DST_SEL_Z
    word4 = set_field(word4, comp_map & 0x7u, 25, 3);          // DST_SEL_W
    word4 = set_field(word4, view_first_mip & 0xFu, 28, 4);    // BASE_LEVEL

    // Word 5: level/array view range (fully determined, all 32 bits).
    uint32_t last_level = view_first_mip + view_num_mips - 1u;
    if (aa == 1u) {
        last_level = 1u;
    } else if (aa == 2u) {
        last_level = 2u;
    } else if (aa == 3u) {
        last_level = 3u;
    }
    uint32_t word5 = 0;
    word5 = set_field(word5, last_level & 0xFu, 0, 4);           // LAST_LEVEL
    word5 = set_field(word5, view_first_slice & 0x1FFFu, 4, 13); // BASE_ARRAY
    word5 = set_field(word5,
                      (view_first_slice + view_num_slices - 1u) & 0x1FFFu, 17,
                      13);                                        // LAST_ARRAY
    // YUV_CONV stays 0 (only set for a cube map with non-zero TEX_DEPTH).

    // Word 6: preserve the incoming bits outside the three written fields.
    constexpr uint32_t kWord6ClearMask =
        (0x7u << 2) | (0x7u << 5) | (0x3u << 30);
    uint32_t word6 = word6_in & ~kWord6ClearMask;
    word6 = set_field(word6, 4u, 2, 3);   // MAX_ANISO_RATIO
    word6 = set_field(word6, 7u, 5, 3);   // PERF_MODULATION
    word6 = set_field(word6, 2u, 30, 2);  // TYPE = VALID_TEXTURE
    // Clamped minimum view/surface fields (Decaf writes these when zero).
    write_be32(memory, address + 0x04, width, pc);
    write_be32(memory, address + 0x08, height, pc);
    write_be32(memory, address + 0x0C, depth, pc);
    write_be32(memory, address + 0x10, mip_levels, pc);
    write_be32(memory, address + 0x78, view_num_mips, pc);
    write_be32(memory, address + 0x80, view_num_slices, pc);

    // Register words (be2_val) at GX2Texture::regs (0x88).
    write_be32(memory, address + 0x88, word0, pc);
    write_be32(memory, address + 0x8C, word1, pc);
    write_be32(memory, address + 0x90, word4, pc);
    write_be32(memory, address + 0x94, word5, pc);
    write_be32(memory, address + 0x98, word6, pc);
    // csplazapre NWIIU_TEX_PRELOAD: announce the texture to the renderer.
    if (texpreload::mode() != 0) texpreload::feed().push(address);
}

// Source: Decaf gx2_sampler.cpp GX2InitSamplerClamping + latte_registers_sq.h
// SQ_TEX_SAMPLER_WORD0_N. Replaces the CLAMP_X/Y/Z fields (bits 0-2/3-5/6-8) of
// the existing GX2Sampler word0 with the three clamp-mode arguments, preserving
// every other bit. GX2TexClampMode maps 1:1 onto SQ_TEX_CLAMP.
void init_sampler_clamping(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t sampler = cpu.gpr[3];
    const uint32_t clamp_x = cpu.gpr[4] & 0x7u;
    const uint32_t clamp_y = cpu.gpr[5] & 0x7u;
    const uint32_t clamp_z = cpu.gpr[6] & 0x7u;
    const uint32_t pc = cpu.pc;

    // Only word0 is touched; preflight it so the single write is atomic.
    memory.validate_range(sampler, 0x04, pc, MemoryAccess::write);
    uint32_t word0 = read_be32(memory, sampler + 0x00, pc);
    word0 &= ~0x1FFu;  // clear CLAMP_X/Y/Z
    word0 = set_field(word0, clamp_x, 0, 3);
    word0 = set_field(word0, clamp_y, 3, 3);
    word0 = set_field(word0, clamp_z, 6, 3);
    write_be32(memory, sampler + 0x00, word0, pc);
}

// Source: Decaf gx2_sampler.cpp GX2InitSamplerXYFilter + latte_registers_sq.h
// SQ_TEX_SAMPLER_WORD0_N. Replaces XY_MAG_FILTER (bits 9-11), XY_MIN_FILTER
// (bits 12-14) and MAX_ANISO_RATIO (bits 19-21) of word0, preserving all other
// bits. GX2 filter / aniso enums map 1:1 onto the SQ enums.
void init_sampler_xy_filter(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t sampler = cpu.gpr[3];
    const uint32_t filter_mag = cpu.gpr[4] & 0x7u;
    const uint32_t filter_min = cpu.gpr[5] & 0x7u;
    const uint32_t max_aniso = cpu.gpr[6] & 0x7u;
    const uint32_t pc = cpu.pc;

    memory.validate_range(sampler, 0x04, pc, MemoryAccess::write);
    uint32_t word0 = read_be32(memory, sampler + 0x00, pc);
    word0 &= ~((0x7u << 9) | (0x7u << 12) | (0x7u << 19));
    word0 = set_field(word0, filter_mag, 9, 3);    // XY_MAG_FILTER
    word0 = set_field(word0, filter_min, 12, 3);   // XY_MIN_FILTER
    word0 = set_field(word0, max_aniso, 19, 3);    // MAX_ANISO_RATIO
    write_be32(memory, sampler + 0x00, word0, pc);
}

// Source: Decaf gx2_sampler.cpp GX2InitSamplerZMFilter + latte_registers_sq.h
// SQ_TEX_SAMPLER_WORD0_N. Replaces Z_FILTER (bits 15-16) and MIP_FILTER (bits
// 17-18) of word0, preserving all other bits.
void init_sampler_zm_filter(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t sampler = cpu.gpr[3];
    const uint32_t filter_z = cpu.gpr[4] & 0x3u;
    const uint32_t filter_mip = cpu.gpr[5] & 0x3u;
    const uint32_t pc = cpu.pc;

    memory.validate_range(sampler, 0x04, pc, MemoryAccess::write);
    uint32_t word0 = read_be32(memory, sampler + 0x00, pc);
    word0 &= ~((0x3u << 15) | (0x3u << 17));
    word0 = set_field(word0, filter_z, 15, 2);    // Z_FILTER
    word0 = set_field(word0, filter_mip, 17, 2);  // MIP_FILTER
    write_be32(memory, sampler + 0x00, word0, pc);
}

// Source: Decaf gx2_sampler.cpp GX2InitSamplerLOD + latte_registers_sq.h
// SQ_TEX_SAMPLER_WORD1_N. The lodMin/lodMax/lodBias arguments arrive as floats
// (PPC FP ABI: fpr1-3), are clamped to [0,16]/[0,16]/[-32,32], and packed as
// cnl fixed-point: MIN_LOD/MAX_LOD as ufixed_4_6 (bits 0-9 / 10-19), LOD_BIAS
// as sfixed_1_5_6 (bits 20-31). cnl's native conversion truncates toward zero.
// These three fields cover all 32 bits, so word1 is fully rebuilt.
void init_sampler_lod(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t sampler = cpu.gpr[3];
    const uint32_t pc = cpu.pc;
    const auto fp = [&cpu](size_t index) {
        return static_cast<float>(std::bit_cast<double>(cpu.fpr[index][0]));
    };
    float lod_min = std::min(std::max(fp(1), 0.0f), 16.0f);
    float lod_max = std::min(std::max(fp(2), 0.0f), 16.0f);
    float lod_bias = std::min(std::max(fp(3), -32.0f), 32.0f);

    const uint32_t min_lod =
        static_cast<uint32_t>(lod_min * 64.0f) & 0x3FFu;
    const uint32_t max_lod =
        static_cast<uint32_t>(lod_max * 64.0f) & 0x3FFu;
    const uint32_t lod_bias_bits =
        static_cast<uint32_t>(static_cast<int32_t>(lod_bias * 64.0f)) & 0xFFFu;

    memory.validate_range(sampler + 0x04, 0x04, pc, MemoryAccess::write);
    uint32_t word1 = 0;
    word1 = set_field(word1, min_lod, 0, 10);          // MIN_LOD
    word1 = set_field(word1, max_lod, 10, 10);         // MAX_LOD
    word1 = set_field(word1, lod_bias_bits, 20, 12);   // LOD_BIAS
    write_be32(memory, sampler + 0x04, word1, pc);
}

// Source: Decaf gx2_sampler.cpp GX2InitSamplerDepthCompare +
// latte_registers_sq.h SQ_TEX_SAMPLER_WORD0_N. Replaces DEPTH_COMPARE_FUNCTION
// (bits 26-28) of word0, preserving all other bits. GX2CompareFunction maps
// 1:1 onto REF_FUNC.
void init_sampler_depth_compare(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t sampler = cpu.gpr[3];
    const uint32_t depth_compare = cpu.gpr[4] & 0x7u;
    const uint32_t pc = cpu.pc;

    memory.validate_range(sampler, 0x04, pc, MemoryAccess::write);
    uint32_t word0 = read_be32(memory, sampler + 0x00, pc);
    word0 &= ~(0x7u << 26);
    word0 = set_field(word0, depth_compare, 26, 3);  // DEPTH_COMPARE_FUNCTION
    write_be32(memory, sampler + 0x00, word0, pc);
}

// Source: Decaf gx2_sampler.cpp GX2InitSamplerBorderType +
// latte_registers_sq.h SQ_TEX_SAMPLER_WORD0_N. Replaces BORDER_COLOR_TYPE
// (bits 22-23) of word0, preserving all other bits. GX2TexBorderType maps 1:1
// onto SQ_TEX_BORDER_COLOR.
void init_sampler_border_type(GuestMemory& memory, CPUContext& cpu) {
    const uint32_t sampler = cpu.gpr[3];
    const uint32_t border_type = cpu.gpr[4] & 0x3u;
    const uint32_t pc = cpu.pc;

    memory.validate_range(sampler, 0x04, pc, MemoryAccess::write);
    uint32_t word0 = read_be32(memory, sampler + 0x00, pc);
    word0 &= ~(0x3u << 22);
    word0 = set_field(word0, border_type, 22, 2);  // BORDER_COLOR_TYPE
    write_be32(memory, sampler + 0x00, word0, pc);
}

// GX2Init attribute value for id, or nullopt (list ends at id 0).
std::optional<uint32_t> init_attribute(GuestMemory& memory, uint32_t attributes,
                                       uint32_t wanted, uint32_t pc) {
    for (uint32_t cursor = attributes; cursor != 0; cursor += 8) {
        const auto id = memory.read32(cursor, pc);
        if (id == 0) {
            break;
        }
        if (id == wanted) {
            return memory.read32(cursor + 4, pc);
        }
    }
    return std::nullopt;
}

// fallback_pool: command buffer pool allocated for a list without
// GX2_INIT_CMD_BUF_BASE (Cemu GX2Init_commandBufferPool).
Gx2State parse_init(GuestMemory& memory, uint32_t attributes, uint32_t pc,
                    uint32_t fallback_pool = 0) {
    Gx2State pending;
    pending.command_buffer_size = kDefaultCommandBufferSize;
    pending.app_io_stack_size = kDefaultAppIoStackSize;

    for (uint32_t cursor = attributes; cursor != 0;) {
        const auto id = memory.read32(cursor, pc);
        if (id == 0) {
            break;
        }
        const auto value = memory.read32(cursor + 4, pc);
        switch (id) {
        case 1:
            pending.command_buffer_base = value;
            break;
        case 2:
            pending.command_buffer_size = value;
            break;
        case 7:
            pending.argc = value;
            break;
        case 8:
            pending.argv = value;
            break;
        case 9:
            pending.profile_mode = value;
            break;
        case 10:
            pending.toss_stage = value;
            break;
        case 11:
            pending.app_io_stack_size = value;
            break;
        default:
            break;
        }
        cursor += 8;
    }

    if (pending.command_buffer_base == 0) {
        pending.command_buffer_base = fallback_pool;
    }
    if (pending.command_buffer_size < kMinimumCommandBufferSize) {
        pending.command_buffer_size = kMinimumCommandBufferSize;
    }
    const auto base = static_cast<uint64_t>(pending.command_buffer_base);
    const auto size = static_cast<uint64_t>(pending.command_buffer_size);
    const auto stack_size = static_cast<uint64_t>(pending.app_io_stack_size);
    if (pending.command_buffer_base == 0 || stack_size > size ||
        base + size > 0x100000000ull) {
        throw GuestFault("invalid GX2 command buffer pool",
                         pending.command_buffer_base,
                         pending.command_buffer_size, pc,
                         MemoryAccess::write);
    }
    memory.validate_range(pending.command_buffer_base,
                          pending.command_buffer_size, pc,
                          MemoryAccess::write);

    const auto unaligned_stack = base + size - stack_size;
    const auto stack_base = (unaligned_stack + 63u) & ~uint64_t{63u};
    const auto end = base + size;
    if (stack_base > end) {
        throw GuestFault("invalid GX2 AppIo stack",
                         pending.command_buffer_base,
                         pending.command_buffer_size, pc,
                         MemoryAccess::write);
    }
    pending.app_io_stack_base = static_cast<uint32_t>(stack_base);
    pending.app_io_stack_size = static_cast<uint32_t>(end - stack_base);
    pending.command_buffer_size =
        static_cast<uint32_t>(stack_base - base);

    pending.initialized = true;
    pending.main_core_id = kCafeMainCore;
    pending.events_initialized = true;
    pending.flip_callback_installed = true;
    pending.command_buffer_pool_initialized = true;
    apply_default_state(pending);
    pending.flush_count = 1;
    return pending;
}
} // namespace

void Gx2UniformBanks::set(bool vertex, GuestMemory& memory, uint32_t offset,
                          uint32_t count, uint32_t data, uint32_t pc) {
    auto& registers = vertex ? vertex_ : pixel_;
    if ((offset >> 16) != 0 || offset > registers.size() ||
        count > registers.size() - offset ||
        count > std::numeric_limits<uint32_t>::max() / 4) {
        throw GuestFault("invalid GX2 uniform register range", data,
                         count * 4, pc, MemoryAccess::read);
    }
    // checked_span validates the entire range in arena mode. Validate
    // the fallback before writing any registers, including on a guest fault.
    if (const auto* source = memory.checked_span(
            data, count * 4, pc, MemoryAccess::read)) {
        copy_uniform_words(registers.data() + offset, source, count);
    } else {
        memory.validate_range(data, count * 4, pc, MemoryAccess::read);
        for (uint32_t index = 0; index < count; ++index) {
            registers[offset + index] =
                read_be32(memory, data + index * 4, pc);
        }
    }
    auto& end = vertex ? vertex_end_ : pixel_end_;
    end = std::max<uint16_t>(end, static_cast<uint16_t>(count ? offset + count + 1 : 1));
}

Gx2Runtime::Gx2Runtime(ExecutionImage& image) : memory_(image.memory) {
    const char* front = std::getenv("NWIIU_DL_FRONT_INDEX");
    if (front && std::string_view(front) == "1")
        list_index_ = std::make_unique<ListIndex>();
    // Read per runtime (not cached) so tests can run both forms in one process.
    stack_arg_offset_ = parse_stack_arg_offset(std::getenv("NWIIU_EABI_STACK_ARGS"));
    stage_mode_ = gx2stage::mode_from_env();  // nxstage (Switch builds only; per runtime for tests)
    if (stage_mode_ != gx2stage::Mode::off)
        std::fprintf(stderr, "nxstage: NWIIU_NX_GX2_STAGE=%s block_words=%u\n", gx2stage::mode_name(stage_mode_),
                     gx2stage::kBlockWords);
    const char* prepared = NWII_CACHED_GETENV("NWIIU_PREPARED_DL");
    prepared_replay_ = prepared != nullptr && prepared[0] == '1';
    prepared_replay_trace_ = NWII_CACHED_GETENV("NWIIU_PREPARED_DL_STATS") != nullptr;
    if (const char* control = NWII_CACHED_GETENV("NWIIU_PREPARED_DL_CONTROL_FILE"))
        prepared_replay_control_ = control;
    // Preserve the original handlers' optional diagnostics, including reads
    // performed by uniform tracing. No per-command environment lookup.
    prepared_replay_diagnostics_ =
        NWII_CACHED_GETENV("NWIIU_UNIFORM_TRACE") != nullptr ||
        NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr ||
        NWII_CACHED_GETENV("NWIIU_SHADER_SET_TRACE") != nullptr ||
        NWII_CACHED_GETENV("NWIIU_ALPHA_LOG_FROM") != nullptr;
    const char* scratch = NWII_CACHED_GETENV("NWIIU_DL_INDEX_SCRATCH");
    transient_indices_ = scratch != nullptr && scratch[0] == '1';
    // nxrerec NWIIU_DL_RERECORD_ORPHAN=1 (default off): see replay below.
    if (const char* orphan = NWII_CACHED_GETENV("NWIIU_DL_RERECORD_ORPHAN"))
        rerecord_orphan_ = orphan[0] == '1';
    // nxL3 NWIIU_NX_DL_MEMO=1|verify|check, NWIIU_NX_DL_PREFETCH=0|1 (read per runtime: tests run several forms).
    if (const char* memo = std::getenv("NWIIU_NX_DL_MEMO")) {
        const std::string_view v(memo);
        dl_memo_mode_ = v == "1" ? kDlMemoFast : v == "verify" ? kDlMemoVerify
                      : v == "check" ? kDlMemoCheck : kDlMemoOff;
        if (dl_memo_mode_ == kDlMemoOff && v != "0" && !v.empty())
            std::fprintf(stderr, "dlmemo: NWIIU_NX_DL_MEMO=%s not understood (1|verify|check): off\n", memo);
    }
    dl_same_stats_.on = dlsame::word_from_env();  // yoshiwaits lead 4 (counters only)
    if (dl_same_stats_.on) std::fprintf(stderr, "dlsame: NWIIU_NX_DL_SAME=1 counters on (profile arm)\n");
    dl_prefetch_ = dl_memo_mode_ != kDlMemoOff;
    if (const char* pf = std::getenv("NWIIU_NX_DL_PREFETCH"))
        dl_prefetch_ = pf[0] == '1' && pf[1] == '\0';
    if (dl_memo_mode_ != kDlMemoOff || dl_prefetch_)
        std::fprintf(stderr, "dlmemo: mode=%s prefetch=%d\n",
                     dl_memo_mode_ == kDlMemoFast ? "fast" : dl_memo_mode_ == kDlMemoVerify ? "verify"
                     : dl_memo_mode_ == kDlMemoCheck ? "check" : "off", dl_prefetch_ ? 1 : 0);
    // nxrbr0: counters only (runtime/rbr_profile.h); any other value of the two words is not built yet.
    {
        const auto profile_word = [](const char* name) {
            const char* v = std::getenv(name);
            if (v == nullptr || *v == '\0' || std::string_view(v) == "0") return false;
            if (std::string_view(v) == "profile") return true;
            std::fprintf(stderr, "rbr: %s=%s not built (profile): off\n", name, v);
            return false;
        };
        // nxdlxfer: NWIIU_NX_DL_XFER=1|verify is the list transfer memo itself (below), profile the counters.
        const char* xfer_word = std::getenv("NWIIU_NX_DL_XFER");
        const std::string_view xfer_value = xfer_word != nullptr ? xfer_word : "";
        if (xfer_value == "1" || xfer_value == "verify") {
            const char* refuse = nullptr;
            if (dl_memo_mode_ != kDlMemoFast && dl_memo_mode_ != kDlMemoCheck)
                refuse = "needs NWIIU_NX_DL_MEMO=1 or check";
            for (const char* diag : {"NWIIU_RENDER_TRACE", "NWIIU_UNIFORM_TRACE", "NWIIU_SHADER_SET_TRACE",
                                     "NWIIU_TEXTURE_BIND_TRACE", "NWIIU_DL_SLOW", "NWIIU_DL_TIME_PROFILE"})
                if (refuse == nullptr && std::getenv(diag) != nullptr) refuse = diag;
            if (refuse != nullptr) {
                std::fprintf(stderr, "xfer: NWIIU_NX_DL_XFER=%s refused (%s): off\n", xfer_word, refuse);
            } else {
                xfer_mode_ = xfer_value == "1" ? kXferFast : kXferVerify;
                xfer_cap_bytes_ = static_cast<int64_t>(envparse::count_at_least(
                                      std::getenv("NWIIU_NX_DL_XFER_KB"), 1, 2048)) << 10;
                xfer_bytes_ = std::make_shared<std::atomic<int64_t>>(0);
                std::fprintf(stderr, "xfer: mode=%s cap_kb=%lld dlmemo=%s\n", xfer_value == "1" ? "fast" : "verify",
                             static_cast<long long>(xfer_cap_bytes_ >> 10),
                             dl_memo_mode_ == kDlMemoFast ? "fast" : "check");
            }
        }
        const bool xfer = xfer_value != "1" && xfer_value != "verify" && profile_word("NWIIU_NX_DL_XFER");
        {   // nxcapdiet NWIIU_NX_DL_FASTLANE=profile (step 0, counters only)
            const char* fl = std::getenv("NWIIU_NX_DL_FASTLANE");
            bool fl_refused = false;
            dlfast_mode_ = dlfast::parse_mode(fl, &fl_refused);
            if (fl_refused)
                std::fprintf(stderr, "dlfast: NWIIU_NX_DL_FASTLANE=%s not built yet (step 1 waits for the profile go): off\n", fl);
            else if (dlfast_mode_ == dlfast::Mode::profile)
                std::fprintf(stderr, "dlfast: mode=profile sample=1/%u raw_tick=%d xfer=%s\n", dlfast_sample_mask_ + 1,
                             fastclock::kRaw ? 1 : 0, xfer_mode_ == kXferFast ? "fast" : xfer_mode_ == kXferVerify ? "verify" : "off");
        }
        // nxdrawpkt: NWIIU_NX_DRAW_PACKET=1|verify are the render thread's packets (draw_packet.h): the guest side
        // only names sites; profile stays the nxrbr0 counters.
        const drawpkt::Mode pkt_mode = drawpkt::parse_mode(std::getenv("NWIIU_NX_DRAW_PACKET"));
        site_on_ = pkt_mode != drawpkt::Mode::off;
        pkt_stable_site_ = site_on_ && (drawpkt::parse_stable(std::getenv("NWIIU_NX_PKT_STABLE")) & drawpkt::kStableSite);
        if (site_on_)
            std::fprintf(stderr, "drawpkt: sites on (mode=%s) stable_site=%s\n", drawpkt::mode_name(pkt_mode),
                         pkt_stable_site_ ? "on" : "off");
        const bool pkt = !site_on_ && profile_word("NWIIU_NX_DRAW_PACKET");
        if (xfer || pkt) {
            rbr_ = std::make_unique<RbrProfile>();
            rbr_->xfer = xfer;
            rbr_->names = stateregions::w_names;
            rbr_->pkt = pkt;
            std::fprintf(stderr, "rbr: xfer=%s pkt=%s%s\n", xfer ? "profile" : "off", pkt ? "profile" : "off",
                         xfer && dl_memo_mode_ == kDlMemoOff
                             ? " (NWIIU_NX_DL_MEMO off: every list counts as miss block)" : "");
        }
    }
    if (transient_indices_) replay_data_cursor_ += 16u << 20;
    try {
        memory_.validate_range(kDisplayListReplayScratch,
                               kDisplayListReplayScratchSize, 0,
                               MemoryAccess::write);
    } catch (const GuestFault&) {
        // nxfaultheap: only host code (replay, GX2 handlers, the renderer) dereferences the scratch, through
        // GuestMemory's checked paths. Under NWIIU_NX_WINDOW_COMMIT=hybrid it is backed as the bump cursor reaches
        // it instead of 256 MiB at map() (memory_commit.h; no effect under map / touch / no hook).
        declare_host_only_range(kDisplayListReplayScratch, kDisplayListReplayScratchSize);
        memory_.map(kDisplayListReplayScratch, kDisplayListReplayScratchSize,
                    {true, true, false});
    }
    // Startup log: where the switch value came from (profile rows are applied
    // with setenv(..., 0) by a constructor, so "set but not preset" = profile).
    std::fprintf(stderr, "dl-arena: fast=%d (%s)\n", dl_arena_fast() ? 1 : 0,
                 g_dl_arena_env_preset ? "env"
                 : std::getenv("NWIIU_DL_ARENA_FAST") != nullptr ? "profile" : "default");
}

bool Gx2Runtime::copy_scan_buffer(uint32_t target,
                                  std::span<uint8_t> output) const {
    const Gx2ScanBufferState* scan =
        target == 1 ? &state_.tv_scan_buffer
                    : target == 4 ? &state_.drc_scan_buffer : nullptr;
    if (scan == nullptr || !scan->valid ||
        output.size() !=
            static_cast<std::size_t>(scan->width) * scan->height * 4) {
        return false;
    }
    const std::size_t row_size = static_cast<std::size_t>(scan->width) * 4;
    for (uint32_t y = 0; y < scan->height; ++y) {
        memory_.read_bytes(
            scan->address + y * scan->pitch * 4,
            output.subspan(static_cast<std::size_t>(y) * row_size, row_size),
            0);
    }
    return true;
}


// NWIIU_CB_TRACE=<swap>: render-target binding calls of that swap (diag).
static bool cb_trace_on(uint64_t swap) {
    static const long long want = [] {
        const char* v = std::getenv("NWIIU_CB_TRACE");
        return v != nullptr ? std::atoll(v) : -1LL;
    }();
    return want >= 0 && static_cast<long long>(swap) == want;
}

void Gx2Runtime::plan_stream_out(uint32_t count, uint32_t instances) {
    auto& so = state_.stream_out;
    so.draw_mask = 0;
    if (!so.enabled || state_.vertex_shader_address == 0) return;
    const uint32_t vs = state_.vertex_shader_address;
    // GX2VertexShader: +0xD0 size, +0xD4 program, +0x110 usesStreamOut,
    // +0x114 streamOutVertexStride[4], +0x124 GX2RBuffer (+0x0C ptr).
    if (memory_.read32(vs + 0x110, 0) == 0) return;
    uint32_t program = memory_.read32(vs + 0xD4, 0);
    if (program == 0) program = memory_.read32(vs + 0x130, 0);
    const uint32_t size = std::min<uint32_t>(memory_.read32(vs + 0xD0, 0), 0x40000u);
    if (program == 0 || size == 0) return;
    std::vector<uint8_t> bytes(size);
    memory_.read_bytes(program, bytes, 0);
    std::array<uint32_t, kGx2StreamOutBuffers> strides{};
    for (uint32_t i = 0; i < kGx2StreamOutBuffers; ++i) {
        strides[i] = memory_.read32(vs + 0x114 + 4 * i, 0);
    }
    gx2_stream_out_plan(so, latte_streamout_write_mask(bytes), strides, count, instances);
}

void Gx2Runtime::copy_color_buffer_to_scan(
    uint32_t descriptor, const Gx2ScanBufferState& scan, uint32_t pc,
    int scan_target) {
    if (!scan.valid) {
        throw GuestFault("GX2 scan target is not configured", descriptor,
                         kColorBufferSize, pc, MemoryAccess::read);
    }
    const uint32_t width = read_be32(memory_, descriptor + 0x04, pc);
    const uint32_t height = read_be32(memory_, descriptor + 0x08, pc);
    const uint32_t format =
        read_be32(memory_, descriptor + 0x14, pc) & 0x3Fu;
    const uint32_t aa = read_be32(memory_, descriptor + 0x18, pc);
    const uint32_t image_size = read_be32(memory_, descriptor + 0x20, pc);
    const uint32_t image = read_be32(memory_, descriptor + 0x24, pc);
    const uint32_t mode = read_be32(memory_, descriptor + 0x30, pc);
    const uint32_t swizzle = read_be32(memory_, descriptor + 0x34, pc);
    const uint32_t pitch = read_be32(memory_, descriptor + 0x3C, pc);
    if (width == 0 || height == 0 || pitch < width ||
        (format != 0x16 && format != 0x19 && format != 0x1A) || aa != 0 ||
        !supported_surface_mode(mode) || image == 0 || image_size < 4) {
        throw GuestFault("unsupported GX2 color scan-copy surface: width=" +
                             std::to_string(width) + " height=" +
                             std::to_string(height) + " format=" +
                             std::to_string(format) + " aa=" +
                             std::to_string(aa) + " mode=" +
                             std::to_string(mode) + " swizzle=" +
                             std::to_string(swizzle) + " pitch=" +
                             std::to_string(pitch) + " image=" +
                             std::to_string(image) + " image_size=" +
                             std::to_string(image_size),
                         descriptor, kColorBufferSize, pc,
                         MemoryAccess::read);
    }
    memory_.validate_range(image, image_size, pc, MemoryAccess::read);
    const uint64_t scan_size =
        static_cast<uint64_t>(scan.pitch) * scan.height * 4;
    if (scan.pitch < scan.width || scan_size > scan.size) {
        throw GuestFault("invalid GX2 scan-buffer layout", scan.address,
                         scan.size, pc, MemoryAccess::write);
    }

    // pmspeed2 NWIIU_SCAN_COPY_TABLE=1: the per-pixel tiling arithmetic
    // (surface_pixel_offset) is identical every frame for one surface/scan
    // layout, so it is computed once into an offset table.
    static const bool copy_table_on =
        NWII_CACHED_GETENV("NWIIU_SCAN_COPY_TABLE") != nullptr;
    if (copy_table_on) {
        const ScanKey key{width, height, pitch,      mode,       swizzle,
                          scan.width, scan.height, scan.pitch, image_size, 1};
        std::shared_ptr<const std::vector<uint32_t>> table;
        for (const auto& entry : scan_tables_) {
            if (entry.second != nullptr && entry.first == key &&
                !entry.second->empty()) {
                table = entry.second;
            }
        }
        if (table == nullptr) {
            auto built = std::make_shared<std::vector<uint32_t>>(
                static_cast<std::size_t>(scan.width) * scan.height, 0);
            for (uint32_t y = 0; y < scan.height; ++y) {
                const uint32_t source_y = static_cast<uint32_t>(
                    static_cast<uint64_t>(height) * y / scan.height);
                for (uint32_t x = 0; x < scan.width; ++x) {
                    const uint32_t source_x = static_cast<uint32_t>(
                        static_cast<uint64_t>(width) * x / scan.width);
                    const uint32_t source_offset = surface_pixel_offset(
                        source_x, source_y, pitch, mode, swizzle, 4);
                    if (source_offset > image_size - 4) {
                        for (auto& entry : scan_tables_) {
                            entry.second.reset();
                        }
                        throw GuestFault(
                            "invalid GX2 color surface image size", image,
                            image_size, pc, MemoryAccess::read);
                    }
                    (*built)[static_cast<std::size_t>(y) * scan.width + x] =
                        source_offset;
                }
            }
            scan_tables_[scan_tables_next_] = {key, built};
            scan_tables_next_ ^= 1;
            table = built;
        }
        // pmgmem NWIIU_SCAN_GUEST_LAZY=1: every check above (descriptor,
        // ranges, layout, table / image-size fault) already ran; only the
        // read + de-tile + write of the whole image is deferred. A newer copy
        // to the same target replaces the pending one (it rewrites the same
        // pitch*height*4 area completely).
        if (scan_guest_lazy_level() >= 1 && !async_render_ && scan_target >= 0 &&
            !lazy_scan_sticky_[scan_target]) {
            memory_.validate_range(scan.address,
                                   static_cast<uint32_t>(scan_size), pc,
                                   MemoryAccess::write);
            auto& pending = lazy_scan_[scan_target];
            pending.active = true;
            pending.image = image;
            pending.image_size = image_size;
            pending.bgra = format == 0x19;
            pending.unscaled_width = width == scan.width;
            pending.scan = scan;
            pending.table = std::move(table);
            pending.pc = pc;
            ++lazy_scan_deferred_;
            return;
        }
        apply_scan_copy(image, image_size, scan, format == 0x19, *table, pc,
                        width == scan.width);
        return;
    }
    surface_scratch_.resize(image_size);
    memory_.read_bytes(image, surface_scratch_, pc);
    scan_scratch_.assign(static_cast<std::size_t>(scan_size), 0);
    for (uint32_t y = 0; y < scan.height; ++y) {
        const uint32_t source_y =
            static_cast<uint32_t>(static_cast<uint64_t>(height) * y /
                                  scan.height);
        for (uint32_t x = 0; x < scan.width; ++x) {
            const uint32_t source_x =
                static_cast<uint32_t>(static_cast<uint64_t>(width) * x /
                                      scan.width);
            const uint32_t source_offset = surface_pixel_offset(
                source_x, source_y, pitch, mode, swizzle, 4);
            if (source_offset > image_size - 4) {
                throw GuestFault("invalid GX2 color surface image size", image,
                                 image_size, pc, MemoryAccess::read);
            }
            const std::size_t destination =
                (static_cast<std::size_t>(y) * scan.pitch + x) * 4;
            if (format == 0x19) {
                scan_scratch_[destination] =
                    surface_scratch_[source_offset + 2];
                scan_scratch_[destination + 1] =
                    surface_scratch_[source_offset + 1];
                scan_scratch_[destination + 2] =
                    surface_scratch_[source_offset];
                scan_scratch_[destination + 3] =
                    surface_scratch_[source_offset + 3];
            } else {
                std::copy_n(surface_scratch_.data() + source_offset, 4,
                            scan_scratch_.data() + destination);
            }
        }
    }
    memory_.write_bytes(scan.address, scan_scratch_, pc);
}


void Gx2Runtime::apply_scan_copy(uint32_t image, uint32_t image_size,
                                 const Gx2ScanBufferState& scan, bool bgra,
                                 const std::vector<uint32_t>& table,
                                 uint32_t pc, bool unscaled_width) {
    const uint64_t scan_size =
        static_cast<uint64_t>(scan.pitch) * scan.height * 4;
    // heapscan NWIIU_SCAN_COPY_FAST=1: de-tile straight from the guest image
    // into the guest scan buffer (no read copy, no zeroed scratch, no write
    // copy), in row bands on the worker pool. Same validation order (read,
    // then write) and the same bytes; falls back when the two ranges overlap,
    // the memory has no arena, or a memory write trace is on.
    static const bool traces = std::getenv("NWIIU_CS_SYNC_TRACE") != nullptr ||
                               std::getenv("NWIIU_COLOR_TABLE_TRACE") != nullptr ||
                               std::getenv("NWIIU_FS_TRACE") != nullptr ||
                               std::getenv("NWIIU_POOL_TRACE") != nullptr ||
                               std::getenv("NWIIU_MATRIX_TRACE") != nullptr;
    const bool overlap = uint64_t{image} < uint64_t{scan.address} + scan_size &&
                         uint64_t{scan.address} < uint64_t{image} + image_size;
    if (scan_copy_fast_on() && !traces && !overlap && memory_.has_arena() &&
        scan_size <= 0xFFFFFFFFull) {
        const uint8_t* src =
            memory_.checked_span(image, image_size, pc, MemoryAccess::read);
        uint8_t* dst = memory_.checked_span(
            scan.address, static_cast<uint32_t>(scan_size), pc, MemoryAccess::write);
        if (src != nullptr && dst != nullptr) {
            // revA: pages first (residency, before the direct writes), the nxgen bump only after the
            // bytes landed (below): bumped first, a reader could label the old bytes with the new
            // generation (write_gen.h: generation read before the copy).
            memory_.mark_pages_written(scan.address, static_cast<uint32_t>(scan_size));
            static const bool quads = [] {
                const char* v = NWII_CACHED_GETENV("NWIIU_SCAN_QUADS");
                return v && v[0] == '1' && v[1] == 0;
            }();
            if (quads && unscaled_width && !bgra) {
                scan_copy_rgba_quads(table.data(), src, dst, scan.width,
                                     scan.height, scan.pitch, kScanCopyBands);
            } else {
                scan_apply_offsets_parallel(table.data(), src, dst, scan.width,
                                            scan.height, scan.pitch, bgra, kScanCopyBands);
            }
            wgen::note_write(scan.address, scan_size, wgen::kSrcMemWrite);
            ++scan_copy_fast_count_;
            return;
        }
    }
    surface_scratch_.resize(image_size);
    memory_.read_bytes(image, surface_scratch_, pc);
    scan_scratch_.assign(static_cast<std::size_t>(scan_size), 0);
    scan_apply_offsets(table.data(), surface_scratch_.data(),
                       scan_scratch_.data(), scan.width, scan.height,
                       scan.pitch, bgra);
    memory_.write_bytes(scan.address, scan_scratch_, pc);
}

bool Gx2Runtime::scan_guest_skip_on() {
    static const bool on = [] {
        const char* value = NWII_CACHED_GETENV("NWIIU_SCAN_GUEST_SKIP");
        return value != nullptr && value[0] == '1';
    }();
    return on;
}

int Gx2Runtime::scan_guest_lazy_level() {
    static const int level = [] {
        const char* value = NWII_CACHED_GETENV("NWIIU_SCAN_GUEST_LAZY");
        return value == nullptr ? 0 : std::atoi(value);
    }();
    return level;
}

void Gx2Runtime::flush_lazy_scan_target(int index) {
    auto& pending = lazy_scan_[index];
    if (!pending.active) {
        return;
    }
    pending.active = false;
    ++lazy_scan_flushes_;
    apply_scan_copy(pending.image, pending.image_size, pending.scan,
                    pending.bgra, *pending.table, pending.pc, pending.unscaled_width);
    pending.table.reset();
}

void Gx2Runtime::flush_lazy_scan_all() {
    flush_lazy_scan_target(0);
    flush_lazy_scan_target(1);
}

void Gx2Runtime::flush_lazy_scan_overlapping(uint32_t address, uint32_t size) {
    const auto overlaps = [&](uint32_t base, uint64_t length) {
        return static_cast<uint64_t>(address) < base + length &&
               base < static_cast<uint64_t>(address) + size;
    };
    for (int index = 0; index < 2; ++index) {
        const auto& pending = lazy_scan_[index];
        if (pending.active &&
            (overlaps(pending.image, pending.image_size) ||
             overlaps(pending.scan.address,
                      static_cast<uint64_t>(pending.scan.pitch) *
                          pending.scan.height * 4))) {
            flush_lazy_scan_target(index);
        }
    }
}

Gx2DisplayListContext& Gx2Runtime::current_display_list() {
    const uint32_t core = machine_ == nullptr ? 0 : machine_->current_core_id();
    return state_.display_lists[core];
}

namespace {
// pmfix F4: NWIIU_STATE_REGS=1 decodes the Reg-struct state setters.
bool state_regs_on() {
    static const bool on =
        state_regs_enabled(NWII_CACHED_GETENV("NWIIU_STATE_REGS"));
    return on;
}
// NWIIU_PACE_VSYNC_SLEEP=1: paced vsync waits and flip waits block the guest
// thread instead of the host thread (see GX2WaitForVsync / SwapScanBuffers).
bool pace_vsync_sleep() {
    static const bool on = [] {
        const char* v = NWII_CACHED_GETENV("NWIIU_PACE_VSYNC_SLEEP");
        return v != nullptr && v[0] == '1';
    }();
    return on;
}

// Returns the wake tick armed (0 = relative sleep, tick not known here). nxcore2free: the caller marks the sleeper
// (timed_park.h) so the idle path can split sleep_off by sleeper.
uint64_t sleep_for_paced_flip(Machine& machine, const GuestClockTie& tie, SwapPacer::Wait wait) {
    static const char* absolute = NWII_CACHED_GETENV("NWIIU_ABSOLUTE_VSYNC");
    if (absolute != nullptr && absolute[0] == '0') {
        machine.sleep_current(std::max<uint64_t>(1, tie.ticks_for_ns(wait.remaining_ns())));
        return 0;
    }
    // If the deadline already passed, the next scheduler turn can wake
    // this guest immediately. Still yield so other runnable cores get a turn.
    const uint64_t tick = tie.deadline_ticks(wait.deadline_ns);
    machine.sleep_current_until(tick);
    return tick;
}
}  // namespace

static bool indexed_draw_command(std::string_view name) {
    return name == "GX2DrawIndexedEx" || name == "GX2DrawIndexedEx2";
}

uint32_t Gx2Runtime::register_display_list_handler(std::string name,
                                                   HleHandler handler) {
    const auto prepared =
        !registering_builtin_handlers_ ? PreparedCommand::generic
        : name == "GX2SetVertexShader" ? PreparedCommand::vertex_shader
        : name == "GX2SetPixelShader" ? PreparedCommand::pixel_shader
        : name == "GX2SetFetchShader" ? PreparedCommand::fetch_shader
        : name == "GX2SetVertexUniformReg" ? PreparedCommand::vertex_uniforms
        : name == "GX2SetPixelUniformReg" ? PreparedCommand::pixel_uniforms
        : name == "GX2SetVertexUniformBlock" ? PreparedCommand::vertex_block
        : name == "GX2SetPixelUniformBlock" ? PreparedCommand::pixel_block
        : name == "GX2SetVertexTexture" ? PreparedCommand::vertex_texture
        : name == "GX2SetPixelTexture" ? PreparedCommand::pixel_texture
        : name == "GX2SetAttribBuffer" ? PreparedCommand::attrib_buffer
        : PreparedCommand::generic;
    display_list_prepared_commands_.push_back(prepared);
    // nxstage: merge rules assume the builtin semantics of the command (an extension of the same name: none)
    display_list_stage_merge_.push_back(registering_builtin_handlers_ ? gx2stage::merge_class(name)
                                                                      : gx2stage::Merge::none);
    display_list_stack_words_.push_back(
        name == "GX2SetDepthStencilControl" ? 5
        : name == "GX2SetPolygonControl"    ? 1
                                             : 0);
    display_list_payload_bytes_.push_back(
        // stream-out: the GX2StreamOutBuffer (r4) as recorded; games build it
        // on the stack (Yoshi's Woolly World)
        stream_out_payload_command(name) ? kGx2StreamOutBufferSize :
        name == "GX2SetPixelTexture" ||
                name == "GX2SetColorBuffer" ||
                name == "GX2SetColorBufferRegs"
            ? kTextureSize
        : name == "GX2SetViewportReg" ? 48u
        : name == "GX2SetTargetChannelMasksReg" ? 4u
        : name == "GX2SetScissorReg" ? 8u
        : (name == "GX2SetBlendControlReg" || name == "GX2SetColorControlReg")
            ? 8u
        : (state_regs_on() && (name == "GX2SetDepthStencilControlReg" ||
                               name == "GX2SetPolygonControlReg"))
            ? 4u
        : (state_regs_on() && (name == "GX2SetAlphaTestReg" ||
                               name == "GX2SetStencilMaskReg"))
            ? 8u
        // wwhd4 NWIIU_POLY_OFFSET: the register words as recorded
        : (poly_offset_enabled() && name == "GX2SetPolygonOffsetReg") ? 20u
        // wwhd5 NWIIU_DL_SAMPLER_VALUE: the sampler words as recorded
        : dl_sampler_payload_bytes(dl_sampler_value_enabled(), name) != 0
            ? kGx2SamplerSize
        // wwhd5 NWIIU_BLEND_CONSTANT: the blend constant registers as recorded
        : blend_constant_payload_bytes(blend_constant_enabled(), name) != 0
            ? kGx2BlendConstantColorRegSize
            // wwhd4 NWIIU_DL_DEPTH_VIEW: the depth buffer (its view slice)
            // as it was when the command was recorded
            : dl_depth_payload_bytes(dl_depth_view_enabled(),
                                     name == "GX2SetDepthBuffer" ||
                                         name == "GX2ClearDepthStencilEx",
                                     kDepthBufferSize));
    display_list_payload_arg_.push_back(
        indexed_draw_command(name) ? PayloadArg::indices_r6
        : (name == "GX2SetVertexUniformReg" || name == "GX2SetPixelUniformReg")
            ? PayloadArg::uniforms_r5
        : name == "GX2CopySurface" ? PayloadArg::surface_pair_r3_r6
        : name == "GX2ConvertDepthBufferToTextureSurface" ? PayloadArg::depth_pair_r3_r4
        : stream_out_payload_command(name) ? PayloadArg::r4
            : PayloadArg::r3);
    {
        // nxpmlist profile kinds (gx2_list_data.h)
        const PayloadArg arg = display_list_payload_arg_.back();
        display_list_ld_kind_.push_back(
            arg == PayloadArg::uniforms_r5 ? listdata::kUniform
            : name.starts_with("GX2Draw") ? listdata::kDraw
            : prepared != PreparedCommand::generic ? listdata::kSetter
                                                   : listdata::kOther);
        display_list_ld_wb_.push_back(
            arg == PayloadArg::indices_r6 ? listdata::kWbIndex
            : arg == PayloadArg::uniforms_r5 ? listdata::kWbUniform
            : (name == "GX2SetPixelTexture" || name == "GX2SetColorBuffer" || name == "GX2SetColorBufferRegs")
                ? listdata::kWbTexture
                : listdata::kWbOther);
    }
    display_list_handler_names_.push_back(std::move(name));
    display_list_handlers_.push_back(std::move(handler));
    return static_cast<uint32_t>(display_list_handlers_.size());
}

uint32_t Gx2Runtime::display_list_index(std::string_view name) {
    if (const auto it = display_list_index_by_name_.find(name);
        it != display_list_index_by_name_.end()) {
        return it->second;
    }
    // First registered handler of that name, as the linear searches pick.
    // Only hits are cached: a handler registered later is still found.
    for (size_t index = 0; index < display_list_handler_names_.size(); ++index) {
        if (display_list_handler_names_[index] == name) {
            const auto value = static_cast<uint32_t>(index + 1);
            display_list_index_by_name_.emplace(std::string(name), value);
            return value;
        }
    }
    return 0;
}

// nxrecalloc NWIIU_NX_GX2_REC_ARENA: End moves the recorded commands (same order) into the best-fitting emptied
// buffer of the pool (smallest capacity >= size), so the table holds fitted buffers and the recording buffer keeps
// its grown capacity for the next list. No fitting buffer: one heap reserve (counted, warm-up / new list sizes).
void Gx2Runtime::rec_end_swap(std::vector<RecordedDisplayListCommand>& commands,
                              std::vector<RecordedDisplayListCommand>& finished) {
    const size_t n = commands.size();
    if (n != 0) {
        auto& pool = rec_vec_pool_;
        size_t best = pool.size();
        for (size_t i = 0; i < pool.size(); ++i)
            if (pool[i].capacity() >= n && (best == pool.size() || pool[i].capacity() < pool[best].capacity()))
                best = i;
        if (best != pool.size()) {
            finished.swap(pool[best]);
            if (best + 1 != pool.size()) pool[best].swap(pool.back());
            pool.pop_back();
        } else {
            finished.reserve(n);
            recarena::counters().end_heap.fetch_add(1, std::memory_order_relaxed);
        }
        std::move(commands.begin(), commands.end(), std::back_inserter(finished));
    }
    commands.clear();
}
// A replaced / dropped recording's commands: their payloads go back to their arenas (atomic releases), the buffer
// to the pool (bounded; beyond it the buffer is freed, counted).
void Gx2Runtime::rec_recycle(std::vector<RecordedDisplayListCommand>&& old) {
    std::vector<RecordedDisplayListCommand> buffer = std::move(old);
    buffer.clear();
    if (buffer.capacity() == 0) return;
    auto& pool = rec_vec_pool_;
    if (pool.capacity() < kRecVecPool) pool.reserve(kRecVecPool);  // once
    if (pool.size() < kRecVecPool) pool.push_back(std::move(buffer));
    else recarena::counters().vec_dropped.fetch_add(1, std::memory_order_relaxed);
}
// The table entry of `address`; a new address reuses a node of a dropped list (word on) instead of a heap node.
Gx2Runtime::RecordedDisplayList& Gx2Runtime::rec_list_entry(uint32_t address) {
    if (recarena::active() == 0 || rec_node_pool_.empty()) return recorded_display_lists_[address];
    if (const auto it = recorded_display_lists_.find(address); it != recorded_display_lists_.end())
        return it->second;
    auto node = std::move(rec_node_pool_.back());
    rec_node_pool_.pop_back();
    node.key() = address;
    return recorded_display_lists_.insert(std::move(node)).position->second;
}

// nxrecarena2: a recording was stored at `address` (End): queue it young, then pump both FIFOs. A recording that
// survived its age (or any, under arena pressure) gets its payloads copied out of the young arena; see rec_arena.h.
void Gx2Runtime::rec_age_stored(uint32_t address, RecordedDisplayList& entry) {
    entry.arena_gen = ++rec_arena_gen_;
    rec_age_young_.push({address, entry.arena_gen, uint64_t{state_.swap_count} + recarena::age_young()});
    struct PromoTime {  // nxpmlist profile: every pump is timed (promotion is bursty)
        uint64_t t0 = listdata::mode() != listdata::kOff ? listdata::now_ticks() : 0;
        ~PromoTime() {
            if (t0 != 0) listdata::stats().promo_ns.fetch_add(listdata::ns_since(t0), std::memory_order_relaxed);
        }
    } promo_time;
    recarena::pump(rec_age_young_, rec_age_old_, state_.swap_count,
                   [this](const recarena::AgeItem& item, bool from_young) {
                       const auto it = recorded_display_lists_.find(item.address);
                       if (it == recorded_display_lists_.end() || it->second.arena_gen != item.gen)
                           return recarena::Visit::gone;
                       if (std::find(active_replay_lists_.begin(), active_replay_lists_.end(), item.address) !=
                           active_replay_lists_.end())
                           return recarena::Visit::busy;  // a replay may hold pointers into the payloads
                       return recarena::promote_commands(it->second.commands, from_young) ? recarena::Visit::moved
                                                                                          : recarena::Visit::none;
                   });
}

bool Gx2Runtime::record_display_list_command(uint32_t command,
                                             const CPUContext& cpu) {
    auto& display_list = current_display_list();
    if (!display_list.active) {
        return false;
    }
    const uint32_t core =
        machine_ == nullptr ? 0 : machine_->current_core_id();
    const uint32_t stack_words =
        display_list_stack_words_[command - 1];
    const uint32_t payload = display_list_payload_bytes_[command - 1];
    const uint32_t command_size = kDisplayListCommandTokenSize;
    if (display_list.size > display_list.capacity ||
        display_list.capacity - display_list.size < command_size) {
        std::fprintf(stderr,
                     "DL_CAPACITY address=%08X capacity=%08X used=%08X "
                     "command=%u name=%s core=%u pc=%08X\n",
                     display_list.address, display_list.capacity,
                     display_list.size, command,
                     display_list_handler_names_[command - 1].c_str(),
                     machine_ == nullptr ? 0 : machine_->current_core_id(),
                     cpu.pc);
        throw GuestFault("GX2 display list capacity exceeded",
                         display_list.address + display_list.size,
                         command_size, cpu.pc, MemoryAccess::write);
    }

    if (NWII_CACHED_GETENV("NWIIU_DL_NAMES") != nullptr) {
        std::fprintf(stderr, "DLREC %s r3=%08X r4=%08X r5=%08X lr=%08X\n",
                     display_list_handler_names_[command - 1].c_str(),
                     cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.lr);
    }
    // Payload plan: total bytes, then up to two guest ranges copied into it (the rest is zero).
    uint32_t total = 0, src1 = 0, len1 = 0, src2 = 0, off2 = 0, len2 = 0;
    const auto& name = display_list_handler_names_[command - 1];
    // gx2lean record: the payload kind is precomputed per command (same
    // classification as the name compares below).
    const bool lean_record = gx2lean::on(gx2lean::kRecord);
    const PayloadArg payload_arg = display_list_payload_arg_[command - 1];
    if (payload_arg == PayloadArg::depth_pair_r3_r4) {
        // Both descriptors may live on the caller's stack. Snapshot the full
        // depth view and destination surface, keeping their image pointers live.
        total = kDepthReplayStride + kCopySurfaceReplayStride;
        src1 = cpu.gpr[3], len1 = kDepthBufferSize;
        src2 = cpu.gpr[4], off2 = kDepthReplayStride, len2 = kCopySurfaceDescriptorSize;
    } else if (payload_arg == PayloadArg::surface_pair_r3_r6) {
        // The application can reuse temporary GX2Surface descriptors while
        // the recorded copy must continue to refer to the two original images.
        total = 2u * kCopySurfaceReplayStride;
        src1 = cpu.gpr[3], len1 = kCopySurfaceDescriptorSize;
        src2 = cpu.gpr[6], off2 = kCopySurfaceReplayStride, len2 = kCopySurfaceDescriptorSize;
    } else if (lean_record ? payload_arg == PayloadArg::indices_r6
                    : indexed_draw_command(name)) {
        const uint32_t index_size =
            cpu.gpr[5] == 0 || cpu.gpr[5] == 4 ? 2u : 4u;
        const uint64_t bytes =
            static_cast<uint64_t>(cpu.gpr[4]) * index_size;
        if (bytes > std::numeric_limits<uint32_t>::max()) {
            throw GuestFault("GX2 display list index data is too large",
                             cpu.gpr[6], cpu.gpr[4], cpu.pc,
                             MemoryAccess::read);
        }
        src1 = cpu.gpr[6];
        total = len1 = static_cast<uint32_t>(bytes);
    } else if (lean_record ? payload_arg == PayloadArg::uniforms_r5
                           : (name == "GX2SetVertexUniformReg" ||
                              name == "GX2SetPixelUniformReg")) {
        if (cpu.gpr[4] > std::numeric_limits<uint32_t>::max() / 4) {
            throw GuestFault("GX2 display list uniform data is too large",
                             cpu.gpr[5], cpu.gpr[4], cpu.pc,
                             MemoryAccess::read);
        }
        src1 = cpu.gpr[5];
        total = len1 = cpu.gpr[4] * 4;
        if (NWII_CACHED_GETENV("NWIIU_UNIFORM_TRACE") != nullptr &&
            name == "GX2SetVertexUniformReg" &&
            cpu.gpr[3] < 20 && cpu.gpr[3] + cpu.gpr[4] > 12) {
            std::fprintf(stderr,
                         "VS-RECORD pc=%08X lr=%08X data=%08X "
                         "offset=%u count=%u\n",
                         cpu.pc, cpu.lr, cpu.gpr[5], cpu.gpr[3], cpu.gpr[4]);
        }
    } else if (payload_arg == PayloadArg::r4) {
        if (cpu.gpr[4] != 0) {
            src1 = cpu.gpr[4];
            total = len1 = payload;
        }
    } else if (payload != 0 && cpu.gpr[3] != 0) {
        src1 = cpu.gpr[3];
        total = len1 = payload;
    }
    std::array<uint32_t, 8> stack_vals{};
    const uint32_t stack = cpu.gpr[1] + stack_arg_offset_;
    for (uint32_t index = 0; index < stack_words; ++index) {
        stack_vals[index] = memory_.read32(stack + index * 4, cpu.pc);
    }
    const auto fill = [&](uint8_t* to) {
        if (len2 != 0 || len1 != total) std::memset(to, 0, total);
        if (len1 != 0) memory_.read_bytes(src1, std::span<uint8_t>(to, len1), cpu.pc);
        if (len2 != 0) memory_.read_bytes(src2, std::span<uint8_t>(to + off2, len2), cpu.pc);
    };

    // nxstage NWIIU_NX_GX2_STAGE (gx2_stage.h): compact record into this core's staging stream.
    if (stage_mode_ != gx2stage::Mode::off) {
        std::array<uint32_t, 8> gpr;
        std::array<uint64_t, 8> fpr;
        for (uint32_t index = 0; index < 8; ++index) {
            gpr[index] = cpu.gpr[3 + index];
            fpr[index] = cpu.fpr[1 + index][0];
        }
        gx2stage::In in;
        in.command = command;
        in.gpr = gpr.data();
        in.fpr = fpr.data();
        in.stack = stack_vals.data();
        in.nstack = stack_words;
        in.bytes = total;
        in.merge = display_list_stage_merge_[command - 1];
        auto& stream = stage_streams_[core];
        auto& st = stage_stats_[core];
        if (uint8_t* to = stream.append(in, st)) {
            try {
                fill(to);
            } catch (...) {
                stream.rollback(st);
                throw;
            }
        }
        if (stage_mode_ == gx2stage::Mode::on) {
            display_list.size += command_size;
            return true;
        }
    }

    const recarena::Hot hot_probe;  // nxrecalloc test probe
    // nxrecalloc NWIIU_NX_GX2_REC_ARENA: the payload below comes from this core's arena (no heap lock).
    const recarena::Scope arena_scope(core);
    RecordedDisplayListCommand recorded;
    recorded.command = command;
    for (uint32_t index = 0; index < 8; ++index) {
        recorded.gpr[index] = cpu.gpr[3 + index];
        recorded.fpr[index] = cpu.fpr[1 + index][0];
    }
    for (uint32_t index = 0; index < stack_words && index < recorded.stack.size(); ++index)
        recorded.stack[index] = stack_vals[index];
    if (total != 0) {
        recorded.data.resize(total);
        fill(recorded.data.data());
    }

    if (listdata::mode() != listdata::kOff) [[unlikely]] {
        auto& st = listdata::stats();
        st.rec[display_list_ld_kind_[command - 1]].fetch_add(1, std::memory_order_relaxed);
        st.rec_bytes.fetch_add(sizeof(RecordedDisplayListCommand), std::memory_order_relaxed);
        st.pay_bytes.fetch_add(recorded.data.size(), std::memory_order_relaxed);
    }
    recording_display_lists_[core].push_back(std::move(recorded));
    display_list.size += command_size;
    return true;
}

// nxstage: the staged records of `core` become RecordedDisplayListCommands of the recording (=1), or are compared
// with the ones the old path recorded since the last flush (check). Called before anything else touches the vector.
void Gx2Runtime::stage_flush(uint32_t core) {
    if (stage_mode_ == gx2stage::Mode::off) return;
    auto& stream = stage_streams_[core];
    auto& st = stage_stats_[core];
    auto& commands = recording_display_lists_[core];
    if (stage_mode_ == gx2stage::Mode::check) {
        const size_t mark = std::min(stage_mark_[core], commands.size());
        if (!stream.empty() || mark != commands.size()) {
            std::vector<gx2stage::Ref> old;
            old.reserve(commands.size() - mark);
            for (size_t i = mark; i < commands.size(); ++i) {
                const auto& c = commands[i];
                gx2stage::Ref r;
                r.command = c.command;
                r.gpr = c.gpr;
                r.fpr = c.fpr;
                r.nstack = display_list_stack_words_[c.command - 1];
                for (uint32_t w = 0; w < r.nstack && w < r.stack.size(); ++w) r.stack[w] = c.stack[w];
                r.data.assign(c.data.begin(), c.data.end());
                old.push_back(std::move(r));
            }
            const auto ref = gx2stage::reference_merge(old, [this](uint32_t cmd) {
                return display_list_stage_merge_[cmd - 1];
            });
            ++st.check_flushes;
            st.check_records += ref.size();
            size_t bad_at = 0;
            if (!gx2stage::same_records(stream, ref, &bad_at)) {
                if (st.check_bad++ < 16)
                    std::fprintf(stderr, "nxstage-mismatch core=%u records=%zu at=%zu swap=%llu\n", core, ref.size(),
                                 bad_at, static_cast<unsigned long long>(state_.swap_count));
            }
            ++st.flushes;
        }
        stream.reset();
        stage_mark_[core] = commands.size();
        return;
    }
    if (stream.empty()) return;
    const recarena::Scope arena_scope(core);
    stream.for_each([&](const gx2stage::View& v) {
        RecordedDisplayListCommand& c = commands.emplace_back();
        c.command = v.command;
        c.gpr = v.gpr;
        c.fpr = v.fpr;
        for (uint32_t w = 0; w < v.nstack && w < c.stack.size(); ++w) c.stack[w] = v.stack[w];
        if (v.bytes != 0) c.data.assign(v.data, v.data + v.bytes);
    });
    ++st.flushes;
    stream.reset();
}

void Gx2Runtime::stage_mark(uint32_t core) {
    if (stage_mode_ == gx2stage::Mode::check) stage_mark_[core] = recording_display_lists_[core].size();
}

void Gx2Runtime::stage_report() {
    gx2stage::Stats sum;
    for (size_t core = 0; core < stage_stats_.size(); ++core) {
        const auto& s = stage_stats_[core];
        sum.calls += s.calls, sum.stored += s.stored, sum.same += s.same, sum.uniform += s.uniform;
        sum.words += s.words, sum.flushes += s.flushes, sum.blocks += s.blocks, sum.rollbacks += s.rollbacks;
        sum.check_flushes += s.check_flushes, sum.check_records += s.check_records, sum.check_bad += s.check_bad;
    }
    gx2stage::Stats d = sum;
    d.calls -= stage_prev_.calls, d.stored -= stage_prev_.stored, d.same -= stage_prev_.same;
    d.uniform -= stage_prev_.uniform, d.words -= stage_prev_.words, d.flushes -= stage_prev_.flushes;
    const double frames = static_cast<double>(state_.swap_count - std::min<uint64_t>(stage_prev_swap_, state_.swap_count));
    char text[512];
    gx2stage::format_line(text, sizeof text, state_.swap_count, stage_mode_, d, frames);
    std::fprintf(stderr, "%s\n", text);
    stage_prev_ = sum;
    stage_prev_swap_ = state_.swap_count;
}

void Gx2Runtime::on_guest_copy(uint32_t destination, uint32_t source,
                               uint32_t count) {
    if (!count || source == destination) return;
    // nxmemfree: an ungated copy (mem_ungated.h) whose ranges hold no list page: nothing here would change.
    if (memfree::t_skip_table) return;
    // nxgate NWIIU_GX2_GATE=own: the owner thread's GX2 setters run under the GX2 lock only (gx2_gate.h); this
    // reads their bind state and edits the list table, so it takes the GX2 lock too (no-op when the word is off).
    const gx2gate::CopyGuard gx2_guard;
    if (recorded_display_lists_.empty()) return;
    sliceprobe::note_table(sliceprobe::kTableMiss);  // nxprobes

    // The host commands live outside guest RAM. Engines often record into
    // a scratch buffer, memcpy the returned byte count into a permanent
    // allocation, then immediately overwrite the scratch list. Take a deep
    // copy before invalidating the destination (memmove can overlap).
    // Never transfer ownership of a replay block or an in-flight fence.
    std::optional<RecordedDisplayList> copy;
    if (const auto it = recorded_display_lists_.find(source);
        it != recorded_display_lists_.end() && it->second.size == count) {
        copy.emplace(it->second);
        copy->capacity = count;
        copy->replay_address = 0;
        copy->replay_capacity = 0;
        copy->live_barrier = 0;
        copy->memo_valid = false;  // nxL3: no block yet
        copy->rec_id = 0;          // nxrbr0: a new recording
        copy->pkt_site = 0;        // nxpktcache: the destination's identity, below
        ++pkt_rec_copy_;
        copy->xfer_seen = false;
        copy->xfer_memo.reset();   // nxdlxfer: memo of the source entry stays with it
        copy->xfer_ok = 0;
        copy->arena_gen = 0;  // nxrecarena2: heap payloads, not queued
        copy->last_used = state_.swap_count;
    }

    // A replacement may also be raw PM4. Drop overwritten metadata so the
    // normal packet decoder sees it instead of stale HLE commands. Visit
    // only the affected address range, never scan the entire list table.
    auto it = recorded_display_lists_.lower_bound(destination);
    if (it != recorded_display_lists_.begin()) {
        const auto prior = std::prev(it);
        if (uint64_t{prior->first} + prior->second.size > destination) it = prior;
    }
    const uint64_t end = uint64_t{destination} + count;
    // nxpktcache NWIIU_NX_PKT_STABLE=site: a copy onto the start of a list keeps that list's packet identity
    if (copy && pkt_stable_site_)
        if (const auto at = recorded_display_lists_.find(destination);
            at != recorded_display_lists_.end() && at->second.pkt_site != 0) {
            copy->pkt_site = at->second.pkt_site;
            ++pkt_site_kept_copy_;
        }
    while (it != recorded_display_lists_.end() && it->first < end) {
        if (std::find(active_replay_lists_.begin(), active_replay_lists_.end(),
                      it->first) != active_replay_lists_.end()) {
            ++it;
            continue;
        }
        release_replay_block(it->second.replay_address, it->second.replay_capacity);
        it = erase_list(it);
        sliceprobe::note_table(sliceprobe::kTableHit);
    }
    if (copy) {
        sliceprobe::note_table(sliceprobe::kTableHit);
        recorded_display_lists_.try_emplace(it, destination, std::move(*copy));
        mark_list_pages(destination, count);  // nxmemfree
        dl_page_sync(destination);            // pmstall HOT_IMPORT=copy
        retire_stale_display_lists();
    }
}

void Gx2Runtime::enable_dl_page_map() {
    dl_pages_.enable();
    dl_page_rebuild();
}

bool Gx2Runtime::replay_block_is_bound(uint32_t address, uint32_t capacity) const {
    const auto contains = [=](uint32_t pointer) {
        return capacity != 0 && pointer != 0 &&
               uint64_t{pointer} < uint64_t{address} + capacity &&
               uint64_t{address} < uint64_t{pointer} + kTextureSize;
    };
    // Texture and colour setters retain descriptor addresses, not their bytes.
    // A list's last replay can be old while draws still consume these bindings.
    for (const auto pointer : state_.pixel_texture_addresses)
        if (contains(pointer)) return true;
    for (const auto pointer : state_.vertex_texture_addresses)
        if (contains(pointer)) return true;
    for (const auto& buffer : state_.color_buffers)
        if (buffer.valid && contains(buffer.args[0])) return true;
    // wwhd4 NWIIU_DL_DEPTH_VIEW: a replayed depth buffer copy stays bound too
    if (contains(state_.depth_buffer_address)) return true;
    // wwhd5 NWIIU_DL_SAMPLER_VALUE: so does a replayed sampler copy (a
    // pointer into a replay block only exists with that gate on)
    for (const auto pointer : state_.pixel_sampler_addresses)
        if (contains(pointer)) return true;
    return false;
}

// csrender stage 2b: the guest-RAM half of GX2CopySurface /
// GX2ConvertDepthBufferToTextureSurface / GX2ClearColor(BuffersEx) for a
// request the render thread did not handle after the guest had moved on.
// Descriptors come from the by-value copies; the sub-resource word is the
// OR of the call's mip / slice arguments (the fallbacks require all 0).
bool Gx2Runtime::apply_surface_fallback(
    const Gx2SurfaceOp& op, const std::array<Gx2DescriptorCopy, 2>& descriptors) {
    DescriptorOverlayMemory memory{memory_, descriptors};
    switch (op.kind) {
    case Gx2SurfaceOp::Kind::copy:
        copy_surface_values(memory, op.a, op.b, {op.sub_resource_args, 0, 0, 0, 0},
                            op.pc, op.sub_resource_args == 0);
        return true;
    case Gx2SurfaceOp::Kind::copy_depth:
        convert_depth_values(memory, op.a, op.b, op.color[2], op.color[3], op.pc);
        return true;
    case Gx2SurfaceOp::Kind::clear:
        clear_color_surface(memory, op.a, op.color, op.pc);
        return true;
    case Gx2SurfaceOp::Kind::query:
    case Gx2SurfaceOp::Kind::invalidate:
        return false;
    }
    return false;
}

// csrender F5: with a live-read render thread a released block may still be
// read by queued draws. It is quarantined with the ticket of the commands
// submitted so far and only becomes reusable once those are executed, so a
// reused block never needs a fence on the hot path.
void Gx2Runtime::free_replay_block(uint32_t capacity, uint32_t address) {
    if (render_live_) {
        replay_quarantine_.push_back({live_ticket_(), capacity, address});
    } else {
        arena_add_free(capacity, address);
    }
}

namespace {
// NWIIU_DL_SLOW: time spent in the arena-exhaustion path of one replay.
struct ArenaDiag {
    uint64_t retire_ns{}, coalesce_ns{}, pressure_ns{}, quarantine_ns{};
    uint32_t exhausted{}, coalesces{};
    uint64_t free_blocks{}, lists{};
};
thread_local ArenaDiag g_arena_diag;
bool dl_slow_enabled() {
    static const bool on =
        dlslow::parse_threshold_ms(NWII_CACHED_GETENV("NWIIU_DL_SLOW")) >= 0.0;
    return on;
}
struct ArenaTimer {
    uint64_t* acc;
    std::chrono::steady_clock::time_point t0{};
    explicit ArenaTimer(uint64_t& a) : acc(dl_slow_enabled() ? &a : nullptr) {
        if (acc) t0 = std::chrono::steady_clock::now();
    }
    ~ArenaTimer() {
        if (acc)
            *acc += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0).count());
    }
};
}  // namespace

bool Gx2Runtime::dl_arena_fast() {
    static const bool on = [] {
        const char* v = NWII_CACHED_GETENV("NWIIU_DL_ARENA_FAST");
        return v != nullptr && v[0] == '1';
    }();
    return on;
}

// Moves quarantined blocks whose commands are executed to the free list.
// wait = block until all of them are (arena pressure only).
void Gx2Runtime::flush_replay_quarantine(bool wait) {
    if (replay_quarantine_.empty()) return;
    if (wait && render_live_) {
        live_wait_(replay_quarantine_.back().ticket, rthread::kFenceBlockReuse);
    }
    const uint64_t done = render_live_ && !wait ? live_completed_()
                                                : ~uint64_t{0};
    size_t kept = 0;
    for (const auto& block : replay_quarantine_) {
        if (block.ticket <= done) {
            arena_add_free(block.capacity, block.address);
        } else {
            replay_quarantine_[kept++] = block;
        }
    }
    replay_quarantine_.resize(kept);
}

void Gx2Runtime::release_replay_block(uint32_t address, uint32_t capacity) {
    if (capacity == 0) return;
    if (replay_block_is_bound(address, capacity)) {
        retained_replay_blocks_.emplace_back(address, capacity);
    } else {
        free_replay_block(capacity, address);
    }
}

void Gx2Runtime::release_unbound_replay_blocks() {
    for (auto it = retained_replay_blocks_.begin(); it != retained_replay_blocks_.end();) {
        if (!replay_block_is_bound(it->first, it->second)) {
            free_replay_block(it->second, it->first);
            it = retained_replay_blocks_.erase(it);
        } else {
            ++it;
        }
    }
}

void Gx2Runtime::retire_stale_display_lists() {
    if (state_.swap_count - last_display_list_gc_swap_ < 120) return;
    last_display_list_gc_swap_ = state_.swap_count;
    struct RetireReport {
        Gx2Runtime* self;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        size_t lists_total;
        ~RetireReport() {
            if (!dl_slow_enabled()) return;
            const double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - t0).count();
            if (ms >= 1.0)
                std::fprintf(stderr, "DL-RETIRE swap=%u ms=%.3f lists=%zu free_blocks=%zu\n",
                             self->state_.swap_count, ms, lists_total,
                             self->arena_free_count());
        }
    } retire_report{this, std::chrono::steady_clock::now(), recorded_display_lists_.size()};
    // nxmemfree: drop the page bits of the lists erased since the last rebuild (every exit of this function).
    struct RebuildPages {
        Gx2Runtime* self;
        ~RebuildPages() { self->rebuild_list_pages(); }
    } rebuild_pages{this};
    release_unbound_replay_blocks();
    // Idle lists give back their arena block but stay callable; host copies
    // are dropped only over budget (display_list_retire.h).
    std::vector<std::map<uint32_t, RecordedDisplayList>::iterator> lists;
    std::vector<dlretire::Entry> entries;
    lists.reserve(recorded_display_lists_.size());
    entries.reserve(recorded_display_lists_.size());
    const bool fast_arena = dl_arena_fast();
    dlarena::BoundRanges bound_ranges(kTextureSize);
    if (fast_arena) {
        // same bindings replay_block_is_bound reads, gathered once per scan
        for (const auto pointer : state_.pixel_texture_addresses) bound_ranges.add(pointer);
        for (const auto pointer : state_.vertex_texture_addresses) bound_ranges.add(pointer);
        for (const auto& buffer : state_.color_buffers)
            if (buffer.valid) bound_ranges.add(buffer.args[0]);
        bound_ranges.add(state_.depth_buffer_address);  // wwhd4 NWIIU_DL_DEPTH_VIEW
        for (const auto pointer : state_.pixel_sampler_addresses)
            bound_ranges.add(pointer);  // wwhd5 NWIIU_DL_SAMPLER_VALUE
    }
    for (auto it = recorded_display_lists_.begin();
         it != recorded_display_lists_.end(); ++it) {
        if ((fast_arena
                 ? bound_ranges.bound(it->second.replay_address, it->second.replay_capacity)
                 : replay_block_is_bound(it->second.replay_address, it->second.replay_capacity)) ||
            std::find(active_replay_lists_.begin(), active_replay_lists_.end(), it->first) !=
                active_replay_lists_.end()) continue;
        lists.push_back(it);
        // Many small lists can cost more in host bookkeeping than payloads.
        constexpr size_t entry_bytes = sizeof(*it) + 4 * sizeof(void*);
        entries.push_back({it->second.last_used,
                           entry_bytes + uint64_t{it->second.payload_size} +
                               it->second.commands.capacity() *
                                   sizeof(RecordedDisplayListCommand),
                           it->second.replay_capacity != 0});
    }
    const auto plan = dlretire::plan(entries, state_.swap_count);
    const auto give_back = [&](RecordedDisplayList& list) {
        if (list.replay_capacity != 0) {
            free_replay_block(list.replay_capacity,
                                        list.replay_address);
        }
        list.replay_capacity = 0;
        list.replay_address = 0;
    };
    if (fast_arena && !render_live_) {
        // one sorted pass over the returned blocks instead of one map insert each
        std::vector<dlarena::FreeArena::Block> returned;
        returned.reserve(plan.release.size() + plan.erase.size());
        const auto collect = [&](RecordedDisplayList& list) {
            if (list.replay_capacity != 0)
                returned.push_back({list.replay_address, list.replay_capacity});
            list.replay_capacity = 0;
            list.replay_address = 0;
        };
        for (const size_t i : plan.release) collect(lists[i]->second);
        for (const size_t i : plan.erase) {
            collect(lists[i]->second);
            erase_list(lists[i]);
        }
        fast_free_.add_bulk(returned);
        return;
    }
    for (const size_t i : plan.release) give_back(lists[i]->second);
    for (const size_t i : plan.erase) {
        give_back(lists[i]->second);
        erase_list(lists[i]);
    }
}

size_t Gx2Runtime::release_display_list_blocks_under_pressure(uint32_t skip_list) {
    const size_t retained_before = retained_replay_blocks_.size();
    release_unbound_replay_blocks();
    const size_t retained_released = retained_before - retained_replay_blocks_.size();
    std::vector<std::map<uint32_t, RecordedDisplayList>::iterator> lists;
    std::vector<dlretire::Entry> entries;
    lists.reserve(recorded_display_lists_.size());
    entries.reserve(recorded_display_lists_.size());
    for (auto it = recorded_display_lists_.begin();
         it != recorded_display_lists_.end(); ++it) {
        // The list being recorded already returned its old block; its map
        // entry still names it until the new recording is stored.
        if (it->first == skip_list ||
            replay_block_is_bound(it->second.replay_address, it->second.replay_capacity) ||
            std::find(active_replay_lists_.begin(), active_replay_lists_.end(), it->first) !=
                active_replay_lists_.end()) continue;
        lists.push_back(it);
        entries.push_back({it->second.last_used, 0,
                           it->second.replay_capacity != 0});
    }
    const auto release = dlretire::pressure_release(entries, state_.swap_count);
    for (const size_t i : release) {
        RecordedDisplayList& list = lists[i]->second;
        free_replay_block(list.replay_capacity, list.replay_address);
        list.replay_capacity = 0;
        list.replay_address = 0;
    }
    if (!release.empty()) {  // rare: only when the arena is exhausted
        std::fprintf(stderr, "DL-ARENA pressure: released=%zu swap=%u\n",
                     release.size(), state_.swap_count);
    }
    return release.size() + retained_released;
}

void Gx2Runtime::report_replay_arena(bool failure, uint32_t failed_list) {
    static const bool enabled =
        NWII_CACHED_GETENV("NWIIU_DL_ARENA_CLASSES") != nullptr;
    if (!enabled) return;
    // Scans run only every 300 swaps, for at most 32 periodic reports.
    // Failure reporting is separate so the terminal allocation is never hidden.
    if (!failure) {
        if (arena_class_reports_ >= 32 ||
            (arena_class_reports_ != 0 &&
             state_.swap_count - last_arena_class_report_swap_ < 300)) return;
        ++arena_class_reports_;
        last_arena_class_report_swap_ = state_.swap_count;
    }
    uint64_t retained_bytes = 0;
    for (const auto& block : retained_replay_blocks_) retained_bytes += block.second;
    if (retained_bytes != 0) {
        std::fprintf(stderr, "DL-ARENA retained_bound_blocks=%zu retained_bound_bytes=%llu\n",
                     retained_replay_blocks_.size(),
                     static_cast<unsigned long long>(retained_bytes));
    }
    constexpr std::array<const char*, 5> names{
        "indices", "uniforms", "descriptors", "registers", "other"};
    std::array<uint64_t, 5> host{}, resident_payload{};
    // Capacity bins: <=256 B, <=4 KiB, <=64 KiB, <=1 MiB, larger.
    std::array<uint64_t, 5> size_bins{}, age_bins{};
    uint64_t reserved = 0, aligned_payload = 0, raw_payload = 0;
    uint64_t free_bytes = 0, bound_reserved = 0;
    uint32_t largest_free = 0, details = 0;
    size_t resident = 0, bound_lists = 0;
    for (const auto& [address, list] : recorded_display_lists_) {
        // The failed list has already returned its old block, while its map
        // entry still contains the old reservation. Do not count it as live.
        const bool live = list.replay_capacity != 0 &&
                          !(failure && address == failed_list);
        uint64_t aligned = 0, raw = 0;
        for (const auto& command : list.commands) {
            if (command.data.empty()) continue;
            const auto& name = display_list_handler_names_[command.command - 1];
            const size_t kind = indexed_draw_command(name) ? 0
                : (name == "GX2SetVertexUniformReg" ||
                   name == "GX2SetPixelUniformReg") ? 1
                : (name == "GX2SetPixelTexture" ||
                   name == "GX2SetColorBuffer" ||
                   name == "GX2SetColorBufferRegs") ? 2
                : name.ends_with("Reg") ? 3 : 4;
            host[kind] += command.data.size();
            if (live) resident_payload[kind] += command.data.size();
            aligned = ((aligned + 15) & ~uint64_t{15}) + command.data.size();
            raw += command.data.size();
        }
        aligned_payload += (aligned + 15) & ~uint64_t{15};
        raw_payload += raw;
        if (!live) continue;
        ++resident;
        reserved += list.replay_capacity;
        const uint32_t capacity = list.replay_capacity;
        ++size_bins[capacity <= 256 ? 0 : capacity <= 4096 ? 1
                    : capacity <= 65536 ? 2 : capacity <= 1048576 ? 3 : 4];
        const uint64_t age = state_.swap_count - list.last_used;
        // Age bins: current swap, 1..30, 31..120, 121..240, older.
        ++age_bins[age == 0 ? 0 : age <= 30 ? 1 : age <= 120 ? 2
                   : age <= 240 ? 3 : 4];
        const auto contains = [&](uint32_t pointer) {
            return pointer >= list.replay_address &&
                uint64_t{pointer} < uint64_t{list.replay_address} + capacity;
        };
        uint32_t textures = 0, colors = 0;
        for (const auto pointer : state_.pixel_texture_addresses)
            textures += contains(pointer);
        for (const auto& buffer : state_.color_buffers)
            colors += contains(buffer.args[0]);
        if (textures != 0 || colors != 0) {
            ++bound_lists;
            bound_reserved += capacity;
            if (failure && details++ < 16) {
                std::fprintf(stderr,
                    "DL-ARENA-BOUND swap=%llu list=%08X replay=%08X "
                    "capacity=%u payload=%u age=%llu textures=%u colors=%u\n",
                    static_cast<unsigned long long>(state_.swap_count), address,
                    list.replay_address, capacity, list.payload_size,
                    static_cast<unsigned long long>(age), textures, colors);
            }
        }
    }
    arena_for_each_free([&](uint32_t bytes, uint32_t) {
        free_bytes += bytes;
        largest_free = std::max(largest_free, bytes);
    });
    std::fprintf(stderr,
        "DL-ARENA-CLASSES swap=%llu failure=%u failed_list=%08X lists=%zu "
        "resident=%zu reserved=%llu host_payload=%llu host_aligned=%llu "
        "host_padding=%llu free=%llu largest_free=%u tail=%u "
        "bound_lists=%zu bound_reserved=%llu index_scratch_reserved=%u\n",
        static_cast<unsigned long long>(state_.swap_count), failure ? 1u : 0u,
        failed_list, recorded_display_lists_.size(), resident,
        static_cast<unsigned long long>(reserved),
        static_cast<unsigned long long>(raw_payload),
        static_cast<unsigned long long>(aligned_payload),
        static_cast<unsigned long long>(aligned_payload - raw_payload),
        static_cast<unsigned long long>(free_bytes), largest_free,
        kDisplayListReplayScratchSize - replay_data_cursor_, bound_lists,
        static_cast<unsigned long long>(bound_reserved),
        transient_indices_ ? 16u << 20 : 0u);
    for (size_t i = 0; i < names.size(); ++i) {
        std::fprintf(stderr,
            "DL-ARENA-CLASS name=%s host_bytes=%llu resident_payload_bytes=%llu\n",
            names[i], static_cast<unsigned long long>(host[i]),
            static_cast<unsigned long long>(resident_payload[i]));
    }
    for (size_t i = 0; i < size_bins.size(); ++i) {
        std::fprintf(stderr,
            "DL-ARENA-BIN bin=%zu size_lists=%llu age_lists=%llu\n", i,
            static_cast<unsigned long long>(size_bins[i]),
            static_cast<unsigned long long>(age_bins[i]));
    }
}

// zgfx3 NWIIU_SAMPLER_VALUE_LOG: draws whose sampler structs changed after the
// GX2SetPixelSampler call (with the gate these draws bind the call-time copy).
void Gx2Runtime::sampler_value_census(uint32_t pc) {
    for (uint32_t slot = 0; slot < kSamplerValueSlots; ++slot) {
        SamplerWords now{};
        bool readable = true;
        const auto read_words = [&](uint32_t at) {
            try {
                for (uint32_t k = 0; k < kSamplerValueWords; ++k)
                    now[k] = memory_.read32(at + 4 * k, pc);
            } catch (const GuestFault&) {
                readable = false;
            }
            return now;
        };
        if (!sampler_value_stale(sampler_value_, slot, read_words)) continue;
        const uint64_t n = ++sampler_value_.stale_draws;
        if (n > 16 && n % 4096 != 0) continue;
        const auto& w = sampler_value_.words[slot];
        std::fprintf(stderr,
                     "SAMPLER-VALUE stale swap=%llu draw=%llu slot=%u src=%08X set=%08X,%08X,%08X "
                     "now=%08X,%08X,%08X%s bound=%08X gate=%d n=%llu\n",
                     static_cast<unsigned long long>(state_.swap_count),
                     static_cast<unsigned long long>(state_.draw_count), slot,
                     sampler_value_.source[slot], w[0], w[1], w[2], now[0], now[1], now[2],
                     readable ? "" : " (unmapped)", state_.pixel_sampler_addresses[slot],
                     sampler_value_enabled() ? 1 : 0, static_cast<unsigned long long>(n));
    }
}

void Gx2Runtime::reserve_display_list_replay(RecordedDisplayList& list, uint32_t address,
                                            uint32_t pc,
                                            bool transient_indices) {
    list.last_used = state_.swap_count;
    flush_replay_quarantine(false);  // csrender F5
    const uint32_t payload_size = transient_indices
        ? list.indexless_payload_size : list.payload_size;
    uint32_t replay_address = 0;
    uint32_t replay_capacity = 0;
    replay_address = list.replay_address;
    replay_capacity = list.replay_capacity;
    // Keep capacities aligned so released neighbors can coalesce.
    const uint32_t required =
        (static_cast<uint32_t>(payload_size) + 15) & ~uint32_t{15};
    const auto reuse_free_block = [&] {
        if (dl_arena_fast()) {
            uint32_t at = 0;
            if (!fast_free_.take(required, at)) return false;
            replay_address = at;
            replay_capacity = required;
            return true;
        }
        const auto best = replay_free_blocks_.lower_bound(required);
        if (best == replay_free_blocks_.end()) return false;
        replay_address = best->second;
        replay_capacity = required;
        // A merged free block may span many old lists. Reserving all
        // of it for one small list strands the remainder until that
        // list is retired and can exhaust the arena during gameplay.
        const uint32_t remainder = best->first - required;
        replay_free_blocks_.erase(best);
        if (remainder != 0) {
            replay_free_blocks_.emplace(remainder,
                                        replay_address + required);
        }
        return true;
    };
    if (required < replay_capacity) {
        // Guest list addresses are recycled across frames and scenes.
        // A smaller re-recording must not keep its old peak payload
        // reservation alive; no command in the new list uses this tail.
        release_replay_block(replay_address + required, replay_capacity - required);
        replay_capacity = required;
        if (required == 0) replay_address = 0;
    }
    if (required > replay_capacity) {
        // A list that outgrew its replay block gives the old block
        // back so re-recorded lists do not leak the bump arena.
        if (replay_capacity != 0) {
            release_replay_block(replay_address, replay_capacity);
            replay_address = 0;
            replay_capacity = 0;
        }
        bool reused = reuse_free_block();
        if (!reused) {
            replay_data_cursor_ =
                (replay_data_cursor_ + 15) & ~uint32_t{15};
            if (required >
                kDisplayListReplayScratchSize - replay_data_cursor_) {
                // Retire old host payloads as well as their optional replay
                // blocks. Deferred reservations may not fill the arena soon.
                {
                    ArenaTimer timer(g_arena_diag.quarantine_ns);
                    flush_replay_quarantine(true);  // csrender F5: arena pressure
                }
                last_display_list_gc_swap_ = 0;
                g_arena_diag.exhausted++;
                g_arena_diag.free_blocks = arena_free_count();
                g_arena_diag.lists = recorded_display_lists_.size();
                {
                    ArenaTimer timer(g_arena_diag.retire_ns);
                    retire_stale_display_lists();
                }
                const auto coalesce = [&] {
                ArenaTimer coalesce_timer(g_arena_diag.coalesce_ns);
                ++g_arena_diag.coalesces;
                // csrender F5: blocks released under pressure are quarantined;
                // the arena is about to fail, so wait for the render thread
                // and make them mergeable.
                flush_replay_quarantine(true);
                if (dl_arena_fast()) {
                    // always coalesced: only the bump cursor can still drop
                    replay_data_cursor_ =
                        fast_free_.trim_tail(kDisplayListReplayScratch +
                                             replay_data_cursor_) -
                        kDisplayListReplayScratch;
                    return;
                }
                std::vector<std::pair<uint32_t, uint32_t>> by_address;
                by_address.reserve(replay_free_blocks_.size());
                for (const auto& [capacity, address] : replay_free_blocks_) {
                    by_address.emplace_back(address, capacity);
                }
                std::sort(by_address.begin(), by_address.end());
                std::vector<std::pair<uint32_t, uint32_t>> merged;
                for (const auto& block : by_address) {
                    if (!merged.empty() &&
                        merged.back().first + merged.back().second ==
                            block.first) {
                        merged.back().second += block.second;
                    } else {
                        merged.push_back(block);
                    }
                }
                // A free block ending at the bump cursor lowers it.
                while (!merged.empty() &&
                       merged.back().first + merged.back().second ==
                           kDisplayListReplayScratch +
                               replay_data_cursor_) {
                    replay_data_cursor_ =
                        merged.back().first -
                        kDisplayListReplayScratch;
                    merged.pop_back();
                }
                replay_free_blocks_.clear();
                for (const auto& [address, capacity] : merged) {
                    replay_free_blocks_.emplace(capacity, address);
                }
                };
                coalesce();
                reused = reuse_free_block();
                if (!reused &&
                    required > kDisplayListReplayScratchSize - replay_data_cursor_ &&
                    [&] {
                        ArenaTimer timer(g_arena_diag.pressure_ns);
                        return release_display_list_blocks_under_pressure(address);
                    }() != 0) {
                    coalesce();
                    reused = reuse_free_block();
                }
            }
            if (!reused &&
                required >
                    kDisplayListReplayScratchSize -
                        replay_data_cursor_) {
                uint64_t live = 0, free = 0, payload = 0;
                uint32_t largest = 0, oldest_age = 0;
                uint32_t largest_payload = 0, largest_payload_command = 0;
                size_t payload_commands = 0;
                size_t resident = 0;
                for (const auto& cmd : list.commands) {
                    if (cmd.data.empty()) continue;
                    ++payload_commands;
                    if (cmd.data.size() > largest_payload) {
                        largest_payload = static_cast<uint32_t>(cmd.data.size());
                        largest_payload_command = cmd.command;
                    }
                }
                for (const auto& [list_address, list] : recorded_display_lists_) {
                    // The current list's old allocation was returned
                    // above; its map entry is replaced only on success.
                    if (list_address == address) continue;
                    live += list.replay_capacity;
                    if (list.replay_capacity != 0) {
                        ++resident;
                        oldest_age = std::max<uint32_t>(oldest_age,
                            state_.swap_count - list.last_used);
                    }
                    for (const auto& cmd : list.commands)
                        payload += cmd.data.size();
                }
                arena_for_each_free([&](uint32_t bytes, uint32_t) {
                    free += bytes; largest = std::max(largest, bytes);
                });
                std::fprintf(stderr,
                    "DL-ARENA accounting: list=%08X payload_commands=%zu "
                    "largest_payload=%u largest_command=%s live=%llu "
                    "payload=%llu free=%llu "
                    "largest_free=%u bump_remaining=%u resident=%zu "
                    "oldest_age=%u swap=%u\n",
                    address, payload_commands, largest_payload,
                    largest_payload_command == 0 ? "none" :
                        display_list_handler_names_[largest_payload_command - 1].c_str(),
                    static_cast<unsigned long long>(live),
                    static_cast<unsigned long long>(payload),
                    static_cast<unsigned long long>(free), largest,
                    kDisplayListReplayScratchSize - replay_data_cursor_, resident,
                    oldest_age, state_.swap_count);
                std::fprintf(stderr,
                             "DL-ARENA exhausted: required=%u lists=%zu "
                             "free_blocks=%zu\n",
                             required, recorded_display_lists_.size(),
                             arena_free_count());
                report_replay_arena(true, address);
                throw GuestFault(
                    "GX2 display list replay arena exhausted",
                    kDisplayListReplayScratch + replay_data_cursor_,
                    required, pc, MemoryAccess::write);
            }
            if (!reused) {
                replay_address =
                    kDisplayListReplayScratch + replay_data_cursor_;
                replay_capacity = required;
                replay_data_cursor_ += required;
            }
        }
    }
    list.replay_address = replay_address;
    list.replay_capacity = replay_capacity;
    report_replay_arena(false);
}

void Gx2Runtime::refresh_prepared_replay() {
    if (prepared_replay_swap_ == state_.swap_count) return;
    if (prepared_replay_trace_ && prepared_replay_swap_ != ~uint64_t{0} &&
        state_.swap_count % 100 == 0) {
        std::fprintf(stderr,
            "PREPARED-DL swap=%u enabled=%u typed=%llu generic=%llu\n",
            state_.swap_count, prepared_replay_ ? 1u : 0u,
            static_cast<unsigned long long>(prepared_replay_commands_),
            static_cast<unsigned long long>(generic_replay_commands_));
        prepared_replay_commands_ = generic_replay_commands_ = 0;
    }
    prepared_replay_swap_ = state_.swap_count;
    if (prepared_replay_control_.empty()) return;
    if (auto* file = std::fopen(prepared_replay_control_.c_str(), "r")) {
        char mode[16]{};
        const bool valid = std::fscanf(file, "%15s", mode) == 1;
        std::fclose(file);
        // Missing/incomplete controller writes keep the preceding mode.
        const std::string_view value = mode;
        if (!valid || (value != "baseline" && value != "prepared")) return;
        const bool next = value == "prepared";
        if (next != prepared_replay_) {
            std::fprintf(stderr, "PREPARED-DL-MODE swap=%u enabled=%u\n",
                         state_.swap_count, next ? 1u : 0u);
            prepared_replay_ = next;
        }
    }
}

int Gx2Runtime::pm4_copy_would_issue(uint32_t list, uint32_t size, uint32_t pc) {
    static const bool enabled = NWII_CACHED_GETENV("NWIIU_DL_PATCH_SHADERS") != nullptr;
    if (!enabled) return 1;
    // the same words apply_patched_shader_list decodes (read_bytes = the plan path's read; read32 per word gives
    // the same host-endian words), and the same pure decode
    const uint32_t bytes = size & ~3u;
    std::vector<uint8_t> raw(bytes);
    memory_.read_bytes(list, raw, pc);
    const pm4::DecodedList decoded = pm4::decode_list(pm4::words_from_be_bytes(raw));
    return decoded.uniform_blocks.empty() && decoded.ctx.empty() ? 0 : 2;
}

bool Gx2Runtime::list_needs_big_gate(const std::vector<RecordedDisplayListCommand>& commands) {
    // 1 = own / draw tier (GX2 lock is enough), 2 = needs the big gate. A nested list call is 2:
    // its target is only known at replay time, when the gate can no longer be traded.
    if (display_list_gate_kind_.size() != display_list_handler_names_.size()) {
        const bool sampler_value = gx2gate::sampler_value_word();
        display_list_gate_kind_.resize(display_list_handler_names_.size());
        for (size_t i = 0; i < display_list_handler_names_.size(); ++i) {
            const auto& name = display_list_handler_names_[i];
            const auto kind = gx2gate::classify("gx2", name, sampler_value);
            const bool nested = name == "GX2CallDisplayList" || name == "GX2DirectCallDisplayList";
            display_list_gate_kind_[i] =
                (kind == gx2gate::kOwn || (kind == gx2gate::kOwnDraw && !nested)) ? 1 : 2;
        }
    }
    for (const auto& c : commands)
        if (c.command == 0 || c.command > display_list_gate_kind_.size() ||
            display_list_gate_kind_[c.command - 1] != 1) return true;
    return false;
}

// fableF2 SEG: run table of one recording. kSegOwn = own/draw tier (GX2 lock is enough), kSegBig = needs the big
// gate (not reviewed counts as gated), kSegNested = a nested list call (resolved under the GX2 lock, segments
// itself). An own run shorter than kSegMergeK between or next to gated commands joins them (no trade thrash).
void Gx2Runtime::seg_build_runs(RecordedDisplayList& list) {
    if (display_list_gate_kind_.size() != display_list_handler_names_.size()) list_needs_big_gate({});
    const size_t n = list.commands.size();
    list.seg_run.assign(n, kSegBig);
    for (size_t i = 0; i < n; ++i) {
        const uint32_t c = list.commands[i].command;
        if (c == 0 || c > display_list_gate_kind_.size()) continue;
        const auto& name = display_list_handler_names_[c - 1];
        if (name == "GX2CallDisplayList" || name == "GX2DirectCallDisplayList") list.seg_run[i] = kSegNested;
        else if (display_list_gate_kind_[c - 1] == 1) list.seg_run[i] = kSegOwn;
    }
    for (size_t a = 0; a < n;) {
        if (list.seg_run[a] != kSegOwn) {
            ++a;
            continue;
        }
        size_t b = a;
        while (b < n && list.seg_run[b] == kSegOwn) ++b;
        const bool gated_left = a > 0 && list.seg_run[a - 1] == kSegBig;
        const bool gated_right = b < n && list.seg_run[b] == kSegBig;
        if (b - a < kSegMergeK && (gated_left || gated_right))
            for (size_t i = a; i < b; ++i) list.seg_run[i] = kSegBig;
        a = b;
    }
    list.seg_checked = true;
}

namespace {
// =check: counters and rings that move without changing what later commands bind.
void seg_normalise(Gx2State& s, const Gx2State& ref) {
    s.invalidate_seq = ref.invalidate_seq;
    s.invalidate_ring = ref.invalidate_ring;
    s.last_invalidate = ref.last_invalidate;
    s.draw_count = ref.draw_count;
    s.last_draw = ref.last_draw;
    s.swap_count = ref.swap_count;
    s.flip_count = ref.flip_count;
    s.last_flip = ref.last_flip;
    s.last_vsync = ref.last_vsync;
    s.vsync_wait_count = ref.vsync_wait_count;
    s.flush_count = ref.flush_count;
    s.color_clear_count = ref.color_clear_count;
    s.depth_stencil_clear_count = ref.depth_stencil_clear_count;
    s.scan_copy_count = ref.scan_copy_count;
}
}  // namespace

void Gx2Runtime::seg_hook_before(void* self) {
    auto& rt = *static_cast<Gx2Runtime*>(self);
    if (!rt.seg_check_before_) rt.seg_check_before_ = std::make_unique<Gx2State>();
    *rt.seg_check_before_ = rt.state_;
}

void Gx2Runtime::seg_hook_after(void* self) {
    auto& rt = *static_cast<Gx2Runtime*>(self);
    Gx2State now = rt.state_;
    seg_normalise(now, *rt.seg_check_before_);
    if (now == *rt.seg_check_before_) return;
    ++rt.seg_stats_.foreign;
    if (rt.seg_foreign_logged_ < 24) {
        ++rt.seg_foreign_logged_;
        std::fprintf(stderr, "gx2seg-foreign import=%08X thread=%08X swap=%u\n", gx2gate::seg_last_gated_pc(),
                     gx2gate::seg_last_gated_thread(), rt.state_.swap_count);
    }
}

void Gx2Runtime::rbr_draw() const {
    if (state_.stream_out.draw_mask != 0) rbr_->so_draw = true;
    if (rbr_->pkt) rbr_->draw(stateregions::state_key(state_, rbr_scratch_), state_.swap_count);
}

// nxpktcache: per frame since the last line: list recordings / guest copies seen, packet identities minted and
// kept (stable_site on: re-record at the same address, copy onto a list's start).
void Gx2Runtime::pkt_site_report() {
    const double f = static_cast<double>(std::max<uint64_t>(1, state_.swap_count - pkt_site_last_swap_));
    std::fprintf(stderr, "pktsite: swap=%llu stable=%s rec/f=%.1f copy/f=%.1f minted/f=%.1f kept_rec/f=%.1f kept_copy/f=%.1f\n",
                 static_cast<unsigned long long>(state_.swap_count), pkt_stable_site_ ? "on" : "off",
                 pkt_rec_new_ / f, pkt_rec_copy_ / f, pkt_site_minted_ / f, pkt_site_kept_rec_ / f,
                 pkt_site_kept_copy_ / f);
    pkt_rec_new_ = pkt_rec_copy_ = pkt_site_minted_ = pkt_site_kept_rec_ = pkt_site_kept_copy_ = 0;
    pkt_site_last_swap_ = state_.swap_count;
}

// nxpmlist NWIIU_NX_LIST_DATA=profile: one listdata: line (runtime/gx2_list_data.h) per 300 swaps.
void Gx2Runtime::listdata_report() {
    const auto& k = recarena::counters();
    const uint64_t promo = k.promo_young_bytes.load(std::memory_order_relaxed) +
                           k.promo_old_bytes.load(std::memory_order_relaxed);
    const listdata::Snapshot now = listdata::snapshot(listdata::stats(), promo);
    const double f = static_cast<double>(std::max<uint64_t>(1, state_.swap_count - listdata_last_swap_));
    std::fputs(listdata::line(state_.swap_count, listdata_last_, now, f).c_str(), stderr);
    listdata_last_ = now;
    listdata_last_swap_ = state_.swap_count;
}

void Gx2Runtime::dl_memo_report() {
    auto& st = dl_memo_stats_;
    const double f = static_cast<double>(std::max<uint64_t>(1, state_.swap_count - st.last_swap));
    std::fprintf(stderr,
        "dlmemo: swap=%llu mode=%s lists/f=%.1f older/f=%.1f cmds/f=%.0f data_cmds/f=%.0f | "
        "skip lists/f=%.1f KB/f=%.1f | write lists/f=%.1f KB/f=%.1f | "
        "miss/f new=%.1f moved=%.1f transient=%.1f empty=%.1f | checked=%llu bad=%llu gate_big/f=%.1f\n",
        static_cast<unsigned long long>(state_.swap_count),
        dl_memo_mode_ == kDlMemoFast ? "fast" : dl_memo_mode_ == kDlMemoVerify ? "verify"
            : dl_memo_mode_ == kDlMemoCheck ? "check" : "off",
        st.lists / f, st.older / f, st.commands / f, st.data_commands / f,
        st.skip_lists / f, st.skip_bytes / 1024.0 / f, st.write_lists / f, st.write_bytes / 1024.0 / f,
        st.why_new / f, st.why_moved / f, st.why_transient / f, st.why_empty / f,
        static_cast<unsigned long long>(st.checked), static_cast<unsigned long long>(st.bad),
        st.gate_escalations / f);
    if (gx2gate::seg_active() != 0) {
        const SegStats& a = seg_stats_;
        const SegStats& b = seg_stats_reported_;
        std::fprintf(stderr,
            "gx2seg: swap=%llu seg_lists/f=%.1f seg_runs/f=%.1f seg_trades/f=%.1f (try=%.1f window=%.1f) "
            "seg_yields/f=%.1f seg_detached=%llu seg_foreign=%llu\n",
            static_cast<unsigned long long>(state_.swap_count), (a.lists - b.lists) / f, (a.runs - b.runs) / f,
            (a.trades - b.trades) / f, (a.trade_try - b.trade_try) / f, (a.trade_window - b.trade_window) / f,
            (a.yields - b.yields) / f, static_cast<unsigned long long>(a.detached),
            static_cast<unsigned long long>(a.foreign));
        seg_stats_reported_ = seg_stats_;
    }
    const uint64_t checked = st.checked, bad = st.bad;
    const uint32_t logged = st.logged;
    st = DlMemoStats{};
    st.checked = checked;
    st.bad = bad;
    st.logged = logged;
    st.last_swap = state_.swap_count;
}

// nxdlxfer: can this recording have a list transfer memo? Only own-tier setters (patched), uniform registers and
// draws (run); no clear / copy / target / invalidate / nested call / stream-out setup. A setter that reads guest
// memory at r3 (the *Reg forms, textures by value) qualifies only when the recording carries those bytes as its
// payload; sampler-by-value setters touch more than the state (their arena), so never.
bool Gx2Runtime::xfer_list_ok(const RecordedDisplayList& list) {
    if (display_list_xfer_kind_.size() != display_list_handler_names_.size()) {
        const bool sampler_value = gx2gate::sampler_value_word() || sampler_value_enabled() ||
                                   sampler_value_log_enabled();
        static const bool texture_value = [] {
            const char* v = std::getenv("NWIIU_TEXTURE_VALUE");
            return v && v[0] == '1' && !v[1];
        }();
        display_list_xfer_kind_.resize(display_list_handler_names_.size());
        display_list_xfer_payload_only_.resize(display_list_handler_names_.size());
        for (size_t i = 0; i < display_list_handler_names_.size(); ++i) {
            const std::string_view name = display_list_handler_names_[i];
            uint8_t kind = kXferOther, payload_only = 0;
            if (name == "GX2SetVertexUniformReg" || name == "GX2SetPixelUniformReg" || name == "GX2DrawEx" ||
                name == "GX2DrawIndexedEx" || name == "GX2DrawIndexedEx2") {
                kind = kXferRun;
            } else if (gx2gate::classify("gx2", name, sampler_value) == gx2gate::kOwn) {
                kind = kXferSkip;
                if (name == "GX2SetDepthStencilControlReg" || name == "GX2SetPolygonControlReg" ||
                    name == "GX2SetAlphaTestReg" || name == "GX2SetStencilMaskReg")
                    payload_only = state_regs_on();  // they read the register words only with the word on
                else if (name == "GX2SetBlendConstantColorReg") payload_only = blend_constant_enabled();
                else if (name == "GX2SetPolygonOffsetReg") payload_only = poly_offset_enabled();
                else if (name == "GX2SetPixelTexture" || name == "GX2SetVertexTexture") payload_only = texture_value;
                else if (name == "GX2SetPixelSampler" && sampler_value) kind = kXferOther;
                else if (name.ends_with("Reg")) payload_only = 1;
            }
            display_list_xfer_kind_[i] = kind;
            display_list_xfer_payload_only_[i] = payload_only;
        }
    }
    if (list.xfer_ok != 0) return list.xfer_ok == 1;
    bool ok = !list.commands.empty();
    size_t run = 0;
    for (const auto& c : list.commands) {
        if (!ok) break;
        if (c.command == 0 || c.command > display_list_xfer_kind_.size()) {
            ok = false;
            break;
        }
        const uint8_t kind = display_list_xfer_kind_[c.command - 1];
        run += kind == kXferRun;
        ok = kind != kXferOther && !(display_list_xfer_payload_only_[c.command - 1] && c.data.empty());
    }
    ok = ok && run <= 512;  // build images: (run + 2) x ~5 KB
    const_cast<RecordedDisplayList&>(list).xfer_ok = ok ? 1 : 2;
    if (!ok) ++xfer_stats_.fail_static;
    return ok;
}

void Gx2Runtime::dlfast_report() {
    auto& p = dlfast_;
    const double f = static_cast<double>(std::max<uint64_t>(1, state_.swap_count - p.last_swap));
    std::fputs(dlfast::line(p, state_.swap_count, f).c_str(), stderr);
    const uint64_t calls = p.calls;
    p = dlfast::Profile{};
    p.calls = calls;  // keeps the 1-in-N phase
    p.last_swap = state_.swap_count;
}

void Gx2Runtime::xfer_report() {
    auto& st = xfer_stats_;
    const double f = static_cast<double>(std::max<uint64_t>(1, state_.swap_count - st.last_swap));
    std::fprintf(stderr,
        "xfer: swap=%llu mode=%s lists/f=%.1f fast/f=%.1f fast%%=%.1f built/f=%.2f verified/f=%.1f "
        "fail(static=%llu dep=%llu cap=%llu) moved/f=%.2f skipped_cmds/f=%.0f ran_cmds/f=%.0f runs/f=%.0f memo_kb=%lld bad=%llu\n",
        static_cast<unsigned long long>(state_.swap_count), xfer_mode_ == kXferFast ? "fast" : "verify",
        st.lists / f, st.fast / f, st.lists ? 100.0 * st.fast / st.lists : 0.0, st.built / f, st.verified / f,
        static_cast<unsigned long long>(st.fail_static), static_cast<unsigned long long>(st.fail_dep),
        static_cast<unsigned long long>(st.fail_cap), st.moved / f, st.skipped / f, st.ran / f, st.runs / f,
        static_cast<long long>(xfer_bytes_->load(std::memory_order_relaxed) >> 10),
        static_cast<unsigned long long>(st.bad));
    const auto keep = st;
    st = XferStats{};
    st.fail_static = keep.fail_static, st.fail_dep = keep.fail_dep, st.fail_cap = keep.fail_cap;
    st.bad = keep.bad, st.logged = keep.logged;
    st.last_swap = state_.swap_count;
}

void Gx2Runtime::apply_prepared_command(
    PreparedCommand kind, const RecordedDisplayListCommand& recorded,
    uint32_t data_address, uint32_t pc) {
    const auto& a = recorded.gpr;
    switch (kind) {
    case PreparedCommand::vertex_shader:
        bind_shader(memory_, a[0], 0x134, pc, state_.vertex_shader_address);
        if (state_.geometry_pm4 != 0 && a[1] != gsemu::kPm4BindMarker) {  // macyoshi-gs: as the handler
            state_.geometry_shader_address = 0;
            state_.geometry_pm4 = 0;
        }
        break;
    case PreparedCommand::pixel_shader:
        bind_shader(memory_, a[0], 0xE8, pc, state_.pixel_shader_address);
        break;
    case PreparedCommand::fetch_shader:
        bind_shader(memory_, a[0], 0x20, pc, state_.fetch_shader_address);
        break;
    case PreparedCommand::vertex_uniforms:
    case PreparedCommand::pixel_uniforms: {
        const bool vertex = kind == PreparedCommand::vertex_uniforms;
        state_.uniforms.set(vertex, memory_, a[0], a[1],
                            recorded.data.empty() ? a[2] : data_address, pc);
        break;
    }
    case PreparedCommand::vertex_block:
    case PreparedCommand::pixel_block:
        bind_uniform_block(memory_, a[0], a[1], a[2], pc,
            kind == PreparedCommand::vertex_block ? state_.vertex_uniform_blocks
                                                  : state_.pixel_uniform_blocks);
        break;
    case PreparedCommand::vertex_texture:
        bind_texture(memory_, a[0], a[1], pc, state_.vertex_texture_addresses,
                     state_.vertex_bindings, async_render_);
        break;
    case PreparedCommand::pixel_texture:
        bind_texture(memory_, recorded.data.empty() ? a[0] : data_address,
                     a[1], pc, state_.pixel_texture_addresses,
                     state_.pixel_bindings, async_render_);
        break;
    case PreparedCommand::attrib_buffer:
        bind_attrib_buffer(memory_, a[0], a[1], a[2], a[3], pc,
                           state_.attribute_buffers);
        break;
    case PreparedCommand::generic:
        throw std::logic_error("generic GX2 command has no prepared operation");
    }
}

void Gx2Runtime::replay_display_list(uint32_t address, uint32_t size,
                                     uint32_t pc, RecordedDisplayList* list) {
    if (!list) {
        list = find_list(address);
        if (!list) return;
    }
    // nxcapdiet NWIIU_NX_DL_FASTLANE=profile: pre = here .. the fast path's first patch, patch = the fast path,
    // post = after it .. return (the destructor below runs after every other local's, so it sees the RAII restores).
    struct FastlaneSample {
        dlfast::Profile* p{};  // set = this call is sampled
        uint64_t t0{}, t1{}, t2{};
        bool hit{};
        ~FastlaneSample() {
            if (p == nullptr || !hit) return;
            const uint64_t t3 = fastclock::ticks();
            ++p->sampled;
            p->pre_ticks += t1 - t0;
            p->patch_ticks += t2 - t1;
            p->post_ticks += t3 - t2;
        }
    } fl_sample;
    if (dlfast_mode_ != dlfast::Mode::off) [[unlikely]] {
        ++dlfast_.lists;
        if ((dlfast_.calls++ & dlfast_sample_mask_) == 0) {
            fl_sample.p = &dlfast_;
            fl_sample.t0 = fastclock::ticks();
        }
    }
    // hitch2 NWIIU_DL_SLOW: phase split of a slow replay (default off).
    static const double slow_ms = dlslow::parse_threshold_ms(
        NWII_CACHED_GETENV("NWIIU_DL_SLOW"));
    struct SlowDiag {
        bool on;
        std::chrono::steady_clock::time_point t0{};
        uint64_t cpu0{}, pre_ns{}, write_ns{};
        dlslow::TopN top;
        dlslow::Line line;
        const std::vector<std::string>* names;
        double threshold;
        static uint64_t cpu_ns() {
#if defined(NWIIU_PLATFORM_SWITCH)
            // newlib on Horizon has no per-thread CPU clock; wall time is close enough for this diagnostic.
            return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
#else
            timespec ts{};
            clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
            return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
#endif
        }
        static std::chrono::steady_clock::time_point now() {
            return std::chrono::steady_clock::now();
        }
        static uint64_t since(std::chrono::steady_clock::time_point a) {
            return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                now() - a).count());
        }
        ~SlowDiag() {
            if (!on) return;
            line.wall_ns = since(t0);
            line.cpu_ns = cpu_ns() - cpu0;
            line.pre_ns = pre_ns;
            line.write_ns = write_ns;
            if (line.wall_ns >= static_cast<uint64_t>(threshold * 1e6)) {
                std::string text = dlslow::format(line, top, *names);
                if (g_arena_diag.exhausted != 0) {
                    char extra[256];
                    std::snprintf(extra, sizeof extra,
                        " arena=exhausted:%u,free_blocks:%llu,lists:%llu,quarantine:%.3f,"
                        "retire:%.3f,coalesce:%.3f(x%u),pressure:%.3f",
                        g_arena_diag.exhausted,
                        static_cast<unsigned long long>(g_arena_diag.free_blocks),
                        static_cast<unsigned long long>(g_arena_diag.lists),
                        g_arena_diag.quarantine_ns / 1e6, g_arena_diag.retire_ns / 1e6,
                        g_arena_diag.coalesce_ns / 1e6, g_arena_diag.coalesces,
                        g_arena_diag.pressure_ns / 1e6);
                    text += extra;
                }
                std::fprintf(stderr, "%s\n", text.c_str());
            }
        }
    } slow{slow_ms >= 0.0, {}, 0, 0, 0, {}, {}, &display_list_handler_names_, slow_ms};
    if (slow.on) {
        g_arena_diag = ArenaDiag{};
        slow.t0 = SlowDiag::now();
        slow.cpu0 = SlowDiag::cpu_ns();
        slow.line.swap = state_.swap_count;
        slow.line.list = address;
    }
    refresh_prepared_replay();
    // Each active replay owns a disjoint scratch range. A nested call cannot
    // overwrite its caller's indices; capacity pressure uses the original path.
    constexpr uint32_t kIndexScratchBytes = 16u << 20;
    const uint32_t scratch_start = index_scratch_cursor_;
    const uint32_t scratch_size =
        (list->max_index_size + 15) & ~uint32_t{15};
    // csrender: the shared index scratch is rewritten by the next replay,
    // which a live-read render thread could still be reading.
    const bool transient_indices = transient_indices_ && !render_live_ &&
        (async_render_ || !event_dispatch_) && scratch_size != 0 &&
        scratch_size <= kIndexScratchBytes - index_scratch_cursor_;
    struct RestoreScratch {
        uint32_t& cursor;
        uint32_t saved;
        ~RestoreScratch() { cursor = saved; }
    } restore_scratch{index_scratch_cursor_, scratch_start};
    if (transient_indices) index_scratch_cursor_ += scratch_size;
    // Sync event dispatch waits until the renderer has consumed live memory;
    // async_record captures immutable bytes before returning. Nested replays
    // additionally keep their callers resident, even if they advance swaps.
    active_replay_lists_.push_back(address);
    const capcensus::ReplayScope census_replay;  // NWIIU_NX_CAP_CENSUS: top-level replay id
    if (dl_same_stats_.on) feat::use(feat::dl_same_replays);  // featlog evidence
    const dlsame::Replay same_replay(dl_same_stats_, list->dl_same,
                                     reinterpret_cast<uintptr_t>(list->commands.data()) ^ list->recorded_swap ^
                                         (list->seg_gen << 48),
                                     static_cast<uint32_t>(list->commands.size()));  // yoshiwaits lead 4
    struct ActiveReplay {
        std::vector<uint32_t>& lists;
        std::vector<SegPinned>& graveyard;
        ~ActiveReplay() {
            lists.pop_back();
            // fableF2 SEG: pinned recordings live until no replay walks any list (replays nest LIFO).
            if (lists.empty() && !graveyard.empty()) graveyard.clear();
        }
    } active_replay{active_replay_lists_, dl_seg_graveyard_};
    // fableF2 NWIIU_GX2_SEG: owner thread, entered on the GX2 lock alone -> replay in runs (gx2_gate.h).
    const bool seg = gx2gate::seg_active() != 0 && gx2gate::seg_can();
    const gx2gate::SegHook seg_hook{this, &Gx2Runtime::seg_hook_before, &Gx2Runtime::seg_hook_after};
    const gx2gate::SegHook* const seg_hook_ptr = gx2gate::seg_active() == 2 ? &seg_hook : nullptr;
    const bool rbr_barrier = list->live_barrier != 0;
    if (list->live_barrier != 0) {
        // csrender F4: re-recorded over its own replay block.
        // nxrerec NWIIU_DL_RERECORD_ORPHAN=1: when the renderer has not yet
        // executed the commands queued before the re-record, give the old
        // block back (quarantined with the current ticket, F5, or retained
        // while a binding points into it) and let the reservation below take
        // a fresh one, instead of parking the guest until the render thread
        // catches up (hw27: 30-40 ms/f at the hubs once DD_PIPE removed the
        // DrawDone drain). Renderer already past the barrier: block reused.
        if (render_live_) {
            if (rerecord_orphan_ && list->replay_capacity != 0 &&
                live_completed_() < list->live_barrier) {
                release_replay_block(list->replay_address, list->replay_capacity);
                list->replay_address = 0;
                list->replay_capacity = 0;
                ++stat_rerecord_orphans_;
                stat_rerecord_last_ = address;
            } else {
                live_wait_(list->live_barrier, rthread::kFenceListRerecord);
                ++stat_rerecord_waits_;
                stat_rerecord_last_ = address;
            }
        }
        list->live_barrier = 0;
    }
    // nxL3 NWIIU_NX_DL_MEMO: the block must be the one a complete replay of this very
    // recording filled, before and after the reservation (a block that was given back and
    // taken again went through address 0 in between).
    const bool memo_on = dl_memo_mode_ != kDlMemoOff;
    const bool memo_block_before = memo_on && list->memo_valid && list->replay_capacity != 0 &&
        list->replay_address == list->memo_address && list->replay_capacity == list->memo_capacity;
    reserve_display_list_replay(*list, address, pc, transient_indices);
    if (slow.on) slow.pre_ns = SlowDiag::since(slow.t0);
    list->last_used = state_.swap_count;
    ++stat_lists_replayed_;
    cnt::add(cnt::k_replay_lists);  // nxcnt
    cnt::add(cnt::k_replay_b, list->payload_size);
    cnt::add(cnt::k_replay_cmds, list->commands.size());
    stat_replays_older_ += list->recorded_swap != state_.swap_count;
    const bool memo_hit = memo_block_before && !transient_indices &&
        list->replay_address == list->memo_address && list->replay_capacity == list->memo_capacity;
    // fast: skip the writes. check: skip unless the compare fails. verify: compare, write anyway.
    bool memo_skip = memo_hit && dl_memo_mode_ != kDlMemoVerify;
    bool memo_compare = memo_hit && dl_memo_mode_ != kDlMemoFast;
    uint64_t memo_bytes = 0;
    bool memo_complete = true;  // every payload of the list is in the block after this replay
    if (memo_on) {
        auto& st = dl_memo_stats_;
        ++st.lists;
        st.older += list->recorded_swap != state_.swap_count;
        if (!memo_hit) {
            if (transient_indices) ++st.why_transient;
            else if (list->payload_size == 0) ++st.why_empty;
            else if (!list->memo_valid) ++st.why_new;
            else ++st.why_moved;
        }
        list->memo_valid = false;  // set again below, after a complete replay
    }
    // nxrbr0: name the recording, and (xfer) take the bind state this replay starts from.
    struct RestoreSite {
        RbrProfile* rbr;
        RbrProfile::Site saved;
        bool pkt;  // nxdrawpkt
        drawpkt::Site pkt_saved;
        ~RestoreSite() {
            if (rbr) rbr->site = saved;
            if (pkt) drawpkt::t_site = pkt_saved;
        }
    } restore_site{rbr_.get(), rbr_ ? rbr_->site : RbrProfile::Site{}, site_on_,
                   site_on_ ? drawpkt::t_site : drawpkt::Site{}};
    if (site_on_ && list->rec_id == 0) list->rec_id = next_rec_id_++;
    if (pkt_stable_site_ && list->pkt_site == 0) {  // nxpktcache
        list->pkt_site = next_rec_id_++;
        ++pkt_site_minted_;
    }
    const uint64_t pkt_rec = !site_on_ ? 0 : pkt_stable_site_ ? list->pkt_site : list->rec_id;
    uint64_t rbr_id = 0, rbr_draws0 = 0;
    Gx2StateKey rbr_entry{};
    bool rbr_eligible = false;
    std::vector<uint64_t> rbr_fields;  // nxhit0
    if (rbr_) {
        if (list->rec_id == 0) list->rec_id = next_rec_id_++;
        rbr_id = list->rec_id;
        rbr_draws0 = state_.draw_count;
        if (rbr_->xfer) {
            if (list->xfer_static == 0) {
                bool ok = !list_needs_big_gate(list->commands);
                for (const auto& c : list->commands)
                    if (ok && display_list_handler_names_[c.command - 1].starts_with("GX2Clear")) ok = false;
                list->xfer_static = ok ? 1 : 2;
            }
            rbr_eligible = list->xfer_static == 1 && !query_suppress_ && !prepared_replay_diagnostics_ &&
                           !slow.on;
            if (rbr_eligible) {
                rbr_entry = stateregions::state_key(state_, rbr_scratch_);
                stateregions::field_hashes(state_, rbr_scratch_, rbr_fields);
            }
            rbr_->so_draw = false;
        }
    }
    const auto& display_list = *list;
    // Opt-in, bounded wall-time attribution. Nested list calls contribute to
    // their parent's inclusive time but are subtracted from its self time.
    struct CommandTiming {
        uint64_t calls{}, inclusive_ns{}, self_ns{}, max_ns{};
    };
    struct ReplayProfile {
        std::vector<CommandTiming> commands;
        uint64_t completed_self_ns{};
        uint32_t depth{}, reports{};
        std::chrono::steady_clock::time_point last_report{};
    };
    static thread_local ReplayProfile timings;
    static const bool timing_enabled =
        NWII_CACHED_GETENV("NWIIU_DL_TIME_PROFILE") != nullptr;
    static const size_t profile_start = envparse::count_at_least(
        NWII_CACHED_GETENV("NWIIU_GRAPHICS_PROFILE_START_SWAP"), 0, 6000);
    const bool profile = timing_enabled && state_.swap_count >= profile_start &&
                         timings.reports < 64;
    struct ProfileDepth {
        ReplayProfile* value;
        explicit ProfileDepth(ReplayProfile* p) : value(p) {
            if (value != nullptr) ++value->depth;
        }
        ~ProfileDepth() { if (value != nullptr) --value->depth; }
    } profile_depth(profile ? &timings : nullptr);
    if (profile) timings.commands.resize(display_list_handlers_.size());
    flightrec::rec_verbose(flightrec::EvDlReplayBegin, address, size);
    struct ReplayEnd {
        uint32_t address;
        uint64_t commands;
        ~ReplayEnd() {
            flightrec::rec_verbose(flightrec::EvDlReplayEnd, address, commands);
        }
    } replay_end{address, display_list.commands.size()};
    uint32_t replay_data_offset = 0;
    const bool lean_replay = gx2lean::on(gx2lean::kReplay);
    const size_t scratch_depth = active_replay_lists_.size() - 1;
    if (lean_replay) {
        while (replay_scratch_.size() <= scratch_depth)
            replay_scratch_.push_back(std::make_unique<CPUContext>());
    }

    // nxpmlist NWIIU_NX_LIST_DATA=profile: set by the walk for its sampled commands only; invoke splits the time
    // into context build (ld_ctx_ns) and handler body (ld_body_ns).
    bool ld_sample = false;
    uint64_t ld_t0 = 0, ld_ctx_ns = 0, ld_body_ns = 0;
    const auto ld_handler = [&](CPUContext& replay, uint32_t command) {
        if (!ld_sample) return display_list_handlers_[command - 1](replay, memory_);
        const uint64_t t1 = listdata::now_ticks();
        ld_ctx_ns += fastclock::tick_ns(t1 - ld_t0);
        const auto action = display_list_handlers_[command - 1](replay, memory_);
        ld_body_ns += listdata::ns_since(t1);
        return action;
    };
    // One recorded command through its handler (the walk, and nxdlxfer's second pass and fast path).
    const auto invoke = [&](const RecordedDisplayListCommand& recorded, uint32_t data_address,
                            uint32_t stack_words) {
        const uint32_t command = recorded.command;
        if (ld_sample) ld_t0 = listdata::now_ticks();
        try {
            const auto kind = display_list_prepared_commands_[command - 1];
            if (prepared_replay_ && !prepared_replay_diagnostics_ &&
                kind != PreparedCommand::generic) {
                apply_prepared_command(kind, recorded, data_address, pc);
                if (ld_sample) ld_body_ns += listdata::ns_since(ld_t0);
                if (prepared_replay_trace_) ++prepared_replay_commands_;
            } else if (lean_replay) {
                // gx2lean replay: the handler sees the same registers as in
                // the fresh context below (pc, r1, r3-r10, f1-f8 lane 0, all
                // other gpr / lr / ctr / cr / xer zero, f1-f8 lane 1 zero);
                // nothing else of the scratch is reset because no GX2
                // handler reads it.
                CPUContext& replay = *replay_scratch_[scratch_depth];
                replay.gpr.fill(0);
                replay.pc = pc;
                replay.lr = 0;
                replay.ctr = 0;
                replay.xer = 0;
                replay.cr.fill(0);
                for (uint32_t index = 0; index < 8; ++index) {
                    replay.gpr[3 + index] = recorded.gpr[index];
                    replay.fpr[1 + index] = {recorded.fpr[index], 0};
                }
                if (stack_words != 0)
                    replay.gpr[1] = kDisplayListReplayScratch - stack_arg_offset_;
                if (!recorded.data.empty()) {
                    switch (display_list_payload_arg_[command - 1]) {
                    case PayloadArg::indices_r6: replay.gpr[6] = data_address; break;
                    case PayloadArg::uniforms_r5: replay.gpr[5] = data_address; break;
                    case PayloadArg::depth_pair_r3_r4:
                        replay.gpr[3] = data_address;
                        replay.gpr[4] = data_address + kDepthReplayStride;
                        break;
                    case PayloadArg::surface_pair_r3_r6:
                        replay.gpr[3] = data_address;
                        replay.gpr[6] = data_address + kCopySurfaceReplayStride;
                        break;
                    case PayloadArg::r3: replay.gpr[3] = data_address; break;
                    case PayloadArg::r4: replay.gpr[4] = data_address; break;
                    }
                }
                const auto action = ld_handler(replay, command);
                if (action != HleAction::return_to_lr) {
                    throw std::runtime_error(
                        "GX2 display list command requested control transfer");
                }
                if (prepared_replay_trace_) ++generic_replay_commands_;
            } else {
                CPUContext replay;
                replay.pc = pc;
                for (uint32_t index = 0; index < 8; ++index) {
                    replay.gpr[3 + index] = recorded.gpr[index];
                    replay.fpr[1 + index][0] = recorded.fpr[index];
                }
                if (stack_words != 0)
                    replay.gpr[1] = kDisplayListReplayScratch - stack_arg_offset_;
                if (!recorded.data.empty()) {
                    const auto& name = display_list_handler_names_[command - 1];
                    if (name == "GX2ConvertDepthBufferToTextureSurface") {
                        replay.gpr[3] = data_address;
                        replay.gpr[4] = data_address + kDepthReplayStride;
                    } else if (name == "GX2CopySurface") {
                        replay.gpr[3] = data_address;
                        replay.gpr[6] = data_address + kCopySurfaceReplayStride;
                    } else if (indexed_draw_command(name)) {
                        replay.gpr[6] = data_address;
                    } else if (stream_out_payload_command(name)) {
                        replay.gpr[4] = data_address;
                    }
                    else if (name == "GX2SetVertexUniformReg" ||
                             name == "GX2SetPixelUniformReg") {
                        replay.gpr[5] = data_address;
                    } else {
                        replay.gpr[3] = data_address;
                    }
                }
                const auto action = ld_handler(replay, command);
                if (action != HleAction::return_to_lr) {
                    throw std::runtime_error(
                        "GX2 display list command requested control transfer");
                }
                if (prepared_replay_trace_) ++generic_replay_commands_;
            }
        } catch (const GuestFault& fault) {
            throw GuestFault(
                "GX2 display list " +
                    display_list_handler_names_[command - 1] + ": " +
                    fault.what(),
                fault.address, fault.width, pc, fault.access);
        }
    };
    if (slow.on) slow.line.cmds = static_cast<uint32_t>(display_list.commands.size());
    uint32_t slow_index = 0;
    // fableF2: the walk uses a pointer pair and locals taken here, never the entry (a segmented replay's window
    // may let GX2EndDisplayList replace it; the old commands are pinned in dl_seg_graveyard_).
    const RecordedDisplayListCommand* const commands_begin = display_list.commands.data();
    const RecordedDisplayListCommand* const commands_end =
        display_list.commands.data() + display_list.commands.size();
    const uint32_t list_size = display_list.size;
    const uint32_t list_replay_address = display_list.replay_address;
    const uint32_t list_replay_capacity = display_list.replay_capacity;
    const uint8_t* seg_run = nullptr;
    uint64_t seg_gen0 = 0, seg_windows_seen = 0;
    bool seg_detached = false;
    uint32_t seg_since_yield = 0;
    if (seg) {
        if (!list->seg_checked) seg_build_runs(*list);
        seg_run = list->seg_run.data();
        seg_gen0 = list->seg_gen;
        seg_windows_seen = seg_stats_.windows;
        ++seg_stats_.lists;
    }
    // After a window: was this recording replaced? Then finish the old commands (pinned), write every payload,
    // and leave the new recording's memo invalid with a live barrier (detached).
    const auto seg_revalidate = [&] {
        if (seg_stats_.windows == seg_windows_seen) return;
        if (seg_revalidate_disabled_for_test().load(std::memory_order_relaxed)) return;
        seg_windows_seen = seg_stats_.windows;
        if (!seg_detached && list->seg_gen != seg_gen0) {
            seg_detached = true;
            ++seg_stats_.detached;
            memo_skip = false;
            memo_compare = false;
        }
    };
    // nxdlxfer NWIIU_NX_DL_XFER (runtime/gx2_list_xfer.h). Only on a DL_MEMO hit of a whole-list call (the block
    // holds this recording's payload bytes, so the handlers that still run read exactly what the walk would) or
    // for a recording without payload.
    std::shared_ptr<const listxfer::Memo> xfer_hold;
    const listxfer::Memo* xfer_use = nullptr;    // fast path: skip the walk
    const listxfer::Memo* xfer_track = nullptr;  // walk with a hook per run point (build or verify)
    std::unique_ptr<listxfer::Memo> xfer_new;    // build: pass 2 is done, pass 1 is this walk
    std::vector<uint8_t> xfer_e1, xfer_e2, xfer_img;  // build images (points packed in xfer_img)
    std::vector<uint8_t> xfer_r2;
    uint32_t xfer_point = 0;
    bool xfer_failed = false;
    const uint64_t xfer_memo_bad0 = dl_memo_stats_.bad;
    if (xfer_mode_ != kXferOff) {
        ++xfer_stats_.lists;
        if (((memo_hit && memo_skip) || list->payload_size == 0) && size >= list_size && size != 0 && !profile &&
            !slow.on &&
            !prepared_replay_diagnostics_ && xfer_list_ok(*list)) {
            // a payload's replay address is an argument (GX2SetPixelTexture binds the copy in the block): a memo
            // holds the block it was built with; a moved block builds a new one
            if (list->xfer_memo &&
                (list->xfer_memo->ncmds != list->commands.size() || list->xfer_memo->block != list_replay_address)) {
                list->xfer_memo.reset();
                ++xfer_stats_.moved;
            }
            if (list->xfer_memo) {
                xfer_hold = list->xfer_memo;
                if (xfer_mode_ == kXferFast && !memo_compare) xfer_use = xfer_hold.get();
                else if (xfer_mode_ == kXferVerify) xfer_track = xfer_hold.get();
            } else if (!list->xfer_memo && xfer_bytes_->load(std::memory_order_relaxed) >= xfer_cap_bytes_) {
                ++xfer_stats_.fail_cap;
            } else if (!list->xfer_memo) {
                // Steps, payload offsets and the stack scratch the walk leaves.
                auto m = std::make_unique<listxfer::Memo>();
                m->ncmds = list->commands.size();
                m->block = list_replay_address;
                std::vector<uint32_t> offsets(m->ncmds, ~0u);
                uint32_t offset = 0;
                for (size_t i = 0; i < m->ncmds; ++i) {
                    const auto& c = commands_begin[i];
                    if (!c.data.empty()) {
                        offset = (offset + 15) & ~uint32_t{15};
                        offsets[i] = offset;
                        offset += static_cast<uint32_t>(c.data.size());
                        ++m->data_cmds;
                        m->data_bytes += c.data.size();
                    }
                    if (display_list_xfer_kind_[c.command - 1] == kXferRun)
                        m->steps.push_back({static_cast<uint32_t>(i), offsets[i], 0});
                    const uint32_t words = display_list_stack_words_[c.command - 1];
                    if (m->stack.size() < words) m->stack.resize(words);
                    for (uint32_t w = 0; w < words; ++w) m->stack[w] = c.stack[w];
                }
                // Pass 2: the setters alone, from a state whose predicted bytes are all flipped.
                const uint32_t n = listxfer::layout().bytes;
                const Gx2State saved = state_;
                Gx2State perturbed = state_;
                listxfer::perturb(perturbed);
                listxfer::capture(perturbed, xfer_e2);
                xfer_r2.resize(size_t{n} * (m->steps.size() + 1));
                state_ = perturbed;
                bool ok = true;
                try {
                    size_t k = 0;
                    for (size_t i = 0; i < m->ncmds; ++i) {
                        const auto& c = commands_begin[i];
                        if (k < m->steps.size() && m->steps[k].index == i) {
                            listxfer::capture(listxfer::layout().spans, listxfer::bytes_of(state_),
                                              xfer_r2.data() + size_t{n} * k++);
                            continue;
                        }
                        const uint32_t words = display_list_stack_words_[c.command - 1];
                        for (uint32_t w = 0; w < words; ++w)
                            memory_.write32(kDisplayListReplayScratch + w * 4, c.stack[w], pc);
                        invoke(c, offsets[i] == ~0u ? 0u : list_replay_address + offsets[i], words);
                    }
                    listxfer::capture(listxfer::layout().spans, listxfer::bytes_of(state_),
                                      xfer_r2.data() + size_t{n} * k);
                } catch (...) {
                    ok = false;
                }
                Gx2State after = state_;
                state_ = saved;
                if (ok) {
                    // the setters may write predicted bytes only (not last_draw, the counters, the uniform
                    // registers or the texture binding tables)
                    listxfer::copy_predicted(after, perturbed);
                    ok = after == perturbed;
                }
                if (ok) {
                    listxfer::capture(state_, xfer_e1);
                    xfer_img.resize(size_t{n} * (m->steps.size() + 1));
                    xfer_new = std::move(m);
                    xfer_track = xfer_new.get();
                } else {
                    ++xfer_stats_.fail_dep;
                    list->xfer_ok = 2;
                }
            }
        }
    }
    // A point of xfer_track: build = take the state, verify = compare with the prediction.
    std::vector<uint8_t>& xfer_pred = xfer_pred_;
    if (xfer_track != nullptr && xfer_new == nullptr) {
        xfer_pred.resize(sizeof(Gx2State));
        for (const auto& sp : listxfer::layout().spans)
            std::memcpy(xfer_pred.data() + sp.off, listxfer::bytes_of(state_) + sp.off, sp.len);
    }
    const auto xfer_at_point = [&](uint32_t k) {
        if (xfer_failed) return;
        if (xfer_new != nullptr) {
            listxfer::capture(listxfer::layout().spans, listxfer::bytes_of(state_),
                              xfer_img.data() + size_t{listxfer::layout().bytes} * k);
            return;
        }
        const auto& m = *xfer_track;
        const uint32_t begin = k == 0 ? 0 : m.steps[k - 1].runs_end;
        const uint32_t end = k < m.steps.size() ? m.steps[k].runs_end : m.exit_runs_end;
        listxfer::apply(m, begin, end, xfer_pred.data());
        const uint32_t at = listxfer::first_difference(xfer_pred.data(), listxfer::bytes_of(state_));
        if (at == ~0u) return;
        xfer_failed = true;
        ++xfer_stats_.bad;
        if (xfer_stats_.logged < 24) {
            ++xfer_stats_.logged;
            std::fprintf(stderr, "xfer-mismatch list=%08X point=%u/%zu cmd=%u off=%u swap=%llu\n", address, k,
                         m.steps.size(), k < m.steps.size() ? m.steps[k].index : ~0u, at,
                         static_cast<unsigned long long>(state_.swap_count));
        }
    };
    if (xfer_use != nullptr) {
        // The fast path: the commands that still run, each after its patches; the setters are not called.
        const auto& m = *xfer_use;
        if (fl_sample.p != nullptr) fl_sample.t1 = fastclock::ticks();
        if (dlfast_mode_ != dlfast::Mode::off) [[unlikely]] {
            auto& p = dlfast_;
            ++p.hits;
            p.runs += m.runs.size();
            p.ran += m.steps.size();
            p.on_rbr += rbr_ != nullptr;
            p.on_site += site_on_;
            p.on_scratch += transient_indices;
            p.on_barrier += rbr_barrier;
            p.on_seg += seg;
        }
        if (seg) gx2gate::seg_drop_big();
        uint8_t* const state_bytes = listxfer::bytes_of(state_);
        uint32_t applied = 0;
        for (const auto& step : m.steps) {
            listxfer::apply(m, applied, step.runs_end, state_bytes);
            applied = step.runs_end;
            const RecordedDisplayListCommand& recorded = commands_begin[step.index];
            if (rbr_) rbr_->site = {rbr_id, step.index, memo_skip};
            if (pkt_rec != 0) drawpkt::t_site = {pkt_rec, step.index, memo_skip};
            const uint32_t stack_words = display_list_stack_words_[recorded.command - 1];
            for (uint32_t w = 0; w < stack_words; ++w)
                memory_.write32(kDisplayListReplayScratch + w * 4, recorded.stack[w], pc);
            invoke(recorded, step.data_offset == ~0u ? 0u : list_replay_address + step.data_offset, stack_words);
        }
        listxfer::apply(m, applied, m.exit_runs_end, state_bytes);
        for (uint32_t w = 0; w < m.stack.size(); ++w)
            memory_.write32(kDisplayListReplayScratch + w * 4, m.stack[w], pc);
        ++xfer_stats_.fast;
        if (fl_sample.p != nullptr) {
            fl_sample.t2 = fastclock::ticks();
            fl_sample.hit = true;
        }
        xfer_stats_.skipped += m.ncmds - m.steps.size();
        xfer_stats_.ran += m.steps.size();
        xfer_stats_.runs += m.runs.size();
        if (memo_on) {
            dl_memo_stats_.data_commands += m.data_cmds;
            memo_bytes += m.data_bytes;
        }
    }
    for (const RecordedDisplayListCommand* recorded_it = xfer_use != nullptr ? commands_end : commands_begin;
         recorded_it != commands_end; ++recorded_it) {
        const RecordedDisplayListCommand& recorded = *recorded_it;
        if (seg) {
            const size_t index = static_cast<size_t>(recorded_it - commands_begin);
            const uint8_t run = seg_run[index];
            if (run == kSegBig) {
                if (index == 0 || seg_run[index - 1] != kSegBig) ++seg_stats_.runs;
                const int r = gx2gate::seg_need_big(seg_hook_ptr);
                if (r > 0) {
                    ++seg_stats_.trades;
                    if (r == 1) {
                        ++seg_stats_.trade_try;
                    } else {
                        ++seg_stats_.trade_window;
                        ++seg_stats_.windows;
                    }
                }
            } else {
                gx2gate::seg_drop_big();
                if (run == kSegNested || ++seg_since_yield >= kSegYieldEvery) {
                    seg_since_yield = 0;
                    if (gx2gate::seg_yield(seg_hook_ptr)) {
                        ++seg_stats_.yields;
                        ++seg_stats_.windows;
                    }
                }
            }
            seg_revalidate();
        }
        if (dl_prefetch_) {
            // hw40: the walk misses the cache on every 152-B command (3 lines) and on its
            // payload; ask for the command two ahead and the next payload while this handler runs.
            const RecordedDisplayListCommand* const ahead = &recorded + 2;
            if (ahead < commands_end) {
                const char* const a = reinterpret_cast<const char*>(ahead);
                __builtin_prefetch(a);
                __builtin_prefetch(a + 64);
                __builtin_prefetch(a + sizeof(RecordedDisplayListCommand) - 1);
            }
            if (!memo_skip && &recorded + 1 < commands_end && !(&recorded + 1)->data.empty())
                __builtin_prefetch((&recorded + 1)->data.data());
        }
        struct SlowCmd {
            SlowDiag& d; uint32_t index, command;
            std::chrono::steady_clock::time_point t0{};
            uint64_t cpu0{};
            SlowCmd(SlowDiag& diag, uint32_t i, uint32_t c) : d(diag), index(i), command(c) {
                if (d.on) t0 = SlowDiag::now();  // wall only: thread cpu time is a syscall
            }
            ~SlowCmd() {
                if (d.on) {
                    const uint64_t wall = SlowDiag::since(t0);
                    d.top.add({wall, 0, index, command});
                }
            }
        } slow_cmd{slow, slow_index++, recorded.command};
        const auto command_start = profile ? std::chrono::steady_clock::now()
            : std::chrono::steady_clock::time_point{};
        const uint64_t child_start = profile ? timings.completed_self_ns : 0;
        const uint32_t command = recorded.command;
        const uint32_t command_size = kDisplayListCommandTokenSize;
        if (rbr_) rbr_->site = {rbr_id, static_cast<uint32_t>(recorded_it - commands_begin), memo_skip};
        if (pkt_rec != 0)
            drawpkt::t_site = {pkt_rec, static_cast<uint32_t>(recorded_it - commands_begin), memo_skip};
        if (size < list_size) {
            if (command_size > size) {
                throw GuestFault("GX2 display list ends within an HLE command",
                                 address, size, pc, MemoryAccess::read);
            }
            size -= command_size;
        }
        const uint32_t stack_words =
            display_list_stack_words_[command - 1];
        const auto slow_w0 = slow.on ? SlowDiag::now()
                                     : std::chrono::steady_clock::time_point{};
        const bool ld_on = listdata::mode() != listdata::kOff;
        ld_sample = ld_on && listdata::sample_now();
        const uint64_t ld_w0 = ld_sample ? listdata::now_ticks() : 0;
        if (ld_on) [[unlikely]]
            listdata::stats().rp[display_list_ld_kind_[command - 1]].fetch_add(1, std::memory_order_relaxed);
        if (stack_words != 0) {
            for (uint32_t index = 0; index < stack_words; ++index) {
                memory_.write32(kDisplayListReplayScratch + index * 4,
                                recorded.stack[index], pc);
            }
        }
        uint32_t data_address = 0;
        if (!recorded.data.empty()) {
            const bool scratch_index = transient_indices &&
                (lean_replay ? display_list_payload_arg_[command - 1] ==
                                   PayloadArg::indices_r6
                             : indexed_draw_command(display_list_handler_names_[command - 1]));
            replay_data_offset =
                (replay_data_offset + 15) & ~uint32_t{15};
            data_address =
                scratch_index ? kDisplayListReplayScratch + 0x1000 + scratch_start
                              : list_replay_address + replay_data_offset;
            if (!scratch_index && recorded.data.size() >
                list_replay_capacity - replay_data_offset) {
                throw GuestFault("GX2 display list payload is too large",
                                 data_address, recorded.data.size(), pc,
                                 MemoryAccess::write);
            }
            bool write = !memo_skip;
            if (memo_compare) {
                // verify / check: the block must still hold exactly the recorded bytes.
                auto& st = dl_memo_stats_;
                dl_memo_scratch_.resize(recorded.data.size());
                memory_.read_bytes(data_address, dl_memo_scratch_, pc);
                ++st.checked;
                if (std::memcmp(dl_memo_scratch_.data(), recorded.data.data(),
                                recorded.data.size()) != 0) {
                    ++st.bad;
                    write = true;
                    if (st.logged < 24) {
                        ++st.logged;
                        size_t at = 0;
                        while (dl_memo_scratch_[at] == recorded.data[at]) ++at;
                        std::fprintf(stderr,
                            "dlmemo-mismatch list=%08X cmd=%s block=%08X addr=%08X size=%zu first=+%zu "
                            "swap=%llu\n", address, display_list_handler_names_[command - 1].c_str(),
                            list_replay_address, data_address, recorded.data.size(), at,
                            static_cast<unsigned long long>(state_.swap_count));
                    }
                }
            }
            if (write) memory_.write_bytes(data_address, recorded.data, pc);
            if (write && ld_on) [[unlikely]]
                listdata::stats().wb_bytes[display_list_ld_wb_[command - 1]].fetch_add(recorded.data.size(),
                                                                                       std::memory_order_relaxed);
            if (memo_on) {
                ++dl_memo_stats_.data_commands;
                memo_bytes += recorded.data.size();
            }
            if (!scratch_index)
                replay_data_offset += static_cast<uint32_t>(recorded.data.size());
        }
        if (slow.on) slow.write_ns += SlowDiag::since(slow_w0);
        const uint64_t ld_wb_ns = ld_sample ? listdata::ns_since(ld_w0) : 0;
        if (xfer_track != nullptr && xfer_point < xfer_track->steps.size() &&
            xfer_track->steps[xfer_point].index == static_cast<uint32_t>(recorded_it - commands_begin))
            xfer_at_point(xfer_point++);
        invoke(recorded, data_address, stack_words);
        if (ld_sample) [[unlikely]] {
            auto& st = listdata::stats();
            st.rp_sampled.fetch_add(1, std::memory_order_relaxed);
            st.wb_ns.fetch_add(ld_wb_ns, std::memory_order_relaxed);
            st.ctx_ns.fetch_add(ld_ctx_ns, std::memory_order_relaxed);
            st.body_ns.fetch_add(ld_body_ns, std::memory_order_relaxed);
            ld_ctx_ns = ld_body_ns = 0;
            ld_sample = false;
        }
        if (profile) {
            const uint64_t elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - command_start).count();
            const uint64_t children = timings.completed_self_ns - child_start;
            const uint64_t self = elapsed > children ? elapsed - children : 0;
            auto& timing = timings.commands[command - 1];
            ++timing.calls;
            timing.inclusive_ns += elapsed;
            timing.self_ns += self;
            timing.max_ns = std::max(timing.max_ns, elapsed);
            timings.completed_self_ns += self;
        }
        if (size == 0) {
            // a caller-truncated replay stops here: later payloads were not placed
            memo_complete = &recorded + 1 == commands_end;
            break;
        }
    }
    if (seg) {
        seg_revalidate();
        gx2gate::seg_drop_big();
    }
    if (xfer_track != nullptr) {
        const bool whole = !seg_detached && memo_complete && xfer_point == xfer_track->steps.size() &&
                           dl_memo_stats_.bad == xfer_memo_bad0;
        if (whole) xfer_at_point(xfer_point);  // the exit
        if (xfer_new != nullptr) {
            const uint32_t n = listxfer::layout().bytes;
            std::vector<const uint8_t*> r1, r2;
            for (size_t k = 0; k <= xfer_new->steps.size(); ++k) {
                r1.push_back(xfer_img.data() + size_t{n} * k);
                r2.push_back(xfer_r2.data() + size_t{n} * k);
            }
            if (!whole) {
                // a window replaced the recording, the payload check repaired a byte: try at the next call
            } else if (listxfer::build_runs(xfer_e1.data(), xfer_e2.data(), r1, r2, *xfer_new)) {
                xfer_new->blob.shrink_to_fit();
                xfer_new->mask.shrink_to_fit();
                xfer_new->runs.shrink_to_fit();
                xfer_new->charge(xfer_bytes_);
                list->xfer_memo = std::shared_ptr<const listxfer::Memo>(std::move(xfer_new));
                ++xfer_stats_.built;
            } else {
                ++xfer_stats_.fail_dep;
                list->xfer_ok = 2;
            }
        } else if (whole || xfer_failed) {
            ++xfer_stats_.verified;
            if (xfer_failed && !seg_detached) {
                // verify found a wrong prediction: this recording walks from now on
                list->xfer_memo.reset();
                list->xfer_ok = 2;
            }
        }
    }
    if (rbr_ && rbr_->xfer) {
        auto& x = rbr_->x;
        ++x.lists;
        if (!rbr_eligible || rbr_->so_draw) {
            ++x.miss_inelig;
            if (rbr_eligible) list->xfer_static = 2;  // a stream-out list stays out until re-recorded
        } else {
            ++x.elig;
            const bool current = !seg_detached && list->rec_id == rbr_id;
            if (rbr_barrier) ++x.miss_barrier;
            // nxhit0: a list without payload never has a memo block; it is comparable all the same.
            else if (!current || (!memo_hit && list->payload_size != 0) || !list->xfer_seen) ++x.miss_block;
            else if (!(list->xfer_entry == rbr_entry)) {
                ++x.miss_hash;
                x.hit_bind += list->xfer_entry.same_bind(rbr_entry);
            } else {
                ++x.hit;
                x.cmds_in_hit += static_cast<size_t>(commands_end - commands_begin);
                x.draws_in_hit += state_.draw_count - rbr_draws0;
            }
            if (current) {
                rbr_->entry(rbr_id, rbr_fields, state_.swap_count);
                list->xfer_entry = rbr_entry;
                list->xfer_seen = true;
            }
        }
    }
    if (memo_on) {
        auto& st = dl_memo_stats_;
        st.commands += static_cast<size_t>(commands_end - commands_begin);
        if (memo_skip) {
            ++st.skip_lists;
            st.skip_bytes += memo_bytes;
        } else if (memo_bytes != 0) {
            ++st.write_lists;
            st.write_bytes += memo_bytes;
        }
        // A skipped replay leaves the block as the earlier complete replay filled it.
        list->memo_valid = !transient_indices && list->replay_capacity != 0 &&
                           (memo_complete || memo_hit);
        list->memo_address = list->replay_address;
        list->memo_capacity = list->replay_capacity;
    }
    if (seg_detached) {
        // the entry holds a newer recording than the commands just replayed: its first replay rewrites the
        // block and waits for what was just queued
        list->memo_valid = false;
        if (render_live_) list->live_barrier = live_ticket_();
    }
    if (seg && gx2gate::seg_active() == 2 && list->seg_gen != seg_gen0 && list->memo_valid) {
        ++seg_stats_.stale_memo;
        if (seg_stats_.stale_memo <= 8)
            std::fprintf(stderr, "gx2seg-stale-memo list=%08X gen=%llu->%llu swap=%u\n", address,
                         static_cast<unsigned long long>(seg_gen0), static_cast<unsigned long long>(list->seg_gen),
                         state_.swap_count);
    }
    if (profile && timings.depth == 1) {
        const auto now = std::chrono::steady_clock::now();
        if (timings.last_report == std::chrono::steady_clock::time_point{}) {
            timings.last_report = now;
        } else if (now - timings.last_report >= std::chrono::seconds(2)) {
            std::vector<std::pair<uint64_t, size_t>> hot;
            for (size_t i = 0; i < timings.commands.size(); ++i)
                if (timings.commands[i].calls != 0)
                    hot.emplace_back(timings.commands[i].self_ns, i);
            std::sort(hot.begin(), hot.end(), std::greater<>{});
            const double window_ms = std::chrono::duration<double, std::milli>(
                now - timings.last_report).count();
            for (size_t rank = 0; rank < std::min<size_t>(8, hot.size()); ++rank) {
                const auto index = hot[rank].second;
                const auto& t = timings.commands[index];
                std::fprintf(stderr,
                    "DL-TIME swap=%llu window_ms=%.1f name=%s calls=%llu "
                    "self_ms=%.3f inclusive_ms=%.3f max_ms=%.3f\n",
                    static_cast<unsigned long long>(state_.swap_count), window_ms,
                    display_list_handler_names_[index].c_str(),
                    static_cast<unsigned long long>(t.calls),
                    t.self_ns / 1e6, t.inclusive_ns / 1e6, t.max_ns / 1e6);
            }
            std::fill(timings.commands.begin(), timings.commands.end(), CommandTiming{});
            timings.last_report = now;
            ++timings.reports;
        }
    }
}

// Color Splash builds shader-binding display lists as raw PM4
// buffers, patches them with GX2PatchDisplayList, then GX2CopyDisplayList /
// GX2CallDisplayList's them. The HLE only knows recorded token lists, so a
// patched raw buffer used to be dropped and the shader never changed. Remember
// which shader each patched buffer binds and re-issue it as the equivalent
// GX2Set*Shader command when the buffer is copied or called.
static std::map<uint32_t, std::pair<uint32_t, uint32_t>> g_patched_shader_lists;

// PM4 shader-object synthesis allocator (private guest region 0x60000000, see
// the synth lambda in the PM4 shader-list path). File scope so a save state
// can carry it: recorded display lists point at the objects it placed.
namespace {
struct SynthAlloc {
    uint32_t next{};
    std::map<uint64_t, uint32_t> cache;
    std::unordered_map<uint64_t, uint32_t> fast_cache;
    uint64_t generation{};
};
SynthAlloc g_synth;
}  // namespace

void Gx2Runtime::signal_guest_event(uint32_t event) {
    const auto cb = guest_events_[event];
    if (machine_ && cb.function)
        machine_->queue_callback_args(cb.function, event, cb.data);
}

namespace {
// Only cache functions of the packet bytes. Shader code, block data and
// handlers are still resolved at each issue, including inside nested lists.
struct Pm4IssuePlan {
    std::vector<uint8_t> bytes;
    pm4::DecodedList decoded;
    pm4::BlendRegs blend;
    uint32_t blend_targets{};
    std::optional<pm4::ShaderObject> vs, ps, fs;

    explicit Pm4IssuePlan(std::span<const uint8_t> raw)
        : bytes(raw.begin(), raw.end()),
          decoded(pm4::decode_list(pm4::words_from_be_bytes(bytes))),
          blend(pm4::blend_regs(decoded)),
          vs(pm4::synth_vertex(decoded)), ps(pm4::synth_pixel(decoded)),
          fs(pm4::synth_fetch(decoded)) {
        for (uint32_t i = 1; i < 8; ++i)
            if (decoded.has(0x1E0 + i)) blend_targets |= 1u << i;
    }
};

constexpr size_t kPm4PlanBytes = 512;
struct Pm4Counts { uint64_t checks{}, hits{}; };
thread_local Pm4Counts pm4_counts;

std::shared_ptr<const Pm4IssuePlan> pm4_issue_plan(
        GuestMemory& memory, uint32_t address, uint32_t bytes, uint32_t pc) {
    // A fresh, checked read observes patches and callback-backed mappings.
    // Exact byte equality is required even on a hit at the same address.
    std::array<uint8_t, kPm4PlanBytes> buffer;
    const auto raw = std::span(buffer).first(bytes);
    memory.read_bytes(address, raw, pc);
    using Plan = std::shared_ptr<const Pm4IssuePlan>;
    static thread_local std::array<std::array<Plan, 2>, 512> cache;
    auto& ways = cache[(address * 2654435769u) >> 23];
    if (timeline::enabled()) ++pm4_counts.checks;
    for (auto& plan : ways) {
        if (plan && plan->bytes.size() == bytes &&
            std::memcmp(plan->bytes.data(), raw.data(), bytes) == 0) {
            if (timeline::enabled()) ++pm4_counts.hits;
            return plan;
        }
    }
    // Keep the active plan alive even if a nested call evicts this set.
    auto next = std::make_shared<const Pm4IssuePlan>(raw);
    ways[1] = std::move(ways[0]);
    ways[0] = next;
    return next;
}
} // namespace

void Gx2Runtime::register_handlers(CafeRuntime& runtime) {
    // A later user-supplied override with the same symbol must remain generic.
    registering_builtin_handlers_ = true;
    struct RegistrationEnd {
        bool& active;
        ~RegistrationEnd() { active = false; }
    } registration_end{registering_builtin_handlers_};
    // minimal dmae / h264 stubs.
    runtime.register_handler(
        "dmae", "DMAECopyMem", [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t dst = cpu.gpr[3], src = cpu.gpr[4];
            const uint32_t count = cpu.gpr[5], endian = cpu.gpr[6];
            // pmnx2: the opening movie's per-frame blit (count in the 100k words) ran word by word through the checked
            // paged store: 23 ms/frame at Switch speed vs 3 ms on a Mac. NWIIU_MEMCPY_FAST=1: read the source whole, swap in
            // place, write page-sized bulk; ranges that overlap, or memories that refuse bulk writes, keep the word loop.
            static const bool fast = [] {
                const char* e = std::getenv("NWIIU_MEMCPY_FAST");
                return e != nullptr && e[0] != '\0' && e[0] != '0';
            }();
            if (fast && count >= 64 && count <= (0x20000000u >> 2) && dmae_copy_bulk(memory_, dst, src, count, endian, cpu.pc)) {
                cpu.gpr[3] = 0;
                cpu.gpr[4] = 1;
                return HleAction::return_to_lr;
            }
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t v = memory_.read32(src + i * 4, cpu.pc);
                if (endian == 2) {
                    v = __builtin_bswap32(v);
                } else if (endian == 1) {
                    v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
                }
                memory_.write32(dst + i * 4, v, cpu.pc);
            }
            wgen::note_write(dst, uint64_t{count} * 4, wgen::kSrcDma);  // nxgen
            cpu.gpr[3] = 0;
            cpu.gpr[4] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "dmae", "DMAEFillMem", [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t dst = cpu.gpr[3], pattern = cpu.gpr[4];
            for (uint32_t i = 0; i < cpu.gpr[5]; ++i) {
                memory_.write32(dst + i * 4, pattern, cpu.pc);
            }
            wgen::note_write(dst, uint64_t{cpu.gpr[5]} * 4, wgen::kSrcDma);  // nxgen
            cpu.gpr[3] = 0;
            cpu.gpr[4] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "dmae", "DMAEWaitDone", [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "dmae", "DMAEGetRetiredTimeStamp", [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            cpu.gpr[4] = 1;
            return HleAction::return_to_lr;
        });
    // Cemu h264_avc: MemoryRequirement sizes the work buffer, CheckMemSegmentation
    // accepts any range. Games do not tolerate MemoryRequirement failing.
    runtime.register_handler(
        "h264", "H264DECMemoryRequirement",
        [](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t profile = cpu.gpr[3], level = cpu.gpr[4];
            const uint32_t width = cpu.gpr[5], height = cpu.gpr[6];
            const uint32_t out = cpu.gpr[7];
            if (width < 32 || height < 32 || width > 2800 || height > 1408 ||
                out == 0 || level >= 52 ||
                (profile != 66 && profile != 77 && profile != 100)) {
                cpu.gpr[3] = 0x1010000;
                return HleAction::return_to_lr;
            }
            uint32_t size = 0;
            if (level < 0xB) size = 0x18Cu << 10;
            else if (level == 0xB) size = 0x384u << 10;
            else if (level <= 0x14) size = 0x948u << 10;
            else if (level == 0x15) size = 0x1290u << 10;
            else if (level <= 0x1E) size = 0x1FA4u << 10;
            else if (level == 0x1F) size = 0x4650u << 10;
            else if (level == 0x20) size = 0x1400000;
            else if (level <= 0x29) size = 0x8000u << 10;
            else if (level == 0x2A) size = 0x2200000;
            else if (level <= 0x32) size = 0x1AF40u << 10;
            else size = 0x2D000u << 10;
            memory.write32(out, size + 0x447, cpu.pc);
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "h264", "H264DECCheckMemSegmentation",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_h264_decoder(runtime, machine_);
    runtime.register_handler(
        "gx2", "GX2DebugTagUserStringVA",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    runtime.register_handler(
        "gx2", "GX2DebugTagUserString",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    // Keep conservative conditional rendering separate from optional CPU queries. An empty query
    // is definitely invisible. For scopes with geometry, conservatively
    // retain draws instead of treating an unavailable result as zero.
    struct OcclusionScopes {
        std::map<uint32_t, std::shared_ptr<visibility::Result>> results;
        bool measuring{};
        std::set<uint32_t> empty;
        uint32_t active{};
        uint64_t start_draw{};
        bool suppress{};
    };
    const auto queries = std::make_shared<OcclusionScopes>();
    runtime.register_handler(
        "gx2", "GX2QueryBegin",
        [this, queries](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] == 0 || cpu.gpr[3] == 2) {
                queries->active = cpu.gpr[4];
                queries->empty.erase(queries->active);
                queries->start_draw = state_.draw_count;
                if (visibility::enabled() && queries->active) {
                    queries->results.erase(queries->active);
                    if (cpu.gpr[3] == 0) {
                        Gx2SurfaceOp op{Gx2SurfaceOp::Kind::query};
                        auto result = std::make_shared<visibility::Result>();
                        op.query = std::make_shared<visibility::Writer>(result);
                        queries->measuring = surface_op(op);
                        if (queries->measuring)
                            queries->results.emplace(queries->active, result);
                    }
                }
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2QueryEnd",
        [this, queries](CPUContext& cpu, GuestMemory&) {
            if (queries->active && queries->active == cpu.gpr[4] &&
                (cpu.gpr[3] == 0 || cpu.gpr[3] == 2)) {
                if (queries->start_draw == state_.draw_count)
                    queries->empty.insert(queries->active);
                if (queries->measuring) {
                    surface_op({Gx2SurfaceOp::Kind::query});
                    queries->measuring = false;
                }
                queries->active = 0;
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2QueryBeginConditionalRender",
        [this, queries](CPUContext& cpu, GuestMemory&) {
            queries->suppress = (cpu.gpr[3] == 0 || cpu.gpr[3] == 2) &&
                                cpu.gpr[6] != 0 && queries->empty.contains(cpu.gpr[4]);
            query_suppress_ = queries->suppress;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2QueryEndConditionalRender",
        [this, queries](CPUContext&, GuestMemory&) {
            queries->suppress = false;
            query_suppress_ = false;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2QueryGetOcclusionResult",
        [this,queries](CPUContext& cpu, GuestMemory& memory) {
            uint64_t samples = 0;
            auto result = queries->results.find(cpu.gpr[3]);
            const bool ready = result == queries->results.end() || result->second->poll(samples);
            static const bool trace = std::getenv("NWIIU_VISIBILITY_TRACE") != nullptr;
            if (trace && result != queries->results.end() && state_.swap_count >= 3350 &&
                (state_.swap_count % 30 == 0 || state_.swap_count == 3841))
                std::fprintf(stderr,"VISRESULT swap=%u ptr=%08x ready=%u count=%llu\n",
                             state_.swap_count, cpu.gpr[3], unsigned(ready),
                             static_cast<unsigned long long>(samples));
            if (!ready) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            // The result is the second argument. Color Splash's Disco Ball
            // effect passes a stack uint64_t in r4 and leaves r5 unspecified.
            if (cpu.gpr[4] != 0) {
                memory.write64(cpu.gpr[4], samples, cpu.pc);
            }
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2Shutdown",
        [this](CPUContext&, GuestMemory&) {
            state_.initialized = false;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPrimitiveRestartIndex",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.primitive_restart_index = cpu.gpr[3];
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetStreamOutEnable",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.stream_out_enable = {true, integer_arguments<8>(cpu, memory_)};
            state_.stream_out.enabled = (cpu.gpr[3] & 1u) != 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetTessellation",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.tessellation = {true, integer_arguments<8>(cpu, memory_)};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetMaxTessellationLevel",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.tessellation_limits.args[0] =
                float_arguments<1>(cpu)[0];
            state_.tessellation_limits.valid = true;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetMinTessellationLevel",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.tessellation_limits.args[1] =
                float_arguments<1>(cpu)[0];
            state_.tessellation_limits.valid = true;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetDepthOnlyControl",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.depth_only_control =
                {true, integer_arguments<8>(cpu, memory_)};
            if (state_regs_on()) {  // pmfix F4: the renderer reads depth_stencil
                state_.depth_stencil = {true, depth_only_to_depth_stencil(
                                                  cpu.gpr[3], cpu.gpr[4],
                                                  cpu.gpr[5])};
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetCullOnlyControl",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.cull_only_control =
                {true, integer_arguments<8>(cpu, memory_)};
            if (state_regs_on()) {  // pmfix F4: the renderer reads polygon_control
                state_.polygon_control = {true, cull_only_to_polygon_control(
                                                    cpu.gpr[3], cpu.gpr[4],
                                                    cpu.gpr[5])};
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPolygonOffset",
        [this](CPUContext& cpu, GuestMemory&) {
            // wwhd4: all five (frontOffset, frontScale, backOffset, backScale,
            // clamp) as float bits; NWIIU_POLY_OFFSET reads them.
            const auto values = float_arguments<5>(cpu);
            std::copy(values.begin(), values.end(),
                      state_.polygon_offset.args.begin());
            state_.polygon_offset.valid = true;
            if (polyofs_log_on()) {  // pm-silhouette: does the game use polygon offset?
                const auto f5 = float_arguments<5>(cpu);
                std::vector<double> v;
                for (const auto bits : f5) v.push_back(std::bit_cast<float>(static_cast<uint32_t>(bits)));
                polyofs_log("GX2SetPolygonOffset", v);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPointLimits",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto values = float_arguments<2>(cpu);
            std::copy(values.begin(), values.end(),
                      state_.point_limits.args.begin());
            state_.point_limits.valid = true;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetStencilMaskReg",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.stencil_mask_reg =
                {true, integer_arguments<8>(cpu, memory_)};
            if (state_regs_on() && cpu.gpr[3] != 0) {  // pmfix F4
                state_.stencil_mask = {true, decode_stencil_mask_reg(
                                                 memory_.read32(cpu.gpr[3], cpu.pc),
                                                 memory_.read32(cpu.gpr[3] + 4, cpu.pc))};
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetStreamOutBuffer",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.stream_out_buffer =
                {true, integer_arguments<8>(cpu, memory_)};
            const uint32_t index = cpu.gpr[3];
            const uint32_t buffer = cpu.gpr[4];
            if (index < kGx2StreamOutBuffers && buffer != 0) {
                const auto desc = gx2_stream_out_buffer(
                    memory_.read32(buffer, cpu.pc), memory_.read32(buffer + 4, cpu.pc),
                    memory_.read32(buffer + 0x10, cpu.pc), memory_.read32(buffer + 0x14, cpu.pc),
                    memory_.read32(buffer + 0x18, cpu.pc));
                state_.stream_out.base[index] = desc.address;
                state_.stream_out.size[index] = desc.size;
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetStreamOutContext",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.stream_out_context =
                {true, integer_arguments<8>(cpu, memory_)};
            // mode 1 = start from the beginning; mode 0 keeps the offset (Cemu).
            if (cpu.gpr[3] < kGx2StreamOutBuffers && cpu.gpr[5] != 0) {
                state_.stream_out.offset[cpu.gpr[3]] = 0;
            }
            return HleAction::return_to_lr;
        });
    // Cemu GX2_Streamout.cpp GX2SaveStreamOutContext emits a
    // STRMOUT_BUFFER_UPDATE packet that stores the write offset into the
    // buffer's context (GX2StreamOutBuffer +0x1C ctxPtr).
    runtime.register_handler(
        "gx2", "GX2SaveStreamOutContext",
        [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] < 4) {  // GX2_MAX_STREAMOUT_BUFFERS
                state_.stream_out_save =
                    {true, integer_arguments<8>(cpu, memory_)};
                if (cpu.gpr[4] != 0) {
                    const uint32_t ctx = memory_.read32(cpu.gpr[4] + 0x1C, cpu.pc);
                    static uint32_t traced = 0;
                    if (NWII_CACHED_GETENV("NWIIU_STREAM_OUT_TRACE") != nullptr && traced < 16) {
                        ++traced;
                        std::fprintf(stderr, "STREAM-OUT save idx=%u buf=%08X lr=%08X words",
                                     cpu.gpr[3], cpu.gpr[4], cpu.lr);
                        for (uint32_t i = 0; i < 8; ++i)
                            std::fprintf(stderr, " %08X", memory_.read32(cpu.gpr[4] + 4 * i, cpu.pc));
                        std::fputc('\n', stderr);
                    }
                    if (ctx != 0) {
                        try {
                            memory_.write32(ctx, state_.stream_out.offset[cpu.gpr[3]], cpu.pc);
                        } catch (const GuestFault&) {
                            static bool noted = false;
                            if (!noted) {
                                noted = true;
                                std::fprintf(stderr, "STREAM-OUT save: context %08X not writable, "
                                             "offset not stored\n", ctx);
                            }
                        }
                    }
                }
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetDRCGamma",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.drc_gamma = {true, {cpu.gpr[3], cpu.gpr[4]}};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetComputeShader",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.compute_shader_address = cpu.gpr[3];
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SurfaceIsCompressed",
        [](CPUContext& cpu, GuestMemory&) {
            const uint32_t format = cpu.gpr[3] & 0xFF;
            cpu.gpr[3] = format >= 0x31 && format <= 0x35;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetSurfaceFormatBits",
        [](CPUContext& cpu, GuestMemory&) {
            const auto bits = gx2_surface_format_bits(cpu.gpr[3]);
            cpu.gpr[3] = bits.value_or(0);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetSurfaceSwizzle",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t surface = cpu.gpr[3];
            memory.validate_range(surface + 0x34, 4, cpu.pc,
                                  MemoryAccess::read);
            cpu.gpr[3] = memory.read32(surface + 0x34, cpu.pc);
            return HleAction::return_to_lr;
        });
    // AGL retires command-ring sections once the sampled GPU cycle,
    // converted through GX2GPUTimeToCPUTime (identity here), is in the
    // past. Report the current tick so sampled points always appear
    // consumed; UINT64_MAX would park every ring section forever.
    const auto sample_gpu_cycle = [this](CPUContext& cpu,
                                         GuestMemory& memory) {
        const uint64_t cycle =
            machine_ == nullptr ? 1 : machine_->current_time_ticks();
        memory.write64(cpu.gpr[3], cycle, cpu.pc);
        return HleAction::return_to_lr;
    };
    runtime.register_handler("gx2", "GX2SampleTopGPUCycle",
                             sample_gpu_cycle);
    runtime.register_handler("gx2", "GX2SampleBottomGPUCycle",
                             sample_gpu_cycle);
    runtime.register_handler(
        "gx2", "GX2GPUTimeToCPUTime",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
runtime.register_handler(
    "gx2", "GX2GetSystemTVScanMode",
    [](CPUContext& cpu, GuestMemory&) {
        // 3 = GX2_TV_SCAN_MODE_480P (the long-standing answer); wwhd3
        // NWIIU_TV_SCAN_MODE overrides it (1080p = what Cemu reports).
        static const uint32_t mode =
            tv_scan_mode_from(NWII_CACHED_GETENV("NWIIU_TV_SCAN_MODE"));
        cpu.gpr[3] = mode;
        return HleAction::return_to_lr;
    });
// pushmo 12-31: GX2_DRC_SINGLE (one GamePad), what Cemu reports.
runtime.register_handler(
    "gx2", "GX2GetSystemDRCMode",
    [](CPUContext& cpu, GuestMemory&) {
        cpu.gpr[3] = 1;
        return HleAction::return_to_lr;
    });
runtime.register_handler(
    "gx2", "GX2GetSystemTVAspectRatio",
    [](CPUContext& cpu, GuestMemory&) {
        cpu.gpr[3] = 1; // GX2_ASPECT_RATIO_16_9
        return HleAction::return_to_lr;
    });
    runtime.register_handler(
        "gx2", "GX2SetEventCallback",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const auto index = cpu.gpr[3];
            if (index >= guest_events_.size())
                throw GuestFault("invalid GX2 callback event", index, 4, cpu.pc, MemoryAccess::read);
            if (cpu.gpr[4]) memory.validate(cpu.gpr[4], 4, cpu.pc, MemoryAccess::execute);
            guest_events_[index] = {cpu.gpr[4], cpu.gpr[5]};
            return HleAction::return_to_lr;
        });
    // Guest tokens identify submitted command buffers. Retire conservatively
    // through the same live-render fence as GX2DrawDone.
    runtime.register_handler(
        "gx2", "GX2GetLastSubmittedTimeStamp", [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = static_cast<uint32_t>(state_.submitted_timestamp >> 32);
            cpu.gpr[4] = static_cast<uint32_t>(state_.submitted_timestamp);
            return HleAction::return_to_lr;
        });
    // pushmo 12-31's GX2GetRetiredTimeStamp (retire on every poll) folded into the one handler below
    // (best-0101: ASA's non-blocking form; a guest spinning on it retires after kRetiredSpinPolls polls).
    runtime.register_handler(
        "gx2", "GX2WaitTimeStamp", [this](CPUContext& cpu, GuestMemory&) {
            const uint64_t value = (uint64_t{cpu.gpr[3]} << 32) | cpu.gpr[4];
            if (value > state_.retired_timestamp && value <= state_.submitted_timestamp) {
                live_frame_fence(rthread::kFenceDrawDone, false);
                state_.retired_timestamp = state_.submitted_timestamp;
            }
            cpu.gpr[3] = value <= state_.retired_timestamp;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2Flush", [this](CPUContext&, GuestMemory&) {
            ++state_.flush_count;
            ++state_.submitted_timestamp;
            if (guest_events_[1].function) {
                live_frame_fence(rthread::kFenceDrawDone, false);
                signal_guest_event(1); // Bottom-of-pipe command completion.
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2DrawDone", [this](CPUContext& cpu, GuestMemory&) {
            const framephases::HleScope fp_scope(framephases::Hle::dd_swap);  // nxcore2free
            // csrender F1 (Cemu GX2DrawDone: wait for the last submitted
            // timestamp to retire): everything queued is executed on return.
            live_frame_fence(rthread::kFenceDrawDone, false);
            ++state_.flush_count;
            if (live_dd_fence_ && !live_dd_cb_logged_ && guest_events_[1].function) {
                // ddfast: the bottom-of-pipe callback now fires before unobservable commands ran
                live_dd_cb_logged_ = true;
                std::fprintf(stderr, "DD-FAST callback event1 fn=%08X data=%08X (fires at DrawDone return)\n",
                             guest_events_[1].function, guest_events_[1].data);
            }
            state_.retired_timestamp = ++state_.submitted_timestamp;
            signal_guest_event(1);
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2WaitForVsync", [this](CPUContext& cpu, GuestMemory&) {
            const framephases::HleScope fp_scope(framephases::Hle::dd_swap);  // nxcore2free
            SwapPacer* const pacer = resolve_pacer();
            // NWIIU_PACE_VSYNC_SLEEP=1 (paced + clock tie): block the guest
            // thread until the next vblank like the hardware, instead of
            // sleeping the host thread and then only yielding. A yield never
            // lets lower-priority threads of that core run, so a title whose
            // render loop waits for vsync starved its loader threads and hung
            // at boot (Color Splash on b2: 2 draws/swap forever). The host
            // wait now happens in the idle path (GuestClockTie::idle_to) when
            // nothing else is runnable; GX2SwapScanBuffers still paces flips.
            if (pacer != nullptr && clock_tie_ != nullptr && pace_vsync_sleep() &&
                machine_ != nullptr) {
                // Sample once at wait entry. Accounting can cross the requested
                // vblank if the host is preempted. Keep the original absolute
                // deadline and still yield. A second call selects its own slot.
                const auto owner = pacer->tracks_owner() ? machine_->current_thread_address() : 0;
                const auto deadline = pacer->vsync_wait(owner);
                cadence_wait_ns_ += deadline.remaining_ns();
                machine_->clamp_clock_to_wall();
                ++state_.vsync_wait_count;
                state_.last_vsync =
                    std::max<uint64_t>(1, machine_->current_time_ticks());
                if (timeline::enabled()) {
                    const auto guest = machine_->current_thread_address();
                    const timeline::Tag tag{state_.swap_count + 1, 0};
                    timeline::log("wait", tag, guest, deadline.sampled_ns, deadline.deadline_ns);
                    timeline::arm(machine_, guest, tag, deadline.deadline_ns);
                }
                // nxcore2free: NWIIU_PACE_LATE_SKIP took this wait (the frame is already >= interval vblanks
                // old): no guest sleeper is armed, so the idle path never parks to a virtual vblank for it. Still a
                // reschedule (yield), as a passed deadline gave before. Word off: deadline.late is never set.
                if (deadline.late) {
                    if (timedpark::word() != 0) timedpark::counters().late_skip.fetch_add(1, std::memory_order_relaxed);
                } else {
                    const uint32_t guest = machine_->current_thread_address();
                    const uint64_t tick = sleep_for_paced_flip(*machine_, *clock_tie_, deadline);
                    if (timedpark::word() != 0 || framephases::on()) timedpark::mark_sleeper(timedpark::kSleeperVsync, guest, tick);
                }
                cpu.pc = cpu.lr;
                return HleAction::reschedule;
            }
            if (pacer != nullptr) {
                const auto t_sleep = std::chrono::steady_clock::now();
                pacer->wait_vsync(pacer->tracks_owner() && machine_
                                      ? machine_->current_thread_address() : 0);
                const int64_t slept = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                          std::chrono::steady_clock::now() - t_sleep).count();
                pace_sleep_ns_ += slept;
                cadence_wait_ns_ += slept;
                if (machine_ != nullptr) {
                    machine_->clamp_clock_to_wall();
                }
            }
            ++state_.vsync_wait_count;
            state_.last_vsync =
                machine_ == nullptr
                    ? state_.vsync_wait_count
                    : std::max<uint64_t>(1, machine_->current_time_ticks());
            if (machine_ == nullptr) {
                return HleAction::return_to_lr;
            }
            // Paced: the host vblank wait above was the sleep and guest time
            // follows wall, so just yield (no extra virtual 1/60 s).
            if (pacer == nullptr || clock_tie_ == nullptr) {
                // The guest scheduler measures timebase ticks. The bus
                // runs four times faster than that counter.
                constexpr uint64_t timer_hz = abi::kBusClockSpeed / 4;
                machine_->sleep_current(timer_hz / 60);
            }
            cpu.pc = cpu.lr;
            return HleAction::reschedule;
        });
    runtime.register_handler(
        "gx2", "GX2SwapScanBuffers", [this](CPUContext&, GuestMemory& swap_memory) {
            const framephases::HleScope fp_scope(framephases::Hle::dd_swap);  // nxcore2free
            // csrender F2: the frame's draws are finished before the flip
            // is paced, so no draw of this frame is in flight when the guest
            // starts the next one and the present stays on the vblank grid.
            // nx30: pin the title's frame mode (NWIIU_NX_TARGET_FPS) before pacing this flip.
            if (frame_target_state_ != 1) frame_target_on_swap(swap_memory);
            const timeline::Tag tag{state_.swap_count + 1,
                                    timeline::enabled() && render_live_ ? live_ticket_() : 0};
            if (timeline::enabled()) timeline::log("issue", tag, timeline::cpu(),
                machine_ ? machine_->current_thread_address() : 0, state_.swap_interval);
            live_frame_fence(rthread::kFenceSwap, true);
            if (timeline::enabled()) timeline::log("retired", tag);
            // Pace first: the flip happens on the vblank, so the present
            // (notify below) is evenly spaced.
            // NWIIU_PACE_VSYNC_SLEEP=1 (paced + clock tie): a swap that must
            // wait for the previous flip blocks only this guest thread and
            // re-executes once the wait is over. Sleeping the host here froze
            // every guest core for most of each frame with one host thread,
            // so Color Splash's loader threads never got to run (stall after
            // data_btl_map, 2-3 draws/swap). Residual waits < 1 ms still
            // sleep the host (bounded, keeps the present on the grid).
            if (SwapPacer* pacer = resolve_pacer();
                pacer != nullptr && clock_tie_ != nullptr &&
                machine_ != nullptr && pace_vsync_sleep()) {
                const auto wait = pacer->swap_wait(state_.swap_interval);
                if (wait.remaining_ns() > SwapPacer::kSlackNs) {
                    if (pacer->phase_enabled())
                        pacer->note_guest_block(state_.swap_interval, machine_->current_thread_address());
                    machine_->clamp_clock_to_wall();
                    cadence_wait_ns_ += wait.remaining_ns();
                    ++pace_swap_blocks_;
                    if (timeline::enabled()) {
                        const auto guest = machine_->current_thread_address();
                        timeline::log("retry", tag, guest, wait.sampled_ns, wait.deadline_ns);
                        timeline::arm(machine_, guest, tag, wait.deadline_ns);
                    }
                    {
                        const uint32_t guest = machine_->current_thread_address();
                        const uint64_t tick = sleep_for_paced_flip(*machine_, *clock_tie_, wait);
                        if (timedpark::word() != 0 || framephases::on()) timedpark::mark_sleeper(timedpark::kSleeperFlip, guest, tick);
                    }
                    return HleAction::reschedule;  // pc stays: swap re-executes
                }
            }
            if (SwapPacer* pacer = resolve_pacer()) {
                const auto t_sleep = std::chrono::steady_clock::now();
                pacer->swap(state_.swap_interval, pacer->tracks_owner() && machine_
                                                       ? machine_->current_thread_address() : 0);
                const int64_t slept = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                          std::chrono::steady_clock::now() - t_sleep).count();
                pace_sleep_ns_ += slept;
                cadence_wait_ns_ += slept;
                if (machine_ != nullptr) {
                    machine_->clamp_clock_to_wall();
                }
            }
            if (timeline::enabled()) {
                if (auto* p = resolve_pacer()) {
                    const auto flip = p->last_flip_vblank();
                    timeline::log("flip", tag, flip, p->vblank_time(flip), timeline::cpu());
                    if (pm4_counts.checks) {
                        timeline::log("pm4", tag, pm4_counts.checks, pm4_counts.hits);
                        pm4_counts = {};
                    }
                }
            }
            // Stats also run unpaced (NWIIU_SWAP_PACE=0) as the control.
            pace_stats(static_cast<uint64_t>(state_.swap_count) + 1);
            if (frame_target_state_ == 2 || cadence_line_) frame_target_on_flip(swap_memory);
            // NWIIU_CHEATS data cheats ([cheats] of the title profile): free when off.
            cheats::on_swap(swap_memory);
            ctxkeep::on_swap();  // nxctxkeep: verify's per-300-swaps line
            ++state_.submitted_timestamp;
            ++state_.swap_count;
            spikesample::on_guest_swap();  // lock60b NWIIU_SPIKE_SAMPLE (off: one cached load)
            ++state_.flip_count;
            // NWIIU_DRAW_STATS=1: per-100-swap draw / display-list summary.
            if (state_.swap_count % 100 == 0 &&
                NWII_CACHED_GETENV("NWIIU_DRAW_STATS") != nullptr) {
                std::fprintf(
                    stderr,
                    "DRAW-STATS swap=%llu draws=%llu (+%llu) dl_calls=+%llu "
                    "lists_recorded=+%llu lists_replayed=+%llu "
                    "replays_of_older_recording=+%llu\n",
                    static_cast<unsigned long long>(state_.swap_count),
                    static_cast<unsigned long long>(state_.draw_count),
                    static_cast<unsigned long long>(state_.draw_count -
                                                    stat_last_draws_),
                    static_cast<unsigned long long>(stat_display_list_calls_),
                    static_cast<unsigned long long>(stat_lists_recorded_),
                    static_cast<unsigned long long>(stat_lists_replayed_),
                    static_cast<unsigned long long>(stat_replays_older_));
                stat_lists_recorded_ = stat_lists_replayed_ = stat_replays_older_ = 0;
                stat_last_draws_ = state_.draw_count;
                stat_display_list_calls_ = 0;
            }
            if ((dl_memo_mode_ != kDlMemoOff || gx2gate::word_level() >= 2) && state_.swap_count % 300 == 0)
                dl_memo_report();
            if (xfer_mode_ != kXferOff && state_.swap_count % 300 == 0) xfer_report();
            if (stage_mode_ != gx2stage::Mode::off && state_.swap_count % 300 == 0) stage_report();  // nxstage
            if (dl_same_stats_.on && state_.swap_count % 300 == 0)  // yoshiwaits lead 4
                std::fprintf(stderr, "%s\n",
                             dlsame::take_line(dl_same_stats_,
                                               state_.swap_count - std::min<uint64_t>(dl_same_stats_.last_swap, state_.swap_count),
                                               state_.swap_count).c_str());
            if (dlfast_mode_ != dlfast::Mode::off && state_.swap_count % 300 == 0) dlfast_report();  // nxcapdiet
            if (listdata::mode() != listdata::kOff && state_.swap_count % 300 == 0) listdata_report();
            if (site_on_ && state_.swap_count % 300 == 0) pkt_site_report();  // nxpktcache
            if (rbr_ && state_.swap_count % 300 == 0) {
                const std::string lines = rbr_->report(state_.swap_count,
                    static_cast<double>(state_.swap_count - rbr_last_swap_));
                rbr_last_swap_ = state_.swap_count;
                std::fputs(lines.c_str(), stderr);
            }
            // nxrerec: re-record barriers per frame, waited vs orphaned.
            if (rerecord_orphan_ && render_live_ && state_.swap_count % 300 == 0) {
                std::fprintf(stderr,
                    "DL-RERECORD swap=%llu orphan=%.2f/f wait=%.2f/f quarantine=%zu last_list=%08X\n",
                    static_cast<unsigned long long>(state_.swap_count),
                    stat_rerecord_orphans_ / 300.0, stat_rerecord_waits_ / 300.0,
                    replay_quarantine_.size(), stat_rerecord_last_);
                stat_rerecord_orphans_ = stat_rerecord_waits_ = 0;
            }
            state_.last_flip =
                machine_ == nullptr
                    ? state_.swap_count
                    : std::max<uint64_t>(1, machine_->current_time_ticks());
            notify(Gx2Event::swap_scan_buffers);
            if (timeline::enabled()) timeline::log("return", tag, timeline::cpu());
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetSwapStatus",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const std::array<uint32_t, 4> outputs{
                cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6]};
            for (size_t index = 0; index < outputs.size(); ++index) {
                if (outputs[index] != 0) {
                    memory.validate_range(outputs[index], index < 2 ? 4 : 8,
                                          cpu.pc, MemoryAccess::write);
                }
            }
            if (outputs[0] != 0) {
                memory.write32(outputs[0], state_.swap_count, cpu.pc);
            }
            if (outputs[1] != 0) {
                memory.write32(outputs[1], state_.flip_count, cpu.pc);
            }
            if (outputs[2] != 0) {
                memory.write64(outputs[2], state_.last_flip, cpu.pc);
            }
            if (outputs[3] != 0) {
                memory.write64(outputs[3], state_.last_vsync, cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetDefaultState",
        [this](CPUContext&, GuestMemory&) {
            apply_default_state(state_);
            reset_gx2_render_controls(state_);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetContextState",
        [this](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[3] != 0) {
                memory.validate_range(cpu.gpr[3], 0xA100, cpu.pc,
                                      MemoryAccess::read);
            }
            state_.context_state_address = cpu.gpr[3];
            if (cb_trace_on(state_.swap_count))
                std::fprintf(stderr, "CBT draw=%llu SetContextState ctx=%08X lr=%08X\n",
                             static_cast<unsigned long long>(state_.draw_count), cpu.gpr[3], cpu.lr);
            // tphdgfx NWIIU_CONTEXT_REGS: reload the context's shadowed render state.
            if (context_regs_enabled()) {
                context_shadow_.set_targets(context_regs_targets());
                context_shadow_.activate(cpu.gpr[3], state_);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2Init", [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t attributes = cpu.gpr[3];
            const auto base = init_attribute(memory_, attributes, 1, cpu.pc);
            if ((!base || *base == 0) && machine_ != nullptr) {
                // No pool given: coreinit allocates 4 MB (or the given size)
                // from the default heap, 0x100 aligned (Cemu GX2_Command.cpp).
                const auto size = init_attribute(memory_, attributes, 2, cpu.pc);
                // parse_init raises a small size to the minimum; allocate that much.
                const uint32_t pool_size = std::max(
                    size && *size != 0 ? *size : kDefaultCommandBufferSize,
                    kMinimumCommandBufferSize);
                return machine_->coreinit().allocate_default_heap(
                    cpu, pool_size, 0x100,
                    [this, attributes, pool_size](CPUContext& caller, uint32_t pool) {
                        if (pool == 0) {
                            throw GuestFault("GX2 command buffer pool allocation failed",
                                             attributes, pool_size, caller.pc,
                                             MemoryAccess::write);
                        }
                        state_ = parse_init(memory_, attributes, caller.pc, pool);
                        state_.display_lists.reset();  // fableF2: whole-state assignment keeps the recorders
                    });
            }
            auto pending = parse_init(memory_, attributes, cpu.pc);
            state_ = pending;
            state_.display_lists.reset();  // fableF2: whole-state assignment keeps the recorders
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2PatchDisplayList",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t display_list = cpu.gpr[3];
            const uint32_t patch_type = cpu.gpr[4];
            const uint32_t patch_offset = cpu.gpr[5];
            const uint32_t shader = cpu.gpr[6];
            if (NWII_CACHED_GETENV("NWIIU_DL_NAMES") != nullptr) {
                const auto rec = recorded_display_lists_.find(display_list);
                std::fprintf(stderr,
                             "PATCHDL dl=%08X type=%u off=%u shader=%08X rec=%d ncmd=%zu lr=%08X",
                             display_list, patch_type, patch_offset, shader,
                             rec != recorded_display_lists_.end(),
                             rec == recorded_display_lists_.end() ? size_t{0} : rec->second.commands.size(),
                             cpu.lr);
                if (rec != recorded_display_lists_.end()) {
                    const size_t idx = patch_offset / 4;
                    if (idx < rec->second.commands.size()) {
                        std::fprintf(stderr, " cmd[off/4]=%s",
                            display_list_handler_names_[rec->second.commands[idx].command - 1].c_str());
                    }
                }
                std::fputc('\n', stderr);
            }
            if ((patch_offset & 3u) != 0) {
                throw GuestFault("unaligned GX2 display-list patch offset",
                                 patch_offset, 4, cpu.pc,
                                 MemoryAccess::write);
            }

            uint32_t program_address_offset = 0;
            uint32_t shader_size = 0;
            switch (patch_type) {
            case 1:  // GX2_FETCH_SHADER
                program_address_offset = 0x0C;
                shader_size = 0x20;
                break;
            case 2:  // GX2_VERTEX_SHADER
                program_address_offset = 0xD4;
                shader_size = 0x134;
                break;
            case 3:  // GX2_GEOMETRY_COPY_SHADER
                program_address_offset = 0x58;
                shader_size = 0xB0;
                break;
            case 4:  // GX2_GEOMETRY_SHADER
                program_address_offset = 0x50;
                shader_size = 0xB0;
                break;
            case 5:  // GX2_PIXEL_SHADER
                program_address_offset = 0xA8;
                shader_size = 0xE8;
                break;
            default:
                throw GuestFault("unsupported GX2 display-list patch type",
                                 patch_type, 4, cpu.pc,
                                 MemoryAccess::read);
            }

            const uint64_t patch_address =
                static_cast<uint64_t>(display_list) + patch_offset + 8u;
            if (patch_address + 4u > (uint64_t{1} << 32)) {
                throw GuestFault("GX2 display-list patch address overflow",
                                 display_list, patch_offset + 12u, cpu.pc,
                                 MemoryAccess::write);
            }
            memory.validate_range(shader, shader_size, cpu.pc,
                                  MemoryAccess::read);
            g_patched_shader_lists[display_list] = {patch_type, shader};
            const uint32_t target = static_cast<uint32_t>(patch_address);
            memory.validate_range(target, 4, cpu.pc, MemoryAccess::write);
            const uint32_t program =
                gx2_shader_address(memory, shader, program_address_offset, cpu.pc);
            if (NWII_CACHED_GETENV("NWIIU_DL_NAMES") != nullptr) {
                std::fprintf(stderr, "PATCHDL-DUMP type=%u prog=%08X obj:", patch_type, program);
                for (uint32_t o = 0; o < shader_size; o += 4) {
                    std::fprintf(stderr, " %X:%08X", o, memory.read32(shader + o, cpu.pc));
                }
                std::fprintf(stderr, "\n  dl before:");
                for (uint32_t o = 0; o < 0x30; o += 4) {
                    std::fprintf(stderr, " %08X", memory.read32(display_list + o, cpu.pc));
                }
                std::fputc('\n', stderr);
            }
            memory.write32(target, program >> 8, cpu.pc);
            return HleAction::return_to_lr;
        });
    // raw PM4 shader-binding display lists. The game keeps tiny fake
    // GX2 shader objects (only the program pointer is valid) and the real
    // shader state lives in the PM4 buffer itself (SET_CONTEXT_REG packets,
    // patched with the program address >> 8 by GX2PatchDisplayList). Decode the
    // buffer like Latte does, synthesise real GX2VertexShader / PixelShader /
    // FetchShader objects from the register values in a private guest region and
    // bind them with the equivalent GX2Set*Shader command.
    const auto apply_patched_shader_list = [this](CPUContext& cpu) {
        static const bool enabled =
            NWII_CACHED_GETENV("NWIIU_DL_PATCH_SHADERS") != nullptr;
        if (!enabled) {
            // pmload: the game binds PM4 display-list shaders but the gate is
            // off: its UI draws will run bogus shaders. Count it (load overlay)
            // and say so once.
            static bool hinted = false;
            loadscreen::unpatched_binds().fetch_add(1, std::memory_order_relaxed);
            if (!hinted) {
                hinted = true;
                std::fprintf(stderr,
                             "NWIIU: the game binds display-list shaders but "
                             "NWIIU_DL_PATCH_SHADERS is not set: the UI will render as "
                             "garbage. Set NWIIU_PROFILE=color-splash (or see "
                             "configs/color-splash.toml).\n");
            }
            return false;
        }
        static const bool trace = NWII_CACHED_GETENV("NWIIU_DL_NAMES") != nullptr;
        const bool lean_copydl = gx2lean::on(gx2lean::kCopyDl);
        // gx2lean copydl: start the handler search at the first handler of
        // that name (the loops below take the first match), or past the end.
        const auto lean_first_index = [this](std::string_view wanted) -> size_t {
            const uint32_t found = display_list_index(wanted);
            return found != 0 ? found - 1 : display_list_handler_names_.size();
        };
        const uint32_t list = cpu.gpr[3];
        const uint32_t bytes = cpu.gpr[4] & ~3u;
        static const bool reuse_pm4 = [] {
            const char* flag = NWII_CACHED_GETENV("NWIIU_DL_PM4_REUSE");
            return flag && std::string_view(flag) == "1";
        }();
        const auto plan = reuse_pm4 && lean_copydl && bytes && bytes <= kPm4PlanBytes
            ? pm4_issue_plan(memory_, list, bytes, cpu.pc) : nullptr;
        std::shared_ptr<const pm4::DecodedList> decoded_ptr;
        if (!plan) {
            std::vector<uint32_t> list_words(bytes / 4);
            if (lean_copydl) {
                // gx2lean copydl: one bounds-checked read of the whole list
                // (the handlers validated the range already) instead of a
                // checked read32 per word; same host-endian words.
                std::vector<uint8_t> raw(list_words.size() * 4);
                memory_.read_bytes(list, raw, cpu.pc);
                for (size_t i = 0; i < list_words.size(); ++i) {
                    uint32_t w;
                    std::memcpy(&w, raw.data() + i * 4, 4);
                    list_words[i] = __builtin_bswap32(w);
                }
            } else {
                for (uint32_t i = 0; i < list_words.size(); ++i) {
                    list_words[i] = memory_.read32(list + i * 4, cpu.pc);
                }
            }
            // Shared pure decode (also used by the offline shader scanner).
            // gx2lean copydl: decode_list is pure, so equal words reuse the
            // previous decode (exact word compare, not just the hash).
            if (lean_copydl) {
                static std::unordered_map<
                    uint64_t, std::vector<std::pair<std::vector<uint32_t>,
                                                    std::shared_ptr<const pm4::DecodedList>>>>
                    decode_cache;
                static size_t decode_cache_entries = 0;
                uint64_t key = 0xCBF29CE484222325ull ^ list_words.size();
                for (const uint32_t w : list_words) key = (key ^ w) * 0x100000001B3ull;
                auto& bucket = decode_cache[key];
                for (const auto& [words, value] : bucket) {
                    if (words == list_words) {
                        decoded_ptr = value;
                        break;
                    }
                }
                if (decoded_ptr == nullptr) {
                    if (decode_cache_entries >= 4096) {
                        decode_cache.clear();
                        decode_cache_entries = 0;
                    }
                    decoded_ptr = std::make_shared<const pm4::DecodedList>(
                        pm4::decode_list(list_words));
                    decode_cache[key].emplace_back(list_words, decoded_ptr);
                    ++decode_cache_entries;
                }
            } else {
                decoded_ptr = std::make_shared<const pm4::DecodedList>(
                    pm4::decode_list(list_words));
            }
        }
        const pm4::DecodedList& decoded = plan ? plan->decoded : *decoded_ptr;
        const auto& ctx = decoded.ctx;
        const auto& uniform_blocks = decoded.uniform_blocks;
        const bool bad = decoded.bad;
        if (trace) {
            for (const auto& block : uniform_blocks) {
                std::fprintf(stderr,
                             "PM4-UBLOCK list=%08X %s index=%u "
                             "address=%08X size=%u\n",
                             list, block.pixel ? "PS" : "VS", block.index,
                             block.address, block.size);
            }
        }
        bool issued_blocks = false;
        for (const auto& block : uniform_blocks) {
            // Same effect as the guest calling GX2Set{Pixel,Vertex}UniformBlock
            // (recorded when a display list is being built).
            const char* wanted = block.pixel ? "GX2SetPixelUniformBlock"
                                             : "GX2SetVertexUniformBlock";
            if (block.size == 0 || block.index >= 16) {
                continue;
            }
            try {
                memory_.validate_range(block.address, block.size, cpu.pc,
                                       MemoryAccess::read);
            } catch (const GuestFault&) {
                continue;
            }
            for (size_t index = lean_copydl ? lean_first_index(wanted) : 0;
                 index < display_list_handler_names_.size(); ++index) {
                if (display_list_handler_names_[index] != wanted) {
                    continue;
                }
                CPUContext issue = cpu;
                issue.gpr[3] = block.index;
                issue.gpr[4] = block.size;
                issue.gpr[5] = block.address;
                if (!record_display_list_command(
                        static_cast<uint32_t>(index + 1), issue)) {
                    display_list_handlers_[index](issue, memory_);
                }
                issued_blocks = true;
                break;
            }
        }
        if (ctx.empty()) {
            return issued_blocks;
        }
        if (NWII_CACHED_GETENV("NWIIU_VISUAL_TRACE") != nullptr) {
            // pmvisual: which state registers raw display lists carry
            // (SX_ALPHA_TEST_CONTROL 0x104, SX_ALPHA_REF 0x10E, DB_DEPTH_CONTROL
            // 0x200, PA_SU_SC_MODE_CNTL 0x205, blend 0x1E0, colour ctl 0x202).
            static std::set<std::array<uint32_t, 8>> seen;
            const std::array<uint32_t, 8> key{
                decoded.has(0x104) ? decoded.reg(0x104) : 0xFFFFFFFFu,
                decoded.has(0x10E) ? decoded.reg(0x10E) : 0xFFFFFFFFu,
                decoded.has(0x200) ? decoded.reg(0x200) : 0xFFFFFFFFu,
                decoded.has(0x205) ? decoded.reg(0x205) : 0xFFFFFFFFu,
                decoded.has(0x1E0) ? decoded.reg(0x1E0) : 0xFFFFFFFFu,
                decoded.has(0x202) ? decoded.reg(0x202) : 0xFFFFFFFFu,
                decoded.has(0x08E) ? decoded.reg(0x08E) : 0xFFFFFFFFu,
                decoded.has(0x210) ? 1u : 0u};
            if (seen.size() < 400 && seen.insert(key).second) {
                std::fprintf(stderr,
                             "PM4-STATE alpha_ctl=%08X alpha_ref=%08X "
                             "depth=%08X su=%08X blend0=%08X cc=%08X tm=%08X ps=%u\n",
                             key[0], key[1], key[2], key[3], key[4], key[5],
                             key[6], key[7]);
            }
        }
        {
            // blend / color-control / target-mask registers.
            const pm4::BlendRegs blend = plan ? plan->blend : pm4::blend_regs(decoded);
            const uint32_t valid = blend.valid;
            if (valid != 0) {
                for (size_t index = lean_copydl ? lean_first_index("NWIIU_SetLatteBlendRegs") : 0;
                     index < display_list_handler_names_.size(); ++index) {
                    if (display_list_handler_names_[index] != "NWIIU_SetLatteBlendRegs") {
                        continue;
                    }
                    CPUContext issue = cpu;
                    issue.gpr[3] = blend.color_control;
                    issue.gpr[4] = blend.blend_control;
                    issue.gpr[5] = blend.target_mask;
                    issue.gpr[6] = valid;
                    if (!record_display_list_command(
                            static_cast<uint32_t>(index + 1), issue)) {
                        display_list_handlers_[index](issue, memory_);
                    }
                    break;
                }
            }
        }
        for (uint32_t target = 1; target < 8; ++target) {
            if (plan ? !(plan->blend_targets & (1u << target))
                     : !decoded.has(0x1E0 + target)) {
                continue;
            }
            for (size_t index = lean_copydl ? lean_first_index("NWIIU_SetLatteBlendTarget") : 0;
                 index < display_list_handler_names_.size(); ++index) {
                if (display_list_handler_names_[index] != "NWIIU_SetLatteBlendTarget") {
                    continue;
                }
                CPUContext issue = cpu;
                issue.gpr[3] = target;
                issue.gpr[4] = decoded.reg(0x1E0 + target);
                if (!record_display_list_command(
                        static_cast<uint32_t>(index + 1), issue)) {
                    display_list_handlers_[index](issue, memory_);
                }
                break;
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_ALPHA_TEST") != nullptr &&
            (decoded.has(0x104) || decoded.has(0x10E))) {
            for (size_t index = lean_copydl ? lean_first_index("NWIIU_SetLatteAlphaTest") : 0;
                 index < display_list_handler_names_.size(); ++index) {
                if (display_list_handler_names_[index] != "NWIIU_SetLatteAlphaTest") {
                    continue;
                }
                CPUContext issue = cpu;
                issue.gpr[3] = decoded.reg(0x104);
                issue.gpr[4] = decoded.reg(0x10E);
                issue.gpr[5] = (decoded.has(0x104) ? 1u : 0u) |
                               (decoded.has(0x10E) ? 2u : 0u);
                if (!record_display_list_command(
                        static_cast<uint32_t>(index + 1), issue)) {
                    display_list_handlers_[index](issue, memory_);
                }
                break;
            }
        }
        // Private guest region for the synthesised objects.
        constexpr uint32_t kBase = 0x60000000, kSize = 0x1000000;
        uint32_t& next = g_synth.next;
        auto& cache = g_synth.cache;
        // pmspeed2 NWIIU_SYNTH_FAST=1: front cache keyed by a word-wise hash of
        // the words + raw program bytes (before the extent scan), so a repeated
        // shader skips the byte-wise FNV and latte_program_extent.
        static const bool synth_fast =
            NWII_CACHED_GETENV("NWIIU_SYNTH_FAST") != nullptr;
        auto& fast_cache = g_synth.fast_cache;
        try {
            memory_.validate_range(kBase, kSize, 0, MemoryAccess::write);
        } catch (const GuestFault&) {
            memory_.map(kBase, kSize, {true, true, false});
        }
        // The game rewrites its dynamic shader program buffers after the draw
        // is queued, so snapshot the program bytes into the private region
        // (words[size_word] = size bytes, words[ptr_word] = program address).
        // Bumped whenever the private region wraps and the caches above are
        // cleared (gx2lean copydl entries from before are then stale).
        uint64_t& synth_generation = g_synth.generation;
        const auto synth_inner = [&](std::vector<uint32_t> words, uint32_t size_word,
                                     uint32_t ptr_word) {
            const uint32_t prog = words[ptr_word];
            uint32_t size = std::min<uint32_t>(words[size_word], pm4::kMaxProgramBytes);
            std::vector<uint8_t> code(size);
            uint64_t fast_key = 0;
            if (size != 0) {
                memory_.read_bytes(prog, code, cpu.pc);
                if (synth_fast) {
                    fast_key = 0x9E3779B97F4A7C15ull ^ size;
                    for (uint32_t i = 0; i < words.size(); ++i) {
                        if (i != ptr_word) {
                            fast_key = (fast_key ^ words[i]) * 0x100000001B3ull;
                            fast_key ^= fast_key >> 29;
                        }
                    }
                    const uint8_t* cp = code.data();
                    size_t n = code.size();
                    for (; n >= 8; n -= 8, cp += 8) {
                        uint64_t w;
                        std::memcpy(&w, cp, 8);
                        fast_key = (fast_key ^ w) * 0x9FB21C651E98DF25ull;
                        fast_key ^= fast_key >> 32;
                    }
                    uint64_t tail = 0;
                    std::memcpy(&tail, cp, n);
                    fast_key = (fast_key ^ tail) * 0x9FB21C651E98DF25ull;
                    fast_key ^= fast_key >> 32;
                    if (const auto hit = fast_cache.find(fast_key);
                        hit != fast_cache.end()) {
                        return hit->second;
                    }
                }
                // SQ_PGM_SIZE can omit trailing fetch clauses (NW4F shaders):
                // extend to what the control flow references.
                const uint32_t extent = static_cast<uint32_t>(
                    std::min<size_t>(latte_program_extent(code), pm4::kMaxProgramBytes));
                if (extent > size) {
                    size = extent;
                    code.assign(size, 0);
                    memory_.read_bytes(prog, code, cpu.pc);
                    words[size_word] = size;
                }
            }
            uint64_t h = 1469598103934665603ull;
            for (uint32_t i = 0; i < words.size(); ++i) {
                if (i != ptr_word) h = (h ^ words[i]) * 1099511628211ull;
            }
            for (const uint8_t v : code) {
                h = (h ^ v) * 1099511628211ull;
            }
            const auto f = cache.find(h);
            if (f != cache.end()) {
                if (synth_fast && fast_key != 0) {
                    fast_cache[fast_key] = f->second;
                }
                return f->second;
            }
            const uint32_t span = 0x200 + ((size + 15) & ~15u);
            if (next + span > kSize) {
                next = 0;
                cache.clear();
                fast_cache.clear();
                ++synth_generation;
            }
            const uint32_t addr = kBase + next;
            next += span;
            words[ptr_word] = addr + 0x200;
            for (uint32_t i = 0; i < 0x200; i += 4) {
                memory_.write32(addr + i, i / 4 < words.size() ? words[i / 4] : 0,
                                cpu.pc);
            }
            if (size != 0) {
                memory_.write_bytes(addr + 0x200, code, cpu.pc);
            }
            cache[h] = addr;
            if (synth_fast && fast_key != 0) {
                fast_cache[fast_key] = addr;
            }
            return addr;
        };
        // gx2lean copydl: in front of the SYNTH_FAST path. The fast path
        // copies the program bytes and hashes them on every call; this keeps
        // the bytes of each (words, program address, size) seen and compares
        // them with guest memory in place. Equal words + equal program bytes
        // = the object the fast path returns for them (same region
        // generation); anything else falls through to synth_inner.
        struct LeanSynth {
            std::vector<uint32_t> words;  // ptr word zeroed
            uint32_t prog{}, size{}, ptr_word{}, size_word{};
            std::vector<uint8_t> code;
            uint32_t addr{};
        };
        static std::unordered_map<uint64_t, std::vector<LeanSynth>> lean_synth;
        static uint64_t lean_synth_generation = 0;
        const auto synth = [&](std::vector<uint32_t> words, uint32_t size_word,
                               uint32_t ptr_word) -> uint32_t {
            const uint32_t prog = words[ptr_word];
            const uint32_t size =
                std::min<uint32_t>(words[size_word], pm4::kMaxProgramBytes);
            if (!(lean_copydl && synth_fast && size != 0)) {
                return synth_inner(std::move(words), size_word, ptr_word);
            }
            if (lean_synth_generation != synth_generation) {
                lean_synth.clear();
                lean_synth_generation = synth_generation;
            }
            std::vector<uint32_t> masked = words;
            masked[ptr_word] = 0;
            uint64_t key = 0x9E3779B97F4A7C15ull ^ size ^ (uint64_t{prog} << 32) ^
                           (uint64_t{ptr_word} << 20) ^ (uint64_t{size_word} << 26);
            for (const uint32_t w : masked) key = (key ^ w) * 0x100000001B3ull;
            auto& bucket = lean_synth[key];
            for (const auto& e : bucket) {
                if (e.prog != prog || e.size != size || e.ptr_word != ptr_word ||
                    e.size_word != size_word || e.words != masked) continue;
                size_t offset = 0;
                bool equal = true;
                const bool visited = memory_.visit_bytes(
                    prog, size, cpu.pc, [&](const uint8_t* p, size_t n) {
                        if (equal && std::memcmp(p, e.code.data() + offset, n) != 0)
                            equal = false;
                        offset += n;
                    });
                if (visited && equal && offset == size) return e.addr;
            }
            LeanSynth entry{masked, prog, size, ptr_word, size_word,
                            std::vector<uint8_t>(size), 0};
            memory_.read_bytes(prog, entry.code, cpu.pc);
            entry.addr = synth_inner(std::move(words), size_word, ptr_word);
            if (lean_synth_generation != synth_generation) {
                // the region wrapped inside synth_inner: older entries are stale
                lean_synth.clear();
                lean_synth_generation = synth_generation;
            }
            auto& slot = lean_synth[key];
            // a program buffer the game rewrites keeps a few recent versions
            if (slot.size() >= 8) slot.erase(slot.begin());
            slot.push_back(std::move(entry));
            if (lean_synth.size() > 8192) lean_synth.clear();
            return slot.back().addr;
        };
        const auto issue_shader = [&](const char* wanted, uint32_t object) {
            for (size_t index = lean_copydl ? lean_first_index(wanted) : 0;
                 index < display_list_handler_names_.size(); ++index) {
                if (display_list_handler_names_[index] != wanted) {
                    continue;
                }
                CPUContext issue = cpu;
                issue.gpr[3] = object;
                if (trace) {
                    std::fprintf(stderr, "PM4-ISSUE %s obj=%08X dl=%08X\n",
                                 wanted, object, list);
                }
                if (!record_display_list_command(
                        static_cast<uint32_t>(index + 1), issue)) {
                    display_list_handlers_[index](issue, memory_);
                }
                return true;
            }
            return false;
        };
        bool any = false;
        // macyoshi-gs NWIIU_GS_EMU: a GS-mode list (SQ_PGM_START_GS) binds a synthesised GX2GeometryShader and its
        // VS block is the copy shader (not a vertex shader); an ES block (SQ_PGM_START_ES) is the vertex shader;
        // a plain VS block unbinds the GS. Word off: unchanged.
        bool gs_list = false;
        if (gsemu::enabled()) {
            gs_list = decoded.has(0x21B);
            const auto issue_marked = [&](const char* wanted, uint32_t object) {
                for (size_t index = lean_copydl ? lean_first_index(wanted) : 0;
                     index < display_list_handler_names_.size(); ++index) {
                    if (display_list_handler_names_[index] != wanted) continue;
                    CPUContext issue = cpu;
                    issue.gpr[3] = object;
                    issue.gpr[4] = gsemu::kPm4BindMarker;
                    if (!record_display_list_command(static_cast<uint32_t>(index + 1), issue)) {
                        display_list_handlers_[index](issue, memory_);
                    }
                    return true;
                }
                return false;
            };
            // A plain VS list unbinds only once a GS list was seen: titles (and levels before one) without
            // GS lists record no extra command.
            static std::atomic<bool> gs_seen{false};
            if (gs_list) {
                if (const auto gs = pm4::synth_geometry(decoded)) {
                    gs_seen.store(true, std::memory_order_relaxed);
                    any |= issue_marked("GX2SetGeometryShader", synth(gs->words, gs->size_word, gs->ptr_word));
                }
            } else if (decoded.has(0x216) && gs_seen.load(std::memory_order_relaxed)) {
                any |= issue_marked("GX2SetGeometryShader", 0);
            }
            if (const auto es = pm4::synth_es(decoded)) {  // SQ_PGM_START_ES block: the vertex shader (keeps the GS)
                any |= issue_marked("GX2SetVertexShader", synth(es->words, es->size_word, es->ptr_word));
            }
        }
        const auto vs_local = plan || gs_list ? std::nullopt : pm4::synth_vertex(decoded);
        if (const auto& vs = gs_list ? vs_local : plan ? plan->vs : vs_local) {  // SQ_PGM_START_VS block
            any |= issue_shader("GX2SetVertexShader",
                                synth(vs->words, vs->size_word, vs->ptr_word));
        }
        const auto ps_local = plan ? std::nullopt : pm4::synth_pixel(decoded);
        if (const auto& ps = plan ? plan->ps : ps_local) {  // SQ_PGM_START_PS block
            const auto& w = ps->words;
            if (trace) {
                std::fprintf(stderr, "PM4-PS list=%08X prog=%08X size=%X res0=%X ps_in=%X/%X nin=%u prog:",
                             list, w[0xA8 / 4], w[0xA4 / 4], w[0], w[2], w[3], w[4]);
                for (uint32_t o = 0; o < std::min<uint32_t>(w[0xA4 / 4], 0x200); o += 4) {
                    std::fprintf(stderr, " %08X", memory_.read32(w[0xA8 / 4] + o, cpu.pc));
                }
                std::fputc('\n', stderr);
            }
            any |= issue_shader("GX2SetPixelShader",
                                synth(ps->words, ps->size_word, ps->ptr_word));
        }
        const auto fs_local = plan ? std::nullopt : pm4::synth_fetch(decoded);
        if (const auto& fs = plan ? plan->fs : fs_local) {  // SQ_PGM_START_FS block
            any |= issue_shader("GX2SetFetchShader",
                                synth(fs->words, fs->size_word, fs->ptr_word));
        }
        if (trace) {
            std::fprintf(stderr, "PM4-DL list=%08X bytes=%u regs=%zu bad=%d\n",
                         list, bytes, ctx.size(), bad);
        }
        return any;
    };
    const auto call_display_list = [this, apply_patched_shader_list](CPUContext& cpu, GuestMemory&) {
        const framephases::HleScope fp_scope(framephases::Hle::dl);  // nxcore2free
        memory_.validate_range(cpu.gpr[3], cpu.gpr[4], cpu.pc,
                               MemoryAccess::read);
        // Never cache misses. A patched list may change the recording table,
        // so replay resolves a miss again after applying patches.
        auto* list = find_list(cpu.gpr[3]);
        // nxL3 NWIIU_GX2_GATE=draw: this call may hold only the GX2 lock. A list with commands
        // outside the own/draw tier (or none recorded: the PM4 path) trades up to the big gate
        // before anything is touched; the table is read again afterwards.
        if (gx2gate::seg_active() != 0 && gx2gate::seg_can()) {
            // fableF2 NWIIU_GX2_SEG: no whole-list trade-up; the replay takes the big gate per run. A call with
            // no recording (PM4 path: shared cache + allocator) takes it for the call; after a window the
            // table is read again.
            if (list == nullptr) {
                const gx2gate::SegHook hook{this, &Gx2Runtime::seg_hook_before, &Gx2Runtime::seg_hook_after};
                const int r = gx2gate::seg_need_big(gx2gate::seg_active() == 2 ? &hook : nullptr);
                if (r > 0) {
                    ++seg_stats_.runs;
                    ++seg_stats_.trades;
                    ++(r == 1 ? seg_stats_.trade_try : seg_stats_.trade_window);
                    if (r == 2) {
                        ++seg_stats_.windows;
                        list = find_list(cpu.gpr[3]);
                    }
                }
            }
        } else if (gx2gate::word_level() >= 2) {
            if (list != nullptr && !list->gate_checked) {
                list->gate_big = list_needs_big_gate(list->commands);
                list->gate_checked = true;
            }
            if ((list == nullptr || list->gate_big) && gx2gate::escalate_to_big()) {
                ++dl_memo_stats_.gate_escalations;
                list = find_list(cpu.gpr[3]);
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_DL_TRACE") != nullptr) {
            std::fprintf(stderr, "DLCALL address=%08X size=%u recorded=%u lr=%08X w0=%08X w1=%08X\n",
                         cpu.gpr[3], cpu.gpr[4], list != nullptr ? 1u : 0u, cpu.lr,
                         cpu.gpr[4] >= 8 ? memory_.read32(cpu.gpr[3], cpu.pc) : 0u,
                         cpu.gpr[4] >= 8 ? memory_.read32(cpu.gpr[3] + 4, cpu.pc) : 0u);
        }
        if (!list) {
            CPUContext issue = cpu;
            apply_patched_shader_list(issue);
        }
        ++stat_display_list_calls_;
        benchcnt::dl_calls.fetch_add(1, std::memory_order_relaxed);
        replay_display_list(cpu.gpr[3], cpu.gpr[4], cpu.pc, list);
        return HleAction::return_to_lr;
    };
    runtime.register_handler("gx2", "GX2CallDisplayList", call_display_list);
    runtime.register_handler("gx2", "GX2DirectCallDisplayList",
                             call_display_list);
    runtime.register_handler(
        "gx2", "GX2CopyDisplayList",
        [this, apply_patched_shader_list](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[3], cpu.gpr[4], cpu.pc,
                                   MemoryAccess::read);
            // NWIIU_DL_COPY_REPLAY=1: GX2CopyDisplayList copies the list's
            // commands into the current command stream (Cemu GX2_Command.cpp),
            // so a list we recorded from GX2 calls runs like GX2CallDisplayList.
            static const bool copy_replay = [] {
                const char* v = NWII_CACHED_GETENV("NWIIU_DL_COPY_REPLAY");
                return v != nullptr && v[0] == '1';
            }();
            // nxgx2cap NWIIU_NX_GX2_OFFGATE: this call may hold only the GX2 lock (gx2_gate.h). Appending a
            // recorded list into this core's recording needs nothing else; the PM4 patch needs the big gate
            // only when the buffer decodes to something (pure decode first), the copy-replay always.
            bool patch = true;
            if (gx2gate::offgate_active()) {
                const bool append = copy_replay && current_display_list().active &&
                                    find_list(cpu.gpr[3]) != nullptr;
                bool trade = !append;
                const int pm4 = append ? pm4_copy_would_issue(cpu.gpr[3], cpu.gpr[4], cpu.pc) : 2;
                if (append && pm4 == 2) {
                    trade = true;
                    gx2gate::note_offgate_pm4();
                }
                if (trade && gx2gate::escalate_to_big()) gx2gate::note_offgate_trade();
                // pm4 0: the decode found nothing to issue, so apply_patched_shader_list would return before any
                // effect; the append below runs on the GX2 lock alone. 1: only its hint counter (no gate needed).
                patch = trade || pm4 == 1;
                if (gx2gate::offgate_skip_pm4_for_test().load(std::memory_order_relaxed)) patch = false;
            }
            if (patch) {
                CPUContext issue = cpu;
                apply_patched_shader_list(issue);
            }
            auto* list = copy_replay ? find_list(cpu.gpr[3]) : nullptr;
            if (NWII_CACHED_GETENV("NWIIU_DL_TRACE") != nullptr) {
                std::fprintf(stderr, "DLCOPY address=%08X size=%u recorded=%u recording=%u\n",
                             cpu.gpr[3], cpu.gpr[4], list != nullptr ? 1u : 0u,
                             current_display_list().active ? 1u : 0u);
            }
            if (list != nullptr) {
                auto& recording = current_display_list();
                if (recording.active) {
                    // Copy into the list being recorded: its commands become
                    // part of that list (snapshot now; the source buffer is
                    // often scratch that is re-recorded right after).
                    const uint32_t core =
                        machine_ == nullptr ? 0 : machine_->current_core_id();
                    auto& commands = recording_display_lists_[core];
                    stage_flush(core);  // nxstage: staged records first (order)
                    // nxrecalloc: the copied payloads come from this core's arena (word on).
                    const recarena::Hot hot_probe;
                    const recarena::Scope arena_scope(core);
                    commands.insert(commands.end(), list->commands.begin(),
                                    list->commands.end());
                    // nxstage: merged recordings hold fewer commands than tokens; the list's own size is the
                    // guest-visible one (equal to commands * token without merges)
                    recording.size += stage_mode_ == gx2stage::Mode::on ? list->size
                        : static_cast<uint32_t>(list->commands.size() * kDisplayListCommandTokenSize);
                    stage_mark(core);
                } else {
                    ++stat_display_list_calls_;
                    benchcnt::dl_calls.fetch_add(1, std::memory_order_relaxed);
                    replay_display_list(cpu.gpr[3], cpu.gpr[4], cpu.pc, list);
                }
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2BeginDisplayListEx",
        [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[4] > 0x10000000u) {
                std::fprintf(stderr,
                             "INVALIDDL address=%08X size=%08X lr=%08X\n",
                             cpu.gpr[3], cpu.gpr[4], cpu.lr);
            }
            memory_.validate_range(cpu.gpr[3], cpu.gpr[4], cpu.pc,
                                   MemoryAccess::write);
            auto& display_list = current_display_list();
            const uint32_t core =
                machine_ == nullptr ? 0 : machine_->current_core_id();
            if (!display_list.active && machine_ != nullptr) {
                machine_->pin_current_core();
            }
            auto& commands = recording_display_lists_[core];
            stage_flush(core);  // nxstage: the outer recording's staged records go with it
            if (display_list.active) {
                if (display_list.depth == display_list.stack.size()) {
                    throw GuestFault("GX2 display list nesting too deep",
                                     cpu.gpr[3], cpu.gpr[4], cpu.pc,
                                     MemoryAccess::write);
                }
                if (recarena::active() != 0) {
                    // nxrecalloc: keep both buffers' capacity (the slot holds an emptied one from the last End)
                    recording_display_list_stack_[core][display_list.depth].swap(commands);
                } else {
                    recording_display_list_stack_[core][display_list.depth] =
                        std::move(commands);
                }
                display_list.stack[display_list.depth++] = {
                    display_list.address,
                    display_list.capacity,
                    display_list.size,
                    display_list.profiling};
            }
            commands.clear();
            stage_mark(core);
            display_list.active = true;
            display_list.address = cpu.gpr[3];
            display_list.capacity = cpu.gpr[4];
            display_list.size = 0;
            display_list.profiling = cpu.gpr[5] != 0;
            if (cpu.gpr[4] == 0x1000u &&
                NWII_CACHED_GETENV("NWIIU_DL_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "DL_BEGIN address=%08X capacity=%08X "
                             "core=%u pc=%08X lr=%08X\n",
                             cpu.gpr[3], cpu.gpr[4], core, cpu.pc, cpu.lr);
            }
            if (NWII_CACHED_GETENV("NWIIU_DL_TRACE") != nullptr) {
                std::fprintf(stderr, "DLBEGIN address=%08X capacity=%u\n",
                             cpu.gpr[3], cpu.gpr[4]);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetCurrentDisplayList",
        [this](CPUContext& cpu, GuestMemory&) {
            if (NWII_CACHED_GETENV("NWIIU_DL_NAMES") != nullptr) {
                std::fprintf(stderr, "DLGETCUR lr=%08X\n", cpu.lr);
            }
            auto& display_list = current_display_list();
            if (!display_list.active) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            const uint32_t out_address = cpu.gpr[3];
            const uint32_t out_capacity = cpu.gpr[4];
            if (out_address != 0) {
                memory_.validate_range(out_address, 4, cpu.pc,
                                       MemoryAccess::write);
            }
            if (out_capacity != 0) {
                memory_.validate_range(out_capacity, 4, cpu.pc,
                                       MemoryAccess::write);
            }
            if (out_address != 0) {
                write_be32(memory_, out_address, display_list.address, cpu.pc);
            }
            if (out_capacity != 0) {
                write_be32(memory_, out_capacity, display_list.capacity,
                           cpu.pc);
            }
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetDisplayListWriteStatus",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = current_display_list().active ? 1 : 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2EndDisplayList",
        [this](CPUContext& cpu, GuestMemory&) {
            const recarena::Hot hot_probe;  // nxrecalloc test probe
            auto& display_list = current_display_list();
            const uint32_t size = display_list.size;
            flightrec::rec_verbose(flightrec::EvDlRecord, display_list.address, size,
                           display_list.capacity);
            if (display_list.capacity == 0x1000u &&
                NWII_CACHED_GETENV("NWIIU_DL_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "DL_END address=%08X capacity=%08X used=%08X "
                             "core=%u pc=%08X lr=%08X\n",
                             display_list.address, display_list.capacity,
                             size,
                             machine_ == nullptr ? 0 : machine_->current_core_id(),
                             cpu.pc, cpu.lr);
            }
            if (size > 0x100000u &&
                NWII_CACHED_GETENV("NWIIU_POOL_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "LARGEDL address=%08X capacity=%08X size=%08X\n",
                             display_list.address, display_list.capacity,
                             size);
            }
            const uint32_t core =
                machine_ == nullptr ? 0 : machine_->current_core_id();
            auto& commands = recording_display_lists_[core];
            stage_flush(core);  // nxstage: hand-off of the staged records
            uint64_t payload_size = 0;
            uint64_t indexless_payload_size = 0;
            uint32_t max_index_size = 0;
            const bool lean_end = gx2lean::on(gx2lean::kRecord);
            for (const auto& command : commands) {
                if (!command.data.empty()) {
                    payload_size = (payload_size + 15) & ~uint64_t{15};
                    payload_size += command.data.size();
                    if (lean_end ? display_list_payload_arg_[command.command - 1] ==
                                       PayloadArg::indices_r6
                                 : indexed_draw_command(display_list_handler_names_[command.command - 1])) {
                        max_index_size = std::max(max_index_size,
                            static_cast<uint32_t>(command.data.size()));
                    } else {
                        indexless_payload_size =
                            (indexless_payload_size + 15) & ~uint64_t{15};
                        indexless_payload_size += command.data.size();
                    }
                }
            }
            if (payload_size > kDisplayListReplayScratchSize - 0x1000) {
                throw GuestFault("GX2 display list payload is too large",
                                 kDisplayListReplayScratch + 0x1000,
                                 payload_size, cpu.pc, MemoryAccess::write);
            }
            // Recorded bytes already live in commands. Reserve guest replay
            // storage only when called: scene preparation records many lists
            // which may never be submitted.
            std::vector<RecordedDisplayListCommand> finished;
            if (recarena::active() != 0) {
                rec_end_swap(commands, finished);  // nxrecalloc: no heap call
            } else if (lean_end) {
                // Keep the recording buffer's capacity for the next list.
                finished.reserve(commands.size());
                std::move(commands.begin(), commands.end(),
                          std::back_inserter(finished));
                commands.clear();
            } else {
                finished = std::move(commands);
            }
            auto& entry = rec_list_entry(display_list.address);  // nxrecalloc: pooled node (word on)
            // fableF2 SEG: a replay that walks this entry (a segmented replay in a window) keeps the old
            // commands and run table alive; seg_gen tells it the recording was replaced.
            const uint64_t seg_gen = entry.seg_gen + 1;
            const uint64_t pkt_site = pkt_stable_site_ ? entry.pkt_site : 0;  // nxpktcache: kept over the re-record
            pkt_site_kept_rec_ += pkt_site != 0;
            ++pkt_rec_new_;
            if (!seg_pin_disabled_for_test().load(std::memory_order_relaxed) &&
                std::find(active_replay_lists_.begin(), active_replay_lists_.end(), display_list.address) !=
                    active_replay_lists_.end())
                dl_seg_graveyard_.push_back({std::move(entry.commands), std::move(entry.seg_run)});
            else if (recarena::active() != 0)
                rec_recycle(std::move(entry.commands));  // nxrecalloc: emptied, capacity kept
            entry = {size, display_list.capacity, entry.replay_address,
                     entry.replay_capacity, std::move(finished)};
            entry.seg_gen = seg_gen;
            entry.pkt_site = pkt_site;
            mark_list_pages(display_list.address, size);  // nxmemfree
            entry.payload_size = static_cast<uint32_t>(payload_size);
            entry.indexless_payload_size = static_cast<uint32_t>(indexless_payload_size);
            entry.max_index_size = max_index_size;
            // Both paths reuse the old guest block. Defer the fence until
            // the first replay that can overwrite bytes still in flight.
            if (render_live_ && entry.replay_capacity != 0)
                entry.live_barrier = live_ticket_();
            entry.last_used = state_.swap_count;
            entry.recorded_swap = state_.swap_count;
            if (recarena::active() != 0) rec_age_stored(display_list.address, entry);  // nxrecarena2
            dl_page_sync(display_list.address);
            ++stat_lists_recorded_;
            retire_stale_display_lists();
            if (NWII_CACHED_GETENV("NWIIU_DL_ARENA_STATS") != nullptr) {
                static uint64_t last_report = std::numeric_limits<uint64_t>::max();
                if (last_report == std::numeric_limits<uint64_t>::max() ||
                    state_.swap_count - last_report >= 300) {
                    last_report = state_.swap_count;
                    uint64_t live = 0, payload = 0, free = 0;
                    uint32_t largest = 0;
                    for (const auto& [address, list] : recorded_display_lists_) {
                        (void)address;
                        live += list.replay_capacity;
                        for (const auto& command : list.commands) {
                            if (!command.data.empty()) {
                                payload = (payload + 15) & ~uint64_t{15};
                                payload += command.data.size();
                            }
                        }
                    }
                    arena_for_each_free([&](uint32_t bytes, uint32_t) {
                        free += bytes;
                        largest = std::max(largest, bytes);
                    });
                    std::fprintf(stderr,
                        "DL-ARENA swap=%llu cursor=%u lists=%zu live=%llu "
                        "payload=%llu free=%llu largest=%u\n",
                        static_cast<unsigned long long>(state_.swap_count),
                        replay_data_cursor_, recorded_display_lists_.size(),
                        static_cast<unsigned long long>(live),
                        static_cast<unsigned long long>(payload),
                        static_cast<unsigned long long>(free), largest);
                }
            }
            if (NWII_CACHED_GETENV("NWIIU_DL_TRACE") != nullptr) {
                std::fprintf(stderr, "DLEND size=%u\n", size);
            }
            if (display_list.depth != 0) {
                const auto outer = display_list.stack[--display_list.depth];
                if (recarena::active() != 0) {
                    commands.clear();
                    commands.swap(recording_display_list_stack_[core][display_list.depth]);
                } else {
                    commands = std::move(
                        recording_display_list_stack_[core][display_list.depth]);
                }
                display_list.address = outer.address;
                display_list.capacity = outer.capacity;
                display_list.size = outer.size;
                display_list.profiling = outer.profiling;
                stage_mark(core);
            } else {
                display_list.active = false;
                display_list.address = 0;
                display_list.capacity = 0;
                display_list.size = 0;
                display_list.profiling = false;
                commands.clear();
                stage_mark(core);
                if (machine_ != nullptr) {
                    // nxgx2cap OFFGATE: entered on the GX2 lock alone; the table work is done, the unpin
                    // (scheduler state) takes the big gate (GX2 lock released first; no-op trade otherwise).
                    if (gx2gate::offgate_active() && gx2gate::escalate_to_big()) gx2gate::note_offgate_trade();
                    machine_->unpin_current_core();
                }
            }
            cpu.gpr[3] = size;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetVertexShader",
        [this](CPUContext& cpu, GuestMemory&) {
            bind_shader(memory_, cpu.gpr[3], 0x134, cpu.pc,
                        state_.vertex_shader_address);
            // macyoshi-gs: a vertex shader bound other than as a PM4 list's ES ends a PM4-bound GS
            if (state_.geometry_pm4 != 0 && cpu.gpr[4] != gsemu::kPm4BindMarker) {
                state_.geometry_shader_address = 0;
                state_.geometry_pm4 = 0;
            }
            if (NWII_CACHED_GETENV("NWIIU_SHADER_SET_TRACE") != nullptr) std::fprintf(stderr, "SHSET VS=%08X draws=%llu pc=%08X lr=%08X\n", cpu.gpr[3], static_cast<unsigned long long>(state_.draw_count), cpu.pc, cpu.lr);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPixelShader",
        [this](CPUContext& cpu, GuestMemory&) {
            bind_shader(memory_, cpu.gpr[3], 0xE8, cpu.pc,
                        state_.pixel_shader_address);
            if (alpha_log_window(state_.draw_count))
                std::fprintf(stderr, "ALPHA-PS PS=%08X at_valid=%d en=%u func=%u draws=%llu\n", cpu.gpr[3],
                             state_.alpha_test.valid ? 1 : 0, state_.alpha_test.args[0],
                             state_.alpha_test.args[1], static_cast<unsigned long long>(state_.draw_count));
            if (NWII_CACHED_GETENV("NWIIU_SHADER_SET_TRACE") != nullptr) std::fprintf(stderr, "SHSET PS=%08X draws=%llu pc=%08X lr=%08X\n", cpu.gpr[3], static_cast<unsigned long long>(state_.draw_count), cpu.pc, cpu.lr);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetFetchShader",
        [this](CPUContext& cpu, GuestMemory&) {
            bind_shader(memory_, cpu.gpr[3], 0x20, cpu.pc,
                        state_.fetch_shader_address);
            if (NWII_CACHED_GETENV("NWIIU_SHADER_SET_TRACE") != nullptr) std::fprintf(stderr, "SHSET FS=%08X draws=%llu pc=%08X lr=%08X\n", cpu.gpr[3], static_cast<unsigned long long>(state_.draw_count), cpu.pc, cpu.lr);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPixelSampler",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t id = cpu.gpr[4];
            if (id >= state_.pixel_sampler_addresses.size()) {
                throw GuestFault("invalid GX2 pixel sampler id", id, 4,
                                 cpu.pc, MemoryAccess::read);
            }
            memory_.validate_range(cpu.gpr[3], 0x0C, cpu.pc,
                                   MemoryAccess::read);
            // zgfx3 NWIIU_SAMPLER_VALUE: bind the words of call time (the
            // hardware call writes the sampler registers at once)
            const bool by_value = sampler_value_enabled();
            if (!by_value && !sampler_value_log_enabled()) {
                state_.pixel_sampler_addresses[id] = cpu.gpr[3];
                return HleAction::return_to_lr;
            }
            if (by_value && !sampler_value_mapped_) {
                try {
                    memory_.validate_range(kSamplerValueBase, kSamplerValueSize, 0,
                                           MemoryAccess::write);
                } catch (const GuestFault&) {
                    memory_.map(kSamplerValueBase, kSamplerValueSize, {true, true, false});
                }
                sampler_value_mapped_ = true;
            }
            const auto read_words = [this, pc = cpu.pc](uint32_t at) {
                SamplerWords w{};
                for (uint32_t k = 0; k < kSamplerValueWords; ++k)
                    w[k] = memory_.read32(at + 4 * k, pc);
                return w;
            };
            const auto write_words = [this, pc = cpu.pc](uint32_t at, const SamplerWords& w) {
                for (uint32_t k = 0; k < kSamplerValueWords; ++k)
                    memory_.write32(at + 4 * k, w[k], pc);
            };
            state_.pixel_sampler_addresses[id] = sampler_value_bind(
                by_value, sampler_value_, id, state_.pixel_sampler_addresses[id], cpu.gpr[3],
                read_words(cpu.gpr[3]), read_words, write_words);
            return HleAction::return_to_lr;
        });
    // macyoshi-sponge NWIIU_VS_SAMPLER (gx2_vs_sampler.h): the vertex-stage
    // sampler struct (r3) for slot r4. Gate off: a no-op as before.
    runtime.register_handler(
        "gx2", "GX2SetVertexSampler",
        [this](CPUContext& cpu, GuestMemory&) {
            if (!vs_sampler_enabled()) return HleAction::return_to_lr;
            const uint32_t id = cpu.gpr[4];
            if (id >= state_.vertex_sampler_addresses.size()) {
                throw GuestFault("invalid GX2 vertex sampler id", id, 4,
                                 cpu.pc, MemoryAccess::read);
            }
            memory_.validate_range(cpu.gpr[3], 0x0C, cpu.pc,
                                   MemoryAccess::read);
            state_.vertex_sampler_addresses[id] = cpu.gpr[3];
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CalcColorBufferAuxInfo",
        [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[3], kColorBufferSize, cpu.pc,
                                   MemoryAccess::write);
            write_be32(memory_, cpu.gpr[3] + 0x84, 0x800, cpu.pc);
            if (cpu.gpr[4] != 0) {
                write_be32(memory_, cpu.gpr[4], 0x800, cpu.pc);
            }
            if (cpu.gpr[5] != 0) {
                write_be32(memory_, cpu.gpr[5], 0x800, cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CalcDepthBufferHiZInfo",
        [this](CPUContext& cpu, GuestMemory&) {
            calc_depth_buffer_hiz_info(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CalcSurfaceSizeAndAlignment",
        [this](CPUContext& cpu, GuestMemory&) {
            calc_surface_size_and_alignment(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetSurfaceSwizzle",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t address = cpu.gpr[3] + 0x34;
            memory_.validate_range(address, 4, cpu.pc, MemoryAccess::write);
            const uint32_t value =
                (read_be32(memory_, address, cpu.pc) & 0xFFFF00FF) |
                (cpu.gpr[4] << 8);
            write_be32(memory_, address, value, cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CopySurface", [this](CPUContext& cpu, GuestMemory&) {
            // When called from a display list this must run in replay order,
            // after the draws whose output the copy is meant to consume.
            // GPU-resident source: the renderer copies on the GPU and the
            // guest-memory copy (8-10 ms/swap in Color Splash) is skipped.
            // color[] = srcMip, srcSlice, dstMip, dstSlice (wwhd4: traces)
            if (surface_op({Gx2SurfaceOp::Kind::copy, cpu.gpr[3], cpu.gpr[6],
                            0,
                            cpu.gpr[4] | cpu.gpr[5] | cpu.gpr[7] |
                                cpu.gpr[8],
                            {cpu.gpr[4], cpu.gpr[5], cpu.gpr[7], cpu.gpr[8]},
                            cpu.pc})) {
                return HleAction::return_to_lr;
            }
            flush_lazy_scan_all();
            copy_surface(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2ConvertDepthBufferToTextureSurface",
        [this](CPUContext& cpu, GuestMemory&) {
            // pmfix NWIIU_DEPTH_COPY: GPU-resident depth -> texture surface
            // copy (the post effects sample the copy), guest RAM copy skipped.
            if (surface_op({Gx2SurfaceOp::Kind::copy_depth, cpu.gpr[3],
                            cpu.gpr[4], 0, cpu.gpr[5] | cpu.gpr[6],
                            {0, 0, cpu.gpr[5], cpu.gpr[6]}, cpu.pc})) {
                return HleAction::return_to_lr;
            }
            flush_lazy_scan_all();
            convert_depth_buffer_to_texture_surface(memory_, cpu);
            return HleAction::return_to_lr;
        });
    for (const char* symbol :
         {"GX2ExpandAAColorBuffer", "GX2ExpandColorBuffer",
          "GX2ExpandDepthBuffer",
          "GX2InitHiStencilInfoRegs"}) {
        runtime.register_handler(
            "gx2", symbol,
            [](CPUContext&, GuestMemory&) {
                return HleAction::return_to_lr;
            });
    }
    runtime.register_handler(
        "gx2", "GX2InitDepthBufferHiZEnable",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t info = cpu.gpr[3] + 0x98;
            memory_.validate_range(info, 4, cpu.pc, MemoryAccess::write);
            uint32_t value = read_be32(memory_, info, cpu.pc);
            value = cpu.gpr[4] != 0 ? value | (1u << 25)
                                    : value & ~(1u << 25);
            write_be32(memory_, info, value, cpu.pc);
            return HleAction::return_to_lr;
        });
    const auto shader_gprs = [this](CPUContext& cpu, GuestMemory&) {
        cpu.gpr[3] = read_be32(memory_, cpu.gpr[3], cpu.pc) & 0xFFu;
        return HleAction::return_to_lr;
    };
    for (const char* symbol : std::array{
             "GX2GetPixelShaderGPRs", "GX2GetVertexShaderGPRs",
             "GX2GetGeometryShaderGPRs"}) {
        runtime.register_handler("gx2", symbol, shader_gprs);
    }
    const auto shader_stack_entries = [this](CPUContext& cpu, GuestMemory&) {
        cpu.gpr[3] =
            (read_be32(memory_, cpu.gpr[3], cpu.pc) >> 8) & 0xFFu;
        return HleAction::return_to_lr;
    };
    for (const char* symbol : std::array{
             "GX2GetPixelShaderStackEntries",
             "GX2GetVertexShaderStackEntries",
             "GX2GetGeometryShaderStackEntries"}) {
        runtime.register_handler("gx2", symbol, shader_stack_entries);
    }
    runtime.register_handler(
        "gx2", "GX2InitTextureRegs",
        [this](CPUContext& cpu, GuestMemory&) {
            init_texture_regs(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CalcTVSize", [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[6], 4, cpu.pc,
                                   MemoryAccess::write);
            memory_.validate_range(cpu.gpr[7], 4, cpu.pc,
                                   MemoryAccess::write);
            const auto result =
                calculate_tv_scan_buffer(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5]);
            if (const auto* error = std::get_if<LatteSurfaceError>(&result)) {
                throw GuestFault(surface_error_reason("GX2CalcTVSize", *error),
                                 cpu.gpr[3], 12, cpu.pc, MemoryAccess::read);
            }
            const auto& layout = std::get<LatteScanBufferLayout>(result);
            write_be32(memory_, cpu.gpr[6], layout.size, cpu.pc);
            write_be32(memory_, cpu.gpr[7], layout.alignment, cpu.pc);
            // wwhd4: the TV render mode a title asks for (rare call; WWHD 720p vs Cemu 1080p)
            std::fprintf(stderr, "GX2-TV CalcTVSize mode=%u (%ux%u) format=%X buffering=%u lr=%08X\n",
                         cpu.gpr[3], layout.width, layout.height, cpu.gpr[4], cpu.gpr[5], cpu.lr);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CalcDRCSize", [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[6], 4, cpu.pc,
                                   MemoryAccess::write);
            memory_.validate_range(cpu.gpr[7], 4, cpu.pc,
                                   MemoryAccess::write);
            const auto result =
                calculate_drc_scan_buffer(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5]);
            if (const auto* error = std::get_if<LatteSurfaceError>(&result)) {
                throw GuestFault(surface_error_reason("GX2CalcDRCSize", *error),
                                 cpu.gpr[3], 12, cpu.pc, MemoryAccess::read);
            }
            const auto& layout = std::get<LatteScanBufferLayout>(result);
            write_be32(memory_, cpu.gpr[6], layout.size, cpu.pc);
            write_be32(memory_, cpu.gpr[7], layout.alignment, cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetTVBuffer", [this](CPUContext& cpu, GuestMemory&) {
            const auto result =
                calculate_tv_scan_buffer(cpu.gpr[5], cpu.gpr[6], cpu.gpr[7]);
            if (const auto* error = std::get_if<LatteSurfaceError>(&result)) {
                throw GuestFault(surface_error_reason("GX2SetTVBuffer", *error),
                                 cpu.gpr[5], 12, cpu.pc, MemoryAccess::read);
            }
            const auto& layout = std::get<LatteScanBufferLayout>(result);
            if (cpu.gpr[4] != layout.size) {
                throw GuestFault("invalid GX2 TV scan-buffer size", cpu.gpr[3],
                                 cpu.gpr[4], cpu.pc, MemoryAccess::write);
            }
            memory_.validate_range(cpu.gpr[3], cpu.gpr[4], cpu.pc,
                                   MemoryAccess::write);
            flush_lazy_scan_target(0);
            std::fprintf(stderr, "GX2-TV SetTVBuffer mode=%u (%ux%u) format=%X buffering=%u lr=%08X "
                                 "buffer=%08X size=%X\n",
                         cpu.gpr[5], layout.width, layout.height, cpu.gpr[6], cpu.gpr[7], cpu.lr,
                         cpu.gpr[3], cpu.gpr[4]);
            state_.tv_scan_buffer = {
                true,         cpu.gpr[3],   cpu.gpr[4],
                cpu.gpr[5],   cpu.gpr[6],   cpu.gpr[7],
                layout.width, layout.height, layout.width,
            };
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetDRCBuffer", [this](CPUContext& cpu, GuestMemory&) {
            const auto result =
                calculate_drc_scan_buffer(cpu.gpr[5], cpu.gpr[6], cpu.gpr[7]);
            if (const auto* error = std::get_if<LatteSurfaceError>(&result)) {
                throw GuestFault(surface_error_reason("GX2SetDRCBuffer", *error),
                                 cpu.gpr[5], 12, cpu.pc, MemoryAccess::read);
            }
            const auto& layout = std::get<LatteScanBufferLayout>(result);
            if (cpu.gpr[4] != layout.size) {
                throw GuestFault("invalid GX2 DRC scan-buffer size", cpu.gpr[3],
                                 cpu.gpr[4], cpu.pc, MemoryAccess::write);
            }
            memory_.validate_range(cpu.gpr[3], cpu.gpr[4], cpu.pc,
                                   MemoryAccess::write);
            flush_lazy_scan_target(1);
            state_.drc_scan_buffer = {
                true,       cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6],
                cpu.gpr[7], 854,        480,        layout.width,
            };
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetTVEnable", [this](CPUContext& cpu, GuestMemory&) {
            state_.tv_enabled = cpu.gpr[3] != 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetDRCEnable", [this](CPUContext& cpu, GuestMemory&) {
            state_.drc_enabled = cpu.gpr[3] != 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CopyColorBufferToScanBuffer",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t target = cpu.gpr[4];
            if (target != 1 && target != 4) {
                throw GuestFault("invalid GX2 scan target", target, 4, cpu.pc,
                                 MemoryAccess::read);
            }
            memory_.validate_range(cpu.gpr[3], kColorBufferSize, cpu.pc,
                                   MemoryAccess::read);
            memory_.validate_range(cpu.gpr[3], kColorBufferSize, cpu.pc,
                                   MemoryAccess::write);
            if (read_be32(memory_, cpu.gpr[3] + 0x7C, cpu.pc) == 0) {
                write_be32(memory_, cpu.gpr[3] + 0x7C, 1, cpu.pc);
            }
            // wwhd8 NWIIU_SCAN_SKIP_DRC_GUEST=1: the GamePad scan target is
            // not written to guest memory (only the renderer-side copy, which
            // NWIIU_SCAN_SKIP_DRC skips as well). GX2GetLastFrame(DRC) then
            // reports "no frame" and logs once so a title that reads it shows up.
            const bool skip_drc_guest =
                std::getenv("NWIIU_SCAN_SKIP_DRC_GUEST") != nullptr;
            const int skip_index = target == 1 ? 0 : 1;
            if (scan_guest_skip_on() && !skip_scan_sticky_[skip_index]) {
                // nxbest3: no guest-memory copy (19.6 ms/frame on Switch hardware without the arena)
                skip_scan_descriptor_[skip_index] = cpu.gpr[3];
                ++scan_guest_skipped_;
            } else if (!(skip_drc_guest && target == 4)) {
                copy_color_buffer_to_scan(
                    cpu.gpr[3],
                    target == 1 ? state_.tv_scan_buffer : state_.drc_scan_buffer,
                    cpu.pc, target == 1 ? 0 : 1);
            }
            state_.last_scan_copy = {true, {cpu.gpr[3], target}};
            ++state_.scan_copy_count;
            notify(Gx2Event::copy_scan_buffer);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetLastFrame", [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t target = cpu.gpr[3];
            if (target == 4 &&
                std::getenv("NWIIU_SCAN_SKIP_DRC_GUEST") != nullptr) {
                static bool logged = false;
                if (!logged) {
                    logged = true;
                    std::fprintf(stderr,
                                 "GX2GetLastFrame(DRC) with SKIP_DRC_GUEST\n");
                }
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            const Gx2ScanBufferState* scan =
                target == 1 ? &state_.tv_scan_buffer
                : target == 4 ? &state_.drc_scan_buffer
                              : nullptr;
            if (scan == nullptr || !scan->valid || scan->width == 0 ||
                scan->height == 0 || scan->pitch < scan->width ||
                scan->format != 0x1A) {
                // wwhd4: say once that a title asked and got "no frame"
                // (e.g. an sRGB 0x41A TV buffer); behaviour unchanged.
                static bool logged = false;
                if (!logged) {
                    logged = true;
                    std::fprintf(stderr,
                                 "GX2GetLastFrame(%u): no frame (valid=%d format=%X)\n",
                                 target, scan != nullptr && scan->valid ? 1 : 0,
                                 scan != nullptr ? scan->format : 0u);
                }
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }

            const uint64_t image_size =
                static_cast<uint64_t>(scan->pitch) * scan->height * 4;
            if (image_size > scan->size ||
                image_size > std::numeric_limits<uint32_t>::max()) {
                throw GuestFault("invalid GX2 last-frame buffer layout",
                                 scan->address, scan->size, cpu.pc,
                                 MemoryAccess::read);
            }

            // nxbest3 NWIIU_SCAN_GUEST_SKIP: make the skipped copy now and keep this target eager.
            if (scan_guest_skip_on() && !skip_scan_sticky_[target == 1 ? 0 : 1]) {
                const int index = target == 1 ? 0 : 1;
                skip_scan_sticky_[index] = true;
                if (skip_scan_descriptor_[index] != 0) {
                    copy_color_buffer_to_scan(skip_scan_descriptor_[index], *scan, cpu.pc, index);
                }
                std::fprintf(stderr, "[gx2] GX2GetLastFrame(%u): scan target now eager (NWIIU_SCAN_GUEST_SKIP, %llu skipped)\n",
                             target, static_cast<unsigned long long>(scan_guest_skipped_));
            }
            // pmgmem: the returned texture points at the guest scan bytes;
            // flush, and keep this target eager from now on (the title may
            // hold the texture and expect fresh bytes every frame).
            if (lazy_scan_[target == 1 ? 0 : 1].active ||
                !lazy_scan_sticky_[target == 1 ? 0 : 1]) {
                flush_lazy_scan_target(target == 1 ? 0 : 1);
                if (scan_guest_lazy_level() >= 1 &&
                    !lazy_scan_sticky_[target == 1 ? 0 : 1]) {
                    lazy_scan_sticky_[target == 1 ? 0 : 1] = true;
                    std::fprintf(stderr,
                                 "[gx2] GX2GetLastFrame(%u): scan target now "
                                 "eager (NWIIU_SCAN_GUEST_LAZY)\n",
                                 target);
                }
            }
            const uint32_t texture = cpu.gpr[4];
            memory_.validate_range(texture, kTextureSize, cpu.pc,
                                   MemoryAccess::write);
            memory_.validate_range(scan->address,
                                   static_cast<uint32_t>(image_size), cpu.pc,
                                   MemoryAccess::read);
            constexpr std::array<uint8_t, 4> zeros{};
            memory_.fill(texture, kTextureSize, zeros, cpu.pc);

            write_be32(memory_, texture + 0x00, 1, cpu.pc);  // Texture2D
            write_be32(memory_, texture + 0x04, scan->width, cpu.pc);
            write_be32(memory_, texture + 0x08, scan->height, cpu.pc);
            write_be32(memory_, texture + 0x0C, 1, cpu.pc);  // depth
            write_be32(memory_, texture + 0x10, 1, cpu.pc);  // mip levels
            write_be32(memory_, texture + 0x14, scan->format, cpu.pc);
            write_be32(memory_, texture + 0x1C, 1, cpu.pc);  // texture use
            write_be32(memory_, texture + 0x20,
                       static_cast<uint32_t>(image_size), cpu.pc);
            write_be32(memory_, texture + 0x24, scan->address, cpu.pc);
            write_be32(memory_, texture + 0x30, 1, cpu.pc);  // linear aligned
            write_be32(memory_, texture + 0x38, 0x100, cpu.pc);
            write_be32(memory_, texture + 0x3C, scan->pitch, cpu.pc);
            write_be32(memory_, texture + 0x78, 1, cpu.pc);  // view mip count
            write_be32(memory_, texture + 0x80, 1, cpu.pc);  // view slice count
            write_be32(memory_, texture + 0x84, 0x00010203, cpu.pc);

            CPUContext texture_cpu = cpu;
            texture_cpu.gpr[3] = texture;
            init_texture_regs(memory_, texture_cpu);
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetDefaultAllocator",
        [this](CPUContext& cpu, GuestMemory&) {
            // Cemu GX2_Memory.cpp stores these two callback pointers as-is.
            state_.default_allocator = {true, {cpu.gpr[3], cpu.gpr[4]}};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetSpecialState", [this](CPUContext& cpu, GuestMemory&) {
            state_.special_state = {true, {cpu.gpr[3], cpu.gpr[4]}};
            state_.special_flags =
                specialstate::apply(state_.special_flags, cpu.gpr[3], cpu.gpr[4]);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetTVScale", [this](CPUContext& cpu, GuestMemory&) {
            state_.tv_scale = {true, {cpu.gpr[3], cpu.gpr[4]}};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetDRCScale", [this](CPUContext& cpu, GuestMemory&) {
            state_.drc_scale = {true, {cpu.gpr[3], cpu.gpr[4]}};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetSwapInterval", [this](CPUContext& cpu, GuestMemory&) {
            set_guest_swap_interval(cpu.gpr[3]);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2TempGetGPUVersion",
        [](CPUContext& cpu, GuestMemory&) {
            // Decaf gx2_temp.cpp: GX2TempGetGPUVersion() returns literal 2
            // (GPU7/Latte revision). WUT gx2/temp.h: no args, no out pointer.
            cpu.gpr[3] = 2;
            return HleAction::return_to_lr;
        });
    const auto invalidate_range = [this](uint32_t mode, uint32_t buffer, uint32_t size, uint32_t pc) {
        if (!mode) return;
        // Full-range sentinel (-1) flushes everything in Decaf; a bounded
        // request validates only the exact range the guest asked to be
        // made coherent (0x100 alignment is an internal cache detail).
        if (size != 0xFFFFFFFFu && size != 0) {
            // The GPU only syncs caches for the range; hardware (and Cemu)
            // accept a range that is not mapped, e.g. a texture whose
            // image pointer is still null. Nothing to make coherent then.
            try {
                const WatchQuiet quiet;  // sogpu: coherency hint, no data (memory_watch.h)
                const ArenaCheckOnly check_only;  // pmwin: nothing is dereferenced here
                memory_.validate_range(buffer, size, pc,
                                       MemoryAccess::read);
            } catch (const GuestFault&) {
                return;
            }
        }
        // nxgen (write_gen.h): the title's "the GPU may read this now"
        // notification. Policy all (default): no usable range = everything
        // may have changed. nxgen2 NWIIU_NX_GEN_INVAL=narrow|cpu: only the
        // CPU bit (0x40) means new CPU data (wgen::inval_action).
        wgen::note_invalidate(mode, buffer, size);
        const uint32_t aligned = (size == 0xFFFFFFFFu)
                                     ? size
                                     : ((size + 0xFFu) & ~0xFFu);
        state_.last_invalidate = {
            true, state_.last_invalidate.count + 1, mode, buffer, size,
            aligned};
        state_.invalidate_ring[state_.invalidate_seq %
                               state_.invalidate_ring.size()] = {
            mode, buffer, size};
        ++state_.invalidate_seq;
        // Let the renderer evict cached texture uploads covering this
        // range; CPU-rendered layers (fonts, 2D UI) are re-uploaded on
        // the next sample after the guest rewrites them.
        surface_op({Gx2SurfaceOp::Kind::invalidate, buffer, size, mode, 0});
        if (size != 0) {
            pending_texture_invalidates_.emplace_back(buffer, size);
        } else if ((mode & 0x2u) != 0) {  // TEXTURE, no usable range
            pending_texture_recheck_ = true;
        }
    };
    register_gx2r_resource_handlers(runtime, memory_, machine_, state_.gx2r_allocator, invalidate_range);
    runtime.register_handler(
        "gx2", "GX2Invalidate", [invalidate_range](CPUContext& cpu, GuestMemory&) {
            invalidate_range(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CalcFetchShaderSizeEx",
        [](CPUContext& cpu, GuestMemory&) {
            // Pure sizing calculator: attribs=r3, type=r4, mode=r5. No guest
            // memory access. Only the NoTessellation path is reached by the
            // title; tessellated fetch shaders are unimplemented and must
            // fault loudly rather than return an unverified size.
            const uint32_t type = cpu.gpr[4];
            if (type != 0) {
                throw GuestFault("unsupported GX2 tessellated fetch-shader type",
                                 type, 4, cpu.pc, MemoryAccess::read);
            }
            cpu.gpr[3] = calc_fetch_shader_size(cpu.gpr[3]);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitFetchShaderEx",
        [this](CPUContext& cpu, GuestMemory&) {
            init_fetch_shader(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitSampler",
        [this](CPUContext& cpu, GuestMemory&) {
            init_sampler(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitSamplerClamping",
        [this](CPUContext& cpu, GuestMemory&) {
            init_sampler_clamping(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitSamplerXYFilter",
        [this](CPUContext& cpu, GuestMemory&) {
            init_sampler_xy_filter(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitSamplerZMFilter",
        [this](CPUContext& cpu, GuestMemory&) {
            init_sampler_zm_filter(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitSamplerLOD",
        [this](CPUContext& cpu, GuestMemory&) {
            init_sampler_lod(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitSamplerDepthCompare",
        [this](CPUContext& cpu, GuestMemory&) {
            init_sampler_depth_compare(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitSamplerBorderType",
        [this](CPUContext& cpu, GuestMemory&) {
            init_sampler_border_type(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CalcGeometryShaderInputRingBufferSize",
        [](CPUContext& cpu, GuestMemory&) {
            // Decaf gx2_shaders.cpp: returns ringItemSize * 16384 (uint32_t).
            // Pure calculator, no guest memory access.
            cpu.gpr[3] = cpu.gpr[3] * 16384u;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2CalcGeometryShaderOutputRingBufferSize",
        [](CPUContext& cpu, GuestMemory&) {
            // Decaf gx2_shaders.cpp: returns ringItemSize * 16384 (uint32_t),
            // identical to the input ring calculator. No guest memory access.
            cpu.gpr[3] = cpu.gpr[3] * 16384u;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetContextStateDisplayList",
        [this](CPUContext& cpu, GuestMemory&) {
            get_context_state_display_list(memory_, cpu);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetDepthStencilControl",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto args = integer_arguments<13>(cpu, memory_, stack_arg_offset_);
            state_.depth_stencil = {true, args};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetStencilMask",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto args = integer_arguments<6>(cpu, memory_);
            state_.stencil_mask = {true, args};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPolygonControl",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto args = integer_arguments<9>(cpu, memory_, stack_arg_offset_);
            state_.polygon_control = {true, args};
            if (polyofs_log_on()) {
                polyofs_log("GX2SetPolygonControl(offset enables 6-8)",
                            {static_cast<double>(args[6]), static_cast<double>(args[7]),
                             static_cast<double>(args[8])});
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPolygonOffsetReg",
        [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[3], 5 * sizeof(uint32_t), cpu.pc,
                                   MemoryAccess::read);
            if (polyofs_log_on()) {
                std::vector<double> w;
                for (uint32_t i = 0; i < 5; ++i) w.push_back(memory_.read32(cpu.gpr[3] + 4 * i, cpu.pc));
                polyofs_log("GX2SetPolygonOffsetReg(words)", w);
            }
            // wwhd4: the register words (FRONT_SCALE x16, FRONT_OFFSET, BACK_SCALE
            // x16, BACK_OFFSET, CLAMP) stored like GX2SetPolygonOffset's floats.
            std::array<uint32_t, 5> words{};
            for (uint32_t i = 0; i < 5; ++i) words[i] = memory_.read32(cpu.gpr[3] + 4 * i, cpu.pc);
            const auto o = poly_offset_from_reg(words);
            state_.polygon_offset.args[0] = std::bit_cast<uint32_t>(o.front_offset);
            state_.polygon_offset.args[1] = std::bit_cast<uint32_t>(o.front_scale);
            state_.polygon_offset.args[2] = std::bit_cast<uint32_t>(o.back_offset);
            state_.polygon_offset.args[3] = std::bit_cast<uint32_t>(o.back_scale);
            state_.polygon_offset.args[4] = std::bit_cast<uint32_t>(o.clamp);
            state_.polygon_offset.valid = true;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetShaderModeEx",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.shader_mode = {true, integer_arguments<7>(cpu, memory_)};
            static uint32_t trace_count = 0;
            const uint64_t draw = state_.draw_count;
            if (NWII_CACHED_GETENV("NWIIU_UNIFORM_TRACE") != nullptr &&
                (trace_count++ < 32 || (draw >= 53500 && draw <= 53750))) {
                std::fprintf(
                    stderr,
                    "SHADER-MODE draw#%llu lr=%08X mode=%u vs_gpr=%u "
                    "vs_stack=%u gs_gpr=%u gs_stack=%u ps_gpr=%u ps_stack=%u "
                    "vs=%08X ps=%08X\n",
                    static_cast<unsigned long long>(draw), cpu.lr, cpu.gpr[3],
                    cpu.gpr[4], cpu.gpr[5], cpu.gpr[6], cpu.gpr[7], cpu.gpr[8],
                    cpu.gpr[9], state_.vertex_shader_address,
                    state_.pixel_shader_address);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetVertexUniformReg",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.uniforms.set(true, memory_, cpu.gpr[3], cpu.gpr[4],
                                cpu.gpr[5], cpu.pc);
            if (NWII_CACHED_GETENV("NWIIU_UNIFORM_TRACE") != nullptr &&
                cpu.gpr[3] < 20 && cpu.gpr[3] + cpu.gpr[4] > 12) {
                std::fprintf(
                    stderr,
                    "VS-UNIFORM draw#%llu lr=%08X data=%08X offset=%u count=%u "
                    "c3=%08X,%08X,%08X,%08X c4=%08X,%08X,%08X,%08X\n",
                    static_cast<unsigned long long>(state_.draw_count),
                    cpu.lr, cpu.gpr[5], cpu.gpr[3], cpu.gpr[4],
                    state_.uniforms.vertex()[12],
                    state_.uniforms.vertex()[13],
                    state_.uniforms.vertex()[14],
                    state_.uniforms.vertex()[15],
                    state_.uniforms.vertex()[16],
                    state_.uniforms.vertex()[17],
                    state_.uniforms.vertex()[18],
                    state_.uniforms.vertex()[19]);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPixelUniformReg",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.uniforms.set(false, memory_, cpu.gpr[3], cpu.gpr[4],
                                cpu.gpr[5], cpu.pc);
            static uint32_t trace_count = 0;
            if (NWII_CACHED_GETENV("NWIIU_UNIFORM_TRACE") != nullptr &&
                trace_count++ < 32) {
                std::fprintf(
                    stderr,
                    "PS-UNIFORM draw#%llu lr=%08X data=%08X offset=%u "
                    "count=%u\n",
                    static_cast<unsigned long long>(state_.draw_count), cpu.lr,
                    cpu.gpr[5], cpu.gpr[3], cpu.gpr[4]);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetVertexUniformBlock",
        [this](CPUContext& cpu, GuestMemory&) {
            bind_uniform_block(memory_, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5],
                               cpu.pc, state_.vertex_uniform_blocks);
            if (NWII_CACHED_GETENV("NWIIU_UNIFORM_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "VS-BLOCK draw#%llu index=%u size=%u address=%08X",
                             static_cast<unsigned long long>(state_.draw_count),
                             cpu.gpr[3], cpu.gpr[4], cpu.gpr[5]);
                const uint32_t count = std::min<uint32_t>(cpu.gpr[4] / 4, 24);
                for (uint32_t index = 0; index < count; ++index) {
                    std::fprintf(stderr, " %08X",
                                 read_be32(memory_, cpu.gpr[5] + index * 4,
                                           cpu.pc));
                }
                std::fputc('\n', stderr);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPixelUniformBlock",
        [this](CPUContext& cpu, GuestMemory&) {
            bind_uniform_block(memory_, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5],
                               cpu.pc, state_.pixel_uniform_blocks);
            if (NWII_CACHED_GETENV("NWIIU_UNIFORM_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "PS-BLOCK draw#%llu index=%u size=%u address=%08X\n",
                             static_cast<unsigned long long>(state_.draw_count),
                             cpu.gpr[3], cpu.gpr[4], cpu.gpr[5]);
            }
            return HleAction::return_to_lr;
        });
    // macyoshi-gs NWIIU_GS_EMU (gx2_gs_emu.h): the GS blocks (kcache banks of
    // the geometry shader). Word off: a no-op as before.
    runtime.register_handler(
        "gx2", "GX2SetGeometryUniformBlock",
        [this](CPUContext& cpu, GuestMemory&) {
            if (!gsemu::enabled()) return HleAction::return_to_lr;
            gsemu::g_set_block_calls.fetch_add(1, std::memory_order_relaxed);
            bind_uniform_block(memory_, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5],
                               cpu.pc, state_.geometry_uniform_blocks);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPixelTexture",
        [this](CPUContext& cpu, GuestMemory&) {
            bind_texture(memory_, cpu.gpr[3], cpu.gpr[4], cpu.pc,
                         state_.pixel_texture_addresses,
                         state_.pixel_bindings, async_render_);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetVertexTexture",
        [this](CPUContext& cpu, GuestMemory&) {
            bind_texture(memory_, cpu.gpr[3], cpu.gpr[4], cpu.pc,
                         state_.vertex_texture_addresses,
                         state_.vertex_bindings, async_render_);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetAttribBuffer",
        [this](CPUContext& cpu, GuestMemory&) {
            static uint32_t trace_count = 0;
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
                trace_count++ < 32) {
                std::fprintf(stderr,
                             "GX2_ATTR lr=%08X index=%u size=%08X stride=%u address=%08X\n",
                             cpu.lr, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5],
                             cpu.gpr[6]);
            }
            bind_attrib_buffer(memory_, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5],
                               cpu.gpr[6], cpu.pc, state_.attribute_buffers);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2DrawEx",
        [this, queries](CPUContext& cpu, GuestMemory&) {
            if (queries->suppress) return HleAction::return_to_lr;
            static uint32_t trace_count = 0;
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
                trace_count++ < 16) {
                std::fprintf(stderr,
                             "GX2_DRAW lr=%08X indexed=0 mode=%u count=%u attr0=%u/%08X/%u color0=%u/%08X\n",
                             cpu.lr, cpu.gpr[3], cpu.gpr[4],
                             state_.attribute_buffers[0].valid,
                             state_.attribute_buffers[0].address,
                             state_.attribute_buffers[0].stride,
                             state_.color_buffers[0].valid,
                             state_.color_buffers[0].args[0]);
            }
            state_.last_draw = {true, false, cpu.gpr[3], cpu.gpr[4], 0, 0,
                                cpu.gpr[5], cpu.gpr[6]};
            ++state_.draw_count;
            if (sampler_value_log_enabled()) sampler_value_census(cpu.pc);
            plan_stream_out(cpu.gpr[4], cpu.gpr[6]);
            if (cb_trace_on(state_.swap_count))
                std::fprintf(stderr, "CBT draw=%llu DrawEx mode=%u count=%u cb0=%08X lr=%08X\n",
                             static_cast<unsigned long long>(state_.draw_count), cpu.gpr[3], cpu.gpr[4],
                             state_.color_buffers[0].args[0], cpu.lr);
            notify(Gx2Event::draw);
            gx2_stream_out_advance(state_.stream_out);
            return HleAction::return_to_lr;
        });
    // pushmo 12-31: GX2DrawStreamOut(mode, GX2StreamOutBuffer*): a non-indexed,
    // one-instance draw of as many vertices as stream-out wrote into the buffer.
    runtime.register_handler(
        "gx2", "GX2DrawStreamOut",
        [this, queries](CPUContext& cpu, GuestMemory&) {
            if (queries->suppress || cpu.gpr[4] == 0) return HleAction::return_to_lr;
            const uint32_t buffer = cpu.gpr[4];
            const uint32_t context = memory_.read32(buffer + 0x1C, cpu.pc);
            if (context == 0) return HleAction::return_to_lr;
            const auto desc = gx2_stream_out_buffer(
                memory_.read32(buffer, cpu.pc), memory_.read32(buffer + 4, cpu.pc),
                memory_.read32(buffer + 0x10, cpu.pc), memory_.read32(buffer + 0x14, cpu.pc),
                memory_.read32(buffer + 0x18, cpu.pc));
            const uint32_t count = gx2_stream_out_draw_count(
                memory_.read32(context, cpu.pc), desc.size, memory_.read32(buffer + 8, cpu.pc));
            if (count == 0) return HleAction::return_to_lr;
            state_.last_draw = {true, false, cpu.gpr[3], count, 0, 0, 0, 1};
            ++state_.draw_count;
            plan_stream_out(count, 1);
            notify(Gx2Event::draw);
            gx2_stream_out_advance(state_.stream_out);
            return HleAction::return_to_lr;
        });
    for (const bool extended : {false, true}) {
        runtime.register_handler(
            "gx2", extended ? "GX2DrawIndexedEx2" : "GX2DrawIndexedEx",
            [this, queries, extended](CPUContext& cpu, GuestMemory&) {
                if (queries->suppress) return HleAction::return_to_lr;
                static uint32_t trace_count = 0;
                if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
                    trace_count++ < 16) {
                    std::fprintf(stderr,
                                 "GX2_DRAW lr=%08X indexed=1 mode=%u count=%u attr0=%u/%08X/%u color0=%u/%08X\n",
                                 cpu.lr, cpu.gpr[3], cpu.gpr[4],
                                 state_.attribute_buffers[0].valid,
                                 state_.attribute_buffers[0].address,
                                 state_.attribute_buffers[0].stride,
                                 state_.color_buffers[0].valid,
                                 state_.color_buffers[0].args[0]);
                }
                const uint32_t index_type = cpu.gpr[5];
                uint32_t index_size = 0;
                if (index_type == 0 || index_type == 4) {
                    index_size = 2;
                } else if (index_type == 1 || index_type == 9) {
                    index_size = 4;
                } else {
                    throw GuestFault("invalid GX2 index type", index_type, 4,
                                     cpu.pc, MemoryAccess::read);
                }
                const uint32_t count = cpu.gpr[4];
                if (count > std::numeric_limits<uint32_t>::max() / index_size) {
                    throw GuestFault("invalid GX2 index range", cpu.gpr[6],
                                     count, cpu.pc, MemoryAccess::read);
                }
                memory_.validate_range(cpu.gpr[6], count * index_size, cpu.pc,
                                       MemoryAccess::read);
                state_.last_draw = {true, true, cpu.gpr[3], count, index_type,
                                    cpu.gpr[6], cpu.gpr[7], cpu.gpr[8],
                                    extended ? cpu.gpr[9] : 0u};
                ++state_.draw_count;
                if (sampler_value_log_enabled()) sampler_value_census(cpu.pc);
                plan_stream_out(count, cpu.gpr[8]);
                if (cb_trace_on(state_.swap_count))
                    std::fprintf(stderr, "CBT draw=%llu DrawIndexed mode=%u count=%u cb0=%08X lr=%08X\n",
                                 static_cast<unsigned long long>(state_.draw_count), cpu.gpr[3], count,
                                 state_.color_buffers[0].args[0], cpu.lr);
                notify(Gx2Event::draw);
                gx2_stream_out_advance(state_.stream_out);
                return HleAction::return_to_lr;
            });
    }
    runtime.register_handler(
        "gx2", "GX2SetColorControl",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto args = integer_arguments<4>(cpu, memory_);
            state_.color_control = {true, args};
            // Cemu GX2InitColorControlReg layout
            state_.cb_color_control = (args[2] != 0 ? 2u : 0u) |
                                      (args[3] == 0 ? 0x10u : 0u) |
                                      ((args[1] & 0xFFu) << 8) |
                                      ((args[0] & 0xFFu) << 16);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetBlendControl",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto args = integer_arguments<8>(cpu, memory_);
            if (args[0] >= state_.blend_controls.size()) {
                throw GuestFault("invalid GX2 render target", args[0], 4,
                                 cpu.pc, MemoryAccess::read);
            }
            state_.blend_controls[args[0]] = {true, args};
            // Cemu GX2InitBlendControlReg layout
            const uint32_t word =
                (args[1] & 0x1Fu) | ((args[3] & 7u) << 5) |
                ((args[2] & 0x1Fu) << 8) | ((args[5] & 0x1Fu) << 16) |
                ((args[7] & 7u) << 21) | ((args[6] & 0x1Fu) << 24) |
                ((args[4] != 0 ? 1u : 0u) << 29);
            if (args[0] == 0) {
                state_.cb_blend0_control = word;
            }
            state_.cb_blend_words[args[0]] = word;
            state_.cb_blend_set |= static_cast<uint8_t>(1u << args[0]);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitDepthBufferRegs",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t address = cpu.gpr[3];
            memory_.validate_range(address, kDepthBufferSize, cpu.pc,
                                   MemoryAccess::write);
            const LatteSurfaceDescriptor surface{
                read_be32(memory_, address + 0x00, cpu.pc),
                read_be32(memory_, address + 0x04, cpu.pc),
                read_be32(memory_, address + 0x08, cpu.pc),
                read_be32(memory_, address + 0x0C, cpu.pc),
                read_be32(memory_, address + 0x10, cpu.pc),
                read_be32(memory_, address + 0x14, cpu.pc),
                read_be32(memory_, address + 0x18, cpu.pc),
                read_be32(memory_, address + 0x1C, cpu.pc),
                read_be32(memory_, address + 0x30, cpu.pc),
                read_be32(memory_, address + 0x34, cpu.pc)};
            const uint32_t view_mip =
                read_be32(memory_, address + 0x74, cpu.pc);
            const uint32_t first_slice =
                read_be32(memory_, address + 0x78, cpu.pc);
            const uint32_t num_slices =
                read_be32(memory_, address + 0x7C, cpu.pc);
            const uint32_t hiz =
                read_be32(memory_, address + 0x80, cpu.pc);
            uint32_t depth_format = 0;
            uint32_t bytes_per_element = 0;
            uint32_t polygon_offset = 0;
            switch (surface.format) {
            case 0x005:
                depth_format = 1;
                bytes_per_element = 2;
                polygon_offset = 0xF0;
                break;
            case 0x011:
                depth_format = 3;
                bytes_per_element = 4;
                polygon_offset = 0xE8;
                break;
            case 0x80E:
                depth_format = 6;
                bytes_per_element = 4;
                polygon_offset = 0x1E9;
                break;
            case 0x811:
                depth_format = 5;
                bytes_per_element = 4;
                polygon_offset = 0x1EC;
                break;
            case 0x81C:
                depth_format = 7;
                bytes_per_element = 8;
                polygon_offset = 0x1E9;
                break;
            }
            uint32_t slices = 1;
            switch (surface.dim) {
            case 0:
            case 1: break;
            case 2:
            case 4:
            case 5: slices = std::max(1u, surface.depth); break;
            case 3: slices = std::max(6u, surface.depth); break;
            default: slices = 0; break;
            }
            // Multisampled targets keep per-pixel register sizes: the sample
            // count only scales the image size (AddrLib numSamples).
            if (depth_format == 0 || surface.aa > 3 || view_mip != 0 ||
                num_slices == 0 || slices == 0) {
                throw GuestFault("unsupported GX2 depth buffer layout",
                                 address, kDepthBufferSize, cpu.pc,
                                 MemoryAccess::read);
            }
            const auto result = calculate_surface_size_and_alignment(surface);
            const auto* layout = std::get_if<LatteSurfaceLayout>(&result);
            if (layout == nullptr || layout->pitch < 8 ||
                (layout->pitch & 7u) != 0) {
                throw GuestFault("unsupported GX2 depth buffer layout",
                                 address, kDepthBufferSize, cpu.pc,
                                 MemoryAccess::read);
            }
            const uint64_t height_denominator =
                static_cast<uint64_t>(layout->pitch) * slices *
                bytes_per_element * (1u << surface.aa);
            if (height_denominator == 0 ||
                layout->image_size % height_denominator != 0) {
                throw GuestFault("unsupported GX2 depth buffer layout",
                                 address, kDepthBufferSize, cpu.pc,
                                 MemoryAccess::read);
            }
            const uint32_t pitch_tiles = layout->pitch / 8u;
            const uint64_t aligned_height =
                layout->image_size / height_denominator;
            const uint64_t slice_tiles =
                static_cast<uint64_t>(layout->pitch) * aligned_height / 64u;
            const uint64_t last_slice =
                static_cast<uint64_t>(first_slice) + num_slices - 1u;
            if (pitch_tiles > 0x400 || slice_tiles == 0 ||
                slice_tiles > 0x100000 || last_slice > 0x7FF) {
                throw GuestFault("GX2 depth buffer register overflow",
                                 address, kDepthBufferSize, cpu.pc,
                                 MemoryAccess::read);
            }
            const uint32_t size = (pitch_tiles - 1u) |
                                  (static_cast<uint32_t>(slice_tiles - 1u)
                                   << 10);
            const uint32_t view =
                first_slice | (static_cast<uint32_t>(last_slice) << 13);
            const uint32_t info =
                depth_format | (1u << 3) |
                ((layout->tile_mode & 0xFu) << 15) |
                ((hiz != 0) << 25);
            const uint32_t prefetch =
                ((surface.height / 8u) - 1u) & 0x3FFu;
            const uint32_t preload =
                ((surface.width / 32u) & 0xFFu) << 16 |
                ((surface.height / 32u) & 0xFFu) << 24;
            write_be32(memory_, address + 0x90, size, cpu.pc);
            write_be32(memory_, address + 0x94, view, cpu.pc);
            write_be32(memory_, address + 0x98, info, cpu.pc);
            write_be32(memory_, address + 0x9C, 0xB, cpu.pc);
            write_be32(memory_, address + 0xA0, prefetch, cpu.pc);
            write_be32(memory_, address + 0xA4, preload, cpu.pc);
            write_be32(memory_, address + 0xA8, polygon_offset, cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetDepthBuffer",
        [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[3], kDepthBufferSize, cpu.pc,
                                   MemoryAccess::read);
            state_.depth_buffer_address = cpu.gpr[3];
            if (cb_trace_on(state_.swap_count))
                std::fprintf(stderr, "CBT draw=%llu SetDepthBuffer desc=%08X image=%08X lr=%08X\n",
                             static_cast<unsigned long long>(state_.draw_count), cpu.gpr[3],
                             memory_.read32(cpu.gpr[3] + 0x24, cpu.pc), cpu.lr);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2ClearColor",
        [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[3], kColorBufferSize, cpu.pc,
                                   MemoryAccess::read);
            const auto color = float_arguments<4>(cpu);
            if (!surface_op({Gx2SurfaceOp::Kind::clear, cpu.gpr[3], 0, 0, 0,
                             color, cpu.pc})) {
                clear_color_surface(memory_, cpu.gpr[3], color, cpu.pc);
            }
            state_.last_color_clear =
                {true, {cpu.gpr[3], color[0], color[1], color[2], color[3]}};
            ++state_.color_clear_count;
            notify(Gx2Event::clear_color);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2ClearBuffersEx",
        [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[3], kColorBufferSize, cpu.pc,
                                   MemoryAccess::read);
            memory_.validate_range(cpu.gpr[4], kDepthBufferSize, cpu.pc,
                                   MemoryAccess::read);
            const auto values = float_arguments<5>(cpu);
            if (!surface_op({Gx2SurfaceOp::Kind::clear, cpu.gpr[3], 0, 0, 0,
                             {values[0], values[1], values[2], values[3]},
                             cpu.pc})) {
                clear_color_surface(
                    memory_, cpu.gpr[3],
                    {values[0], values[1], values[2], values[3]}, cpu.pc);
            }
            state_.last_color_clear =
                {true,
                 {cpu.gpr[3], values[0], values[1], values[2], values[3]}};
            ++state_.color_clear_count;
            notify(Gx2Event::clear_color);
            state_.last_depth_stencil_clear =
                {true, {cpu.gpr[4], values[4], cpu.gpr[5] & 0xFFu,
                        cpu.gpr[6]}};
            ++state_.depth_stencil_clear_count;
            notify(Gx2Event::clear_depth_stencil);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2ClearDepthStencilEx",
        [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[3], kDepthBufferSize, cpu.pc,
                                   MemoryAccess::read);
            state_.last_depth_stencil_clear =
                {true, {cpu.gpr[3], float_arguments<1>(cpu)[0],
                        cpu.gpr[4] & 0xFFu, cpu.gpr[5]}};
            ++state_.depth_stencil_clear_count;
            notify(Gx2Event::clear_depth_stencil);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetClearDepthStencil",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t address = cpu.gpr[3];
            memory_.validate_range(address, kDepthBufferSize, cpu.pc,
                                   MemoryAccess::write);
            write_be32(memory_, address + 0x88,
                       float_arguments<1>(cpu)[0], cpu.pc);
            write_be32(memory_, address + 0x8C, cpu.gpr[4] & 0xFFu, cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitColorBufferRegs",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t address = cpu.gpr[3];
            memory_.validate_range(address, kColorBufferSize, cpu.pc,
                                   MemoryAccess::write);
            const LatteSurfaceDescriptor surface{
                read_be32(memory_, address + 0x00, cpu.pc),
                read_be32(memory_, address + 0x04, cpu.pc),
                read_be32(memory_, address + 0x08, cpu.pc),
                read_be32(memory_, address + 0x0C, cpu.pc),
                read_be32(memory_, address + 0x10, cpu.pc),
                read_be32(memory_, address + 0x14, cpu.pc),
                read_be32(memory_, address + 0x18, cpu.pc),
                read_be32(memory_, address + 0x1C, cpu.pc),
                read_be32(memory_, address + 0x30, cpu.pc),
                read_be32(memory_, address + 0x34, cpu.pc)};
            const uint32_t view_mip =
                read_be32(memory_, address + 0x74, cpu.pc);
            const uint32_t first_slice =
                read_be32(memory_, address + 0x78, cpu.pc);
            const uint32_t num_slices =
                read_be32(memory_, address + 0x7C, cpu.pc);
            auto format = color_format(surface.format);
            uint32_t number_type = 0;
            switch (surface.format >> 8) {
            case 0: number_type = 0; break;
            case 1: number_type = 4; break;
            case 2: number_type = 1; break;
            case 3: number_type = 5; break;
            case 4: number_type = 6; break;
            case 8: number_type = 7; break;
            default: format.reset(); break;
            }
            uint32_t slices = 1;
            switch (surface.dim) {
            case 0:
            case 1: break;
            case 2:
            case 4:
            case 5: slices = std::max(1u, surface.depth); break;
            case 3: slices = std::max(6u, surface.depth); break;
            default: slices = 0; break;
            }
            if (!format || surface.aa > 3 ||
                view_mip >= std::max(surface.mip_levels, 1u) ||
                num_slices == 0 || slices == 0) {
                throw GuestFault("unsupported GX2 color buffer layout",
                                 address, kColorBufferSize, cpu.pc,
                                 MemoryAccess::read);
            }
            auto level_surface = surface;
            if (view_mip != 0) {
                level_surface.width =
                    std::max(1u, surface.width >> view_mip);
                if (surface.dim != 0 && surface.dim != 4) {
                    level_surface.height =
                        std::max(1u, surface.height >> view_mip);
                }
                if (surface.dim == 2) {
                    level_surface.depth =
                        std::max(1u, surface.depth >> view_mip);
                }
                level_surface.mip_levels = 1;
                if (surface.tile_mode >= 4 && surface.tile_mode != 16) {
                    level_surface.tile_mode = 0;
                }
            }
            const auto result =
                calculate_surface_size_and_alignment(level_surface);
            const auto* layout = std::get_if<LatteSurfaceLayout>(&result);
            if (layout == nullptr || layout->pitch < 8 ||
                (layout->pitch & 7u) != 0) {
                throw GuestFault("unsupported GX2 color buffer layout",
                                 address, kColorBufferSize, cpu.pc,
                                 MemoryAccess::read);
            }
            const uint64_t height_denominator =
                static_cast<uint64_t>(layout->pitch) * slices *
                format->bytes_per_element * (1u << surface.aa);
            if (height_denominator == 0 ||
                layout->image_size % height_denominator != 0) {
                throw GuestFault("unsupported GX2 color buffer layout",
                                 address, kColorBufferSize, cpu.pc,
                                 MemoryAccess::read);
            }
            const uint32_t pitch_tiles = layout->pitch / 8u;
            const uint64_t aligned_height =
                layout->image_size / height_denominator;
            const uint64_t slice_tiles =
                static_cast<uint64_t>(layout->pitch) * aligned_height / 64u;
            const uint64_t last_slice =
                static_cast<uint64_t>(first_slice) + num_slices - 1u;
            if (pitch_tiles > 0x400 || slice_tiles == 0 ||
                slice_tiles > 0x100000 || last_slice > 0x7FF) {
                throw GuestFault("GX2 color buffer register overflow",
                                 address, kColorBufferSize, cpu.pc,
                                 MemoryAccess::read);
            }
            const uint32_t size = (pitch_tiles - 1u) |
                                  (static_cast<uint32_t>(slice_tiles - 1u)
                                   << 10);
            const uint32_t component_swap =
                format->register_format == 12 ||
                        format->register_format == 27
                    ? 2
                    : 0;
            const uint32_t format_type = surface.format >> 8;
            const uint32_t blend_bypass =
                format_type == 1 || surface.format == 0x11 ||
                        surface.format == 0x811 ||
                        surface.format == 0x81C
                    ? 1
                    : 0;
            const uint32_t source_format =
                format_type == 1 ? 1 : format->source_format;
            const uint32_t info =
                (format->register_format << 2) |
                ((layout->tile_mode & 0xFu) << 8) |
                (number_type << 12) | (component_swap << 16) |
                (blend_bypass << 22) | ((format_type == 8) << 25) |
                (source_format << 27);
            const uint32_t view =
                layout->tile_mode == 16
                    ? 0
                    : first_slice |
                          (static_cast<uint32_t>(last_slice) << 13);
            write_be32(memory_, address + 0x88, size, cpu.pc);
            write_be32(memory_, address + 0x8C, info, cpu.pc);
            write_be32(memory_, address + 0x90, view, cpu.pc);
            write_be32(memory_, address + 0x94, 0, cpu.pc);
            return HleAction::return_to_lr;
        });
    const auto set_color_buffer =
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t address = cpu.gpr[3];
            const uint32_t target = cpu.gpr[4];
            if (target >= state_.color_buffers.size()) {
                throw GuestFault("invalid GX2 render target", target, 4,
                                 cpu.pc, MemoryAccess::read);
            }
            memory_.validate_range(address, kColorBufferSize, cpu.pc,
                                   MemoryAccess::read);
            state_.color_buffers[target] = {true, {address, target}};
            if (cb_trace_on(state_.swap_count))
                std::fprintf(stderr, "CBT draw=%llu SetColorBuffer t=%u desc=%08X image=%08X lr=%08X\n",
                             static_cast<unsigned long long>(state_.draw_count), target, address,
                             memory_.read32(address + 0x24, cpu.pc), cpu.lr);
            return HleAction::return_to_lr;
        };
    runtime.register_handler(
        "gx2", "GX2SetColorBufferRegs", set_color_buffer);
    runtime.register_handler(
        "gx2", "GX2SetColorBuffer", set_color_buffer);
    runtime.register_handler(
        "gx2", "GX2SetBlendConstantColor",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto args = float_arguments<4>(cpu);
            state_.blend_constant = {true, args};
            return HleAction::return_to_lr;
        });
    if (blend_constant_enabled()) {
        // wwhd5 NWIIU_BLEND_CONSTANT: the register form (CB_BLEND_RED..ALPHA
        // as float words); without the gate it stays a no-op stub below.
        runtime.register_handler(
            "gx2", "GX2SetBlendConstantColorReg",
            [this](CPUContext& cpu, GuestMemory&) {
                memory_.validate_range(cpu.gpr[3], kGx2BlendConstantColorRegSize, cpu.pc,
                                       MemoryAccess::read);
                std::array<uint32_t, 4> words{};
                for (uint32_t i = 0; i < 4; ++i)
                    words[i] = read_be32(memory_, cpu.gpr[3] + i * 4, cpu.pc);
                state_.blend_constant = {true, words};
                return HleAction::return_to_lr;
            });
    }
    runtime.register_handler(
        "gx2", "GX2InitColorControlReg",
        [](CPUContext& cpu, GuestMemory& mem) {
            const auto& a = cpu.gpr;
            mem.write32(a[3], (a[6] ? 2u : 0u) | (a[7] ? 0u : 16u) |
                ((a[5] & 255u) << 8) | ((a[4] & 255u) << 16), cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitBlendControlReg",
        [this](CPUContext& cpu, GuestMemory& mem) {
            const auto a = integer_arguments<9>(cpu, mem, stack_arg_offset_);
            mem.validate_range(a[0], 8, cpu.pc, MemoryAccess::write);
            mem.write32(a[0], a[1], cpu.pc);
            mem.write32(a[0]+4, (a[2]&31u) | ((a[4]&7u)<<5) | ((a[3]&31u)<<8) |
                ((a[6]&31u)<<16) | ((a[8]&7u)<<21) | ((a[7]&31u)<<24) |
                (a[5] ? 1u<<29 : 0u), cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitAlphaTestReg",
        [](CPUContext& cpu, GuestMemory& mem) {
            mem.validate_range(cpu.gpr[3], 8, cpu.pc, MemoryAccess::write);
            mem.write32(cpu.gpr[3], (cpu.gpr[4] ? 8u : 0u) | (cpu.gpr[5]&7u), cpu.pc);
            mem.write32(cpu.gpr[3]+4, float_arguments<1>(cpu)[0], cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitDepthStencilControlReg",
        [this](CPUContext& cpu, GuestMemory& mem) {
            const auto a = integer_arguments<14>(cpu, mem, stack_arg_offset_);
            constexpr unsigned shifts[]{1,2,4,0,7,8,14,17,11,20,26,29,23};
            uint32_t word = 0;
            for (unsigned i = 0; i < 13; ++i)
                word |= (a[i+1] & ((i == 2 || i >= 5) ? 7u : 1u)) << shifts[i];
            mem.write32(a[0], word, cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitPolygonControlReg",
        [this](CPUContext& cpu, GuestMemory& mem) {
            const auto a = integer_arguments<10>(cpu, mem, stack_arg_offset_);
            mem.write32(a[0], ((a[1]&1u)<<2) | (a[2]&1u) | ((a[3]&1u)<<1) |
                ((a[4]&3u)<<3) | ((a[5]&7u)<<5) | ((a[6]&7u)<<8) |
                ((a[7]&1u)<<11) | ((a[8]&1u)<<12) | ((a[9]&1u)<<13), cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitScissorReg",
        [](CPUContext& cpu, GuestMemory& mem) {
            const auto& a = cpu.gpr;
            mem.validate_range(a[3], 8, cpu.pc, MemoryAccess::write);
            mem.write32(a[3], 0x80000000u | (a[4]&0x7fffu) | ((a[5]&0x7fffu)<<16), cpu.pc);
            mem.write32(a[3]+4, ((a[4]+a[6])&0x7fffu) | (((a[5]+a[7])&0x7fffu)<<16), cpu.pc);
            return HleAction::return_to_lr;
        });
    // Both APIs unpack the register block, including the top-left window
    // offset flag. Getting a saved scissor must not change the active one.
    const auto read_scissor = [](CPUContext& cpu, GuestMemory& mem) {
        mem.validate_range(cpu.gpr[3], 8, cpu.pc, MemoryAccess::read);
        const auto tl = mem.read32(cpu.gpr[3], cpu.pc);
        const auto br = mem.read32(cpu.gpr[3]+4, cpu.pc);
        const auto x = tl&0x7fffu, y = (tl>>16)&0x7fffu;
        return std::array<uint32_t, 4>{x, y, std::max(x, br & 0x7fffu) - x,
                                        std::max(y, (br >> 16) & 0x7fffu) - y};
    };
    runtime.register_handler(
        "gx2", "GX2GetScissorReg",
        [read_scissor](CPUContext& cpu, GuestMemory& mem) {
            const auto values = read_scissor(cpu, mem);
            for (size_t i = 0; i < values.size(); ++i) {
                if (const auto out = cpu.gpr[4 + i]) mem.write32(out, values[i], cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetScissorReg",
        [this, read_scissor](CPUContext& cpu, GuestMemory& mem) {
            state_.scissor = {true, read_scissor(cpu, mem)};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitViewportReg",
        [](CPUContext& cpu, GuestMemory& mem) {
            const auto a = float_arguments<6>(cpu);
            const auto f = [&](int i) { return std::bit_cast<float>(a[i]); };
            const float sx = f(2)*0.5f, sy = -f(3)*0.5f;
            const float z = (f(5)-f(4))*0.5f;
            // PA_CL_VPORT scale/offset pairs, guard bands and depth range.
            const float values[]{sx, f(0)+sx, sy, f(1)-sy, z, f(4)+z,
                                 1.f, 1.f, 1.f, 1.f, f(4), f(5)};
            mem.validate_range(cpu.gpr[3], sizeof(values), cpu.pc, MemoryAccess::write);
            for (unsigned i = 0; i < 12; ++i)
                mem.write32(cpu.gpr[3]+4*i, std::bit_cast<uint32_t>(values[i]), cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetViewportReg",
        [this](CPUContext& cpu, GuestMemory& mem) {
            mem.validate_range(cpu.gpr[3], 48, cpu.pc, MemoryAccess::read);
            const auto f = [&](unsigned i) {
                return std::bit_cast<float>(mem.read32(cpu.gpr[3]+4*i, cpu.pc));
            };
            state_.viewport = {true, {std::bit_cast<uint32_t>(f(1)-f(0)),
                std::bit_cast<uint32_t>(f(3)+f(2)), std::bit_cast<uint32_t>(2*f(0)),
                std::bit_cast<uint32_t>(-2*f(2)), mem.read32(cpu.gpr[3]+40, cpu.pc),
                mem.read32(cpu.gpr[3]+44, cpu.pc)}};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetViewport",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.viewport = {true, float_arguments<6>(cpu)};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetScissor",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.scissor = {true, integer_arguments<4>(cpu, memory_)};
            return HleAction::return_to_lr;
        });
    // GX2SetRasterizerClipControl(rasterizerEnable, zClipEnable) keeps
    // half-Z off; ...Ex(rasterizerEnable, zClipEnable, halfZClip) sets it.
    runtime.register_handler(
        "gx2", "GX2SetRasterizerClipControl",
        [this](CPUContext&, GuestMemory&) {
            state_.clip_half_z = false;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetRasterizerClipControlEx",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.clip_half_z = (cpu.gpr[5] & 1u) != 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetAlphaTest",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto reference = float_arguments<1>(cpu);
            state_.alpha_test =
                {true, {cpu.gpr[3], cpu.gpr[4], reference[0]}};
            if (alpha_log_window(state_.draw_count))
                std::fprintf(stderr, "ALPHA-SET GX2SetAlphaTest en=%u func=%u draws=%llu lr=%08X\n",
                             cpu.gpr[3], cpu.gpr[4], static_cast<unsigned long long>(state_.draw_count), cpu.lr);
            return HleAction::return_to_lr;
        });
    // asa (Unity): register-struct initialisers and two queries (Cemu GX2_State /
    // GX2_Surface / GX2_Command). Unstubbed, the zeroed CB_TARGET_MASK disabled
    // every colour write (a uniform cleared screen).
    runtime.register_handler(
        "gx2", "GX2InitTargetChannelMasksReg",
        [this](CPUContext& cpu, GuestMemory&) {
            // reg in r3, t0..t6 in r4..r10, t7 in the first stack argument (sp+8).
            uint32_t mask = 0;
            for (uint32_t i = 0; i < 7; ++i) mask |= (cpu.gpr[4 + i] & 0xFu) << (4 * i);
            mask |= (memory_.read32(cpu.gpr[1] + 8, cpu.pc) & 0xFu) << 28;
            memory_.write32(cpu.gpr[3], mask, cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2InitPolygonOffsetReg",
        [this](CPUContext& cpu, GuestMemory&) {
            // (reg, frontOffset, frontScale, backOffset, backScale, clamp) in f1..f5; the
            // words GX2SetPolygonOffsetReg reads: FRONT_SCALE x16, FRONT_OFFSET, BACK_SCALE x16,
            // BACK_OFFSET, CLAMP (float32 bit patterns, poly_offset_from_reg's inverse).
            const auto f = [&cpu](uint32_t n) {
                return static_cast<float>(std::bit_cast<double>(cpu.fpr[n][0]));
            };
            const std::array<float, 5> words{f(2) * 16.0f, f(1), f(4) * 16.0f, f(3), f(5)};
            for (uint32_t i = 0; i < 5; ++i)
                memory_.write32(cpu.gpr[3] + 4 * i, std::bit_cast<uint32_t>(words[i]), cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetRetiredTimeStamp", [this](CPUContext& cpu, GuestMemory&) {
            // Non-blocking like the hardware query: report what is retired. A guest that polls
            // the same answer 3 times in a row is spinning; then retire everything submitted
            // through the same fence as GX2WaitTimeStamp (a per-frame throttle poll never fences).
            constexpr uint32_t kRetiredSpinPolls = 3;
            if (state_.retired_timestamp < state_.submitted_timestamp) {
                retired_poll_repeats_ = retired_poll_value_ == state_.retired_timestamp
                                            ? retired_poll_repeats_ + 1 : 1;
                retired_poll_value_ = state_.retired_timestamp;
                if (retired_poll_repeats_ >= kRetiredSpinPolls) {
                    live_frame_fence(rthread::kFenceDrawDone, false);
                    state_.retired_timestamp = state_.submitted_timestamp;
                    retired_poll_repeats_ = 0;
                }
            }
            cpu.gpr[3] = static_cast<uint32_t>(state_.retired_timestamp >> 32);
            cpu.gpr[4] = static_cast<uint32_t>(state_.retired_timestamp);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetSurfaceMipPitch",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t surface = cpu.gpr[3];
            const uint32_t level = cpu.gpr[4];
            const uint32_t pitch = read_be32(memory_, surface + 0x3C, cpu.pc);
            if (level == 0) {
                cpu.gpr[3] = pitch;
                return HleAction::return_to_lr;
            }
            const auto mip = latte_mip_level_layout(read_be32(memory_, surface + 0x30, cpu.pc),
                                                    read_be32(memory_, surface + 0x14, cpu.pc),
                                                    read_be32(memory_, surface + 0x04, cpu.pc),
                                                    read_be32(memory_, surface + 0x08, cpu.pc), level);
            // KNOWN GAP (asa review 3): AddrLib/Cemu round levels > 0 up to powers of two
            // (ComputeMipLevelDimensions / _ComputeSurfaceInfo* NextPow2), drop thick to thin under 4
            // slices and refuse 1D MSAA; latte_surface.cpp does none of these yet, so non-power-of-two,
            // 3D thick and array chains can differ here and in GX2CalcSurfaceSizeAndAlignment offsets.
            cpu.gpr[3] = mip ? mip->pitch : std::max<uint32_t>(pitch >> level, 1u);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetTargetChannelMasksReg",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto mask = memory_.read32(cpu.gpr[3], cpu.pc);
            state_.cb_target_mask = mask;
            state_.target_channel_masks.valid = true;
            for (unsigned i = 0; i < 8; ++i)
                state_.target_channel_masks.args[i] = (mask >> (4 * i)) & 15;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetTargetChannelMasks",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto args = integer_arguments<8>(cpu, memory_);
            state_.target_channel_masks = {true, args};
            {
                uint32_t mask = 0;  // CB_TARGET_MASK, 4 bits per target
                for (uint32_t i = 0; i < 8; ++i) mask |= (args[i] & 0xFu) << (4 * i);
                state_.cb_target_mask = mask;
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetAlphaToMask",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto args = integer_arguments<2>(cpu, memory_);
            state_.alpha_to_mask = {true, args};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetupContextStateEx",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto address = cpu.gpr[3];
            const auto flags = cpu.gpr[4];
            memory_.validate_range(address, kContextStateSize, cpu.pc,
                                   MemoryAccess::write);

            auto pending = state_;
            apply_default_state(pending);
            if (context_regs_enabled()) {
                gx2ctx::default_latte_mirrors(pending);  // GX2SetDefaultState's CB registers
            }
            pending.context_setup = {true, {address, flags}};

            clear_range(memory_, address, kContextStateSize, cpu.pc);
            write_be32(memory_, address + kContextProfilingOffset,
                       (flags & 1u) != 0, cpu.pc);
            if ((flags & 2u) == 0) {
                write_be16(memory_, address + kContextDisplayListOffset,
                           static_cast<uint16_t>(Gx2Opcode::load_context),
                           cpu.pc);
                write_be16(memory_, address + kContextDisplayListOffset + 2, 1,
                           cpu.pc);
                write_be32(memory_, address + kContextDisplayListOffset + 4,
                           address, cpu.pc);
                write_be32(memory_, address + kContextDisplayListSizeOffset, 8,
                           cpu.pc);
            }
            if (context_regs_enabled()) {
                context_shadow_.set_targets(context_regs_targets());
                context_shadow_.setup(address, state_);  // leave the old context first
                state_ = pending;
                context_shadow_.setup(address, state_);  // the new one holds the defaults
            } else {
                state_ = pending;
            }
            return HleAction::return_to_lr;
        });
    // Reg variants apply the Latte register word (payload copied for
    // display-list replay, see register_display_list_handler).
    runtime.register_handler(
        "gx2", "GX2SetBlendControlReg",
        [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] != 0) {
                const uint32_t index = memory_.read32(cpu.gpr[3], cpu.pc);
                if (index == 0) {
                    state_.cb_blend0_control =
                        memory_.read32(cpu.gpr[3] + 4, cpu.pc);
                }
                if (index < state_.cb_blend_words.size()) {
                    state_.cb_blend_words[index] =
                        memory_.read32(cpu.gpr[3] + 4, cpu.pc);
                    state_.cb_blend_set |= static_cast<uint8_t>(1u << index);
                }
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetColorControlReg",
        [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] != 0) {
                state_.cb_color_control = memory_.read32(cpu.gpr[3], cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    // internal command used to re-issue blend registers decoded from
    // raw PM4 display lists (r3=blend0, r4=color_control, r5=target_mask,
    // r6=valid bits).
    runtime.register_handler(
        "gx2", "NWIIU_SetLatteBlendRegs",
        [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[6] & 1u) {
                state_.cb_blend0_control = cpu.gpr[3];
                state_.cb_blend_words[0] = cpu.gpr[3];
                state_.cb_blend_set |= 1u;
            }
            if (cpu.gpr[6] & 2u) state_.cb_color_control = cpu.gpr[4];
            if (cpu.gpr[6] & 4u) state_.cb_target_mask = cpu.gpr[5];
            return HleAction::return_to_lr;
        });
    // internal command: CB_BLENDn_CONTROL (n >= 1) decoded from raw PM4
    // display lists (r3 = target index, r4 = register word); pmfix3.
    runtime.register_handler(
        "gx2", "NWIIU_SetLatteBlendTarget",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t index = cpu.gpr[3];
            if (index < state_.cb_blend_words.size()) {
                state_.cb_blend_words[index] = cpu.gpr[4];
                state_.cb_blend_set |= static_cast<uint8_t>(1u << index);
            }
            return HleAction::return_to_lr;
        });
    // internal command: SX_ALPHA_TEST_CONTROL / SX_ALPHA_REF decoded from raw
    // PM4 display lists (r3=control, r4=ref float bits, r5=valid bits).
    runtime.register_handler(
        "gx2", "NWIIU_SetLatteAlphaTest",
        [this](CPUContext& cpu, GuestMemory&) {
            auto args = state_.alpha_test.args;
            if (cpu.gpr[5] & 1u) {
                args[0] = (cpu.gpr[3] >> 3) & 1u;  // ALPHA_TEST_ENABLE
                args[1] = cpu.gpr[3] & 7u;         // ALPHA_FUNC
            }
            if (cpu.gpr[5] & 2u) args[2] = cpu.gpr[4];
            state_.alpha_test = {true, args};
            if (alpha_log_window(state_.draw_count))
                std::fprintf(stderr, "ALPHA-SET DLreg ctl=%08X valid=%u en=%u func=%u draws=%llu\n",
                             cpu.gpr[3], cpu.gpr[5], args[0], args[1],
                             static_cast<unsigned long long>(state_.draw_count));
            return HleAction::return_to_lr;
        });
    // pmfix F4 (NWIIU_STATE_REGS=1): Latte register words behind a pointer
    // (display-list payload copy on replay). Without the gate they stay the
    // no-ops they always were (registered below).
    runtime.register_handler(
        "gx2", "GX2SetDepthStencilControlReg",
        [this](CPUContext& cpu, GuestMemory&) {
            if (state_regs_on() && cpu.gpr[3] != 0) {
                state_.depth_stencil = {true, decode_depth_stencil_reg(
                                                  memory_.read32(cpu.gpr[3], cpu.pc))};
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetPolygonControlReg",
        [this](CPUContext& cpu, GuestMemory&) {
            if (state_regs_on() && cpu.gpr[3] != 0) {
                state_.polygon_control = {true, decode_polygon_control_reg(
                                                    memory_.read32(cpu.gpr[3], cpu.pc))};
            }
            if (polyofs_log_on() && cpu.gpr[3] != 0) {  // PA_SU_SC_MODE_CNTL bits 11-13
                const uint32_t w = memory_.read32(cpu.gpr[3], cpu.pc);
                polyofs_log("GX2SetPolygonControlReg(offset enables 11-13)",
                            {static_cast<double>((w >> 11) & 1u), static_cast<double>((w >> 12) & 1u),
                             static_cast<double>((w >> 13) & 1u)});
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetAlphaTestReg",
        [this](CPUContext& cpu, GuestMemory&) {
            if (state_regs_on() && cpu.gpr[3] != 0) {
                const auto decoded =
                    decode_alpha_test_reg(memory_.read32(cpu.gpr[3], cpu.pc));
                state_.alpha_test = {
                    true,
                    {decoded.enable, decoded.func,
                     memory_.read32(cpu.gpr[3] + 4, cpu.pc)}};
            }
            if (alpha_log_window(state_.draw_count))
                std::fprintf(stderr, "ALPHA-SET GX2SetAlphaTestReg ptr=%08X word=%08X regs_on=%d draws=%llu\n",
                             cpu.gpr[3], cpu.gpr[3] ? memory_.read32(cpu.gpr[3], cpu.pc) : 0u,
                             state_regs_on() ? 1 : 0, static_cast<unsigned long long>(state_.draw_count));
            return HleAction::return_to_lr;
        });
    // ---- tphd-gx2: the Twilight Princess HD gx2 imports no other title used ----
    // GX2SetClearDepth / GX2SetClearStencil: like GX2SetClearDepthStencil, one
    // field each (Cemu GX2_Blit.cpp; DB_DEPTH_CLEAR / DB_STENCIL_CLEAR only).
    runtime.register_handler(
        "gx2", "GX2SetClearDepth",
        [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[3], kDepthBufferSize, cpu.pc, MemoryAccess::write);
            write_be32(memory_, cpu.gpr[3] + 0x88, float_arguments<1>(cpu)[0], cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetClearStencil",
        [this](CPUContext& cpu, GuestMemory&) {
            memory_.validate_range(cpu.gpr[3], kDepthBufferSize, cpu.pc, MemoryAccess::write);
            write_be32(memory_, cpu.gpr[3] + 0x8C, cpu.gpr[4] & 0xFFu, cpu.pc);
            return HleAction::return_to_lr;
        });
    // Cemu GX2_Misc.cpp: the swap interval set last; the GPU timeout is 1000.
    runtime.register_handler(
        "gx2", "GX2GetSwapInterval",
        [this](CPUContext& cpu, GuestMemory&) {
            // nx30: the game reads back what it set, not the target-fps floor.
            cpu.gpr[3] = guest_swap_interval_;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetGPUTimeout",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0x3E8;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2SetTVGamma",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.tv_gamma = {true, {float_arguments<1>(cpu)[0], 0}};
            return HleAction::return_to_lr;
        });
    // MSAA is not modelled by the renderer (surfaces with aa != 0 are refused):
    // the mode is kept for diagnostics only.
    runtime.register_handler(
        "gx2", "GX2SetAAMode",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.aa_mode = cpu.gpr[3];
            return HleAction::return_to_lr;
        });
    // Decaf gx2_misc.cpp: params 0 hang state (read only), 1 hang response,
    // 2 hang-reset swap timeout, 3 hang-reset swaps out of sync; Set returns
    // TRUE for 1..3 (response <= 2), Get returns the value or -1.
    runtime.register_handler(
        "gx2", "GX2SetMiscParam",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t param = cpu.gpr[3], value = cpu.gpr[4];
            const bool ok = param >= 1 && param <= 3 && (param != 1 || value <= 2);
            if (ok) state_.misc_params[param] = value;
            cpu.gpr[3] = ok ? 1 : 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2GetMiscParam",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t param = cpu.gpr[3];
            cpu.gpr[3] = param <= 3 ? state_.misc_params[param] : 0xFFFFFFFFu;
            return HleAction::return_to_lr;
        });
    // Debug / resource-tracking entry points: nothing tracked, nothing printed.
    for (const char* symbol : {"GX2PrintGPUStatus", "GX2TempDumpResources", "GX2SetHiStencilInfo"}) {
        runtime.register_handler(
            "gx2", symbol, [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    }
    runtime.register_handler(
        "gx2", "GX2TempGetResourceCount",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RGetDebugOptions",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // GX2R allocations run the registered callbacks on the requesting thread.
    runtime.register_handler(
        "gx2", "GX2RSetAllocator",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.gx2r_allocator = {true, {cpu.gpr[3], cpu.gpr[4]}};
            return HleAction::return_to_lr;
        });
    // GX2CopySurfaceEx(src, srcMip, srcSlice, dst, dstMip, dstSlice, numRects,
    // srcRects, dstPoints): Cemu GX2_Surface_Copy.cpp copies only a rect that
    // covers the whole source (as GX2CopySurface: same r3..r8 layout, so the
    // same GPU / guest-memory paths run); other rects are skipped and logged.
    runtime.register_handler(
        "gx2", "GX2CopySurfaceEx",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t count = cpu.gpr[9], rects = cpu.gpr[10];
            bool full = false;
            if (count != 0 && count <= 64 && rects != 0) {
                memory_.validate_range(cpu.gpr[3], kCopySurfaceDescriptorSize, cpu.pc,
                                       MemoryAccess::read);
                memory_.validate_range(rects, count * 16, cpu.pc, MemoryAccess::read);
                const int64_t width = read_be32(memory_, cpu.gpr[3] + 0x04, cpu.pc);
                const int64_t height = read_be32(memory_, cpu.gpr[3] + 0x08, cpu.pc);
                for (uint32_t i = 0; i < count && !full; ++i) {
                    const auto v = [&](uint32_t k) {
                        return static_cast<int64_t>(static_cast<int32_t>(
                            read_be32(memory_, rects + i * 16 + k * 4, cpu.pc)));
                    };
                    full = v(0) == 0 && v(1) == 0 && v(2) == width && v(3) == height;
                }
            }
            if (!full) {
                static std::atomic<uint32_t> logged{0};
                if (logged.fetch_add(1, std::memory_order_relaxed) < 8) {
                    std::fprintf(stderr,
                                 "GX2-COPYSURFACEEX skipped: %u rect(s) not covering the source "
                                 "src=%08X dst=%08X pc=%08X\n",
                                 count, cpu.gpr[3], cpu.gpr[6], cpu.pc);
                }
                return HleAction::return_to_lr;
            }
            if (surface_op({Gx2SurfaceOp::Kind::copy, cpu.gpr[3], cpu.gpr[6], 0,
                            cpu.gpr[4] | cpu.gpr[5] | cpu.gpr[7] | cpu.gpr[8],
                            {cpu.gpr[4], cpu.gpr[5], cpu.gpr[7], cpu.gpr[8]}, cpu.pc})) {
                return HleAction::return_to_lr;
            }
            flush_lazy_scan_all();
            copy_surface(memory_, cpu);
            return HleAction::return_to_lr;
        });
    // GX2AllocateTilingApertureEx(surface, level, slice, endian, *handle,
    // *address) / GX2FreeTilingAperture(handle), Cemu GX2_TilingAperture.cpp:
    // the level is detiled into a linear window (row stride = level pitch) at
    // 0xE8000000 (32 MB, the DC-invalid range); free writes it back tiled when
    // the CPU changed it (a read-only peek, e.g. a depth readout, leaves the
    // surface untouched, like Cemu's write-skip). Up to 32 apertures. A layout
    // the runtime cannot tile still gets a zeroed window (never written back),
    // so the caller never dereferences a missing address. The window holds the
    // guest-memory bytes: a GPU-resident target is as fresh as its last
    // readback (NWIIU_RT_READBACK).
    runtime.register_handler(
        "gx2", "GX2AllocateTilingApertureEx",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t surface = cpu.gpr[3], level = cpu.gpr[4], slice = cpu.gpr[5];
            const uint32_t handle_out = cpu.gpr[7], address_out = cpu.gpr[8];
            const auto geometry = aperture_geometry(memory_, surface, level, slice, cpu.pc);
            uint32_t size = 0;
            if (geometry) {
                size = geometry->pitch * geometry->height * geometry->bytes_per_element;
            } else {
                size = std::max<uint32_t>(read_be32(memory_, surface + 0x20, cpu.pc), 0x1000);
                static std::atomic<uint32_t> logged{0};
                if (logged.fetch_add(1, std::memory_order_relaxed) < 8) {
                    std::fprintf(stderr,
                                 "GX2-APERTURE unsupported layout surface=%08X level=%u slice=%u "
                                 "mode=%u format=%X: zeroed window\n",
                                 surface, level, slice, read_be32(memory_, surface + 0x30, cpu.pc),
                                 read_be32(memory_, surface + 0x14, cpu.pc));
                }
            }
            size = (size + 0xFFFu) & ~0xFFFu;
            // first fit, 4 KB aligned, among the live windows
            uint32_t slot = 32, offset = 0;
            for (uint32_t i = 0; i < apertures_.size() && slot == 32; ++i) {
                if (!apertures_[i].used) slot = i;
            }
            bool placed = false;
            while (slot != 32 && !placed && uint64_t{offset} + size <= kTilingApertureSize) {
                placed = true;
                for (const auto& a : apertures_) {
                    if (!a.used) continue;
                    const uint32_t start = a.address - kTilingApertureBase;
                    if (offset < start + a.size && start < offset + size) {
                        offset = (start + a.size + 0xFFFu) & ~0xFFFu;
                        placed = false;
                    }
                }
            }
            if (slot == 32 || !placed || size == 0) {
                std::fprintf(stderr, "GX2-APERTURE exhausted (32 windows / 32 MB) size=%u\n", size);
                if (handle_out != 0) write_be32(memory_, handle_out, 0xFFFFFFFFu, cpu.pc);
                if (address_out != 0) write_be32(memory_, address_out, 0, cpu.pc);
                return HleAction::return_to_lr;
            }
            try {
                memory_.validate_range(kTilingApertureBase, kTilingApertureSize, cpu.pc,
                                       MemoryAccess::write);
            } catch (const GuestFault&) {
                memory_.map(kTilingApertureBase, kTilingApertureSize, {true, true, false});
            }
            auto& a = apertures_[slot];
            a = {};
            a.used = true;
            a.address = kTilingApertureBase + offset;
            a.size = size;
            std::vector<uint8_t> linear(size, 0);
            if (geometry) {
                flush_lazy_scan_all();
                a.image = geometry->image;
                a.image_size = geometry->image_size;
                a.pitch = geometry->pitch;
                a.width = geometry->width;
                a.height = geometry->height;
                a.mode = geometry->mode;
                a.swizzle = geometry->swizzle;
                a.bytes_per_element = geometry->bytes_per_element;
                std::vector<uint8_t> tiled(geometry->image_size);
                memory_.read_bytes(geometry->image, tiled, cpu.pc);
                static const bool fast =
                    aperture::fast_enabled(NWII_CACHED_GETENV("NWIIU_APERTURE_FAST"));
                if (fast) {
                    const ApertureGeometry& g = *geometry;
                    aperture_detiler_.run(
                        {g.image, g.image_size, g.pitch, g.width, g.height, g.mode,
                         g.swizzle, g.bytes_per_element},
                        tiled, linear, [&g](uint32_t x, uint32_t y) {
                            return uint64_t{surface_pixel_offset(
                                x, y, g.pitch, g.mode, g.swizzle, g.bytes_per_element)};
                        });
                    const auto& st = aperture_detiler_.stats();
                    if (st.calls == 1 || st.calls - aperture_stats_logged_ >= 600) {
                        aperture_stats_logged_ = st.calls;
                        std::fprintf(stderr,
                                     "GX2-APERTURE-FAST calls=%llu reused=%llu planned=%llu "
                                     "plans=%llu last=%08X %ux%u pitch=%u mode=%u swz=%X "
                                     "bpe=%u (NWIIU_APERTURE_FAST=1)\n",
                                     static_cast<unsigned long long>(st.calls),
                                     static_cast<unsigned long long>(st.reused),
                                     static_cast<unsigned long long>(st.planned),
                                     static_cast<unsigned long long>(st.plans_built),
                                     st.last.image, st.last.width, st.last.height,
                                     st.last.pitch, st.last.mode, st.last.swizzle,
                                     st.last.bytes_per_element);
                    }
                } else {
                    aperture_copy(*geometry, tiled, linear, true);
                }
            }
            memory_.write_bytes(a.address, linear, cpu.pc);
            a.handed_out = std::move(linear);
            if (handle_out != 0) write_be32(memory_, handle_out, slot, cpu.pc);
            if (address_out != 0) write_be32(memory_, address_out, a.address, cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2FreeTilingAperture",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t handle = cpu.gpr[3];
            if (handle >= apertures_.size() || !apertures_[handle].used) {
                return HleAction::return_to_lr;  // Cemu: "invalid handle", ignored
            }
            auto& a = apertures_[handle];
            if (a.image != 0) {
                std::vector<uint8_t> linear(a.size);
                memory_.read_bytes(a.address, linear, cpu.pc);
                if (linear != a.handed_out) {
                    const ApertureGeometry g{a.image, a.image_size, a.pitch, a.width, a.height,
                                             a.mode, a.swizzle, a.bytes_per_element};
                    std::vector<uint8_t> tiled(a.image_size);
                    memory_.read_bytes(a.image, tiled, cpu.pc);
                    aperture_copy(g, tiled, linear, false);
                    flush_lazy_scan_all();
                    memory_.write_bytes(a.image, tiled, cpu.pc);
                }
            }
            a = {};
            return HleAction::return_to_lr;
        });
    for (const char* symbol :
         {"GX2SetBlendConstantColorReg", "GX2SetGeometrySampler",
          "GX2SetGeometrySamplerBorderColor", "GX2SetGeometryShader",
          "GX2SetGeometryShaderInputRingBuffer",
          "GX2SetGeometryShaderOutputRingBuffer", "GX2SetGeometryTexture",
          "GX2SetLineWidth", "GX2SetPixelSamplerBorderColor",
          "GX2SetPointSize",
          // pushmo 12-31: the register-struct forms of the three above (same no-op).
          "GX2SetLineWidthReg", "GX2SetPointLimitsReg", "GX2SetPointSizeReg",
          // (GX2SetVertexSampler has its own handler above: NWIIU_VS_SAMPLER, a no-op with the word off.)
          "GX2SetVertexSamplerBorderColor"}) {
        // wwhd5: real handler registered above when NWIIU_BLEND_CONSTANT is on
        if (blend_constant_enabled() &&
            std::string_view(symbol) == "GX2SetBlendConstantColorReg") {
            continue;
        }
        // macyoshi-gs NWIIU_GS_EMU (gx2_gs_emu.h): GX2SetGeometryShader(gs) binds the
        // object (the renderer reads its registers, GS and copy programs at the
        // draw). Same registration slot either way; word off = the no-op as before.
        if (std::string_view(symbol) == "GX2SetGeometryShader") {
            runtime.register_handler("gx2", symbol, [this](CPUContext& cpu, GuestMemory&) {
                if (!gsemu::enabled()) return HleAction::return_to_lr;
                gsemu::g_set_shader_calls.fetch_add(1, std::memory_order_relaxed);
                if (cpu.gpr[3] != 0)
                    memory_.validate_range(cpu.gpr[3], gsemu::kGsObjectSize, cpu.pc, MemoryAccess::read);
                state_.geometry_shader_address = cpu.gpr[3];
                state_.geometry_pm4 = cpu.gpr[3] != 0 && cpu.gpr[4] == gsemu::kPm4BindMarker ? 1u : 0u;
                return HleAction::return_to_lr;
            });
            continue;
        }
        runtime.register_handler(
            "gx2", symbol,
            [](CPUContext&, GuestMemory&) {
                return HleAction::return_to_lr;
            });
    }
    // pushmo 12-31: the GX2Perf performance-counter API (debug/profiling only). No counters
    // exist here: one pass (a title drawing inside a per-pass loop still draws once);
    // every other call returns 0 (FALSE / no result) and writes nothing.
    runtime.register_handler(
        "gx2", "GX2PerfGetNumPasses", [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    for (const char* symbol :
         {"GX2PerfInit", "GX2PerfFree", "GX2PerfFrameStart", "GX2PerfFrameEnd",
          "GX2PerfPassStart", "GX2PerfPassEnd", "GX2PerfTagStart", "GX2PerfTagEnd",
          "GX2PerfTagEnable", "GX2PerfMetricEnable", "GX2PerfMetricsClear",
          "GX2PerfSetCollectionMethod",
          "GX2PerfGetResultByFrame", "GX2PerfGetResultByTagId"}) {
        runtime.register_handler(
            "gx2", symbol,
            [](CPUContext& cpu, GuestMemory&) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            });
    }
}
} // namespace nwii::runtime

namespace nwii::runtime {

uint32_t Gx2Runtime::set_guest_swap_interval(uint32_t interval) {
    guest_swap_interval_ = interval;
    const uint32_t eff = frametarget::effective_interval(interval, frame_target_floor_, frame_pinned_);
    if (pacer_ && state_.swap_interval != eff) pacer_->reset_phase();
    state_.swap_interval = eff;
    dynres::publish_intervals(eff, interval);  // nxscalectl reads the frame target; this is its one owner
    return eff;
}

// nx30: NWIIU_NX_TARGET_FPS=30|20 + the title's NWIIU_FRAME_PIN_<fps> row (runtime/frame_target.h).
// nxcadence: NWIIU_NX_CADENCE picks the row per interval N and wins over TARGET_FPS.
void Gx2Runtime::frame_target_on_swap(GuestMemory& memory) {
    if (frame_target_state_ == 0) {
        frame_target_state_ = 1;
        cadence_line_ = std::getenv("NWIIU_SWAP_PACE_STATS") != nullptr;
        const auto word = frametarget::parse_cadence(std::getenv("NWIIU_NX_CADENCE"));
        auto load = [](uint32_t fps, std::vector<frametarget::Word>& out) {
            const std::string key = "NWIIU_FRAME_PIN_" + std::to_string(fps);
            const char* row = std::getenv(key.c_str());
            if (row == nullptr || *row == '\0') return false;
            try {
                out = frametarget::parse_pin(row);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "FRAMETARGET %u fps row ignored: %s\n", fps, e.what());
                return false;
            }
            return true;
        };
        if (word.mode != 0) {
            const bool has30 = load(30, cadence_rows_[0]);
            const bool has20 = load(20, cadence_rows_[1]);
            const bool has15 = load(15, cadence_rows_[2]);
            const uint32_t max_n = has30 && has20 ? 4u : 2u;
            if (!has30 || (word.mode == 2 && word.n > max_n)) {
                std::fprintf(stderr, "cadence: ignored, this title lacks NWIIU_FRAME_PIN_30%s\n",
                             word.mode == 2 ? " / _20" : "");
                return;
            }
            cadence_has15_ = has15;
            if (!has15) cadence_rows_[2] = cadence_rows_[1];  // N=4 keeps the 20 step
            for (const auto& row : cadence_rows_)
                if (!row.empty()) cadence_known_.push_back(&row);
            cadence_mode_ = word.mode;
            cadence_ = word.mode == 2 ? frametarget::Cadence(word.n, word.n, word.n)
                                      : frametarget::Cadence(2, max_n, 2);
            cadence_line_ = true;
            cadence_setup(cadence_.n());
            std::fprintf(stderr, "cadence: on mode=%s N=%u rows=30%s%s\n", word.mode == 1 ? "auto" : "fixed",
                         cadence_.n(), has20 ? ",20" : "", has15 ? ",15" : "");
        } else {
            frame_target_fps_ = frametarget::parse_target_fps(std::getenv("NWIIU_NX_TARGET_FPS"));
            if (frame_target_fps_ == 0) return;
            if (!load(frame_target_fps_, frame_pin_)) {
                std::fprintf(stderr, "FRAMETARGET %u fps ignored: no NWIIU_FRAME_PIN_%u row for this title (a "
                                     "swap-interval floor alone would be slow motion)\n",
                             frame_target_fps_, frame_target_fps_);
                return;
            }
            frame_target_floor_ = frametarget::interval_floor(frame_target_fps_);
            std::fprintf(stderr, "FRAMETARGET on: %u fps, %zu pinned words, interval floor %u\n", frame_target_fps_,
                         frame_pin_.size(), frame_target_floor_);
        }
        frame_pace_t0_ns_ = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch()).count();
        frame_target_state_ = 2;
    }
    frame_target_apply(memory);
}

// Interval floor and row for N. True when the interval floor changed.
bool Gx2Runtime::cadence_setup(uint32_t n) {
    // A game interval slower than N (its own 20 mode) gets that interval's row, so step and interval agree.
    const uint32_t row_n = std::clamp(std::max(n, guest_swap_interval_), 2u, 4u);
    if (row_n != cadence_row_n_) {
        cadence_row_n_ = row_n;
        const auto& row = cadence_rows_[row_n - 2];
        frame_pin_ = row.empty() ? cadence_rows_[0] : row;
        // row fps: 30, 20, and 15 only when a _15 row exists (else N=4 keeps the 20 step).
        frame_step_s_ = row_n == 2 ? 1.0 / 30.0 : row_n == 4 && cadence_has15_ ? 1.0 / 15.0 : 1.0 / 20.0;
    }
    const bool changed = frame_target_floor_ != n;
    frame_target_floor_ = n;
    return changed;
}

void Gx2Runtime::frame_target_apply(GuestMemory& memory) {
    if (cadence_mode_ != 0) cadence_setup(cadence_.n());
    const auto out = frametarget::apply(
        frame_pin_,
        [&memory](uint32_t a, uint32_t& v) {
            try {
                v = memory.read32(a, 0);
                return true;
            } catch (const GuestFault&) {
                return false;
            }
        },
        [&memory](uint32_t a, uint32_t v) {
            try {
                memory.write32(a, v, 0);
            } catch (const GuestFault&) {
            }
        },
        frame_pin_stats_, cadence_known_);
    frame_pinned_ = out == frametarget::Outcome::pinned;
    if (frametarget::effective_interval(guest_swap_interval_, frame_target_floor_, frame_pinned_) !=
        state_.swap_interval)
        set_guest_swap_interval(guest_swap_interval_);
}

void Gx2Runtime::frame_target_on_flip(GuestMemory& memory) {
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
    const bool on = frame_target_state_ == 2;
    const double step = cadence_mode_ != 0 ? (frame_pinned_ ? frame_step_s_ : state_.swap_interval / 60.0)
                                           : std::max<uint32_t>(1, state_.swap_interval) / 60.0;
    if (on) {
        frame_pace_.on_step(step);
        const uint64_t n = ++cadence_flips_;
        if (n == 1 || n - frame_pace_last_log_ >= 300) {
            frame_pace_last_log_ = n;
            const double wall = static_cast<double>(now - frame_pace_t0_ns_) * 1e-9;
            std::fprintf(stderr,
                         "FRAMETARGET swap=%llu pinned=%llu switched=%llu writes=%llu foreign=%llu interval=%u/%u "
                         "game_s=%.1f wall_s=%.1f pace=%.3f extra_writes=%llu extra_foreign=%llu\n",
                         static_cast<unsigned long long>(n), static_cast<unsigned long long>(frame_pin_stats_.pinned),
                         static_cast<unsigned long long>(frame_pin_stats_.switched),
                         static_cast<unsigned long long>(frame_pin_stats_.writes),
                         static_cast<unsigned long long>(frame_pin_stats_.foreign), state_.swap_interval,
                         guest_swap_interval_, frame_pace_.game_s, wall, frame_pace_.pace(wall),
                         static_cast<unsigned long long>(frame_pin_stats_.extra_writes),
                         static_cast<unsigned long long>(frame_pin_stats_.extra_foreign));
        }
    }
    if (!cadence_line_) return;
    if (cadence_last_flip_ns_ != 0) {
        const double wall_ms = static_cast<double>(now - cadence_last_flip_ns_) / 1e6;
        const double wait_ms = static_cast<double>(cadence_wait_ns_ - cadence_wait_seen_ns_) / 1e6;
        const double busy_ms = std::max(0.0, wall_ms - wait_ms);
        cadence_window_.add(wall_ms, busy_ms, step);
        // Only pinned frames steer: elsewhere the floor is not applied.
        if (cadence_mode_ == 1 && frame_pinned_) {
            const uint32_t before = cadence_.n();
            if (cadence_.on_frame(busy_ms, wall_ms)) {
                ++(cadence_.n() < before ? cadence_up_ : cadence_down_);
                frame_target_apply(memory);  // the next frame already runs the new step
            }
        }
        if (cadence_window_.frames() >= 300) {
            const uint64_t late = pacer_ ? pacer_->late_skips() : 0;
            std::fprintf(stderr, "%s\n",
                         cadence_window_.line(state_.swap_count + 1, frame_target_floor_, late - cadence_late_seen_,
                                              cadence_up_, cadence_down_).c_str());
            cadence_window_.reset();
            cadence_late_seen_ = late;
            cadence_up_ = cadence_down_ = 0;
        }
    }
    cadence_last_flip_ns_ = now;
    cadence_wait_seen_ns_ = cadence_wait_ns_;
}

// NWIIU_SWAP_PACE=1 enables wall-clock vblank pacing (default off);
// NWIIU_SWAP_PACE=0 (or unset) leaves swaps uncapped for benchmarking.
// NWIIU_HARVEST_UNPACED=1 (harvest only) forces unpaced over SWAP_PACE=1.
// NWIIU_FPS_CAP=<n> additionally hard-caps the flip rate to n per second.
SwapPacer* Gx2Runtime::resolve_pacer() {
    if (!pacer_resolved_ &&
        pace_deferred_for_skip(state_.swap_count, NWII_CACHED_GETENV("NWIIU_GPU_SKIP_TO_SWAP"),
                               NWII_CACHED_GETENV("NWIIU_SKIP_UNPACED"))) {
        return nullptr;  // resolved (pacer + clock tie) once the skip ends
    }
    if (!pacer_resolved_) {
        pacer_resolved_ = true;
        const char* harvest = NWII_CACHED_GETENV("NWIIU_HARVEST_UNPACED");
        if (harvest != nullptr && harvest[0] == '1') {
            std::fprintf(stderr, "HARVEST-UNPACED: swaps not paced (shader harvest only; game runs faster "
                                 "than real time; never in a play profile)\n");
        }
        if (swap_pace_requested(NWII_CACHED_GETENV("NWIIU_SWAP_PACE"), harvest)) {
            double cap = 0.0;
            if (const char* c = NWII_CACHED_GETENV("NWIIU_FPS_CAP")) {
                cap = std::atof(c);
            }
            using clock = std::chrono::steady_clock;
            pacer_ = std::make_unique<SwapPacer>(
                [] {
                    return static_cast<int64_t>(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(
                            clock::now().time_since_epoch())
                            .count());
                },
                [this](int64_t when) {
                    // Diagnostic control: pacing while holding the HLE gate
                    // prevents movie/audio workers on other cores using HLE.
                    // Keep the vblank deadline and swap policy unchanged.
                    if (NWII_CACHED_GETENV("NWIIU_PACER_UNLOCK_HLE") != nullptr &&
                        machine_ != nullptr) {
                        machine_->sleep_host_until(when);
                    } else {
                        std::this_thread::sleep_until(
                            clock::time_point(std::chrono::nanoseconds(when)));
                    }
                },
                SwapPacer::kNtscVblankNs, cap);
            const char* late = NWII_CACHED_GETENV("NWIIU_PACE_LATE_SKIP");
            pacer_->set_late_skip(late && late[0] == '1' && late[1] == 0);
            const char* grace = NWII_CACHED_GETENV("NWIIU_VSYNC_GRACE_US");
            pacer_->set_vsync_grace_ns(parse_vsync_grace_ns(grace));
            if (const char* gi = NWII_CACHED_GETENV("NWIIU_VSYNC_GRACE_INTERVAL")) {
                pacer_->set_grace_max_interval(static_cast<uint32_t>(std::strtoul(gi, nullptr, 10)));
            }
            pacer_->set_grace_recover_ns(
                parse_vsync_grace_ns(NWII_CACHED_GETENV("NWIIU_VSYNC_GRACE_RECOVER_US")));
            // pace60: NWIIU_VSYNC_GRID=fixed, free-running vblank grid (Cemu-style vsync timer).
            pacer_->set_fixed_grid(
                parse_vsync_grid_fixed(NWII_CACHED_GETENV("NWIIU_VSYNC_GRID")),
                parse_vsync_grid_debt_ns(NWII_CACHED_GETENV("NWIIU_VSYNC_GRID_DEBT_US")));
            if (pacer_->fixed_grid())
                std::fprintf(stderr, "VSYNC-GRID fixed (grace %lld us, debt window %lld us, cap %.1f)\n",
                             static_cast<long long>(pacer_->vsync_grace_ns() / 1000),
                             static_cast<long long>(pacer_->fixed_debt_ns() / 1000), cap);
            const char* phase = NWII_CACHED_GETENV("NWIIU_VSYNC_PHASE");
            pacer_->set_phase_grace(phase && phase[0] == '1' && phase[1] == 0);
            if (!grace && !phase)
                pacer_->set_queued_wait_ns(
                    parse_vsync_grace_ns(NWII_CACHED_GETENV("NWIIU_QUEUED_VSYNC_US")));
            // NWIIU_SWAP_PACE_CLOCK=0 (debug): pace without the clock tie.
            const char* ck = NWII_CACHED_GETENV("NWIIU_SWAP_PACE_CLOCK");
            if (ck == nullptr || ck[0] != '0')
            clock_tie_ = std::make_unique<GuestClockTie>(
                [] {
                    return static_cast<int64_t>(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(
                            clock::now().time_since_epoch())
                            .count());
                },
                [](int64_t when) {
                    const auto deadline = clock::time_point(std::chrono::nanoseconds(when));
#if defined(__APPLE__)
                    // Bound timer coalescing on frame-length guest sleeps. Both
                    // sleeps use the original deadline, with no spin or clock advance.
                    static const char* split = NWII_CACHED_GETENV("NWIIU_SPLIT_IDLE_SLEEP");
                    static const bool fine = split && std::string_view(split) == "2";
                    if (split && (split[0] == '1' || fine)) {
                        const auto left = deadline - clock::now();
                        if (left >= std::chrono::milliseconds(1) &&
                            left <= std::chrono::milliseconds(20)) {
                            std::this_thread::sleep_until(deadline - left / 4);
                            // A long final sleep can itself be coalesced. Keep the
                            // original deadline, even when either sleep overshoots.
                            if (fine && deadline - clock::now() > std::chrono::milliseconds(1))
                                std::this_thread::sleep_until(deadline - std::chrono::microseconds(450));
                        }
                    }
#endif
                    std::this_thread::sleep_until(deadline);
                });
        }
        attach_clock_tie();
    }
    return pacer_.get();
}

void Gx2Runtime::attach_clock_tie() {
    if (clock_tie_ != nullptr && machine_ != nullptr) {
        clock_tie_->start(machine_->current_time_ticks());
        machine_->set_clock_tie(clock_tie_.get());
    }
}

// NWIIU_SWAP_PACE_STATS=1: once per wall second, flips/s and how fast the
// guest clock ran against wall time (1.0 = guest timebase equals wall).
void Gx2Runtime::pace_stats(uint64_t flips) {
    framespike::g_pace_sleep_ns.store(pace_sleep_ns_, std::memory_order_relaxed);  // yoshismooth SPIKE breakdown
    framespike::g_idle_sleep_ns.store(clock_tie_ ? clock_tie_->idle_sleep_ns() : 0, std::memory_order_relaxed);
    if (NWII_CACHED_GETENV("NWIIU_SWAP_PACE_STATS") == nullptr) {
        return;
    }
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    // Flip-to-flip wall interval histogram (ms): <20 / 20-28 / 28-38 / 38-52 /
    // >=52. At interval 2 nearly everything must land in 28-38; a short
    // bucket would be a 2-frame burst.
    if (pace_last_flip_wall_ != 0) {
        const double ms = static_cast<double>(now - pace_last_flip_wall_) / 1e6;
        ++pace_hist_[ms < 20 ? 0 : ms < 28 ? 1 : ms < 38 ? 2 : ms < 52 ? 3 : 4];
    }
    pace_last_flip_wall_ = now;
    if (pace_stat_wall_ == 0) {
        pace_stat_wall_ = now;
        pace_stat_flips_ = flips;
        pace_stat_ticks_ = machine_ ? machine_->current_time_ticks() : 0;
        return;
    }
    if (now - pace_stat_wall_ < 1000000000LL) {
        return;
    }
    const uint64_t ticks = machine_ ? machine_->current_time_ticks() : 0;
    const double wall = static_cast<double>(now - pace_stat_wall_) / 1e9;
    framelog::print("PACE-STATS flips/s=%.2f vsync_waits/s=%.2f interval=%u "
                 "guest_time_ratio=%.3f os_time_reads/s=%.0f pace_sleep_ms/flip=%.2f "
                 "idle_sleep_ms/flip=%.2f hist[<20,20-28,28-38,38-52,>=52]=%llu,%llu,%llu,%llu,%llu swap_blocks=%llu grace_hits=%llu phase_hits=%llu grace_shift_ns=%llu flips=%llu vblank=%llu\n",
                 static_cast<double>(flips - pace_stat_flips_) / wall,
                 static_cast<double>(state_.vsync_wait_count -
                                     pace_stat_vsyncs_) / wall,
                 state_.swap_interval,
                 static_cast<double>(ticks - pace_stat_ticks_) /
                     (wall * (abi::kBusClockSpeed / 4.0)),
                 static_cast<double>(g_os_time_reads.load() -
                                     pace_stat_reads_) / wall,
                 (pace_sleep_ns_ - pace_stat_sleep_) / 1e6 /
                     std::max<double>(1.0, flips - pace_stat_flips_),
                 ((clock_tie_ ? clock_tie_->idle_sleep_ns() : 0) -
                  pace_stat_idle_) / 1e6 /
                     std::max<double>(1.0, flips - pace_stat_flips_),
                 static_cast<unsigned long long>(pace_hist_[0]),
                 static_cast<unsigned long long>(pace_hist_[1]),
                 static_cast<unsigned long long>(pace_hist_[2]),
                 static_cast<unsigned long long>(pace_hist_[3]),
                 static_cast<unsigned long long>(pace_hist_[4]),
                 static_cast<unsigned long long>(pace_swap_blocks_),
                 static_cast<unsigned long long>(pacer_ ? pacer_->grace_hits() : 0),
                 static_cast<unsigned long long>(pacer_ ? pacer_->phase_hits() : 0),
                 static_cast<unsigned long long>(pacer_ ? pacer_->grace_shift_ns() : 0),
                 static_cast<unsigned long long>(flips),
                 static_cast<unsigned long long>(pacer_ ? pacer_->last_flip_vblank() : 0));
    pace_hist_.fill(0);
    pace_stat_sleep_ = pace_sleep_ns_;
    pace_stat_idle_ = clock_tie_ ? clock_tie_->idle_sleep_ns() : 0;
    pace_stat_reads_ = g_os_time_reads.load();
    pace_stat_wall_ = now;
    pace_stat_flips_ = flips;
    pace_stat_vsyncs_ = state_.vsync_wait_count;
    pace_stat_ticks_ = ticks;
}

} // namespace nwii::runtime

// pmload NWIIU_PROFILE=<name>: export the game's recommended gate set before
// any gate is read (this TU is always linked into a game binary).
namespace {
__attribute__((constructor)) void nwiiu_apply_env_profile() {
    g_dl_arena_env_preset = std::getenv("NWIIU_DL_ARENA_FAST") != nullptr;
    const char* profile = std::getenv("NWIIU_PROFILE");
    size_t set = 0;
    {   // featlog: the rows are attributed to the game profile; the loader's look-ups are not uses
        nwii::runtime::feat::SourceScope scope(nwii::runtime::feat::Source::game);
        nwii::runtime::feat::QuietScope quiet;
        set = nwii::runtime::envprofile::apply(
            profile, [](const char* k) { return std::getenv(k); },
            [](const char* k, const char* v) { setenv(k, v, 0); });
    }
    if (profile != nullptr && profile[0] != '\0') {
        // wiiusplit: which table the profile came from (built in / title config),
        // so a run log proves the rows were applied (title profiles need
        // NWIIU_TITLE_CONFIG).
        std::fprintf(stderr, "ENV-PROFILE name=%s source=%s set=%zu\n", profile,
                     nwii::runtime::envprofile::describe(profile).c_str(), set);
    }
    // macbench: generic names (NWIIU_<X>) for the shared NWIIU_NX_<X> words, after the profile so its rows
    // may use either name; an explicit NX name always wins (env_alias.h).
    if (const size_t aliased = nwii::runtime::envalias::apply(
            [](const char* k) { return std::getenv(k); }, [](const char* k, const char* v) { setenv(k, v, 0); });
        aliased != 0) {
        std::fprintf(stderr, "ENV-ALIAS set=%zu (generic names -> NWIIU_NX_*)\n", aliased);
    }
    // csshaderlist S1: the profile's [shader_list] (NWIIU_SHADER_LIST=1).
    {
        nwii::runtime::feat::SourceScope scope(nwii::runtime::feat::Source::game);
        nwii::runtime::titlecfg::apply_env();
    }
#if !defined(__SWITCH__)
    nwii::runtime::feat::host_boot_report();  // featlog: macOS boot table (NX: nx_main after the profile)
#endif
}
}  // namespace

namespace nwii::runtime {
// nustate (savestate.h).
void Gx2Runtime::state_io(state::Archive& ar) {
    if (ar.saving()) {
        // Deferred scan copies land in guest memory first.
        for (int i = 0; i < 2; ++i)
            if (lazy_scan_[i].active) flush_lazy_scan_target(i);
    }
    if (ar.version() >= 5) ar.fields(state_.submitted_timestamp, state_.retired_timestamp);
    else if (ar.loading()) state_.submitted_timestamp = state_.retired_timestamp = 0;
    // fableF2: the per-core recorder buffers go as the plain arrays they were (same bytes, same schema).
    // nxstage: staged records into the vectors first; a load drops whatever is staged
    for (uint32_t core = 0; core < 3; ++core) {
        if (ar.loading()) stage_streams_[core].reset();
        else stage_flush(core);
    }
    std::array<std::vector<RecordedDisplayListCommand>, 3> recording_lists;
    std::array<std::array<std::vector<RecordedDisplayListCommand>, 4>, 3> recording_stack;
    recording_display_lists_.swap_with(recording_lists);
    recording_display_list_stack_.swap_with(recording_stack);
    ar.fields(context_shadow_, guest_events_, state_, apertures_, recording_lists,
              recording_stack, replay_free_blocks_, fast_free_,
              retained_replay_blocks_, active_replay_lists_, pending_texture_invalidates_,
              pending_texture_recheck_, sampler_value_, sampler_value_mapped_,
              replay_data_cursor_, transient_indices_, index_scratch_cursor_,
              last_display_list_gc_swap_, g_patched_shader_lists, g_synth.next, g_synth.cache,
              g_synth.generation);
    recording_display_lists_.swap_with(recording_lists);
    recording_display_list_stack_.swap_with(recording_stack);
    // Quarantined replay blocks wait for GPU work of this process only.
    std::vector<std::pair<uint32_t, uint32_t>> quarantine;
    for (const auto& q : replay_quarantine_) quarantine.emplace_back(q.capacity, q.address);
    ar.io(quarantine);
    // Recorded lists name their command by handler index (+1); the table is
    // built at startup, so map through the names in case it differs.
    std::vector<std::string> names = display_list_handler_names_;
    ar.io(names);
    ar.io(recorded_display_lists_);
    if (!ar.loading()) return;  // saving, or the schema walk (nustate2)
    for (uint32_t core = 0; core < 3; ++core) stage_mark(core);  // nxstage check: loaded records are not new
    rebuild_list_pages();  // nxmemfree: the loaded table
    // nxreview: GX2GetSwapInterval answers guest_swap_interval_ (nx30); a restored state brings its own interval
    // (the frame pin, if on, re-applies its floor at the next swap).
    guest_swap_interval_ = state_.swap_interval;
    frame_pinned_ = false;
    dl_page_rebuild();
    replay_quarantine_.clear();
    for (const auto& [capacity, address] : quarantine) arena_add_free(capacity, address);
    g_synth.fast_cache.clear();
    if (names != display_list_handler_names_) {
        std::vector<uint32_t> remap(names.size() + 1, 0);
        for (size_t i = 0; i < names.size(); ++i) {
            const auto it = std::find(display_list_handler_names_.begin(),
                                      display_list_handler_names_.end(), names[i]);
            remap[i + 1] = it == display_list_handler_names_.end()
                               ? 0xFFFFFFFFu
                               : static_cast<uint32_t>(it - display_list_handler_names_.begin()) + 1;
        }
        const auto fix = [&](RecordedDisplayListCommand& c) {
            if (c.command == 0) return;
            if (c.command >= remap.size() || remap[c.command] == 0xFFFFFFFFu)
                throw state::StateError("save state: display-list command unknown to this build");
            c.command = remap[c.command];
        };
        for (auto& [address, list] : recorded_display_lists_)
            for (auto& c : list.commands) fix(c);
        for (size_t core = 0; core < recording_display_lists_.size(); ++core)
            for (auto& c : recording_display_lists_[core]) fix(c);
        for (size_t core = 0; core < recording_display_list_stack_.size(); ++core)
            for (auto& v : recording_display_list_stack_[core])
                for (auto& c : v) fix(c);
    }
    if (list_index_) list_index_->entries = {};
    // nxrbr0: identities and remembered state belong to the replaced lists.
    for (auto& [address, list] : recorded_display_lists_) {
        list.rec_id = 0;
        list.pkt_site = 0;  // nxpktcache
        list.xfer_static = 0;
        list.xfer_seen = false;
        list.xfer_memo.reset();  // nxdlxfer
        list.xfer_ok = 0;
        list.arena_gen = 0;  // nxrecarena2: loaded payloads live on the heap
    }
    rec_age_young_.clear();
    rec_age_old_.clear();
    if (rbr_) rbr_->sites.clear();
    query_suppress_ = false;
    for (auto& l : lazy_scan_) l = LazyScan{};
    // Guest time: Machine::state_io restores it and re-ties a running clock tie ("clock").
}
} // namespace nwii::runtime

// SPDX-License-Identifier: MPL-2.0
// macyoshi-gs NWIIU_GS_EMU=1 (default off): GX2 geometry shaders on a renderer without a geometry stage (Metal).
//
// Latte runs a GS draw as three programs: the game's vertex shader as the export shader (ES, its MEM_RING writes
// fill the ES->GS ring), the geometry shader (reads the ring with VFETCH from buffer 0x9F, MEM_RING writes build
// one output vertex, EMIT_VERTEX / CUT_VERTEX send it to the GS->VS ring) and the copy shader (a VS that fetches
// each output vertex from the GSVS ring and exports position and parameters).
//
// Emulation (our own code; technique from Cemu's GX2 HLE + LatteGSCopyShaderParser, MPL-2.0, reference only):
//   1. one compute kernel per (ES, GS) pair (latte_shader.h translate_gs_expand): one invocation per input
//      primitive runs the ES for each of its vertices into a private ring, then the GS; every emitted vertex is a
//      record in GSVS layout (SQ_GS_VERT_ITEMSIZE dwords) and the triangle strip becomes a triangle list of record
//      slots (unused slots repeat slot 0 = a degenerate triangle). Run on the renderer's stream-out compute path.
//   2. the copy shader is never run: parse_copy() reads which ring offset each export takes (as Cemu does), and
//      make_passthrough() builds a plain Latte vertex shader + fetch shader (microcode, below) that fetch those
//      offsets as float4 attributes and export them. The draw then goes through the normal translation, pipeline
//      and prewarm-list path with that VS, the game's pixel shader and the records as its only vertex buffer, so
//      the pipelines it needs are journalled and listed like any other.
// Pure logic here (unit test gx2_gs_emu_test); the HLE in gx2_runtime.cpp, the kernel text in latte_shader.cpp,
// the draw in wiiu_renderer.h (gs_draw).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nwii::runtime::gsemu {

// NWIIU_GS_EMU: unset / "0" = off (GS draws behave as before), "1" = on (kernel on its own GPU queue),
// "2" = on, kernel on the main queue (diagnostic).
inline int parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return 0;
    return v[0] == '2' ? 2 : 1;
}
inline std::atomic<int>& mode_override() {
    static std::atomic<int> value{-1};
    return value;
}
inline void set_mode_for_test(int value) { mode_override().store(value); }
inline int mode() {
    const int o = mode_override().load();
    if (o >= 0) return o;
    static const int m = parse_mode(std::getenv("NWIIU_GS_EMU"));
    return m;
}
inline bool enabled() { return mode() != 0; }
// GX2SetGeometryShader r4 marker of a bind issued by the PM4 shader-list path (gx2_runtime.cpp).
inline constexpr uint32_t kPm4BindMarker = 0x47534D34u;  // 'GSM4'
// Probe counters (word on only): HLE setter calls, read by the renderer's GS-EMU probe line.
inline std::atomic<uint64_t> g_set_shader_calls{0};
inline std::atomic<uint64_t> g_set_block_calls{0};

// GX2SetShaderMode: 2 = GX2_SHADER_MODE_GEOMETRY_SHADER
inline constexpr uint32_t kShaderModeGeometry = 2;

// ---- GX2GeometryShader (Cemu GX2_Shader.h GX2GeometryShader_t; swhd yexp_gs.h)
// regs[19]: 0 SQ_PGM_RESOURCES_GS, 1 VGT_GS_OUT_PRIM_TYPE, 2 VGT_GS_MODE, 3 PA_CL_VS_OUT_CNTL, 4 SQ_PGM_RESOURCES_VS
// (the copy shader's), 5 SQ_GS_VERT_ITEMSIZE, 6 SPI_VS_OUT_CONFIG, 7 the SPI_VS_OUT_ID count, 8-17 SPI_VS_OUT_ID_n,
// 18 VGT_STRMOUT_BUFFER_EN
inline constexpr uint32_t kGsRegs = 0x00, kGsRegCount = 19, kGsShaderSize = 0x4C, kGsShaderPtr = 0x50,
                          kGsCopySize = 0x54, kGsCopyPtr = 0x58, kGsRingItemsize = 0x88, kGsUseStreamout = 0x8C,
                          kGsRBuffer = 0xA0, kGsRBufferCopy = 0xB0, kGsObjectSize = 0xC0;
// GX2RBuffer: +0 flags, +4 elementSize, +8 elementCount, +C pointer

struct Object {
    std::array<uint32_t, kGsRegCount> regs{};
    uint32_t program{}, program_size{};
    uint32_t copy{}, copy_size{};
    uint32_t ring_itemsize{};  // GSVS ring item size (dwords, low 15 bits: per GS invocation)
    bool streamout{};
};

// ld(address) reads a big-endian guest word. A null pointer field falls back to the object's GX2RBuffer.
template <class Load>
Object read_object(uint32_t gs, Load&& ld) {
    Object o;
    for (uint32_t i = 0; i < kGsRegCount; ++i) o.regs[i] = ld(gs + kGsRegs + 4 * i);
    const auto program = [&](uint32_t ptr_at, uint32_t size_at, uint32_t rbuffer, uint32_t& size) {
        if (const uint32_t p = ld(gs + ptr_at)) {
            size = ld(gs + size_at);
            return p;
        }
        size = ld(gs + rbuffer + 4) * ld(gs + rbuffer + 8);
        return ld(gs + rbuffer + 0xC);
    };
    o.program = program(kGsShaderPtr, kGsShaderSize, kGsRBuffer, o.program_size);
    o.copy = program(kGsCopyPtr, kGsCopySize, kGsRBufferCopy, o.copy_size);
    o.ring_itemsize = ld(gs + kGsRingItemsize) & 0x7FFFu;
    o.streamout = ld(gs + kGsUseStreamout) != 0;
    return o;
}

// What the kernel and the draw need from the registers.
struct Info {
    uint32_t out_prim{};     // VGT_GS_OUT_PRIM_TYPE: 0 points, 1 line strip, 2 triangle strip
    uint32_t vert_dwords{};  // SQ_GS_VERT_ITEMSIZE: dwords per output vertex
    uint32_t max_verts{};    // ring item size / vertex size (Cemu: maxVerticesInGS)
};
inline std::optional<Info> info_of(const Object& o, std::string* why = nullptr) {
    Info i;
    i.out_prim = o.regs[1] & 3u;
    i.vert_dwords = o.regs[5] & 0x7FFFu;
    if (i.vert_dwords == 0) {
        if (why) *why = "SQ_GS_VERT_ITEMSIZE is 0";
        return std::nullopt;
    }
    i.max_verts = o.ring_itemsize / i.vert_dwords;
    if (i.max_verts == 0 || i.max_verts > 1024) {
        if (why) *why = "GSVS ring item size gives " + std::to_string(i.max_verts) + " vertices";
        return std::nullopt;
    }
    return i;
}

// Index slots one input primitive owns for its output (triangle strip -> list). 0 = output type not supported.
inline uint32_t index_slots(uint32_t out_prim, uint32_t max_verts) {
    if (out_prim == 2) return max_verts >= 3 ? (max_verts - 2) * 3 : 0;
    return 0;  // points / line strips: not emulated (logged by the caller)
}

// Input topology (GX2 primitive mode): vertices per GS invocation and the draw-local vertex numbers of
// primitive p. Supported: points (1), lines (2), line strip (3), triangles (4), triangle strip (6).
inline uint32_t prim_vertices(uint32_t mode) {
    switch (mode) {
    case 1: return 1;
    case 2:
    case 3: return 2;
    case 4:
    case 6: return 3;
    default: return 0;
    }
}
inline uint32_t prim_count(uint32_t mode, uint32_t count) {
    switch (mode) {
    case 1: return count;
    case 2: return count / 2;
    case 3: return count >= 2 ? count - 1 : 0;
    case 4: return count / 3;
    case 6: return count >= 3 ? count - 2 : 0;
    default: return 0;
    }
}
// out[k] = which vertex of the draw (0-based, before the index buffer) is vertex k of primitive p
inline void prim_vertex_ids(uint32_t mode, uint32_t p, std::array<uint32_t, 3>& out) {
    out = {0, 0, 0};
    switch (mode) {
    case 1: out[0] = p; break;
    case 2: out[0] = 2 * p, out[1] = 2 * p + 1; break;
    case 3: out[0] = p, out[1] = p + 1; break;
    case 4: out[0] = 3 * p, out[1] = 3 * p + 1, out[2] = 3 * p + 2; break;
    case 6:  // odd triangles swap their first two vertices (strip winding)
        if (p & 1u) out[0] = p + 1, out[1] = p, out[2] = p + 2;
        else out[0] = p, out[1] = p + 1, out[2] = p + 2;
        break;
    default: break;
    }
}

// ---- copy shader (Cemu LatteGSCopyShaderParser technique): ring offset -> export
struct CopyParam {
    uint32_t offset{};  // byte offset in the GSVS vertex record
    uint32_t type{};    // export type: 1 position, 2 parameter
    uint32_t base{};    // export array base: 60 = POS0, else the parameter index
    bool operator==(const CopyParam&) const = default;
};
inline uint32_t le32(std::span<const uint8_t> p, size_t at) {
    return static_cast<uint32_t>(p[at]) | static_cast<uint32_t>(p[at + 1]) << 8 |
           static_cast<uint32_t>(p[at + 2]) << 16 | static_cast<uint32_t>(p[at + 3]) << 24;
}
// Returns the exports in program order. nullopt (why set) for anything the simple copy shader form does not use:
// ALU clauses, fetches from another buffer, swizzled or indexed exports, an exported register never fetched.
inline std::optional<std::vector<CopyParam>> parse_copy(std::span<const uint8_t> program, std::string* why) {
    struct Fetched {
        uint32_t gpr, offset;
    };
    std::vector<Fetched> fetched;
    std::vector<CopyParam> out;
    const auto fail = [&](std::string w) -> std::optional<std::vector<CopyParam>> {
        if (why) *why = std::move(w);
        return std::nullopt;
    };
    for (size_t cf = 0; cf + 8 <= program.size() && cf < 64 * 8; cf += 8) {
        const uint32_t w0 = le32(program, cf), w1 = le32(program, cf + 4);
        const uint32_t op = (w1 >> 23) & 0x7Fu;
        if (op >= 0x40) return fail("ALU clause in the copy shader");
        const bool eop = ((w1 >> 21) & 1u) != 0;
        if (op == 0x02) {  // VTX clause
            const uint32_t count = ((w1 >> 10) & 7u) + (((w1 >> 19) & 1u) << 3) + 1;
            for (uint32_t i = 0; i < count; ++i) {
                const size_t at = size_t{w0} * 8 + size_t{i} * 16;
                if (at + 16 > program.size()) return fail("copy shader fetch outside the program");
                const uint32_t v0 = le32(program, at), v1 = le32(program, at + 4), v2 = le32(program, at + 8);
                if ((v0 & 0x1Fu) != 0 || ((v0 >> 8) & 0xFFu) != 0x9Fu) return fail("copy shader fetch is not a ring read");
                if (((v0 >> 16) & 0x7Fu) != 0 || ((v0 >> 24) & 3u) != 0 || ((v1 >> 7) & 1u) != 0)
                    return fail("copy shader fetch with an unusual address or relative destination");
                if (((v1 >> 9) & 0xFFFu) != (0u | 1u << 3 | 2u << 6 | 3u << 9))
                    return fail("copy shader fetch with a swizzle");
                fetched.push_back({v1 & 0x7Fu, v2 & 0xFFFFu});
            }
        } else if (op == 0x27 || op == 0x28) {  // EXPORT / EXPORT_DONE
            const uint32_t type = (w0 >> 13) & 3u, gpr = (w0 >> 15) & 0x7Fu, base = w0 & 0x1FFFu;
            const uint32_t sel = w1 & 0xFFFu, burst = (w1 >> 17) & 0xFu;
            if (((w0 >> 22) & 1u) != 0 || ((w0 >> 23) & 0x7Fu) != 0) return fail("indexed copy shader export");
            if (base == 60 && sel == (4u | 4u << 3 | 4u << 6 | 4u << 9)) {
                // gl_Position = vec4(0) form (Cemu: no parameter): nothing fetched
            } else if (sel != (0u | 1u << 3 | 2u << 6 | 3u << 9)) {
                return fail("swizzled copy shader export");
            } else {
                for (uint32_t b = 0; b <= burst; ++b) {
                    const Fetched* f = nullptr;
                    for (auto it = fetched.rbegin(); it != fetched.rend(); ++it)
                        if (it->gpr == gpr + b) {
                            f = &*it;
                            break;
                        }
                    if (f == nullptr) return fail("copy shader exports a register it never fetched");
                    out.push_back({f->offset, type, base + b});
                }
            }
        } else if (op == 0x00 || op == 0x13) {
            // NOP, CALL_FS
        } else if (op >= 0x20 && op <= 0x23) {
            return fail("stream-out in the copy shader");
        } else {
            return fail("copy shader CF instruction " + std::to_string(op));
        }
        if (eop) return out;
    }
    return fail("copy shader without END_OF_PROGRAM");
}
// Byte offset of the position in the record, or nullopt when the copy shader exports none.
inline std::optional<uint32_t> position_offset(std::span<const CopyParam> params) {
    for (const auto& p : params)
        if (p.type == 1 && p.base == 60) return p.offset;
    return std::nullopt;
}

// ---- the pass-through vertex shader + fetch shader (Latte microcode)
// Attribute i = copy param i: semantic i, attribute buffer 0, the param's byte offset, FMT_32_32_32_32_FLOAT,
// no endian swap. The VS semantic table maps semantic i to R[i + 1]; the VS exports R[i + 1] to (type, base).
// vs_regs = the GX2VertexShader register block (52 words): the copy shader's SPI_VS_OUT_* (from the GS object)
// so the pixel shader finds its inputs by semantic as for a plain draw.
inline constexpr uint32_t kVsRegWords = 52;
inline constexpr uint32_t kFmt32x4Float = 35;
struct Passthrough {
    std::vector<uint32_t> vs_regs;
    std::vector<uint8_t> vs, fs;
};
inline void put_le32(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
inline std::optional<Passthrough> make_passthrough(std::span<const CopyParam> params, const Object& gs,
                                                   std::string* why) {
    if (params.empty() || params.size() > 16) {
        if (why) *why = "copy shader with " + std::to_string(params.size()) + " exports";
        return std::nullopt;
    }
    Passthrough p;
    p.vs_regs.assign(kVsRegWords, 0);
    p.vs_regs[0] = gs.regs[4];   // SQ_PGM_RESOURCES_VS (copy shader)
    p.vs_regs[2] = gs.regs[6];   // SPI_VS_OUT_CONFIG
    p.vs_regs[3] = gs.regs[7];   // SPI_VS_OUT_ID count
    for (uint32_t i = 0; i < 10; ++i) p.vs_regs[4 + i] = gs.regs[8 + i];
    p.vs_regs[14] = gs.regs[3];  // PA_CL_VS_OUT_CNTL
    p.vs_regs[16] = static_cast<uint32_t>(params.size());
    for (uint32_t i = 0; i < params.size(); ++i) p.vs_regs[17 + i] = i;  // SQ_VTX_SEMANTIC_i = i
    // VS: one EXPORT per param, the last one EXPORT_DONE + END_OF_PROGRAM (barrier set on all).
    for (uint32_t i = 0; i < params.size(); ++i) {
        const bool last = i + 1 == params.size();
        const uint32_t w0 = (params[i].base & 0x1FFFu) | (params[i].type & 3u) << 13 | (i + 1) << 15;
        const uint32_t w1 = (0u | 1u << 3 | 2u << 6 | 3u << 9) | (last ? 1u << 21 : 0u) |
                            (last ? 0x28u : 0x27u) << 23 | 1u << 31;
        put_le32(p.vs, w0);
        put_le32(p.vs, w1);
    }
    // Fetch shader: CF0 = VTX clause at 8-byte unit 2 (byte 16) with n fetches, CF1 = RETURN.
    const uint32_t n = static_cast<uint32_t>(params.size());
    put_le32(p.fs, 2);
    put_le32(p.fs, 3u << 23 | ((n - 1) & 7u) << 10 | (((n - 1) >> 3) & 1u) << 19);
    put_le32(p.fs, 0);
    put_le32(p.fs, 0x14u << 23 | 1u << 31);
    for (uint32_t i = 0; i < n; ++i) {
        put_le32(p.fs, 1u | 0xA0u << 8);  // VFETCH, vertex data, resource 0xA0 (attribute buffer 0), src R0.x
        put_le32(p.fs, i | (0u | 1u << 3 | 2u << 6 | 3u << 9) << 9 | kFmt32x4Float << 22);
        put_le32(p.fs, params[i].offset & 0xFFFFu);
        put_le32(p.fs, 0);
    }
    return p;
}

// The pass-through VS reads attribute i at offsets[i]: one float4 stream per param from the kernel's records
// (host-endian words). out[i] = slots * 4 floats.
inline void split_streams(std::span<const uint32_t> records, uint32_t vert_dwords, uint32_t slots,
                          std::span<const CopyParam> params, std::vector<std::vector<uint8_t>>& out) {
    out.resize(params.size());
    for (size_t i = 0; i < params.size(); ++i) {
        auto& s = out[i];
        s.assign(size_t{slots} * 16u, 0);
        const uint32_t dw = params[i].offset / 4u;
        for (uint32_t r = 0; r < slots; ++r) {
            const size_t at = size_t{r} * vert_dwords + dw;
            for (uint32_t c = 0; c < 4; ++c) {
                const uint32_t v = at + c < records.size() && dw + c < vert_dwords ? records[at + c] : 0u;
                for (int b = 0; b < 4; ++b) s[(size_t{r} * 4 + c) * 4 + b] = static_cast<uint8_t>(v >> (8 * b));
            }
        }
    }
}

// ---- macyoshi-gsbatch NWIIU_GS_GPU_BATCH (default off) ----
// "1": a GS draw's kernel, the split below (on the GPU) and the draw all go into the render batch's command buffer:
// no fence wait, no readback, no CPU split, no re-upload. The triangle list is bound in place as the index buffer.
// Needs NWIIU_GPU_BATCH=2 (the recorded stream); otherwise, and when the per-batch job cap is hit, the draw takes
// the synchronous path. Lost on this path (by design): the CPU index range check (the kernel only names slots
// < 1 + prims * MAX_VERTS, latte_shader.cpp) and the skip of a draw whose triangles are all (0, 0, 0) (a zero-area
// triangle rasterises nothing, but the draw still marks its target written); the GS-EMU line's tris / verts stay 0
// for batched draws, their CPU cost is batch_ms (kernel_ms = synchronous round trips only).
inline bool parse_gpu_batch(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }
inline std::atomic<int>& gpu_batch_override() {
    static std::atomic<int> value{-1};
    return value;
}
inline void set_gpu_batch_for_test(int value) { gpu_batch_override().store(value); }
inline bool gpu_batch() {
    const int o = gpu_batch_override().load();
    if (o >= 0) return o != 0;
    static const bool on = parse_gpu_batch(std::getenv("NWIIU_GS_GPU_BATCH"));
    return on;
}

// One dispatch of the stream-out gather kernel (latte_so_gather.cpp; endian 0 = host words): for v < count and
// c < comps, dst[dst_dword + v * dst_stride_dw + c] = v < valid ? src[src_dword + v * stride_dw + c] : 0.
struct PlaneCopy {
    uint32_t src_dword{}, stride_dw{}, comps{}, count{}, valid{}, dst_dword{}, dst_stride_dw{};
    bool operator==(const PlaneCopy&) const = default;
};
// The GPU form of split_streams: plane i (float4 per slot) at dword i * slots * 4 of the destination. A param
// whose float4 ends past the record gets one copy per component, the ones past the record zero (valid 0), as
// split_streams fills them; the components never overlap, so dispatch order does not matter.
inline std::vector<PlaneCopy> plane_copies(uint32_t vert_dwords, uint32_t slots, std::span<const CopyParam> params) {
    std::vector<PlaneCopy> out;
    for (size_t i = 0; i < params.size(); ++i) {
        const uint32_t dw = params[i].offset / 4u;
        const uint32_t base = static_cast<uint32_t>(i) * slots * 4u;
        if (uint64_t{dw} + 4u <= vert_dwords) {
            out.push_back({dw, vert_dwords, 4u, slots, slots, base, 4u});
            continue;
        }
        for (uint32_t c = 0; c < 4; ++c) {
            const bool in = uint64_t{dw} + c < vert_dwords;
            out.push_back({in ? dw + c : 0u, vert_dwords, 1u, slots, in ? slots : 0u, base + c, 4u});
        }
    }
    return out;
}
inline uint64_t plane_bytes(uint32_t slots, size_t params) { return uint64_t{slots} * 16u * params; }
// CPU model of the gather kernel over plane_copies (tests): host words in, host words out.
inline void apply_plane_copies(std::span<const uint32_t> src, std::span<const PlaneCopy> copies,
                               std::vector<uint32_t>& dst) {
    for (const auto& g : copies)
        for (uint32_t v = 0; v < g.count; ++v)
            for (uint32_t c = 0; c < g.comps; ++c) {
                const size_t at = size_t{g.dst_dword} + size_t{v} * (g.dst_stride_dw == 0 ? g.comps : g.dst_stride_dw) + c;
                if (at >= dst.size()) continue;
                const size_t from = size_t{g.src_dword} + size_t{v} * g.stride_dw + c;
                dst[at] = v < g.valid && from < src.size() ? src[from] : 0u;
            }
}

// Counters (GS-EMU line).
struct Stats {
    uint64_t draws{}, drawn{}, skipped{}, prims{}, verts_out{}, tris{}, kernel_ns{}, kernels{}, batched{}, batch_ns{};
};

}  // namespace nwii::runtime::gsemu

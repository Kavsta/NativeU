#pragma once
#include "runtime/key_less.h"
#include "runtime/write_gen.h"
#include "runtime/flat_table.h"
#include "runtime/nx_malloc_mode.h"
#include "runtime/env_parse.h"
// Pure draw-preparation helpers for the GX2 -> SDL_GPU path (pmrender2
// package B). Nothing here touches SDL, the GPU or renderer state; guest
// memory is reached through a `Mem` template parameter with the same
// read8/read16/read32(address, pc) shape as GuestMemory, so the unit tests
// drive it with a synthetic memory.
//
//   NWIIU_SHADER_MEMO  ShaderMemo        per-draw shader content hash memo
//   NWIIU_VTX_RANGE    read_indices / expand_triangles / decode_vertices /
//                      read_ranges       used-range decode, one pass
//   NWIIU_VTX_CACHE    StreamCache       decoded-stream cache
//
// read_ranges() is the shared "which guest bytes does this draw read" function:
// the renderer decodes exactly these ranges in VTX_RANGE mode and pmrt's render
// thread capture calls the same function (see NOTES "pmr2b:").
#include "runtime/latte_shader.h"
#include "runtime/gx2_shader_program.h"
#include "runtime/gx2_vertex_window.h"

#include <memory>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

namespace nwii::runtime::drawprep {

// ---------------------------------------------------------------- formats
inline bool is_narrow_format(uint32_t df) {
    return df == 1 || df == 25 || df == 32 || df == 16 || df == 26 ||
           df == 7 || df == 15 || df == 31;
}
// Components the narrow path reads (rest are 0,0,0,1).
inline uint32_t narrow_components(uint32_t df) {
    return df == 1 ? 1u : (df == 16 || df == 7 || df == 15) ? 2u : 4u;
}
// Float components of the wide (32-bit float) formats; 0 = unsupported.
inline uint32_t wide_components(uint32_t df) {
    switch (df) {
    case 13: case 14: return 1;
    case 29: case 30: return 2;
    case 47: case 48: return 3;
    case 34: case 35: return 4;
    default: return 0;
    }
}
inline bool supported_format(uint32_t df) {
    return is_narrow_format(df) || wide_components(df) != 0;
}
// Guest bytes one vertex element of this format occupies. 0 = unsupported.
inline uint32_t element_bytes(uint32_t df) {
    if (const uint32_t w = wide_components(df); w != 0) {
        return w * 4;
    }
    switch (df) {
    case 1: return 1;
    case 7: return 2;
    case 16: case 15: case 25: case 26: return 4;
    case 32: case 31: return 8;
    default: return 0;
    }
}
// Bytes per vertex in the decoded (float) stream.
inline uint32_t stream_pitch(uint32_t df) {
    return is_narrow_format(df) ? 16u : wide_components(df) * 4u;
}

// ---------------------------------------------------------------- indices
struct DrawDesc {
    bool indexed{};
    uint32_t mode{};
    uint32_t count{};
    uint32_t index_type{};  // 0/1 little-endian u16/u32 byte reads, 4 BE u16, else BE u32
    uint32_t indices{};     // guest address
    uint32_t offset{};      // base vertex, added to every index
};

struct IndexRange {
    bool empty{true};
    uint32_t min_index{};  // after DrawDesc::offset
    uint32_t max_index{};
};

inline uint32_t index_size(const DrawDesc& d) {
    return d.index_type == 0 || d.index_type == 4 ? 2u : 4u;
}

// Reads the draw's indices (offset applied) into `out` and returns their
// min/max in the same pass. Same value decoding as the legacy draw_indices().
template <class Mem>
IndexRange read_indices_impl(const Mem& mem, const DrawDesc& d,
                             std::vector<uint32_t>& out) {
    out.resize(d.count);
    IndexRange r;
    if (d.count == 0) {
        return r;
    }
    uint32_t lo = std::numeric_limits<uint32_t>::max();
    uint32_t hi = 0;
    if (!d.indexed) {
        for (uint32_t i = 0; i < d.count; ++i) {
            out[i] = i + d.offset;
        }
        lo = out.front();  // sequential, but offset may wrap: take real min/max
        hi = lo;
        for (uint32_t v : out) {
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    } else {
        const uint32_t size = index_size(d);
        for (uint32_t i = 0; i < d.count; ++i) {
            const uint32_t a = d.indices + i * size;
            uint32_t v;
            if (d.index_type == 0) {
                v = mem.read8(a, 0) | (mem.read8(a + 1, 0) << 8);
            } else if (d.index_type == 4) {
                v = mem.read16(a, 0);
            } else if (d.index_type == 1) {
                v = mem.read8(a, 0) | (mem.read8(a + 1, 0) << 8) |
                    (mem.read8(a + 2, 0) << 16) |
                    (static_cast<uint32_t>(mem.read8(a + 3, 0)) << 24);
            } else {
                v = mem.read32(a, 0);
            }
            v += d.offset;
            out[i] = v;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    r.empty = false;
    r.min_index = lo;
    r.max_index = hi;
    return r;
}

// tphd 2026-12-07: GX2 primitive modes the triangle-list pipelines can draw:
// 4 triangles, 5 triangle fan, 6 triangle strip, 0x11 rects, 0x13 quads,
// 0x14 quad strip. Points / lines / adjacency / tessellation modes have no
// triangle form; the renderer skips those draws (counted, logged once per
// mode as PRIM-SKIP) instead of aborting the run.
inline bool triangle_expandable(uint32_t mode) {
    return mode == 4 || mode == 5 || mode == 6 || mode == 0x11 ||
           mode == 0x13 || mode == 0x14;
}

// tphd-ingame NWIIU_PRIM_LINES: GX2 line modes 2 lines, 3 line strip and 0x12
// line loop draw as a line list (Metal / Vulkan 1-pixel lines).
inline bool line_expandable(uint32_t mode) {
    return mode == 2 || mode == 3 || mode == 0x12;
}

// Only these layouts have an SDL_Vertex decoder. A skipped draw must
// leave the live GPU attachment and any pending clear intact.
inline bool software_triangle_candidate(bool valid, uint32_t stride, uint32_t mode,
                                        uint32_t count) {
    return valid && (stride == 8 || stride == 32) && count >= 3 &&
           triangle_expandable(mode);
}

inline bool instance_element_fits(uint32_t address, uint32_t size, uint64_t skip,
                                  uint32_t offset, uint32_t bytes) {
    if (skip >= size || bytes == 0) return false;
    const uint64_t end = skip + offset + bytes;
    return end <= size && address + end <= (uint64_t{1} << 32);
}

// Line list for line `mode` (every index reduced by `rebase`): pairs for a
// list (a trailing odd index is dropped like the hardware), consecutive pairs
// for a strip, plus the closing pair for a loop of 3+ vertices.
inline void expand_lines(uint32_t mode, std::span<const uint32_t> src,
                         uint32_t rebase, std::vector<uint32_t>& out) {
    out.clear();
    if (mode == 2) {
        const size_t n = src.size() & ~size_t{1};
        out.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            out.push_back(src[i] - rebase);
        }
        return;
    }
    if (mode != 3 && mode != 0x12) {
        throw std::runtime_error("unsupported GX2 line mode " + std::to_string(mode));
    }
    if (src.size() < 2) {
        return;
    }
    out.reserve((src.size() - 1) * 2 + 2);
    for (size_t i = 1; i < src.size(); ++i) {
        out.push_back(src[i - 1] - rebase);
        out.push_back(src[i] - rebase);
    }
    if (mode == 0x12 && src.size() > 2) {
        out.push_back(src.back() - rebase);
        out.push_back(src.front() - rebase);
    }
}

// Triangle list for primitive `mode` straight into uint32, every index
// reduced by `rebase`. Same primitive handling (and the same exception for
// an unsupported mode) as the legacy triangle_indices().
inline void expand_triangles(uint32_t mode, std::span<const uint32_t> src,
                             uint32_t rebase, std::vector<uint32_t>& out) {
    out.clear();
    const auto tri = [&](uint32_t a, uint32_t b, uint32_t c) {
        out.push_back(a - rebase);
        out.push_back(b - rebase);
        out.push_back(c - rebase);
    };
    if (mode == 4) {
        out.resize(src.size());
        for (size_t i = 0; i < src.size(); ++i) {
            out[i] = src[i] - rebase;
        }
    } else if (mode == 6) {
        if (src.size() >= 3) {
            out.reserve((src.size() - 2) * 3);
        }
        for (size_t i = 2; i < src.size(); ++i) {
            if ((i & 1u) == 0) {
                tri(src[i - 2], src[i - 1], src[i]);
            } else {
                tri(src[i - 1], src[i - 2], src[i]);
            }
        }
    } else if (mode == 0x13 || mode == 0x11) {
        out.reserve(src.size() / 4 * 6);
        for (size_t i = 0; i + 3 < src.size(); i += 4) {
            tri(src[i], src[i + 1], src[i + 2]);
            tri(src[i], src[i + 2], src[i + 3]);
        }
    } else if (mode == 5) {  // triangle fan around the first vertex
        for (size_t i = 2; i < src.size(); ++i) {
            tri(src[0], src[i - 1], src[i]);
        }
    } else if (mode == 0x14) {  // quad strip: quad (2k, 2k+1, 2k+3, 2k+2)
        for (size_t i = 0; i + 3 < src.size(); i += 2) {
            tri(src[i], src[i + 1], src[i + 3]);
            tri(src[i], src[i + 3], src[i + 2]);
        }
    } else {
        throw std::runtime_error("unsupported GX2 primitive mode " +
                                 std::to_string(mode));
    }
}

// Index list for any drawable mode: a line list for the line modes, a
// triangle list otherwise (same exception as expand_triangles).
inline void expand_primitives(uint32_t mode, std::span<const uint32_t> src,
                              uint32_t rebase, std::vector<uint32_t>& out) {
    if (line_expandable(mode)) {
        expand_lines(mode, src, rebase, out);
    } else {
        expand_triangles(mode, src, rebase, out);
    }
}

// ---------------------------------------------------------------- vertices
struct InputFmt {
    uint32_t data_format{};
    uint32_t offset{};
    uint32_t endian{};
    uint32_t num_format{};
    bool is_signed{};
    // NWIIU_VTX_INT: integer-typed (scaled/int) narrow attributes carry the
    // integer in the register bits (legacy path; skinning bone indices).
    bool int_bits{};
};

// Half float -> float, bit-identical to the legacy ldexp implementation
// (including the quiet NaN the legacy code returns and its sign flip).
inline float half_to_float(uint16_t h) {
    const uint32_t sign = (static_cast<uint32_t>(h) >> 15) & 1u;
    const uint32_t exponent = (h >> 10) & 0x1Fu;
    const uint32_t mantissa = h & 0x3FFu;
    uint32_t bits;
    if (exponent == 0) {
        // mantissa * 2^-24, exact in float
        const float v = static_cast<float>(mantissa) * 0x1p-24f;
        bits = std::bit_cast<uint32_t>(v);
    } else if (exponent == 31) {
        bits = mantissa ? 0x7FC00000u : 0x7F800000u;
    } else {
        bits = ((exponent + 112u) << 23) | (mantissa << 13);
    }
    return std::bit_cast<float>(bits | (sign << 31));
}

inline uint32_t swap_word(uint32_t w, uint32_t endian) {
    switch (endian) {
    case 0:
        return ((w & 0x000000FFu) << 24) | ((w & 0x0000FF00u) << 8) |
               ((w & 0x00FF0000u) >> 8) | ((w & 0xFF000000u) >> 24);
    case 1: return (w << 16) | (w >> 16);
    case 2: return w;
    default: throw std::runtime_error("invalid Latte vertex endian mode");
    }
}

// Decodes vertices [first, first + count) of one input into `out`
// (count * stream_pitch bytes, pre-sized by the caller). Vertices at or past
// `available` (the legacy buffer vertex count; ignored when stride == 0) are
// left as the caller initialised them (zero). The format/endian switches are
// hoisted out of the vertex loop.
template <class Mem>
void decode_vertices_impl(const Mem& mem, const InputFmt& in, uint32_t address,
                          uint32_t stride, uint32_t available, uint32_t first,
                          uint32_t count, uint8_t* out) {
    const uint32_t pitch = stream_pitch(in.data_format);
    const uint32_t limit =
        stride == 0 ? first + count : std::min(first + count, available);
    if (limit <= first) {
        return;
    }
    const auto put = [](uint8_t* dst, float v) { std::memcpy(dst, &v, 4); };
    const auto base_of = [&](uint32_t v) {
        return address + v * stride + in.offset;
    };
    if (!is_narrow_format(in.data_format)) {
        const uint32_t comps = wide_components(in.data_format);
        (void)swap_word(0, in.endian);  // throws for an invalid endian, like legacy
        const uint32_t e = in.endian;
        for (uint32_t v = first; v < limit; ++v) {
            const uint32_t b = base_of(v);
            uint8_t* dst = out + static_cast<size_t>(v - first) * pitch;
            for (uint32_t c = 0; c < comps; ++c) {
                const uint32_t w = swap_word(mem.read32(b + c * 4, 0), e);
                std::memcpy(dst + c * 4, &w, 4);
            }
        }
        return;
    }
    const uint32_t n = narrow_components(in.data_format);
    const bool sgn = in.is_signed;
    const bool norm = in.num_format == 0;
    for (uint32_t v = first; v < limit; ++v) {
        const uint32_t b = base_of(v);
        uint8_t* dst = out + static_cast<size_t>(v - first) * pitch;
        float val[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        if (in.data_format == 25) {
            const uint32_t packed = swap_word(mem.read32(b, 0), in.endian);
            for (uint32_t c = 0; c < 4; ++c) {
                const uint32_t bits = c == 3 ? 2u : 10u;
                const uint32_t shift = c * 10u;
                const uint32_t mask = (1u << bits) - 1u;
                const uint32_t raw = (packed >> shift) & mask;
                const int32_t sv =
                    static_cast<int32_t>(raw ^ (1u << (bits - 1))) -
                    static_cast<int32_t>(1u << (bits - 1));
                val[c] = sgn
                    ? (norm ? std::max(-1.0f,
                                       static_cast<float>(sv) /
                                           static_cast<float>(
                                               (1u << (bits - 1)) - 1u))
                            : static_cast<float>(sv))
                    : (norm ? static_cast<float>(raw) /
                                  static_cast<float>(mask)
                            : static_cast<float>(raw));
            }
        } else if (in.data_format == 32 || in.data_format == 16) {
            for (uint32_t c = 0; c < n; ++c) {
                val[c] = half_to_float(mem.read16(b + c * 2, 0));
            }
        } else if (in.data_format == 15 || in.data_format == 31) {
            for (uint32_t c = 0; c < n; ++c) {
                const uint16_t raw = mem.read16(b + c * 2, 0);
                if (norm) {
                    val[c] = sgn ? std::max(-1.0f,
                                            static_cast<int16_t>(raw) / 32767.0f)
                                 : raw / 65535.0f;
                } else {
                    val[c] = sgn ? static_cast<float>(static_cast<int16_t>(raw))
                                 : static_cast<float>(raw);
                }
            }
        } else {
            for (uint32_t c = 0; c < n; ++c) {
                const uint8_t raw = mem.read8(b + c, 0);
                val[c] = norm ? (sgn ? std::max(-1.0f,
                                                static_cast<int8_t>(raw) / 127.0f)
                                     : raw / 255.0f)
                              : (sgn ? static_cast<float>(static_cast<int8_t>(raw))
                                     : static_cast<float>(raw));
            }
        }
        if (in.int_bits && in.data_format != 32 && in.data_format != 16) {
            for (uint32_t c = 0; c < n; ++c) {
                const int32_t as_int = static_cast<int32_t>(val[c]);
                std::memcpy(&val[c], &as_int, 4);
            }
        }
        for (uint32_t c = 0; c < 4; ++c) {
            put(dst + c * 4, val[c]);
        }
    }
}

// pmspeed2: bulk-read view. The guest memory slow path (page lookup + bounds
// check per access) dominated vertex/index decode; the renderer copies the
// whole byte range once and the decoders read the copy. `lo` is the guest
// address of p[0]; reads are big-endian like GuestMemory.
struct BulkView {
    const uint8_t* p{};
    uint32_t lo{};
    uint8_t read8(uint32_t a, uint32_t) const { return p[a - lo]; }
    uint16_t read16(uint32_t a, uint32_t) const {
        const uint8_t* q = p + (a - lo);
        return static_cast<uint16_t>((q[0] << 8) | q[1]);
    }
    uint32_t read32(uint32_t a, uint32_t) const {
        const uint8_t* q = p + (a - lo);
        return (uint32_t{q[0]} << 24) | (uint32_t{q[1]} << 16) |
               (uint32_t{q[2]} << 8) | q[3];
    }
};

// Largest range the bulk path copies; anything bigger keeps per-access reads.
inline constexpr uint64_t bulk_max_bytes = 8u << 20;

// Copies guest bytes [lo, lo + n) into `scratch`; false if the memory cannot
// (no read_bytes, too large, wraps the address space, or the range faults:
// the caller then uses the legacy per-access reads).
template <class Mem>
bool bulk_read(const Mem& mem, uint64_t lo, uint64_t n,
               std::vector<uint8_t>& scratch) {
    if constexpr (requires(const Mem& m, std::span<uint8_t> s) {
                      m.read_bytes(uint32_t{0}, s, uint32_t{0});
                  }) {
        if (n == 0 || n > bulk_max_bytes || lo + n > (uint64_t{1} << 32)) {
            return false;
        }
        scratch.resize(static_cast<size_t>(n));
        try {
            mem.read_bytes(static_cast<uint32_t>(lo), scratch, 0);
        } catch (...) {
            return false;
        }
        return true;
    } else {
        (void)mem; (void)lo; (void)n; (void)scratch;
        return false;
    }
}

// Index read with one bulk copy of the index buffer (see BulkView).
template <class Mem>
IndexRange read_indices(const Mem& mem, const DrawDesc& d,
                        std::vector<uint32_t>& out) {
    if (d.indexed && d.count != 0) {
        static thread_local std::vector<uint8_t> scratch;
        if (bulk_read(mem, d.indices, uint64_t{d.count} * index_size(d),
                      scratch)) {
            return read_indices_impl(BulkView{scratch.data(), d.indices}, d,
                                     out);
        }
    }
    return read_indices_impl(mem, d, out);
}

template <class Mem>
void decode_vertices(const Mem& mem, const InputFmt& in, uint32_t address,
                     uint32_t stride, uint32_t available, uint32_t first,
                     uint32_t count, uint8_t* out) {
    const uint32_t eb = element_bytes(in.data_format);
    const uint32_t limit =
        stride == 0 ? first + count : std::min(first + count, available);
    if (eb != 0 && limit > first) {
        static thread_local std::vector<uint8_t> scratch;
        const uint64_t lo = uint64_t{address} + in.offset +
                            (stride == 0 ? 0 : uint64_t{first} * stride);
        const uint64_t hi = stride == 0
                                ? lo + eb
                                : uint64_t{address} + in.offset +
                                      uint64_t{limit - 1} * stride + eb;
        if (hi > lo && bulk_read(mem, lo, hi - lo, scratch)) {
            // Re-based so the impl's address arithmetic stays inside the copy
            // (stride == 0 reads the same element for every vertex).
            const BulkView view{scratch.data(), static_cast<uint32_t>(lo)};
            decode_vertices_impl(view, in, address, stride, available, first,
                                 count, out);
            return;
        }
    }
    decode_vertices_impl(mem, in, address, stride, available, first, count,
                         out);
}

// ------------------------------------------------- stream-out input gather
// nxsofast: the stream-out input rows (soIn: vertex v, slot s at
// (v * slots + s) * 16, the first min(pitch, 16) bytes of the decoded element)
// for the legacy and GPU-kernel stream-out path.
struct SoSlot {
    uint32_t buffer{};  // attribute buffer index (caller checked < buffers)
    InputFmt fmt{};
    bool skip{};        // gathered elsewhere (GPU chain): row stays zero
};
struct SoBuffer {
    uint32_t address{};
    uint32_t stride{};
    uint32_t size{};
    bool valid{};       // false: rows stay zero, like an unbound input
};
struct SoGatherScratch {
    std::vector<uint8_t> bulk;
    std::vector<uint8_t> decoded;
    std::vector<uint8_t> done;
    uint64_t bulk_reads{};   // union copies made (once = true)
    uint64_t fallbacks{};    // buffers whose union could not be bulk-read
};

// `input` is vertices * max(1, slots) * 16 bytes, zeroed by the caller.
// once = false: the legacy loop (decode_vertices per slot, one bulk copy of
// the slot's span each). once = true: the live slots of one attribute buffer
// share one bulk copy of the union of their spans and decode from it; a
// buffer whose union cannot be copied (too big, faults) and slots of an
// unsupported format take the per-slot call. Output is byte-identical: each
// slot reads the same guest bytes either way.
template <class Mem>
void gather_so_input(const Mem& mem, std::span<const SoSlot> slots,
                     std::span<const SoBuffer> buffers, uint32_t first,
                     uint32_t vertices, uint8_t* input, SoGatherScratch& sc,
                     bool once) {
    const uint32_t n = static_cast<uint32_t>(slots.size());
    const auto put = [&](uint32_t s, uint32_t pitch) {
        const uint32_t w = std::min<uint32_t>(pitch, 16u);
        for (uint32_t v = 0; v < vertices; ++v) {
            std::memcpy(input + (size_t{v} * n + s) * 16u,
                        sc.decoded.data() + size_t{v} * pitch, w);
        }
    };
    const auto one = [&](uint32_t s) {
        const SoSlot& in = slots[s];
        const SoBuffer& src = buffers[in.buffer];
        const uint32_t pitch = stream_pitch(in.fmt.data_format);
        const uint32_t available = src.stride == 0 ? 0u : src.size / src.stride;
        sc.decoded.assign(size_t{vertices} * pitch, 0);
        decode_vertices(mem, in.fmt, src.address, src.stride, available, first,
                        vertices, sc.decoded.data());
        put(s, pitch);
    };
    if (!once) {
        for (uint32_t s = 0; s < n; ++s) {
            if (!slots[s].skip && buffers[slots[s].buffer].valid) one(s);
        }
        return;
    }
    sc.done.assign(n, 0);
    for (uint32_t s = 0; s < n; ++s) {
        if (sc.done[s] || slots[s].skip) continue;
        const uint32_t b = slots[s].buffer;
        const SoBuffer& src = buffers[b];
        if (!src.valid) continue;
        const uint32_t available = src.stride == 0 ? 0u : src.size / src.stride;
        const uint32_t limit = src.stride == 0 ? first + vertices
                                               : std::min(first + vertices, available);
        // the union of the spans decode_vertices would copy per slot
        uint64_t lo = ~uint64_t{0}, hi = 0;
        uint32_t members = 0;
        for (uint32_t s2 = s; s2 < n; ++s2) {
            const SoSlot& in = slots[s2];
            if (in.skip || in.buffer != b) continue;
            const uint32_t eb = element_bytes(in.fmt.data_format);
            if (eb == 0 || limit <= first) continue;
            const uint64_t a = uint64_t{src.address} + in.fmt.offset +
                               (src.stride == 0 ? 0 : uint64_t{first} * src.stride);
            const uint64_t z = src.stride == 0
                                   ? a + eb
                                   : uint64_t{src.address} + in.fmt.offset +
                                         uint64_t{limit - 1} * src.stride + eb;
            if (z <= a) continue;
            lo = std::min(lo, a);
            hi = std::max(hi, z);
            ++members;
        }
        const bool bulk = members > 1 && hi > lo && bulk_read(mem, lo, hi - lo, sc.bulk);
        if (bulk) ++sc.bulk_reads;
        else if (members > 1) ++sc.fallbacks;
        for (uint32_t s2 = s; s2 < n; ++s2) {
            const SoSlot& in = slots[s2];
            if (in.skip || in.buffer != b) continue;
            sc.done[s2] = 1;
            const uint32_t eb = element_bytes(in.fmt.data_format);
            const uint64_t a = uint64_t{src.address} + in.fmt.offset +
                               (src.stride == 0 ? 0 : uint64_t{first} * src.stride);
            const uint64_t z = src.stride == 0
                                   ? a + eb
                                   : uint64_t{src.address} + in.fmt.offset +
                                         uint64_t{limit - 1} * src.stride + eb;
            if (!bulk || eb == 0 || limit <= first || z <= a) {
                one(s2);
                continue;
            }
            const uint32_t pitch = stream_pitch(in.fmt.data_format);
            sc.decoded.assign(size_t{vertices} * pitch, 0);
            decode_vertices_impl(BulkView{sc.bulk.data(), static_cast<uint32_t>(lo)},
                                 in.fmt, src.address, src.stride, available, first,
                                 vertices, sc.decoded.data());
            put(s2, pitch);
        }
    }
}

// ------------------------------------------------------------ read ranges
struct ByteRange {
    uint32_t begin{};
    uint32_t end{};  // exclusive
    bool operator==(const ByteRange&) const = default;
};

// One vertex input as the range function sees it: the bound attribute buffer
// plus the input's offset and format.
struct InputRef {
    uint32_t buffer_address{};
    uint32_t buffer_size{};
    uint32_t stride{};
    uint32_t offset{};
    uint32_t data_format{};
};

// Largest decoded range the used-range path accepts; beyond it the renderer
// keeps the legacy whole-buffer decode (a corrupt index must not allocate GBs).
inline constexpr uint32_t max_range_vertices = 1u << 22;

// Vertices the legacy decode would produce for one buffer.
inline uint32_t legacy_vertices(const InputRef& in, uint32_t max_index) {
    return in.stride == 0 ? max_index + 1 : in.buffer_size / in.stride;
}

inline void merge_ranges(std::vector<ByteRange>& r) {
    std::sort(r.begin(), r.end(), [](const ByteRange& a, const ByteRange& b) {
        return a.begin < b.begin;
    });
    size_t w = 0;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i].end <= r[i].begin) {
            continue;
        }
        if (w > 0 && r[i].begin <= r[w - 1].end) {
            r[w - 1].end = std::max(r[w - 1].end, r[i].end);
        } else {
            r[w++] = r[i];
        }
    }
    r.resize(w);
}

// The guest byte ranges one draw reads, given the already computed index
// range: the index buffer (indexed draws) plus, per input, the elements of
// vertices [min_index, max_index] clamped to the buffer's vertex count
// (stride 0: the single constant element). Sorted, disjoint, merged.
// Instancing does not change the set (the renderer has no instance-step
// attributes). `index_range.empty` -> index buffer only (nothing is drawn).
inline std::vector<ByteRange>
read_ranges_for(const DrawDesc& d, const IndexRange& index_range,
                std::span<const InputRef> inputs) {
    std::vector<ByteRange> r;
    if (d.indexed && d.count != 0) {
        r.push_back({d.indices, d.indices + d.count * index_size(d)});
    }
    if (!index_range.empty) {
        for (const InputRef& in : inputs) {
            const uint32_t eb = element_bytes(in.data_format);
            if (eb == 0) {
                continue;
            }
            if (in.stride == 0) {
                r.push_back({in.buffer_address + in.offset,
                             in.buffer_address + in.offset + eb});
                continue;
            }
            const auto window = gx2_vertex_window(in.buffer_size, in.stride,
                                                  index_range.min_index, index_range.max_index);
            if (window.end == 0) continue;
            r.push_back({in.buffer_address + in.offset + window.begin,
                         in.buffer_address + in.offset + (window.end - in.stride) + eb});
        }
    }
    merge_ranges(r);
    return r;
}

// Convenience for capture callers: reads the indices from `mem` (live guest
// memory), then returns the ranges. `index_scratch` is reused between calls.
template <class Mem>
std::vector<ByteRange> read_ranges(const Mem& mem, const DrawDesc& d,
                                   std::span<const InputRef> inputs,
                                   std::vector<uint32_t>& index_scratch,
                                   IndexRange* index_range_out = nullptr) {
    const IndexRange ir = read_indices(mem, d, index_scratch);
    if (index_range_out != nullptr) {
        *index_range_out = ir;
    }
    return read_ranges_for(d, ir, inputs);
}

// ----------------------------------------------------------- stream cache
struct StreamKey {
    uint32_t address{};
    uint32_t stride{};
    uint32_t offset{};
    uint32_t data_format{};
    uint32_t endian{};
    uint32_t num_format{};
    uint32_t is_signed{};
    uint32_t first{};
    uint32_t count{};
    uint32_t available{};
    auto tuple() const {
        return std::tuple{address, stride, offset, data_format, endian,
                          num_format, is_signed, first, count, available};
    }
    bool operator<(const StreamKey& o) const { return KeyLess{}(tuple(), o.tuple()); }
};

inline uint64_t mix64(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 32;
    return h;
}

// Signature of exactly the guest bytes a StreamKey decodes from.
template <class Mem>
uint64_t raw_stream_signature_impl(const Mem& mem, const StreamKey& k) {
    const uint32_t eb = element_bytes(k.data_format);
    const uint32_t limit =
        k.stride == 0 ? k.first + k.count : std::min(k.first + k.count, k.available);
    uint64_t h = 0xCBF29CE484222325ull;
    if (limit <= k.first) {
        return h;
    }
    const uint32_t vertices = k.stride == 0 ? 1u : limit - k.first;
    for (uint32_t v = 0; v < vertices; ++v) {
        const uint32_t a =
            k.address + (k.stride == 0 ? 0u : (k.first + v) * k.stride) + k.offset;
        uint32_t i = 0;
        for (; i + 4 <= eb; i += 4) {
            h = mix64(h, mem.read32(a + i, 0));
        }
        for (; i < eb; ++i) {
            h = mix64(h, mem.read8(a + i, 0));
        }
    }
    return h;
}

// pmspeed2: signature over a bulk copy (p[0] = first element byte): 64-bit
// loads and four interleaved lanes (the per-word serial multiply chain of the
// slow signature was ~8 % of the harbour main thread). Not equal to
// raw_stream_signature_impl by design; insert and find both use the wrapper,
// and a bulk-read failure at worst costs one spurious re-decode.
inline uint64_t bulk_stream_signature(const uint8_t* p, const StreamKey& k,
                                      uint32_t eb, uint32_t vertices) {
    constexpr uint64_t K = 0x9E3779B97F4A7C15ull;
    const auto elem = [&](uint64_t h, const uint8_t* q) {
        uint32_t i = 0;
        for (; i + 8 <= eb; i += 8) {
            uint64_t w;
            std::memcpy(&w, q + i, 8);
            h = (h ^ w) * K;
        }
        if (i + 4 <= eb) {
            uint32_t w;
            std::memcpy(&w, q + i, 4);
            h = (h ^ w) * K;
            i += 4;
        }
        for (; i < eb; ++i) {
            h = (h ^ q[i]) * K;
        }
        return h;
    };
    const size_t step = k.stride == 0 ? 0 : k.stride;
    uint64_t h0 = 0xCBF29CE484222325ull, h1 = h0 ^ 1, h2 = h0 ^ 2, h3 = h0 ^ 3;
    uint32_t v = 0;
    for (; v + 4 <= vertices; v += 4) {
        h0 = elem(h0, p + step * v);
        h1 = elem(h1, p + step * (v + 1));
        h2 = elem(h2, p + step * (v + 2));
        h3 = elem(h3, p + step * (v + 3));
    }
    for (; v < vertices; ++v) {
        h0 = elem(h0, p + step * v);
    }
    uint64_t h = h0;
    h = (h ^ (h >> 29) ^ h1) * K;
    h = (h ^ (h >> 29) ^ h2) * K;
    h = (h ^ (h >> 29) ^ h3) * K;
    return h ^ (h >> 32);
}

// pmspeed2: same signature over one bulk copy of the byte range (the per-word
// slow guest reads were ~9 % of the harbour main thread with VTX_CACHE on).
template <class Mem>
uint64_t raw_stream_signature(const Mem& mem, const StreamKey& k) {
    const uint32_t eb = element_bytes(k.data_format);
    const uint32_t limit =
        k.stride == 0 ? k.first + k.count : std::min(k.first + k.count, k.available);
    if (eb != 0 && limit > k.first) {
        static thread_local std::vector<uint8_t> scratch;
        const uint64_t lo = uint64_t{k.address} + k.offset +
                            (k.stride == 0 ? 0 : uint64_t{k.first} * k.stride);
        const uint64_t hi = k.stride == 0
                                ? lo + eb
                                : uint64_t{k.address} + k.offset +
                                      uint64_t{limit - 1} * k.stride + eb;
        if (hi > lo && bulk_read(mem, lo, hi - lo, scratch)) {
            return bulk_stream_signature(scratch.data(), k, eb,
                                         k.stride == 0 ? 1u : limit - k.first);
        }
    }
    return raw_stream_signature_impl(mem, k);
}

// pmspeed3 (NWIIU_VTX_CACHE_FAST): hash of the whole interleaved span a stream
// lives in, straight from guest memory when it is flat-mapped (no copy), 64-bit
// words on 8 independent lanes. All attributes of one interleaved buffer share
// one hash through StreamCache's per-swap span memo. Bytes of the span outside
// this attribute change the signature too (one spurious re-decode, never a
// missed change).
inline uint64_t span_hash(const uint8_t* p, size_t n) {
    constexpr uint64_t K = 0x9E3779B97F4A7C15ull;
    const auto rotl = [](uint64_t x, int r) { return (x << r) | (x >> (64 - r)); };
    uint64_t h[8];
    for (int i = 0; i < 8; ++i) h[i] = 0xCBF29CE484222325ull + uint64_t(i) * K;
    size_t i = 0;
    for (; i + 64 <= n; i += 64) {
        for (int l = 0; l < 8; ++l) {
            uint64_t w;
            std::memcpy(&w, p + i + l * 8, 8);
            h[l] = (rotl(h[l], 31) ^ w) * K;
        }
    }
    uint64_t t = n;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        t = (rotl(t, 31) ^ w) * K;
    }
    for (; i < n; ++i) t = (rotl(t, 31) ^ p[i]) * K;
    uint64_t r = t;
    for (int l = 0; l < 8; ++l) r = (rotl(r, 29) ^ h[l]) * K;
    return r ^ (r >> 32);
}

// Byte span [lo, hi) of guest memory a key's stream is read from, widened to
// whole strides. Returns false when the key reads nothing.
inline bool stream_span(const StreamKey& k, uint64_t& lo, uint64_t& hi) {
    const uint32_t eb = element_bytes(k.data_format);
    const uint32_t limit =
        k.stride == 0 ? k.first + k.count : std::min(k.first + k.count, k.available);
    if (eb == 0 || limit <= k.first) {
        return false;
    }
    if (k.stride == 0) {
        lo = uint64_t{k.address} + k.offset;
        hi = lo + eb;
        return true;
    }
    lo = uint64_t{k.address} + uint64_t{k.first} * k.stride;
    hi = std::max(uint64_t{k.address} + uint64_t{limit} * k.stride,
                  uint64_t{k.address} + k.offset +
                      uint64_t{limit - 1} * k.stride + eb);
    return true;
}

// Signature of a key's span, or nullopt when the span cannot be read in one
// piece (caller falls back to raw_stream_signature).
template <class Mem>
std::optional<uint64_t> span_signature_of(const Mem& mem, uint64_t lo, uint64_t hi) {
    const uint64_t n = hi - lo;
    if (n == 0 || n > bulk_max_bytes || hi > (uint64_t{1} << 32)) {
        return std::nullopt;
    }
    if constexpr (requires(const Mem& m) {
                      m.visit_bytes(uint32_t{0}, uint64_t{0}, uint32_t{0},
                                    [](const uint8_t*, size_t) {});
                  }) {
        // Zero-copy: one chunk for a flat mapping, one per page otherwise.
        uint64_t acc = 0;
        bool first = true;
        bool ok = false;
        try {
            ok = mem.visit_bytes(
                static_cast<uint32_t>(lo), n, 0,
                [&](const uint8_t* p, size_t len) {
                    const uint64_t h = span_hash(p, len);
                    acc = first ? h : (((acc << 29) | (acc >> 35)) ^ h) *
                                          0x9E3779B97F4A7C15ull;
                    first = false;
                });
        } catch (...) {
            return std::nullopt;
        }
        if (ok) {
            return acc;
        }
    }
    if constexpr (requires(const Mem& m) {
                      m.flat_span(uint32_t{0}, uint64_t{0});
                  }) {
        if (const uint8_t* p = mem.flat_span(static_cast<uint32_t>(lo), n)) {
            return span_hash(p, static_cast<size_t>(n));
        }
    }
    static thread_local std::vector<uint8_t> scratch;
    if (bulk_read(mem, lo, n, scratch)) {
        return span_hash(scratch.data(), scratch.size());
    }
    return std::nullopt;
}

struct StreamCacheStats {
    uint64_t hits{};
    uint64_t misses{};
    uint64_t stale{};       // present but the raw bytes changed
    uint64_t evicted{};
    uint64_t invalidated{};
    uint64_t span_hashes{};     // pmspeed3 span signatures computed
    uint64_t span_memo_hits{};  // pmspeed3 span signatures reused in a swap
    // nxrendergrow NWIIU_NX_RENDER_BOUND verify: lookups where the bounded set says "not dynamic" but the legacy
    // set says "dynamic" (disagree), and of those the ones whose bytes really
    // changed inside the swap, i.e. a stale decode the bound would have reused (unsafe).
    uint64_t dyn_disagree{};
    uint64_t dyn_unsafe{};
};

// Decoded vertex streams keyed by what they were decoded from. Each entry's
// raw-byte signature is re-verified at most once per swap (like textures);
// attribute-buffer invalidates clear everything. Bounded by entries and bytes,
// least recently used swap evicted first.
class StreamCache {
public:
    explicit StreamCache(size_t max_entries = 4096,
                         size_t max_bytes = 96u << 20)
        : max_entries_(max_entries), max_bytes_(max_bytes) {}
    StreamCache(const StreamCache&) = delete;  // lru_ points into map_
    StreamCache& operator=(const StreamCache&) = delete;

    // Verify dynamic streams on every use and other streams once a swap.
    template <class SigFn>
    const std::vector<uint8_t>* find(const StreamKey& key, uint64_t swap,
                                     SigFn&& signature) {
        const auto it = map_.find(key);
        if (it == map_.end()) {
            ++stats_.misses;
            return nullptr;
        }
        Entry& e = it->second;
        // pmspeed: a stream that was ever found stale is rewritten by the CPU
        // (skinned characters, ring buffers), possibly several times inside one
        // swap, so its bytes are re-verified on every use, not once per swap.
        static const bool verify_all = [] {
            const char* v = std::getenv("NWIIU_VTX_CACHE_VERIFY");
            return v != nullptr && v[0] != '\0' && v[0] != '0';
        }();  // diagnostic: re-verify every use
        const bool dynamic = verify_all || is_dynamic(key);
        // nxrendergrow verify: would the bounded set have skipped this check?
        const bool bound_skip = dyn_verify_ && !verify_all && dynamic &&
                                e.verified_swap == swap && !bounded_dynamic(key);
        if (bound_skip) ++stats_.dyn_disagree;
        if (dynamic || e.verified_swap != swap) {
            uint64_t current;
            if constexpr (std::is_invocable_v<SigFn, bool>) {
                current = signature(dynamic);
            } else {
                current = signature();
            }
            if (current != e.signature) {
                ++stats_.stale;
                ++stats_.misses;
                if (bound_skip) ++stats_.dyn_unsafe;
                mark_dynamic(key);
                drop(it);
                return nullptr;
            }
            e.verified_swap = swap;
        }
        e.used_swap = swap;
        e.tick = ++tick_;
        lru_.splice(lru_.end(), lru_, e.pos);  // O(1) touch
        ++stats_.hits;
        return e.data.get();
    }

    // pmgmem NWIIU_VTX_VIEW: same lookup, returns the shared entry bytes so
    // the draw can reference them instead of copying.
    template <class SigFn>
    std::shared_ptr<const std::vector<uint8_t>> find_shared(
        const StreamKey& key, uint64_t swap, SigFn&& signature) {
        const auto* hit = find(key, swap, std::forward<SigFn>(signature));
        if (hit == nullptr) {
            return nullptr;
        }
        return map_.find(key)->second.data;
    }

    // pmspeed3: per-swap memo of span signatures (see span_hash). Entries are
    // dropped when the swap changes or any invalidate arrives. `fresh` skips
    // the lookup (dynamic streams are re-verified on every use) but still
    // refreshes the memo.
    template <class Mem>
    uint64_t span_signature(const Mem& mem, const StreamKey& key, uint64_t swap,
                            bool fresh) {
        uint64_t lo = 0, hi = 0;
        if (!stream_span(key, lo, hi)) {
            return raw_stream_signature(mem, key);
        }
        // nxgen (write_gen.h): a span whose write generation did not move
        // since its last signature, and whose bytes are the ones at that
        // generation (gen <= the command's capture epoch), reuses it.
        // revA: only a span inside the 32-bit space. One that crosses 2^32 is read
        // wrapped (raw_stream_signature) while range_gen stops at 2^32, so a write to
        // the wrapped low pages would not move the generation.
        if (gen_map_ != nullptr && hi <= (uint64_t{1} << 32) && hi - lo <= 0xFFFFFFFFull &&
            gen_map_->usable()) {
            const auto address = static_cast<uint32_t>(lo);
            const auto size = static_cast<uint32_t>(hi - lo);
            const uint32_t gen = gen_map_->range_gen(address, size);
            bool bad = false;
            const uint64_t sig = wgen::gen_signature(
                gen_memo_, address, size, gen, gen <= gen_epoch_, gen_fast_, gen_verify_,
                wgen::kSpan, *gen_counters_,
                // verify compares with a true re-hash (no per-swap memo)
                [&] { return span_signature_plain(mem, key, lo, hi, swap, fresh || gen_verify_); },
                &bad);
            if (bad && wgen::mismatch_log_slot()) {
                std::fprintf(stderr, "nxgen-mismatch kind=span addr=%08X size=%u gen=%u class=%s swap=%llu\n",
                             address, size, gen, wgen::address_class(address),
                             static_cast<unsigned long long>(swap));
            }
            return sig;
        }
        return span_signature_plain(mem, key, lo, hi, swap, fresh);
    }

    // nxgen: generation-keyed span signatures. `fast` reuses, `verify`
    // compares every possible reuse with a fresh hash (counters shared with
    // the renderer's nxgen line). Off when map is null (default).
    void set_gen(const wgen::Map* map, bool fast, bool verify, wgen::KindCounters* counters) {
        gen_map_ = counters != nullptr ? map : nullptr;
        gen_fast_ = fast;
        gen_verify_ = verify;
        gen_counters_ = counters;
    }
    // Render thread, per command: generation clock at the command's capture
    // (~0u = bytes are read now: sync mode).
    void set_gen_epoch(uint32_t epoch) { gen_epoch_ = epoch; }

private:
    template <class Mem>
    uint64_t span_signature_plain(const Mem& mem, const StreamKey& key, uint64_t lo, uint64_t hi,
                                  uint64_t swap, bool fresh) {
        if (memo_swap_ != swap) {
            memo_.clear();
            flat_memo_.clear();
            memo_swap_ = swap;
        }
        const auto id = std::make_pair(lo, hi);
        if (!fresh) {
            if (flat_memo_on_) {
                if (const auto* hit = flat_memo_.find(id)) {
                    ++stats_.span_memo_hits;
                    return *hit;
                }
            } else if (const auto it = memo_.find(id); it != memo_.end()) {
                ++stats_.span_memo_hits;
                return it->second;
            }
        }
        const auto sig = span_signature_of(mem, lo, hi);
        if (!sig) {
            return raw_stream_signature(mem, key);
        }
        ++stats_.span_hashes;
        if (flat_memo_on_)
            flat_memo_.insert_or_assign(id, *sig);
        else
            memo_[id] = *sig;
        return *sig;
    }

public:

    void insert(const StreamKey& key, std::vector<uint8_t> data, uint64_t signature,
                uint64_t swap) {
        insert_impl(key,
                    std::make_shared<const std::vector<uint8_t>>(std::move(data)),
                    signature, swap);
    }
    // Constant and per-instance inputs can occupy the same ring-buffer
    // address in consecutive draws. Recheck their single element even on
    // the first reuse within a swap, including prepared-draw validation.
    bool is_dynamic(const StreamKey& key) const {
        if (key.stride == 0) return true;
        if (dyn_cap_ != 0 && !dyn_verify_) return bounded_dynamic(key);
        return dynamic_.count(key) != 0;
    }
    // nxrendergrow NWIIU_NX_RENDER_BOUND: cap = 0 keeps the legacy unbounded
    // set (default). cap > 0: two generations of at most cap / 2 keys; a key
    // found in the old one moves to the current one. verify: the legacy set
    // still decides, the bounded one only counts (dyn_disagree / dyn_unsafe).
    void set_dynamic_bound(size_t cap, bool verify) {
        dyn_cap_ = cap < 2 ? cap * 2 : cap;
        dyn_verify_ = cap != 0 && verify;
    }
    uint64_t dynamic_rotations() const { return dyn_rot_; }
    size_t dynamic_size() const {
        return dyn_cap_ != 0 && !dyn_verify_ ? dyn_cur_.size() + dyn_old_.size() : dynamic_.size();
    }
    // pmgmem: insert already-shared bytes (no copy); the caller keeps a
    // reference as the draw's view. Returns false when the cache refused it.
    bool insert_shared(const StreamKey& key,
                       std::shared_ptr<const std::vector<uint8_t>> data,
                       uint64_t signature, uint64_t swap) {
        insert_impl(key, std::move(data), signature, swap);
        return map_.count(key) != 0;
    }

    // Guest wrote [begin, end): drops every stream decoded from an overlapping
    // byte range (GX2Invalidate attribute-buffer mode).
    // nxrcpu NWIIU_RCPU_INVAL=1: the same set of entries is found through a
    // source-range index (narrow ranges by begin address, wide/wrapped ones in
    // a side set) instead of walking the whole map per invalidate (HW hw22
    // hub: invalidate_range + map iteration ~15 % of the render thread).
    void invalidate_range(uint32_t begin, uint32_t end) {
        memo_.clear();
        flat_memo_.clear();
        if (indexed_) {
            invalidate_indexed(begin, end);
            return;
        }
        for (auto it = map_.begin(); it != map_.end();) {
            const ByteRange r = source_range(it->first);
            if (r.begin < end && begin < r.end) {
                bytes_ -= it->second.data->size();
                lru_.erase(it->second.pos);
                it = map_.erase(it);
                ++stats_.invalidated;
            } else {
                ++it;
            }
        }
    }

    static ByteRange source_range(const StreamKey& k) {
        const uint32_t eb = element_bytes(k.data_format);
        if (k.stride == 0) {
            return {k.address + k.offset, k.address + k.offset + eb};
        }
        const uint32_t limit = std::min(k.first + k.count, k.available);
        if (limit <= k.first) {
            return {k.address, k.address};
        }
        return {k.address + k.offset + k.first * k.stride,
                k.address + k.offset + (limit - 1) * k.stride + eb};
    }

private:
    void insert_impl(const StreamKey& key,
                     std::shared_ptr<const std::vector<uint8_t>> data,
                     uint64_t signature, uint64_t swap) {
        if (data->size() > max_bytes_ / 4) {
            return;  // never let one stream flush the cache
        }
        if (const auto old = map_.find(key); old != map_.end()) {
            drop(old);
        }
        bytes_ += data->size();
        Entry e;
        e.data = std::move(data);
        e.signature = signature;
        e.verified_swap = swap;
        e.used_swap = swap;
        e.tick = ++tick_;
        const auto ins = map_.emplace(key, std::move(e)).first;
        ins->second.pos = lru_.insert(lru_.end(), &ins->first);
        if (indexed_) index_add(ins->first, ins->second);
        while (map_.size() > max_entries_ || bytes_ > max_bytes_) {
            evict_one();
        }
    }

public:
    void invalidate_all() {
        memo_.clear();
        flat_memo_.clear();
        stats_.invalidated += map_.size();
        map_.clear();
        lru_.clear();
        bytes_ = 0;
        by_begin_.clear();
        wide_.clear();
        max_span_ = 0;
    }
    // nxrcpu: index on/off (tests / A-B; set before the first insert).
    void set_indexed(bool on) { indexed_ = on; }
    bool indexed() const { return indexed_; }
    // Ranges longer than this (or wrapping the address space) are kept in the
    // linear side set so the begin-address window stays short.
    static constexpr uint32_t kNarrowSpanMax = 1u << 20;
    // Test / A-B hook: false = the legacy O(n) scan for the victim.
    void set_lru(bool on) { lru_on_ = on; }
    bool contains(const StreamKey& key) const { return map_.count(key) != 0; }

    size_t size() const { return map_.size(); }
    size_t bytes() const { return bytes_; }
    const StreamCacheStats& stats() const { return stats_; }

private:
    struct Entry {
        std::shared_ptr<const std::vector<uint8_t>> data;
        uint64_t signature{};
        uint64_t verified_swap{};
        uint64_t used_swap{};
        uint64_t tick{};
        std::list<const StreamKey*>::iterator pos;  // node in lru_
        // nxrcpu NWIIU_RCPU_INVAL: node in by_begin_ (narrow) or member of wide_
        std::multimap<uint32_t, const StreamKey*>::iterator ipos{};
        bool wide{};
    };
    void drop(std::map<StreamKey, Entry>::iterator it) {
        bytes_ -= it->second.data->size();
        lru_.erase(it->second.pos);
        if (indexed_) index_remove(it->first, it->second);
        map_.erase(it);
    }
    void index_add(const StreamKey& key, Entry& e) {
        const ByteRange r = source_range(key);
        if (r.end < r.begin || r.end - r.begin > kNarrowSpanMax) {
            e.wide = true;
            wide_.insert(&key);
            return;
        }
        e.wide = false;
        max_span_ = std::max(max_span_, r.end - r.begin);
        e.ipos = by_begin_.emplace(r.begin, &key);
    }
    void index_remove(const StreamKey& key, Entry& e) {
        if (e.wide) {
            wide_.erase(&key);
        } else {
            by_begin_.erase(e.ipos);
        }
        if (by_begin_.empty()) max_span_ = 0;
    }
    // Every narrow entry overlapping [begin, end) has r.begin in
    // [begin - max_span_, end); wide ones are checked one by one.
    void invalidate_indexed(uint32_t begin, uint32_t end) {
        inval_hits_.clear();
        const uint32_t lo = begin > max_span_ ? begin - max_span_ : 0;
        for (auto i = by_begin_.lower_bound(lo); i != by_begin_.end() && i->first < end; ++i) {
            const ByteRange r = source_range(*i->second);
            if (r.begin < end && begin < r.end) inval_hits_.push_back(i->second);
        }
        for (const StreamKey* k : wide_) {
            const ByteRange r = source_range(*k);
            if (r.begin < end && begin < r.end) inval_hits_.push_back(k);
        }
        for (const StreamKey* k : inval_hits_) {
            const auto it = map_.find(*k);
            if (it == map_.end()) continue;
            drop(it);
            ++stats_.invalidated;
        }
    }
    // Victim = least (used_swap, tick). Both are set together on every touch
    // and the swap argument never decreases, so that order is the touch order:
    // the front of lru_. The scan is kept as the NWIIU_STREAM_LRU=0 fallback.
    void evict_one() {
        auto victim = map_.begin();
        if (lru_on_) {
            victim = map_.find(*lru_.front());
        } else {
            for (auto it = map_.begin(); it != map_.end(); ++it) {
                if (std::tie(it->second.used_swap, it->second.tick) <
                    std::tie(victim->second.used_swap, victim->second.tick)) {
                    victim = it;
                }
            }
        }
        drop(victim);
        ++stats_.evicted;
    }
    size_t max_entries_;
    size_t max_bytes_;
    size_t bytes_{};
    uint64_t tick_{};
    std::map<StreamKey, Entry> map_;
    std::list<const StreamKey*> lru_;  // oldest touch first; keys live in map_
    bool lru_on_ = [] {
        const char* v = std::getenv("NWIIU_STREAM_LRU");
        return !(v != nullptr && v[0] == '0');
    }();
    std::set<StreamKey> dynamic_;  // keys that went stale at least once
    // nxrendergrow: bounded twin of dynamic_ (see set_dynamic_bound).
    size_t dyn_cap_{};
    bool dyn_verify_{};
    mutable std::set<StreamKey> dyn_cur_, dyn_old_;
    mutable uint64_t dyn_rot_{};
    void dyn_rotate_if_full() const {
        if (dyn_cur_.size() < dyn_cap_ / 2) return;
        dyn_old_.swap(dyn_cur_);
        dyn_cur_.clear();
        ++dyn_rot_;
    }
    bool bounded_dynamic(const StreamKey& key) const {
        if (dyn_cur_.count(key) != 0) return true;
        const auto it = dyn_old_.find(key);
        if (it == dyn_old_.end()) return false;
        dyn_old_.erase(it);
        dyn_cur_.insert(key);
        dyn_rotate_if_full();
        return true;
    }
    void mark_dynamic(const StreamKey& key) {
        if (dyn_cap_ == 0 || dyn_verify_) dynamic_.insert(key);
        if (dyn_cap_ != 0 && dyn_cur_.insert(key).second) {
            dyn_old_.erase(key);
            dyn_rotate_if_full();
        }
    }
    std::map<std::pair<uint64_t, uint64_t>, uint64_t, KeyLess> memo_;
    // nxmalloc NWIIU_NX_MALLOC=1: the span memo without a tree node per insert (capacity kept across clears).
    bool flat_memo_on_{nxmalloc::on()};
    flat::FlatMap<std::pair<uint64_t, uint64_t>, uint64_t> flat_memo_;
    uint64_t memo_swap_{~uint64_t{0}};
    StreamCacheStats stats_;
    // nxgen (write_gen.h), render thread only
    const wgen::Map* gen_map_{};
    wgen::KindCounters* gen_counters_{};
    wgen::SigMemo gen_memo_{4096};
    uint32_t gen_epoch_{~0u};
    bool gen_fast_{}, gen_verify_{};
    bool indexed_ = [] {  // nxrcpu NWIIU_RCPU_INVAL=1 (default off)
        const char* v = std::getenv("NWIIU_RCPU_INVAL");
        return v != nullptr && v[0] == '1';
    }();
    std::multimap<uint32_t, const StreamKey*> by_begin_;
    std::set<const StreamKey*> wide_;
    uint32_t max_span_{};
    std::vector<const StreamKey*> inval_hits_;
};

// ------------------------------------------------------- invalidate log
// Consumes a ring of GX2Invalidate records (`Record{mode, buffer, size}`;
// `seq` counts all calls ever made, the ring keeps the last N) exactly once.
// `on_range(mode, begin, end)` is called per ranged record; `on_all(mode)` when
// records were lost to ring overflow. Unbounded records (size 0 or
// 0xFFFFFFFF, e.g. Color Splash's GX2Invalidate(0xF, 0, -1) before every
// draw group) are NOT applied: they carry no range, honouring them would wipe
// the memo/cache per draw, and both are already re-verified by content once
// per swap. `on_unbounded(mode)` just counts them. A guest that rewrites a
// vertex buffer or shader inside a swap and only signals it with an unbounded
// invalidate is therefore stale until the next swap (gates stay off by
// default for that reason).
template <class Ring, class OnRange, class OnAll, class OnUnbounded>
void drain_invalidates(uint64_t& seen, uint64_t seq, const Ring& ring,
                       OnRange&& on_range, OnAll&& on_all,
                       OnUnbounded&& on_unbounded) {
    if (seen == seq) {
        return;
    }
    if (seq - seen > ring.size()) {
        seen = seq;
        on_all(~0u);
        return;
    }
    for (; seen < seq; ++seen) {
        const auto& r = ring[seen % ring.size()];
        if (r.size == 0 || r.size == 0xFFFFFFFFu) {
            on_unbounded(r.mode);
        } else {
            on_range(r.mode, r.buffer, r.buffer + r.size);
        }
    }
}

// ------------------------------------------------------------ shader memo
struct ShaderTriple {
    uint32_t vs{};
    uint32_t ps{};
    uint32_t fs{};
    auto tuple() const { return std::tuple{vs, ps, fs}; }
    bool operator<(const ShaderTriple& o) const { return tuple() < o.tuple(); }
};

// Descriptor layout (same offsets the legacy hash uses).
struct ShaderLayout {
    uint32_t size_offset;
    uint32_t data_offset;
    uint32_t regs_bytes;
};
inline constexpr ShaderLayout vs_layout{0xD0, 0xD4, 0xD0};
inline constexpr ShaderLayout ps_layout{0xA4, 0xA8, 0xA4};
inline constexpr ShaderLayout fs_layout{0x08, 0x0C, 0};

// The legacy shader_content_hash, verbatim, over a Mem.
template <class Mem>
uint64_t shader_content_hash(const Mem& mem, const ShaderTriple& t) {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](uint32_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    const auto program = [&](uint32_t descriptor, const ShaderLayout& l) {
        for (uint32_t i = 0; i < l.regs_bytes / 4; ++i) {
            mix(mem.read32(descriptor + i * 4, 0));
        }
        const uint32_t size = mem.read32(descriptor + l.size_offset, 0);
        const uint32_t data = gx2_shader_program(mem, descriptor, l.data_offset,
            mem.read32(descriptor + l.data_offset, 0), size);
        mix(size);
        for (uint32_t i = 0; i + 4 <= size && i < 0x10000; i += 4) {
            mix(mem.read32(data + i, 0));
        }
    };
    program(t.vs, vs_layout);
    program(t.ps, ps_layout);
    program(t.fs, fs_layout);
    return h;
}

// A snapshot may span many blocks. Resolve the range once rather than looking
// up a block for every sampled/register word. Missing spans retain read32's
// existing split-range, live-memory and fault behavior.
template <class Mem>
const uint8_t* shader_span(const Mem& mem, uint32_t address, uint64_t bytes) {
    if (bytes == 0 || bytes > (uint64_t{1} << 32) - address) return nullptr;
    if constexpr (requires { mem.shader_bytes(address, bytes); }) {
        return mem.shader_bytes(address, bytes);
    } else if constexpr (requires { mem.flat_span(address, bytes); }) {
        return mem.flat_span(address, bytes);
    }
    return nullptr;
}

template <class Mem>
uint32_t shader_word(const Mem& mem, const uint8_t* span, uint32_t base,
                     uint32_t offset) {
    return span ? BulkView{span, base}.read32(base + offset, 0)
                : mem.read32(base + offset, 0);
}

// FNV over one program (descriptor register words, size, program words): the
// per-component piece of shader_content_hash.
template <class Mem>
uint64_t shader_component_hash(const Mem& mem, uint32_t descriptor,
                               const ShaderLayout& l) {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](uint32_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    const auto* object = shader_span(mem, descriptor,
        std::max({uint64_t{l.regs_bytes}, uint64_t{l.size_offset} + 4,
                  uint64_t{l.data_offset} + 4}));
    for (uint32_t i = 0; i < l.regs_bytes / 4; ++i)
        mix(shader_word(mem, object, descriptor, i * 4));
    const uint32_t size = shader_word(mem, object, descriptor, l.size_offset);
    const uint32_t data = gx2_shader_program(mem, descriptor, l.data_offset,
        shader_word(mem, object, descriptor, l.data_offset), size);
    const auto* program = shader_span(mem, data, (std::min(size, 0x10000u) / 4) * 4);
    mix(size);
    for (uint32_t i = 0; i + 4 <= size && i < 0x10000; i += 4) {
        mix(shader_word(mem, program, data, i));
    }
    return h;
}

inline uint64_t combine_shader_hashes(uint64_t vs, uint64_t ps, uint64_t fs) {
    uint64_t h = 0x9AE16A3B2F90404Full;
    h = mix64(h, vs);
    h = mix64(h, ps);
    h = mix64(h, fs);
    return h;
}

// Uncached reference of what ShaderMemo returns (NOT equal to the legacy
// whole-triple FNV: each program is hashed on its own so it can be memoised
// independently; only used as an in-memory identity).
template <class Mem>
uint64_t shader_combined_hash(const Mem& mem, const ShaderTriple& t) {
    return combine_shader_hashes(
        shader_component_hash(mem, t.vs, vs_layout),
        shader_component_hash(mem, t.ps, ps_layout),
        shader_component_hash(mem, t.fs, fs_layout));
}

// Cheap identity check of one program: size, data pointer, a few register
// words and a spread of program words. Equal fingerprint within the same swap
// and no overlapping GX2Invalidate = same component hash.
template <class Mem>
uint64_t shader_fingerprint(const Mem& mem, uint32_t descriptor,
                            const ShaderLayout& l) {
    uint64_t h = 0x84222325CBF29CE4ull;
    const auto* object = shader_span(mem, descriptor,
        std::max({uint64_t{l.regs_bytes}, uint64_t{l.size_offset} + 4,
                  uint64_t{l.data_offset} + 4}));
    const uint32_t size = shader_word(mem, object, descriptor, l.size_offset);
    const uint32_t data = gx2_shader_program(mem, descriptor, l.data_offset,
        shader_word(mem, object, descriptor, l.data_offset), size);
    h = mix64(h, size);
    h = mix64(h, data);
    const uint32_t regs = l.regs_bytes / 4;
    for (uint32_t i = 0; i < 4 && regs != 0; ++i) {
        h = mix64(h, shader_word(mem, object, descriptor,
                                (i * (regs - 1) / 3) * 4));
    }
    const uint32_t words = std::min<uint32_t>(size, 0x10000) / 4;
    if (words != 0) {
        const auto* program = shader_span(mem, data, uint64_t{words} * 4);
        for (uint32_t i = 0; i < 8; ++i) {
            h = mix64(h, shader_word(mem, program, data,
                                    (i * (words - 1) / 7) * 4));
        }
    }
    return h;
}

// The renderer's parsed fetch rates per fetch shader. Every byte of the
// program is compared on lookup; no guest pointer is retained.
struct FetchRateEntry {
    std::vector<uint8_t> program;
    std::vector<LatteFetchRate> rates;
};
using FetchRateCache = std::map<uint32_t, FetchRateEntry>;

// `size` (1..0x10000) program bytes at `address`. nxF3a `bulk`
// (NWIIU_NX_SHADER_BULK): compare the live span with the stored copy instead
// of copying the program out first; a refused span takes the copy path.
template <class Mem>
const std::vector<LatteFetchRate>& cached_fetch_rates(const Mem& mem, FetchRateCache& cache,
                                                      std::vector<uint8_t>& scratch, uint32_t fs,
                                                      uint32_t address, uint32_t size, bool bulk) {
    if constexpr (requires { mem.live_span(address, uint64_t{size}); }) {
        if (bulk) {
            const uint8_t* live = mem.live_span(address, uint64_t{size});
            const auto it = live != nullptr ? cache.find(fs) : cache.end();
            if (it != cache.end() && it->second.program.size() == size &&
                std::memcmp(it->second.program.data(), live, size) == 0)
                return it->second.rates;
        }
    }
    scratch.resize(size);
    mem.read_bytes(address, scratch, 0);
    if (cache.size() > 4096) cache.clear();
    auto& e = cache[fs];
    if (e.program != scratch) {
        e.rates = latte_fetch_rates(scratch);
        e.program.swap(scratch);
    }
    return e.rates;
}

// nxF3a: a program's descriptor and code as private copies, so a stored hash
// is the hash of exactly the stored bytes (the guest may write live memory).
struct ShaderCopyMem {
    uint32_t descriptor{};
    const uint8_t* desc{};
    uint32_t desc_bytes{};
    uint32_t data{};
    const uint8_t* program{};
    uint32_t read32(uint32_t a, uint32_t) const {
        const uint8_t* q = a - descriptor < desc_bytes ? desc + (a - descriptor) : program + (a - data);
        return (uint32_t{q[0]} << 24) | (uint32_t{q[1]} << 16) | (uint32_t{q[2]} << 8) | uint32_t{q[3]};
    }
};

struct ShaderMemoStats {
    uint64_t hits{};      // component lookups answered from the memo
    uint64_t rehashes{};  // component hashes computed
    uint64_t invalidated{};
};

// Memo of per-program content hashes keyed by descriptor address. Every draw
// re-checks a cheap fingerprint; a full hash is taken at most once per
// program per swap (and again after an overlapping GX2Invalidate).
// zdeep: set_recheck(N) keeps an entry for N swaps before the full hash is
// taken again (default 1 = once per swap, the legacy behaviour); the cheap
// fingerprint and GX2Invalidate still drop an entry at any time.
class ShaderMemo {
public:
    void set_recheck(uint64_t swaps) { recheck_ = swaps == 0 ? 1 : swaps; }
    uint64_t recheck() const { return recheck_; }
    template <class Mem>
    uint64_t resolve(const Mem& mem, const ShaderTriple& t, uint64_t swap) {
        return combine_shader_hashes(component(mem, t.vs, vs_layout, 0, swap),
                                     component(mem, t.ps, ps_layout, 1, swap),
                                     component(mem, t.fs, fs_layout, 2, swap));
    }
    // A guest write (GX2Invalidate shader mode) to [begin, end): drops every
    // entry whose descriptor or program overlaps it.
    void invalidate_range(uint32_t begin, uint32_t end) {
        for (auto it = map_.begin(); it != map_.end();) {
            bool hit = false;
            for (const ByteRange& r : it->second.ranges) {
                if (r.begin < end && begin < r.end) {
                    hit = true;
                    break;
                }
            }
            if (hit) {
                it = map_.erase(it);
                ++stats_.invalidated;
                ++epoch_;
                ++struct_epoch_;
            } else {
                ++it;
            }
        }
    }
    void invalidate_all() {
        stats_.invalidated += map_.size();
        map_.clear();
        ++epoch_;
        ++struct_epoch_;
    }
    size_t size() const { return map_.size(); }
    const ShaderMemoStats& stats() const { return stats_; }

    // nxL1 (nxgen kind "shader", write_gen.h; off when map is null = default).
    // Today every draw reads 14 guest words per program for the fingerprint
    // and every swap re-hashes every program in use, word by word through the
    // render thread's snapshot overlay. With the kind on, an entry also keeps
    // the write generation of its program bytes and a copy of the descriptor
    // bytes it hashed (registers, size, data pointer). A later draw reuses the
    // stored hash without reading one program word when
    //   - the descriptor bytes are the stored ones (compared, never assumed:
    //     a descriptor is a CPU-side struct the GPU does not read, so a title
    //     owes no flush for it), and
    //   - the program range's generation is the stored one and is known for
    //     the bytes this command reads (generation <= the command's capture
    //     epoch, as for spans). The GPU reads programs from RAM, so the nxgen
    //     contract covers them (GX2Invalidate / DCFlush / host bulk writers).
    // Generations are read before the bytes they label. `fast` reuses;
    // `verify` re-hashes every possible reuse and counts a mismatch (the
    // fresh hash is returned). Fetch shaders (kind 2) stay on the old path:
    // their programs are written by the GX2InitFetchShaderEx HLE with scalar
    // host writes that bump nothing, and they are a few dozen words.
    void set_gen(const wgen::Map* map, bool fast, bool verify, wgen::KindCounters* counters) {
        ++epoch_;
        ++struct_epoch_;
        gen_map_ = counters != nullptr && (fast || verify) ? map : nullptr;
        gen_fast_ = fast;
        gen_verify_ = verify;
        gen_counters_ = counters;
    }
    // nxF3a NWIIU_NX_SHADER_BULK (default off), needs `mem.live_span`:
    //  - the descriptor compare / copy above use the live span;
    //  - fetch shaders (kind 2) keep their descriptor and program bytes, and
    //    equal live bytes = the stored hash, on every draw, without nxgen.
    // Anything the span refuses, and a program above kFetchProgramCap, takes
    // the word path. `verify` re-hashes every fetch reuse (counted in the
    // shader kind's checked / bad).
    void set_bulk(bool on, bool verify = false, wgen::KindCounters* counters = nullptr) {
        ++epoch_;
        ++struct_epoch_;
        bulk_ = on;
        bulk_verify_ = verify;
        bulk_counters_ = counters;
    }
    bool bulk() const { return bulk_; }
    // Fetch-shader byte memo (read by the guest thread for the nxgen line).
    uint64_t fetch_hits() const { return fetch_hits_.load(std::memory_order_relaxed); }
    uint64_t fetch_fresh() const { return fetch_fresh_.load(std::memory_order_relaxed); }
    static constexpr uint32_t kFetchProgramCap = 1024;
    // Render thread, per command (~0u = bytes are read now: sync mode).
    void set_gen_epoch(uint32_t epoch) { gen_epoch_ = epoch; }
    // nxdrawpkt slot 1 (NWIIU_NX_DRAW_PACKET): the three entries a resolve() of `t` just used, so a draw packet can
    // re-check them later without the map lookups. Only the fast reuse paths qualify: vs / ps on the nxgen
    // shader kind (labelled entries), fs on the nxF3a byte memo, no verify word. Then handle_hit() is true exactly
    // when resolve() would return these entries' stored hashes: same entries (epoch: any entry erased, replaced or
    // relabelled moves it), program generations unchanged and known for this command, descriptor bytes (and the
    // fetch program bytes) compared. `combined` = combine_shader_hashes of the three stored hashes.
    struct Handle {
        const void* e[3]{};
        uint32_t addr[3]{};
        uint64_t epoch{~uint64_t{0}};
        // nxpktcache NWIIU_NX_PKT_STABLE (handle_hit_stable): the three entries' write serials and the structure
        // epoch (erase / clear / config), instead of the map-wide epoch that any other entry's rehash moves.
        uint64_t serial[3]{};
        uint64_t struct_epoch{~uint64_t{0}};
    };
    bool handle_mode() const {
        return gen_map_ != nullptr && gen_fast_ && !gen_verify_ && bulk_ && !bulk_verify_ && gen_map_->usable();
    }
    bool make_handle(const ShaderTriple& t, Handle& h, uint64_t& combined) const {
        if (!handle_mode()) return false;
        const uint32_t addr[3] = {t.vs, t.ps, t.fs};
        const ShaderLayout* layout[3] = {&vs_layout, &ps_layout, &fs_layout};
        uint64_t hash[3];
        for (uint32_t k = 0; k < 3; ++k) {
            const auto it = map_.find(std::pair{addr[k], k});
            if (it == map_.end()) return false;
            const Entry& e = it->second;
            if (e.desc_bytes != descriptor_bytes(*layout[k]) || e.ranges[0].begin != addr[k]) return false;
            if (k < 2 ? !e.gen_known : e.program.empty()) return false;
            h.e[k] = &e;
            h.addr[k] = addr[k];
            h.serial[k] = e.serial;
            hash[k] = e.hash;
        }
        h.epoch = epoch_;
        h.struct_epoch = struct_epoch_;
        combined = combine_shader_hashes(hash[0], hash[1], hash[2]);
        return true;
    }
    template <class Mem>
    bool handle_hit(const Mem& mem, const Handle& h) {
        if ((h.epoch != epoch_ && !(handle_faults_ & kFaultEpoch)) || !handle_mode()) return false;
        return handle_checks(mem, h);
    }
    // nxpktcache: the same answer as handle_hit when only OTHER entries changed since the handle was made. The
    // entries are std::map nodes: no erase / clear (structure epoch) = the nodes live and the keys still map to
    // them; each entry's serial moves on every write of it (rehash, relabel, fetch refill) = same contents.
    // resolve() would find these same nodes, so the remaining checks are handle_hit's.
    template <class Mem>
    bool handle_hit_stable(const Mem& mem, const Handle& h) {
        if ((h.struct_epoch != struct_epoch_ && !(handle_faults_ & kFaultEpoch)) || !handle_mode()) return false;
        if (!(handle_faults_ & kFaultSerial))
            for (uint32_t k = 0; k < 3; ++k)
                if (static_cast<const Entry*>(h.e[k])->serial != h.serial[k]) return false;
        return handle_checks(mem, h);
    }
    uint64_t struct_epoch() const { return struct_epoch_; }

private:
    template <class Mem>
    bool handle_checks(const Mem& mem, const Handle& h) {
        uint32_t reuse_bytes[2];
        for (uint32_t k = 0; k < 2; ++k) {
            const Entry& e = *static_cast<const Entry*>(h.e[k]);
            const uint32_t prog_bytes = e.ranges[1].end - e.ranges[1].begin;
            const uint32_t gen = gen_map_->range_gen(e.ranges[1].begin, prog_bytes);  // generation first
            if (!(handle_faults_ & kFaultGen) && (gen != e.gen_prog || gen > gen_epoch_)) return false;
            if (!(handle_faults_ & kFaultDesc) && !descriptor_equal(mem, h.addr[k], e.desc_bytes, e.desc.data()))
                return false;
            reuse_bytes[k] = prog_bytes;
        }
        if constexpr (requires { mem.live_span(uint32_t{}, uint64_t{4}); }) {
            const Entry& f = *static_cast<const Entry*>(h.e[2]);
            const uint8_t* desc = mem.live_span(h.addr[2], uint64_t{f.desc_bytes});
            if (desc == nullptr || std::memcmp(desc, f.desc.data(), f.desc_bytes) != 0) return false;
            const uint8_t* program = mem.live_span(f.ranges[1].begin, uint64_t{f.program.size()});
            if (!(handle_faults_ & kFaultFetch) &&
                (program == nullptr || std::memcmp(program, f.program.data(), f.program.size()) != 0))
                return false;
        } else {
            return false;
        }
        for (uint32_t k = 0; k < 2; ++k) {
            wgen::KindCounters::inc(gen_counters_->reuse[wgen::kShader]);
            wgen::KindCounters::inc(gen_counters_->reuse_bytes[wgen::kShader], reuse_bytes[k]);
        }
        stats_.hits += 3;
        fetch_hits_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

public:
    uint64_t epoch() const { return epoch_; }
    // Negative controls of draw_packet_test only: each bit skips one check of handle_hit.
    enum : uint32_t { kFaultEpoch = 1, kFaultGen = 2, kFaultDesc = 4, kFaultFetch = 8, kFaultSerial = 16 };
    void set_handle_faults_for_test(uint32_t mask) { handle_faults_ = mask; }
    // Descriptor bytes an entry covers: registers, size word, data word.
    static constexpr uint32_t descriptor_bytes(const ShaderLayout& l) {
        return std::max({l.regs_bytes, l.size_offset + 4, l.data_offset + 4});
    }

private:
    static constexpr uint32_t kDescBytes = 0xD8;  // the largest descriptor (VS)
    struct Entry {
        uint64_t fingerprint{};
        uint64_t hash{};
        uint64_t swap{};
        ByteRange ranges[2]{};
        // nxL1: label of `hash`, valid while gen_known
        bool gen_known{};
        uint32_t gen_prog{};
        uint64_t serial{};  // nxpktcache: write serial (serial_clock_), moves on every write of this entry
        uint32_t desc_bytes{};
        std::array<uint8_t, kDescBytes> desc{};  // raw (big-endian) descriptor bytes
        // nxF3a fetch byte memo: the program bytes `hash` was taken from
        // (empty = not a byte-memo entry); `desc` holds its descriptor.
        std::vector<uint8_t> program;
    };
    // The descriptor's first `bytes` bytes, raw, the way the hash reads them.
    template <class Mem>
    const uint8_t* descriptor_span(const Mem& mem, uint32_t descriptor, uint32_t bytes) const {
        if constexpr (requires { mem.live_span(descriptor, uint64_t{bytes}); }) {
            if (bulk_)
                if (const uint8_t* p = mem.live_span(descriptor, uint64_t{bytes})) return p;
        }
        return shader_span(mem, descriptor, bytes);
    }
    template <class Mem>
    bool descriptor_equal(const Mem& mem, uint32_t descriptor, uint32_t bytes,
                                 const uint8_t* stored) const {
        if (const auto* object = descriptor_span(mem, descriptor, bytes))
            return std::memcmp(object, stored, bytes) == 0;
        for (uint32_t i = 0; i + 4 <= bytes; i += 4) {
            const uint32_t v = (uint32_t{stored[i]} << 24) | (uint32_t{stored[i + 1]} << 16) |
                               (uint32_t{stored[i + 2]} << 8) | uint32_t{stored[i + 3]};
            if (mem.read32(descriptor + i, 0) != v) return false;
        }
        return true;
    }
    template <class Mem>
    void descriptor_copy(const Mem& mem, uint32_t descriptor, uint32_t bytes, uint8_t* out) const {
        if (const auto* object = descriptor_span(mem, descriptor, bytes)) {
            std::memcpy(out, object, bytes);
            return;
        }
        for (uint32_t i = 0; i + 4 <= bytes; i += 4) {
            const uint32_t v = mem.read32(descriptor + i, 0);
            out[i] = static_cast<uint8_t>(v >> 24);
            out[i + 1] = static_cast<uint8_t>(v >> 16);
            out[i + 2] = static_cast<uint8_t>(v >> 8);
            out[i + 3] = static_cast<uint8_t>(v);
        }
    }
    template <class Mem>
    uint64_t component(const Mem& mem, uint32_t descriptor,
                       const ShaderLayout& l, uint32_t kind, uint64_t swap) {
        if constexpr (requires { mem.live_span(descriptor, uint64_t{4}); }) {
            uint64_t bytes_hash = 0;
            if (kind == 2 && bulk_ && fetch_by_bytes(mem, descriptor, l, swap, bytes_hash)) return bytes_hash;
        }
        const uint32_t desc_bytes = descriptor_bytes(l);
        if (gen_map_ == nullptr || kind == 2 || desc_bytes > kDescBytes || (desc_bytes & 3) != 0 ||
            !gen_map_->usable())
            return component_plain(mem, descriptor, l, kind, swap);
        const auto key = std::pair{descriptor, kind};
        auto it = map_.find(key);
        bool can_reuse = false, moved = false;
        uint32_t reuse_bytes = 0;
        if (it != map_.end() && it->second.gen_known && it->second.desc_bytes == desc_bytes) {
            const Entry& e = it->second;
            const uint32_t prog_bytes = e.ranges[1].end - e.ranges[1].begin;
            // generation first, bytes after
            const uint32_t gen_prog = gen_map_->range_gen(e.ranges[1].begin, prog_bytes);
            // a notified write since the label: hash again now, whatever the swap
            moved = gen_prog != e.gen_prog;
            can_reuse = !moved && gen_prog <= gen_epoch_ &&
                        descriptor_equal(mem, descriptor, desc_bytes, e.desc.data());
            reuse_bytes = prog_bytes;
        }
        if (can_reuse && gen_fast_ && !gen_verify_) {
            wgen::KindCounters::inc(gen_counters_->reuse[wgen::kShader]);
            wgen::KindCounters::inc(gen_counters_->reuse_bytes[wgen::kShader], reuse_bytes);
            ++stats_.hits;
            return it->second.hash;
        }
        const uint64_t stored = can_reuse ? it->second.hash : 0;
        // The program range of the bytes about to be hashed, and its generation.
        const uint32_t size = mem.read32(descriptor + l.size_offset, 0);
        const uint32_t data = mem.read32(descriptor + l.data_offset, 0);
        const ByteRange program{data, data + std::min<uint32_t>(size, 0x10000)};
        const uint32_t gen_prog = gen_map_->range_gen(program.begin, program.end - program.begin);
        const uint64_t rehashes = stats_.rehashes;
        // The descriptor as it is before the hash reads it (compared with the
        // copy taken after: a live descriptor written in between is not labelled).
        std::array<uint8_t, kDescBytes> before;
        descriptor_copy(mem, descriptor, desc_bytes, before.data());
        // verify compares with a true re-hash (no per-swap memo)
        const uint64_t hash = moved || (can_reuse && gen_verify_)
                                  ? rehash(mem, descriptor, l, key, swap)
                                  : component_plain(mem, descriptor, l, kind, swap);
        if (can_reuse) {
            wgen::KindCounters::inc(gen_counters_->checked[wgen::kShader]);
            if (hash != stored) {
                wgen::KindCounters::inc(gen_counters_->bad[wgen::kShader]);
                if (wgen::mismatch_log_slot())
                    std::fprintf(stderr,
                                 "nxgen-mismatch kind=shader addr=%08X size=%u gen=%u class=%s swap=%llu\n",
                                 program.begin, program.end - program.begin, gen_prog,
                                 wgen::address_class(program.begin),
                                 static_cast<unsigned long long>(swap));
            } else if (gen_fast_) {
                wgen::KindCounters::inc(gen_counters_->reuse[wgen::kShader]);
                wgen::KindCounters::inc(gen_counters_->reuse_bytes[wgen::kShader], reuse_bytes);
            }
        } else {
            wgen::KindCounters::inc(gen_counters_->fresh[wgen::kShader]);
            wgen::KindCounters::inc(gen_counters_->fresh_bytes[wgen::kShader],
                                    program.end - program.begin);
        }
        // Label the entry only when its hash was taken in this call (a
        // fingerprint hit returns an older hash: its old label, if any, stays)
        // and the hashed program bytes are the ones at gen_prog: known for
        // this command, the range that was hashed, nothing bumped meanwhile.
        if (stats_.rehashes == rehashes) return hash;
        ++epoch_;
        Entry& e = map_[key];
        e.serial = ++serial_clock_;
        e.gen_known = false;
        if (gen_prog <= gen_epoch_ && e.ranges[1] == program) {
            descriptor_copy(mem, descriptor, desc_bytes, e.desc.data());
            e.desc_bytes = desc_bytes;
            // The copy must be the descriptor that was hashed: unchanged
            // around the hash, and naming the program range the entry hashed.
            if (copy_matches(e, l) && std::memcmp(before.data(), e.desc.data(), desc_bytes) == 0 &&
                gen_map_->range_gen(program.begin, program.end - program.begin) == gen_prog) {
                e.gen_prog = gen_prog;
                e.gen_known = true;
            }
        }
        return hash;
    }
    // nxF3a: false = not handled (a span refused, or the program is empty or
    // above the cap): the caller takes the word path.
    template <class Mem>
    bool fetch_by_bytes(const Mem& mem, uint32_t descriptor, const ShaderLayout& l,
                        uint64_t swap, uint64_t& out) {
        const uint32_t desc_bytes = descriptor_bytes(l);
        const uint8_t* desc = mem.live_span(descriptor, uint64_t{desc_bytes});
        if (desc == nullptr || desc_bytes > kDescBytes) return false;
        const auto key = std::pair{descriptor, uint32_t{2}};
        const auto it = map_.find(key);
        if (it != map_.end() && !it->second.program.empty() && it->second.desc_bytes == desc_bytes &&
            std::memcmp(desc, it->second.desc.data(), desc_bytes) == 0) {
            const Entry& e = it->second;
            const uint8_t* program = mem.live_span(e.ranges[1].begin, uint64_t{e.program.size()});
            if (program != nullptr && std::memcmp(program, e.program.data(), e.program.size()) == 0) {
                if (bulk_verify_ && bulk_counters_ != nullptr) {
                    wgen::KindCounters::inc(bulk_counters_->checked[wgen::kShader]);
                    const uint64_t fresh = shader_component_hash(mem, descriptor, l);
                    if (fresh != e.hash) {
                        wgen::KindCounters::inc(bulk_counters_->bad[wgen::kShader]);
                        if (wgen::mismatch_log_slot())
                            std::fprintf(stderr, "nxgen-mismatch kind=shader addr=%08X size=%zu fetch-bytes swap=%llu\n",
                                         e.ranges[1].begin, e.program.size(), static_cast<unsigned long long>(swap));
                        map_.erase(key);
                        ++epoch_;
                        ++struct_epoch_;
                        out = fresh;
                        return true;
                    }
                }
                ++stats_.hits;
                fetch_hits_.fetch_add(1, std::memory_order_relaxed);
                out = e.hash;
                return true;
            }
        }
        Entry e;
        std::memcpy(e.desc.data(), desc, desc_bytes);
        e.desc_bytes = desc_bytes;
        const uint32_t size = be32(e.desc.data() + l.size_offset);
        const uint32_t data = be32(e.desc.data() + l.data_offset);
        if (size > kFetchProgramCap || size < 4) return false;
        const uint32_t words = size & ~3u;
        const uint8_t* program = mem.live_span(data, uint64_t{words});
        if (program == nullptr) return false;
        e.program.assign(program, program + words);
        e.hash = shader_component_hash(
            ShaderCopyMem{descriptor, e.desc.data(), desc_bytes, data, e.program.data()}, descriptor, l);
        // never a fingerprint hit: if a later draw has to take the word path,
        // it hashes again instead of trusting an unfingerprinted entry
        e.swap = ~uint64_t{0};
        e.ranges[0] = {descriptor, descriptor + desc_bytes};
        e.ranges[1] = {data, data + size};
        ++stats_.rehashes;
        fetch_fresh_.fetch_add(1, std::memory_order_relaxed);
        out = e.hash;
        ++epoch_;
        e.serial = ++serial_clock_;
        map_[key] = std::move(e);
        return true;
    }
    static uint32_t be32(const uint8_t* p) {
        return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
    }
    // The descriptor copy names the program range the entry hashed.
    static bool copy_matches(const Entry& e, const ShaderLayout& l) {
        const uint32_t size = be32(e.desc.data() + l.size_offset);
        const uint32_t data = be32(e.desc.data() + l.data_offset);
        return e.ranges[1] == ByteRange{data, data + std::min<uint32_t>(size, 0x10000)};
    }
    // The pre-nxL1 lookup: fingerprint per draw, one full hash per program
    // per recheck window.
    template <class Mem>
    uint64_t component_plain(const Mem& mem, uint32_t descriptor,
                             const ShaderLayout& l, uint32_t kind, uint64_t swap) {
        const uint64_t fp = shader_fingerprint(mem, descriptor, l);
        const auto key = std::pair{descriptor, kind};
        const auto it = map_.find(key);
        if (it != map_.end() && swap >= it->second.swap &&
            swap - it->second.swap < recheck_ && it->second.fingerprint == fp) {
            ++stats_.hits;
            return it->second.hash;
        }
        return rehash(mem, descriptor, l, key, swap, fp);
    }
    template <class Mem>
    uint64_t rehash(const Mem& mem, uint32_t descriptor, const ShaderLayout& l,
                    std::pair<uint32_t, uint32_t> key, uint64_t swap) {
        return rehash(mem, descriptor, l, key, swap, shader_fingerprint(mem, descriptor, l));
    }
    template <class Mem>
    uint64_t rehash(const Mem& mem, uint32_t descriptor, const ShaderLayout& l,
                    std::pair<uint32_t, uint32_t> key, uint64_t swap, uint64_t fp) {
        Entry e;
        e.fingerprint = fp;
        e.hash = shader_component_hash(mem, descriptor, l);
        e.swap = swap;
        ++stats_.rehashes;
        const uint32_t size = mem.read32(descriptor + l.size_offset, 0);
        const uint32_t data = gx2_shader_program(mem, descriptor, l.data_offset,
            mem.read32(descriptor + l.data_offset, 0), size);
        e.ranges[0] = {descriptor, descriptor + l.regs_bytes +
                                       std::max(l.size_offset, l.data_offset) + 4};
        e.ranges[1] = {data, data + std::min<uint32_t>(size, 0x10000)};
        ++epoch_;
        e.serial = ++serial_clock_;
        map_[key] = e;
        return e.hash;
    }
    std::map<std::pair<uint32_t, uint32_t>, Entry, KeyLess> map_;
    uint64_t epoch_{};  // nxdrawpkt: moves on every change of map_ (handles go stale)
    uint64_t struct_epoch_{};  // nxpktcache: moves on erase / clear / config only
    uint64_t serial_clock_{};  // nxpktcache: Entry::serial source
    uint32_t handle_faults_{};
    ShaderMemoStats stats_;
    uint64_t recheck_{1};
    const wgen::Map* gen_map_{};
    bool gen_fast_{}, gen_verify_{};
    wgen::KindCounters* gen_counters_{};
    uint32_t gen_epoch_{~0u};
    bool bulk_{}, bulk_verify_{};
    wgen::KindCounters* bulk_counters_{};
    std::atomic<uint64_t> fetch_hits_{}, fetch_fresh_{};
};

// NWIIU_TRANSLATION_CAP: in-memory translation memo size. Unset, invalid or
// below `legacy` gives `legacy` (the pre-pmspeed fixed cap).
inline size_t parse_translation_cap(const char* text, size_t legacy = 512) {
    // pmharden: strict parse ("-1" used to wrap to SIZE_MAX = unbounded memo)
    return envparse::count_at_least(text, legacy, legacy);
}

// Translation memo policy (NWIIU_TRANSLATION_CAP): a hit returns the stored
// value; a miss below `cap` entries stores make() and returns it; a miss at or
// above `cap` never evicts or grows the map, it builds into `overflow` and
// returns that (valid until the next over-cap miss). Never invalidates
// references to stored entries (std::map semantics).
template <class Map, class Key, class V, class Make>
const V& memo_get_capped(Map& map, const Key& key, size_t cap, V& overflow,
                         Make&& make) {
    if (const auto found = map.find(key); found != map.end()) {
        return found->second;
    }
    if (map.size() >= cap) {
        overflow = make();
        return overflow;
    }
    return map.emplace(key, make()).first->second;
}

// pmspike NWIIU_SHADER_CONTENT_MEMO: second-level translation memo keyed by
// content only. A hit returns a copy of the stored value; a miss builds it with
// make() and stores it while the map is below `cap` (never evicts). Returns
// the value either way.
template <class Map, class Make>
typename Map::mapped_type content_memo_get(Map& map, uint64_t content, size_t cap,
                                           Make&& make) {
    if (const auto found = map.find(content); found != map.end()) {
        return found->second;
    }
    auto value = make();
    if (map.size() < cap) {
        map.emplace(content, value);
    }
    return value;
}

// csshaderlist task 4: the same content memo, sharing instead of copying. The memo
// and the (address-keyed) translation map hold one immutable value behind a
// shared_ptr: a content hit hands out another reference (no deep copy of the
// SPIR-V / block vectors), a miss builds once and stores that same object.
// Exactly the value content_memo_get would have returned. Never evicts; a miss
// at or above `cap` returns the freshly built value without storing it.
template <class Map, class Make>
typename Map::mapped_type content_memo_get_shared(Map& map, uint64_t content, size_t cap,
                                                  Make&& make) {
    if (const auto found = map.find(content); found != map.end()) {
        return found->second;
    }
    auto value = typename Map::mapped_type(
        std::make_shared<typename Map::mapped_type::element_type>(make()));
    if (map.size() < cap) {
        map.emplace(content, value);
    }
    return value;
}

// wwhdperf NWIIU_SHADER_CONTENT_FIRST (default off; acts only together with
// NWIIU_SHADER_CONTENT_MEMO): the address-keyed translation memo is filled from
// the content memo. A title that keeps its own copy of the shader descriptors
// per model / material instance (Wind Waker HD in a dungeon: 12-18k distinct
// vs/ps/fs descriptor triples for ~1.5k programs) passed the async memo's fixed
// 4096 entries and NWIIU_TRANSLATION_CAP, and from then on every draw of a new
// triple re-translated through the disk cache on the render thread (box 3:
// ShaderDiskCache::load 55 % of the thread, ~560 loads = 58 ms per frame,
// 15-20 fps). With the gate a content already translated is shared under the
// new address key (no translate, no queued job, no skipped draw), finished
// async translations are remembered by content, and the async limit follows
// NWIIU_TRANSLATION_CAP (entries are shared pointers, not copies).
inline bool shader_content_first_enabled(const char* value) { return envparse::flag(value); }

// Address-memo limit of the NWIIU_SHADER_ASYNC lookup: the legacy fixed size,
// or NWIIU_TRANSLATION_CAP when it is larger and the gate is on.
inline size_t async_translation_cap(bool content_first, size_t translation_cap,
                                    size_t legacy = 4096) {
    return content_first ? std::max(legacy, translation_cap) : legacy;
}

// Content-first lookup: `content` known to the content memo -> its shared value
// is stored under `key` (below `cap`; at cap it is parked in `overflow`, valid
// until the next over-cap use, like memo_get_capped) and returned. nullptr = the
// content is not known (the caller translates as before). Never builds.
template <class Map, class Memo>
const typename Map::mapped_type::element_type* memo_share_content(
    Map& map, const typename Map::key_type& key, const Memo& memo, uint64_t content,
    size_t cap, typename Map::mapped_type& overflow) {
    const auto found = memo.find(content);
    if (found == memo.end() || found->second == nullptr) return nullptr;
    if (map.size() < cap) return map.emplace(key, found->second).first->second.get();
    overflow = found->second;
    return overflow.get();
}

// Remember a finished translation under its content (no-op when the content is
// already stored, the value is empty or the memo is at `cap`; never replaces).
template <class Memo>
void memo_note_content(Memo& memo, uint64_t content, const typename Memo::mapped_type& value,
                       size_t cap) {
    if (value == nullptr || memo.size() >= cap) return;
    memo.emplace(content, value);
}

// ---- pmstreak NWIIU_INSTANCING: CPU de-instancing ---------------------------
// Gates (repo convention, envparse::flag: unset / empty / leading '0' = off).
// NWIIU_INSTANCE_FETCH is set by the color-splash profiles, so an explicit
// NWIIU_INSTANCE_FETCH=0 has to opt out (env_profile never overrides it).
inline bool instance_fetch_enabled(const char* value) { return envparse::flag(value); }
inline bool instancing_enabled(const char* value) { return envparse::flag(value); }

// The SDL_GPU path draws one instance. A draw with `instances` > 1 is expanded
// into instances * vertex_count vertices: per-vertex streams repeat, each
// instance-rate element is repeated for all of its instance's vertices, and the
// triangle list is copied once per instance with a vertex_count offset.
// (Vertex shaders still see instance ID 0 in R0.w.)
inline constexpr uint32_t kMaxDeinstanceInstances = 1024;
inline constexpr uint64_t kMaxDeinstanceVertices = 1u << 20;

inline bool deinstance_fits(uint32_t instances, uint32_t vertex_count,
                            size_t index_count) {
    return instances > 1 && instances <= kMaxDeinstanceInstances &&
           vertex_count != 0 &&
           uint64_t{instances} * vertex_count <= kMaxDeinstanceVertices &&
           uint64_t{instances} * index_count <= (uint64_t{1} << 24);
}

// stream of `vertex_count` vertices -> the same bytes `instances` times.
inline std::vector<uint8_t> repeat_stream(std::span<const uint8_t> bytes,
                                          uint32_t instances) {
    std::vector<uint8_t> out;
    out.reserve(bytes.size() * instances);
    for (uint32_t k = 0; k < instances; ++k)
        out.insert(out.end(), bytes.begin(), bytes.end());
    return out;
}

// SEL_W increments every instance; SEL_Y/Z select custom divisors in the
// GX2FetchShader descriptor. Unsupported or zero divisors must not silently
// become divisor 1.
inline std::optional<uint32_t> instance_divisor(uint32_t src_sel, uint32_t count,
                                               const std::array<uint32_t, 2>& values) {
    if (src_sel == 3) return 1;
    if (src_sel < 1 || src_sel > 2 || src_sel > count || values[src_sel - 1] == 0)
        return std::nullopt;
    return values[src_sel - 1];
}

// `instances` elements of `pitch` bytes -> element k repeated vertex_count times.
inline std::vector<uint8_t> spread_instance_stream(std::span<const uint8_t> elements,
                                                   uint32_t pitch, uint32_t instances,
                                                   uint32_t vertex_count, uint32_t divisor = 1) {
    if (divisor == 0 || (instances != 0 &&
        size_t{1u + (instances - 1u) / divisor} * pitch > elements.size())) {
        throw std::invalid_argument("instance stream has invalid divisor or extent");
    }
    std::vector<uint8_t> out(size_t{pitch} * instances * vertex_count);
    for (uint32_t k = 0; k < instances; ++k) {
        const uint8_t* e = elements.data() + size_t{k / divisor} * pitch;
        for (uint32_t v = 0; v < vertex_count; ++v)
            std::copy(e, e + pitch, out.data() + (size_t{k} * vertex_count + v) * pitch);
    }
    return out;
}

inline void repeat_indices(std::vector<uint32_t>& indices, uint32_t vertex_count,
                           uint32_t instances) {
    const size_t n = indices.size();
    indices.reserve(n * instances);
    for (uint32_t k = 1; k < instances; ++k)
        for (size_t i = 0; i < n; ++i)
            indices.push_back(indices[i] + k * vertex_count);
}

}  // namespace nwii::runtime::drawprep

#pragma once

#include "runtime/gx2_runtime.h"

namespace nwii::runtime {

// The queued ownership query and the guest fallback must agree about which
// clears can write RAM. A zero clear works even on an otherwise unsupported
// format, so a format alone is never enough to elide the query.
enum class ClearFill { zero, r32, r8, rg8, rgba8, bgra8, unsupported };

inline ClearFill clear_fill(uint32_t format, const std::array<uint32_t, 4>& color) {
    if (color == std::array<uint32_t, 4>{}) return ClearFill::zero;
    if (format == 0x80E) return ClearFill::r32;
    switch (format & 0x3Fu) {
    case 0x01: return ClearFill::r8;
    case 0x07: return ClearFill::rg8;
    case 0x16:
    case 0x1A: return ClearFill::rgba8;
    case 0x19: return ClearFill::bgra8;
    default: return ClearFill::unsupported;
    }
}

inline bool clear_has_no_ram_fallback(const Gx2SurfaceOp& op,
                                      const Gx2DescriptorCopy& desc) {
    return op.kind == Gx2SurfaceOp::Kind::clear && op.a != 0 &&
           desc.address == op.a && desc.size == gx2_surface_op_descriptor_sizes(op)[0] &&
           desc.covers(op.a + 0x14, 4) &&
           clear_fill(desc.be32(op.a + 0x14), op.color) == ClearFill::unsupported;
}

}  // namespace nwii::runtime

#pragma once
#include <cstdint>
namespace gfxdk::snapshot {
constexpr uint32_t pack_z24(uint32_t v) { return (v << 8) | (v >> 24); }

// Only an exact, full surface copy can stand in for a private feedback image.
// Writes, reallocations and frame changes invalidate the candidate.
struct Version {
    uint64_t frame, epoch, src, dst;
    bool matches(const Version& v) const {
        return frame == v.frame && epoch == v.epoch && src && dst && src == v.src && dst == v.dst;
    }
};
template<typename T>
bool compatible(const T* a, const T* b) {
    return a && b && a != b && a->gpuWritten && b->gpuWritten &&
           a->img.valid && b->img.valid && !a->fmt.depth && !b->fmt.depth &&
           a->format == b->format && a->fmt.image == b->fmt.image &&
           a->width == b->width && a->height == b->height &&
           a->img.pw == b->img.pw && a->img.ph == b->img.ph &&
           a->dim == b->dim && a->scale == b->scale &&
           a->slices == 1 && b->slices == 1 && a->mips == 1 && b->mips == 1;
}
}

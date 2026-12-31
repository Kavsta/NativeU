#pragma once
// asa-mac-popup2-1231: the null colour buffer.
//
// A title may bind a GX2ColorBuffer that has no memory behind it. Affordable Space Adventures (Unity 4) does this
// for every depth-only render texture (the flashlight's 512x512 shadow map once the scanner is on):
// GX2SetColorBuffer(&cb, 0) with cb.surface.imagePtr == 0, next to a GX2SetDepthBuffer of the real depth surface
// (and the mirror case, a null GX2DepthBuffer for colour-only textures). The rest of that struct is not kept up:
// its words change from frame to frame (the format word held 1.0f, then 0.36f..., the size 0x0, 1x1, ...).
//
// Hardware: GX2SetColorBuffer latches CB_COLOR0_BASE = imagePtr >> 8 = 0, and the depth-only pass writes no
// colour there. Cemu skips a colour slot whose base address is 0. We built a render target from those words
// instead: a new SDL + GPU target (with a GPU read-back seed) for every new garbage key ("RT-FORMAT unknown GX2
// format 3EB7FFxx" ~1 per frame), and when the words said 0x0 the target could not be made (USER 12-31 crash,
// then RENDER-SKIP: the shadow casters of those draws were dropped).
//
// Rule: a bound colour buffer is null when its surface has no image, no size, or a format word that is no
// GX2SurfaceFormat (they all fit in 12 bits: the type bits 0x100/0x200/0x400/0x800 over the format byte).
// The renderer then binds no colour for that slot: the draw writes depth only, at the depth buffer's size.
#include <cstdint>
#include <initializer_list>

namespace nwii::runtime::nullcb {

constexpr bool is_null(uint32_t image, uint32_t width, uint32_t height, uint32_t format) {
    return image == 0 || width == 0 || height == 0 || (format & ~0xFFFu) != 0;
}

// The one surface every null colour buffer resolves to: 1x1 RGBA8, image 0. One key, so at most one
// (never written, never read back) host target exists for all of them.
inline constexpr uint32_t kWidth = 1, kHeight = 1, kFormat = 0x1A;

// Log policy of the NULL-CB line: a read whose words differ from the previous null read's (`fresh`) while fewer
// than kFreshLines such lines were printed, and every 4096th read.
inline constexpr uint64_t kFreshLines = 32;
constexpr bool log_this(uint64_t nth, bool fresh, uint64_t fresh_lines_before) {
    return (fresh && fresh_lines_before < kFreshLines) || nth % 4096 == 0;
}
// What makes a null read "fresh": its descriptor and the words seen there.
constexpr uint64_t signature(uint32_t descriptor, uint32_t image, uint32_t width, uint32_t height, uint32_t format) {
    uint64_t h = 1469598103934665603ull;
    for (const uint32_t v : {descriptor, image, width, height, format}) h = (h ^ v) * 1099511628211ull;
    return h;
}

}  // namespace nwii::runtime::nullcb

#pragma once

// asa-popup-1231: a GX2 event must never take the process down.
//
// USER 12-31 (ASA, GamePad panel popped, buttons tapped): `SDL GX2 color target: Parameter 'texture' is invalid`
// escaped WiiURenderer::execute and std::terminate'd the app. SDL_CreateTexture had returned null; the cleanup's
// SDL_DestroyTexture(nullptr) then overwrote SDL's real reason, so the log said nothing about the surface.
//
// Now (always on, no word): a colour target whose size no SDL texture can have is refused before SDL is asked, an
// SDL failure keeps SDL's own reason plus the surface (size, format, image, descriptor), and any exception of one
// GX2 event is logged (RENDER-SKIP, rate limited) and that event is skipped; the next events run as before.
//
// Pure helpers (no SDL, no guest memory) so they can be unit tested (render_guard_test).

#include <cstdint>
#include <cstdio>
#include <string>

namespace nwii::runtime::renderguard {

// The largest side SDL reports for the renderer (SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER); 0 or less = unknown,
// then 16384 (Metal / the SDL GPU renderer's limit on Apple GPUs).
constexpr uint32_t kDefaultMaxSide = 16384;
constexpr uint32_t max_side(int64_t reported) {
    return reported > 0 && reported <= int64_t{1} << 20 ? static_cast<uint32_t>(reported) : kDefaultMaxSide;
}

// A colour target SDL can create: both sides 1..max.
constexpr bool target_size_ok(uint32_t width, uint32_t height, uint32_t max) {
    return width != 0 && height != 0 && width <= max && height <= max;
}

// "SDL GX2 color target 0x720 fmt=1A image=28000000 desc=10001000: <why>"
inline std::string target_failure(uint32_t width, uint32_t height, uint32_t format, uint32_t image,
                                  uint32_t descriptor, const char* why) {
    char text[160];
    std::snprintf(text, sizeof text, "SDL GX2 color target %ux%u fmt=%X image=%08X desc=%08X: ", width, height,
                  format, image, descriptor);
    return std::string{text} + (why != nullptr && why[0] != '\0' ? why : "(no reason given)");
}

// Which skipped events get a log line: the first 16, then every 1024th (a target that keeps failing on every draw
// must not flood the log or cost a printf per draw).
struct SkipCounter {
    uint64_t skipped{};
    bool note() {
        ++skipped;
        return skipped <= 16 || skipped % 1024 == 0;
    }
};

}  // namespace nwii::runtime::renderguard

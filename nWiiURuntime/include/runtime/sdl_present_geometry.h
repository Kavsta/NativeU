#pragma once

#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cstdint>

namespace nwii::runtime::present_geometry {

inline constexpr bool window_presentable(SDL_WindowFlags flags) {
    return (flags & (SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0;
}

// SDL's GPU renderer updates the window viewport on a pixel-size event,
// but its private backbuffer is resized only after presenting. On growth
// a draw queued before that present can exceed the old target. Present the
// previous image without queuing geometry first. Keep the default viewport
// so scaled overlays cannot multiply an explicit pixel-sized rectangle.
struct GpuWindowSize {
    int width{};
    int height{};

    bool changed(int w, int h) const {
        return w > 0 && h > 0 && (w != width || h != height);
    }

    // Call with the window target bound, before queuing any window geometry.
    bool synchronize(SDL_Renderer* renderer, int w, int h) {
        if (!changed(w, h)) return true;
        if (!SDL_SetRenderViewport(renderer, nullptr) || !SDL_RenderPresent(renderer))
            return false;
        width = w;
        height = h;
        return true;
    }
};

// Writes RGB only (24-bit BMP) unless keep_alpha or the surface has no alpha.
// The pixels of `frame` are never modified.
inline bool save_bmp_rgb(SDL_Surface* frame, bool keep_alpha, const char* path) {
    if (keep_alpha || !SDL_ISPIXELFORMAT_ALPHA(frame->format)) {
        return SDL_SaveBMP(frame, path);
    }
    SDL_Surface* rgb = SDL_ConvertSurface(frame, SDL_PIXELFORMAT_BGR24);
    if (!rgb) return false;
    const bool saved = SDL_SaveBMP(rgb, path);
    SDL_DestroySurface(rgb);
    return saved;
}

// An opaque window displays RGB even where the guest left zero alpha.
// Keep raw scan targets intact. Only the composited screenshot drops alpha.
inline bool save_present_bmp(SDL_Surface* frame, SDL_WindowFlags flags, const char* path) {
    return save_bmp_rgb(frame, (flags & SDL_WINDOW_TRANSPARENT) != 0, path);
}

// wp6b: the TV/DRC scanout ignores alpha, but a guest scan buffer often holds
// alpha 0 where the 3D scene was composited (Yoshi's Woolly World cutscene:
// the final pass writes RGB with alpha 0). SDL_SaveBMP writes a 32-bit V5 BMP
// with an alpha mask, and viewers that honour it show those areas as plain
// white, which looked like a broken composite. Scan dumps (frame_/drc_<swap>.bmp)
// are therefore written as the scanout shows them (RGB); NWIIU_FRAME_DUMP_ALPHA=1
// keeps the raw guest alpha for scan-target alpha debugging.
inline bool frame_dump_keep_alpha(const char* env_value) {
    return env_value != nullptr && env_value[0] == '1' && env_value[1] == '\0';
}
inline bool save_scan_bmp(SDL_Surface* frame, bool keep_alpha, const char* path) {
    return save_bmp_rgb(frame, keep_alpha, path);
}

inline SDL_FRect fit(int output_width, int output_height,
                     uint32_t picture_width, uint32_t picture_height) {
    if (output_width <= 0 || output_height <= 0 || picture_width == 0 || picture_height == 0) {
        return {};
    }
    const float scale = std::min(static_cast<float>(output_width) / picture_width,
                                 static_cast<float>(output_height) / picture_height);
    const float width = picture_width * scale;
    const float height = picture_height * scale;
    return {(output_width - width) / 2.0f, (output_height - height) / 2.0f, width, height};
}

inline SDL_FRect tv(int output_width, int output_height) {
    return fit(output_width, output_height, 16, 9);
}

inline SDL_FRect gamepad_inset(const SDL_FRect& tv, uint32_t width, uint32_t height) {
    if (tv.w <= 0 || tv.h <= 0 || width == 0 || height == 0) return {};
    const float scale = std::min(tv.w / (3.0f * width), tv.h / (2.0f * height));
    const float inset_width = width * scale;
    const float inset_height = height * scale;
    return {tv.x + tv.w - inset_width, tv.y + tv.h - inset_height, inset_width, inset_height};
}

} // namespace nwii::runtime::present_geometry

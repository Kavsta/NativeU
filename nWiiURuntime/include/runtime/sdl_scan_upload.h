#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>

namespace nwii::runtime {

inline bool scan_streaming_enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("NWIIU_SCAN_STREAMING");
        return value && value[0] && value[0] != '0';
    }();
    return enabled;
}

inline SDL_Texture* create_scan_texture(SDL_Renderer* renderer, int width, int height,
                                        bool streaming) {
    if (streaming) {
        if (auto* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                              SDL_TEXTUREACCESS_STREAMING, width, height))
            return texture;
    }
    return SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                             width, height);
}

// Produce packed pixels directly into a streaming texture when the renderer
// can discard the CPU image. Static textures and failed locks use staging.
// The producer must finish all writes before returning and never read dst.
template <class Produce>
inline bool try_stream_rgba8(SDL_Texture* texture, Produce produce) {
    if (!texture ||
        texture->format != SDL_PIXELFORMAT_RGBA32 ||
        texture->w <= 0 || texture->h <= 0 ||
        texture->w > std::numeric_limits<int>::max() / 4) return false;
    void* pixels{};
    int pitch{};
    if (!SDL_LockTexture(texture, nullptr, &pixels, &pitch)) return false;
    struct Unlock {
        SDL_Texture* texture;
        ~Unlock() { SDL_UnlockTexture(texture); }
    } unlock{texture};
    const int row = texture->w * 4;
    if (!pixels || pitch < row) return false;
    auto* dst = static_cast<uint8_t*>(pixels);
    const auto width = static_cast<size_t>(texture->w);
    if (pitch == row) {
        produce(dst, size_t{0}, width * texture->h);
    } else {
        for (size_t y = 0; y < static_cast<size_t>(texture->h); ++y)
            produce(dst + y * pitch, y * width, width);
    }
    return true;
}

// SDL owns the write-only lock. Keep the CPU image for captures and never
// assume that the renderer uses the same pitch as the guest TV or GamePad.
inline bool upload_scan_rgba8(SDL_Texture* texture, std::span<const uint8_t> bytes,
                               bool streaming) {
    if (!texture || texture->w <= 0 || texture->h <= 0 ||
        texture->w > std::numeric_limits<int>::max() / 4) return false;
    const int row = texture->w * 4;
    const size_t rows = static_cast<size_t>(texture->h);
    if (bytes.size() / rows < static_cast<size_t>(row)) return false;
    void* pixels{};
    int pitch{};
    if (!streaming || !SDL_LockTexture(texture, nullptr, &pixels, &pitch))
        return SDL_UpdateTexture(texture, nullptr, bytes.data(), row);
    if (pitch == row) {
        std::memcpy(pixels, bytes.data(), rows * row);
    } else if (pitch > row) {
        for (size_t y = 0; y < rows; ++y)
            std::memcpy(static_cast<uint8_t*>(pixels) + y * pitch, bytes.data() + y * row, row);
    }
    SDL_UnlockTexture(texture);
    return pitch >= row;
}

} // namespace nwii::runtime

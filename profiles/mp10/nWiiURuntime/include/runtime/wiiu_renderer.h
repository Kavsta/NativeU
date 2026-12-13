#pragma once

#include "runtime/submission_profile.h"
#include "runtime/mp10_execution_profile.h"
#include "runtime/env_cache.h"
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/gx2_bcn.h"
#include "runtime/gx2_runtime.h"
#include "runtime/gx2_texture_extent.h"
#include "runtime/gx2_vertex_cache.h"
#include "runtime/mp10_indices.h"
#include "runtime/gx2_text_mask.h"
#include "runtime/shader_word_memo.h"
#include "runtime/latte_shader.h"
#include "runtime/latte_tiling.h"
#include "runtime/latte_rgba8.h"
#include "runtime/wiiu_gpu.h"
#include "runtime/async_render.h"
#include "runtime/mac_audio_menu.h"
#include "runtime/mac_play_activity.h"
#include "runtime/scan_async.h"
#include "runtime/mp10_scan.h"
#include "runtime/mp10_pacing.h"
#include "runtime/mp10_texture.h"
#include "runtime/gx2_scan_convert.h"
#include "runtime/sdl_present_geometry.h"
#include "runtime/sdl_scan_upload.h"
#include "runtime/sdl_event_pump.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#if defined(__APPLE__)
#include <time.h>
#endif
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <bit>
#include <cmath>
#include <limits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace nwii::runtime {

class WiiURenderer {
public:
    WiiURenderer(ExecutionImage& image, CafeRuntime& cafe)
        : image_(image), cafe_(cafe), gx2_(cafe.gx2()) {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
            fail("SDL_Init");
        }
        window_ = SDL_CreateWindow(NWII_CACHED_GETENV("NWIIU_WINDOW_TITLE") != nullptr ? NWII_CACHED_GETENV("NWIIU_WINDOW_TITLE") : "nWiiURecomp", 1280, 720,
                                   SDL_WINDOW_RESIZABLE);
        if (window_ == nullptr) {
            SDL_Quit();
            fail("SDL_CreateWindow");
        }
#if defined(__APPLE__)
        MacPlayActivity::prepare_window(SDL_GetPointerProperty(
            SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr));
#endif
        const char* renderer_driver = NWII_CACHED_GETENV("NWIIU_RENDER_DRIVER");
        if (renderer_driver == nullptr) {
#if defined(__APPLE__)
            renderer_driver = "metal";
#else
            renderer_driver = "vulkan";
#endif
        }
        renderer_ = SDL_CreateRenderer(window_, renderer_driver);
        if (renderer_ == nullptr) {
            SDL_DestroyWindow(window_);
            window_ = nullptr;
            SDL_Quit();
            fail("SDL Vulkan renderer");
        }
        SDL_AudioSpec audio_spec{};
        audio_spec.format = SDL_AUDIO_S16;
        audio_spec.channels = 2;
        audio_spec.freq = 48000;
        audio_ = SDL_OpenAudioDeviceStream(
            SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &audio_spec, nullptr, nullptr);
        if (audio_ == nullptr || !SDL_ResumeAudioStreamDevice(audio_)) {
            SDL_DestroyAudioStream(audio_);
            audio_ = nullptr;
            SDL_DestroyRenderer(renderer_);
            renderer_ = nullptr;
            SDL_DestroyWindow(window_);
            window_ = nullptr;
            SDL_Quit();
            fail("SDL audio");
        }
        gpu_ = std::make_unique<WiiUGpu>();
        play_activity_.begin();
        cafe_.set_vpad_buttons(0);
        if (const char* remote = NWII_CACHED_GETENV("NWIIU_VIRTUAL_WIIMOTE");
            remote != nullptr && std::string_view(remote) == "1") {
            virtual_remote_enabled_ = true;
            cafe_.padscore().enable_virtual_remote();
        }
        audio_menu_.attach(audio_, [](void* stream, bool muted) {
            const bool ok = SDL_SetAudioStreamGain(static_cast<SDL_AudioStream*>(stream),
                                                   muted ? 0.0f : 1.0f);
            if (!ok) std::fprintf(stderr, "SDL audio mute: %s\n", SDL_GetError());
            return ok;
        });
        // Snapshot rendering already has a separate command stream.
        const auto mode = rthread::parse_mode(NWII_CACHED_GETENV("NWIIU_PREPARED_SUBMIT"));
        const auto* snapshot = NWII_CACHED_GETENV("NWIIU_ASYNC_RENDER");
        if (mode != rthread::Mode::off && !(snapshot && snapshot[0] == '1')) {
            gpu_->start_submission(mode == rthread::Mode::serial);
            std::fprintf(stderr, "GX2 prepared submission enabled (%s)\n",
                         mode == rthread::Mode::serial ? "serial" : "overlap");
        }
        gx2_.attach_event_callback(this, render_event);
        // NWIIU_ASYNC_RENDER=1 (default off) records GX2 events into
        // a command ring on the guest thread; this (SDL main) thread renders.
        if (const char* async = NWII_CACHED_GETENV("NWIIU_ASYNC_RENDER");
            async != nullptr && async[0] == '1') {
            async_ = true;
            if (const char* frames = NWII_CACHED_GETENV("NWIIU_ASYNC_FRAMES")) {
                async_frames_ = std::max<uint32_t>(
                    1, static_cast<uint32_t>(std::strtoul(frames, nullptr, 10)));
            }
            gx2_.set_async_render(
                [this](int timeout_us) { async_service(timeout_us); },
                [this] { async_wake(); });
            std::fprintf(stderr,
                         "ASYNC-RENDER on: ring, <= %u frames in flight\n",
                         async_frames_);
        }
    }

    ~WiiURenderer() {
        if (async_) {
            gx2_.set_async_render({}, {});
            std::lock_guard lock(async_mutex_);
            async_queue_.clear();
        }
        gx2_.attach_event_callback(nullptr, nullptr);
        gpu_->stop_submission();
        if (async_scan_) {
            for (size_t target = 0; target < scan_readbacks_.size(); ++target) {
                auto& scan = scan_readbacks_[target];
                if (scan.ring.submits() != 0) {
                    std::fprintf(stderr, "GX2-SCAN-ASYNC target=%zu submitted=%llu resolved=%llu blocked=%llu\n",
                                 target, static_cast<unsigned long long>(scan.ring.submits()),
                                 static_cast<unsigned long long>(scan.ring.resolves()),
                                 static_cast<unsigned long long>(scan.blocked));
                }
                for (auto& read : scan.slots) {
                    gpu_->release_download(read.transfer);
                }
            }
        }
        if (bulk_vertices_) {
            const auto& stats = vertex_cache_.stats();
            std::fprintf(stderr,
                         "GX2-VERTEX-CACHE reads=%llu raw_bytes=%llu hits=%llu misses=%llu changed=%llu reused_bytes=%llu\n",
                         static_cast<unsigned long long>(stats.reads),
                         static_cast<unsigned long long>(stats.read_bytes),
                         static_cast<unsigned long long>(stats.hits),
                         static_cast<unsigned long long>(stats.misses),
                         static_cast<unsigned long long>(stats.changed),
                         static_cast<unsigned long long>(stats.decoded_bytes_reused));
        }
        for (const auto& [address, target] : targets_) {
            (void)address;
            SDL_DestroyTexture(target.texture);
        }
        for (auto& scan : scan_targets_) {
            SDL_DestroyTexture(scan.texture);
        }
        SDL_DestroyTexture(feedback_target_.texture);
        for (const auto& [key, texture] : textures_) {
            (void)key;
            SDL_DestroyTexture(texture);
        }
        audio_menu_.detach();
        SDL_DestroyAudioStream(audio_);
        SDL_DestroyRenderer(renderer_);
        if (gpu_null_texture_.handle != nullptr) {
            gpu_->release(gpu_null_texture_);
        }
        gpu_.reset();
        SDL_DestroyWindow(window_);
        SDL_Quit();
    }

    WiiURenderer(const WiiURenderer&) = delete;
    WiiURenderer& operator=(const WiiURenderer&) = delete;

    bool pump_events() {
        const auto started = raster_state_enabled(NWII_CACHED_GETENV("NWIIU_SWAP_TIMINGS"))
            ? SDL_GetTicksNS() : 0;
        SDL_Event event;
        const bool poll = event_pump_.due();
        uint32_t event_count = 0, first_type = 0, last_type = 0;
        while (poll && SDL_PollEvent(&event)) {
            if (started) {
                if (!event_count++) first_type = event.type;
                last_type = event.type;
            }
            if (event.type == SDL_EVENT_QUIT) {
                return false;
            }
        }
        if (started && poll) {
            const auto elapsed = SDL_GetTicksNS() - started;
            if (elapsed >= 2'000'000)
                std::fprintf(stderr, "MP10-EVENT %llu %llu count=%u first=%u last=%u\n",
                             static_cast<unsigned long long>(swap_count_ + 1),
                             static_cast<unsigned long long>(elapsed), event_count, first_type, last_type);
        }
        const bool* key = SDL_GetKeyboardState(nullptr);
        uint32_t buttons = 0;
        if (key[SDL_SCANCODE_P]) {
            buttons |= 1u << 3;
        }
        if (key[SDL_SCANCODE_DOWN]) {
            buttons |= 1u << 8;
        }
        if (key[SDL_SCANCODE_UP]) {
            buttons |= 1u << 9;
        }
        if (key[SDL_SCANCODE_RIGHT]) {
            buttons |= 1u << 10;
        }
        if (key[SDL_SCANCODE_LEFT]) {
            buttons |= 1u << 11;
        }
        if (key[SDL_SCANCODE_ESCAPE]) {
            buttons |= 1u << 14;
        }
        if (key[SDL_SCANCODE_RETURN] || key[SDL_SCANCODE_SPACE]) {
            buttons |= 1u << 15;
        }
        const char* auto_a_duration = NWII_CACHED_GETENV("NWIIU_AUTO_A_MS");
        const uint64_t auto_a_limit =
            auto_a_duration == nullptr
                ? 5000u
                : static_cast<uint64_t>(
                      std::strtoull(auto_a_duration, nullptr, 10));
        if (NWII_CACHED_GETENV("NWIIU_AUTO_A") != nullptr &&
            SDL_GetTicks() < auto_a_limit &&
            (SDL_GetTicks() / 500) % 2 == 0) {
            buttons |= 1u << 15;
        }
        if (NWII_CACHED_GETENV("NWIIU_AUTO_START") != nullptr &&
            (SDL_GetTicks() / 500) % 2 == 0) {
            buttons |= 1u << 3;
        }
        cafe_.set_vpad_buttons(buttons);
        if (virtual_remote_enabled_) {
            update_virtual_remote(buttons, key);
        }
        return true;
    }

private:
    void update_virtual_remote(uint32_t buttons, const bool* keys) {
        // Optional deterministic WPAD replay for private, bounded integration tests.
        // Each line is a first swap, number of swaps and decimal WPAD mask.
        if (const char* path = NWII_CACHED_GETENV("NWIIU_REMOTE_REPLAY"); path && *path) {
            struct Input { uint64_t first, count; uint32_t mask; };
            static const auto events = [path] {
                std::vector<Input> entries;
                std::ifstream input(path);
                Input event{};
                while (input >> event.first >> event.count >> event.mask)
                    entries.push_back(event);
                return entries;
            }();
            uint32_t replay = 0;
            for (const auto& event : events)
                if (swap_count_ >= event.first && swap_count_ - event.first < event.count)
                    replay |= event.mask;
            cafe_.padscore().set_virtual_remote_input(replay, false, 0, 0);
            return;
        }
        uint32_t held = 0;
        const bool focused = SDL_GetKeyboardFocus() == window_;
        if (focused) {
            // Translate the runner's normal keyboard buttons into WPAD bits.
            constexpr std::pair<uint32_t, uint32_t> mappings[]{
                {0x8000, 0x0800}, {0x4000, 0x0400}, {0x0008, 0x0010},
                {0x0800, 0x0001}, {0x0400, 0x0002}, {0x0100, 0x0004},
                {0x0200, 0x0008},
            };
            for (const auto& [gamepad, remote] : mappings) {
                if ((buttons & gamepad) != 0) {
                    held |= remote;
                }
            }
            if (keys[SDL_SCANCODE_1]) {
                held |= 0x0200;
            }
            if (keys[SDL_SCANCODE_2]) {
                held |= 0x0100;
            }
        }

        float x = 0;
        float y = 0;
        bool valid = false;
        const auto window_flags = SDL_GetWindowFlags(window_);
        if (focused && tv_presented_ && SDL_GetMouseFocus() == window_ &&
            (window_flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0) {
            int window_width = 0;
            int window_height = 0;
            int output_width = 0;
            int output_height = 0;
            const auto mouse = SDL_GetMouseState(&x, &y);
            if (SDL_GetWindowSize(window_, &window_width, &window_height) &&
                SDL_GetRenderOutputSize(renderer_, &output_width, &output_height) &&
                window_width > 0 && window_height > 0) {
                x *= static_cast<float>(output_width) / window_width;
                y *= static_cast<float>(output_height) / window_height;
                const auto tv = present_geometry::tv(output_width, output_height);
                const SDL_FPoint point{x, y};
                valid = SDL_PointInRectFloat(&point, &tv);
                if (valid) {
                    x = (x - tv.x) * 2.0f / tv.w - 1.0f;
                    y = (y - tv.y) * 2.0f / tv.h - 1.0f;
                    if ((mouse & SDL_BUTTON_LMASK) != 0) {
                        held |= 0x0800;
                    }
                }
            }
        }
        cafe_.padscore().set_virtual_remote_input(
            held, valid, valid ? x : 0.0f, valid ? y : 0.0f);
    }

    struct Target {
        SDL_Texture* texture{};
        uint32_t width{};
        uint32_t height{};
        bool static_texture{};
        bool scan_uploaded{};
        std::vector<uint8_t> pixels;
    };

    struct Surface {
        uint32_t width{};
        uint32_t height{};
        uint32_t format{};
        uint32_t image_size{};
        uint32_t image{};
        uint32_t mode{};
        uint32_t swizzle{};
        uint32_t pitch{};
        uint32_t component_map{};
    };

    [[noreturn]] static void fail(const char* operation) {
        throw std::runtime_error(std::string{operation} + ": " +
                                 SDL_GetError());
    }

    static float as_float(uint32_t value) {
        return std::bit_cast<float>(value);
    }

    Surface surface(uint32_t descriptor) const {
        auto& memory = mem_;
        return {
            memory.read32(descriptor + 0x04, 0),
            memory.read32(descriptor + 0x08, 0),
            memory.read32(descriptor + 0x14, 0),
            memory.read32(descriptor + 0x20, 0),
            memory.read32(descriptor + 0x24, 0),
            memory.read32(descriptor + 0x30, 0),
            memory.read32(descriptor + 0x34, 0),
            memory.read32(descriptor + 0x3C, 0),
            memory.read32(descriptor + 0x84, 0),
        };
    }
    using TargetKey =
        std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                   uint32_t, uint32_t, uint32_t>;
    using TextureKey = std::pair<TargetKey, uint32_t>;

    struct DepthTarget {
        WiiUGpu::Texture texture;
        DepthClear pending = fresh_depth_clear();
        WiiUGpu::Texture snapshot;
        bool snapshot_current{};
    };

    static TargetKey target_key(const Surface& value) {
        return {value.image, value.width, value.height, value.format,
                value.image_size, value.mode, value.swizzle, value.pitch};
    }
    static TextureKey texture_key(const Surface& value) {
        return {target_key(value), value.component_map};
    }

    static uint32_t tiled_offset(uint32_t x, uint32_t y, uint32_t pitch,
                                 uint32_t mode, uint32_t swizzle,
                                 uint32_t bytes_per_element) {
        return latte::tile_legacy()
                   ? latte::legacy_renderer_offset(x, y, pitch, mode, swizzle,
                                                   bytes_per_element)
                   : latte::tiled_offset(x, y, pitch, mode, swizzle,
                                         bytes_per_element);
    }

    static std::array<uint8_t, 4> rgb565(uint16_t value) {
        return {
            static_cast<uint8_t>(((value >> 11) & 31u) * 255u / 31u),
            static_cast<uint8_t>(((value >> 5) & 63u) * 255u / 63u),
            static_cast<uint8_t>((value & 31u) * 255u / 31u),
            255,
        };
    }

    template <size_t Bytes>
    const uint8_t* texture_block(const Surface& surface, uint32_t offset,
                                 std::span<const uint8_t> source,
                                 std::array<uint8_t, Bytes>& scalar) const {
        if (const uint8_t* bytes = mp10_texture_block<Bytes>(source, offset)) {
            return bytes;
        }
        for (uint32_t i = 0; i < Bytes; ++i) {
            scalar[i] = mem_.read8(surface.image + offset + i, 0);
        }
        return scalar.data();
    }

    void decode_bc1(const Surface& surface, std::vector<uint8_t>& pixels,
                    std::span<const uint8_t> source) const {
        const uint32_t block_pitch = surface.pitch;
        const uint32_t block_width = (surface.width + 3) / 4;
        const uint32_t block_height = (surface.height + 3) / 4;
        mp10_texture_rows(block_height, source, [&](uint32_t by) {
            for (uint32_t bx = 0; bx < block_width; ++bx) {
                const uint32_t offset = tiled_offset(
                    bx, by, block_pitch, surface.mode, surface.swizzle, 8);
                if (uint64_t{offset} + 8 > surface.image_size) {
                    throw std::runtime_error("BC1 block exceeds GX2 surface");
                }
                std::array<uint8_t, 8> scalar;
                const auto* block = texture_block(surface, offset, source, scalar);
                const uint16_t c0 =
                    static_cast<uint16_t>(block[0] | (block[1] << 8));
                const uint16_t c1 =
                    static_cast<uint16_t>(block[2] | (block[3] << 8));
                std::array<std::array<uint8_t, 4>, 4> colors{
                    rgb565(c0), rgb565(c1), {}, {}};
                for (uint32_t component = 0; component < 3; ++component) {
                    if (c0 > c1) {
                        colors[2][component] = static_cast<uint8_t>(
                            (2u * colors[0][component] +
                             colors[1][component]) /
                            3u);
                        colors[3][component] = static_cast<uint8_t>(
                            (colors[0][component] +
                             2u * colors[1][component]) /
                            3u);
                    } else {
                        colors[2][component] = static_cast<uint8_t>(
                            (colors[0][component] +
                             colors[1][component]) /
                            2u);
                        colors[3][component] = 0;
                    }
                }
                colors[2][3] = 255;
                colors[3][3] = c0 > c1 ? 255 : 0;
                const uint32_t indices =
                    static_cast<uint32_t>(block[4]) |
                    (static_cast<uint32_t>(block[5]) << 8) |
                    (static_cast<uint32_t>(block[6]) << 16) |
                    (static_cast<uint32_t>(block[7]) << 24);
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        const uint32_t px = bx * 4 + x;
                        const uint32_t py = by * 4 + y;
                        if (px >= surface.width || py >= surface.height) {
                            continue;
                        }
                        const auto& color =
                            colors[(indices >> (2u * (y * 4 + x))) & 3u];
                        const size_t destination =
                            (static_cast<size_t>(py) * surface.width + px) * 4;
                        std::copy(color.begin(), color.end(),
                                  pixels.begin() + destination);
                    }
                }
            }
        });
    }

    void decode_bc3(const Surface& surface, std::vector<uint8_t>& pixels,
                    std::span<const uint8_t> source) const {
        const uint32_t block_width = (surface.width + 3) / 4;
        const uint32_t block_height = (surface.height + 3) / 4;
        mp10_texture_rows(block_height, source, [&](uint32_t by) {
            for (uint32_t bx = 0; bx < block_width; ++bx) {
                const uint32_t offset = tiled_offset(
                    bx, by, surface.pitch, surface.mode, surface.swizzle, 16);
                if (uint64_t{offset} + 16 > surface.image_size) {
                    throw std::runtime_error("BC3 block exceeds GX2 surface");
                }
                std::array<uint8_t, 16> scalar;
                const auto* block = texture_block(surface, offset, source, scalar);

                std::array<uint8_t, 8> alpha{block[0], block[1]};
                if (alpha[0] > alpha[1]) {
                    for (uint32_t i = 1; i <= 6; ++i) {
                        alpha[i + 1] = static_cast<uint8_t>(
                            ((7u - i) * alpha[0] + i * alpha[1]) / 7u);
                    }
                } else {
                    for (uint32_t i = 1; i <= 4; ++i) {
                        alpha[i + 1] = static_cast<uint8_t>(
                            ((5u - i) * alpha[0] + i * alpha[1]) / 5u);
                    }
                    alpha[6] = 0;
                    alpha[7] = 255;
                }
                uint64_t alpha_indices = 0;
                for (uint32_t i = 0; i < 6; ++i) {
                    alpha_indices |=
                        static_cast<uint64_t>(block[i + 2]) << (8u * i);
                }

                const uint16_t c0 =
                    static_cast<uint16_t>(block[8] | (block[9] << 8));
                const uint16_t c1 =
                    static_cast<uint16_t>(block[10] | (block[11] << 8));
                std::array<std::array<uint8_t, 4>, 4> colors{
                    rgb565(c0), rgb565(c1), {}, {}};
                for (uint32_t component = 0; component < 3; ++component) {
                    colors[2][component] = static_cast<uint8_t>(
                        (2u * colors[0][component] + colors[1][component]) /
                        3u);
                    colors[3][component] = static_cast<uint8_t>(
                        (colors[0][component] + 2u * colors[1][component]) /
                        3u);
                }
                const uint32_t color_indices =
                    static_cast<uint32_t>(block[12]) |
                    (static_cast<uint32_t>(block[13]) << 8) |
                    (static_cast<uint32_t>(block[14]) << 16) |
                    (static_cast<uint32_t>(block[15]) << 24);
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        const uint32_t px = bx * 4 + x;
                        const uint32_t py = by * 4 + y;
                        if (px >= surface.width || py >= surface.height) {
                            continue;
                        }
                        const uint32_t pixel = y * 4 + x;
                        const auto& color =
                            colors[(color_indices >> (2u * pixel)) & 3u];
                        const size_t destination =
                            (static_cast<size_t>(py) * surface.width + px) * 4;
                        std::copy_n(color.begin(), 3,
                                    pixels.begin() + destination);
                        pixels[destination + 3] =
                            alpha[(alpha_indices >> (3u * pixel)) & 7u];
                    }
                }
            }
        });
    }

    void decode_bc4(const Surface& surface, std::vector<uint8_t>& pixels,
                    std::span<const uint8_t> source) const {

        const uint32_t block_pitch = surface.pitch;
        const uint32_t block_width = (surface.width + 3) / 4;
        const uint32_t block_height = (surface.height + 3) / 4;
        mp10_texture_rows(block_height, source, [&](uint32_t by) {
            for (uint32_t bx = 0; bx < block_width; ++bx) {
                const uint32_t offset = tiled_offset(
                    bx, by, block_pitch, surface.mode, surface.swizzle, 8);
                if (uint64_t{offset} + 8 > surface.image_size) {
                    throw std::runtime_error("BC4 block exceeds GX2 surface");
                }
                std::array<uint8_t, 8> scalar;
                const auto* block = texture_block(surface, offset, source, scalar);
                std::array<uint8_t, 8> values{block[0], block[1]};
                if (block[0] > block[1]) {
                    for (uint32_t i = 1; i <= 6; ++i) {
                        values[i + 1] = static_cast<uint8_t>(
                            ((7u - i) * block[0] + i * block[1]) / 7u);
                    }
                } else {
                    for (uint32_t i = 1; i <= 4; ++i) {
                        values[i + 1] = static_cast<uint8_t>(
                            ((5u - i) * block[0] + i * block[1]) / 5u);
                    }
                    values[6] = 0;
                    values[7] = 255;
                }
                uint64_t indices = 0;
                for (uint32_t i = 0; i < 6; ++i) {
                    indices |= static_cast<uint64_t>(block[i + 2]) << (8u * i);
                }
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        const uint32_t px = bx * 4 + x;
                        const uint32_t py = by * 4 + y;
                        if (px >= surface.width || py >= surface.height) {
                            continue;
                        }
                        const uint8_t value =
                            values[(indices >> (3u * (y * 4 + x))) & 7u];
                        const size_t destination =
                            (static_cast<size_t>(py) * surface.width + px) * 4;
                        pixels[destination + 0] = value;
                        pixels[destination + 1] = 0;
                        pixels[destination + 2] = 0;
                        pixels[destination + 3] = 255;
                    }
                }
            }
        });
    }

    void decode_bc5(const Surface& surface, std::vector<uint8_t>& pixels,
                    std::span<const uint8_t> source) const {
        const uint32_t block_width = (surface.width + 3) / 4;
        const uint32_t block_height = (surface.height + 3) / 4;
        mp10_texture_rows(block_height, source, [&](uint32_t by) {
            for (uint32_t bx = 0; bx < block_width; ++bx) {
                const uint32_t offset = tiled_offset(
                    bx, by, surface.pitch, surface.mode, surface.swizzle, 16);
                if (uint64_t{offset} + 16 > surface.image_size) {
                    throw std::runtime_error("BC5 block exceeds GX2 surface");
                }
                std::array<uint8_t, 16> scalar;
                const auto* block = texture_block(surface, offset, source, scalar);
                const auto channel = [block](uint32_t base) {
                    std::array<uint8_t, 8> values{
                        block[base], block[base + 1]};
                    if (values[0] > values[1]) {
                        for (uint32_t i = 1; i <= 6; ++i) {
                            values[i + 1] = static_cast<uint8_t>(
                                ((7u - i) * values[0] + i * values[1]) / 7u);
                        }
                    } else {
                        for (uint32_t i = 1; i <= 4; ++i) {
                            values[i + 1] = static_cast<uint8_t>(
                                ((5u - i) * values[0] + i * values[1]) / 5u);
                        }
                        values[6] = 0;
                        values[7] = 255;
                    }
                    uint64_t indices = 0;
                    for (uint32_t i = 0; i < 6; ++i) {
                        indices |= static_cast<uint64_t>(block[base + 2 + i])
                                   << (8u * i);
                    }
                    return std::pair{values, indices};
                };
                const auto [red, red_indices] = channel(0);
                const auto [green, green_indices] = channel(8);
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        const uint32_t px = bx * 4 + x;
                        const uint32_t py = by * 4 + y;
                        if (px >= surface.width || py >= surface.height) {
                            continue;
                        }
                        const uint32_t shift = 3u * (y * 4 + x);
                        const size_t destination =
                            (static_cast<size_t>(py) * surface.width + px) * 4;
                        pixels[destination + 0] =
                            red[(red_indices >> shift) & 7u];
                        pixels[destination + 1] =
                            green[(green_indices >> shift) & 7u];
                        pixels[destination + 2] = 0;
                        pixels[destination + 3] = 255;
                    }
                }
            }
        });
    }

    void decode_rgba8(const Surface& surface, std::vector<uint8_t>& pixels,
                      std::span<const uint8_t> source) const {
        const bool bgra = (surface.format & 0x3Fu) == 0x19;
        if (!bgra && !latte::tile_legacy() && source.size() == surface.image_size &&
            latte::copy_tiled_rgba8(source, pixels, surface.width, surface.height,
                                    surface.pitch, surface.mode, surface.swizzle)) return;
        if (surface.mode != 2 && surface.mode != 4 &&
            mp10_copy_linear_rgba8(source, pixels, surface.width,
                                   surface.height, surface.pitch, bgra)) {
            return;
        }
        mp10_texture_rows(surface.height, source, [&](uint32_t y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t offset = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (uint64_t{offset} + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "RGBA8 pixel exceeds GX2 surface");
                }
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                std::array<uint8_t, 4> scalar;
                const auto* pixel = texture_block(surface, offset, source, scalar);
                pixels[destination] = pixel[bgra ? 2 : 0];
                pixels[destination + 1] = pixel[1];
                pixels[destination + 2] = pixel[bgra ? 0 : 2];
                pixels[destination + 3] = pixel[3];
            }
        });
    }

    void decode_rg8(const Surface& surface,
                    std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 2);
                if (source + 2 > surface.image_size) {
                    throw std::runtime_error("RG8 pixel exceeds GX2 surface");
                }
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] =
                    mem_.read8(surface.image + source, 0);
                pixels[destination + 1] =
                    mem_.read8(surface.image + source + 1, 0);
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    void decode_r8(const Surface& surface,
                   std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 1);
                if (source >= surface.image_size) {
                    throw std::runtime_error("R8 pixel exceeds GX2 surface");
                }
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] =
                    mem_.read8(surface.image + source, 0);
                pixels[destination + 1] = 0;
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    void decode_r32_float(const Surface& surface,
                          std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (source + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "R32 float pixel exceeds GX2 surface");
                }
                const float sample = std::bit_cast<float>(
                    mem_.read32(surface.image + source, 0));
                const uint8_t value = static_cast<uint8_t>(
                    std::clamp(sample, 0.0f, 1.0f) * 255.0f);
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] = value;
                pixels[destination + 1] = 0;
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    static float decode_half_float(uint16_t value) {
        const bool negative = (value & 0x8000u) != 0;
        const uint32_t exponent = (value >> 10) & 0x1Fu;
        const uint32_t mantissa = value & 0x3FFu;
        float decoded{};
        if (exponent == 0) {
            decoded = std::ldexp(static_cast<float>(mantissa), -24);
        } else if (exponent == 0x1Fu) {
            decoded = mantissa == 0
                          ? std::numeric_limits<float>::infinity()
                          : std::numeric_limits<float>::quiet_NaN();
        } else {
            decoded = std::ldexp(
                1.0f + static_cast<float>(mantissa) / 1024.0f,
                static_cast<int>(exponent) - 15);
        }
        return negative ? -decoded : decoded;
    }

    void decode_r16g16_float(const Surface& surface,
                             std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (source + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "RG16 float pixel exceeds GX2 surface");
                }
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] = float_to_unorm8(decode_half_float(
                    mem_.read16(surface.image + source, 0)));
                pixels[destination + 1] = float_to_unorm8(decode_half_float(
                    mem_.read16(surface.image + source + 2, 0)));
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    void decode_r16_unorm(const Surface& surface,
                          std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 2);
                if (source + 2 > surface.image_size) {
                    throw std::runtime_error("R16_UNORM pixel exceeds GX2 surface");
                }
                const uint16_t sample = mem_.read16(surface.image + source, 0);
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination] = static_cast<uint8_t>((sample + 128u) / 257u);
                pixels[destination + 3] = 255;
            }
        }
    }

    void decode_r24_unorm_x8(const Surface& surface,
                             std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (source + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "R24_UNORM_X8 pixel exceeds GX2 surface");
                }
                const uint32_t packed =
                    mem_.read32(surface.image + source, 0);
                const uint8_t depth = static_cast<uint8_t>(
                    ((packed >> 8) * 255u + 0x7FFFFFu) / 0xFFFFFFu);
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] = depth;
                pixels[destination + 1] = 0;
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    static float decode_unsigned_float(uint32_t value,
                                       uint32_t mantissa_bits) {
        const uint32_t mantissa_mask = (1u << mantissa_bits) - 1u;
        const uint32_t mantissa = value & mantissa_mask;
        const uint32_t exponent = (value >> mantissa_bits) & 0x1Fu;
        if (exponent == 0) {
            return std::ldexp(static_cast<float>(mantissa),
                              -14 - static_cast<int>(mantissa_bits));
        }
        if (exponent == 0x1Fu) {
            return mantissa == 0 ? std::numeric_limits<float>::infinity()
                                 : std::numeric_limits<float>::quiet_NaN();
        }
        const float significand =
            1.0f + static_cast<float>(mantissa) /
                       static_cast<float>(1u << mantissa_bits);
        return std::ldexp(significand, static_cast<int>(exponent) - 15);
    }

    static uint8_t float_to_unorm8(float value) {
        if (std::isnan(value)) {
            return 0;
        }
        return static_cast<uint8_t>(
            std::clamp(value, 0.0f, 1.0f) * 255.0f);
    }

    void decode_r11g11b10_float(const Surface& surface,
                                std::vector<uint8_t>& pixels) const {
        // GX2_SURFACE_FORMAT_FLOAT_R11_G11_B10 (0x816) packs unsigned R11,
        // G11, and B10 floating-point channels into one 32-bit word.
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (source + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "R11G11B10 pixel exceeds GX2 surface");
                }
                const uint32_t packed = mem_.read32(surface.image + source, 0);
                const float red =
                    decode_unsigned_float(packed & 0x7FFu, 6);
                const float green =
                    decode_unsigned_float((packed >> 11) & 0x7FFu, 6);
                const float blue =
                    decode_unsigned_float((packed >> 22) & 0x3FFu, 5);
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] = float_to_unorm8(red);
                pixels[destination + 1] = float_to_unorm8(green);
                pixels[destination + 2] = float_to_unorm8(blue);
                pixels[destination + 3] = 255;
            }
        }
    }

    static void apply_component_map(uint32_t component_map,
                                    std::vector<uint8_t>& pixels) {
        if (mp10_texture_fast_enabled()) {
            component_map_fast(component_map, pixels.data(), pixels.size(), 255);
        } else {
            component_map_reference(component_map, pixels.data(), pixels.size(), 255);
        }
    }

    SDL_Texture* sampled_texture(uint32_t descriptor) {
        if (descriptor == 0) {
            return nullptr;
        }
        const auto value = surface(descriptor);
        if (!valid_gx2_texture_extent(value.width, value.height)) return nullptr;
        if (const auto target = targets_.find(target_key(value));
            target != targets_.end()) {
            return target->second.texture;
        }
        const auto key = texture_key(value);
        if (const auto texture = textures_.find(key);
            texture != textures_.end()) {
            return texture->second;
        }
        auto pixels = decoded_pixels(value);
        if (value.image == 0x1EB65000 &&
            NWII_CACHED_GETENV("NWIIU_SHADER_DUMP") != nullptr &&
            dumped_.insert("splash-texture").second) {
            std::ofstream out(
                std::filesystem::path(NWII_CACHED_GETENV("NWIIU_SHADER_DUMP")) /
                    "splash.ppm",
                std::ios::binary);
            out << "P6\n" << value.width << ' ' << value.height << "\n255\n";
            for (size_t i = 0; i < pixels.size(); i += 4) {
                out.write(reinterpret_cast<const char*>(pixels.data() + i), 3);
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
            uint64_t sum_rgb = 0;
            uint64_t sum_a = 0;
            for (size_t i = 0; i < pixels.size(); i += 4) {
                sum_rgb += pixels[i] + pixels[i + 1] + pixels[i + 2];
                sum_a += pixels[i + 3];
            }
            const size_t count = pixels.size() / 4;
            std::fprintf(stderr,
                         "TEXDECODE image=%08X %ux%u fmt=%08X comp=%08X "
                         "mean_rgb=%llu mean_a=%llu\n",
                         value.image, value.width, value.height, value.format,
                         value.component_map,
                         static_cast<unsigned long long>(
                             count ? sum_rgb / (3 * count) : 0),
                         static_cast<unsigned long long>(
                             count ? sum_a / count : 0));
        }
        SDL_Texture* texture = SDL_CreateTexture(
            renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
            static_cast<int>(value.width), static_cast<int>(value.height));
        if (texture == nullptr ||
            !SDL_UpdateTexture(texture, nullptr, pixels.data(),
                               static_cast<int>(value.width * 4)) ||
            !SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR) ||
            !SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)) {
            SDL_DestroyTexture(texture);
            fail("SDL GX2 texture upload");
        }
        textures_.emplace(key, texture);
        if (async_) {
            // this key is re-decoded after a GX2Invalidate, so the
            // guest must copy its image again (see async_record).
            std::lock_guard lock(async_mutex_);
            async_software_keys_.insert(key);
        }
        return texture;
    }

    void trace_shader(const Gx2State& state) {
        if (NWII_CACHED_GETENV("NWIIU_SHADER_TRACE") == nullptr ||
            state.vertex_shader_address == 0 ||
            state.pixel_shader_address == 0 ||
            state.fetch_shader_address == 0) {
            return;
        }
        const auto key = std::tuple{
            state.vertex_shader_address, state.pixel_shader_address,
            state.fetch_shader_address};
        if (shader_traces_.size() >= 256 || !shader_traces_.insert(key).second) {
            return;
        }
        const auto words = [this](uint32_t address, uint32_t count) {
            std::vector<uint32_t> values(count);
            for (uint32_t i = 0; i < count; ++i) {
                values[i] = mem_.read32(address + i * 4, 0);
            }
            return values;
        };
        const auto bytes = [this](uint32_t descriptor, uint32_t size_offset,
                                  uint32_t data_offset) {
            const uint32_t size =
                mem_.read32(descriptor + size_offset, 0);
            const uint32_t data =
                mem_.read32(descriptor + data_offset, 0);
            std::vector<uint8_t> values(size);
            mem_.read_bytes(data, values, 0);
            return values;
        };
        try {
            const auto vs_regs = words(state.vertex_shader_address, 0xD0 / 4);
            const auto ps_regs = words(state.pixel_shader_address, 0xA4 / 4);
            const auto vs =
                bytes(state.vertex_shader_address, 0xD0, 0xD4);
            const auto ps =
                bytes(state.pixel_shader_address, 0xA4, 0xA8);
            const auto fs =
                bytes(state.fetch_shader_address, 0x08, 0x0C);
            const auto translated = translate_latte(
                {vs_regs, vs, ps_regs, ps, fs, !state.clip_half_z,
                 fetch_divisors(state.fetch_shader_address),
                 raster_state_enabled(NWII_CACHED_GETENV("NWIIU_RASTER_STATE"))});
            if (const char* dir = NWII_CACHED_GETENV("NWIIU_SHADER_DUMP");
                dir != nullptr) {
                std::filesystem::create_directories(dir);
                const auto stem =
                    std::filesystem::path(dir) /
                    ("translated_" +
                     std::to_string(state.vertex_shader_address) + "_" +
                     std::to_string(state.pixel_shader_address));
                if (dumped_.insert(stem.string()).second) {
                    std::ofstream(stem.string() + ".vert.glsl")
                        << translated.vertex_glsl;
                    std::ofstream(stem.string() + ".frag.glsl")
                        << translated.fragment_glsl;
                    std::ofstream uniforms(
                        stem.string() + ".uniforms.bin", std::ios::binary);
                    uniforms.write(
                        reinterpret_cast<const char*>(
                            state.vertex_uniform_registers.data()),
                        static_cast<std::streamsize>(
                            state.vertex_uniform_registers.size() *
                            sizeof(state.vertex_uniform_registers[0])));
                    std::ofstream pixel_uniforms(
                        stem.string() + ".pixel-uniforms.bin",
                        std::ios::binary);
                    pixel_uniforms.write(
                        reinterpret_cast<const char*>(
                            state.pixel_uniform_registers.data()),
                        static_cast<std::streamsize>(
                            state.pixel_uniform_registers.size() *
                            sizeof(state.pixel_uniform_registers[0])));
                }
            }
            std::fprintf(stderr,
                         "SHADER-OK vs=%08X ps=%08X fs=%08X inputs=%zu "
                         "samplers=%zu\n",
                         state.vertex_shader_address,
                         state.pixel_shader_address,
                         state.fetch_shader_address,
                         translated.vertex_inputs.size(),
                         translated.ps_sampler_slots.size());
            if (dumped_.insert("shader-ok-glsl").second) {
                std::fprintf(stderr, "VERTEX-GLSL\n%sFRAGMENT-GLSL\n%s",
                             translated.vertex_glsl.c_str(),
                             translated.fragment_glsl.c_str());
            }
        } catch (const std::exception& error) {
            std::fprintf(stderr, "SHADER-FAIL vs=%08X ps=%08X fs=%08X %s [vs_size=%X vs_ptr=%08X ps_size=%X ps_ptr=%08X fs_size=%X fs_ptr=%08X]\n",
                         state.vertex_shader_address,
                         state.pixel_shader_address,
                         state.fetch_shader_address, error.what(),
                         mem_.read32(state.vertex_shader_address + 0xD0, 0),
                         mem_.read32(state.vertex_shader_address + 0xD4, 0),
                         mem_.read32(state.pixel_shader_address + 0xA4, 0),
                         mem_.read32(state.pixel_shader_address + 0xA8, 0),
                         mem_.read32(state.fetch_shader_address + 8, 0),
                         mem_.read32(state.fetch_shader_address + 0xC, 0));
        }
    }

    Target& target(uint32_t descriptor) {
        const auto value = surface(descriptor);
        if (auto found = targets_.find(target_key(value));
            found != targets_.end()) {
            return found->second;
        }
        SDL_Texture* texture = SDL_CreateTexture(
            renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
            static_cast<int>(value.width), static_cast<int>(value.height));
        if (texture == nullptr ||
            !SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR) ||
            !SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)) {
            SDL_DestroyTexture(texture);
            fail("SDL GX2 color target");
        }
        return targets_
            .emplace(target_key(value),
                     Target{texture, value.width, value.height})
            .first->second;
    }

    template <typename Index>
    static void append_triangle(std::vector<Index>& triangles, uint32_t a,
                                uint32_t b, uint32_t c) {
        triangles.push_back(static_cast<Index>(a));
        triangles.push_back(static_cast<Index>(b));
        triangles.push_back(static_cast<Index>(c));
    }

    const std::vector<uint32_t>& draw_indices(const Gx2DrawState& draw,
                                               uint32_t* maximum = nullptr,
                                               Mp10IndexOwner* owner = nullptr,
                                               uint32_t* minimum = nullptr) {
        auto& indices = index_scratch_;
        const auto finish = [&]() -> const std::vector<uint32_t>& {
            if (maximum)
                *maximum = indices.empty() ? 0 : *std::max_element(indices.begin(), indices.end());
            return indices;
        };
        if (!draw.indexed) {
            indices.resize(draw.count);
            for (uint32_t index = 0; index < draw.count; ++index) {
                indices[index] = index + draw.offset;
            }
            return finish();
        }
        const uint32_t size =
            draw.index_type == 0 || draw.index_type == 4 ? 2u : 4u;
        const auto decode = [&](const auto& reader, auto& output) {
            for (uint32_t index = 0; index < draw.count; ++index) {
                const uint32_t address = draw.indices + index * size;
                if (draw.index_type == 0) {
                    output[index] = reader.read8(address, 0) |
                                     (uint32_t{reader.read8(address + 1, 0)} << 8);
                } else if (draw.index_type == 4) {
                    output[index] = reader.read16(address, 0);
                } else if (draw.index_type == 1) {
                    output[index] = reader.read8(address, 0) |
                                     (uint32_t{reader.read8(address + 1, 0)} << 8) |
                                     (uint32_t{reader.read8(address + 2, 0)} << 16) |
                                     (uint32_t{reader.read8(address + 3, 0)} << 24);
                } else {
                    output[index] = reader.read32(address, 0);
                }
                output[index] += draw.offset;
            }
        };
        const auto bulk = bulk_vertices_
            ? read_gx2_bulk(mem_, draw.indices, uint64_t{draw.count} * size, bulk_indices_)
            : Gx2BulkView{};
        if (maximum && bulk && cache_vertices_ && mp10_fast_indices() &&
            draw.count >= 128 && draw.count <= 262144) {
            return index_cache_.get(draw.indices, draw.index_type, draw.offset, draw.count,
                                    bulk.bytes, *maximum, [&](auto& out) { decode(bulk, out); }, owner, minimum);
        }
        indices.resize(draw.count);
        if (bulk) decode(bulk, indices);
        else decode(mem_, indices);
        return finish();
    }

    template <typename Index = int>
    static std::vector<Index>
    triangle_indices(uint32_t mode, const std::vector<uint32_t>& source) {
        std::vector<Index> triangles;
        if (mode == 4) {
            triangles.reserve(source.size());
            for (uint32_t index : source) {
                triangles.push_back(static_cast<Index>(index));
            }
        } else if (mode == 6) {
            if (source.size() > 2) triangles.reserve((source.size() - 2) * 3);
            for (size_t i = 2; i < source.size(); ++i) {
                if ((i & 1u) == 0) {
                    append_triangle(triangles, source[i - 2], source[i - 1],
                                    source[i]);
                } else {
                    append_triangle(triangles, source[i - 1], source[i - 2],
                                    source[i]);
                }
            }
        } else if (mode == 0x13 || mode == 0x11) {
            // This GX2 rect path supplies four VertexID positions on the
            // native host; triangulate each four-vertex rectangle as a quad.
            for (size_t i = 0; i + 3 < source.size(); i += 4) {
                append_triangle(triangles, source[i], source[i + 1],
                                source[i + 2]);
                append_triangle(triangles, source[i], source[i + 2],
                                source[i + 3]);
            }
        } else {
            throw std::runtime_error("unsupported GX2 primitive mode " +
                                     std::to_string(mode));
        }
        return triangles;
    }

    static bool uses_constant_indexed_rect_shader(
        const LatteTranslation& translated) {
        return translated.vertex_inputs.empty() &&
               translated.vertex_glsl.find(
                   "R[0] = vec4(intBitsToFloat(gl_VertexIndex)") !=
                   std::string::npos &&
               translated.vertex_glsl.find(
                   "c[0 + int(AR.x)].x") != std::string::npos &&
               translated.vertex_glsl.find(
                   "c[4 + int(AR.x)].x") != std::string::npos;
    }

    static std::optional<std::vector<WiiUGpu::RectQuad>>
    expand_constant_rects(const std::vector<uint32_t>& indices,
                          std::span<const uint32_t> uniforms) {
        if (uniforms.size() < 256 * 4 || indices.size() < 3) {
            return std::nullopt;
        }
        std::vector<WiiUGpu::RectQuad> rects;
        rects.reserve(indices.size() / 3);
        const auto read_vector = [uniforms](uint32_t index) {
            std::array<uint32_t, 4> result{};
            std::copy_n(uniforms.begin() + index * 4, 4, result.begin());
            return result;
        };
        const auto generate = [](const auto& a, const auto& b,
                                 const auto& c, char variant) {
            std::array<uint32_t, 4> result{};
            for (size_t lane = 0; lane < result.size(); ++lane) {
                const float av = std::bit_cast<float>(a[lane]);
                const float bv = std::bit_cast<float>(b[lane]);
                const float cv = std::bit_cast<float>(c[lane]);
                float value{};
                if (variant == 'A') {
                    value = bv - (cv - av);
                } else if (variant == 'B') {
                    value = cv - (bv - av);
                } else {
                    value = cv + (bv - av);
                }
                result[lane] = std::bit_cast<uint32_t>(value);
            }
            return result;
        };
        for (size_t offset = 0; offset + 2 < indices.size(); offset += 3) {
            const auto i0 = indices[offset];
            const auto i1 = indices[offset + 1];
            const auto i2 = indices[offset + 2];
            if (std::max({i0, i1, i2}) >= 252) {
                return std::nullopt;
            }
            const std::array<uint32_t, 3> ids{i0, i1, i2};
            std::array<WiiUGpu::RectVertex, 3> input{};
            for (size_t vertex = 0; vertex < input.size(); ++vertex) {
                input[vertex].position = read_vector(ids[vertex]);
                input[vertex].varying = read_vector(ids[vertex] + 4);
            }
            const auto distance_squared = [](const auto& a, const auto& b) {
                const float dx = std::bit_cast<float>(a.position[0]) -
                                 std::bit_cast<float>(b.position[0]);
                const float dy = std::bit_cast<float>(a.position[1]) -
                                 std::bit_cast<float>(b.position[1]);
                return dx * dx + dy * dy;
            };
            const float d01 = distance_squared(input[0], input[1]);
            const float d02 = distance_squared(input[0], input[2]);
            const float d12 = distance_squared(input[1], input[2]);

            WiiUGpu::RectQuad rect{};
            if (d01 > d02 && d01 > d12) {
                rect = {input[2], input[1], input[0],
                        {generate(input[0].position, input[1].position,
                                  input[2].position, 'A'),
                         generate(input[0].varying, input[1].varying,
                                  input[2].varying, 'A')}};
            } else if (d02 > d01 && d02 > d12) {
                rect = {input[1], input[2], input[0],
                        {generate(input[0].position, input[1].position,
                                  input[2].position, 'B'),
                         generate(input[0].varying, input[1].varying,
                                  input[2].varying, 'B')}};
            } else {
                rect = {input[0], input[1], input[2],
                        {generate(input[0].position, input[1].position,
                                  input[2].position, 'C'),
                         generate(input[0].varying, input[1].varying,
                                  input[2].varying, 'C')}};
            }
            rects.push_back(rect);
        }
        return rects;
    }

    WiiUGpu::Texture& gpu_target(uint32_t descriptor,
                                 SDL_Texture* software_target) {
        const auto value = surface(descriptor);
        const auto key = target_key(value);
        if (const auto found = gpu_targets_.find(key);
            found != gpu_targets_.end()) {
            return found->second;
        }
        std::vector<uint8_t> pixels(static_cast<size_t>(value.width) *
                                    value.height * 4);
        if (!SDL_SetRenderTarget(renderer_, software_target)) {
            fail("SDL_SetRenderTarget");
        }
        SDL_Surface* snapshot = SDL_RenderReadPixels(renderer_, nullptr);
        if (snapshot == nullptr) {
            fail("SDL_RenderReadPixels");
        }
        SDL_Surface* rgba =
            SDL_ConvertSurface(snapshot, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(snapshot);
        if (rgba == nullptr) {
            fail("SDL_ConvertSurface");
        }
        if (rgba->w != static_cast<int>(value.width) ||
            rgba->h != static_cast<int>(value.height)) {
            SDL_DestroySurface(rgba);
            throw std::runtime_error("SDL GPU seed dimensions");
        }
        for (uint32_t row = 0; row < value.height; ++row) {
            std::memcpy(pixels.data() + static_cast<size_t>(row) *
                                            value.width * 4,
                        static_cast<const uint8_t*>(rgba->pixels) +
                            static_cast<size_t>(row) * rgba->pitch,
                        static_cast<size_t>(value.width) * 4);
        }
        SDL_DestroySurface(rgba);
        return gpu_targets_
            .emplace(key, gpu_->create_target(value.width, value.height, pixels))
            .first->second;
    }

    std::vector<uint8_t> decoded_pixels(const Surface& value) {
        if (!valid_gx2_texture_extent(value.width, value.height))
            throw std::invalid_argument("invalid GX2 decode dimensions");
        std::vector<uint8_t> pixels(
            static_cast<size_t>(value.width) * value.height * 4);
        const uint32_t format = value.format & 0x3Fu;
        std::span<const uint8_t> source;
        if (mp10_texture_fast_enabled() && value.width != 0 && value.height != 0 &&
            (format == 0x19 || format == 0x1A || bc_native_block_bytes(format) != 0)) {
            source = read_gx2_bulk(mem_, value.image, value.image_size,
                                   texture_scratch_).bytes;
        }
        switch (format) {
        case 0x01: decode_r8(value, pixels); break;
        case 0x07: decode_rg8(value, pixels); break;
        case 0x19:
        case 0x1A: decode_rgba8(value, pixels, source); break;
        case 0x0E: decode_r32_float(value, pixels); break;
        case 0x11: decode_r24_unorm_x8(value, pixels); break;
        case 0x10: decode_r16g16_float(value, pixels); break;
        case 0x16: decode_r11g11b10_float(value, pixels); break;
        case 0x31: decode_bc1(value, pixels, source); break;
        case 0x33: decode_bc3(value, pixels, source); break;
        case 0x34: decode_bc4(value, pixels, source); break;
        case 0x35: decode_bc5(value, pixels, source); break;
        default:
            if (value.format == 0x05) {
                decode_r16_unorm(value, pixels);
                break;
            }
            throw std::runtime_error(
                "unsupported sampled GX2 texture format " +
                std::to_string(value.format));
        }
        apply_component_map(value.component_map, pixels);
        return pixels;
    }

    WiiUGpu::Texture gpu_null_texture() {
        if (gpu_null_texture_.handle == nullptr) {
            constexpr std::array<uint8_t, 4> transparent{};
            gpu_null_texture_ = gpu_->create_texture(1, 1, transparent);
        }
        return gpu_null_texture_;
    }

    WiiUGpu::Texture sample_gpu_target(const TargetKey& key,
                                      WiiUGpu::Texture target,
                                      const TargetKey& output_key) {
        if (key != output_key) {
            return target;
        }
        // The same texture cannot be sampled and written in a render pass.
        auto snapshot = gpu_sample_copies_.find(key);
        if (snapshot == gpu_sample_copies_.end()) {
            snapshot = gpu_sample_copies_
                .emplace(key, gpu_->create_texture(target.width, target.height))
                .first;
        }
        gpu_->copy_texture(target, snapshot->second);
        return snapshot->second;
    }

    WiiUGpu::Texture sample_gpu_depth(const Surface& view, const TargetKey* attachment) {
        // R32_FLOAT can also be an ordinary color texture. The matching live
        // depth allocation, rather than its format alone, identifies a depth view.
        if (view.format != 0x80E && (view.format & 0x3Fu) != 0x11) {
            return {};
        }
        for (auto& [key, depth] : depth_targets_) {
            if (std::get<0>(key) != view.image || std::get<1>(key) != view.width ||
                std::get<2>(key) != view.height || std::get<7>(key) != view.pitch) {
                continue;
            }
            if (const auto clear = pending_depth_clears_.find(key);
                clear != pending_depth_clears_.end()) {
                depth.pending = merge_depth_clear(depth.pending, clear->second);
                pending_depth_clears_.erase(clear);
            }
            if (depth.pending.pending()) {
                gpu_->clear_depth(depth.texture, depth.pending);
                depth.pending = {};
                depth.snapshot_current = false;
            }
            auto result = depth.texture;
            const bool feedback = attachment != nullptr && key == *attachment;
            if (feedback) {
                if (depth.snapshot.handle == nullptr) {
                    depth.snapshot = gpu_->create_depth_target(view.width, view.height);
                }
                if (!depth.snapshot_current) {
                    gpu_->copy_texture(depth.texture, depth.snapshot);
                    depth.snapshot_current = true;
                }
                result = depth.snapshot;
            }
            result.component_map = view.component_map;
            if (NWII_CACHED_GETENV("NWIIU_GPU_DEPTH_TRACE") != nullptr) {
                static std::set<std::tuple<uint32_t, uint32_t, bool>> logged;
                if (logged.emplace(view.image, view.component_map, feedback).second) {
                    std::fprintf(stderr, "GPU-DEPTH-SAMPLE swap=%llu image=%08X view=%08X map=%08X snapshot=%d\n",
                                 static_cast<unsigned long long>(swap_count_),
                                 view.image, view.format, view.component_map, feedback);
                }
            }
            return result;
        }
        return {};
    }

    WiiUGpu::Texture gpu_sampled_texture(uint32_t descriptor,
                                        const TargetKey& output_key,
                                        const TargetKey* depth_attachment) {
        if (descriptor == 0) {
            return {};
        }
        const auto value = surface(descriptor);
        if (!valid_gx2_texture_extent(value.width, value.height)) {
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr)
                std::fprintf(stderr,
                             "GPU-INVALID-EXTENT descriptor=%08X image=%08X %ux%u format=%X\n",
                             descriptor, value.image, value.width, value.height, value.format);
            return gpu_null_texture();
        }
        const auto target_key_value = target_key(value);
        if (const auto target = gpu_targets_.find(target_key_value);
            target != gpu_targets_.end()) {
            if (NWII_CACHED_GETENV("NWIIU_GPU_SOURCE_TRACE") != nullptr) {
                const auto pixels = gpu_->download(target->second);
                std::fprintf(stderr,
                             "GPU-SOURCE target image=%08X first=%u,%u,%u,%u\n",
                             value.image, pixels[0], pixels[1], pixels[2],
                             pixels[3]);
            }
            return sample_gpu_target(target->first, target->second, output_key);
        }
        for (const auto& [candidate_key, candidate] : gpu_targets_) {
            if (std::get<0>(candidate_key) != value.image ||
                std::get<3>(candidate_key) != value.format ||
                std::get<4>(candidate_key) != value.image_size ||
                std::get<5>(candidate_key) != value.mode ||
                std::get<6>(candidate_key) != value.swizzle ||
                std::get<7>(candidate_key) != value.pitch) {
                continue;
            }
            // A GX2 texture view can describe the same backing image with
            // reduced logical dimensions while preserving its full pitch and
            // allocation size. Sample the live GPU target instead of stale
            // guest memory, retaining the dimensions of the backing image.
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "GPU-SOURCE-ALIAS image=%08X view=%ux%u backing=%ux%u\n",
                             value.image, value.width, value.height,
                             std::get<1>(candidate_key),
                             std::get<2>(candidate_key));
            }
            return sample_gpu_target(candidate_key, candidate, output_key);
        }
        if (const auto depth = sample_gpu_depth(value, depth_attachment);
            depth.handle != nullptr) {
            return depth;
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
            static uint32_t miss_logs = 0;
            if (miss_logs++ < 12) {
                std::fprintf(stderr,
                             "GPU-SOURCE-MISS image=%08X %ux%u size=%08X fmt=%08X pitch=%u mode=%u targets=",
                             value.image, value.width, value.height,
                             value.image_size, value.format, value.pitch,
                             value.mode);
                for (const auto& [key, target] : gpu_targets_) {
                    static_cast<void>(target);
                    if (std::get<0>(key) == value.image) {
                        std::fprintf(stderr, " %ux%u,size=%08X,fmt=%08X",
                                     std::get<1>(key), std::get<2>(key),
                                     std::get<4>(key), std::get<3>(key));
                    }
                }
                std::fputc('\n', stderr);
            }
        }
        if (value.image == 0) {
            return gpu_null_texture();
        }
        const auto key = texture_key(value);
        if (Gx2TextMask::supports(value.format, value.mode, value.component_map)) {
            auto& mask = text_masks_[key];
            const auto cached = gpu_textures_.find(key);
            if (cached != gpu_textures_.end() && mask.checked(swap_count_)) {
                return cached->second;
            }
            const uint64_t size = value.height
                ? uint64_t{value.height - 1} * value.pitch + value.width : 0;
            if (size && size <= value.image_size && value.pitch >= value.width) {
                const auto raw = read_gx2_bulk(mem_, value.image, size, text_scratch_);
                if (raw) {
                    if (cached != gpu_textures_.end() && mask.matches(raw.bytes)) {
                        mask.reuse(swap_count_);
                        return cached->second;
                    }
                    const auto pixels = Gx2TextMask::expand(
                        raw.bytes, value.width, value.height, value.pitch);
                    auto texture = cached;
                    if (texture == gpu_textures_.end()) {
                        texture = gpu_textures_.emplace(key, gpu_->create_texture(
                            value.width, value.height, pixels)).first;
                    } else {
                        gpu_->upload(texture->second, pixels);
                    }
                    mask.remember(swap_count_, raw.bytes);
                    return texture->second;
                }
            }
        }
        if (const auto found = gpu_textures_.find(key);
            found != gpu_textures_.end()) {
            if (NWII_CACHED_GETENV("NWIIU_GPU_SOURCE_TRACE") != nullptr) {
                std::fprintf(stderr, "GPU-SOURCE cached image=%08X\n",
                             value.image);
            }
            return found->second;
        }
        auto pixels = decoded_pixels(value);
        if (NWII_CACHED_GETENV("NWIIU_GPU_DEBUG_SAMPLE") != nullptr &&
            value.image == 0x1EB65000) {
            for (size_t offset = 0; offset < pixels.size(); offset += 4) {
                pixels[offset] = 255;
                pixels[offset + 1] = 0;
                pixels[offset + 2] = 0;
                pixels[offset + 3] = 255;
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_SOURCE_TRACE") != nullptr) {
            std::fprintf(stderr,
                         "GPU-SOURCE static image=%08X first=%u,%u,%u,%u\n",
                         value.image, pixels[0], pixels[1], pixels[2],
                         pixels[3]);
        }
        // Decoded BC1/BC3 and RGBA8 texels retain their original transfer
        // function. Convert sRGB at sample time, before filtering, never on alpha.
        const bool srgb = raster_state_enabled(NWII_CACHED_GETENV("NWIIU_TEX_SRGB")) &&
            (value.format == 0x431 || value.format == 0x433 || value.format == 0x41A);
        return gpu_textures_
            .emplace(key, gpu_->create_sampled_image(value.width, value.height,
                                                     std::move(pixels), srgb))
            .first->second;
    }
    void gpu_uniforms(
        std::vector<uint32_t>& values,
        std::span<const uint32_t> registers,
        std::span<const Gx2UniformBlockState> blocks,
        std::span<const LatteUniformBlockRef> refs,
        std::span<const uint32_t> fetch_blocks = {},
        const char* stage = "shader") {
        values.clear();
        values.reserve(registers.size() + std::max<size_t>(1, refs.size()) * 4 +
                       fetch_blocks.size() * kLatteFetchBlockVectors * 4 + kLatteTextureMapSlots + 4);
        values.assign(registers.begin(), registers.end());
        const auto append_fetch_blocks = [&] {
            for (const uint32_t block : fetch_blocks) {
                const size_t first = values.size();
                values.resize(first + kLatteFetchBlockVectors * 4);
                if (block < blocks.size() && blocks[block].valid) {
                    const uint32_t words = std::min<uint32_t>(
                        blocks[block].size / 4, kLatteFetchBlockVectors * 4);
                    // A big-endian read followed by Swap32 is a raw copy on
                    // the little-endian target. Preserve guest byte order.
                    if (words) mem_.read_bytes(blocks[block].address,
                        {reinterpret_cast<uint8_t*>(values.data() + first), words * 4u}, 0);
                }
            }
        };
        if (refs.empty()) {
            values.resize(values.size() + 4);
            append_fetch_blocks();
            return;
        }
        for (const auto ref : refs) {
            if (ref.block >= blocks.size() || !blocks[ref.block].valid ||
                blocks[ref.block].size < 16 ||
                ref.vector > (blocks[ref.block].size - 16) / 16) {
                throw std::runtime_error(
                    std::string{stage} + " GX2 uniform block=" +
                    std::to_string(ref.block) +
                    " vector=" + std::to_string(ref.vector) +
                    " valid=" + std::to_string(
                        ref.block < blocks.size() && blocks[ref.block].valid) +
                    " address=" + std::to_string(
                        ref.block < blocks.size() ? blocks[ref.block].address : 0) +
                    " bound_size=" + std::to_string(
                        ref.block < blocks.size() ? blocks[ref.block].size : 0));
            }
            const uint32_t address =
                blocks[ref.block].address + ref.vector * 16;
            for (uint32_t component = 0; component < 4; ++component) {
                values.push_back(SDL_Swap32(
                    mem_.read32(address + component * 4, 0)));
            }
        }
        append_fetch_blocks();
    }


    std::array<uint32_t, 2> fetch_divisors(uint32_t shader) {
        return {mem_.read32(shader + 0x18, 0),
                mem_.read32(shader + 0x1C, 0)};
    }

    static uint32_t alpha_compare(const Gx2State& state) {
        const auto& test = state.alpha_test;
        return test.valid && test.args[0] &&
               raster_state_enabled(NWII_CACHED_GETENV("NWIIU_RASTER_STATE"))
            ? test.args[1] & 7u : 7u;
    }

    LatteTranslation translate_shader(const Gx2State& state) {
        const auto words = [this](uint32_t address, uint32_t count) {
            std::vector<uint32_t> values(count);
            for (uint32_t i = 0; i < count; ++i) {
                values[i] = mem_.read32(address + i * 4, 0);
            }
            return values;
        };
        const auto bytes = [this](uint32_t descriptor, uint32_t size_offset,
                                  uint32_t data_offset) {
            const uint32_t size =
                mem_.read32(descriptor + size_offset, 0);
            const uint32_t data =
                mem_.read32(descriptor + data_offset, 0);
            std::vector<uint8_t> values(size);
            mem_.read_bytes(data, values, 0);
            return values;
        };
        const auto vs_regs = words(state.vertex_shader_address, 0xD0 / 4);
        const auto ps_regs = words(state.pixel_shader_address, 0xA4 / 4);
        const auto vs = bytes(state.vertex_shader_address, 0xD0, 0xD4);
        const auto ps = bytes(state.pixel_shader_address, 0xA4, 0xA8);
        const auto fs = bytes(state.fetch_shader_address, 0x08, 0x0C);
        return translate_latte(
            {vs_regs, vs, ps_regs, ps, fs, !state.clip_half_z,
             fetch_divisors(state.fetch_shader_address),
             raster_state_enabled(NWII_CACHED_GETENV("NWIIU_RASTER_STATE")),
             alpha_compare(state)});
    }

    // shader objects are re-loaded at recycled guest addresses
    // (Color Splash text/effect shaders), so the translation and pipeline
    // caches must be keyed by program content, not only by address.
    uint64_t shader_content_hash(const Gx2State& state) {
        uint64_t h = 1469598103934665603ull;
        const auto mix = [&h](uint32_t v) {
            h ^= v;
            h *= 1099511628211ull;
        };
        const auto program = [&](uint32_t descriptor, uint32_t size_offset,
                                 uint32_t data_offset, uint32_t regs_bytes) {
            const uint32_t size =
                mem_.read32(descriptor + size_offset, 0);
            const uint32_t data =
                mem_.read32(descriptor + data_offset, 0);
            const uint32_t bytes = std::min(size & ~3u, 0x10000u);
            const auto view = mem_.contiguous_read(data, bytes);
            if (!view.empty()) {
                // Verify the complete hashed range on every draw, including
                // in-place writes to an existing descriptor between draws.
                const auto regs = mem_.contiguous_read(descriptor, regs_bytes);
                const auto incoming = h;
                auto& entry = shader_words_[(descriptor >> 4) % shader_words_.size()];
                if (entry.matches(incoming, size, regs, view)) {
                    h = entry.result;
                    return;
                }
                const auto words = [&](std::span<const uint8_t> span) {
                    const Gx2BulkView bulk{span, 0};
                    for (uint32_t i = 0; i < span.size(); i += 4)
                        mix(bulk.read32(i, 0));
                };
                words(regs);
                mix(size);
                words(view);
                entry.set(incoming, size, regs, view, h);
                return;
            }
            for (uint32_t i = 0; i < regs_bytes / 4; ++i) {
                mix(mem_.read32(descriptor + i * 4, 0));
            }
            mix(size);
            for (uint32_t i = 0; i + 4 <= size && i < 0x10000; i += 4) {
                mix(mem_.read32(data + i, 0));
            }
        };
        program(state.vertex_shader_address, 0xD0, 0xD4, 0xD0);
        program(state.pixel_shader_address, 0xA4, 0xA8, 0xA4);
        program(state.fetch_shader_address, 0x08, 0x0C, 0);
        for (const auto divisor : fetch_divisors(state.fetch_shader_address)) {
            mix(divisor);
        }
        mix(state.clip_half_z);
        mix(alpha_compare(state));
        return h;
    }

    const LatteTranslation& cached_shader(const Gx2State& state) {
        const uint64_t content = shader_content_hash(state);
        current_shader_hash_ = content;
        const auto key = std::tuple{
            state.vertex_shader_address, state.pixel_shader_address,
            state.fetch_shader_address, content};
        if (const auto found = shader_translations_.find(key);
            found != shader_translations_.end()) {
            return found->second;
        }
        if (shader_translations_.size() >= 512) {
            uncached_shader_ = translate_shader(state);
            return uncached_shader_;
        }
        return shader_translations_
            .emplace(key, translate_shader(state))
            .first->second;
    }

    static std::pair<SDL_GPUVertexElementFormat, uint32_t>
    gpu_vertex_format(uint32_t format) {
        switch (format) {
        case 13:
        case 14: return {SDL_GPU_VERTEXELEMENTFORMAT_FLOAT, 1};
        case 29:
        case 30: return {SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 2};
        case 47:
        case 48: return {SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 3};
        case 34:
        case 35: return {SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 4};
        default:
            throw std::runtime_error("unsupported GPU vertex format " +
                                     std::to_string(format));
        }
    }

    bool gpu_draw(const Gx2State& state, SDL_Texture* software_target) {
        const uint32_t instances = state.last_draw.instances;
        if (instances == 0) {
            return true;
        }
        const auto fallback = [&](std::string_view reason,
                                  uint32_t input_buffer = UINT32_MAX) {
            if (NWII_CACHED_GETENV("NWIIU_GPU_FALLBACK_TRACE") != nullptr) {
                static uint32_t reports = 0;
                if (reports++ < 128) {
                    std::fprintf(
                        stderr,
                        "GPU-FALLBACK-REASON draw#%llu reason=%.*s "
                        "vs=%08X ps=%08X fs=%08X mode=%u count=%u "
                        "input=%u source=%u/%08X+%u/%u attr0=%u/%08X+%u/%u\n",
                        static_cast<unsigned long long>(state.draw_count),
                        static_cast<int>(reason.size()), reason.data(),
                        state.vertex_shader_address,
                        state.pixel_shader_address,
                        state.fetch_shader_address, state.last_draw.mode,
                        state.last_draw.count, input_buffer,
                        input_buffer < state.attribute_buffers.size()
                            ? state.attribute_buffers[input_buffer].valid
                            : 0,
                        input_buffer < state.attribute_buffers.size()
                            ? state.attribute_buffers[input_buffer].address
                            : 0,
                        input_buffer < state.attribute_buffers.size()
                            ? state.attribute_buffers[input_buffer].size
                            : 0,
                        input_buffer < state.attribute_buffers.size()
                            ? state.attribute_buffers[input_buffer].stride
                            : 0,
                        state.attribute_buffers[0].valid,
                        state.attribute_buffers[0].address,
                        state.attribute_buffers[0].size,
                        state.attribute_buffers[0].stride);
                }
            }
            return false;
        };
        if (state.vertex_shader_address == 0 ||
            state.pixel_shader_address == 0 ||
            state.fetch_shader_address == 0) {
            return fallback("missing-shader-address");
        }
        if (const char* skip = NWII_CACHED_GETENV("NWIIU_GPU_SKIP_SHADER");
            skip != nullptr) {
            const uint32_t address =
                static_cast<uint32_t>(std::strtoul(skip, nullptr, 16));
            if (state.vertex_shader_address == address ||
                state.pixel_shader_address == address) {
                return fallback("shader-disabled-by-environment");
            }
        }
        const LatteTranslation* translated_ptr{};
        try {
            translated_ptr = &cached_shader(state);
        } catch (const std::exception& error) {
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
                state.draw_count <= 40) {
                std::fprintf(stderr, "GPU-FALLBACK draw#%llu %s\n",
                             static_cast<unsigned long long>(state.draw_count),
                             error.what());
                const uint32_t address = state.vertex_shader_address;
                const uint32_t size = mem_.read32(address + 0xD0, 0);
                const uint32_t data = mem_.read32(address + 0xD4, 0);
                std::fprintf(stderr,
                             "GPU-VS-DATA shader=%08X size=%08X data=%08X bytes=",
                             address, size, data);
                for (uint32_t i = 0; i < 16 && i < size; ++i) {
                    std::fprintf(stderr, "%02X",
                                 mem_.read8(data + i, 0));
                }
                std::fputc('\n', stderr);
                static bool shader_dumped = false;
                if (!shader_dumped) {
                    shader_dumped = true;
                    std::vector<uint8_t> bytes(size);
                    mem_.read_bytes(data, bytes, 0);
                    std::ofstream dump("/tmp/colorsplash-vs.bin",
                                       std::ios::binary);
                    dump.write(reinterpret_cast<const char*>(bytes.data()),
                               static_cast<std::streamsize>(bytes.size()));
                }
            }
            return fallback(error.what());
        }
        const LatteTranslation& translated = *translated_ptr;
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            state.draw_count <= 40) {
            std::fprintf(
                stderr,
                "GPU-DRAW draw#%llu vs=%08X ps=%08X fs=%08X inputs=%zu "
                "samplers=%zu\n",
                static_cast<unsigned long long>(state.draw_count),
                state.vertex_shader_address, state.pixel_shader_address,
                state.fetch_shader_address, translated.vertex_inputs.size(),
                translated.ps_sampler_slots.size());
        }

        uint32_t min_index{}, max_index{};
        Mp10IndexOwner index_owner;
        const auto& source_indices = draw_indices(state.last_draw, &max_index,
            state.last_draw.mode == 4 ? &index_owner : nullptr, &min_index);
        auto& streams = draw_scratch_.streams;
        streams.clear();
        streams.reserve(translated.vertex_inputs.size());
        if (bulk_vertices_) {
            vertex_cache_.begin_draw();
        }
        // Only cached triangle lists use the GPU indices verbatim. All
        // attributes sharing a slot use the same comparison. Reject mixed
        // rates and unusual offsets. Allow a final fetch to cross a
        // record boundary by checking an extra 16 bytes (one float4).
        bool bounded = index_owner && !NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE");
        if (bounded) {
            for (const auto& input : translated.vertex_inputs) {
                if (input.buffer >= state.attribute_buffers.size() || input.instance_divisor ||
                    input.offset > state.attribute_buffers[input.buffer].stride) {
                    bounded = false;
                    break;
                }
            }
        }
        for (const auto& input : translated.vertex_inputs) {
            if (input.buffer >= state.attribute_buffers.size()) {
                return fallback("vertex-input-buffer-index-out-of-range");
            }
            const auto& source = state.attribute_buffers[input.buffer];
            if (!source.valid) {
                return fallback("vertex-input-buffer-invalid", input.buffer);
            }
            // 15 = 16_16 and 31 = 16_16_16_16 (integer, norm/scaled per
            // num_format; Color Splash UI quads), expanded to float4 below.
            // Latte vertex fetch uses the same packing for the two
            // 10:10:10:2 formats: X in the low bits and W in the high bits.
            const bool packed_10_10_10_2 = input.data_format == 25 ||
                                          input.data_format == 27;
            const bool half_float = input.data_format == 32 ||
                                    input.data_format == 16;
            const bool short_integer = input.data_format == 15 ||
                                       input.data_format == 31;
            const bool narrow = packed_10_10_10_2 || half_float ||
                                short_integer || input.data_format == 26 ||
                                input.data_format == 7;
            const uint32_t narrow_n =
                (input.data_format == 16 || input.data_format == 7 ||
                 input.data_format == 15)
                    ? 2u
                    : 4u;
            const auto [format, components] =
                narrow ? std::pair{SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 4u}
                       : gpu_vertex_format(input.data_format);
            const bool per_instance = input.instance_divisor != 0;
            const uint32_t available = source.stride != 0
                ? source.size / source.stride : 0;
            const uint32_t raw_bytes = !narrow ? components * 4
                : packed_10_10_10_2 ? 4
                : narrow_n * ((half_float || short_integer) ? 2 : 1);
            if (source.stride == 0 &&
                (per_instance ? instances - 1 : max_index) >= 1000000) {
                return fallback("constant-attribute-index-too-large", input.buffer);
            }
            // SDL advances instance buffers once per instance. For a guest
            // divisor > 1, repeat each decoded source record as needed.
            const uint32_t vertices = per_instance ? instances
                : source.stride == 0 ? max_index + 1 : available;
            const uint64_t last_record = vertices == 0 ? 0
                : per_instance ? (vertices - 1) / input.instance_divisor : vertices - 1;
            const uint64_t end = last_record * source.stride + input.offset + raw_bytes;
            if (per_instance && end > source.size) {
                return fallback("instance-attribute-buffer-too-short", input.buffer);
            }
            const auto attribute_address = [&](uint32_t index) {
                const uint32_t record = per_instance
                    ? index / input.instance_divisor : index;
                return source.address + record * source.stride + input.offset;
            };
            WiiUGpu::VertexStream stream{
                input.semantic, format, components * 4, {}, per_instance};
            if (vertices > UINT32_MAX / stream.pitch) {
                return fallback("attribute-buffer-too-large", input.buffer);
            }
            const auto bulk = bulk_vertices_ && vertices != 0 && end <= source.size
                ? vertex_cache_.prepare(mem_, input.buffer, source.address, source.size, cache_vertices_,
                    bounded ? gx2_vertex_window(source.size, source.stride, min_index, max_index, 16)
                            : Gx2VertexWindow{})
                : Gx2BulkView{};
            const Gx2VertexCache::Layout layout{
                source.stride, input.offset, input.data_format, input.endian,
                input.num_format, input.is_signed, input.instance_divisor, vertices};
            if (bulk && cache_vertices_) {
                stream.cached = vertex_cache_.find(input.buffer, layout);
                if (stream.cached) {
                    streams.push_back(std::move(stream));
                    continue;
                }
            }
            stream.data.resize(static_cast<size_t>(vertices) *
                               stream.pitch);
            const auto decode = [&](const auto& reader) {
                if (narrow) {
                    // 16_16_16_16_FLOAT (32) and 8_8_8_8 (26) attributes,
                    // expanded to float4 on the CPU.
                    const auto half_to_float = [](uint16_t h) {
                        const uint32_t sign = (h >> 15) & 1u;
                        uint32_t exponent = (h >> 10) & 0x1Fu;
                        uint32_t mantissa = h & 0x3FFu;
                        float value;
                        if (exponent == 0) {
                            value = std::ldexp(static_cast<float>(mantissa),
                                               -24);
                        } else if (exponent == 31) {
                            value = mantissa ? std::numeric_limits<float>::quiet_NaN()
                                             : std::numeric_limits<float>::infinity();
                        } else {
                            value = std::ldexp(
                                static_cast<float>(mantissa | 0x400u),
                                static_cast<int>(exponent) - 25);
                        }
                        return sign ? -value : value;
                    };
                    for (uint32_t vertex = 0; vertex < vertices; ++vertex) {
                        const uint32_t base = attribute_address(vertex);
                        for (uint32_t component = 0; component < 4; ++component) {
                            float value = component == 3 ? 1.0f : 0.0f;
                            if (component >= narrow_n) {
                            } else if (packed_10_10_10_2) {
                                const uint32_t packed = decode_latte_vertex_word(
                                    reader.read32(base, 0), input.endian);
                                const uint32_t bits = component == 3 ? 2u : 10u;
                                const uint32_t shift = component * 10u;
                                const uint32_t mask = (1u << bits) - 1u;
                                const uint32_t raw = (packed >> shift) & mask;
                                const int32_t signed_value =
                                    static_cast<int32_t>(raw ^ (1u << (bits - 1))) -
                                    static_cast<int32_t>(1u << (bits - 1));
                                value = input.is_signed
                                    ? (input.num_format == 0
                                           ? std::max(-1.0f, static_cast<float>(signed_value) /
                                                                 static_cast<float>((1u << (bits - 1)) - 1u))
                                           : static_cast<float>(signed_value))
                                    : (input.num_format == 0
                                           ? static_cast<float>(raw) / static_cast<float>(mask)
                                           : static_cast<float>(raw));
                            } else if (half_float) {
                                value = half_to_float(
                                    reader.read16(base + component * 2, 0));
                            } else if (short_integer) {
                                const uint16_t raw =
                                    reader.read16(base + component * 2, 0);
                                if (input.num_format == 0) {
                                    value = input.is_signed
                                                ? std::max(-1.0f,
                                                           static_cast<int16_t>(raw) / 32767.0f)
                                                : raw / 65535.0f;
                                } else {
                                    value = input.is_signed
                                                ? static_cast<float>(static_cast<int16_t>(raw))
                                                : static_cast<float>(raw);
                                }
                            } else {
                                const uint8_t b =
                                    reader.read8(base + component, 0);
                                value = input.num_format == 0
                                            ? (input.is_signed
                                                   ? std::max(-1.0f,
                                                              static_cast<int8_t>(b) / 127.0f)
                                                   : b / 255.0f)
                                            : (input.is_signed
                                                   ? static_cast<float>(static_cast<int8_t>(b))
                                                   : static_cast<float>(b));
                            }
                            std::memcpy(stream.data.data() +
                                            static_cast<size_t>(vertex) * stream.pitch +
                                            component * 4,
                                        &value, 4);
                        }
                    }
                    return;
                }
                for (uint32_t vertex = 0; vertex < vertices; ++vertex) {
                    const uint32_t base = attribute_address(vertex);
                    for (uint32_t component = 0; component < components;
                         ++component) {
                        const uint32_t value = decode_latte_vertex_word(
                            reader.read32(
                                base + component * 4,
                                0),
                            input.endian);
                        std::memcpy(stream.data.data() +
                                        static_cast<size_t>(vertex) * stream.pitch +
                                        component * 4,
                                    &value, 4);
                    }
                }
            };
            if (bulk) {
                decode(bulk);
                if (cache_vertices_) {
                    stream.cached = vertex_cache_.remember(input.buffer, layout, stream.data);
                }
            } else {
                decode(mem_);
            }
            streams.push_back(std::move(stream));
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE") != nullptr &&
            state.draw_count <= 20) {
            for (size_t stream_index = 0; stream_index < streams.size();
                 ++stream_index) {
                const auto& stream = streams[stream_index];
                const size_t vertices =
                    std::min<size_t>(4, stream.bytes().size() / stream.pitch);
                for (size_t vertex = 0; vertex < vertices; ++vertex) {
                    std::fprintf(stderr, "GPU-VERT draw#%llu s=%zu v=%zu",
                                 static_cast<unsigned long long>(
                                     state.draw_count),
                                 stream_index, vertex);
                    for (uint32_t component = 0;
                         component < stream.pitch / 4; ++component) {
                        float value{};
                        std::memcpy(&value,
                                    stream.bytes().data() +
                                        vertex * stream.pitch + component * 4,
                                    sizeof(value));
                        std::fprintf(stderr, " %g", value);
                    }
                    std::fputc('\n', stderr);
                }
            }
        }

        // A triangle list is already in the GPU's unsigned index format.
        std::vector<uint32_t> expanded;
        if (state.last_draw.mode != 4) {
            expanded = triangle_indices<uint32_t>(state.last_draw.mode, source_indices);
        }
        const auto& indices = state.last_draw.mode == 4 ? source_indices : expanded;
        const auto output_key = target_key(surface(state.color_buffers[0].args[0]));
        const bool raster_on = raster_state_enabled(NWII_CACHED_GETENV("NWIIU_RASTER_STATE"));
        const auto depth_surface = raster_on && state.depth_buffer_address != 0
            ? surface(state.depth_buffer_address) : Surface{};
        const bool depth_bound = depth_surface.image != 0 &&
                                 depth_surface.width != 0 && depth_surface.height != 0;
        WiiUGpu::Raster raster;
        if (raster_on) {
            raster.state = decode_raster_state(state.depth_stencil.args,
                state.stencil_mask.args, state.polygon_control.args,
                state.cb_target_mask, depth_bound);
        }
        const auto depth_key = target_key(depth_surface);
        const auto* depth_attachment = raster.state.has_depth ? &depth_key : nullptr;
        auto& vertex_sampled = draw_scratch_.vertex_textures;
        vertex_sampled.clear();
        vertex_sampled.reserve(translated.vs_sampler_slots.size());
        for (const uint32_t slot : translated.vs_sampler_slots) {
            if (slot >= state.vertex_texture_addresses.size()) {
                return fallback("vertex-sampler-slot-out-of-range");
            }
            if (state.vertex_texture_addresses[slot] == 0) {
                // Preserve the binding for shaders that reference an unbound
                // guest texture. Vulkan requires a valid sampled descriptor.
                vertex_sampled.push_back(gpu_null_texture());
                continue;
            }
            try {
                vertex_sampled.push_back(gpu_sampled_texture(
                    state.vertex_texture_addresses[slot], output_key, depth_attachment));
            } catch (const std::exception& error) {
                if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                    std::fprintf(stderr,
                                 "GPU-FALLBACK draw#%llu VS slot=%u %s\n",
                                 static_cast<unsigned long long>(state.draw_count),
                                 slot, error.what());
                }
                return fallback(error.what());
            }
        }
        auto& sampled = draw_scratch_.textures;
        sampled.clear();
        sampled.reserve(translated.ps_sampler_slots.size());
        for (const uint32_t slot : translated.ps_sampler_slots) {
            if (slot >= state.pixel_texture_addresses.size() ||
                state.pixel_texture_addresses[slot] == 0) {
                return fallback("pixel-sampler-address-missing");
            }
            try {
                sampled.push_back(gpu_sampled_texture(
                    state.pixel_texture_addresses[slot], output_key, depth_attachment));
                // Samplers belong to slots, not image cache entries. Only
                // change the per-draw copy, even for a shared texture.
                if (slot < state.pixel_sampler_addresses.size() &&
                    state.pixel_sampler_addresses[slot] && !sampled.back().depth) {
                    sampled.back().sampler = gpu_->pixel_sampler(state.pixel_sampler_word0[slot]);
                }
            } catch (const std::exception& error) {
                if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                    const auto value =
                        surface(state.pixel_texture_addresses[slot]);
                    std::fprintf(
                        stderr,
                        "GPU-FALLBACK draw#%llu slot=%u descriptor=%08X "
                        "image=%08X %ux%u pitch=%u size=%u fmt=%X mode=%u %s\n",
                        static_cast<unsigned long long>(state.draw_count),
                        slot, state.pixel_texture_addresses[slot], value.image,
                        value.width, value.height, value.pitch, value.image_size,
                        value.format, value.mode, error.what());
                }
                return fallback(error.what());
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE") != nullptr &&
            state.draw_count >= 15 && state.draw_count <= 19) {
            for (size_t index = 0; index < sampled.size(); ++index) {
                const auto pixels = gpu_->download(sampled[index]);
                uint8_t max_rgb = 0;
                uint8_t max_alpha = 0;
                size_t colored = 0;
                uint64_t rgb_sum = 0;
                for (size_t offset = 0; offset < pixels.size(); offset += 4) {
                    const auto rgb = std::max(
                        pixels[offset],
                        std::max(pixels[offset + 1], pixels[offset + 2]));
                    max_rgb = std::max(max_rgb, rgb);
                    max_alpha = std::max(max_alpha, pixels[offset + 3]);
                    colored += rgb != 0;
                    rgb_sum += rgb;
                }
                const auto slot = translated.ps_sampler_slots[index];
                const auto descriptor = state.pixel_texture_addresses[slot];
                const auto value = surface(descriptor);
                std::fprintf(
                    stderr,
                    "GPU-SAMPLE draw#%llu index=%zu slot=%u descriptor=%08X "
                    "image=%08X %ux%u rgb=%u alpha=%u colored=%zu mean=%llu "
                    "first=%u,%u,%u,%u\n",
                    static_cast<unsigned long long>(state.draw_count), index,
                    slot, descriptor, value.image, sampled[index].width,
                    sampled[index].height, max_rgb, max_alpha, colored,
                    static_cast<unsigned long long>(
                        rgb_sum / (pixels.size() / 4)),
                    pixels[0], pixels[1], pixels[2], pixels[3]);
            }
        }
        auto& vertex_uniforms = draw_scratch_.vertex;
        auto& pixel_uniforms = draw_scratch_.fragment;
        try {
            gpu_uniforms(vertex_uniforms, state.vertex_uniform_registers,
                             state.vertex_uniform_blocks,
                             translated.vertex_uniform_blocks,
                             translated.vertex_fetch_blocks, "vertex");
            gpu_uniforms(pixel_uniforms, state.pixel_uniform_registers,
                             state.pixel_uniform_blocks,
                             translated.fragment_uniform_blocks,
                             translated.fragment_fetch_blocks, "pixel");
        } catch (const std::exception& error) {
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                std::fprintf(stderr, "GPU-FALLBACK draw#%llu %s\n",
                             static_cast<unsigned long long>(state.draw_count),
                             error.what());
            }
            return fallback(error.what());
        }
        if (raster_on) {
            const auto append_maps = [](auto& uniforms, const auto& slots, const auto& textures) {
                const size_t first = uniforms.size();
                uniforms.resize(first + kLatteTextureMapSlots, kLatteIdentityTextureMap);
                for (size_t index = 0; index < slots.size(); ++index) {
                    uniforms[first + slots[index]] = textures[index].component_map;
                }
            };
            append_maps(vertex_uniforms, translated.vs_sampler_slots, vertex_sampled);
            append_maps(pixel_uniforms, translated.ps_sampler_slots, sampled);
            if (alpha_compare(state) < 7) {
                // Match PsRegs std140 layout after texture swizzles.
                pixel_uniforms.insert(pixel_uniforms.end(), {state.alpha_test.args[2], 0, 0, 0});
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE") != nullptr &&
            state.draw_count >= (NWII_CACHED_GETENV("NWIIU_DIAG_LO") ? std::strtoull(NWII_CACHED_GETENV("NWIIU_DIAG_LO"), nullptr, 10) : 265ull) &&
            state.draw_count <= (NWII_CACHED_GETENV("NWIIU_DIAG_HI") ? std::strtoull(NWII_CACHED_GETENV("NWIIU_DIAG_HI"), nullptr, 10) : 270ull)) {
            std::fprintf(stderr,
                         "GPU-DIAG draw#%llu indexed=%u mode=%u count=%u "
                         "index_type=%u index_addr=%08X offset=%u "
                         "vs_regs=%zu vs_uniforms=%zu vs_blocks:",
                         static_cast<unsigned long long>(state.draw_count),
                         state.last_draw.indexed, state.last_draw.mode,
                         state.last_draw.count, state.last_draw.index_type,
                         state.last_draw.indices, state.last_draw.offset,
                         state.vertex_uniform_registers.size(),
                         vertex_uniforms.size());
            for (size_t block = 0;
                 block < state.vertex_uniform_blocks.size(); ++block) {
                const auto& value = state.vertex_uniform_blocks[block];
                if (value.valid) {
                    std::fprintf(stderr, " [%zu]=%08X+%u", block,
                                 value.address, value.size);
                }
            }
            std::fputc('\n', stderr);
            std::fprintf(stderr, "GPU-DIAG-INDICES draw#%llu",
                         static_cast<unsigned long long>(state.draw_count));
            for (const uint32_t index : source_indices) {
                std::fprintf(stderr, " %u", index);
            }
            std::fputc('\n', stderr);
            for (size_t vector = 0; vector < 16 &&
                                    vector * 4 + 3 < vertex_uniforms.size();
                 ++vector) {
                std::fprintf(stderr, "GPU-DIAG-VS-C draw#%llu c[%zu]=",
                             static_cast<unsigned long long>(state.draw_count),
                             vector);
                for (size_t component = 0; component < 4; ++component) {
                    std::fprintf(stderr, "%s%.8g", component ? "," : "",
                                 as_float(vertex_uniforms[vector * 4 +
                                                         component]));
                }
                std::fputc('\n', stderr);
            }
            for (size_t buffer = 0;
                 buffer < state.attribute_buffers.size(); ++buffer) {
                const auto& attribute = state.attribute_buffers[buffer];
                if (!attribute.valid) {
                    continue;
                }
                std::fprintf(stderr,
                             "GPU-DIAG-ATTR draw#%llu buffer=%zu addr=%08X "
                             "size=%u stride=%u first=",
                             static_cast<unsigned long long>(state.draw_count),
                             buffer, attribute.address, attribute.size,
                             attribute.stride);
                const uint32_t words = std::min<uint32_t>(
                    8, attribute.stride / sizeof(uint32_t));
                for (uint32_t vertex = 0; vertex < 3; ++vertex) {
                    if (vertex * attribute.stride >= attribute.size) {
                        break;
                    }
                    std::fprintf(stderr, " {v%u", vertex);
                    for (uint32_t word = 0; word < words; ++word) {
                        std::fprintf(stderr, " %08X",
                                     mem_.read32(
                                         attribute.address +
                                             vertex * attribute.stride +
                                             word * sizeof(uint32_t),
                                         0));
                    }
                    std::fputc('}', stderr);
                }
                std::fputc('\n', stderr);
            }
            for (const uint32_t slot : translated.ps_sampler_slots) {
                if (slot >= state.pixel_texture_addresses.size()) {
                    continue;
                }
                const uint32_t descriptor =
                    state.pixel_texture_addresses[slot];
                const auto texture = surface(descriptor);
                std::fprintf(
                    stderr,
                    "GPU-DIAG-TEX draw#%llu slot=%u descriptor=%08X "
                    "image=%08X %ux%u fmt=%08X pitch=%u size=%08X "
                    "mode=%u swizzle=%08X component=%08X\n",
                    static_cast<unsigned long long>(state.draw_count), slot,
                    descriptor, texture.image, texture.width, texture.height,
                    texture.format, texture.pitch, texture.image_size,
                    texture.mode, texture.swizzle, texture.component_map);
            }
            std::fprintf(stderr, "GPU-DIAG-VIEW draw#%llu viewport=",
                         static_cast<unsigned long long>(state.draw_count));
            for (const uint32_t value : state.viewport.args) {
                std::fprintf(stderr, " %08X", value);
            }
            std::fprintf(stderr, " scissor=");
            for (const uint32_t value : state.scissor.args) {
                std::fprintf(stderr, " %08X", value);
            }
            std::fputc('\n', stderr);
        }
        auto& output =
            gpu_target(state.color_buffers[0].args[0], software_target);
        if (const auto clear = pending_clears_.find(software_target);
            clear != pending_clears_.end()) {
            gpu_->clear(output, clear->second);
            pending_clears_.erase(clear);
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_SOURCE_TRACE") != nullptr &&
            state.draw_count >= 15 && state.draw_count <= 17) {
            std::fprintf(stderr, "GPU-BIND draw#%llu output=%p",
                         static_cast<unsigned long long>(state.draw_count),
                         static_cast<void*>(output.handle));
            for (const auto texture : sampled) {
                std::fprintf(stderr, " sampled=%p",
                             static_cast<void*>(texture.handle));
            }
            std::fputc('\n', stderr);
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            state.draw_count >= 3 && state.draw_count <= 8) {
            for (size_t index = 0; index < sampled.size(); ++index) {
                const auto pixels = gpu_->download(sampled[index]);
                uint8_t max_rgb = 0;
                size_t visible = 0;
                for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
                    const uint8_t rgb = std::max(
                        pixels[i], std::max(pixels[i + 1], pixels[i + 2]));
                    max_rgb = std::max(max_rgb, rgb);
                    visible += rgb != 0;
                }
                const uint32_t slot = translated.ps_sampler_slots[index];
                const auto value =
                    surface(state.pixel_texture_addresses[slot]);
                std::fprintf(stderr,
                             "GPU-INPUT draw#%llu slot=%u image=%08X %ux%u rgb=%u visible=%zu first=%u,%u,%u,%u\n",
                             static_cast<unsigned long long>(state.draw_count),
                             slot, value.image, sampled[index].width,
                             sampled[index].height, max_rgb, visible,
                             pixels[0], pixels[1], pixels[2], pixels[3]);
            }
            std::fprintf(stderr, "GPU-VREGS draw#%llu",
                         static_cast<unsigned long long>(state.draw_count));
            for (size_t i = 0;
                 i < 16 && i < state.vertex_uniform_registers.size(); ++i) {
                std::fprintf(stderr, " %08X",
                             state.vertex_uniform_registers[i]);
            }
            std::fputc('\n', stderr);
        }
        // blend config for the pipeline key (bit31 = blending
        // enabled, bits 0..29 = CB_BLEND0_CONTROL). NWIIU_BLEND=0 restores the
        // old always-opaque behaviour for A/B tests.
        static const bool blend_enabled_by_env = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_BLEND");
            return v == nullptr || v[0] != '0';
        }();
        const uint32_t blend_word =
            blend_enabled_by_env && ((state.cb_color_control >> 8) & 1u) != 0
                ? (0x80000000u | (state.cb_blend0_control & 0x3FFFFFFFu))
                : uint32_t{0};
        if (NWII_CACHED_GETENV("NWIIU_BLEND_TRACE") != nullptr) {
            static std::set<uint64_t> seen;
            const uint64_t k = (static_cast<uint64_t>(blend_word) << 32) |
                               state.cb_color_control;
            if (seen.insert(k).second && seen.size() < 64) {
                std::fprintf(stderr,
                             "BLEND-TRACE draw#%llu mode=%u word=%08X blend0=%08X cc=%08X tm=%08X\n",
                             static_cast<unsigned long long>(state.draw_count),
                             state.last_draw.mode, blend_word,
                             state.cb_blend0_control, state.cb_color_control,
                             state.cb_target_mask);
            }
        }
        if (const char* fd = NWII_CACHED_GETENV("NWIIU_FRAG_DUMP");
            fd != nullptr && state.last_draw.mode == std::strtoul(fd, nullptr, 0)) {
            // NWIIU_FRAG_DUMP=<primitive mode> prints the translated GLSL once.
            for (uint32_t blk = 0; blk < state.pixel_uniform_blocks.size(); ++blk)
                if (state.pixel_uniform_blocks[blk].valid && blk == 9) dbg_ub_addr_ = state.pixel_uniform_blocks[blk].address;
            {
                static int ub_dumps = 0;
                if (ub_dumps++ < 3)
                    for (uint32_t blk = 0; blk < state.pixel_uniform_blocks.size(); ++blk)
                        if (state.pixel_uniform_blocks[blk].valid)
                            std::fprintf(stderr, "PS-UBLK draw#%llu blk=%u addr=%08X size=%u\n",
                                         static_cast<unsigned long long>(state.draw_count), blk,
                                         state.pixel_uniform_blocks[blk].address, state.pixel_uniform_blocks[blk].size);
                    if (ub_dumps == 1 && state.pixel_uniform_blocks[9].valid) {
                        std::fprintf(stderr, "PS-UB9 rows:");
                        for (uint32_t i = 0; i < 24; ++i)
                            std::fprintf(stderr, "%s%g", (i % 4) ? " " : " |", std::bit_cast<float>(mem_.read32(state.pixel_uniform_blocks[9].address + i * 4, 0)));
                        std::fputc('\n', stderr);
                    }
            }
            static int pu_dumps = 0;
            if (pu_dumps++ < 12) {
                std::fprintf(stderr, "PS-B draw#%llu size=%zu b:",
                             static_cast<unsigned long long>(state.draw_count),
                             pixel_uniforms.size());
                for (size_t i = 256 * 4; i < 256 * 4 + 12 && i < pixel_uniforms.size(); ++i)
                    std::fprintf(stderr, " %g", std::bit_cast<float>(pixel_uniforms[i]));
                std::fputc('\n', stderr);
            }
            static bool done = false;
            if (!done) {
                done = true;
                std::fprintf(stderr, "FRAG-DUMP draw#%llu\n---VERT---\n%s\n---FRAG---\n%s\n",
                             static_cast<unsigned long long>(state.draw_count),
                             translated.vertex_glsl.c_str(),
                             translated.fragment_glsl.c_str());
            }
        }
        const auto pipeline_key =
            std::tuple{static_cast<uint32_t>(current_shader_hash_),
                       static_cast<uint32_t>(current_shader_hash_ >> 32),
                       blend_word};
        DepthTarget* depth = nullptr;
        if (raster_on) {
            raster.viewport = decode_viewport(state.viewport.valid, state.viewport.args,
                                              output.width, output.height);
            raster.scissor = decode_scissor(state.scissor.valid, state.scissor.args,
                                            output.width, output.height);
            if (raster.state.cull_all || (raster.scissor && raster.scissor->w == 0)) {
                return true;
            }
            if (raster.state.has_depth) {
                const auto& key = depth_key;
                auto entry = depth_targets_.find(key);
                if (entry == depth_targets_.end()) {
                    entry = depth_targets_.emplace(key, DepthTarget{
                        gpu_->create_depth_target(depth_surface.width,
                                                  depth_surface.height)}).first;
                }
                depth = &entry->second;
                if (const auto clear = pending_depth_clears_.find(key);
                    clear != pending_depth_clears_.end()) {
                    depth->pending = merge_depth_clear(depth->pending, clear->second);
                    pending_depth_clears_.erase(clear);
                }
                raster.depth = depth->texture;
                raster.clear = depth->pending;
                raster.stencil_reference = static_cast<uint8_t>(state.stencil_mask.args[2]);
            }
        }
        const auto* raster_override = raster_on ? &raster : nullptr;
        if (state.last_draw.mode == 0x13 &&
            uses_constant_indexed_rect_shader(translated)) {
            const auto rects = expand_constant_rects(source_indices,
                                                     vertex_uniforms);
            if (!rects.has_value()) {
                return fallback("constant-indexed-rectangle-expansion-failed");
            }
            if (NWII_CACHED_GETENV("NWIIU_RECT_DUMP") != nullptr) {
                static int rect_dumps = 0; // NWIIU_RECT_DUMP=N dumps first N rect draws
                if (rect_dumps++ < std::atoi(NWII_CACHED_GETENV("NWIIU_RECT_DUMP"))) {
                    std::fprintf(stderr,
                                 "RECT-DUMP draw#%llu vs=%08X ps=%08X fs=%08X inputs=%zu streams=%zu\n%s\n---FRAG---\n%s\n",
                                 static_cast<unsigned long long>(state.draw_count),
                                 state.vertex_shader_address,
                                 state.pixel_shader_address,
                                 state.fetch_shader_address,
                                 translated.vertex_inputs.size(), streams.size(),
                                 translated.vertex_glsl.c_str(),
                                 translated.fragment_glsl.c_str());
                    for (size_t r = 0; r < rects->size() && r < 3; ++r) {
                        const auto& q = (*rects)[r];
                        std::fprintf(stderr, "RECT-DUMP rect%zu", r);
                        for (size_t corner = 0; corner < q.size(); ++corner) {
                            const auto& vertex = q[corner];
                            std::fprintf(stderr, " c%zu=pos(", corner);
                            for (size_t component = 0; component < 4;
                                 ++component) {
                                std::fprintf(stderr, "%s%.8g",
                                             component ? "," : "",
                                             as_float(vertex.position[component]));
                            }
                            std::fprintf(stderr, ")vary(");
                            for (size_t component = 0; component < 4;
                                 ++component) {
                                std::fprintf(stderr, "%s%.8g",
                                             component ? "," : "",
                                             as_float(vertex.varying[component]));
                            }
                            std::fputc(')', stderr);
                        }
                        std::fputc('\n', stderr);
                    }
                    std::fprintf(stderr, "\nRECT-DUMP-CONST");
                    for (size_t i = 0; i < 16 && i * 4 + 3 < vertex_uniforms.size(); ++i) {
                        std::fprintf(stderr, " c%zu=%g,%g,%g,%g", i,
                            std::bit_cast<float>(vertex_uniforms[i*4]),
                            std::bit_cast<float>(vertex_uniforms[i*4+1]),
                            std::bit_cast<float>(vertex_uniforms[i*4+2]),
                            std::bit_cast<float>(vertex_uniforms[i*4+3]));
                    }
                    std::fputc('\n', stderr);
                }
            }
            if (NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "GPU-RECT-EXPAND draw#%llu input=%zu rects=%zu "
                             "shader=constant-indexed\n",
                             static_cast<unsigned long long>(state.draw_count),
                             source_indices.size(), rects->size());
            }
            gpu_->draw_rects(pipeline_key, translated, output, streams, *rects,
                             vertex_uniforms, pixel_uniforms, vertex_sampled,
                             sampled, raster_override, instances);
        } else {
            gpu_->draw_prepared(pipeline_key, translated, output, draw_scratch_, indices,
                                raster_override, instances, index_owner);
        }
        if (depth != nullptr) {
            if (raster.state.depth_write || depth->pending.depth) {
                depth->snapshot_current = false;
            }
            depth->pending = {};
        }
        if ((NWII_CACHED_GETENV("NWIIU_GPU_OUTPUT_TRACE") != nullptr ||
             NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) &&
            state.draw_count <= 40) {
            const auto pixels = gpu_->download(output);
            uint8_t max_rgb = 0;
            uint8_t max_alpha = 0;
            size_t visible = 0;
            for (size_t offset = 0; offset < pixels.size(); offset += 4) {
                max_rgb = std::max(
                    max_rgb,
                    std::max(pixels[offset],
                             std::max(pixels[offset + 1], pixels[offset + 2])));
                max_alpha = std::max(max_alpha, pixels[offset + 3]);
                visible += pixels[offset] != 0 || pixels[offset + 1] != 0 ||
                           pixels[offset + 2] != 0;
            }
            const auto target_value =
                surface(state.color_buffers[0].args[0]);
            std::fprintf(
                stderr,
                "GPU-OUTPUT draw#%llu descriptor=%08X image=%08X "
                "rgb=%u alpha=%u visible=%zu\n",
                static_cast<unsigned long long>(state.draw_count),
                state.color_buffers[0].args[0], target_value.image,
                max_rgb, max_alpha, visible);
        }
        return true;
    }

    void clear(const Gx2State& state) {
        auto& output = target(state.last_color_clear.args[0]);
        // GX2 fast clears only touch CMASK metadata; the color data stays
        // intact until rendering resumes. Defer the clear to the next draw
        // on this target so scan copies read the completed frame.
        pending_clears_[output.texture] = {
            as_float(state.last_color_clear.args[1]),
            as_float(state.last_color_clear.args[2]),
            as_float(state.last_color_clear.args[3]),
            as_float(state.last_color_clear.args[4]),
        };
    }

    void clear_depth(const Gx2State& state) {
        const auto& args = state.last_depth_stencil_clear.args;
        if (raster_state_enabled(NWII_CACHED_GETENV("NWIIU_RASTER_STATE")) && args[0] != 0) {
            auto& pending = pending_depth_clears_[target_key(surface(args[0]))];
            pending = merge_depth_clear(pending,
                decode_depth_clear(as_float(args[1]), args[2], args[3]));
        }
    }

    void apply_pending_clear(SDL_Texture* texture) {
        const auto pending = pending_clears_.find(texture);
        if (pending == pending_clears_.end()) {
            return;
        }
        const auto color = pending->second;
        pending_clears_.erase(pending);
        if (!SDL_SetRenderTarget(renderer_, texture) ||
            !SDL_SetRenderDrawColorFloat(renderer_, color[0], color[1],
                                         color[2], color[3]) ||
            !SDL_RenderClear(renderer_)) {
            fail("SDL GX2 clear");
        }
    }

    void sync_gpu_target(const Surface& value, SDL_Texture* texture) {
        const auto found = gpu_targets_.find(target_key(value));
        if (found == gpu_targets_.end()) {
            return;
        }
        const auto pixels = gpu_->download(found->second);
        if (!SDL_UpdateTexture(texture, nullptr, pixels.data(),
                               static_cast<int>(value.width * 4))) {
            fail("SDL GPU target download");
        }
        gpu_->release(found->second);
        gpu_targets_.erase(found);
    }

    void draw(const Gx2State& state) {
        if (const char* render = NWII_CACHED_GETENV("NWIIU_GPU_RENDER_SWAP");
            render != nullptr &&
            swap_count_ != std::strtoull(render, nullptr, 10)) {
            return;
        }
        if (const char* skip = NWII_CACHED_GETENV("NWIIU_GPU_SKIP_TO_SWAP");
            skip != nullptr &&
            swap_count_ < std::strtoull(skip, nullptr, 10)) {
            return;
        }
        if (!state.color_buffers[0].valid) {
            return;
        }
        trace_shader(state);
        auto& output = target(state.color_buffers[0].args[0]);
        if (gpu_draw(state, output.texture)) {
            return;
        }
        async_software_used_.store(true, std::memory_order_relaxed);
        sync_gpu_target(surface(state.color_buffers[0].args[0]),
                        output.texture);
        apply_pending_clear(output.texture);
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            (state.draw_count <= 40 || state.draw_count % 2000 == 0)) {
            const auto value = surface(state.color_buffers[0].args[0]);
            std::fprintf(
                stderr,
                "DRAWTGT draw#%llu tex=%p image=%08X %ux%u "
                "ab=%08X+%u/%u mode=%u count=%u indices=%08X type=%u\n",
                static_cast<unsigned long long>(state.draw_count),
                static_cast<void*>(output.texture), value.image, value.width,
                value.height, state.attribute_buffers[0].address,
                state.attribute_buffers[0].size,
                state.attribute_buffers[0].stride, state.last_draw.mode,
                state.last_draw.count, state.last_draw.indices,
                state.last_draw.index_type);
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            state.last_draw.mode == 0x13 && quad_logs_ < 24) {
            ++quad_logs_;
            const auto& ab = state.attribute_buffers[0];
            std::fprintf(stderr, "QUADVERT draw#%llu ab=%08X stride=%u",
                         static_cast<unsigned long long>(state.draw_count),
                         ab.address, ab.stride);
            const uint32_t floats =
                std::min<uint32_t>(16, ab.size / 4);
            for (uint32_t i = 0; i < floats; ++i) {
                std::fprintf(stderr, " %g",
                             as_float(mem_.read32(
                                 ab.address + i * 4, 0)));
            }
            std::fprintf(stderr, " tex=%08X\n",
                         state.pixel_texture_addresses[0]);
        }
        const auto& attribute = state.attribute_buffers[0];
        if (attribute.stride != 8 && attribute.stride != 32) {
            // ponytail: SDL_RenderGeometry is only the 2D fallback; skip 3D
            // layouts until the existing Latte translator is wired to SDL_GPU.
            return;
        }
        const uint32_t buffer_vertex_count = attribute.size / attribute.stride;
        const float normalized_scale =
            state.last_draw.count == 3 && buffer_vertex_count == 4 ? 2.0f
                                                                   : 1.0f;
        const auto source_indices = draw_indices(state.last_draw);
        const auto indices =
            triangle_indices(state.last_draw.mode, source_indices);
        uint32_t vertex_count = buffer_vertex_count;
        for (const int index : indices) {
            vertex_count =
                std::max(vertex_count, static_cast<uint32_t>(index) + 1u);
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            state.draw_count <= 40) {
            std::fprintf(stderr, "DRAWARGS draw#%llu vertices=%u source=",
                         static_cast<unsigned long long>(state.draw_count),
                         vertex_count);
            for (uint32_t index : source_indices) {
                std::fprintf(stderr, "%u,", index);
            }
            std::fprintf(stderr, " texture=%08X\n",
                         state.pixel_texture_addresses[0]);
        }
        std::vector<SDL_Vertex> vertices(vertex_count);
        for (uint32_t index = 0; index < vertex_count; ++index) {
            const uint32_t address =
                attribute.address + index * attribute.stride;
            const float x = as_float(mem_.read32(address, 0));
            const float y = as_float(mem_.read32(address + 4, 0));
            float screen_x;
            float screen_y;
            float u;
            float v;
            if (attribute.stride == 8) {
                screen_x = x * output.width * normalized_scale;
                screen_y = y * output.height * normalized_scale;
                u = x * normalized_scale;
                v = y * normalized_scale;
            } else {
                screen_x = (x * 0.5f + 0.5f) * output.width;
                screen_y = (0.5f - y * 0.5f) * output.height;
                u = as_float(mem_.read32(address + 24, 0));
                v = as_float(mem_.read32(address + 28, 0));
            }
            vertices[index] = {
                {screen_x, screen_y},
                {1.0f, 1.0f, 1.0f, 1.0f},
                {u, v},
            };
        }
        SDL_Texture* texture =
            sampled_texture(state.pixel_texture_addresses[0]);
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            overlay_logs_ < 64) {
            for (size_t slot = 0;
                 slot < state.pixel_texture_addresses.size(); ++slot) {
                if (state.pixel_texture_addresses[slot] == 0) {
                    continue;
                }
                const auto bound =
                    surface(state.pixel_texture_addresses[slot]);
                if (bound.image != 0x1EBDE000u) {
                    continue;
                }
                ++overlay_logs_;
                const auto out_surface =
                    surface(state.color_buffers[0].args[0]);
                std::fprintf(stderr,
                             "OVERLAYDRAW draw#%llu slot=%zu out=%08X/%ux%u "
                             "mode=%u count=%u stride=%u v0=(%g,%g)\n",
                             static_cast<unsigned long long>(
                                 state.draw_count),
                             slot, out_surface.image, output.width,
                             output.height, state.last_draw.mode,
                             state.last_draw.count, attribute.stride,
                             as_float(mem_.read32(
                                 attribute.address, 0)),
                             as_float(mem_.read32(
                                 attribute.address + 4, 0)));
                break;
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            surface(state.color_buffers[0].args[0]).image == 0xF5807800u &&
            composite_logs_ < 24) {
            ++composite_logs_;
            const auto tex_surface =
                state.pixel_texture_addresses[0] != 0
                    ? surface(state.pixel_texture_addresses[0])
                    : Surface{};
            std::string slots;
            for (size_t slot = 0;
                 slot < state.pixel_texture_addresses.size(); ++slot) {
                if (state.pixel_texture_addresses[slot] != 0) {
                    const auto bound =
                        surface(state.pixel_texture_addresses[slot]);
                    char buffer[64];
                    std::snprintf(buffer, sizeof(buffer), " t%zu=%08X/%ux%u",
                                  slot, bound.image, bound.width,
                                  bound.height);
                    slots += buffer;
                }
            }
            std::fprintf(
                stderr,
                "COMPOSITE draw#%llu out=%ux%u self=%d verts=%zu idx=%zu%s\n",
                static_cast<unsigned long long>(state.draw_count),
                output.width, output.height,
                texture == output.texture ? 1 : 0, vertices.size(),
                indices.size(), slots.c_str());
        }
        if (texture == output.texture) {
            if (feedback_target_.texture == nullptr ||
                feedback_target_.width != output.width ||
                feedback_target_.height != output.height) {
                SDL_DestroyTexture(feedback_target_.texture);
                feedback_target_ = {
                    SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32,
                                      SDL_TEXTUREACCESS_TARGET,
                                      static_cast<int>(output.width),
                                      static_cast<int>(output.height)),
                    output.width,
                    output.height,
                };
                if (feedback_target_.texture == nullptr ||
                    !SDL_SetTextureScaleMode(feedback_target_.texture,
                                             SDL_SCALEMODE_LINEAR)) {
                    fail("SDL GX2 feedback target");
                }
            }
            if (!SDL_SetTextureBlendMode(output.texture, SDL_BLENDMODE_NONE) ||
                !SDL_SetRenderTarget(renderer_, feedback_target_.texture) ||
                !SDL_RenderTexture(renderer_, output.texture, nullptr,
                                   nullptr) ||
                !SDL_SetTextureBlendMode(output.texture,
                                         SDL_BLENDMODE_BLEND)) {
                fail("SDL GX2 feedback copy");
            }
            texture = feedback_target_.texture;
        }
        if (!SDL_SetRenderTarget(renderer_, output.texture) ||
            !SDL_RenderGeometry(renderer_, texture, vertices.data(),
                                static_cast<int>(vertices.size()),
                                indices.data(),
                                static_cast<int>(indices.size()))) {
            const auto max_index =
                indices.empty()
                    ? 0
                    : *std::max_element(indices.begin(), indices.end());
            throw std::runtime_error(
                "SDL GX2 draw: " + std::string{SDL_GetError()} +
                " [draw#" + std::to_string(state.draw_count) +
                " mode=" + std::to_string(state.last_draw.mode) +
                " count=" + std::to_string(state.last_draw.count) +
                " offset=" + std::to_string(state.last_draw.offset) +
                " vertices=" + std::to_string(vertices.size()) +
                " max_index=" + std::to_string(max_index) +
                " ab0_size=" + std::to_string(attribute.size) +
                " ab0_stride=" + std::to_string(attribute.stride) + "]");
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            surface(state.color_buffers[0].args[0]).image == 0xF5807800u &&
            probe_logs_ < 8) {
            ++probe_logs_;
            SDL_SetRenderTarget(renderer_, output.texture);
            const SDL_Rect probe{static_cast<int>(output.width / 2),
                                 static_cast<int>(output.height / 2), 4, 4};
            if (SDL_Surface* shot = SDL_RenderReadPixels(renderer_, &probe);
                shot != nullptr) {
                const auto* px = static_cast<const uint8_t*>(shot->pixels);
                std::fprintf(stderr,
                             "PROBE draw#%llu fmt=%s px=%02X%02X%02X%02X\n",
                             static_cast<unsigned long long>(
                                 state.draw_count),
                             SDL_GetPixelFormatName(shot->format), px[0],
                             px[1], px[2], px[3]);
                SDL_DestroySurface(shot);
            }
        }
    }

    struct AsyncScan {
        ScanAsyncRing<2> ring;
        struct Slot {
            WiiUGpu::AsyncReadback transfer;
            ScanTransfer color_transfer{ScanTransfer::none};
            uint32_t width{}, height{};
        };
        std::array<Slot, 2> slots;
        uint64_t blocked{};
        uint64_t previous_submit{};
    };

    bool scan_read_ready(uint32_t target, size_t index) const {
        return gpu_->download_ready(scan_readbacks_[target].slots[index].transfer);
    }

    void resolve_scan_read(uint32_t target, size_t index) {
        auto& slot = scan_readbacks_[target].slots[index];
        auto& destination = scan_targets_[target];
        gpu_->finish_download(slot.transfer, [&](std::span<const uint8_t> bytes) {
            if (destination.texture == nullptr || !destination.static_texture ||
                destination.width != slot.width || destination.height != slot.height) {
                return;
            }
            // Keep the exact CPU snapshot for frame dumps. During normal
            // presentation, fuse transfer conversion with the SDL upload.
            const bool snapshot = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP") != nullptr ||
                                  NWII_CACHED_GETENV("NWIIU_DRC_DUMP") != nullptr;
            if (!snapshot && scan_streaming_enabled() && fast_scan_enabled() &&
                slot.color_transfer != ScanTransfer::none &&
                bytes.size() / 4 >= size_t{slot.width} * slot.height &&
                try_stream_rgba8(destination.texture,
                    [&](uint8_t* dst, size_t first, size_t count) {
                        stage_scan(slot.color_transfer, bytes.data() + first * 4, dst, count);
                    })) {
                destination.scan_uploaded = true;
                return;
            }
            // The mapped transfer is read-only. Convert a persistent staging
            // copy when the guest scan buffer uses a different transfer function.
            if (slot.color_transfer != ScanTransfer::none ||
                (target == 1 && NWII_CACHED_GETENV("NWIIU_FRAME_DUMP") != nullptr)) {
                if (fast_scan_enabled()) {
                    destination.pixels.resize(bytes.size());
                    stage_scan(slot.color_transfer, bytes.data(), destination.pixels.data(),
                               bytes.size() / 4);
                } else {
                    destination.pixels.assign(bytes.begin(), bytes.end());
                    scan_convert_rgba8(slot.color_transfer, destination.pixels.data(),
                                       bytes.size() / 4);
                }
                bytes = destination.pixels;
            }
            if (!upload_scan_rgba8(destination.texture, bytes, scan_streaming_enabled())) {
                fail("SDL GPU scan async upload");
            }
            destination.scan_uploaded = true;
        });
    }

    void resolve_scan_reads(uint32_t target, bool wait) {
        auto& ring = scan_readbacks_[target].ring;
        const auto ready = [&](size_t i) { return scan_read_ready(target, i); };
        const auto resolve = [&](size_t i) { resolve_scan_read(target, i); };
        if (wait) {
            scan_async_drain(ring, ready, resolve);
        } else {
            const bool defer = scan_async_enabled(NWII_CACHED_GETENV("NWIIU_SCAN_DEFER_LATEST"));
            scan_async_present(ring, scan_readbacks_[target].previous_submit, defer, ready, resolve);
        }
    }

    void queue_scan_read(uint32_t target, WiiUGpu::Texture source, ScanTransfer transfer) {
        auto& scan = scan_readbacks_[target];
        const size_t index = scan_async_acquire(scan.ring, scan.blocked,
            [&](size_t i) { return scan_read_ready(target, i); },
            [&](size_t i) { resolve_scan_read(target, i); });
        auto& slot = scan.slots[index];
        gpu_->begin_download(source, slot.transfer);
        slot.color_transfer = transfer;
        slot.width = source.width;
        slot.height = source.height;
        scan.ring.submitted();
        if (!scan_targets_[target].scan_uploaded) {
            // Supply the first image (and the first image after a resize)
            // before presenting. Subsequent scans can trail the GPU.
            resolve_scan_reads(target, true);
        }
    }

    void copy_to_scan(const Gx2State& state) {
        const uint32_t descriptor = state.last_scan_copy.args[0];
        const uint32_t scan_target = state.last_scan_copy.args[1];
        if (descriptor == 0 || scan_target >= scan_targets_.size()) {
            return;
        }
        // This presenter only displays the TV. Keep guest copies intact.
        if (skip_hidden_scan(scan_target, scan_srgb_enabled(NWII_CACHED_GETENV("NWIIU_SCAN_SKIP_DRC")),
                             false, NWII_CACHED_GETENV("NWIIU_DRC_DUMP") != nullptr)) {
            return;
        }
        const auto value = surface(descriptor);
        const auto& scan = scan_target == 4 ? state.drc_scan_buffer : state.tv_scan_buffer;
        const auto transfer = scan.valid && scan_srgb_enabled(NWII_CACHED_GETENV("NWIIU_SCAN_SRGB"))
            ? scan_transfer(value.format, scan.format) : ScanTransfer::none;
        if (const auto gpu_source = gpu_targets_.find(target_key(value));
            gpu_source != gpu_targets_.end()) {
            auto& destination = scan_targets_[scan_target];
            if (destination.texture == nullptr ||
                destination.width != value.width ||
                destination.height != value.height ||
                !destination.static_texture) {
                SDL_DestroyTexture(destination.texture);
                destination.texture = create_scan_texture(
                    renderer_, static_cast<int>(value.width), static_cast<int>(value.height),
                    scan_streaming_enabled());
                destination.width = value.width;
                destination.height = value.height;
                destination.static_texture = true;
                destination.scan_uploaded = false;
                destination.pixels.clear();
                if (destination.texture == nullptr ||
                    !SDL_SetTextureScaleMode(destination.texture,
                                             SDL_SCALEMODE_LINEAR) ||
                    !SDL_SetTextureBlendMode(destination.texture,
                                             SDL_BLENDMODE_NONE)) {
                    fail("SDL GPU scan target");
                }
            }
            if (async_scan_) {
                queue_scan_read(scan_target, gpu_source->second, transfer);
                return;
            }
            destination.pixels = gpu_->download(gpu_source->second);
            auto& pixels = destination.pixels;
            scan_convert_rgba8(transfer, pixels.data(), pixels.size() / 4);
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
                (scan_copies_ < 8 ||
                 (scan_target == 1 && swap_count_ % 120 == 119))) {
                uint8_t max_rgb = 0;
                size_t visible = 0;
                for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
                    const uint8_t rgb = std::max(
                        pixels[i], std::max(pixels[i + 1], pixels[i + 2]));
                    max_rgb = std::max(max_rgb, rgb);
                    visible += rgb != 0;
                }
                ++scan_copies_;
                std::fprintf(stderr,
                             "GPU-SCANCOPY image=%08X scan=%u rgb=%u visible=%zu swap=%llu\n",
                             value.image, scan_target, max_rgb, visible,
                             static_cast<unsigned long long>(swap_count_ + 1));
            }
            if (!SDL_UpdateTexture(destination.texture, nullptr,
                                   pixels.data(),
                                   static_cast<int>(value.width * 4))) {
                fail("SDL GPU scan download");
            }
            return;
        }
        for (const auto& [candidate_key, candidate] : gpu_targets_) {
            if (std::get<0>(candidate_key) != value.image ||
                std::get<3>(candidate_key) != value.format ||
                std::get<4>(candidate_key) != value.image_size ||
                std::get<5>(candidate_key) != value.mode ||
                std::get<6>(candidate_key) != value.swizzle ||
                std::get<7>(candidate_key) != value.pitch) {
                continue;
            }
            auto& destination = scan_targets_[scan_target];
            if (destination.texture == nullptr ||
                destination.width != std::get<1>(candidate_key) ||
                destination.height != std::get<2>(candidate_key) ||
                !destination.static_texture) {
                SDL_DestroyTexture(destination.texture);
                destination.texture = create_scan_texture(
                    renderer_, static_cast<int>(std::get<1>(candidate_key)), static_cast<int>(std::get<2>(candidate_key)),
                    scan_streaming_enabled());
                destination.width = std::get<1>(candidate_key);
                destination.height = std::get<2>(candidate_key);
                destination.static_texture = true;
                destination.scan_uploaded = false;
                destination.pixels.clear();
                if (destination.texture == nullptr ||
                    !SDL_SetTextureScaleMode(destination.texture,
                                             SDL_SCALEMODE_LINEAR) ||
                    !SDL_SetTextureBlendMode(destination.texture,
                                             SDL_BLENDMODE_NONE)) {
                    fail("SDL GPU scan view");
                }
            }
            if (async_scan_) {
                queue_scan_read(scan_target, candidate, transfer);
                return;
            }
            destination.pixels = gpu_->download(candidate);
            auto& pixels = destination.pixels;
            scan_convert_rgba8(transfer, pixels.data(), pixels.size() / 4);
            if (!SDL_UpdateTexture(
                    destination.texture, nullptr, pixels.data(),
                    static_cast<int>(std::get<1>(candidate_key) * 4u))) {
                fail("SDL GPU scan view upload");
            }
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "GPU-SCANCOPY-ALIAS image=%08X source=%ux%u scan=%ux%u allocated=%ux%u bytes=%zu scan=%u\n",
                             value.image, std::get<1>(candidate_key),
                             std::get<2>(candidate_key), value.width,
                             value.height, destination.width,
                             destination.height, destination.pixels.size(),
                             scan_target);
                if (scan_target == 1 && scan_probe_logs_ < 8) {
                    uint8_t max_rgb = 0;
                    size_t visible = 0;
                    for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
                        const uint8_t rgb = std::max(
                            pixels[i], std::max(pixels[i + 1], pixels[i + 2]));
                        max_rgb = std::max(max_rgb, rgb);
                        visible += rgb != 0;
                    }
                    ++scan_probe_logs_;
                    std::fprintf(stderr,
                                 "SCANALIAS-PROBE copy#%llu src_rgb=%u "
                                 "src_visible=%zu src_first=%u,%u,%u,%u "
                                 "uploaded=1\n",
                                 static_cast<unsigned long long>(
                                     state.scan_copy_count),
                                 max_rgb, visible, pixels[0], pixels[1],
                                 pixels[2], pixels[3]);
                }
            }
            return;
        }
        const auto source = targets_.find(target_key(value));
        if (source == targets_.end()) {
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "SCANMISS image=%08X %ux%u fmt=%08X scan=%u "
                             "targets=%zu\n",
                             value.image, value.width, value.height,
                             value.format, scan_target, targets_.size());
            }
            return;
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            (scan_copies_ < 40 || state.scan_copy_count % 500 == 0)) {
            ++scan_copies_;
            std::fprintf(stderr,
                         "SCANCOPY image=%08X %ux%u -> scan=%u tex=%p\n",
                         value.image, value.width, value.height, scan_target,
                         static_cast<void*>(source->second.texture));
        }
        if (async_scan_) {
            // An older GPU frame must never overwrite a newer software scan.
            resolve_scan_reads(scan_target, true);
        }
        auto& destination = scan_targets_[scan_target];
        if (destination.texture == nullptr ||
            destination.width != source->second.width ||
            destination.height != source->second.height ||
            destination.static_texture) {
            SDL_DestroyTexture(destination.texture);
            destination.texture = SDL_CreateTexture(
                renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                static_cast<int>(source->second.width),
                static_cast<int>(source->second.height));
            destination.width = source->second.width;
            destination.height = source->second.height;
            destination.static_texture = false;
            destination.pixels.clear();
            if (destination.texture == nullptr ||
                !SDL_SetTextureScaleMode(destination.texture,
                                         SDL_SCALEMODE_LINEAR)) {
                fail("SDL GX2 scan target");
            }
        }
        if (!SDL_SetTextureBlendMode(source->second.texture,
                                     SDL_BLENDMODE_NONE) ||
            !SDL_SetRenderTarget(renderer_, destination.texture) ||
            !SDL_RenderTexture(renderer_, source->second.texture, nullptr,
                               nullptr) ||
            !SDL_SetTextureBlendMode(source->second.texture,
                                     SDL_BLENDMODE_BLEND)) {
            fail("SDL GX2 scan copy");
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr && scan_target == 1 &&
            (scan_probe_logs_ < 8 || state.scan_copy_count % 500 == 0)) {
            ++scan_probe_logs_;
            const SDL_Rect probe{
                static_cast<int>(destination.width / 2),
                static_cast<int>(destination.height / 2), 1, 1};
            SDL_SetRenderTarget(renderer_, destination.texture);
            uint32_t dst_px = 0;
            if (SDL_Surface* shot = SDL_RenderReadPixels(renderer_, &probe);
                shot != nullptr) {
                dst_px = *static_cast<const uint32_t*>(shot->pixels);
                SDL_DestroySurface(shot);
            }
            SDL_SetRenderTarget(renderer_, source->second.texture);
            uint32_t src_px = 0;
            if (SDL_Surface* shot = SDL_RenderReadPixels(renderer_, &probe);
                shot != nullptr) {
                src_px = *static_cast<const uint32_t*>(shot->pixels);
                SDL_DestroySurface(shot);
            }
            std::fprintf(stderr, "SCANPROBE scancopy#%llu src=%08X dst=%08X\n",
                         static_cast<unsigned long long>(state.scan_copy_count), src_px,
                         dst_px);
        }
    }

    void swap(const Gx2State& state) {
        const auto frame = pacing_.pace(SDL_GetTicksNS, SDL_DelayPrecise);
        ++swap_count_;
        if (submission_profile::enabled && submission_profile::boundary(swap_count_)) {
            submission_profile::flush(swap_count_);
            if (!async_) mp10_profile::flush_window();
        }
        event_pump_.presented();
        if (raster_state_enabled(NWII_CACHED_GETENV("NWIIU_SWAP_TIMINGS"))) {
#if defined(__APPLE__)
            std::fprintf(stderr, "MP10-THREAD %llu %llu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<unsigned long long>(
                             clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)));
#endif
            std::fprintf(stderr, "MP10-PACE %llu %llu %llu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<unsigned long long>(frame.work_ns),
                         static_cast<unsigned long long>(frame.waited_ns));
            std::fprintf(stderr, "MP10-HOST %llu %d\n",
                         static_cast<unsigned long long>(swap_count_),
                         SDL_GetKeyboardFocus() == window_ ? 1 : 0);
            std::fprintf(stderr, "SWAP-TIMING swap=%llu ns=%llu draws=%llu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<unsigned long long>(frame.swap_ns),
                         static_cast<unsigned long long>(state.draw_count));
        }
        if (async_scan_) {
            resolve_scan_reads(1, false);
        }
        if (NWII_CACHED_GETENV("NWIIU_FRAG_DUMP") != nullptr && dbg_ub_addr_ != 0 &&
            swap_count_ % 20 == 0) {
            std::fprintf(stderr, "UB-AT-SWAP swap=%llu addr=%08X:",
                         static_cast<unsigned long long>(swap_count_), dbg_ub_addr_);
            for (uint32_t i = 0; i < 12; ++i)
                std::fprintf(stderr, " %g", std::bit_cast<float>(mem_.read32(dbg_ub_addr_ + i * 4, 0)));
            std::fputc('\n', stderr);
        }
        auto& source = scan_targets_[1];
        static const uint64_t dump_interval = [] {
            const char* value = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_INTERVAL");
            return value == nullptr
                       ? uint64_t{64}
                       : std::max(uint64_t{1}, static_cast<uint64_t>(
                                                       std::strtoull(
                                                           value, nullptr, 10)));
        }();
        if (const char* dir = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP");
            dir != nullptr && swap_count_ % dump_interval == 0) {
            if (async_scan_) {
                resolve_scan_reads(1, true);
            }
            std::filesystem::create_directories(dir);
            std::fprintf(stderr,
                         "FRAME swap=%llu scan1=%p %ux%u bytes=%zu draw_count=%llu "
                         "scan_copy_count=%llu flush_count=%u "
                         "vsync_wait_count=%llu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<void*>(source.texture), source.width,
                         source.height, source.pixels.size(),
                         static_cast<unsigned long long>(state.draw_count),
                         static_cast<unsigned long long>(
                             state.scan_copy_count),
                         state.flush_count,
                         static_cast<unsigned long long>(
                             state.vsync_wait_count));
            auto dump_texture = [&](Target& target,
                                    const std::string& name) {
                if (target.texture == nullptr) {
                    return;
                }
                SDL_Surface* shot = nullptr;
                if (target.static_texture && !target.pixels.empty()) {
                    // The TV texture is presented with SDL_BLENDMODE_NONE. Guest alpha
                    // may be zero on fully visible pixels. Ignore it for TV captures
                    // without touching guest memory or intermediate render targets.
                    shot = SDL_CreateSurfaceFrom(
                        static_cast<int>(target.width),
                        static_cast<int>(target.height),
                        SDL_PIXELFORMAT_RGBX32, target.pixels.data(),
                        static_cast<int>(target.width * 4));
                } else if (SDL_SetRenderTarget(renderer_, target.texture)) {
                    shot = SDL_RenderReadPixels(renderer_, nullptr);
                }
                if (shot != nullptr) {
                    const auto path =
                        std::filesystem::path(dir) /
                        (name + "_" + std::to_string(swap_count_) + ".bmp");
                    SDL_SaveBMP(shot, path.string().c_str());
                    SDL_DestroySurface(shot);
                }
            };
            dump_texture(source, "frame");
            if (swap_count_ == 128) {
                size_t index = 0;
                for (auto& [key, target] : targets_) {
                    char name[64];
                    std::snprintf(name, sizeof(name), "target%zu_%08X_%ux%u",
                                  index++, std::get<0>(key), target.width,
                                  target.height);
                    dump_texture(target, name);
                }
            }
        }
        if (source.texture == nullptr) {
            tv_presented_ = false;
            return;
        }
        int output_width = 0;
        int output_height = 0;
        if (!SDL_GetRenderOutputSize(renderer_, &output_width,
                                     &output_height)) {
            fail("SDL_GetRenderOutputSize");
        }
        submission_profile::Scope<submission_profile::Present> profile;
        const SDL_FRect destination = present_geometry::tv(output_width, output_height);
        if (!SDL_SetRenderTarget(renderer_, nullptr) ||
            !SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255) ||
            !SDL_RenderClear(renderer_) ||
            !SDL_RenderTexture(renderer_, source.texture, nullptr,
                               &destination) ||
            !SDL_RenderPresent(renderer_)) {
            fail("SDL GX2 present");
        }
        tv_presented_ = state.tv_enabled;
    }

    void dump_draw(const Gx2State& state) {
        const char* dir = NWII_CACHED_GETENV("NWIIU_SHADER_DUMP");
        if (dir == nullptr) {
            return;
        }
        if (const char* render = NWII_CACHED_GETENV("NWIIU_GPU_RENDER_SWAP");
            render != nullptr &&
            swap_count_ != std::strtoull(render, nullptr, 10)) {
            return;
        }
        std::filesystem::create_directories(dir);
        auto& memory = mem_;
        auto dump_range = [&](const char* name, uint32_t address,
                              uint32_t size) {
            const auto path = std::filesystem::path(dir) / name;
            if (!dumped_.insert(path.string()).second) {
                return;
            }
            std::vector<uint8_t> bytes(size);
            for (uint32_t i = 0; i < size; ++i) {
                bytes[i] = memory.read8(address + i, 0);
            }
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        };
        auto dump_program = [&](const char* kind, uint32_t shader,
                                uint32_t size_offset, uint32_t data_offset) {
            if (shader == 0) {
                return std::string{"none"};
            }
            const uint32_t size = memory.read32(shader + size_offset, 0);
            const uint32_t data = memory.read32(shader + data_offset, 0);
            char name[64];
            std::snprintf(name, sizeof(name), "%s_%08X_%u.bin", kind, data,
                          size);
            const auto path = std::filesystem::path(dir) / name;
            if (!dumped_.insert(path.string()).second) {
                return std::string{name};
            }
            std::vector<uint8_t> bytes(size);
            for (uint32_t i = 0; i < size; ++i) {
                bytes[i] = memory.read8(data + i, 0);
            }
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
            return std::string{name};
        };
        const auto vs = dump_program("vs", state.vertex_shader_address, 0xD0,
                                     0xD4);
        const auto ps = dump_program("ps", state.pixel_shader_address, 0xA4,
                                     0xA8);
        const auto fs = dump_program("fs", state.fetch_shader_address, 0x08,
                                     0x0C);
        if (state.vertex_shader_address != 0) {
            dump_range("vs_regs.bin", state.vertex_shader_address, 0xD0);
            char object_name[64];
            std::snprintf(object_name, sizeof(object_name),
                          "vs_object_%08X.bin", state.vertex_shader_address);
            dump_range(object_name, state.vertex_shader_address, 0x128);
            const uint32_t attrib_count =
                memory.read32(state.vertex_shader_address + 0x104, 0);
            const uint32_t attrib_vars =
                memory.read32(state.vertex_shader_address + 0x108, 0);
            if (attrib_count > 0 && attrib_count <= 32 && attrib_vars != 0) {
                char attrib_name[64];
                std::snprintf(attrib_name, sizeof(attrib_name),
                              "vs_attribs_%08X_%u.bin", attrib_vars,
                              attrib_count);
                dump_range(attrib_name, attrib_vars, attrib_count * 16);
            }
        }
        if (state.pixel_shader_address != 0) {
            dump_range("ps_regs.bin", state.pixel_shader_address, 0xA4);
            char object_name[64];
            std::snprintf(object_name, sizeof(object_name),
                          "ps_object_%08X.bin", state.pixel_shader_address);
            dump_range(object_name, state.pixel_shader_address, 0xE8);
            // The Latte constant-cache bank can differ from the GX2 API
            // uniform-block location. Preserve the shader's declared block
            // table so a fallback can be matched to the game's binding slots.
            const uint32_t block_count =
                memory.read32(state.pixel_shader_address + 0xB0, 0);
            const uint32_t blocks =
                memory.read32(state.pixel_shader_address + 0xB4, 0);
            if (block_count > 0 && block_count <= 32 && blocks != 0) {
                char blocks_name[80];
                std::snprintf(blocks_name, sizeof(blocks_name),
                              "ps_uniform_blocks_%08X_%u.bin", blocks,
                              block_count);
                dump_range(blocks_name, blocks, block_count * 12);
            }
        }
        std::ofstream log(std::filesystem::path(dir) / "draws.log",
                          std::ios::app);
        log << "draw#" << state.draw_count << " vs=" << vs << " ps=" << ps
            << " fs=" << fs << " mode=" << state.last_draw.mode
            << " count=" << state.last_draw.count
            << " indexed=" << state.last_draw.indexed
            << " index_type=" << state.last_draw.index_type;
        if (state.fetch_shader_address != 0) {
            log << " fs_attribs="
                << memory.read32(state.fetch_shader_address + 0x10, 0);
        }
        for (size_t i = 0; i < state.attribute_buffers.size(); ++i) {
            const auto& buffer = state.attribute_buffers[i];
            if (buffer.valid) {
                log << " ab" << i << "=@" << std::hex << buffer.address
                    << std::dec << "+" << buffer.size << "/" << buffer.stride;
            }
        }
        for (size_t i = 0; i < state.pixel_texture_addresses.size(); ++i) {
            if (state.pixel_texture_addresses[i] != 0) {
                log << " tex" << i << "=@" << std::hex
                    << state.pixel_texture_addresses[i] << std::dec;
            }
        }
        log << '\n';
    }

    void evict_invalidated_textures(
        const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
        if (ranges.empty()) {
            return;
        }
        for (auto it = textures_.begin(); it != textures_.end();) {
            const uint32_t image = std::get<0>(it->first.first);
            const uint32_t recorded_size = std::get<4>(it->first.first);
            const uint32_t image_size =
                recorded_size != 0 ? recorded_size : 0x1000u;
            bool overlaps = false;
            for (const auto& [buffer, size] : ranges) {
                if (size == 0xFFFFFFFFu) {
                    overlaps = true;
                    break;
                }
                if (image < buffer + size && buffer < image + image_size) {
                    overlaps = true;
                    break;
                }
            }
            if (overlaps) {
                SDL_DestroyTexture(it->second);
                it = textures_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void queue_audio() {
        std::array<int16_t, CafeRuntime::kAudioFrameSamples> samples;
        while (cafe_.pop_audio_frame(samples)) {
            if (!SDL_PutAudioStreamData(
                    audio_, samples.data(),
                    static_cast<int>(samples.size() * sizeof(samples[0])))) {
                fail("SDL_PutAudioStreamData");
            }
        }
    }

    static void render_event(void* context, Gx2Event event,
                             const Gx2State& state) {
        auto& self = *static_cast<WiiURenderer*>(context);
        if (self.async_) {
            self.async_record(event, state);
            return;
        }
        self.execute(event, state, nullptr);
    }

    // Runs one GX2 event. `async` is null in sync mode (guest-side swap work
    // done here, as before); in async mode it carries what the guest thread
    // already did at record time (texture invalidates, audio frames).
    struct AsyncCommand;
    void execute(Gx2Event event, const Gx2State& state,
                 const AsyncCommand* async) {
        const bool dumping = NWII_CACHED_GETENV("NWIIU_SHADER_DUMP") != nullptr;
        try {
            switch (event) {
            case Gx2Event::flush:
                gpu_->submit_pending();
                break;
            case Gx2Event::draw_done:
                gpu_->wait_idle();
                break;
            case Gx2Event::clear_color:
                clear(state);
                break;
            case Gx2Event::clear_depth_stencil:
                clear_depth(state);
                break;
            case Gx2Event::draw: {
                submission_profile::Scope<submission_profile::Draw> profile;
                dump_draw(state);
                draw(state);
                break;
            }
            case Gx2Event::copy_scan_buffer: {
                submission_profile::Scope<submission_profile::Scan> profile;
                copy_to_scan(state);
                break;
            }
            case Gx2Event::swap_scan_buffers:
                swap(state);
                fps_tick(state.swap_count);
                if (async == nullptr) {
                    evict_invalidated_textures(
                        gx2_.take_texture_invalidates());
                    queue_audio();
                    cafe_.service_audio_frame();
                } else {
                    evict_invalidated_textures(async->invalidates);
                    if (!async->audio.empty() &&
                        !SDL_PutAudioStreamData(
                            audio_, async->audio.data(),
                            static_cast<int>(async->audio.size() *
                                             sizeof(int16_t)))) {
                        fail("SDL_PutAudioStreamData");
                    }
                }
                break;
            }
        } catch (const std::exception& error) {
            if (!dumping || event == Gx2Event::draw_done || event == Gx2Event::flush) {
                throw;
            }
            std::fprintf(stderr, "DUMP-SKIP: %s\n", error.what());
        }
    }

    // ---- asynchronous render ring --------------------------------
    struct AsyncCommand {
        Gx2Event event{};
        Gx2State state;
        RenderSnapshot snapshot;
        std::vector<std::pair<uint32_t, uint32_t>> invalidates;
        std::vector<int16_t> audio;
    };

    // Guest-thread read of a surface descriptor (live memory, not mem_).
    Surface surface_live(uint32_t descriptor) const {
        auto& memory = image_.memory;
        return {
            memory.read32(descriptor + 0x04, 0),
            memory.read32(descriptor + 0x08, 0),
            memory.read32(descriptor + 0x14, 0),
            memory.read32(descriptor + 0x20, 0),
            memory.read32(descriptor + 0x24, 0),
            memory.read32(descriptor + 0x30, 0),
            memory.read32(descriptor + 0x34, 0),
            memory.read32(descriptor + 0x3C, 0),
            memory.read32(descriptor + 0x84, 0),
        };
    }

    // Every guest range the renderer reads for this event (see the reads in
    // surface(), translate_shader(), shader_content_hash(), gpu_uniforms(),
    // the vertex stream builder, draw_indices() and decoded_pixels()).
    void async_capture(Gx2Event event, const Gx2State& state,
                       RenderSnapshot& snap) {
        auto& memory = image_.memory;
        const auto descriptor = [&](uint32_t address) {
            if (address != 0) {
                snap.add(address, 0x9C);
            }
        };
        // The renderer uses these descriptors without testing `valid`.
        for (const auto& buffer : state.color_buffers) {
            descriptor(buffer.args[0]);
        }
        descriptor(state.depth_buffer_address);
        descriptor(state.last_color_clear.args[0]);
        descriptor(state.last_depth_stencil_clear.args[0]);
        descriptor(state.last_scan_copy.args[0]);
        if (event != Gx2Event::draw) {
            return;
        }
        const auto program = [&](uint32_t address, uint32_t object_size,
                                 uint32_t size_offset, uint32_t data_offset) {
            if (address == 0) {
                return;
            }
            snap.add(address, object_size);
            try {
                const uint32_t size = memory.read32(address + size_offset, 0);
                const uint32_t data = memory.read32(address + data_offset, 0);
                snap.add(data, std::min<uint32_t>(size, 0x100000u));
            } catch (...) {
            }
        };
        program(state.vertex_shader_address, 0x120, 0xD0, 0xD4);
        program(state.pixel_shader_address, 0xC0, 0xA4, 0xA8);
        program(state.fetch_shader_address, 0x20, 0x08, 0x0C);
        for (const auto* blocks :
             {&state.vertex_uniform_blocks, &state.pixel_uniform_blocks}) {
            for (const auto& block : *blocks) {
                if (block.valid) {
                    snap.add(block.address, block.size);
                }
            }
        }
        for (const auto& buffer : state.attribute_buffers) {
            if (buffer.valid) {
                snap.add(buffer.address, buffer.size);
            }
        }
        const auto& draw = state.last_draw;
        if (draw.indexed) {
            const uint32_t size =
                draw.index_type == 0 || draw.index_type == 4 ? 2u : 4u;
            snap.add(draw.indices, uint64_t{draw.count} * size);
        }
        const auto capture_textures = [&](const auto& addresses) {
            for (const uint32_t address : addresses) {
                if (address == 0) {
                    continue;
                }
                descriptor(address);
                Surface value;
                try {
                    value = surface_live(address);
                } catch (...) {
                    continue;
                }
                if (value.image == 0) {
                    continue;
                }
                // Both shader stages may sample an image; key it once.
                if (async_known_textures_.insert(texture_key(value)).second) {
                    const uint64_t size =
                        value.image_size != 0
                            ? value.image_size
                            : uint64_t{std::max(value.pitch, value.width)} *
                                  value.height * 16u;
                    snap.add(value.image, size);
                    ++async_texture_copies_;
                    async_texture_bytes_ += size;
                }
            }
        };
        capture_textures(state.vertex_texture_addresses);
        capture_textures(state.pixel_texture_addresses);
    }

    void async_record(Gx2Event event, const Gx2State& state) {
        {
            std::lock_guard lock(async_mutex_);
            if (async_error_) {
                // Surface a render-thread failure on the guest thread, like
                // the synchronous path did.
                std::rethrow_exception(async_error_);
            }
        }
        auto command = std::make_unique<AsyncCommand>();
        command->event = event;
        command->state = state;
        const bool finish = event == Gx2Event::draw_done;
        // A barrier consumes no guest descriptors. In particular, the
        // previous draw may have already retired its borrowed input data.
        if (!finish && event != Gx2Event::flush) {
            async_capture(event, state, command->snapshot);
            command->snapshot.finalize(image_.memory);
        }
        const bool swap = event == Gx2Event::swap_scan_buffers;
        if (swap) {
            // Guest counters live on this producer, independently of the
            // render consumer's submission counters and present clock.
            if (submission_profile::enabled &&
                submission_profile::boundary(state.swap_count))
                mp10_profile::flush_window();
            command->invalidates = gx2_.take_texture_invalidates();
            // Snapshot the next frame's first mask sample even if the guest
            // kept its descriptor. The render thread compares those bytes
            // with the previous upload. Other GPU textures stay resident.
            std::set<TextureKey> software;
            {
                std::lock_guard lock(async_mutex_);
                software = async_software_keys_;
            }
            for (auto it = async_known_textures_.begin();
                 it != async_known_textures_.end();) {
                if (Gx2TextMask::supports(std::get<3>(it->first),
                                          std::get<5>(it->first), it->second)) {
                    it = async_known_textures_.erase(it);
                    continue;
                }
                if (!software.count(*it)) {
                    ++it;
                    continue;
                }
                const uint32_t image = std::get<0>(it->first);
                const uint32_t recorded = std::get<4>(it->first);
                const uint32_t image_size = recorded != 0 ? recorded : 0x1000u;
                bool overlaps = false;
                for (const auto& [buffer, size] : command->invalidates) {
                    if (size == 0xFFFFFFFFu ||
                        (image < buffer + size && buffer < image + image_size)) {
                        overlaps = true;
                        break;
                    }
                }
                it = overlaps ? async_known_textures_.erase(it) : std::next(it);
            }
            std::array<int16_t, CafeRuntime::kAudioFrameSamples> samples;
            while (cafe_.pop_audio_frame(samples)) {
                command->audio.insert(command->audio.end(), samples.begin(),
                                      samples.end());
            }
            cafe_.service_audio_frame();
        }
        async_snapshot_bytes_ += command->snapshot.size_bytes();
        uint64_t ticket = 0;
        {
            std::lock_guard lock(async_mutex_);
            async_queue_.push_back(std::move(command));
            if (finish) ticket = ++async_finish_queued_;
            if (swap) {
                ++async_swaps_queued_;
            }
            ++async_commands_;
        }
        async_cv_.notify_all();
        if (finish) {
            // Completion is published by the main-thread consumer only
            // after wait_idle() returns. A swap count is not a GPU fence.
            std::unique_lock lock(async_mutex_);
            async_done_cv_.wait(lock, [&] {
                return async_finish_done_ >= ticket || async_error_ != nullptr;
            });
            if (async_error_) std::rethrow_exception(async_error_);
        }
        if (swap) {
            // Flip queue depth: at most async_frames_ frames ahead of the
            // render thread (like a console swap chain / GX2WaitForVsync).
            std::unique_lock lock(async_mutex_);
            if (async_swaps_queued_ - async_swaps_done_ > async_frames_) {
                const auto start = std::chrono::steady_clock::now();
                async_done_cv_.wait(lock, [&] {
                    return async_swaps_queued_ - async_swaps_done_ <=
                               async_frames_ ||
                           async_error_ != nullptr;
                });
                async_guest_wait_us_ +=
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count();
            }
        }
    }

    void async_wake() {
        {
            std::lock_guard lock(async_mutex_);
            async_wake_ = true;
        }
        async_cv_.notify_all();
    }

    // Main thread: consume ring commands until woken (a main-thread wait
    // predicate may have changed) or the timeout passes with nothing queued.
    void async_service(int timeout_us) {
        std::unique_lock lock(async_mutex_);
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::microseconds(timeout_us);
        for (;;) {
            if (async_wake_) {
                async_wake_ = false;
                return;
            }
            if (async_queue_.empty()) {
                if (async_cv_.wait_until(lock, deadline) ==
                        std::cv_status::timeout &&
                    async_queue_.empty()) {
                    async_wake_ = false;
                    return;
                }
                continue;
            }
            auto command = std::move(async_queue_.front());
            async_queue_.pop_front();
            const bool failed = async_error_ != nullptr;
            lock.unlock();
            const auto start = std::chrono::steady_clock::now();
            if (!failed) {
                mem_.bind(&command->snapshot);
                try {
                    execute(command->event, command->state, command.get());
                } catch (...) {
                    std::lock_guard error_lock(async_mutex_);
                    async_error_ = std::current_exception();
                }
                mem_.bind(nullptr);
            }
            async_render_us_ +=
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count();
            const bool swap =
                command->event == Gx2Event::swap_scan_buffers;
            const bool finish = command->event == Gx2Event::draw_done;
            command.reset();
            lock.lock();
            if (swap || finish || async_error_ != nullptr) {
                if (finish && !async_error_) ++async_finish_done_;
                if (swap) {
                    ++async_swaps_done_;
                }
                if (async_error_ != nullptr) {
                    async_swaps_done_ = async_swaps_queued_;
                }
                async_done_cv_.notify_all();
            }
        }
    }

    ExecutionImage& image_;
    CafeRuntime& cafe_;
    Gx2Runtime& gx2_;
    // all renderer guest reads go through mem_ (live in sync mode,
    // the command's snapshot in async mode).
    RenderMemory mem_{image_.memory};
    bool async_{};
    uint32_t async_frames_{2};
    std::mutex async_mutex_;
    std::condition_variable async_cv_;
    std::condition_variable async_done_cv_;
    std::deque<std::unique_ptr<AsyncCommand>> async_queue_;
    bool async_wake_{};
    uint64_t async_swaps_queued_{};
    uint64_t async_swaps_done_{};
    uint64_t async_finish_queued_{};
    uint64_t async_finish_done_{};
    std::atomic<uint64_t> async_commands_{};
    std::exception_ptr async_error_;
    std::set<TextureKey> async_known_textures_;    // guest thread only
    std::atomic<uint64_t> async_texture_copies_{}; // written by guest thread
    std::atomic<uint64_t> async_snapshot_bytes_{};
    std::atomic<uint64_t> async_guest_wait_us_{};
    std::atomic<uint64_t> async_render_us_{};
    std::atomic<bool> async_software_used_{};
    std::atomic<uint64_t> async_texture_bytes_{};
    std::set<TextureKey> async_software_keys_; // guarded by async_mutex_
    // Generic FPS counter: window title once a second (NWIIU_TITLE_FPS=0 off),
    // same line on stderr every 5 s.
    void fps_tick(uint32_t swap) {
        static const char* off = NWII_CACHED_GETENV("NWIIU_TITLE_FPS");
        static const char* base_env = NWII_CACHED_GETENV("NWIIU_WINDOW_TITLE");
        const uint64_t now = SDL_GetTicks();
        if (fps_last_ == 0) {
            fps_last_ = now;
            fps_log_ = now;
            return;
        }
        ++fps_frames_;
        if (now - fps_last_ < 1000) {
            return;
        }
        const double seconds = (now - fps_last_) / 1000.0;
        const double fps = fps_frames_ / seconds;
        char line[160];
        std::snprintf(line, sizeof line, "%s | %.1f fps | %.1f ms | swap %u",
                      base_env != nullptr ? base_env : "nWiiURecomp", fps,
                      fps > 0 ? 1000.0 / fps : 0.0, swap);
        if ((off == nullptr || off[0] != '0') && window_ != nullptr) {
            SDL_SetWindowTitle(window_, line);
        }
        if (now - fps_log_ >= 5000) {
            std::fprintf(stderr, "FPS %s\n", line);
            if (async_) {
                const double window = (now - fps_log_) / 1000.0;
                std::fprintf(
                    stderr,
                    "ASYNC-STATS cmds=%llu snapshot=%.1f MB/s guest_wait=%.0f "
                    "ms/s render_busy=%.0f ms/s misses=%llu tex_copies=%llu "
                    "tex=%.1f MB/s software_path=%d\n",
                    static_cast<unsigned long long>(async_commands_.load()),
                    async_snapshot_bytes_.exchange(0) / 1048576.0 / window,
                    async_guest_wait_us_.exchange(0) / 1000.0 / window,
                    async_render_us_.exchange(0) / 1000.0 / window,
                    static_cast<unsigned long long>(mem_.misses()),
                    static_cast<unsigned long long>(async_texture_copies_.load()),
                    async_texture_bytes_.exchange(0) / 1048576.0 / window,
                    async_software_used_.load() ? 1 : 0);
            }
            fps_log_ = now;
        }
        fps_frames_ = 0;
        fps_last_ = now;
    }
    uint64_t fps_last_{}, fps_log_{};
    uint32_t fps_frames_{};
    SDL_Window* window_{};
    SDL_Renderer* renderer_{};
    SDL_AudioStream* audio_{};
    bool virtual_remote_enabled_{};
    bool tv_presented_{};
    MacPlayActivity play_activity_;
    MacAudioMenu audio_menu_;
    std::unique_ptr<WiiUGpu> gpu_;
    WiiUGpu::Texture gpu_null_texture_;
    const bool cache_vertices_{raster_state_enabled(NWII_CACHED_GETENV("NWIIU_VTX_CACHE"))};
    const bool bulk_vertices_{cache_vertices_ ||
        raster_state_enabled(NWII_CACHED_GETENV("NWIIU_VTX_BULK"))};
    Gx2VertexCache vertex_cache_;
    std::vector<uint8_t> bulk_indices_;
    std::vector<uint32_t> index_scratch_;
    Mp10IndexCache index_cache_;
    // The GPU consumes these spans during draw submission. Keep capacity
    // across draws, but never reuse contents or guest pointers.
    WiiUGpu::DrawStorage draw_scratch_;
    std::map<TargetKey, WiiUGpu::Texture> gpu_targets_;
    std::map<TargetKey, DepthTarget> depth_targets_;
    std::map<TargetKey, DepthClear> pending_depth_clears_;
    std::map<TextureKey, WiiUGpu::Texture> gpu_textures_;
    std::map<TextureKey, Gx2TextMask> text_masks_;
    std::vector<uint8_t> text_scratch_;
    std::vector<uint8_t> texture_scratch_;
    std::map<TargetKey, WiiUGpu::Texture> gpu_sample_copies_;
    std::map<TargetKey, Target> targets_;
    std::map<TextureKey, SDL_Texture*> textures_;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint64_t>,
             LatteTranslation>
        shader_translations_;
    std::array<ShaderWordMemo, 257> shader_words_;
    uint64_t current_shader_hash_{};
    LatteTranslation uncached_shader_;
    std::array<Target, 5> scan_targets_{};
    const bool async_scan_{scan_async_enabled(NWII_CACHED_GETENV("NWIIU_SCAN_ASYNC"))};
    std::array<AsyncScan, 5> scan_readbacks_{};
    Target feedback_target_;
    std::set<std::string> dumped_;
    Mp10Pacing pacing_;
    SdlEventPump event_pump_;
    uint64_t swap_count_{};
    uint32_t dbg_ub_addr_{};  // debug
    uint64_t scan_copies_{};
    uint64_t composite_logs_{};
    uint64_t probe_logs_{};
    uint64_t scan_probe_logs_{};
    uint64_t clear_logs_{};
    uint64_t quad_logs_{};
    uint64_t overlay_logs_{};
    std::map<SDL_Texture*, std::array<float, 4>> pending_clears_;
    std::set<std::tuple<uint32_t, uint32_t, uint32_t>> shader_traces_;
};

} // namespace nwii::runtime

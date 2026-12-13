#include "runtime/wiiu_gpu.h"
#include "runtime/gx2_scan_convert.h"
#include "runtime/sdl_scan_upload.h"
#include "runtime/mp10_scan.h"
#include "runtime/sdl_event_pump.h"
#include "test_support.h"

#include <shaderc/shaderc.hpp>
#include <algorithm>
#include <bit>
#include <set>
#include <fstream>
#include <filesystem>
#include <unistd.h>

using namespace nwii::runtime;

namespace {
std::vector<uint32_t> compile(const char* text, shaderc_shader_kind kind) {
    shaderc::Compiler compiler;
    const auto result = compiler.CompileGlslToSpv(text, kind, "resident-test");
    test::require(result.GetCompilationStatus() == shaderc_compilation_status_success,
                  result.GetErrorMessage());
    return {result.cbegin(), result.cend()};
}

std::vector<uint8_t> render(const LatteTranslation& shader, bool candidate) {
    setenv("NWIIU_GPU_REUSE_BINDINGS", candidate ? "1" : "0", 1);
    setenv("NWIIU_GPU_RESIDENT_BUFFERS", candidate ? "1" : "0", 1);
    setenv("NWIIU_GPU_MERGE_PASSES", candidate ? "1" : "0", 1);
    WiiUGpu gpu;
    const auto mode = rthread::parse_mode(std::getenv("NWIIU_PREPARED_SUBMIT"));
    if (candidate && mode != rthread::Mode::off) gpu.start_submission(mode == rthread::Mode::serial);
    auto target = gpu.create_target(32, 32);
    std::array<WiiUGpu::VertexStream, 3> streams;
    for (size_t i = 0; i < streams.size(); ++i) {
        auto& s = streams[i];
        s.location = 0;
        s.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
        s.pitch = 8;
        std::vector<uint8_t> bytes(64u << 10);
        const float extent = i == 1 ? 1.0f : 3.0f;
        const std::array<float, 6> vertices{-1, -1, extent, -1, -1, extent};
        std::memcpy(bytes.data(), vertices.data(), sizeof(vertices));
        if (i == 2) s.data = std::move(bytes); // mixed transient/resident bindings
        else s.cached = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
    }
    constexpr std::array<uint32_t, 3> indices{0, 1, 2};
    std::vector<uint8_t> images;
    std::set<std::vector<uint8_t>> distinct;
    for (uint32_t frame = 0; frame < 12; ++frame) {
        gpu.clear(target, {0, 0, 0, 1});
        for (uint32_t draw = 0; draw < 40; ++draw) {
            // Replace the decoded owner while earlier work may still be in flight.
            if (frame == 7 && draw == 0) {
                auto changed = std::make_shared<std::vector<uint8_t>>(*streams[0].cached);
                const float x = -0.5f;
                std::memcpy(changed->data(), &x, sizeof(x));
                streams[0].cached = std::move(changed);
            }
            const std::array<uint32_t, 4> vu{
                std::bit_cast<uint32_t>(1.0f), std::bit_cast<uint32_t>(1.0f),
                std::bit_cast<uint32_t>(0.0f), std::bit_cast<uint32_t>(0.0f)};
            const std::array<uint32_t, 4> fu{
                std::bit_cast<uint32_t>(frame % 3 == 0 ? 1.0f : 0.25f),
                std::bit_cast<uint32_t>(frame % 3 == 1 ? 1.0f : 0.25f),
                std::bit_cast<uint32_t>(frame % 3 == 2 ? 1.0f :
                                       draw % 2 ? 0.25f : 0.75f),
                std::bit_cast<uint32_t>(1.0f)};
            if (gpu.prepared()) {
                WiiUGpu::DrawStorage scratch;
                scratch.streams.push_back(streams[draw % 3]);
                scratch.vertex.assign(vu.begin(), vu.end());
                scratch.fragment.assign(fu.begin(), fu.end());
                gpu.draw_prepared({1, 2, 0}, shader, target, scratch, indices,
                                  nullptr, 1, {});
                // Reusing the returned storage must not change a queued draw.
                scratch.vertex.assign(17, 0);
                scratch.fragment.clear();
            } else {
                gpu.draw({1, 2, 0}, shader, target,
                         std::span<const WiiUGpu::VertexStream>(&streams[draw % 3], 1),
                         indices, vu, fu, {}, {});
            }
        }
        auto pixels = gpu.download(target);
        test::require(std::any_of(pixels.begin(), pixels.end(), [](auto v) {
                          return v != 0 && v != 255;
                      }), "offscreen test renders coloured pixels, not only clears");
        distinct.insert(pixels);
        images.insert(images.end(), pixels.begin(), pixels.end());
    }
    test::require(distinct.size() >= 4, "geometry and uniform changes alter rendered output");
    // The sampled key misses word two. Alternating a triangle and a
    // degenerate triangle must still change the output on every submission.
    std::array<uint32_t, 258> collision{0, 1, 2};
    const auto one = std::bit_cast<uint32_t>(1.0f);
    const std::array<uint32_t, 4> vu{one, one, 0, 0}, fu{one, 0, 0, one};
    // Mix repeated and changing viewport/scissor pairs, a full-target reset
    // and a pass boundary while keeping the pipeline and vertices identical.
    for (int pass = 0; pass < 2; ++pass) {
        gpu.clear(target, {0, 0, 0, 1});
        WiiUGpu::Raster raster{};
        const auto draw = [&](std::array<uint32_t, 4> color) {
            gpu.draw({2, 3, 0}, shader, target, std::span(&streams[2], 1), indices,
                     vu, color, {}, {}, &raster);
        };
        raster.viewport = ViewportDraw{{0, 0, 16, 32}};
        raster.scissor = ScissorDraw{0, 0, 8, 32};
        draw({one, 0, 0, one});
        draw({0, one, 0, one});
        raster.viewport.reset();
        raster.scissor.reset();
        draw({one, 0, 0, one});
        raster.viewport = ViewportDraw{{16, 0, 16, 32}};
        raster.scissor = ScissorDraw{16, 0, 8, 32};
        draw({0, one, 0, one});
        raster.scissor = ScissorDraw{24, 0, 8, 32};
        draw({0, 0, one, one});
        auto pixels = gpu.download(target);
        for (unsigned x = 0; x < 32; ++x) {
            const auto channel = x < 16 ? 0 : x < 24 ? 1 : 2;
            test::require(pixels[(16 * 32 + x) * 4 + channel] == 255,
                          "dynamic GPU state follows the active render pass");
        }
        images.insert(images.end(), pixels.begin(), pixels.end());
    }
    for (int i = 0; i < 4; ++i) {
        collision[2] = i % 2 ? 0 : 2;
        gpu.clear(target, {0, 0, 0, 1});
        gpu.draw({1, 2, 0}, shader, target, std::span(&streams[2], 1), collision,
                 vu, fu, {}, {});
        const auto pixels = gpu.download(target);
        bool red = false;
        for (size_t j = 0; j < pixels.size(); j += 4) red |= pixels[j] != 0;
        test::require(red == (i % 2 == 0), "index lookup checks unsampled bytes");
    }
    // Keep the same immutable indices across draws. A mismatched owner
    // must never cause expanded indices to reuse the other GPU buffer.
    const auto retained = std::make_shared<const std::vector<uint32_t>>(258, 0);
    collision[2] = 2;
    for (int i = 0; i < 4; ++i) {
        const auto visible = i == 2;
        const auto src = visible ? std::span<const uint32_t>(collision)
                                 : std::span<const uint32_t>(*retained);
        gpu.clear(target, {0, 0, 0, 1});
        gpu.draw({1, 2, 0}, shader, target, std::span(&streams[2], 1), src,
                 vu, fu, {}, {}, nullptr, 1, retained);
        const auto pixels = gpu.download(target);
        bool red = false;
        for (size_t j = 0; j < pixels.size(); j += 4) red |= pixels[j] != 0;
        test::require(red == visible, "index owner and span must agree");
    }
    // Exceed the 64 MiB bound. Old decoded owners must be dropped with
    // their buffers even when SDL still holds the submitted GPU commands.
    for (uint32_t i = 0; i < 1300; ++i) {
        if (i % 100 == 0) gpu.clear(target, {0, 0, 0, 1});
        std::vector<uint8_t> bytes(64u << 10, static_cast<uint8_t>(i));
        const float x0 = -1.0f + static_cast<float>(i % 7) * 0.25f;
        const float y1 = -0.5f + static_cast<float>(i % 5) * 0.4f;
        const std::array<float, 6> vertices{x0, -1, 1, -1, x0, y1};
        std::memcpy(bytes.data(), vertices.data(), sizeof(vertices));
        WiiUGpu::VertexStream s;
        s.location = 0;
        s.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
        s.pitch = 8;
        s.cached = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
        constexpr auto one = std::bit_cast<uint32_t>(1.0f);
        const std::array<uint32_t, 4> vu{one, one, 0, 0};
        const std::array<uint32_t, 4> fu{
            std::bit_cast<uint32_t>(static_cast<float>(i % 11) / 10.0f),
            std::bit_cast<uint32_t>(static_cast<float>(i % 13) / 12.0f),
            std::bit_cast<uint32_t>(static_cast<float>(i % 3) / 2.0f), one};
        gpu.draw({1, 2, 0}, shader, target, std::span<const WiiUGpu::VertexStream>(&s, 1),
                 indices, vu, fu, {}, {});
        if (i % 100 == 99) {
            auto pixels = gpu.download(target);
            images.insert(images.end(), pixels.begin(), pixels.end());
        }
    }
    gpu.release(target);
    return images;
}

void check_color_transfer(LatteTranslation shader) {
    shader.ps_sampler_slots.push_back(0);
    shader.fragment_glsl = R"(#version 450
layout(location=0) out vec4 color;
layout(set=2,binding=0) uniform sampler2D image0;
void main() { color = texture(image0, vec2(0.5)); }
)";
    shader.fragment_spirv = compile_latte_stage(shader.fragment_glsl, false);
    WiiUGpu gpu;
    const auto mode = rthread::parse_mode(std::getenv("NWIIU_PREPARED_SUBMIT"));
    if (mode != rthread::Mode::off) gpu.start_submission(mode == rthread::Mode::serial);
    auto target = gpu.create_target(4, 4);
    constexpr std::array<uint8_t, 4> texel{128, 145, 204, 64};
    WiiUGpu::VertexStream stream{};
    stream.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    stream.pitch = 8;
    constexpr std::array<float, 6> triangle{-1, -1, 3, -1, -1, 3};
    stream.data.resize(sizeof(triangle));
    std::memcpy(stream.data.data(), triangle.data(), sizeof(triangle));
    constexpr std::array<uint32_t, 3> indices{0, 1, 2};
    constexpr auto one = std::bit_cast<uint32_t>(1.0f);
    constexpr std::array<uint32_t, 4> uniforms{one, one, 0, 0};
    for (bool srgb : {false, true}) {
        auto texture = gpu.create_texture(1, 1, texel, srgb);
        gpu.clear(target, {0, 0, 0, 0});
        gpu.draw({3, 4, 0}, shader, target, std::span(&stream, 1), indices,
                 uniforms, uniforms, {}, std::span(&texture, 1));
        auto pixels = gpu.download(target);
        test::require(pixels.size() == 64 && pixels[3] == texel[3], "sampling preserves alpha");
        test::require(srgb ? (pixels[0] >= 54 && pixels[0] <= 56) : pixels[0] == 128,
                      "only sRGB textures decode before filtering");
        scan_convert_rgba8(scan_transfer(0x19, srgb ? 0x41a : 0x1a), pixels.data(), 16);
        for (size_t i = 0; i < pixels.size(); ++i) {
            test::require(std::abs(int(pixels[i]) - int(texel[i % 4])) <= 2,
                          "scan encoding round-trips RGB and alpha");
        }
        gpu.release(texture);
    }
    // A cutout must leave the background untouched. Change the threshold
    // without changing the shader, texture or pipeline, then restore it.
    shader.fragment_glsl = R"(#version 450
layout(location=0) out vec4 outColor0;
layout(set=2,binding=0) uniform sampler2D image0;
layout(std140,set=3,binding=0) uniform PsRegs { vec4 alphaRef; };
void main() { outColor0 = texture(image0, vec2(0.5));
)" + latte_alpha_discard(4) + "}\n";
    shader.fragment_spirv = compile_latte_stage(shader.fragment_glsl, false);
    auto leaf = gpu.create_texture(1, 1, texel, false);
    for (const float cutoff : {0.5f, 0.0f, 0.5f}) {
        const std::array<uint32_t, 4> ref{std::bit_cast<uint32_t>(cutoff), 0, 0, 0};
        gpu.clear(target, {0, 1, 0, 1});
        gpu.draw({3, 6, 0}, shader, target, std::span(&stream, 1), indices,
                 uniforms, ref, {}, std::span(&leaf, 1));
        auto pixels = gpu.download(target);
        test::require(pixels[1] == (cutoff > 0 ? 255 : texel[1]) &&
                      pixels[3] == (cutoff > 0 ? 255 : texel[3]), "GX2 cutout alpha test");
    }
    gpu.release(leaf);
    // A single image, sampled beyond the right edge. Repeating must
    // return the left red texel, clamping must keep the right green one.
    // Change the sampler without changing the texture or pipeline key.
    shader.fragment_glsl = R"(#version 450
layout(location=0) out vec4 color;
layout(set=2,binding=0) uniform sampler2D image0;
void main() { color = texture(image0, vec2(1.25, 0.5)); }
)";
    shader.fragment_spirv = compile_latte_stage(shader.fragment_glsl, false);
    constexpr std::array<uint8_t, 8> pair{255, 0, 0, 255, 0, 255, 0, 255};
    auto strip = gpu.create_texture(2, 1, pair);
    for (const auto mode : {SamplerClamp::wrap, SamplerClamp::clamp_last,
                            SamplerClamp::mirror, SamplerClamp::wrap}) {
        strip.sampler = gpu.pixel_sampler(static_cast<uint32_t>(mode));
        gpu.clear(target, {0, 0, 0, 0});
        gpu.draw({3, 5, 0}, shader, target, std::span(&stream, 1), indices,
                 uniforms, uniforms, {}, std::span(&strip, 1));
        const auto pixels = gpu.download(target);
        const bool wrap = mode == SamplerClamp::wrap;
        test::require(pixels.size() == 64 && pixels[0] == (wrap ? 255 : 0) &&
                          pixels[1] == (wrap ? 0 : 255),
                      "each draw must use its bound sampler on a shared image");
    }
    gpu.release(strip);
    gpu.release(target);
}
} // namespace

static void check_draw_bindings() {
    SdlDrawBindings cache(true);
    int tokens[6]{};
    auto buffer = [&](int i) { return reinterpret_cast<SDL_GPUBuffer*>(&tokens[i]); };
    SDL_GPUBufferBinding vb[]{{buffer(0), 0}, {buffer(1), 4}, {buffer(2), 8}};
    SDL_GPUBufferBinding ib{buffer(3), 0};
    unsigned vertex_calls{}, index_calls{}, begin{}, length{};
    auto send = [&] {
        cache.geometry(vb, ib, [&](uint32_t first, const auto* data, uint32_t count) {
            test::require(data == vb + first, "correct vertex binding slice");
            ++vertex_calls;
            begin = first;
            length = count;
        }, [&](const auto*) { ++index_calls; });
    };
    send();
    send();
    test::require(vertex_calls == 1 && length == 3 && index_calls == 1, "reuse unchanged draw");
    vb[1].offset += 4;
    send();
    test::require(vertex_calls == 2 && begin == 1 && length == 1 && index_calls == 1,
                  "one vertex slot at a different offset");
    ib.offset = 16;
    send();
    test::require(index_calls == 2 && vertex_calls == 2, "same index buffer at new offset");
    vb[0].buffer = buffer(4);
    vb[2].buffer = buffer(5);
    send();
    test::require(vertex_calls == 3 && !begin && length == 3, "disjoint slot changes");

    SDL_GPUTextureSamplerBinding sampled[]{{reinterpret_cast<SDL_GPUTexture*>(&tokens[0]),
                                            reinterpret_cast<SDL_GPUSampler*>(&tokens[1])}};
    unsigned calls = 0;
    auto apply = [&](uint32_t, const auto*, uint32_t) { ++calls; };
    cache.samplers(true, sampled, apply);
    cache.samplers(false, sampled, apply);
    cache.samplers(false, sampled, apply);
    sampled[0].sampler = reinterpret_cast<SDL_GPUSampler*>(&tokens[2]);
    cache.samplers(false, sampled, apply);
    test::require(calls == 3, "stage and sampler identity are distinct");
    cache.reset();
    send();
    cache.samplers(false, sampled, apply);
    test::require(vertex_calls == 4 && index_calls == 3 && calls == 4, "full bind on new pass");
}

static void check_event_pump() {
    SdlEventPump pump(true);
    auto empty = [] { return false; };
    test::require(pump.due(0, empty) && !pump.due(1, empty), "coalesce consecutive budgets");
    pump.presented();
    test::require(pump.due(2, empty) && !pump.due(2'000'001, empty) &&
                  pump.due(2'000'002, empty), "new frame and bounded polling during loads");
    test::require(pump.due(2'000'003, [] { return true; }), "queued input bypasses timer");
    SDL_Event event{};
    event.type = SDL_EVENT_QUIT;
    test::require(SDL_PushEvent(&event) && pump.due() && SDL_HasEvent(SDL_EVENT_QUIT),
                  "queued quit is still available");
    SDL_FlushEvent(SDL_EVENT_QUIT);
}

static void check_scan_upload() {
    auto* window = SDL_CreateWindow("Scan upload test", 65, 19, SDL_WINDOW_HIDDEN);
    test::require(window != nullptr, "hidden scan window");
    auto* renderer = SDL_CreateRenderer(window, "metal");
    test::require(renderer != nullptr, "Metal scan renderer");
    for (int width : {65, 854, 1280}) {
        constexpr int height = 19;
        auto* target = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                         SDL_TEXTUREACCESS_TARGET, width, height);
        test::require(target && SDL_SetRenderTarget(renderer, target), "scan readback target");
        for (bool streaming : {false, true}) {
            auto* texture = create_scan_texture(renderer, width, height, streaming);
            test::require(texture && SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE),
                          "unblended scan texture");
            test::require(!upload_scan_rgba8(texture, {}, streaming), "reject truncated image");
            std::vector<uint8_t> pixels(width * height * 4);
            for (int frame : {0, 1, 2}) {
                for (size_t i = 0; i < pixels.size(); ++i)
                    pixels[i] = static_cast<uint8_t>(i * 29 + frame * 73);
                if (streaming && frame != 0) {
                    const auto transfer = frame == 1 ? ScanTransfer::encode : ScanTransfer::decode;
                    test::require(try_stream_rgba8(texture,
                        [&](uint8_t* dst, size_t first, size_t count) {
                            stage_scan(transfer, pixels.data() + first * 4, dst, count);
                        }), "write converted scan directly into the streaming texture");
                    scan_convert_rgba8(transfer, pixels.data(), pixels.size() / 4);
                } else {
                    test::require(upload_scan_rgba8(texture, pixels, streaming), "upload scan");
                }
                test::require(SDL_RenderTexture(renderer, texture, nullptr, nullptr),
                              "draw scan");
                auto* shot = SDL_RenderReadPixels(renderer, nullptr);
                test::require(shot && shot->w == width && shot->h == height, "read scan image");
                std::vector<uint8_t> result(pixels.size());
                test::require(SDL_ConvertPixels(width, height, shot->format, shot->pixels,
                                              shot->pitch, SDL_PIXELFORMAT_RGBA32,
                                              result.data(), width * 4) && result == pixels,
                              "Metal scan bytes including alpha");
                SDL_DestroySurface(shot);
            }
            SDL_DestroyTexture(texture);
        }
        SDL_SetRenderTarget(renderer, nullptr);
        SDL_DestroyTexture(target);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
}

int main() {
    // Opt in explicitly: a green CPU-only CTest run must not imply GPU coverage.
    if (std::getenv("NWIIU_GPU_RENDER_TEST") == nullptr) {
        std::puts("SKIP: set NWIIU_GPU_RENDER_TEST=1 for actual GPU rendering");
        return 77;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    check_draw_bindings();
    check_event_pump();
    check_scan_upload();
    LatteTranslation shader;
    shader.vertex_glsl = R"(#version 450
layout(location=0) in vec2 position;
layout(set=1,binding=0) uniform VS { vec4 transform; } v;
void main() { gl_Position = vec4(position * v.transform.xy + v.transform.zw, 0.5, 1); }
)";
    shader.vertex_spirv = compile_latte_stage(shader.vertex_glsl, true);
    shader.fragment_spirv = compile(R"(#version 450
layout(location=0) out vec4 color;
layout(set=3,binding=0) uniform PS { vec4 color; } p;
void main() { color = p.color; }
)", shaderc_fragment_shader);
    setenv("NWIIU_MP10_PREWARM", "0", 1);
    setenv("NWIIU_RESIDENT_SLAB", "0", 1);
    const auto transient = render(shader, false);
    test::require(transient == render(shader, true),
                  "resident and transient paths render byte-identical changed scenes");
    setenv("NWIIU_RESIDENT_SLAB", "1", 1);
    test::require(transient == render(shader, true), "slab offsets render byte-identical scenes");
    auto pattern = (std::filesystem::temp_directory_path() / "mp10-stages-XXXXXX").string();
    test::require(mkdtemp(pattern.data()) != nullptr, "private stage directory");
    setenv("NWIIU_USER_DIR", pattern.c_str(), 1);
    setenv("NWIIU_MP10_PREWARM", "1", 1);
    const auto log = std::filesystem::path(pattern) / "mp10-metal-v1/stages.bin";
    check_color_transfer(shader);
    const auto bytes = std::filesystem::file_size(log);
    test::require(bytes > shader.vertex_glsl.size(), "record Metal stage sources");
    check_color_transfer(shader);
    test::require(std::filesystem::file_size(log) == bytes, "avoid duplicate records");
    std::filesystem::resize_file(log, bytes - 1);
    check_color_transfer(shader);
    test::require(std::filesystem::file_size(log) == bytes - 1, "preserve incomplete journal");
    std::filesystem::remove_all(pattern);
    SDL_Quit();
}

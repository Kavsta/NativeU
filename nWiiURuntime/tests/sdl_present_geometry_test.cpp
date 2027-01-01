#include "runtime/sdl_present_geometry.h"
#include "test_support.h"

#include <SDL3/SDL.h>
#include <cstdlib>
#include <SDL3/SDL_timer.h>
#include <cmath>
#include <string>
#include <initializer_list>

using namespace nwii::runtime::present_geometry;

static bool near(float a, float b) {
    return std::abs(a - b) < 0.01f;
}

static void require_rect(SDL_FRect actual, SDL_FRect expected, const char* message) {
    test::require(near(actual.x, expected.x) && near(actual.y, expected.y) &&
                  near(actual.w, expected.w) && near(actual.h, expected.h), message);
}

static void test_present_capture() {
    auto* frame = SDL_CreateSurface(1, 1, SDL_PIXELFORMAT_RGBA32);
    test::require(frame && SDL_WriteSurfacePixel(frame, 0, 0, 48, 177, 203, 0),
                  "create a coloured pixel with zero alpha");
    const auto file = "opaque-window-" + std::to_string(SDL_GetTicksNS()) + ".bmp";
    for (const bool transparent : {false, true}) {
        test::require(save_present_bmp(frame, transparent ? SDL_WINDOW_TRANSPARENT : 0,
                                       file.c_str()), "save presentation");
        auto* saved = SDL_LoadBMP(file.c_str());
        SDL_RemovePath(file.c_str());
        Uint8 r{}, g{}, b{}, a{};
        test::require(saved && SDL_ReadSurfacePixel(saved, 0, 0, &r, &g, &b, &a) &&
                          r == 48 && g == 177 && b == 203 && a == (transparent ? 0 : 255),
                      "capture matches window opacity without modifying the original");
        SDL_DestroySurface(saved);
    }
    SDL_DestroySurface(frame);
}

// wp6b: a guest scan buffer whose 3D area carries alpha 0 (synthetic 2x1:
// one zero-alpha scene pixel, one opaque UI pixel) must dump as the scanout
// shows it (RGB, opaque); NWIIU_FRAME_DUMP_ALPHA=1 keeps the raw alpha.
static void test_scan_dump_alpha() {
    test::require(!frame_dump_keep_alpha(nullptr) && !frame_dump_keep_alpha("") &&
                      !frame_dump_keep_alpha("0") && !frame_dump_keep_alpha("10") &&
                      frame_dump_keep_alpha("1"),
                  "NWIIU_FRAME_DUMP_ALPHA: only an exact 1 keeps the alpha");
    auto* frame = SDL_CreateSurface(2, 1, SDL_PIXELFORMAT_RGBA32);
    test::require(frame && SDL_WriteSurfacePixel(frame, 0, 0, 70, 160, 40, 0) &&
                      SDL_WriteSurfacePixel(frame, 1, 0, 20, 20, 30, 255),
                  "synthetic scan buffer");
    const auto file = "scan-dump-" + std::to_string(SDL_GetTicksNS()) + ".bmp";
    for (const bool keep : {false, true}) {
        test::require(save_scan_bmp(frame, keep, file.c_str()), "save scan dump");
        auto* saved = SDL_LoadBMP(file.c_str());
        SDL_RemovePath(file.c_str());
        Uint8 r{}, g{}, b{}, a{}, r1{}, g1{}, b1{}, a1{};
        test::require(saved && SDL_ReadSurfacePixel(saved, 0, 0, &r, &g, &b, &a) &&
                          SDL_ReadSurfacePixel(saved, 1, 0, &r1, &g1, &b1, &a1),
                      "read the dump back");
        test::require(r == 70 && g == 160 && b == 40 && a == (keep ? 0 : 255),
                      "zero-alpha scene pixel: RGB kept, opaque unless raw alpha is asked for");
        test::require(r1 == 20 && g1 == 20 && b1 == 30 && a1 == 255, "opaque UI pixel unchanged");
        test::require(keep == SDL_ISPIXELFORMAT_ALPHA(saved->format),
                      "default dump has no alpha channel a viewer could honour");
        SDL_DestroySurface(saved);
    }
    Uint8 r{}, g{}, b{}, a{};
    test::require(SDL_ReadSurfacePixel(frame, 0, 0, &r, &g, &b, &a) && a == 0,
                  "the guest pixels are not modified");
    SDL_DestroySurface(frame);
}

// Opt in on a host with a real GPU and window server. On SDL 3.4.20
// the first grow asserted in SDL_SetGPUViewport before synchronization.
#if SDL_VERSION_ATLEAST(3, 4, 0)
static void test_gpu_resize() {
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
    test::require(SDL_Init(SDL_INIT_VIDEO), "initialize video");
    auto* window = SDL_CreateWindow("Presentation resize test", 320, 180,
                                    SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE);
    test::require(window, "create test window");
    auto* device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_SPIRV |
                                      SDL_GPU_SHADERFORMAT_DXIL, true, nullptr);
    test::require(device, "create validation device");
    auto* renderer = SDL_CreateGPURenderer(device, window);
    test::require(renderer, "create GPU renderer");
    GpuWindowSize size;
    test::require(SDL_GetRenderOutputSize(renderer, &size.width, &size.height), "initial pixels");
    auto* source = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888,
                                     SDL_TEXTUREACCESS_TARGET, 320, 180);
    test::require(source, "create source target");
    bool grew = false;
    for (int width : {320, 480, 256, 480, 480}) {
        test::require(SDL_SetWindowSize(window, width, width * 9 / 16) && SDL_SyncWindow(window),
                      "resize test window");
        SDL_PumpEvents();
        int w{}, h{};
        test::require(SDL_SetRenderTarget(renderer, source) && SDL_RenderClear(renderer) &&
                      SDL_SetRenderTarget(renderer, nullptr) && SDL_GetRenderOutputSize(renderer, &w, &h),
                      "switch to window target");
        grew |= w > size.width;
        test::require(size.synchronize(renderer, w, h) && !size.changed(w, h), "sync drawable");
        auto dest = tv(w, h);
        test::require(SDL_RenderClear(renderer) && SDL_RenderTexture(renderer, source, nullptr, &dest) &&
                      SDL_RenderPresent(renderer), "draw resized window");
    }
    test::require(grew, "window actually grew");
    SDL_DestroyTexture(source);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyGPUDevice(device);
    SDL_DestroyWindow(window);
    SDL_Quit();
}
#endif

// asa: TV + GamePad split layouts share one scale and stay inside the window.
static void test_split_layouts() {
    // 1280x1440 window: the stacked pair (16:9 over 854x480) fills the width exactly.
    const auto st = split(true, 1280, 1440, 854, 480);
    require_rect(st.tv, {0, (1440 - 720 - 1280 * 480.0f / 854) / 2, 1280, 720}, "stacked TV fills the width");
    test::require(near(st.pad.y, st.tv.y + st.tv.h) && near(st.pad.w, 1280) &&
                      near(st.pad.h, 1280 * 480.0f / 854), "stacked GamePad sits under the TV at the same width");
    // A wide 3900x1080 window (wider than the 16:9 + 854:480 pair): side by side, height-bound.
    const auto sd = split(false, 3900, 1080, 854, 480);
    test::require(near(sd.tv.h, 1080) && near(sd.pad.h, 1080) && near(sd.tv.w, 1920) &&
                      near(sd.pad.x, sd.tv.x + sd.tv.w) && near(sd.tv.x, 3900 - sd.pad.x - sd.pad.w) &&
                      sd.tv.x >= 0, "side by side: one height, GamePad right of the TV, centred");
    // A wide window for stacked: height-bound, horizontally centred.
    const auto sw = split(true, 3000, 1000, 854, 480);
    test::require(near(sw.tv.h + sw.pad.h, 1000) && near(sw.tv.x, (3000 - sw.tv.w) / 2) && sw.tv.y >= -0.01f,
                  "stacked in a wide window is height-bound and centred");
    // Unknown GamePad size: the DRC's 854x480.
    const auto unknown = split(true, 1280, 1440, 0, 0);
    require_rect(unknown.pad, st.pad, "missing GamePad size uses 854x480");
    const auto none = split(true, 0, 100, 854, 480);
    test::require(none.tv.w == 0 && none.pad.w == 0, "no output: empty rectangles");
}

int main() {
    test_split_layouts();
    GpuWindowSize initial{640, 360};
    test::require(!initial.changed(640, 360) && !initial.changed(0, 0) &&
                  initial.changed(960, 360) && initial.changed(640, 240),
                  "recognize backing pixel changes and ignore zero-sized outputs");
#if SDL_VERSION_ATLEAST(3, 4, 0)
    if (SDL_GetHintBoolean("NWIIU_TEST_GPU_RESIZE", false)) test_gpu_resize();
#endif
    test_present_capture();
    test_scan_dump_alpha();
    test::require(window_presentable(SDL_WINDOW_INPUT_FOCUS),
                  "focused window can present");
    test::require(window_presentable(SDL_WINDOW_FULLSCREEN),
                  "visible fullscreen window can present without focus");
    for (auto flag : {SDL_WINDOW_OCCLUDED, SDL_WINDOW_HIDDEN, SDL_WINDOW_MINIMIZED}) {
        test::require(!window_presentable(SDL_WINDOW_FULLSCREEN | flag),
                      "covered or hidden fullscreen window skips presentation");
        test::require(!window_presentable(flag | SDL_WINDOW_INPUT_FOCUS),
                      "focus cannot override the visibility flags");
    }
    require_rect(tv(1920, 1080), {0, 0, 1920, 1080}, "16:9 fills the drawable");
    const auto laptop = tv(1440, 900);
    require_rect(laptop, {0, 45, 1440, 810}, "16:10 adds even bars above and below");
    const auto ultrawide = tv(2560, 1080);
    require_rect(ultrawide, {320, 0, 1920, 1080}, "ultrawide adds even bars on both sides");
    require_rect(tv(0, 900), {}, "empty drawable produces an empty picture");

    for (uint32_t scale : {1u, 2u, 3u}) {
        require_rect(fit(1440, 900, 1280 * scale, 720 * scale), laptop,
                     "native and upscaled texture sizes fit the same area");
    }

    for (auto picture : {laptop, ultrawide}) {
        const auto inset = gamepad_inset(picture, 854, 480);
        test::require(near(inset.x + inset.w, picture.x + picture.w) &&
                      near(inset.y + inset.h, picture.y + picture.h) &&
                      near(inset.w * 480.0f / 854.0f, inset.h),
                      "GamePad keeps its shape inside the TV lower-right corner");
    }
    require_rect(fit(854, 640, 854, 480), {0, 80, 854, 480},
                 "separate GamePad still fits its own window");
}

#pragma once

#include "runtime/cafe_runtime.h"
#include "runtime/env_cache.h"
#include "runtime/pad_popup.h"
#include "runtime/pad_script.h"
#include "runtime/sdl_present_geometry.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string_view>
#include <vector>

namespace nwii::runtime {

// The values are the macOS GamePad menu tags (mac_menu_controls.cpp): new layouts go last.
// stacked / side (asa 2026-12-31): TV and GamePad share the window at one scale.
enum class GamePadLayout { corner, popup, hidden, stacked, side };

// The start layout. NWIIU_DRC_PRESENT unset (or "0") = hidden; set = shown, in
// the NWIIU_DRC_LAYOUT word's layout ("stacked", "side", "window"; a title
// profile row, since the app launcher always sets DRC_PRESENT=1) or, without
// it, the corner inset. DRC_PRESENT may name the layout itself too.
inline GamePadLayout gamepad_layout_from_env(const char* present, const char* layout) {
    if (present == nullptr || std::string_view(present) == "0") return GamePadLayout::hidden;
    const auto named = [](std::string_view word, GamePadLayout fallback) {
        if (word == "stacked") return GamePadLayout::stacked;
        if (word == "side") return GamePadLayout::side;
        if (word == "window" || word == "popup") return GamePadLayout::popup;
        if (word == "corner") return GamePadLayout::corner;
        return fallback;
    };
    const auto chosen = named(present, GamePadLayout::corner);
    if (chosen != GamePadLayout::corner || layout == nullptr) return chosen;
    return named(layout, GamePadLayout::corner);
}

// Touch is tied to the displayed scan rectangle, independent of GPU work.
class SdlGamePadDisplay {
public:
    explicit SdlGamePadDisplay(CafeRuntime& cafe) : cafe_(cafe) {}

    void initialize(SDL_Window* tv, SDL_Renderer* renderer, GamePadLayout layout) {
        tv_ = tv;
        tv_renderer_ = renderer;
        set_layout(layout);
    }

    void shutdown() {
        cancel_touch();
        close_popup();
        visible_window_ = nullptr;
    }

    void cycle_layout() {
        switch (layout_) {
        // F1 keeps its old corner -> window -> hidden cycle; stacked / side come from the
        // menu or NWIIU_DRC_LAYOUT and step on to the window.
        case GamePadLayout::corner: set_layout(GamePadLayout::popup); break;
        case GamePadLayout::stacked:
        case GamePadLayout::side: set_layout(GamePadLayout::popup); break;
        case GamePadLayout::popup: set_layout(GamePadLayout::hidden); break;
        case GamePadLayout::hidden: set_layout(GamePadLayout::corner); break;
        }
    }

    void select_layout(GamePadLayout layout) {
        if (popped_ || layout_ != layout) set_layout(layout);  // (picking the shown layout ends a pop-up)
    }

    GamePadLayout layout() const { return layout_; }

    // asa-look: the GamePad panel popped up (NWIIU_PAD_POPUP's hold, cafe_runtime): the GamePad picture centred over
    // the TV picture at 80 % of the window; the TV picture takes the whole window meanwhile. Any layout pops up (the
    // separate window and hidden ones through the in-window picture); the next toggle restores the layout it had.
    void toggle_popped() {
        if (!popped_) {
            restore_layout_ = layout_;
            if (!in_window()) set_layout(GamePadLayout::corner);
            cancel_touch();
            popped_ = true;
        } else {
            popped_ = false;
            cancel_touch();
            if (restore_layout_ != layout_) set_layout(restore_layout_);
        }
        if (NWII_CACHED_GETENV("NWIIU_DRC_TOUCH_TRACE") || NWII_CACHED_GETENV("NWIIU_PAD_POPUP_TRACE")) {
            std::fprintf(stderr, "DRC-POPPED %d layout=%s\n", int(popped_), layout_name());
        }
    }
    bool popped() const { return popped_; }

    bool focused() const {
        const auto focused = SDL_GetKeyboardFocus();
        return focused && (focused == tv_ || focused == popup_);
    }

    bool visible() const { return layout_ != GamePadLayout::hidden; }

    // The GamePad is drawn inside the TV window (corner, stacked, side).
    bool in_window() const {
        return layout_ == GamePadLayout::corner || layout_ == GamePadLayout::stacked ||
               layout_ == GamePadLayout::side;
    }

    // Where the TV picture goes in the TV window: the whole 16:9 fit, or the
    // TV half of a stacked / side split (sized for the last GamePad scan).
    SDL_FRect tv_rect(int output_width, int output_height) const {
        if (popped_) return present_geometry::tv(output_width, output_height);
        if (layout_ == GamePadLayout::stacked || layout_ == GamePadLayout::side) {
            return present_geometry::split(layout_ == GamePadLayout::stacked, output_width,
                                           output_height, pad_width_, pad_height_).tv;
        }
        return present_geometry::tv(output_width, output_height);
    }

    void clear_touch_area() {
        if (visible_window_) {
            cancel_touch();
            visible_window_ = nullptr;
        }
    }

    bool handle(const SDL_Event& event) {
        switch (event.type) {
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (popup_ && event.window.windowID == SDL_GetWindowID(popup_)) {
                set_layout(GamePadLayout::corner);
            }
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_HIDDEN:
        case SDL_EVENT_WINDOW_MINIMIZED:
        case SDL_EVENT_WINDOW_OCCLUDED:
            if (drag_window_ != 0 && drag_window_ == event.window.windowID) cancel_touch();
            break;
        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_SHOWN:
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            if (popup_ && event.window.windowID == SDL_GetWindowID(popup_)) {
                popup_dirty_ = true;
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.button == SDL_BUTTON_LEFT) {
                return pointer(event.button.windowID, event.button.x, event.button.y,
                               event.type == SDL_EVENT_MOUSE_BUTTON_UP, false,
                               event.button.timestamp);
            }
            break;
        case SDL_EVENT_MOUSE_MOTION:
            return pointer(event.motion.windowID, event.motion.x, event.motion.y, false, true,
                           event.motion.timestamp);
        default:
            break;
        }
        return false;
    }

    bool draw_corner(SDL_Texture* scan, uint32_t width, uint32_t height,
                     const SDL_FRect& tv_rect, int output_width, int output_height) {
        if (!in_window() || !scan) return true;
        if (width != 0 && height != 0) {
            pad_width_ = width;
            pad_height_ = height;
        }
        SDL_FRect rect = layout_ == GamePadLayout::corner
            ? present_geometry::gamepad_inset(tv_rect, width, height)
            : present_geometry::split(layout_ == GamePadLayout::stacked, output_width,
                                      output_height, width, height).pad;
        if (popped_) {
            const padpopup::Rect r = padpopup::popped_rect(width, height, float(output_width),
                                                           float(output_height));
            rect = {r.x, r.y, r.w, r.h};
        }
        if (rect.w <= 0 || rect.h <= 0) return true;
        if (!SDL_RenderTexture(tv_renderer_, scan, nullptr, &rect)) {
            return false;
        }
        if (popped_ && !draw_pointer(rect)) return false;
        show_touch_area(tv_, rect, output_width, output_height);
        return true;
    }

    // input-lib2 (NWIIU_PAD_POINTER): over the popped panel, the dot where the guest got its last touch (yellow,
    // fading) and the pointer's cursor (a white cross, dark edge) on top. Nothing without the word.
    bool draw_pointer(const SDL_FRect& rect) {
        if (!cafe_.pad_pointer_enabled()) return true;
        const CafeRuntime::PadPointerView v = cafe_.pad_pointer_view();
        if (!(v.mark_alpha > 0.0f) && !v.cursor) return true;
        SDL_BlendMode previous = SDL_BLENDMODE_NONE;
        SDL_GetRenderDrawBlendMode(tv_renderer_, &previous);
        Uint8 r = 0, g = 0, b = 0, a = 0;
        SDL_GetRenderDrawColor(tv_renderer_, &r, &g, &b, &a);
        bool ok = SDL_SetRenderDrawBlendMode(tv_renderer_, SDL_BLENDMODE_BLEND);
        const float s = std::max(6.0f, rect.h / 36.0f);  // arm length
        const auto at = [&](float u, float w) { return SDL_FPoint{rect.x + std::clamp(u, 0.0f, 1.0f) * rect.w,
                                                                  rect.y + std::clamp(w, 0.0f, 1.0f) * rect.h}; };
        if (v.mark_alpha > 0.0f) {
            const SDL_FPoint c = at(v.mark_u, v.mark_v);
            const SDL_FRect dot{c.x - s * 0.5f, c.y - s * 0.5f, s, s};
            ok = ok && SDL_SetRenderDrawColor(tv_renderer_, 255, 216, 26,
                                              Uint8(std::lround(std::clamp(v.mark_alpha, 0.0f, 1.0f) * 255.0f))) &&
                 SDL_RenderFillRect(tv_renderer_, &dot);
        }
        if (v.cursor) {
            const SDL_FPoint c = at(v.u, v.v);
            const float t = std::max(2.0f, s / 4.0f);  // arm thickness
            const SDL_FRect edge[2] = {{c.x - s - 1, c.y - t / 2 - 1, 2 * s + 2, t + 2},
                                       {c.x - t / 2 - 1, c.y - s - 1, t + 2, 2 * s + 2}};
            const SDL_FRect arm[2] = {{c.x - s, c.y - t / 2, 2 * s, t}, {c.x - t / 2, c.y - s, t, 2 * s}};
            ok = ok && SDL_SetRenderDrawColor(tv_renderer_, 0, 0, 0, 200) && SDL_RenderFillRect(tv_renderer_, &edge[0]) &&
                 SDL_RenderFillRect(tv_renderer_, &edge[1]) && SDL_SetRenderDrawColor(tv_renderer_, 255, 255, 255, 255) &&
                 SDL_RenderFillRect(tv_renderer_, &arm[0]) && SDL_RenderFillRect(tv_renderer_, &arm[1]);
        }
        SDL_SetRenderDrawBlendMode(tv_renderer_, previous);
        SDL_SetRenderDrawColor(tv_renderer_, r, g, b, a);
        return ok;
    }

    // pushmo 12-31 (NWIIU_DRC_TV_TOUCH=1, default off): for titles whose GamePad shows the TV picture
    // (mirror titles), a click on the TV picture is GamePad touch while the GamePad itself is hidden.
    // The TV rectangle maps to the whole touch panel. Corner / popup layouts keep their own touch area.
    void set_tv_touch(bool on) {
        if (tv_touch_ != on && layout_ == GamePadLayout::hidden) clear_touch_area();
        tv_touch_ = on;
    }

    bool tv_touch() const { return tv_touch_; }

    void draw_tv_touch(const SDL_FRect& tv_rect, int output_width, int output_height) {
        if (!tv_touch_ || layout_ != GamePadLayout::hidden) return;
        if (tv_rect.w <= 0 || tv_rect.h <= 0 || output_width <= 0 || output_height <= 0) return;
        show_touch_area(tv_, tv_rect, output_width, output_height);
    }

    void present_popup(SDL_Texture* scan, uint32_t width, uint32_t height,
                       const std::vector<uint8_t>& pixels, uint64_t revision) {
        if (!popup_ || !scan || width == 0 || height == 0 ||
            (!popup_dirty_ && uploaded_revision_ == revision) ||
            !present_geometry::window_presentable(SDL_GetWindowFlags(popup_))) {
            return;
        }
        if (!popup_texture_ || width != popup_width_ || height != popup_height_) {
            SDL_DestroyTexture(popup_texture_);
            popup_texture_ = SDL_CreateTexture(popup_renderer_, SDL_PIXELFORMAT_RGBA32,
                                               SDL_TEXTUREACCESS_STREAMING, width, height);
            if (!popup_texture_) {
                popup_failed("create scan texture");
                return;
            }
            SDL_SetTextureBlendMode(popup_texture_, SDL_BLENDMODE_NONE);
            SDL_SetTextureScaleMode(popup_texture_, SDL_SCALEMODE_LINEAR);
            popup_width_ = width;
            popup_height_ = height;
            uploaded_revision_ = 0;
        }
        if (uploaded_revision_ != revision) {
            if (!upload(scan, width, height, pixels)) {
                popup_failed("upload scan");
                return;
            }
            uploaded_revision_ = revision;
        }

        int output_width = 0, output_height = 0;
        if (!SDL_GetRenderOutputSize(popup_renderer_, &output_width, &output_height) ||
            output_width <= 0 || output_height <= 0) {
            return;
        }
        const SDL_FRect rect = present_geometry::fit(output_width, output_height, width, height);
        if (!SDL_SetRenderDrawColor(popup_renderer_, 0, 0, 0, 255) ||
            !SDL_RenderClear(popup_renderer_) ||
            !SDL_RenderTexture(popup_renderer_, popup_texture_, nullptr, &rect) ||
            !SDL_RenderPresent(popup_renderer_)) {
            popup_failed("present scan");
            return;
        }
        popup_dirty_ = false;
        show_touch_area(popup_, rect, output_width, output_height);
    }

private:
    void set_layout(GamePadLayout layout) {
        popped_ = false;  // a layout chosen (menu, F1, the restore) is shown as it is
        cancel_touch();
        visible_window_ = nullptr;
        close_popup();
        layout_ = layout;
        if (layout_ != GamePadLayout::popup) {
            trace_layout();
            return;
        }
        // SDL textures belong to one renderer. The popup gets its own scan texture.
        popup_ = SDL_CreateWindow("Wii U GamePad", 854, 480,
                                  SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (popup_) {
            popup_renderer_ = SDL_CreateRenderer(popup_, SDL_GetRendererName(tv_renderer_));
        }
        if (!popup_renderer_) {
            popup_failed("open window");
            return;
        }
        SDL_SetRenderVSync(popup_renderer_, 0);
        popup_dirty_ = true;
        trace_layout();
    }

    const char* layout_name() const {
        switch (layout_) {
        case GamePadLayout::corner: return "corner";
        case GamePadLayout::popup: return "popup";
        case GamePadLayout::hidden: return "hidden";
        case GamePadLayout::stacked: return "stacked";
        case GamePadLayout::side: return "side";
        }
        return "hidden";
    }

    void trace_layout() const {
        if (NWII_CACHED_GETENV("NWIIU_DRC_TOUCH_TRACE")) {
            std::fprintf(stderr, "DRC-LAYOUT %s\n", layout_name());
        }
    }

    void popup_failed(const char* operation) {
        SDL_Log("GamePad popup could not %s: %s", operation, SDL_GetError());
        set_layout(GamePadLayout::corner);
    }

    void close_popup() {
        if (popup_) {
            SDL_DestroyTexture(popup_texture_);
            SDL_DestroyRenderer(popup_renderer_);
            SDL_DestroyWindow(popup_);
        }
        popup_texture_ = nullptr;
        popup_renderer_ = nullptr;
        popup_ = nullptr;
        uploaded_revision_ = 0;
    }

    bool upload(SDL_Texture* scan, uint32_t width, uint32_t height,
                const std::vector<uint8_t>& pixels) {
        if (pixels.size() == static_cast<size_t>(width) * height * 4) {
            return SDL_UpdateTexture(popup_texture_, nullptr, pixels.data(), width * 4);
        }
        // Legacy SDL render targets have no CPU copy. Read back only for popup.
        SDL_Texture* previous = SDL_GetRenderTarget(tv_renderer_);
        if (!SDL_SetRenderTarget(tv_renderer_, scan)) return false;
        SDL_Surface* shot = SDL_RenderReadPixels(tv_renderer_, nullptr);
        const bool restored = SDL_SetRenderTarget(tv_renderer_, previous);
        SDL_Surface* rgba = shot && shot->format != SDL_PIXELFORMAT_RGBA32
                              ? SDL_ConvertSurface(shot, SDL_PIXELFORMAT_RGBA32) : shot;
        const bool result = restored && rgba &&
                            SDL_UpdateTexture(popup_texture_, nullptr, rgba->pixels, rgba->pitch);
        if (rgba != shot) SDL_DestroySurface(rgba);
        SDL_DestroySurface(shot);
        return result;
    }

    void show_touch_area(SDL_Window* window, SDL_FRect rect, int width, int height) {
        visible_window_ = window;
        // The same fractions apply to drawable pixels and mouse coordinates in
        // window points. Letterboxing and Retina scaling use the same bounds.
        visible_rect_ = {rect.x / width, rect.y / height, rect.w / width, rect.h / height};
    }

    void cancel_touch() {
        if (drag_window_ != 0) {
            SDL_CaptureMouse(false);
            drag_window_ = 0;
        }
        cafe_.cancel_vpad_touch();
    }

    bool pointer(SDL_WindowID window, float x, float y, bool release, bool motion,
                 uint64_t timestamp_ns) {
        if (pad_script_only_value(NWII_CACHED_GETENV("NWIIU_PAD_SCRIPT_ONLY"))) return false;
        if (!visible_window_ || window != SDL_GetWindowID(visible_window_)) return false;
        const bool dragging = drag_window_ == window;
        if (!dragging && (release || motion)) return false;

        int width = 0, height = 0;
        if (!SDL_GetWindowSize(visible_window_, &width, &height) || width <= 0 || height <= 0) {
            if (dragging) cancel_touch();
            return false;
        }
        x = (x / width - visible_rect_.x) / visible_rect_.w;
        y = (y / height - visible_rect_.y) / visible_rect_.h;
        if (!dragging && (x < 0 || x >= 1 || y < 0 || y >= 1)) return false;
        if (!dragging) {
            drag_window_ = window;
            SDL_CaptureMouse(true);
        }
        const auto raw_x = static_cast<uint16_t>(std::lround(std::clamp(x, 0.0f, 1.0f) * 4095));
        const auto raw_y = static_cast<uint16_t>(std::lround((1 - std::clamp(y, 0.0f, 1.0f)) *
                                                               4094 + 1));
        uint64_t arrival_us = 0;
        if (NWII_CACHED_GETENV("NWIIU_DRC_TOUCH_TRACE")) {
            arrival_us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            const uint64_t now_ns = SDL_GetTicksNS();
            const uint64_t pending_us = timestamp_ns && timestamp_ns <= now_ns
                                          ? (now_ns - timestamp_ns) / 1000 : 0;
            std::fprintf(stderr, "DRC-TOUCH-EVENT down=%u motion=%u raw=%u,%u "
                                 "arrival_us=%llu pending_us=%llu layout=%s\n",
                         unsigned(!release), unsigned(motion), unsigned(raw_x), unsigned(raw_y),
                         static_cast<unsigned long long>(arrival_us),
                         static_cast<unsigned long long>(pending_us), layout_name());
        }
        cafe_.queue_vpad_touch(raw_x, raw_y, !release, motion, arrival_us);
        if (release) {
            drag_window_ = 0;
            SDL_CaptureMouse(false);
        }
        return true;
    }

    CafeRuntime& cafe_;
    SDL_Window* tv_{};
    SDL_Renderer* tv_renderer_{};
    SDL_Window* popup_{};
    SDL_Renderer* popup_renderer_{};
    SDL_Texture* popup_texture_{};
    uint32_t popup_width_{}, popup_height_{};
    uint64_t uploaded_revision_{};
    bool popup_dirty_{};
    GamePadLayout layout_{GamePadLayout::hidden};
    bool popped_{};                                         // asa-look: toggle_popped
    GamePadLayout restore_layout_{GamePadLayout::hidden};   // the layout before the pop-up
    uint32_t pad_width_{}, pad_height_{};  // last GamePad scan drawn in the window
    SDL_Window* visible_window_{};
    SDL_FRect visible_rect_{};
    SDL_WindowID drag_window_{};
    bool tv_touch_{};
};

} // namespace nwii::runtime

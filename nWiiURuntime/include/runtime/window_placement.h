#pragma once
// Window placement like the PS4/PS5 recomp launchers (NPS5_WINDOW_*), for
// local/test runs: a small window in a corner of a chosen screen.
//
//   NWIIU_WINDOW_SCREEN=<builtin|main|N>[:tl|:tr|:bl|:br|:center]
//                              screen (builtin = laptop panel) and corner;
//                              without a corner = center. Unset = the old
//                              behaviour (1280x720 where the OS puts it),
//                              unless NWIIU_WINDOW_PERCENT is set (then main:tl).
//   NWIIU_WINDOW_PERCENT=1..100  window size, % of the usable screen (default 33),
//                              aspect of the TV image kept.
//   NWIIU_WINDOW_FULLSCREEN=1  fullscreen on the chosen screen.
//   NWIIU_WINDOW_TOP=1         keep on top.
// Logs "[window] display N (kind) at x,y size WxH fullscreen F".

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#if defined(__APPLE__)
#include <dlfcn.h>
#endif

namespace nwii::runtime::window_placement {

enum class Corner { top_left, top_right, bottom_left, bottom_right, center };

struct Spec {
    std::string screen = "main";  // builtin | main | index
    Corner corner = Corner::top_left;
    int percent = 33;
    bool fullscreen = false;
    bool on_top = false;
};

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

inline bool env_on(const char* v) {
    return v != nullptr && *v != '\0' && std::string_view(v) != "0";
}

// nullopt = no placement requested (keep the default window).
inline std::optional<Spec> parse(const char* screen_env, const char* percent_env,
                                 const char* fullscreen_env, const char* top_env) {
    const bool has_screen = screen_env != nullptr && *screen_env != '\0';
    const bool has_percent = percent_env != nullptr && *percent_env != '\0';
    const bool fullscreen = env_on(fullscreen_env);
    if (!has_screen && !has_percent && !fullscreen) {
        return std::nullopt;
    }
    Spec spec;
    spec.fullscreen = fullscreen;
    spec.on_top = env_on(top_env);
    if (has_screen) {
        const std::string_view value(screen_env);
        const auto colon = value.find(':');
        spec.screen = std::string(value.substr(0, colon));
        if (colon == std::string_view::npos) {
            spec.corner = Corner::center;
        } else {
            const auto where = value.substr(colon + 1);
            spec.corner = where == "tl"   ? Corner::top_left
                          : where == "tr" ? Corner::top_right
                          : where == "bl" ? Corner::bottom_left
                          : where == "br" ? Corner::bottom_right
                                          : Corner::center;
        }
        if (spec.screen.empty()) spec.screen = "main";
    }
    if (has_percent) {
        char* end = nullptr;
        const long parsed = std::strtol(percent_env, &end, 10);
        if (end != percent_env && *end == '\0' && parsed >= 1 && parsed <= 100) {
            spec.percent = static_cast<int>(parsed);
        }
    }
    return spec;
}

// Window rect inside `usable` (the screen minus menu bar/dock): percent of
// the screen, source aspect kept, placed in the corner. y leaves room for
// the title bar on top corners.
inline Rect compute(const Rect& usable, int percent, Corner corner, int source_w, int source_h,
                    int title_bar = 28) {
    const int bound_w = std::max(320, static_cast<int>(int64_t{usable.w} * percent / 100));
    const int bound_h = std::max(180, static_cast<int>(int64_t{usable.h} * percent / 100));
    Rect r;
    r.w = bound_w;
    r.h = static_cast<int>(int64_t{bound_w} * source_h / source_w);
    if (r.h > bound_h) {
        r.h = bound_h;
        r.w = static_cast<int>(int64_t{bound_h} * source_w / source_h);
    }
    const bool left = corner == Corner::top_left || corner == Corner::bottom_left;
    const bool top = corner == Corner::top_left || corner == Corner::top_right;
    if (corner == Corner::center) {
        r.x = usable.x + (usable.w - r.w) / 2;
        r.y = usable.y + (usable.h - r.h) / 2;
    } else {
        r.x = left ? usable.x : usable.x + usable.w - r.w;
        r.y = top ? usable.y + title_bar : usable.y + usable.h - r.h;
    }
    return r;
}

// The laptop's built-in panel (CoreGraphics via dlsym, no framework link);
// 0 when there is none or off Apple.
inline SDL_DisplayID builtin_display() {
#if defined(__APPLE__)
    struct CGRectLike {
        double x, y, w, h;
    };
    using GetList = int32_t (*)(uint32_t, uint32_t*, uint32_t*);
    using IsBuiltin = uint32_t (*)(uint32_t);
    using Bounds = CGRectLike (*)(uint32_t);
    auto get_list = reinterpret_cast<GetList>(dlsym(RTLD_DEFAULT, "CGGetActiveDisplayList"));
    auto is_builtin = reinterpret_cast<IsBuiltin>(dlsym(RTLD_DEFAULT, "CGDisplayIsBuiltin"));
    auto bounds = reinterpret_cast<Bounds>(dlsym(RTLD_DEFAULT, "CGDisplayBounds"));
    if (get_list == nullptr || is_builtin == nullptr || bounds == nullptr) return 0;
    uint32_t ids[16];
    uint32_t count = 0;
    if (get_list(16, ids, &count) != 0) return 0;
    int n = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&n);
    SDL_DisplayID found = 0;
    for (uint32_t i = 0; i < count && found == 0; ++i) {
        if (is_builtin(ids[i]) == 0) continue;
        const CGRectLike b = bounds(ids[i]);
        for (int d = 0; d < n && displays != nullptr; ++d) {
            SDL_Rect r{};
            if (SDL_GetDisplayBounds(displays[d], &r) && r.x == static_cast<int>(b.x) &&
                r.y == static_cast<int>(b.y)) {
                found = displays[d];
                break;
            }
        }
    }
    SDL_free(displays);
    return found;
#else
    return 0;
#endif
}

// Applies NWIIU_WINDOW_* to a freshly created window showing a source_w x
// source_h image. No env set = no change.
inline void apply_from_env(SDL_Window* window, int source_w, int source_h) {
    const auto spec = parse(std::getenv("NWIIU_WINDOW_SCREEN"), std::getenv("NWIIU_WINDOW_PERCENT"),
                            std::getenv("NWIIU_WINDOW_FULLSCREEN"), std::getenv("NWIIU_WINDOW_TOP"));
    if (!spec || window == nullptr) return;
    int n = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&n);
    SDL_DisplayID id = 0;
    const char* kind = "main";
    if (spec->screen == "builtin") {
        id = builtin_display();
        kind = id != 0 ? "builtin" : "main (no builtin)";
    } else if (spec->screen != "main") {
        char* end = nullptr;
        const long index = std::strtol(spec->screen.c_str(), &end, 10);
        if (end != spec->screen.c_str() && *end == '\0' && index >= 0 && index < n &&
            displays != nullptr) {
            id = displays[index];
            kind = "index";
        }
    }
    if (id == 0) id = SDL_GetPrimaryDisplay();
    int display_no = 0;
    for (int d = 0; d < n && displays != nullptr; ++d) {
        if (displays[d] == id) display_no = d;
    }
    SDL_free(displays);
    SDL_Rect usable{};
    if (!SDL_GetDisplayUsableBounds(id, &usable) || usable.w <= 0 || usable.h <= 0) return;
    const Rect r = compute({usable.x, usable.y, usable.w, usable.h}, spec->percent, spec->corner,
                           source_w, source_h);
    SDL_SetWindowSize(window, r.w, r.h);
    SDL_SetWindowPosition(window, r.x, r.y);
    if (spec->on_top) SDL_SetWindowAlwaysOnTop(window, true);
    if (spec->fullscreen) {
        SDL_SetWindowFullscreenMode(window, nullptr);  // borderless desktop on that screen
        SDL_SetWindowFullscreen(window, true);
    }
    std::fprintf(stderr, "[window] display %d (%s) at %d,%d size %dx%d fullscreen %d\n",
                 display_no, kind, r.x, r.y, r.w, r.h, spec->fullscreen ? 1 : 0);
}

}  // namespace nwii::runtime::window_placement

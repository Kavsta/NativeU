// plantfix (2026-12-26) NWIIU_NX_BADGE_PATCH (default on, =0 = old path): the compile badge without a GPU drain.
// With the GPU-direct present (scan_defer.h) a frame is "scan texture -> swapchain, no readback". Any small window
// draw on top (the corner "COMPILING n" badge, drawn for every live compile + a 1.2 s hold) used to materialise the
// pending scan copy: SDL_WaitForGPUIdle + a full-frame download + a soft blit, ~0.8 times per frame in the HW best37
// plant (gpu_downloads 38 -> 283, 8.9 s of held presents). Instead those draws go to a window-sized patch canvas that
// is opaque black outside its dirty rectangle; at present the dirty rectangle is copied into the swapchain image
// right after the GPU image (one small buffer -> image copy, no CPU wait). The badge then sits on an opaque panel
// (its alpha-215 panel is composited over black, not over the game) - the only visible difference. A draw that
// would grow the patch past kMaxW x kMaxH (a full card) falls back: the scan is materialised as before and the
// patch is merged onto the window first, so the picture equals what the patch present would show.
// Pure logic (no SDL/libnx): tests/nx_badge_patch_test.cpp.
#pragma once

#include "nx/soft_canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nwii::nx::badgepatch {

inline bool enabled_from_env(const char* v) { return v == nullptr || v[0] == '\0' || v[0] != '0'; }

inline constexpr int kMaxW = 512;
inline constexpr int kMaxH = 192;

struct Box {
    int x0{0}, y0{0}, x1{0}, y1{0};  // half-open
    bool empty() const { return x1 <= x0 || y1 <= y0; }
    int w() const { return x1 - x0; }
    int h() const { return y1 - y0; }
};

// Conservative integer bounds of a float rect (pixel centres at +0.5, as fill_rect / draw_texture round), clipped.
inline Box bounds(float x, float y, float w, float h, const soft::Clip& c) {
    Box b{int(std::floor(x)), int(std::floor(y)), int(std::ceil(x + w)) + 1, int(std::ceil(y + h)) + 1};
    b.x0 = std::max(b.x0, c.x0);
    b.y0 = std::max(b.y0, c.y0);
    b.x1 = std::min(b.x1, c.x1);
    b.y1 = std::min(b.y1, c.y1);
    return b;
}
inline Box bounds_of(const soft::Vertex* v, int n, const soft::Clip& c) {
    if (n <= 0) return {};
    float x0 = v[0].x, y0 = v[0].y, x1 = v[0].x, y1 = v[0].y;
    for (int i = 1; i < n; ++i) {
        x0 = std::min(x0, v[i].x);
        y0 = std::min(y0, v[i].y);
        x1 = std::max(x1, v[i].x);
        y1 = std::max(y1, v[i].y);
    }
    return bounds(x0, y0, x1 - x0, y1 - y0, c);
}

class Patch {
public:
    // Adds `b` to the dirty area of a w x h window; false (nothing changed) when the union would exceed the cap.
    bool admit(int w, int h, const Box& b) {
        if (w <= 0 || h <= 0) return false;
        if (img_.w != w || img_.h != h) {
            img_.resize(w, h);
            black(Box{0, 0, w, h});
            dirty_ = {};
        }
        if (b.empty()) return true;
        Box u = dirty_.empty() ? b
                               : Box{std::min(dirty_.x0, b.x0), std::min(dirty_.y0, b.y0), std::max(dirty_.x1, b.x1),
                                     std::max(dirty_.y1, b.y1)};
        if (u.w() > kMaxW || u.h() > kMaxH) return false;
        dirty_ = u;
        return true;
    }
    soft::Image& canvas() { return img_; }
    const Box& dirty() const { return dirty_; }
    bool active() const { return !dirty_.empty(); }

    // Opaque copy of the dirty rectangle onto `dst` (same size), then reset.
    void merge_into(soft::Image& dst) {
        if (!active() || dst.w != img_.w || dst.h != img_.h) {
            reset();
            return;
        }
        for (int y = dirty_.y0; y < dirty_.y1; ++y)
            std::memcpy(dst.at(dirty_.x0, y), img_.at(dirty_.x0, y), size_t(dirty_.w()) * 4);
        reset();
    }
    // Tightly packed RGBA rows of the dirty rectangle (alpha forced to 255: the swapchain shows it opaque).
    void pack(std::vector<uint8_t>& out) const {
        out.resize(size_t(dirty_.w()) * size_t(dirty_.h()) * 4);
        uint8_t* o = out.data();
        for (int y = dirty_.y0; y < dirty_.y1; ++y) {
            std::memcpy(o, img_.at(dirty_.x0, y), size_t(dirty_.w()) * 4);
            for (int x = 0; x < dirty_.w(); ++x) o[size_t(x) * 4 + 3] = 255;
            o += size_t(dirty_.w()) * 4;
        }
    }
    // Back to all-black (only the dirty rectangle can differ) and empty.
    void reset() {
        if (active()) black(dirty_);
        dirty_ = {};
    }

private:
    void black(const Box& b) {
        for (int y = b.y0; y < b.y1; ++y) {
            uint8_t* p = img_.at(b.x0, y);
            for (int x = 0; x < b.w(); ++x) {
                p[x * 4 + 0] = p[x * 4 + 1] = p[x * 4 + 2] = 0;
                p[x * 4 + 3] = 255;
            }
        }
    }
    soft::Image img_;
    Box dirty_{};
};

}  // namespace nwii::nx::badgepatch

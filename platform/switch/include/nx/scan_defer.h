// nxpresent: GPU-direct present rule for the Switch SDL_Renderer shim. The runtime's per-swap composite is
// "clear window black, copy the TV scan texture over the whole window, (overlays), present". When the scan texture
// lives on the GPU (NWIIU_SCAN_DIRECT=1) that copy is recorded as pending instead of drawn; if nothing else
// touches the window before SDL_RenderPresent the GPU image goes straight to the swapchain (no readback, no CPU
// copy), otherwise the pending copy is materialised first (GPU -> CPU readback, then the usual soft draw), so the
// picture is identical either way. Pure logic, no SDL/libnx: tests/nx_scan_defer_test.cpp.
#pragma once

#include "nx/soft_canvas.h"

#include <cstdint>
#include <cstdlib>

namespace nwii::nx::scandefer {

// NWIIU_NX_GPU_PRESENT: 1 = on (needs NWIIU_SCAN_DIRECT=1 so the runtime keeps the scan on the GPU). Default off.
inline bool enabled_from_env(const char* v) { return v != nullptr && v[0] != '\0' && v[0] != '0'; }

// The copy can be deferred when it is exactly the opaque 1:1 whole-window copy of a texture the size of the
// window: same bytes as soft::draw_texture's row-copy path, so presenting the GPU image gives the same picture.
inline bool deferrable(int canvas_w, int canvas_h, int tex_w, int tex_h, const soft::Rect& s, const soft::Rect& d,
                       soft::Color mod, soft::Blend mode, const soft::Clip& clip, bool canvas_is_window) {
    if (!canvas_is_window || canvas_w <= 0 || canvas_h <= 0) return false;
    if (tex_w != canvas_w || tex_h != canvas_h) return false;
    if (mode != soft::Blend::none || mod.r != 1.f || mod.g != 1.f || mod.b != 1.f || mod.a != 1.f) return false;
    if (s.x != 0.f || s.y != 0.f || s.w != float(tex_w) || s.h != float(tex_h)) return false;
    if (d.x != 0.f || d.y != 0.f || d.w != float(canvas_w) || d.h != float(canvas_h)) return false;
    return clip.x0 <= 0 && clip.y0 <= 0 && clip.x1 >= canvas_w && clip.y1 >= canvas_h;
}

// One pending scan copy per renderer. Token = the texture (opaque to this class).
struct Pending {
    const void* tex{nullptr};
    soft::Rect s{}, d{};
    bool linear{true};
    soft::Color mod{};
    soft::Blend mode{soft::Blend::none};
    bool active() const { return tex != nullptr; }
};

class Defer {
public:
    // A new full-cover copy replaces any earlier pending one (the earlier one is fully overwritten).
    void set(const Pending& p) { p_ = p; ++deferred_; }
    bool pending() const { return p_.active(); }
    // Anything that reads or partly writes the window, or the pending texture going away: take it to materialise.
    bool take(Pending& out) {
        if (!p_.active()) return false;
        out = p_;
        p_ = {};
        ++flushed_;
        return true;
    }
    // Present: when still pending the GPU image is presented directly. Returns the texture or null.
    const void* take_for_present() {
        if (!p_.active()) return nullptr;
        const void* t = p_.tex;
        p_ = {};
        ++direct_presents_;
        return t;
    }
    void drop_if(const void* tex) {
        if (p_.tex == tex) p_ = {};
    }
    uint64_t deferred() const { return deferred_; }
    uint64_t flushed() const { return flushed_; }
    uint64_t direct_presents() const { return direct_presents_; }

private:
    Pending p_{};
    uint64_t deferred_{0}, flushed_{0}, direct_presents_{0};
};

}  // namespace nwii::nx::scandefer

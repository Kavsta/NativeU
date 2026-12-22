// nxm2: SDL_Renderer on Horizon = CPU RGBA8 canvases (nx/soft_canvas.h) + the deko3d presenter. NativeU uses
// SDL_Renderer only for the per-swap 2D composite (scan picture, loading card, overlays), a handful of calls
// per frame; the guest's GX2 draws go through SDL_GPU (nx_sdl_gpu.cpp).
#include "nx/nx_present.h"
#include "nx/sdl_nx.h"
#include "nx/soft_canvas.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace soft = nwii::nx::soft;

struct NxTexture {
    SDL_Texture pub;  // public SDL fields first (format, w, h, refcount)
    soft::Image image;
    SDL_TextureAccess access{SDL_TEXTUREACCESS_STATIC};
    SDL_BlendMode blend{SDL_BLENDMODE_BLEND};
    bool linear{true};
    soft::Color mod{};
    SDL_PropertiesID props{0};
};

struct SDL_Renderer {
    soft::Image window;
    NxTexture* target{nullptr};
    soft::Color draw{0, 0, 0, 1};
    SDL_BlendMode draw_blend{SDL_BLENDMODE_NONE};
    SDL_Rect viewport{0, 0, 0, 0};
    bool has_viewport{false};
    float sx{1}, sy{1};
    std::unique_ptr<nwii::nx::Presenter> presenter;
    uint64_t presents{0};
    // nxspeed lazy clear (NWIIU_NX_LAZY_CLEAR, default on): SDL_RenderClear only records the colour; the next
    // operation materialises it, unless that operation is an opaque copy covering the whole canvas (the scan
    // picture after the per-swap black clear), which makes the clear dead. Same pixels either way.
    soft::Image* pending_clear{nullptr};
    soft::Color pending_color{};
};

namespace {
std::mutex g_present_mutex;
SDL_Renderer* g_renderer = nullptr;

NxTexture* tex(SDL_Texture* t) { return reinterpret_cast<NxTexture*>(t); }

soft::Blend blend_of(SDL_BlendMode m) {
    switch (m) {
    case SDL_BLENDMODE_BLEND: return soft::Blend::blend;
    case SDL_BLENDMODE_BLEND_PREMULTIPLIED: return soft::Blend::blend_premultiplied;
    case SDL_BLENDMODE_ADD: case SDL_BLENDMODE_ADD_PREMULTIPLIED: return soft::Blend::add;
    case SDL_BLENDMODE_MOD: return soft::Blend::mod;
    case SDL_BLENDMODE_MUL: return soft::Blend::mul;
    default: return soft::Blend::none;
    }
}

soft::Image& canvas(SDL_Renderer* r) { return r->target ? r->target->image : r->window; }

bool lazy_clear_on() {
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_NX_LAZY_CLEAR");
        return v == nullptr || v[0] != '0';
    }();
    return on;
}

// Materialise a recorded clear before anything reads or partly writes that canvas.
void flush_clear(SDL_Renderer* r) {
    if (r && r->pending_clear) {
        soft::clear(*r->pending_clear, r->pending_color);
        r->pending_clear = nullptr;
    }
}

soft::Clip clip_of(SDL_Renderer* r) {
    soft::Image& c = canvas(r);
    soft::Clip clip{0, 0, c.w, c.h};
    if (r->has_viewport) {
        clip.x0 = std::max(0, r->viewport.x);
        clip.y0 = std::max(0, r->viewport.y);
        clip.x1 = std::min(c.w, r->viewport.x + r->viewport.w);
        clip.y1 = std::min(c.h, r->viewport.y + r->viewport.h);
    }
    return clip;
}

soft::Rect to_dst(SDL_Renderer* r, const SDL_FRect* f) {
    soft::Image& c = canvas(r);
    const float ox = r->has_viewport ? float(r->viewport.x) : 0.f;
    const float oy = r->has_viewport ? float(r->viewport.y) : 0.f;
    if (!f) {
        if (r->has_viewport) return {ox, oy, float(r->viewport.w), float(r->viewport.h)};
        return {0, 0, float(c.w), float(c.h)};
    }
    return {ox + f->x * r->sx, oy + f->y * r->sy, f->w * r->sx, f->h * r->sy};
}
}  // namespace

uint64_t nx_sdl_presents() { return g_renderer ? g_renderer->presents : 0; }

bool nx_sdl_read_back(std::vector<uint8_t>& out) {
    std::lock_guard lock(g_present_mutex);
    flush_clear(g_renderer);
    return g_renderer && g_renderer->presenter && g_renderer->presenter->read_back(out);
}

bool nx_sdl_window_pixels(std::vector<uint8_t>& out, int& w, int& h) {
    if (!g_renderer) return false;
    flush_clear(g_renderer);
    out = g_renderer->window.px;
    w = g_renderer->window.w;
    h = g_renderer->window.h;
    return true;
}

extern "C" {

SDL_Renderer* SDL_CreateRenderer(SDL_Window*, const char*) {
    if (g_renderer) return g_renderer;
    auto* r = new SDL_Renderer;
    r->window.resize(1280, 720);
    g_renderer = r;
    return r;
}

SDL_Renderer* SDL_CreateGPURenderer(SDL_GPUDevice*, SDL_Window*) {
    SDL_SetError("nx: no GPU renderer (software composite)");
    return nullptr;
}
SDL_GPUDevice* SDL_GetGPURendererDevice(SDL_Renderer*) { return nullptr; }
void SDL_DestroyRenderer(SDL_Renderer*) {}
const char* SDL_GetRendererName(SDL_Renderer*) { return "nx-soft"; }

bool SDL_GetRenderOutputSize(SDL_Renderer* r, int* w, int* h) {
    if (w) *w = r->window.w;
    if (h) *h = r->window.h;
    return true;
}
bool SDL_GetCurrentRenderOutputSize(SDL_Renderer* r, int* w, int* h) {
    soft::Image& c = canvas(r);
    if (w) *w = c.w;
    if (h) *h = c.h;
    return true;
}

bool SDL_SetRenderDrawColor(SDL_Renderer* r, Uint8 cr, Uint8 cg, Uint8 cb, Uint8 ca) {
    r->draw = {cr / 255.f, cg / 255.f, cb / 255.f, ca / 255.f};
    return true;
}
bool SDL_SetRenderDrawColorFloat(SDL_Renderer* r, float cr, float cg, float cb, float ca) {
    r->draw = {cr, cg, cb, ca};
    return true;
}
bool SDL_GetRenderDrawColor(SDL_Renderer* r, Uint8* cr, Uint8* cg, Uint8* cb, Uint8* ca) {
    if (cr) *cr = soft::to8(r->draw.r);
    if (cg) *cg = soft::to8(r->draw.g);
    if (cb) *cb = soft::to8(r->draw.b);
    if (ca) *ca = soft::to8(r->draw.a);
    return true;
}
bool SDL_SetRenderDrawBlendMode(SDL_Renderer* r, SDL_BlendMode mode) {
    r->draw_blend = mode;
    return true;
}

bool SDL_RenderClear(SDL_Renderer* r) {
    flush_clear(r);
    if (lazy_clear_on()) {
        r->pending_clear = &canvas(r);
        r->pending_color = r->draw;
        return true;
    }
    soft::clear(canvas(r), r->draw);
    return true;
}

bool SDL_RenderFillRect(SDL_Renderer* r, const SDL_FRect* rect) {
    flush_clear(r);
    soft::fill_rect(canvas(r), to_dst(r, rect), r->draw, blend_of(r->draw_blend), clip_of(r));
    return true;
}

bool SDL_RenderRect(SDL_Renderer* r, const SDL_FRect* rect) {
    flush_clear(r);
    const soft::Rect d = to_dst(r, rect);
    const auto mode = blend_of(r->draw_blend);
    const auto clip = clip_of(r);
    soft::fill_rect(canvas(r), {d.x, d.y, d.w, 1}, r->draw, mode, clip);
    soft::fill_rect(canvas(r), {d.x, d.y + d.h - 1, d.w, 1}, r->draw, mode, clip);
    soft::fill_rect(canvas(r), {d.x, d.y + 1, 1, d.h - 2}, r->draw, mode, clip);
    soft::fill_rect(canvas(r), {d.x + d.w - 1, d.y + 1, 1, d.h - 2}, r->draw, mode, clip);
    return true;
}

bool SDL_RenderTexture(SDL_Renderer* r, SDL_Texture* t, const SDL_FRect* src, const SDL_FRect* dst) {
    if (!t) return false;
    NxTexture* x = tex(t);
    const soft::Rect s = src ? soft::Rect{src->x, src->y, src->w, src->h}
                             : soft::Rect{0, 0, float(x->image.w), float(x->image.h)};
    if (&x->image == &canvas(r)) return true;  // self-draw: SDL would read the old contents; skip
    const soft::Rect d = to_dst(r, dst);
    if (r->pending_clear == &canvas(r) && &x->image != r->pending_clear &&
        soft::full_cover_copy(canvas(r), x->image, s, d, x->linear, x->mod, blend_of(x->blend), clip_of(r))) {
        soft::g_stats.clear_skipped_px += uint64_t(canvas(r).px.size() / 4);
        r->pending_clear = nullptr;
    } else {
        flush_clear(r);
    }
    soft::draw_texture(canvas(r), x->image, s, d, x->linear, x->mod, blend_of(x->blend), clip_of(r));
    return true;
}

bool SDL_RenderGeometry(SDL_Renderer* r, SDL_Texture* t, const SDL_Vertex* vertices, int num_vertices,
                        const int* indices, int num_indices) {
    flush_clear(r);
    std::vector<soft::Vertex> v(size_t(std::max(0, num_vertices)));
    const float ox = r->has_viewport ? float(r->viewport.x) : 0.f;
    const float oy = r->has_viewport ? float(r->viewport.y) : 0.f;
    for (int i = 0; i < num_vertices; ++i) {
        const SDL_Vertex& s = vertices[i];
        v[size_t(i)] = {ox + s.position.x * r->sx, oy + s.position.y * r->sy,
                        {s.color.r, s.color.g, s.color.b, s.color.a}, s.tex_coord.x, s.tex_coord.y};
    }
    NxTexture* x = t ? tex(t) : nullptr;
    const soft::Blend mode = x ? blend_of(x->blend) : blend_of(r->draw_blend);
    soft::draw_triangles(canvas(r), x ? &x->image : nullptr, v.data(), num_vertices, indices,
                         indices ? num_indices : 0, x ? x->linear : false, mode, clip_of(r));
    return true;
}

bool SDL_RenderDebugText(SDL_Renderer*, float, float, const char*) { return true; }

bool SDL_RenderPresent(SDL_Renderer* r) {
    std::lock_guard lock(g_present_mutex);
    flush_clear(r);
    if (!r->presenter) r->presenter = std::make_unique<nwii::nx::Presenter>();
    r->presenter->present_rgba(r->window.px.data(), uint32_t(r->window.w), uint32_t(r->window.h));
    ++r->presents;
    return true;
}

bool SDL_SetRenderTarget(SDL_Renderer* r, SDL_Texture* t) {
    flush_clear(r);
    r->target = t ? tex(t) : nullptr;
    r->has_viewport = false;
    return true;
}
SDL_Texture* SDL_GetRenderTarget(SDL_Renderer* r) { return r->target ? &r->target->pub : nullptr; }

bool SDL_SetRenderViewport(SDL_Renderer* r, const SDL_Rect* rect) {
    r->has_viewport = rect != nullptr;
    if (rect) r->viewport = *rect;
    return true;
}
bool SDL_SetRenderScale(SDL_Renderer* r, float sx, float sy) {
    r->sx = sx;
    r->sy = sy;
    return true;
}
bool SDL_GetRenderScale(SDL_Renderer* r, float* sx, float* sy) {
    if (sx) *sx = r->sx;
    if (sy) *sy = r->sy;
    return true;
}
bool SDL_SetRenderVSync(SDL_Renderer*, int) { return true; }
bool SDL_FlushRenderer(SDL_Renderer*) { return true; }

SDL_Surface* SDL_RenderReadPixels(SDL_Renderer* r, const SDL_Rect* rect) {
    flush_clear(r);
    soft::Image& c = canvas(r);
    SDL_Rect a = rect ? *rect : SDL_Rect{0, 0, c.w, c.h};
    a.x = std::clamp(a.x, 0, c.w);
    a.y = std::clamp(a.y, 0, c.h);
    a.w = std::clamp(a.w, 0, c.w - a.x);
    a.h = std::clamp(a.h, 0, c.h - a.y);
    SDL_Surface* s = SDL_CreateSurface(a.w, a.h, SDL_PIXELFORMAT_RGBA32);
    if (!s) return nullptr;
    for (int y = 0; y < a.h; ++y)
        std::memcpy(static_cast<uint8_t*>(s->pixels) + size_t(y) * size_t(s->pitch), c.at(a.x, a.y + y),
                    size_t(a.w) * 4);
    return s;
}

// ---------------------------------------------------------------- textures
static SDL_Texture* make_texture(SDL_PixelFormat format, int access, int w, int h) {
    if (format != SDL_PIXELFORMAT_RGBA32) {
        SDL_SetError("nx: texture format %s unsupported", SDL_GetPixelFormatName(format));
        return nullptr;
    }
    auto* t = new NxTexture;
    t->pub.format = format;
    t->pub.w = w;
    t->pub.h = h;
    t->pub.refcount = 1;
    t->access = SDL_TextureAccess(access);
    t->image.resize(w, h);
    return &t->pub;
}

SDL_Texture* SDL_CreateTexture(SDL_Renderer*, SDL_PixelFormat format, SDL_TextureAccess access, int w, int h) {
    return make_texture(format, access, w, h);
}

SDL_Texture* SDL_CreateTextureWithProperties(SDL_Renderer*, SDL_PropertiesID props) {
    const auto format = SDL_PixelFormat(SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                                                              SDL_PIXELFORMAT_RGBA32));
    const int access = int(SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC));
    const int w = int(SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, 0));
    const int h = int(SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, 0));
    return make_texture(format, access, w, h);
}

void SDL_DestroyTexture(SDL_Texture* t) {
    if (!t) return;
    if (g_renderer && g_renderer->pending_clear == &tex(t)->image) g_renderer->pending_clear = nullptr;
    if (g_renderer && g_renderer->target == tex(t)) g_renderer->target = nullptr;
    if (tex(t)->props) SDL_DestroyProperties(tex(t)->props);
    delete tex(t);
}

SDL_PropertiesID SDL_GetTextureProperties(SDL_Texture* t) {
    if (!tex(t)->props) tex(t)->props = SDL_CreateProperties();
    return tex(t)->props;
}

bool SDL_UpdateTexture(SDL_Texture* t, const SDL_Rect* rect, const void* pixels, int pitch) {
    NxTexture* x = tex(t);
    if (g_renderer && g_renderer->pending_clear == &x->image) flush_clear(g_renderer);
    const SDL_Rect a = rect ? *rect : SDL_Rect{0, 0, x->image.w, x->image.h};
    for (int y = 0; y < a.h; ++y) {
        if (a.y + y < 0 || a.y + y >= x->image.h) continue;
        const int w = std::min(a.w, x->image.w - a.x);
        if (w <= 0) break;
        std::memcpy(x->image.at(a.x, a.y + y), static_cast<const uint8_t*>(pixels) + size_t(y) * size_t(pitch),
                    size_t(w) * 4);
    }
    return true;
}

bool SDL_LockTexture(SDL_Texture* t, const SDL_Rect* rect, void** pixels, int* pitch) {
    NxTexture* x = tex(t);
    if (g_renderer && g_renderer->pending_clear == &x->image) flush_clear(g_renderer);
    const int px = rect ? rect->x : 0, py = rect ? rect->y : 0;
    *pixels = x->image.at(px, py);
    *pitch = x->image.w * 4;
    return true;
}
void SDL_UnlockTexture(SDL_Texture*) {}

bool SDL_SetTextureBlendMode(SDL_Texture* t, SDL_BlendMode mode) {
    tex(t)->blend = mode;
    return true;
}
bool SDL_SetTextureScaleMode(SDL_Texture* t, SDL_ScaleMode mode) {
    tex(t)->linear = mode == SDL_SCALEMODE_LINEAR;
    return true;
}
bool SDL_SetTextureColorMod(SDL_Texture* t, Uint8 r, Uint8 g, Uint8 b) {
    tex(t)->mod.r = r / 255.f;
    tex(t)->mod.g = g / 255.f;
    tex(t)->mod.b = b / 255.f;
    return true;
}
bool SDL_SetTextureAlphaMod(SDL_Texture* t, Uint8 a) {
    tex(t)->mod.a = a / 255.f;
    return true;
}

// ---------------------------------------------------------------- surfaces (RGBA32 only)
SDL_Surface* SDL_CreateSurface(int w, int h, SDL_PixelFormat format) {
    auto* s = new SDL_Surface{};
    s->format = format;
    s->w = w;
    s->h = h;
    s->pitch = w * 4;
    s->pixels = new uint8_t[size_t(std::max(1, w * h * 4))]();
    s->refcount = 1;
    s->flags = 0;
    s->reserved = reinterpret_cast<void*>(1);  // owns pixels
    return s;
}

SDL_Surface* SDL_CreateSurfaceFrom(int w, int h, SDL_PixelFormat format, void* pixels, int pitch) {
    auto* s = new SDL_Surface{};
    s->format = format;
    s->w = w;
    s->h = h;
    s->pitch = pitch;
    s->pixels = pixels;
    s->refcount = 1;
    s->reserved = nullptr;
    return s;
}

SDL_Surface* SDL_ConvertSurface(SDL_Surface* src, SDL_PixelFormat format) {
    if (!src) return nullptr;
    SDL_Surface* d = SDL_CreateSurface(src->w, src->h, format);
    const bool swap = (src->format == SDL_PIXELFORMAT_BGRA32) != (format == SDL_PIXELFORMAT_BGRA32);
    for (int y = 0; y < src->h; ++y) {
        const uint8_t* s = static_cast<const uint8_t*>(src->pixels) + size_t(y) * size_t(src->pitch);
        uint8_t* o = static_cast<uint8_t*>(d->pixels) + size_t(y) * size_t(d->pitch);
        std::memcpy(o, s, size_t(src->w) * 4);
        if (swap)
            for (int x = 0; x < src->w; ++x) std::swap(o[x * 4], o[x * 4 + 2]);
    }
    return d;
}

void SDL_DestroySurface(SDL_Surface* s) {
    if (!s) return;
    if (s->reserved) delete[] static_cast<uint8_t*>(s->pixels);
    delete s;
}

bool SDL_SaveBMP(SDL_Surface*, const char*) {
    SDL_SetError("nx: SDL_SaveBMP not available");
    return false;
}

}  // extern "C"

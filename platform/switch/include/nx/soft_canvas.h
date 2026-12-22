// nxm2: CPU RGBA8 canvas behind the Switch SDL_Renderer shim (src/sdl_nx/nx_sdl_render.cpp). The runtime's
// 2D layer (scan present, loading card, progress bar, GamePad corner) draws through SDL_Renderer; on
// Horizon those few calls per frame run here and the window canvas goes to the deko3d presenter.
// Pure logic, no SDL or libnx: unit-tested on the Mac with synthetic pictures (tests/nx_soft_canvas_test.cpp).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nwii::nx::soft {

struct Image {
    int w{0}, h{0};
    std::vector<uint8_t> px;  // RGBA8, row-major, top row first, pitch = w*4
    void resize(int width, int height) {
        w = std::max(0, width);
        h = std::max(0, height);
        px.assign(size_t(w) * size_t(h) * 4, 0);
    }
    uint8_t* at(int x, int y) { return px.data() + (size_t(y) * size_t(w) + size_t(x)) * 4; }
    const uint8_t* at(int x, int y) const { return px.data() + (size_t(y) * size_t(w) + size_t(x)) * 4; }
};

// nxspeed: per-process pixel counters (one render thread draws; read by the beat/bench line). sampled_px =
// pixels that went through sample()+put() in draw_texture, copy_px = pixels moved by the row-copy path,
// cleared_px = pixels written by clear(), clear_skipped_px = clears dropped because an opaque full-cover copy
// replaced them (nx_sdl_render.cpp lazy clear).
struct Stats {
    uint64_t sampled_px{0}, copy_px{0}, cleared_px{0}, clear_skipped_px{0};
};
inline Stats g_stats;

enum class Blend : uint8_t { none, blend, blend_premultiplied, add, mod, mul };

struct Color {
    float r{1}, g{1}, b{1}, a{1};
};

struct Rect {
    float x{0}, y{0}, w{0}, h{0};
};

struct Vertex {
    float x, y;
    Color c;
    float u, v;
};

inline uint8_t to8(float v) {
    v = v < 0.f ? 0.f : (v > 1.f ? 1.f : v);
    return static_cast<uint8_t>(v * 255.f + 0.5f);
}

// One source colour (0..1 floats, straight alpha unless premultiplied) onto a destination pixel.
inline void put(uint8_t* d, float sr, float sg, float sb, float sa, Blend mode) {
    const float dr = d[0] / 255.f, dg = d[1] / 255.f, db = d[2] / 255.f, da = d[3] / 255.f;
    float r, g, b, a;
    switch (mode) {
    case Blend::none: r = sr; g = sg; b = sb; a = sa; break;
    case Blend::blend:
        r = sr * sa + dr * (1 - sa); g = sg * sa + dg * (1 - sa); b = sb * sa + db * (1 - sa);
        a = sa + da * (1 - sa);
        break;
    case Blend::blend_premultiplied:
        r = sr + dr * (1 - sa); g = sg + dg * (1 - sa); b = sb + db * (1 - sa); a = sa + da * (1 - sa);
        break;
    case Blend::add: r = sr * sa + dr; g = sg * sa + dg; b = sb * sa + db; a = da; break;
    case Blend::mod: r = sr * dr; g = sg * dg; b = sb * db; a = da; break;
    case Blend::mul:
        r = sr * dr + dr * (1 - sa); g = sg * dg + dg * (1 - sa); b = sb * db + db * (1 - sa); a = da;
        break;
    default: r = sr; g = sg; b = sb; a = sa; break;
    }
    d[0] = to8(r); d[1] = to8(g); d[2] = to8(b); d[3] = to8(a);
}

struct Clip {
    int x0, y0, x1, y1;  // half-open
};

inline Clip full_clip(const Image& dst) { return {0, 0, dst.w, dst.h}; }

inline void clear(Image& dst, Color c) {
    const uint8_t v[4] = {to8(c.r), to8(c.g), to8(c.b), to8(c.a)};
    uint32_t word;
    std::memcpy(&word, v, 4);
    const size_t n = dst.px.size() / 4;
    uint8_t* p = dst.px.data();
    for (size_t i = 0; i < n; ++i) std::memcpy(p + i * 4, &word, 4);
    g_stats.cleared_px += n;
}

// nxspeed: true when draw_texture(dst, src, s, d, linear, mod, mode, clip) overwrites every pixel of dst with the
// row-copy path (opaque 1:1, aligned grid, whole canvas inside the source). A pending clear of dst is then dead.
inline bool full_cover_copy(const Image& dst, const Image& src, const Rect& s, const Rect& d, bool linear, Color mod,
                            Blend mode, Clip clip) {
    if (mode != Blend::none || mod.r != 1.f || mod.g != 1.f || mod.b != 1.f || mod.a != 1.f) return false;
    if (d.w <= 0 || d.h <= 0 || s.w != d.w || s.h != d.h) return false;
    if (clip.x0 > 0 || clip.y0 > 0 || clip.x1 < dst.w || clip.y1 < dst.h) return false;
    if (std::floor(d.x + 0.5f) > 0.f || std::floor(d.y + 0.5f) > 0.f) return false;
    if (std::floor(d.x + d.w + 0.5f) < float(dst.w) || std::floor(d.y + d.h + 0.5f) < float(dst.h)) return false;
    if (linear && (std::floor(s.x - d.x) != s.x - d.x || std::floor(s.y - d.y) != s.y - d.y)) return false;
    // every destination pixel must map inside the source (otherwise the copy path falls back per row)
    const float u0 = s.x + (0.5f - d.x), u1 = s.x + (float(dst.w) - 0.5f - d.x);
    const float v0 = s.y + (0.5f - d.y), v1 = s.y + (float(dst.h) - 0.5f - d.y);
    return u0 >= 0.5f && v0 >= 0.5f && u1 <= float(src.w) - 0.5f && v1 <= float(src.h) - 0.5f;
}

inline void fill_rect(Image& dst, const Rect& r, Color c, Blend mode, Clip clip) {
    const int x0 = std::max(clip.x0, int(std::floor(r.x + 0.5f)));
    const int y0 = std::max(clip.y0, int(std::floor(r.y + 0.5f)));
    const int x1 = std::min(clip.x1, int(std::floor(r.x + r.w + 0.5f)));
    const int y1 = std::min(clip.y1, int(std::floor(r.y + r.h + 0.5f)));
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) put(dst.at(x, y), c.r, c.g, c.b, c.a, mode);
}

// Sample src at texel-space coordinates (u, v in pixels, centres at +0.5).
inline void sample(const Image& src, float u, float v, bool linear, float out[4]) {
    if (src.w <= 0 || src.h <= 0) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    if (!linear) {
        const int x = std::clamp(int(std::floor(u)), 0, src.w - 1);
        const int y = std::clamp(int(std::floor(v)), 0, src.h - 1);
        const uint8_t* p = src.at(x, y);
        for (int i = 0; i < 4; ++i) out[i] = p[i] / 255.f;
        return;
    }
    const float fx = u - 0.5f, fy = v - 0.5f;
    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
    const float tx = fx - x0, ty = fy - y0;
    const int xa = std::clamp(x0, 0, src.w - 1), xb = std::clamp(x0 + 1, 0, src.w - 1);
    const int ya = std::clamp(y0, 0, src.h - 1), yb = std::clamp(y0 + 1, 0, src.h - 1);
    const uint8_t *p00 = src.at(xa, ya), *p10 = src.at(xb, ya), *p01 = src.at(xa, yb), *p11 = src.at(xb, yb);
    for (int i = 0; i < 4; ++i) {
        const float top = p00[i] + (p10[i] - p00[i]) * tx;
        const float bot = p01[i] + (p11[i] - p01[i]) * tx;
        out[i] = (top + (bot - top) * ty) / 255.f;
    }
}

// SDL_RenderTexture: src rect (pixels of src) stretched over dst rect, pixel centres sampled.
inline void draw_texture(Image& dst, const Image& src, const Rect& s, const Rect& d, bool linear, Color mod,
                         Blend mode, Clip clip) {
    if (d.w <= 0 || d.h <= 0 || s.w <= 0 || s.h <= 0) return;
    const int x0 = std::max(clip.x0, int(std::floor(d.x + 0.5f)));
    const int y0 = std::max(clip.y0, int(std::floor(d.y + 0.5f)));
    const int x1 = std::min(clip.x1, int(std::floor(d.x + d.w + 0.5f)));
    const int y1 = std::min(clip.y1, int(std::floor(d.y + d.h + 0.5f)));
    const float sx = s.w / d.w, sy = s.h / d.h;
    // nxspeed: a 1:1 opaque draw is a row copy. With nearest sampling that holds for any offset; with linear
    // sampling only when the source and destination grids line up (integer s - d): every sample then sits
    // exactly on a texel centre, the bilinear weights are 0 and the result is that texel, bit for bit
    // (n/255*255 rounds back to n). The scan picture (1280x720 TV frame on the 1280x720 window, LINEAR,
    // BLENDMODE_NONE) takes this path every swap instead of ~0.9 M float bilinear samples.
    const bool aligned = !linear || (std::floor(s.x - d.x) == s.x - d.x && std::floor(s.y - d.y) == s.y - d.y);
    const bool copy = mode == Blend::none && aligned && sx == 1.f && sy == 1.f && mod.r == 1.f && mod.g == 1.f &&
                      mod.b == 1.f && mod.a == 1.f;
    for (int y = y0; y < y1; ++y) {
        const float v = s.y + (y + 0.5f - d.y) * sy;
        if (copy) {
            const int sy0 = std::clamp(int(std::floor(v)), 0, src.h - 1);
            const int sx0 = int(std::floor(s.x + (x0 + 0.5f - d.x)));
            if (sx0 >= 0 && sx0 + (x1 - x0) <= src.w && (!linear || (v >= 0.5f && v <= src.h - 0.5f))) {
                std::memcpy(dst.at(x0, y), src.at(sx0, sy0), size_t(x1 - x0) * 4);
                g_stats.copy_px += uint64_t(x1 - x0);
                continue;
            }
        }
        g_stats.sampled_px += uint64_t(std::max(0, x1 - x0));
        for (int x = x0; x < x1; ++x) {
            float t[4];
            sample(src, s.x + (x + 0.5f - d.x) * sx, v, linear, t);
            put(dst.at(x, y), t[0] * mod.r, t[1] * mod.g, t[2] * mod.b, t[3] * mod.a, mode);
        }
    }
}

// SDL_RenderGeometry: triangles (indexed or not), colour * optional texture (normalised uv), pixel centres.
inline void draw_triangles(Image& dst, const Image* tex, const Vertex* v, int nv, const int* idx, int ni, bool linear,
                           Blend mode, Clip clip) {
    const int count = idx ? ni : nv;
    for (int t = 0; t + 2 < count; t += 3) {
        const Vertex& a = v[idx ? idx[t] : t];
        const Vertex& b = v[idx ? idx[t + 1] : t + 1];
        const Vertex& c = v[idx ? idx[t + 2] : t + 2];
        const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (area == 0.f) continue;
        const int x0 = std::max(clip.x0, int(std::floor(std::min({a.x, b.x, c.x}))));
        const int y0 = std::max(clip.y0, int(std::floor(std::min({a.y, b.y, c.y}))));
        const int x1 = std::min(clip.x1, int(std::ceil(std::max({a.x, b.x, c.x}))));
        const int y1 = std::min(clip.y1, int(std::ceil(std::max({a.y, b.y, c.y}))));
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const float px = x + 0.5f, py = y + 0.5f;
                const float w0 = ((b.x - px) * (c.y - py) - (c.x - px) * (b.y - py)) / area;
                const float w1 = ((c.x - px) * (a.y - py) - (a.x - px) * (c.y - py)) / area;
                const float w2 = 1.f - w0 - w1;
                if (w0 < 0.f || w1 < 0.f || w2 < 0.f) continue;
                float r = a.c.r * w0 + b.c.r * w1 + c.c.r * w2;
                float g = a.c.g * w0 + b.c.g * w1 + c.c.g * w2;
                float bl = a.c.b * w0 + b.c.b * w1 + c.c.b * w2;
                float al = a.c.a * w0 + b.c.a * w1 + c.c.a * w2;
                if (tex) {
                    const float u = (a.u * w0 + b.u * w1 + c.u * w2) * tex->w;
                    const float vv = (a.v * w0 + b.v * w1 + c.v * w2) * tex->h;
                    float s[4];
                    sample(*tex, u, vv, linear, s);
                    r *= s[0]; g *= s[1]; bl *= s[2]; al *= s[3];
                }
                put(dst.at(x, y), r, g, bl, al, mode);
            }
        }
    }
}

}  // namespace nwii::nx::soft

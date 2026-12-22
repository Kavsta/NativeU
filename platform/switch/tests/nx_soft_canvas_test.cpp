// nxm2: CPU canvas behind the Switch SDL_Renderer shim (nx/soft_canvas.h) on synthetic pictures: clear, blend
// modes, nearest/linear stretch, exact 1:1 copy, clipping, indexed triangle coverage and texturing.
#include "nx/soft_canvas.h"

#include <cstdio>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

using namespace nwii::nx::soft;

static bool px(const Image& i, int x, int y, int r, int g, int b, int a, int tol = 1) {
    const uint8_t* p = i.at(x, y);
    auto near = [tol](int u, int v) { return u - v <= tol && v - u <= tol; };
    return near(p[0], r) && near(p[1], g) && near(p[2], b) && near(p[3], a);
}

int main() {
    Image dst;
    dst.resize(8, 8);
    clear(dst, {0, 0, 0, 1});
    CHECK(px(dst, 3, 3, 0, 0, 0, 255));

    // fill: opaque none, then 50 % blend over it
    fill_rect(dst, {0, 0, 4, 4}, {1, 0, 0, 1}, Blend::none, full_clip(dst));
    CHECK(px(dst, 0, 0, 255, 0, 0, 255) && px(dst, 3, 3, 255, 0, 0, 255) && px(dst, 4, 4, 0, 0, 0, 255));
    fill_rect(dst, {0, 0, 2, 2}, {0, 0, 1, 0.5f}, Blend::blend, full_clip(dst));
    CHECK(px(dst, 0, 0, 128, 0, 128, 255, 2));
    // clip: nothing outside [2,6)
    fill_rect(dst, {0, 6, 8, 2}, {0, 1, 0, 1}, Blend::none, Clip{2, 0, 6, 8});
    CHECK(px(dst, 1, 7, 0, 0, 0, 255) && px(dst, 2, 7, 0, 255, 0, 255) && px(dst, 6, 7, 0, 0, 0, 255));
    // add / mod
    Image m;
    m.resize(1, 1);
    clear(m, {0.5f, 0.5f, 0.5f, 1});
    fill_rect(m, {0, 0, 1, 1}, {0.25f, 0.25f, 0.25f, 1}, Blend::add, full_clip(m));
    CHECK(px(m, 0, 0, 191, 191, 191, 255, 2));
    fill_rect(m, {0, 0, 1, 1}, {0.5f, 0.0f, 1.0f, 1}, Blend::mod, full_clip(m));
    CHECK(px(m, 0, 0, 96, 0, 191, 255, 2));

    // 2x2 source stretched to 4x4 with nearest: quadrants
    Image src;
    src.resize(2, 2);
    const uint8_t q[4][4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 255}};
    for (int i = 0; i < 4; ++i)
        for (int c = 0; c < 4; ++c) src.at(i % 2, i / 2)[c] = q[i][c];
    Image big;
    big.resize(4, 4);
    draw_texture(big, src, {0, 0, 2, 2}, {0, 0, 4, 4}, false, {}, Blend::none, full_clip(big));
    CHECK(px(big, 0, 0, 255, 0, 0, 255) && px(big, 3, 0, 0, 255, 0, 255) && px(big, 0, 3, 0, 0, 255, 255) &&
          px(big, 3, 3, 255, 255, 255, 255) && px(big, 1, 1, 255, 0, 0, 255));
    // linear: the centre between red and green on the top row is a mix
    draw_texture(big, src, {0, 0, 2, 2}, {0, 0, 4, 4}, true, {}, Blend::none, full_clip(big));
    CHECK(big.at(1, 0)[0] > 100 && big.at(1, 0)[1] > 30 && big.at(0, 0)[0] == 255);
    // 1:1 copy at an offset (fast path) + colour mod
    Image out;
    out.resize(4, 4);
    draw_texture(out, src, {0, 0, 2, 2}, {1, 1, 2, 2}, false, {}, Blend::none, full_clip(out));
    CHECK(px(out, 1, 1, 255, 0, 0, 255) && px(out, 2, 2, 255, 255, 255, 255) && px(out, 0, 0, 0, 0, 0, 0));
    draw_texture(out, src, {0, 0, 2, 2}, {0, 0, 2, 2}, false, {0.5f, 1, 1, 1}, Blend::none, full_clip(out));
    CHECK(px(out, 0, 0, 128, 0, 0, 255, 2));

    // triangles: two triangles covering a 4x4 quad, vertex colour only
    Image tri;
    tri.resize(6, 6);
    const Vertex v[4] = {{1, 1, {1, 1, 0, 1}, 0, 0}, {5, 1, {1, 1, 0, 1}, 1, 0}, {5, 5, {1, 1, 0, 1}, 1, 1},
                         {1, 5, {1, 1, 0, 1}, 0, 1}};
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    draw_triangles(tri, nullptr, v, 4, idx, 6, false, Blend::none, full_clip(tri));
    int covered = 0;
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 6; ++x) covered += tri.at(x, y)[3] != 0;
    CHECK(covered == 16);
    CHECK(px(tri, 1, 1, 255, 255, 0, 255) && px(tri, 4, 4, 255, 255, 0, 255) && px(tri, 0, 0, 0, 0, 0, 0));
    // textured: uv over the 2x2 source maps quadrants again (white vertex colour)
    Image ttri;
    ttri.resize(4, 4);
    const Vertex w[4] = {{0, 0, {1, 1, 1, 1}, 0, 0}, {4, 0, {1, 1, 1, 1}, 1, 0}, {4, 4, {1, 1, 1, 1}, 1, 1},
                         {0, 4, {1, 1, 1, 1}, 0, 1}};
    draw_triangles(ttri, &src, w, 4, idx, 6, false, Blend::none, full_clip(ttri));
    CHECK(px(ttri, 0, 0, 255, 0, 0, 255) && px(ttri, 3, 0, 0, 255, 0, 255) && px(ttri, 0, 3, 0, 0, 255, 255) &&
          px(ttri, 3, 3, 255, 255, 255, 255));
    // non-indexed draw with a degenerate triangle draws nothing
    Image none;
    none.resize(2, 2);
    const Vertex d[3] = {{0, 0, {1, 1, 1, 1}, 0, 0}, {1, 1, {1, 1, 1, 1}, 0, 0}, {2, 2, {1, 1, 1, 1}, 0, 0}};
    draw_triangles(none, nullptr, d, 3, nullptr, 0, false, Blend::none, full_clip(none));
    CHECK(px(none, 0, 0, 0, 0, 0, 0) && px(none, 1, 1, 0, 0, 0, 0));

    // nxspeed: linear 1:1 on an aligned grid = row copy, bit-identical to the per-pixel bilinear reference
    // (every byte value 0..255 in every channel, alpha included); non-aligned offsets keep sampling.
    {
        Image pic;
        pic.resize(37, 23);
        uint32_t seed = 12345;
        for (auto& b : pic.px) { seed = seed * 1664525u + 1013904223u; b = uint8_t(seed >> 24); }
        for (int i = 0; i < 256; ++i) pic.px[size_t(i) * 4 % pic.px.size()] = uint8_t(i);
        const auto reference = [&](Image& out, const Rect& sr, const Rect& dr) {
            for (int y = 0; y < out.h; ++y)
                for (int x = 0; x < out.w; ++x) {
                    const int xi = x, yi = y;
                    if (xi + 0.5f < dr.x || yi + 0.5f < dr.y || xi + 0.5f > dr.x + dr.w || yi + 0.5f > dr.y + dr.h) continue;
                    float t[4];
                    sample(pic, sr.x + (xi + 0.5f - dr.x), sr.y + (yi + 0.5f - dr.y), true, t);
                    put(out.at(xi, yi), t[0], t[1], t[2], t[3], Blend::none);
                }
        };
        Image fast, slow;
        fast.resize(37, 23);
        slow.resize(37, 23);
        g_stats = {};
        draw_texture(fast, pic, {0, 0, 37, 23}, {0, 0, 37, 23}, true, {}, Blend::none, full_clip(fast));
        reference(slow, {0, 0, 37, 23}, {0, 0, 37, 23});
        CHECK(fast.px == slow.px);
        CHECK(g_stats.copy_px == 37u * 23u && g_stats.sampled_px == 0);
        // integer source offset (sub-rect) still copies
        Image f2, s2;
        f2.resize(10, 8);
        s2.resize(10, 8);
        g_stats = {};
        draw_texture(f2, pic, {5, 3, 10, 8}, {0, 0, 10, 8}, true, {}, Blend::none, full_clip(f2));
        reference(s2, {5, 3, 10, 8}, {0, 0, 10, 8});
        CHECK(f2.px == s2.px && g_stats.sampled_px == 0);
        // half-pixel offset: a real filter, not a copy
        g_stats = {};
        draw_texture(f2, pic, {5.5f, 3, 10, 8}, {0, 0, 10, 8}, true, {}, Blend::none, full_clip(f2));
        CHECK(g_stats.sampled_px > 0);
        // blend mode or colour mod: sampled
        g_stats = {};
        draw_texture(f2, pic, {5, 3, 10, 8}, {0, 0, 10, 8}, true, {}, Blend::blend, full_clip(f2));
        CHECK(g_stats.sampled_px == 80u && g_stats.copy_px == 0);
        // full_cover_copy: exact window cover yes; letterboxed / clipped / blended / too small source no
        CHECK(full_cover_copy(fast, pic, {0, 0, 37, 23}, {0, 0, 37, 23}, true, {}, Blend::none, full_clip(fast)));
        CHECK(!full_cover_copy(fast, pic, {0, 0, 36, 23}, {1, 0, 36, 23}, true, {}, Blend::none, full_clip(fast)));
        CHECK(!full_cover_copy(fast, pic, {0, 0, 37, 23}, {0, 0, 37, 23}, true, {}, Blend::blend, full_clip(fast)));
        CHECK(!full_cover_copy(fast, pic, {0, 0, 37, 23}, {0, 0, 37, 23}, true, {0.5f, 1, 1, 1}, Blend::none,
                               full_clip(fast)));
        CHECK(!full_cover_copy(fast, pic, {0, 0, 37, 23}, {0, 0, 37, 23}, true, {}, Blend::none, Clip{0, 1, 37, 23}));
        CHECK(!full_cover_copy(fast, pic, {0.5f, 0, 37, 23}, {0, 0, 37, 23}, true, {}, Blend::none, full_clip(fast)));
        Image wide;
        wide.resize(40, 23);
        CHECK(!full_cover_copy(wide, pic, {0, 0, 37, 23}, {0, 0, 37, 23}, true, {}, Blend::none, full_clip(wide)));
        // a dropped clear is exactly overwritten: clear + cover copy == cover copy alone
        Image a, b;
        a.resize(37, 23);
        b.resize(37, 23);
        clear(a, {0, 0, 0, 1});
        draw_texture(a, pic, {0, 0, 37, 23}, {0, 0, 37, 23}, true, {}, Blend::none, full_clip(a));
        draw_texture(b, pic, {0, 0, 37, 23}, {0, 0, 37, 23}, true, {}, Blend::none, full_clip(b));
        CHECK(a.px == b.px);
        g_stats = {};
        clear(a, {0, 0, 0, 1});
        CHECK(g_stats.cleared_px == 37u * 23u && px(a, 36, 22, 0, 0, 0, 255, 0));
    }

    if (g_failures == 0) std::printf("nx_soft_canvas_test: all passed\n");
    return g_failures == 0 ? 0 : 1;
}

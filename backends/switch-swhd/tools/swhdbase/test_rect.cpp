// SPDX-License-Identifier: MPL-2.0
// (swhd-base) MPL-2.0. Host unit tests of runtime/src/yexp/yexp_rect.h (YEXP_RECT), synthetic data only.
#include "yexp_rect.h"

#include <algorithm>
#include <array>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace yr = yexp_rect;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const char* what) {
    g_checks++;
    if (!ok) {
        g_fail++;
        std::printf("FAIL: %s\n", what);
    }
}

using Quad = std::array<float, 16>;
static Quad to_floats(const uint32_t* w) {
    Quad q;
    std::memcpy(q.data(), w, sizeof(float) * 16);
    return q;
}
// convert 4 input corners (only the first 3 count); ok = converted and the word after the 16 untouched
static Quad convert(const float (&v)[4][4], float w, float h, bool halfZ, bool& ok) {
    std::array<uint32_t, 20> words{};
    std::memcpy(words.data(), v, sizeof v);
    words[16] = 0xDEADBEEFu;
    ok = yr::window_rect_to_clip(words.data(), 16, w, h, halfZ) && words[16] == 0xDEADBEEFu;
    return to_floats(words.data());
}
static float area(const Quad& q, unsigned a, unsigned b, unsigned c) {
    return (q[b * 4] - q[a * 4]) * (q[c * 4 + 1] - q[a * 4 + 1]) - (q[c * 4] - q[a * 4]) * (q[b * 4 + 1] - q[a * 4 + 1]);
}
static void bounds(const Quad& q, float lo[2], float hi[2]) {
    lo[0] = lo[1] = 1e9f;
    hi[0] = hi[1] = -1e9f;
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 2; ++k) {
            lo[k] = std::min(lo[k], q[i * 4 + k]);
            hi[k] = std::max(hi[k], q[i * 4 + k]);
        }
}
// window row / column a clip-space point lands on through window_viewport (row = yc * ys + yo, col = xc * xs + xo),
// and the depth written (ndc z = halfZ ? z : (z + 1) / 2; depth = near + ndc (far - near))
static void to_window(const uint32_t vp[6], bool halfZ, float xc, float yc, float zc, float& col, float& row,
                      float& depth) {
    float f[6];
    std::memcpy(f, vp, sizeof f);
    col = xc * f[0] + f[1];
    row = yc * f[2] + f[3];
    const float nearZ = halfZ ? f[5] : f[5] - f[4], farZ = f[5] + f[4];
    const float ndc = halfZ ? zc : (zc + 1.0f) * 0.5f;
    depth = nearZ + ndc * (farZ - nearZ);
}

// the quad's corners in framebuffer pixels (row 0 at the top) through window_viewport
static Quad in_framebuffer(const Quad& q, float w, float h) {
    uint32_t vp[6];
    yr::window_viewport(w, h, true, vp);
    Quad out = q;
    for (unsigned i = 0; i < 4; ++i) {
        float depth;
        to_window(vp, true, q[i * 4], q[i * 4 + 1], q[i * 4 + 2], out[i * 4], out[i * 4 + 1], depth);
    }
    return out;
}

int main() {
    // ---- flags
    uint16_t f = 0;
    f = yr::apply(f, 0, 1);
    check(f == 1 && yr::on(f, 0), "state 0 on");
    f = yr::apply(f, 8, 7);
    check(f == 0x101 && yr::on(f, 8), "state 8 on (any non-zero enable)");
    f = yr::apply(f, 0, 0);
    check(f == 0x100 && !yr::on(f, 0), "state 0 off, 8 kept");
    check(yr::apply(f, 9, 1) == f && yr::apply(f, 0xFFFFFFFFu, 1) == f, "unknown ids ignored");
    check(!yr::on(0xFFFF, 9), "on() of an unknown id");
    // ---- the word
    check(yr::parse_mode(nullptr) == 0 && yr::parse_mode("") == 0 && yr::parse_mode("0") == 0, "word off");
    check(yr::parse_mode("1") == 1 && yr::parse_mode("2") == 2, "word on / log");
    check(yr::parse_mode("3") == 0 && yr::parse_mode("11") == 0 && yr::parse_mode("x") == 0, "garbage = off");
    // ---- draw shape
    const uint16_t s0 = 1u << yr::kClear;
    check(yr::window_rect_draw(s0, 4, false, 0, 1, 0, 0, true, true) == yr::kOk, "helper rect (count 4)");
    check(yr::window_rect_draw(s0, 3, false, 0, 1, 0, 0, true, true) == yr::kOk, "one rect of 3 corners");
    check(yr::window_rect_draw(s0, 4, false, 0, 0, 0, 0, true, true) == yr::kOk, "instances 0 = 1");
    check(yr::window_rect_draw(0, 4, false, 0, 1, 0, 0, true, true) == yr::kNotState0, "state 0 off");
    check(yr::window_rect_draw(1u << 2, 4, false, 0, 1, 0, 0, true, true) == yr::kNotState0, "copy state alone");
    check(yr::window_rect_draw(s0 | (1u << 8), 4, false, 0, 1, 0, 0, true, true) == yr::kState8, "state 8 refused");
    check(yr::window_rect_draw(s0, 2, false, 0, 1, 0, 0, true, true) == yr::kCount, "count 2");
    check(yr::window_rect_draw(s0, 5, false, 0, 1, 0, 0, true, true) == yr::kCount, "count 5");
    check(yr::window_rect_draw(s0, 8, false, 0, 1, 0, 0, true, true) == yr::kCount, "two rects");
    check(yr::window_rect_draw(s0, 4, true, 0, 1, 0, 0, true, true) == yr::kIndexed, "indexed");
    check(yr::window_rect_draw(s0, 4, false, 4, 1, 0, 0, true, true) == yr::kFirstVertex, "base vertex");
    check(yr::window_rect_draw(s0, 4, false, 0, 2, 0, 0, true, true) == yr::kInstanced, "instanced");
    check(yr::window_rect_draw(s0, 4, false, 0, 1, 1, 0, true, true) == yr::kVertexInputs, "vs attributes");
    check(yr::window_rect_draw(s0, 4, false, 0, 1, 0, 1, true, true) == yr::kVertexSamplers, "vs samplers");
    check(yr::window_rect_draw(s0, 4, false, 0, 1, 0, 0, false, true) == yr::kUniforms, "vs uniforms not registers");
    check(yr::window_rect_draw(s0, 4, false, 0, 1, 0, 0, true, false) == yr::kVte, "vs translated for window space");
    for (unsigned r = 0; r < yr::kRefusals; ++r) check(std::strcmp(yr::refusal_name(r), "?") != 0, "every refusal named");
    check(std::strcmp(yr::refusal_name(yr::kRefusals), "?") == 0, "out of range name");
    check(std::strcmp(yr::refusal_name(yr::kOk), "ok") == 0 && std::strcmp(yr::refusal_name(yr::kNotState0), "state 0 off") == 0 &&
              std::strcmp(yr::refusal_name(yr::kCorners), "corners") == 0 &&
              std::strcmp(yr::refusal_name(yr::kVte), "vte") == 0 &&
              std::strcmp(yr::refusal_name(yr::kTarget), "target") == 0,
          "names in enum order");

    // ---- corners: the helper's full 1280x720 rect, Z order, 4th corner stale
    bool ok = false;
    const float full[4][4] = {{0, 0, 0.25f, 7}, {1280, 0, 0.25f, 7}, {0, 720, 0.25f, 7}, {9e9f, -3, 5, 5}};
    Quad q = convert(full, 1280, 720, true, ok);
    check(ok, "full rect converts");
    float lo[2], hi[2];
    bounds(q, lo, hi);
    check(lo[0] == -1 && lo[1] == -1 && hi[0] == 1 && hi[1] == 1, "covers the whole target");
    bool zw = true;
    for (unsigned i = 0; i < 4; ++i) zw = zw && q[i * 4 + 2] == 0.25f && q[i * 4 + 3] == 1.0f;
    check(zw, "half-Z: z kept, w one");
    // a perimeter quad: no two corners equal, every corner a box corner, (0,1,2)(0,2,3) both non-degenerate
    check(area(q, 0, 1, 2) != 0 && area(q, 0, 2, 3) != 0, "both triangles have area");
    check(std::fabs(area(q, 0, 1, 2)) + std::fabs(area(q, 0, 2, 3)) == 8.0f, "the triangles tile the square (cross products: 2x area)");
    const float raw = (full[1][0] - full[0][0]) * (full[2][1] - full[0][1]) -
                      (full[2][0] - full[0][0]) * (full[1][1] - full[0][1]);
    Quad fb = in_framebuffer(q, 1280, 720);
    check(area(fb, 0, 1, 2) * raw > 0 && area(fb, 0, 2, 3) * raw > 0, "framebuffer winding kept");
    check(area(q, 0, 1, 2) * raw < 0, "clip-space order is the opposite (clip y up)");
    // not half-Z: z written as 2 z - 1 so the shader's (z + 1) / 2 gives it back
    q = convert(full, 1280, 720, false, ok);
    zw = true;
    for (unsigned i = 0; i < 4; ++i) zw = zw && q[i * 4 + 2] == -0.5f && q[i * 4 + 3] == 1.0f;
    check(ok && zw, "-1..1 shader: z = 2 z - 1");
    // opposite winding
    const float rev[4][4] = {{0, 0, 0, 5}, {0, 720, 0, 5}, {1280, 720, 0, 5}, {1280, 0, 0, 5}};
    q = convert(rev, 1280, 720, true, ok);
    fb = in_framebuffer(q, 1280, 720);
    check(ok && area(fb, 0, 1, 2) < 0 && area(fb, 0, 2, 3) < 0, "opposite framebuffer winding kept");
    zw = true;
    for (unsigned i = 0; i < 4; ++i) zw = zw && q[i * 4 + 3] == 1.0f;
    check(zw, "opposite winding: w one");
    // partial rect: pixels from the top-left -> clip y up
    const float part[4][4] = {{320, 0, 1, 1}, {640, 0, 1, 1}, {320, 180, 1, 1}, {0, 0, 0, 0}};
    q = convert(part, 1280, 720, true, ok);
    bounds(q, lo, hi);
    check(ok && lo[0] == -0.5f && hi[0] == 0.0f && lo[1] == 0.5f && hi[1] == 1.0f, "partial rect");
    // the corner that is not given (any of the 4 may be the derived one)
    const float missTL[4][4] = {{640, 0, 0, 1}, {640, 360, 0, 1}, {0, 360, 0, 1}, {0, 0, 0, 0}};
    q = convert(missTL, 1280, 720, true, ok);
    bounds(q, lo, hi);
    check(ok && lo[0] == -1 && hi[0] == 0 && lo[1] == 0 && hi[1] == 1, "derived top-left corner");

    // ---- through the viewport: clip corners land on the pixel corners, depth = the given z
    for (const bool halfZ : {true, false}) {
        uint32_t vp[6];
        yr::window_viewport(1280, 720, halfZ, vp);
        const float in[4][4] = {{100, 50, 0.75f, 1}, {300, 50, 0.75f, 1}, {100, 250, 0.75f, 1}, {0, 0, 0, 0}};
        q = convert(in, 1280, 720, halfZ, ok);
        float cmin = 1e9f, cmax = -1e9f, rmin = 1e9f, rmax = -1e9f;
        bool depthOk = true;
        for (unsigned i = 0; i < 4; ++i) {
            float col, row, depth;
            to_window(vp, halfZ, q[i * 4], q[i * 4 + 1], q[i * 4 + 2], col, row, depth);
            cmin = std::min(cmin, col), cmax = std::max(cmax, col), rmin = std::min(rmin, row), rmax = std::max(rmax, row);
            depthOk = depthOk && std::fabs(depth - 0.75f) < 1e-6f;
        }
        check(ok && std::fabs(cmin - 100) < 1e-3f && std::fabs(cmax - 300) < 1e-3f && std::fabs(rmin - 50) < 1e-3f &&
                  std::fabs(rmax - 250) < 1e-3f,
              halfZ ? "half-Z: window corners" : "-1..1: window corners");
        check(depthOk, halfZ ? "half-Z: depth" : "-1..1: depth");
        float f6[6];
        std::memcpy(f6, vp, sizeof f6);
        const float nearZ = halfZ ? f6[5] : f6[5] - f6[4], farZ = f6[5] + f6[4];
        check(nearZ == 0.0f && farZ == 1.0f, "viewport depth range 0..1");
        check(f6[2] < 0, "GX2 viewport y scale negative (row 0 at the top)");
    }

    // ---- refused, words untouched
    const float tri[4][4] = {{0, 0, 0, 1}, {100, 10, 0, 1}, {0, 50, 0, 1}, {0, 0, 0, 1}};
    const float flat[4][4] = {{0, 0, 0, 1}, {100, 0, 0, 1}, {50, 0, 0, 1}, {0, 0, 0, 1}};
    const float dup[4][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}, {10, 10, 0, 1}, {0, 0, 0, 1}};
    const float diag[4][4] = {{0, 0, 0, 1}, {10, 10, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}};
    const float nan[4][4] = {{0, 0, 0, 1}, {std::nanf(""), 0, 0, 1}, {10, 10, 0, 1}, {0, 0, 0, 1}};
    const float infz[4][4] = {{0, 0, INFINITY, 1}, {10, 0, 0, 1}, {0, 10, 0, 1}, {0, 0, 0, 1}};
    const float huge[4][4] = {{0, 0, 0, 1}, {70000, 0, 0, 1}, {0, 10, 0, 1}, {0, 0, 0, 1}};
    for (const auto* bad : {&tri, &flat, &dup, &diag, &nan, &infz, &huge}) {
        std::array<uint32_t, 16> words{}, copy{};
        std::memcpy(words.data(), *bad, sizeof *bad);
        copy = words;
        check(!yr::window_rect_to_clip(words.data(), 16, 1280, 720, true) && words == copy, "refused, untouched");
    }
    const float edge[4][4] = {{-65536, 0, 0, 1}, {65536, 0, 0, 1}, {-65536, 10, 0, 1}, {0, 0, 0, 1}};
    q = convert(edge, 1280, 720, true, ok);
    check(ok, "range limit inclusive");
    std::array<uint32_t, 16> words{};
    std::memcpy(words.data(), full, sizeof full);
    check(!yr::window_rect_to_clip(words.data(), 15, 1280, 720, true), "short buffer refused");
    check(!yr::window_rect_to_clip(words.data(), 16, 0, 720, true) &&
              !yr::window_rect_to_clip(words.data(), 16, 1280, 0, true) &&
              !yr::window_rect_to_clip(words.data(), 16, NAN, 720, true),
          "no target size refused");
    check(!yr::window_rect_to_clip(nullptr, 16, 1280, 720, true), "null refused");

    // ---- (yexprect2) where the corners come from: the uniform offsets + remapped entries (a record keeps both; the
    // decompiler's uniformMode it does not). Shapes from the transstd package's vertex records (synthetic values):
    // FULL_CFILE always 256 registers; REMAPPED with registers 0..2 among others.
    struct E { uint32_t indexOffset; };
    const std::vector<E> none, r012{{0}, {16}, {32}}, mixed{{208}, {192}, {32}, {0}, {64}, {16}}, r01{{0}, {16}},
        r123{{16}, {32}, {48}}, odd{{0}, {16}, {40}}, high{{0}, {16}, {32 + 64}}, far{{0}, {16}, {32 + 512}};
    check(yr::corner_registers(0, 256, -1, none, 0), "register file (256) = corners");
    check(yr::corner_registers(64, 4, -1, none, 0), "register file of 4 at an offset");
    check(!yr::corner_registers(0, 3, -1, none, 0), "register file of 3: the quad's 4th vertex reads register 3");
    check(!yr::corner_registers(-1, 256, -1, none, 0), "no register file, no remap (a record's default offsets)");
    check(yr::corner_registers(-1, 0, 0, r012, 0), "remapped 0, 1, 2");
    check(yr::corner_registers(-1, 0, 32, mixed, 0), "remapped 0..2 among others, any order");
    check(!yr::corner_registers(-1, 0, 0, r012, 1), "remapped + a uniform block refused");
    check(!yr::corner_registers(-1, 0, 0, r01, 0), "register 2 missing");
    check(!yr::corner_registers(-1, 0, 0, r123, 0), "register 0 missing");
    check(!yr::corner_registers(-1, 0, 0, odd, 0), "a byte offset inside a register is not one");
    check(!yr::corner_registers(-1, 0, 0, high, 0), "register 6 is not register 2");
    check(!yr::corner_registers(-1, 0, 0, far, 0), "register 34 is not register 2 (no shift past the mask)");
    check(!yr::corner_registers(-1, 0, -1, r012, 0), "entries without the remapped array (offset -1) refused");
    check(!yr::corner_registers(-1, 0, 0, none, 0), "remapped array without entries");

    // ---- (gapsrect) state 8: clear colour as depth
    check(yr::state8_clear(0x101) && yr::state8_clear(0x1FF), "states 0 + 8: the colour-as-depth clear");
    check(!yr::state8_clear(0x100) && !yr::state8_clear(0x001) && !yr::state8_clear(0), "state 8 alone / state 0 alone: not it");
    check(yr::state8_alias(0x40001000, 0x40001000), "same address: the alias");
    check(yr::state8_alias(0x40001000, 0x40001500) && yr::state8_alias(0x40001700, 0x40001000), "swizzle bits 0x700 ignored");
    check(!yr::state8_alias(0x40001000, 0x40001800) && !yr::state8_alias(0x40001000, 0x40002000), "other bits: another surface");
    check(!yr::state8_alias(0x40001000, 0x40001080), "bit 7 is an address bit");
    check(!yr::state8_alias(0, 0) && !yr::state8_alias(0x40001000, 0) && !yr::state8_alias(0, 0x40001000), "no buffer: no alias");
    check(!yr::state8_alias(0, 0x500) && !yr::state8_alias(0x300, 0), "no buffer: swizzle bits alone are no address");
    {
        float in[4] = {0.25f, 0.5f, 0.75f, 1.0f}, out[4] = {9, 9, 9, 9};
        uint32_t w[4];
        std::memcpy(w, in, sizeof w);
        yr::state8_value(w, out);
        check(out[0] == 0.25f && out[1] == 0.5f && out[2] == 0.75f && out[3] == 1.0f, "pixel register 0 is the value");
        float bad[4] = {NAN, INFINITY, -INFINITY, -3.2e38f};
        std::memcpy(w, bad, sizeof w);
        yr::state8_value(w, out);
        check(out[0] == 0 && out[1] == 0 && out[2] == 0 && out[3] == 0, "NaN / inf / huge -> 0");
        const float edge[4] = {2.9e38f, -2.9e38f, -0.0f, 1e-30f};
        std::memcpy(w, edge, sizeof w);
        yr::state8_value(w, out);
        check(out[0] == 2.9e38f && out[1] == -2.9e38f && out[3] == 1e-30f, "finite values below 3e38 kept");
        yr::state8_value(nullptr, out);
        check(out[0] == 0 && out[1] == 0 && out[2] == 0 && out[3] == 0, "no register: 0");
        yr::rgba8_from_bits(0xFF4C4C4Cu, out);  // Yoshi's GamePad clear (corner z -2.71559e+38)
        check(std::fabs(out[0] - 76 / 255.0f) < 1e-6f && out[1] == out[0] && out[2] == out[0] && out[3] == 1.0f,
              "z bits FF4C4C4C = grey 0x4C, alpha 1");
        yr::rgba8_from_bits(0x04030201u, out);
        check(std::fabs(out[0] - 1 / 255.0f) < 1e-7f && std::fabs(out[1] - 2 / 255.0f) < 1e-7f &&
                  std::fabs(out[2] - 3 / 255.0f) < 1e-7f && std::fabs(out[3] - 4 / 255.0f) < 1e-7f,
              "byte 0 = R (memory order)");
    }
    {
        auto words = [](const float (&v)[3][4]) {
            std::array<uint32_t, 12> w{};
            std::memcpy(w.data(), v, sizeof v);
            return w;
        };
        uint32_t box[4] = {7, 7, 7, 7};
        const float pad[3][4] = {{0, 0, 0, 1}, {854, 0, 0, 1}, {0, 480, 0, 1}};
        auto w = words(pad);
        check(yr::pixel_box(w.data(), 854, 480, box) && box[0] == 0 && box[1] == 0 && box[2] == 854 && box[3] == 480,
              "whole GamePad buffer");
        const float part[3][4] = {{100, 50, 0, 1}, {20, 50, 0, 1}, {100, 200, 0, 1}};
        w = words(part);
        check(yr::pixel_box(w.data(), 854, 480, box) && box[0] == 20 && box[1] == 50 && box[2] == 100 && box[3] == 200,
              "a part, corners in any order");
        const float over[3][4] = {{-10, -10, 0, 1}, {2000, -10, 0, 1}, {-10, 900, 0, 1}};
        w = words(over);
        check(yr::pixel_box(w.data(), 854, 480, box) && box[0] == 0 && box[1] == 0 && box[2] == 854 && box[3] == 480,
              "clamped to the target");
        const float half[3][4] = {{0.4f, 0.6f, 0, 1}, {10.5f, 0.6f, 0, 1}, {0.4f, 9.4f, 0, 1}};
        w = words(half);
        check(yr::pixel_box(w.data(), 854, 480, box) && box[0] == 0 && box[1] == 1 && box[2] == 11 && box[3] == 9,
              "rounded to the nearest pixel");
        const float flat[3][4] = {{10, 10, 0, 1}, {10, 10, 0, 1}, {10, 300, 0, 1}};
        w = words(flat);
        check(!yr::pixel_box(w.data(), 854, 480, box), "zero width refused");
        const float flaty[3][4] = {{10, 10, 0, 1}, {300, 10, 0, 1}, {10, 10, 0, 1}};
        w = words(flaty);
        check(!yr::pixel_box(w.data(), 854, 480, box), "zero height refused");
        const float off[3][4] = {{900, 0, 0, 1}, {1000, 0, 0, 1}, {900, 100, 0, 1}};
        w = words(off);
        check(!yr::pixel_box(w.data(), 854, 480, box), "outside the target refused");
        const float nan[3][4] = {{0, 0, 0, 1}, {NAN, 0, 0, 1}, {0, 480, 0, 1}};
        w = words(nan);
        check(!yr::pixel_box(w.data(), 854, 480, box), "NaN refused");
        const float nany[3][4] = {{0, 0, 0, 1}, {854, NAN, 0, 1}, {0, 480, 0, 1}};
        w = words(nany);
        check(!yr::pixel_box(w.data(), 854, 480, box), "NaN y refused");
        const float big[3][4] = {{0, 0, 0, 1}, {70000, 0, 0, 1}, {0, 480, 0, 1}};
        w = words(big);
        check(!yr::pixel_box(w.data(), 854, 480, box), "beyond the range refused");
        const float zinf[3][4] = {{0, 0, -2.71559e38f, 1}, {854, 0, -2.71559e38f, 1}, {0, 480, -2.71559e38f, 1}};
        w = words(zinf);
        check(yr::pixel_box(w.data(), 854, 480, box), "z (the colour bits) does not matter");
        w = words(pad);
        check(!yr::pixel_box(w.data(), 0, 480, box) && !yr::pixel_box(w.data(), 854, 0, box) &&
                  !yr::pixel_box(nullptr, 854, 480, box),
              "no target / no registers refused");
        const float tall[3][4] = {{0, 200, 0, 1}, {50, 200, 0, 1}, {0, 300, 0, 1}};  // a target taller than wide
        w = words(tall);
        check(yr::pixel_box(w.data(), 100, 480, box) && box[1] == 200 && box[3] == 300, "y clamped by the height");
        const float third[3][4] = {{0, 0, 0, 1}, {854, 0, 0, 1}, {0, 0, 0, 1}};  // y range only from corner 2
        w = words(third);
        check(!yr::pixel_box(w.data(), 854, 480, box), "corner 2 counts");
        const float third2[3][4] = {{0, 0, 0, 1}, {0, 480, 0, 1}, {500, 0, 0, 1}};  // x range only from corner 2
        w = words(third2);
        check(yr::pixel_box(w.data(), 854, 480, box) && box[2] == 500, "corner 2's x counts");
    }
    {
        const uint32_t whole[4] = {0, 0, 854, 480}, part[4] = {0, 0, 853, 480}, off[4] = {1, 0, 854, 480},
                       offy[4] = {0, 1, 854, 480}, shorty[4] = {0, 0, 854, 479};
        check(yr::covers_whole(whole, 854, 480) && !yr::covers_whole(part, 854, 480) && !yr::covers_whole(off, 854, 480) &&
                  !yr::covers_whole(offy, 854, 480) && !yr::covers_whole(shorty, 854, 480),
              "whole only when the box is the surface");
        uint32_t o[4];
        const uint32_t b[4] = {10, 20, 30, 41};
        yr::scale_box(b, 100, 100, 100, 100, o);
        check(o[0] == 10 && o[1] == 20 && o[2] == 20 && o[3] == 21, "scale 1: x y w h");
        yr::scale_box(b, 100, 100, 75, 75, o);  // 7.5 15 22.5 30.75 -> 7 15 23 31
        check(o[0] == 7 && o[1] == 15 && o[2] == 16 && o[3] == 16, "scale 0.75: edges outward");
        yr::scale_box(b, 100, 100, 150, 50, o);  // x 15..45, y 10..20.5 -> 21
        check(o[0] == 15 && o[1] == 10 && o[2] == 30 && o[3] == 11, "x and y scaled apart");
        const uint32_t edge[4] = {0, 0, 854, 480};
        yr::scale_box(edge, 854, 480, 641, 360, o);
        check(o[0] == 0 && o[1] == 0 && o[2] == 641 && o[3] == 360, "odd size: clamped to the image");
        yr::scale_box(edge, 854, 480, 1281, 721, o);
        check(o[2] == 1281 && o[3] == 721, "scale > 1");
        const uint32_t past[4] = {0, 0, 900, 500};
        yr::scale_box(past, 854, 480, 854, 480, o);
        check(o[2] == 854 && o[3] == 480, "a box past the surface clamped");
    }
    {  // (gapsrect) clip-space rects outside state 0
        auto w4 = [](const float (&v)[4][4]) {
            std::array<uint32_t, 16> w{};
            std::memcpy(w.data(), v, sizeof v);
            return w;
        };
        const float yoshi[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {1, -1, 0, 1}, {-1, -1, 0, 1}};  // the level-load rect
        auto w = w4(yoshi);
        check(yr::clip_rect_quad(w.data()), "whole-target clip quad, 4th = v0 + v2 - v1");
        const float part[4][4] = {{-0.5f, 0.25f, 0.5f, 1}, {0.5f, 0.25f, 0.5f, 1}, {0.5f, -0.75f, 0.5f, 1}, {-0.5f, -0.75f, 0.5f, 1}};
        w = w4(part);
        check(yr::clip_rect_quad(w.data()), "a part, z kept");
        const float rot[4][4] = {{0, 1, 0, 1}, {1, 0, 0, 1}, {0, -1, 0, 1}, {-1, 0, 0, 1}};  // a square at 45 degrees
        w = w4(rot);
        check(yr::clip_rect_quad(w.data()), "a rotated rectangle (right angle at v1)");
        const float wrong3[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {1, -1, 0, 1}, {1, 1, 0, 1}};
        w = w4(wrong3);
        check(!yr::clip_rect_quad(w.data()), "register 3 is not the derived corner");
        const float z3[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {1, -1, 0, 1}, {-1, -1, 0.5f, 1}};
        w = w4(z3);
        check(!yr::clip_rect_quad(w.data()), "z of the 4th differs");
        const float w3[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {1, -1, 0, 1}, {-1, -1, 0, 2}};
        w = w4(w3);
        check(!yr::clip_rect_quad(w.data()), "w of the 4th differs");
        const float y3[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {1, -1, 0, 1}, {-1, -0.5f, 0, 1}};
        w = w4(y3);
        check(!yr::clip_rect_quad(w.data()), "y of the 4th differs");
        const float x3[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {1, -1, 0, 1}, {-0.5f, -1, 0, 1}};
        w = w4(x3);
        check(!yr::clip_rect_quad(w.data()), "x of the 4th differs");
        const float skew[4][4] = {{0, 1, 0, 1}, {1, 1, 0, 1}, {2, -1, 0, 1}, {1, -1, 0, 1}};  // a parallelogram
        w = w4(skew);
        check(!yr::clip_rect_quad(w.data()), "no right angle at v1: the hardware derives another corner");
        const float flat[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {1, 1, 0, 1}, {-1, 1, 0, 1}};
        w = w4(flat);
        check(!yr::clip_rect_quad(w.data()), "flat refused");
        const float ws[4][4] = {{-2, 2, 0, 2}, {2, 2, 0, 2}, {2, -2, 0, 2}, {-2, -2, 0, 2}};
        w = w4(ws);
        check(yr::clip_rect_quad(w.data()), "one w for all (2)");
        const float wmix[4][4] = {{-1, 1, 0, 2}, {1, 1, 0, 1}, {1, -1, 0, 1}, {-1, -1, 0, 2}};
        w = w4(wmix);
        check(!yr::clip_rect_quad(w.data()), "w0 differs from w1");
        const float wmix2[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {1, -1, 0, 2}, {-1, -1, 0, 2}};
        w = w4(wmix2);
        check(!yr::clip_rect_quad(w.data()), "w2 differs from w1");
        const float w0[4][4] = {{-1, 1, 0, 0}, {1, 1, 0, 0}, {1, -1, 0, 0}, {-1, -1, 0, 0}};
        w = w4(w0);
        check(!yr::clip_rect_quad(w.data()), "w 0 refused");
        const float nan[4][4] = {{-1, 1, 0, 1}, {1, 1, 0, 1}, {1, -1, 0, 1}, {-1, -1, NAN, 1}};
        w = w4(nan);
        check(!yr::clip_rect_quad(w.data()) && !yr::clip_rect_quad(nullptr), "NaN / null refused");
        const float big[4][4] = {{-70000, 1, 0, 1}, {1, 1, 0, 1}, {1, -1, 0, 1}, {-70000, -1, 0, 1}};
        w = w4(big);
        check(!yr::clip_rect_quad(w.data()), "out of range refused");
        w = w4(yoshi);
        check(yr::clip_rect_draw(0x004, 4, false, 0, 1, 0, 0, true, w.data()) == yr::kOk, "state 2 rect: drawn");
        check(yr::clip_rect_draw(0, 3, false, 0, 0, 0, 0, true, w.data()) == yr::kOk, "no state, count 3: drawn");
        check(yr::clip_rect_draw(0x001, 4, false, 0, 1, 0, 0, true, w.data()) == yr::kNotState0, "state 0: not this path");
        check(yr::clip_rect_draw(0x100, 4, false, 0, 1, 0, 0, true, w.data()) == yr::kState8, "state 8: not this path");
        check(yr::clip_rect_draw(0, 5, false, 0, 1, 0, 0, true, w.data()) == yr::kCount &&
                  yr::clip_rect_draw(0, 2, false, 0, 1, 0, 0, true, w.data()) == yr::kCount, "count");
        check(yr::clip_rect_draw(0, 4, true, 0, 1, 0, 0, true, w.data()) == yr::kIndexed, "indexed");
        check(yr::clip_rect_draw(0, 4, false, 1, 1, 0, 0, true, w.data()) == yr::kFirstVertex, "base vertex");
        check(yr::clip_rect_draw(0, 4, false, 0, 2, 0, 0, true, w.data()) == yr::kInstanced, "instanced");
        check(yr::clip_rect_draw(0, 4, false, 0, 1, 1, 0, true, w.data()) == yr::kVertexInputs, "vs inputs");
        check(yr::clip_rect_draw(0, 4, false, 0, 1, 0, 1, true, w.data()) == yr::kVertexSamplers, "vs samplers");
        check(yr::clip_rect_draw(0, 4, false, 0, 1, 0, 0, false, w.data()) == yr::kUniforms, "uniform blocks");
        w = w4(wrong3);
        check(yr::clip_rect_draw(0, 4, false, 0, 1, 0, 0, true, w.data()) == yr::kClipCorners, "corners");
        check(std::strcmp(yr::refusal_name(yr::kClipCorners), "clip corners") == 0, "named");
    }
    check(std::strcmp(yr::refusal_name(yr::kState8Alias), "state 8 alias") == 0 &&
              std::strcmp(yr::refusal_name(yr::kState8Surface), "state 8 surface") == 0,
          "state 8 refusals named");
    {
        uint32_t c[12] = {};
        const uint64_t a = yr::signature(false, yr::kState8, 0x101, 4, 0x1028FD00, c);
        check(a == yr::signature(false, yr::kState8, 0x101, 4, 0x1028FD00, c), "signature stable");
        check(a != yr::signature(true, yr::kState8, 0x101, 4, 0x1028FD00, c), "drawn counts");
        check(a != yr::signature(false, yr::kUniforms, 0x101, 4, 0x1028FD00, c), "why counts");
        check(a != yr::signature(false, yr::kState8, 0x001, 4, 0x1028FD00, c), "flags count");
        check(a != yr::signature(false, yr::kState8, 0x101, 3, 0x1028FD00, c), "count counts");
        check(a != yr::signature(false, yr::kState8, 0x101, 4, 0x1028FE00, c), "vs counts");
        for (unsigned i : {0u, 1u, 4u, 5u, 8u, 9u}) {
            uint32_t d[12] = {};
            d[i] = 0x44000000u;
            check(a != yr::signature(false, yr::kState8, 0x101, 4, 0x1028FD00, d), "corner x / y count");
        }
        uint32_t z[12] = {};
        z[2] = z[6] = z[10] = 0xFF4C4C4Cu;  // z and w do not: one kind whatever the clear value
        z[3] = z[7] = z[11] = 0x3F800000u;
        check(a == yr::signature(false, yr::kState8, 0x101, 4, 0x1028FD00, z), "z / w ignored");
        check(yr::signature(false, yr::kState8, 0x101, 4, 0x1028FD00, nullptr) ==
                  yr::signature(false, yr::kState8, 0x101, 4, 0x1028FD00, nullptr), "no corners: still a signature");
        yr::SeenSet<3> seen;
        check(seen.first(1) && !seen.first(1) && seen.first(2) && seen.first(3), "first time only");
        check(!seen.first(4) && !seen.first(4) && !seen.first(2), "full: nothing more");
        yr::SeenSet<2> s2;
        check(s2.first(0) && !s2.first(0), "signature 0 is a signature");
    }

    std::printf("test_rect: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

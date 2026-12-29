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

    std::printf("test_rect: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

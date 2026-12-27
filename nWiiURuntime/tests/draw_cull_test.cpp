// nxcull NWIIU_NX_DRAW_CULL (draw_cull.h): position-slice proof, affine reconstruction, box test,
// verify. Synthetic shaders only (emitter text format, and Latte bytecode through the real
// translator). The central property: a draw the test drops has EVERY vertex strictly outside one
// clip plane, in float (the kernel text's rounding) and in exact arithmetic with half the margin
// to spare (any GPU evaluation order / FMA). Negative controls show the margin and the inputs
// matter (they must produce failures).
#include "runtime/draw_cull.h"
#include "runtime/latte_shader.h"
#include "runtime/so_cpu.h"
#include "test_support.h"

#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;
namespace dc = drawcull;

uint32_t u(float f) { return std::bit_cast<uint32_t>(f); }
float f(uint32_t v) { return std::bit_cast<float>(v); }

// A compute-form kernel (the shape translate_position_slice writes) around `body`; one input a0
// (slot 0) in R[1] (w = 1.0 when w1 is false), optional second input a1 (slot 1) in R[2].
std::string kernel(const std::string& body, bool w1 = false, bool second = false,
                   const std::string& pos = "R[3]") {
    std::string s =
        "#version 450\n"
        "layout(local_size_x=64) in;\n"
        "layout(std430, set=0, binding=0) readonly buffer SoIn { vec4 soIn[]; };\n"
        "layout(std430, set=1, binding=0) buffer SoOut { uint soOut[]; };\n"
        "layout(std140, set=2, binding=0) uniform VsRegs { vec4 c[256]; vec4 b[1]; };\n"
        "layout(std140, set=2, binding=1) uniform SoParams { uvec4 so; uvec4 soBaseIn; uvec4 soStride; };\n"
        "float latte_mul0(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }\n"
        "void main() {\n"
        "  uint gid = gl_GlobalInvocationID.x;\n"
        "  if (gid >= so.x) return;\n"
        "  vec4 R[128]; vec4 PV=vec4(0.0); float PS=0.0;\n"
        "  vec4 AR=vec4(0.0);\n"
        "  bool execActive=true, predicateState=false; bool execStack[1]; int execStackIndex=0;\n"
        "  for (int i = 0; i < 128; ++i) R[i] = vec4(0.0);\n"
        "  R[0] = vec4(intBitsToFloat(int(so.z + gid)), 0.0, 0.0, intBitsToFloat(0));\n"
        "  uint soBase0 = soBaseIn[0] + gid * soStride[0];\n"
        "  vec4 a0 = soIn[gid * so.y + 0u];\n";
    s += w1 ? "  R[1] = vec4(a0.x, a0.y, a0.z, a0.w);\n" : "  R[1] = vec4(a0.x, a0.y, a0.z, 1.0);\n";
    if (second) s += "  vec4 a1 = soIn[gid * so.y + 1u];\n  R[2] = vec4(a1.x, a1.y, a1.z, a1.w);\n";
    s += "  if (execActive) {\n" + body + "  }\n";
    s += "  soOut[soBase0 + 0u] = floatBitsToUint(" + pos + ".x);\n";
    s += "  soOut[soBase0 + 1u] = floatBitsToUint(" + pos + ".y);\n";
    s += "  soOut[soBase0 + 2u] = floatBitsToUint(" + pos + ".w);\n";
    s += "}\n";
    return s;
}

// R[3] = M * R[1] with rows c[0] (x), c[1] (y), c[2] (z), c[3] (w), as DOT4 lanes.
std::string matrix_body(bool mul0 = false) {
    std::string s;
    const char* ch = "xyzw";
    for (int r = 0; r < 4; ++r) {
        s += "  float dot" + std::to_string(r) + " = ";
        for (int k = 0; k < 4; ++k) {
            if (k) s += " + ";
            const std::string a = std::string("R[1].") + ch[k];
            const std::string b = "c[" + std::to_string(r) + "]." + ch[k];
            s += mul0 ? "latte_mul0(" + a + ", " + b + ")" : "(" + a + " * " + b + ")";
        }
        s += ";\n  R[3]." + std::string(1, ch[r]) + " = dot" + std::to_string(r) + ";\n";
    }
    return s;
}

std::vector<uint32_t> image(const float (&m)[4][4]) {
    std::vector<uint32_t> img(1024 + 4, 0);
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) img[r * 4 + k] = u(m[r][k]);
    return img;
}

// Float positions of points (x, y, z per point, w = 1 when the kernel says so) by socpu::run.
std::vector<float> run_points(const socpu::Program& p, const std::vector<uint32_t>& img,
                              const std::vector<float>& pts4) {
    const uint32_t n = static_cast<uint32_t>(pts4.size() / 4);
    std::vector<uint32_t> in(pts4.size());
    for (size_t i = 0; i < pts4.size(); ++i) in[i] = u(pts4[i]);
    socpu::Job job;
    job.input = in.data();
    job.slots = 1;
    job.uniforms = img.data();
    job.uniform_words = img.size();
    job.vertices = n;
    job.stride = {3, 0, 0, 0};
    std::vector<uint32_t> out(size_t{n} * 3);
    job.out = out.data();
    job.out_words = out.size();
    std::string why;
    test::require(socpu::run(p, job, &why), "run points: " + why);
    std::vector<float> r(out.size());
    for (size_t i = 0; i < out.size(); ++i) r[i] = f(out[i]);
    return r;
}

// ---------------- poison mode ----------------
void test_poison_mode() {
    // a dead, unreadable line (vertex texture sample, rsq) does not reject the slice
    const std::string dead = matrix_body() +
                             "  R[5].x = texture(tex0, vec2(R[1].x, R[1].y)).x;\n"
                             "  float alu9_0 = inversesqrt(R[1].x);\n"
                             "  R[6].y = alu9_0;\n"
                             "  { vec4 texel = textureLod(tex1, vec2(0.0), 0.0);\n"
                             "    R[7].x = texel.x;\n"
                             "  }\n";
    test::require(!socpu::compile(kernel(dead)).ok(), "default front end rejects the unreadable lines");
    socpu::CompileOptions o;
    o.poison_dead = true;
    const auto p = socpu::compile(kernel(dead), o);
    if (!p.ok()) std::fprintf(stderr, "poison: %s\n", p.error.c_str());
    test::require(p.ok(), "poison mode accepts unreadable lines that do not feed a store");
    test::require(p.code.size() == socpu::compile(kernel(matrix_body()), o).code.size(),
                  "dead lines add no vertex code");
    // ... but an unreadable value reaching the position rejects
    const auto bad = socpu::compile(kernel(matrix_body() + "  R[3].y = inversesqrt(R[1].x);\n"), o);
    test::require(!bad.ok(), "poison reaching a store rejects");
    const auto bad2 = socpu::compile(
        kernel(matrix_body() + "  float t = inversesqrt(R[1].x);\n  float t2 = t + 1.0;\n  R[3].x = t2;\n"), o);
    test::require(!bad2.ok(), "poison propagates through readable arithmetic");
    const auto bad3 = socpu::compile(kernel(matrix_body() + "  R[3] = texture(tex0, vec2(0.0));\n"), o);
    test::require(!bad3.ok(), "a whole-register write poisons every component");
    const auto bad4 = socpu::compile(kernel(matrix_body() + "  PV.x = max(R[1].x, 0.0);\n  R[3].w = PV.x;\n"), o);
    test::require(!bad4.ok(), "a PV write poisons PV");
    // a later readable write replaces the poison
    const auto ok2 = socpu::compile(kernel("  R[3].x = inversesqrt(R[1].x);\n" + matrix_body()), o);
    test::require(ok2.ok(), "a later readable write clears the poison");
    // control flow that could make later code conditional rejects
    for (const char* line : {"  execActive = R[1].x > 0.0;\n", "  execStack[execStackIndex++] = execActive;\n",
                             "  while (execActive) {\n", "  if (execActive) break;\n", "  R[3].x += 1.0;\n",
                             "  R[int(AR.x)].x = 1.0;\n", "  foo(R[1].x);\n"}) {
        const auto r = socpu::compile(kernel(std::string(line) + matrix_body()), o);
        test::require(!r.ok(), std::string("rejects: ") + line);
    }
    // the stream-out front end is unchanged without the option
    test::require(socpu::compile(kernel(matrix_body())).ok(), "plain kernel still accepted");
}

// ---------------- proof ----------------
void test_proof_accepts_and_rejects() {
    const auto mat = dc::prove_text(kernel(matrix_body()));
    test::require(mat.ok() && mat.slot == 0 && mat.comps == 0x7, "matrix x position: proven, slot 0, xyz");
    const auto mat0 = dc::prove_text(kernel(matrix_body(true), true));
    test::require(mat0.ok() && mat0.comps == 0xF, "latte_mul0 DOT4 with w from the input: proven, xyzw");
    // skinning: palette index from an attribute (relative constant read) -> unreadable -> rejected
    const auto skin = dc::prove_text(kernel("  AR.x = float(clamp(floatBitsToInt(R[1].w), -256, 255));\n"
                                            "  R[3].x = c[0 + int(AR.x)].x * R[1].x;\n"
                                            "  R[3].y = R[1].y;\n  R[3].w = 1.0;\n"));
    test::require(!skin.ok() && skin.why == dc::kParse, "skinning (attribute-indexed uniform) rejected");
    const auto prod = dc::prove_text(kernel("  R[3].x = R[1].x * R[1].y;\n  R[3].y = R[1].y;\n  R[3].w = 1.0;\n"));
    test::require(prod.why == dc::kProduct, "product of two inputs rejected");
    const auto two = dc::prove_text(
        kernel("  R[3].x = R[1].x + R[2].x;\n  R[3].y = R[1].y;\n  R[3].w = 1.0;\n", false, true));
    test::require(two.why == dc::kTwoInputs, "a second vertex input rejected");
    const auto sel = dc::prove_text(
        kernel("  R[3].x = (R[1].x > 0.0 ? c[0].x : c[0].y);\n  R[3].y = R[1].y;\n  R[3].w = 1.0;\n"));
    test::require(sel.why == dc::kSelect, "select on the input rejected");
    const auto vid = dc::prove_text(kernel("  R[3].x = R[0].x;\n  R[3].y = R[1].y;\n  R[3].w = 1.0;\n"));
    test::require(vid.why == dc::kVid, "vertex id rejected");
    const auto ab = dc::prove_text(kernel("  R[3].x = abs(R[1].x);\n  R[3].y = R[1].y;\n  R[3].w = 1.0;\n"));
    test::require(ab.why == dc::kAbs, "abs of the input rejected");
    const auto io = dc::prove_text(kernel(
        "  R[3].x = uintBitsToFloat(floatBitsToUint(R[1].x) << (floatBitsToUint(c[0].x) & 31u));\n"
        "  R[3].y = R[1].y;\n  R[3].w = 1.0;\n"));
    test::require(io.why == dc::kIntOp, "integer op on the input rejected");
    // a select on uniforms only (per draw) is fine
    const auto us = dc::prove_text(kernel(
        "  float k = (c[4].x > 0.0 ? c[4].y : c[4].z);\n  R[3].x = R[1].x * k;\n  R[3].y = R[1].y;\n  R[3].w = 1.0;\n"));
    test::require(us.ok(), "select on uniforms only: proven");
    // constant position (no input at all)
    const auto cst = dc::prove_text(kernel("  R[3].x = c[0].x;\n  R[3].y = c[0].y;\n  R[3].w = c[0].w;\n"));
    test::require(cst.ok() && cst.slot == -1, "constant position: proven, no input");
}

// ---------------- real translator: Latte bytecode -> position slice ----------------
void put(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[off + i] = static_cast<uint8_t>(v >> (8 * i));
}
// R2 = (dot(R1, c[0]), dot(R1, c[1]), dot(R1, c[2]), dot(R1, c[3])) exported as POS0, plus a
// param R3.x = RSQ(R1.x) (not readable by the front end: must stay out of the slice).
std::vector<uint8_t> matrix_vs() {
    const uint32_t slots = 17;
    std::vector<uint8_t> b(32 + slots * 8, 0);
    put(b, 0, 4);                                               // ALU clause at 4 * 8
    put(b, 4, (8u << 26) | ((slots - 1) << 18) | 0x80000000u);  // ALU, 17 slots
    const auto exp_word = [](bool end) {
        return (0x28u << 23) | (1u << 28) | (static_cast<uint32_t>(end) << 21) | 0x80000000u | (0u << 0) |
               (1u << 3) | (2u << 6) | (3u << 9);
    };
    put(b, 8, 60u | (1u << 13) | (2u << 15));  // POS0 <- R2
    put(b, 12, exp_word(false));
    put(b, 16, 0u | (2u << 13) | (3u << 15));  // PARAM0 <- R3
    put(b, 20, exp_word(true));
    size_t at = 32;
    for (uint32_t row = 0; row < 4; ++row) {
        for (uint32_t lane = 0; lane < 4; ++lane) {
            const uint32_t w0 = 1u | (lane << 10) | ((256u + row) << 13) | (lane << 23) | ((lane == 3 ? 1u : 0u) << 31);
            const uint32_t w1 = (0x50u << 7) | ((lane == row ? 1u : 0u) << 4) | (2u << 21) | (lane << 29);
            put(b, at, w0);
            put(b, at + 4, w1);
            at += 8;
        }
    }
    put(b, at, 1u | (0u << 10) | (1u << 31));                    // RSQ R1.x, last
    put(b, at + 4, (0x69u << 7) | (1u << 4) | (3u << 21) | (0u << 29));
    return b;
}

void test_translator_round_trip() {
    const std::vector<LatteVertexInput> inputs{{0, 0, 0, 35, 0, false, {0, 1, 2, 3}, 0}};
    const auto slice = translate_position_slice(matrix_vs(), {}, inputs);
    const auto s = dc::prove_text(slice.glsl);
    if (!s.ok()) std::fprintf(stderr, "translator slice: why=%s %s\n%s\n", dc::why_name(s.why), s.detail.c_str(),
                              slice.glsl.c_str());
    test::require(s.ok() && s.slot == 0 && s.comps == 0xF, "translated matrix VS: proven, slot 0, xyzw");
    test::require(slice.glsl.find("soOut[soBase0 + 2u]") != std::string::npos, "w stored at word 2");
    // the stream-out form of the same program has no stream writes (unchanged behaviour)
    const auto so = translate_streamout_compute(matrix_vs(), {}, inputs, false);
    test::require(so.write_mask == 0 && so.glsl.find("soOut[soBase") == std::string::npos, "stream-out form unchanged");
    // affine reconstruction equals direct evaluation on 10k random points within the margin
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> d(-50.0f, 50.0f);
    float m[4][4];
    for (auto& r : m)
        for (auto& v : r) v = d(rng);
    const auto img = image(m);
    dc::Map map;
    test::require(dc::reconstruct(s, img.data(), img.size(), map), "reconstruct");
    std::vector<float> pts;
    for (int i = 0; i < 10000; ++i)
        for (int k = 0; k < 4; ++k) pts.push_back(d(rng) * 20.0f);
    const auto pos = run_points(s.program, img, pts);
    for (int i = 0; i < 10000; ++i) {
        const dc::Aff* a[3] = {&map.x, &map.y, &map.w};
        for (int o = 0; o < 3; ++o) {
            double v = a[o]->c[0], mg = a[o]->m[0];
            for (int k = 0; k < 4; ++k) {
                v += a[o]->c[1 + k] * pts[i * 4 + k];
                mg += a[o]->m[1 + k] * std::fabs(pts[i * 4 + k]);
            }
            const double err = std::fabs(v - pos[i * 3 + o]);
            test::require(err <= dc::gamma(map.ops) * mg, "float evaluation within gamma_N * magnitude");
        }
    }
}

// ---------------- the box test against brute force ----------------
void test_box_brute_force() {
    const auto s = dc::prove_text(kernel(matrix_body()));
    std::mt19937 rng(12345);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    uint64_t drops = 0;
    for (int iter = 0; iter < 100000; ++iter) {
        float m[4][4];
        const float scale = std::ldexp(1.0f, static_cast<int>(rng() % 12) - 4);
        for (auto& r : m)
            for (auto& v : r) v = d(rng) * scale;
        if (iter % 3 == 0) m[3][0] = m[3][1] = m[3][2] = 0.0f, m[3][3] = d(rng) * 2.0f;  // ortho, w may be < 0
        const auto img = image(m);
        dc::Map map;
        if (!dc::reconstruct(s, img.data(), img.size(), map)) continue;
        dc::Box box;
        box.comps = 0x7;
        const float ext = std::ldexp(1.0f, static_cast<int>(rng() % 10) - 5);
        for (int c = 0; c < 3; ++c) {
            const float a = d(rng) * 4.0f, b = a + std::fabs(d(rng)) * ext;
            box.lo[c] = a, box.hi[c] = b;
        }
        const int plane = dc::test_box(map, box);
        if (plane < 0) continue;
        ++drops;
        // corners + random interior points: float (kernel text) strictly outside, exact with margin
        std::vector<float> pts;
        for (int k = 0; k < 8; ++k)
            pts.insert(pts.end(), {k & 1 ? box.hi[0] : box.lo[0], k & 2 ? box.hi[1] : box.lo[1],
                                   k & 4 ? box.hi[2] : box.lo[2], 1.0f});
        for (int k = 0; k < 8; ++k) {
            std::uniform_real_distribution<float> t(0.0f, 1.0f);
            pts.insert(pts.end(), {box.lo[0] + t(rng) * (box.hi[0] - box.lo[0]),
                                   box.lo[1] + t(rng) * (box.hi[1] - box.lo[1]),
                                   box.lo[2] + t(rng) * (box.hi[2] - box.lo[2]), 1.0f});
        }
        const auto pos = run_points(s.program, img, pts);
        for (size_t v = 0; v < pts.size() / 4; ++v) {
            const float pv = dc::plane_value(plane, pos[v * 3], pos[v * 3 + 1], pos[v * 3 + 2]);
            if (!(pv < 0.0f)) {
                std::fprintf(stderr, "FALSE DROP iter=%d plane=%d v=%zu pv=%g\n", iter, plane, v, pv);
                test::require(false, "a dropped box has every point strictly outside (float)");
            }
            // exact arithmetic (double, rows of m): below -margin/2 -> any GPU order / FMA holds
            double cx = 0, cy = 0, cw = 0, mag = 0;
            for (int k = 0; k < 4; ++k) {
                cx += double(m[0][k]) * pts[v * 4 + k];
                cy += double(m[1][k]) * pts[v * 4 + k];
                cw += double(m[3][k]) * pts[v * 4 + k];
                mag += (std::fabs(double(m[3][k])) + std::fabs(double(m[plane < 2 ? 0 : 1][k]))) *
                       std::fabs(pts[v * 4 + k]);
            }
            const double exact = plane == 0 ? cw - cx : plane == 1 ? cw + cx : plane == 2 ? cw - cy : cw + cy;
            test::require(exact < -2.0 * dc::gamma(map.ops) * mag, "exact plane value clears the float error");
        }
    }
    std::printf("  box brute force: 100000 boxes, %llu dropped (0 false drops)\n",
                static_cast<unsigned long long>(drops));
    test::require(drops > 1000, "the test drops a meaningful share of random boxes");
}

// ---------------- negative controls ----------------
// x = (p * (1/3)) * 3, w = 1: exact x = 1.0000000298 p, float x rounds to exactly p at p = 1.
void test_negative_margin() {
    const std::string body =
        "  float t = R[1].x * c[0].x;\n  R[3].x = t * c[0].y;\n  R[3].y = 0.0;\n  R[3].w = c[0].z;\n";
    const auto s = dc::prove_text(kernel(body));
    test::require(s.ok(), "rounding kernel proven");
    std::vector<uint32_t> img(1028, 0);
    img[0] = u(1.0f / 3.0f), img[1] = u(3.0f), img[2] = u(1.0f);
    dc::Map map;
    test::require(dc::reconstruct(s, img.data(), img.size(), map), "reconstruct");
    dc::Box box;
    box.comps = 0x1;
    box.lo[0] = 1.0f, box.hi[0] = 2.0f;
    test::require(dc::test_box(map, box) < 0, "with the margin: no drop on the plane");
    const int p0 = dc::test_box(map, box, 0.0);
    test::require(p0 == 0, "margin 0 (negative control): the box on the plane IS dropped");
    std::vector<float> stream{1.0f, 0, 0, 0, 2.0f, 0, 0, 0};
    const auto bad = dc::verify_outside(s, img.data(), img.size(),
                                        {reinterpret_cast<const uint8_t*>(stream.data()), stream.size() * 4}, 16,
                                        p0, {});
    test::require(bad == 1, "verify catches the margin-0 false drop (vertex x == w in float)");
}

void test_negative_stale() {
    const auto s = dc::prove_text(kernel(matrix_body()));
    float m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    auto img = image(m);
    std::vector<float> stream{2.0f, 0, 0, 0, 3.0f, 0.5f, 0, 0, 2.5f, -0.5f, 0, 0};
    const std::span<const uint8_t> bytes{reinterpret_cast<const uint8_t*>(stream.data()), stream.size() * 4};
    dc::Box box;
    test::require(dc::bounds(bytes, 16, s.comps, {}, box), "bounds");
    dc::Map map;
    test::require(dc::reconstruct(s, img.data(), img.size(), map), "reconstruct");
    const int plane = dc::test_box(map, box);
    test::require(plane == 0, "x > w everywhere: plane 0");
    test::require(dc::verify_outside(s, img.data(), img.size(), bytes, 16, plane, {}) == 0, "verify holds");
    // stale bounds after a vertex rewrite (negative control)
    stream[4] = 0.25f;
    test::require(dc::verify_outside(s, img.data(), img.size(), bytes, 16, plane, {}) == 1,
                  "stale bounds after a vertex rewrite: verify raises cullbad");
    stream[4] = 3.0f;
    // registers read after a later uniform write (negative control): the map is from the old image
    m[0][0] = 0.1f;
    img = image(m);
    test::require(dc::verify_outside(s, img.data(), img.size(), bytes, 16, plane, {}) == 3,
                  "uniforms changed after the map: verify raises cullbad");
    // a dead load of another input (slot 1, a normal) must not stop verify (rig bad=-1 on best32)
    const auto s2 = dc::prove_text(kernel(matrix_body() + "  R[6].x = R[2].x + 1.0;\n", false, true));
    test::require(s2.ok() && s2.slot == 0 && s2.program.input_slots == 2, "dead second input: proven on slot 0");
    test::require(dc::verify_outside(s2, img.data(), img.size(), bytes, 16, plane, {}) == 3,
                  "verify runs with a dead second input (old image: all 3 inside)");
    // indexed bounds: only listed vertices
    const std::vector<uint32_t> idx{0, 2};
    dc::Box b2;
    test::require(dc::bounds(bytes, 16, 0x1, idx, b2) && b2.lo[0] == 2.0f && b2.hi[0] == 2.5f, "indexed bounds");
    const std::vector<uint32_t> past{0, 3};
    test::require(!dc::bounds(bytes, 16, 0x1, past, b2), "index past the stream: no bounds");
    std::vector<float> nan{std::nanf(""), 0, 0, 0};
    test::require(!dc::bounds({reinterpret_cast<const uint8_t*>(nan.data()), 16}, 16, 0x1, {}, b2), "NaN: no bounds");
    test::require(!dc::bounds(bytes, 8, 0x7, {}, b2), "component past the pitch: no bounds");
}

void test_reconstruct_refusals() {
    const auto s = dc::prove_text(kernel(matrix_body()));
    std::vector<uint32_t> short_img(8, 0);
    dc::Map map;
    dc::Why why{};
    test::require(!dc::reconstruct(s, short_img.data(), short_img.size(), map, &why) && why == dc::kUniforms,
                  "short image refused");
    float m[4][4] = {{INFINITY, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    const auto img = image(m);
    test::require(!dc::reconstruct(s, img.data(), img.size(), map, &why) && why == dc::kNonFinite, "inf refused");
    // a select whose condition is a rounded value within float error of 0
    const auto amb = dc::prove_text(kernel(
        "  float q = c[4].x + c[4].y;\n  float k = (q > 0.0 ? c[4].z : c[4].w);\n"
        "  R[3].x = R[1].x * k;\n  R[3].y = R[1].y;\n  R[3].w = 1.0;\n"));
    test::require(amb.ok(), "select kernel proven");
    std::vector<uint32_t> im2(1028, 0);
    im2[16] = u(1.0f), im2[17] = u(-1.0f + std::ldexp(1.0f, -23)), im2[18] = u(1.0f), im2[19] = u(2.0f);
    test::require(!dc::reconstruct(amb, im2.data(), im2.size(), map, &why) && why == dc::kAmbiguous,
                  "near-zero rounded condition refused");
    im2[17] = u(-0.5f);
    test::require(dc::reconstruct(amb, im2.data(), im2.size(), map), "clear condition accepted");
    test::require(map.x.c[1] == 1.0, "picked branch c[4].z");
}

void test_line() {
    dc::Stats s;
    s.draws = 600, s.eligible = 500, s.proven = 400, s.bounded = 380, s.would = 60;
    s.note_class((1280u << 16) | 720u, true);
    s.note_class((512u << 16) | 512u, false);
    s.why[dc::kParse] = 30;
    const auto l = dc::format_line(s, dc::Mode::profile, 300, 300.0);
    test::require(l.find("cull: swap=300 mode=profile draws/f=2.0") == 0, "line head");
    test::require(l.find("would/f=0.2") != std::string::npos && l.find("1280x720:0.0/0.0") != std::string::npos &&
                      l.find("parse=0.1") != std::string::npos,
                  "line fields: " + l);
    test::require(dc::parse_mode("profile") == dc::Mode::profile && dc::parse_mode("verify") == dc::Mode::verify &&
                      dc::parse_mode("1") == dc::Mode::on && dc::parse_mode(nullptr) == dc::Mode::off &&
                      dc::parse_mode("0") == dc::Mode::off,
                  "parse_mode");
}

}  // namespace

int main() {
    test_poison_mode();
    test_proof_accepts_and_rejects();
    test_translator_round_trip();
    test_box_brute_force();
    test_negative_margin();
    test_negative_stale();
    test_reconstruct_refusals();
    test_line();
    std::puts("draw_cull_test: ok");
    return 0;
}

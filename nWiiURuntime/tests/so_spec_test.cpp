// yarn2 NWIIU_SO_SPEC / NWIIU_SO_FAST (so_cpu.h): value-specialised variants and
// planar input must give the generic program's bits exactly (the generic VM is
// held equal to an independent reference evaluator by so_cpu_test). Synthetic
// kernels in the emitter's format; random inputs include -0, inf, quiet and
// signalling NaN and denormals. SO_CPU_DUMPS=<dir> also runs every *.comp there
// (local kernel dumps, not in the repo) for every class key with <= 2 non-zero
// weights plus random keys.
#include "runtime/so_cpu.h"
#include "test_support.h"

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace nwii::runtime;

std::string kernel(const std::string& body, uint32_t inputs, uint32_t blocks, const std::string& stores) {
    std::ostringstream cs;
    cs << "#version 450\n"
          "layout(local_size_x=64) in;\n"
          "layout(std430, set=0, binding=0) readonly buffer SoIn { vec4 soIn[]; };\n"
          "layout(std430, set=1, binding=0) buffer SoOut { uint soOut[]; };\n"
          "layout(std140, set=2, binding=0) uniform VsRegs { vec4 c[256]; vec4 b["
       << blocks << "]; };\n"
          "layout(std140, set=2, binding=1) uniform SoParams { uvec4 so; uvec4 soBaseIn; uvec4 soStride; };\n"
          "float latte_mul0(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }\n"
          "void main() {\n"
          "  uint gid = gl_GlobalInvocationID.x;\n"
          "  if (gid >= so.x) return;\n"
          "  vec4 R[128]; vec4 PV=vec4(0.0); float PS=0.0;\n"
          "  vec4 AR=vec4(0.0);\n"
          "  for (int i = 0; i < 128; ++i) R[i] = vec4(0.0);\n"
          "  R[0] = vec4(intBitsToFloat(int(so.z + gid)), 0.0, 0.0, intBitsToFloat(0));\n"
          "  uint soBase0 = soBaseIn[0] + gid * soStride[0];\n";
    for (uint32_t k = 0; k < inputs; ++k) {
        cs << "  vec4 a" << k << " = soIn[gid * so.y + " << k << "u];\n";
        cs << "  R[" << (k + 1) << "] = vec4(a" << k << ".x, a" << k << ".y, a" << k << ".z, a" << k << ".w);\n";
    }
    cs << "  if (execActive) {\n" << body << "  }\n" << stores << "}\n";
    std::string s = cs.str();
    // the exec flag line the emitter writes before the body
    s.insert(s.find("  for (int i"), "  bool execActive=true, predicateState=false; bool execStack[4]; int execStackIndex=0;\n");
    return s;
}

uint32_t special(std::mt19937& g) {
    static const uint32_t pool[] = {0u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F800000u, 0xFF800000u,
                                    0x7FC00001u, 0x7F800123u /* sNaN */, 0x00000001u, 0x80000010u,
                                    0x00400000u /* denormal */, 0x7F7FFFFFu};
    if (g() % 4 == 0) return pool[g() % (sizeof(pool) / sizeof(pool[0]))];
    std::uniform_real_distribution<float> d(-8.0f, 8.0f);
    return std::bit_cast<uint32_t>(d(g));
}

struct Case {
    std::vector<uint32_t> input, uniforms;
    uint32_t vertices{}, slots{};
};

Case make(uint32_t vertices, uint32_t slots, uint32_t uniform_words, uint32_t seed) {
    std::mt19937 g(seed);
    Case c;
    c.vertices = vertices;
    c.slots = slots;
    c.input.resize(size_t{vertices} * slots * 4);
    for (auto& w : c.input) w = special(g);
    c.uniforms.resize(uniform_words);
    for (auto& w : c.uniforms) w = special(g);
    return c;
}

// runs p over c (interleaved or planar input); returns out (stride from the program, buffer 0)
std::vector<uint32_t> run(const socpu::Program& p, const Case& c, bool planar = false) {
    socpu::Job j;
    j.slots = c.slots;
    std::vector<std::vector<uint32_t>> planes(c.slots);
    std::vector<const uint32_t*> ptr(c.slots);
    std::vector<uint32_t> pw(c.slots);
    if (planar) {
        for (uint32_t s = 0; s < c.slots; ++s) {
            pw[s] = 1 + (s % 4);  // narrower planes read 0 past their width
            planes[s].resize(size_t{c.vertices} * pw[s]);
            for (uint32_t v = 0; v < c.vertices; ++v)
                for (uint32_t k = 0; k < pw[s]; ++k)
                    planes[s][size_t{v} * pw[s] + k] = c.input[(size_t{v} * c.slots + s) * 4 + k];
            ptr[s] = (s == 1) ? nullptr : planes[s].data();  // slot 1: unbound (zeros)
        }
        j.planes = ptr.data();
        j.plane_words = pw.data();
    } else {
        j.input = c.input.data();
    }
    j.uniforms = c.uniforms.data();
    j.uniform_words = c.uniforms.size();
    j.vertices = c.vertices;
    j.first = 3;
    j.stride = {p.record_words[0], 0, 0, 0};
    std::vector<uint32_t> out(size_t{c.vertices} * p.record_words[0], 0xDEADBEEFu);
    j.out = out.data();
    j.out_words = out.size();
    std::string why;
    test::require(socpu::run(p, j, &why), "runs: " + why);
    return out;
}

// the reference for planar: interleaved input with the plane rules applied
Case planar_reference(const Case& c) {
    Case r = c;
    for (uint32_t v = 0; v < c.vertices; ++v)
        for (uint32_t s = 0; s < c.slots; ++s)
            for (uint32_t k = 0; k < 4; ++k)
                if (s == 1 || k >= 1 + (s % 4)) r.input[(size_t{v} * c.slots + s) * 4 + k] = 0;
    return r;
}

// generic vs the variant chosen for this case's scalars; returns (generic ops, variant ops)
std::pair<size_t, size_t> same(const socpu::Program& p, const Case& c, const char* what) {
    std::vector<uint32_t> scalars;
    test::require(socpu::eval_scalars(p, c.uniforms.data(), c.uniforms.size(), scalars), "scalars");
    const uint64_t key = socpu::spec_key(p, scalars.data());
    const auto v = socpu::specialise(p, key);
    test::require(v.ok(), "variant ok");
    const auto a = run(p, c), b = run(v, c);
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] != b[i]) {
            std::fprintf(stderr, "%s key=%llx word %zu generic %08X variant %08X\n", what,
                         static_cast<unsigned long long>(key), i, a[i], b[i]);
            test::require(false, std::string(what) + ": variant == generic");
        }
    }
    return {p.code.size(), v.code.size()};
}

// yarn shape: R10 = sum_k mul0(key_k, w_k) per axis, then + 0.0 chains (the emitter's MOV form)
std::string blend_kernel() {
    std::string body;
    for (char c : std::string("xyz")) {
        const std::string C(1, c);
        body += "  float t" + C + "0 = latte_mul0(R[1]." + C + ", b[0].x);\n";
        for (int k = 1; k < 4; ++k)
            body += "  float t" + C + std::to_string(k) + " = latte_mul0(R[" + std::to_string(k + 1) + "]." + C +
                    ", b[0]." + "xyzw"[k] + ");\n";
        body += "  float s" + C + " = t" + C + "0 + 0.0;\n";
        body += "  float u" + C + " = s" + C + " + t" + C + "1;\n";
        body += "  float m" + C + " = u" + C + " + 0.0;\n";
        body += "  float v" + C + " = m" + C + " + t" + C + "2;\n";
        body += "  R[10]." + C + " = v" + C + " + t" + C + "3;\n";
    }
    body += "  R[11].x = R[10].x + 0.0;\n  R[11].y = R[11].x + 0.0;\n";
    return kernel(body, 4, 1,
                  "  soOut[soBase0 + 0u] = floatBitsToUint(R[10].x);\n"
                  "  soOut[soBase0 + 1u] = floatBitsToUint(R[10].y);\n"
                  "  soOut[soBase0 + 2u] = floatBitsToUint(R[10].z);\n"
                  "  soOut[soBase0 + 3u] = floatBitsToUint(R[11].y);\n");
}

void test_blend_weights() {
    const auto p = socpu::compile(blend_kernel());
    if (!p.ok()) std::fprintf(stderr, "%s\n", p.error.c_str());
    test::require(p.ok(), "blend accepted");
    test::require(p.spec_slots.size() == 4, "4 weight slots");
    test::require(p.live_slots == 0xFu, "4 live slots");
    const uint32_t W = 1024;
    const uint32_t one = 0x3F800000u, zero = 0u, nzero = 0x80000000u;
    const uint32_t f3 = std::bit_cast<uint32_t>(0.3f), f7 = std::bit_cast<uint32_t>(0.7f);
    const std::vector<std::array<uint32_t, 4>> weights = {
        {one, zero, zero, zero}, {f3, f7, zero, zero}, {zero, zero, zero, zero}, {zero, one, nzero, zero},
        {nzero, nzero, nzero, nzero}, {one, one, one, one}, {f3, f7, f3, f7}, {zero, zero, zero, f7}};
    uint32_t seed = 1;
    for (const auto& w : weights) {
        for (uint32_t n : {1u, 63u, 64u, 65u, 126u, 529u}) {
            auto c = make(n, 4, W + 4, seed++);
            for (int k = 0; k < 4; ++k) c.uniforms[W + k] = w[k];
            same(p, c, "blend");
        }
    }
    // (1,0,0,0): one live slot, two adds per axis at most
    std::vector<uint32_t> scalars;
    auto c = make(8, 4, W + 4, 99);
    c.uniforms[W] = one;
    c.uniforms[W + 1] = c.uniforms[W + 2] = c.uniforms[W + 3] = zero;
    socpu::eval_scalars(p, c.uniforms.data(), c.uniforms.size(), scalars);
    const auto v = socpu::specialise(p, socpu::spec_key(p, scalars.data()));
    test::require(v.live_slots == 0x1u, "(1,0,0,0): only slot 0 decoded");
    test::require(v.code.size() <= 6, "(1,0,0,0): 3 loads + 3 adds");
    test::require(v.code.size() < p.code.size(), "fewer ops");
    // all zero: no loads at all, constant stores
    c.uniforms[W] = zero;
    socpu::eval_scalars(p, c.uniforms.data(), c.uniforms.size(), scalars);
    const auto z = socpu::specialise(p, socpu::spec_key(p, scalars.data()));
    test::require(z.live_slots == 0 && z.code.empty(), "all zero: no vertex code");
    // NaN / inf keys under zero weights stay +0
    const auto out = run(z, c);
    for (uint32_t w : out) test::require(w == 0u, "zero weights give +0 records");
}

// random programs over the whole accepted grammar (mul0, IEEE mul, add, neg, abs, CND)
std::string random_kernel(std::mt19937& g, uint32_t inputs, uint32_t blocks) {
    std::vector<std::string> vals;
    for (uint32_t k = 0; k < inputs; ++k)
        for (char c : std::string("xyzw")) vals.push_back("R[" + std::to_string(k + 1) + "]." + c);
    const auto uni = [&] { return "b[" + std::to_string(g() % blocks) + "]." + "xyzw"[g() % 4]; };
    const auto pick = [&] { return vals[g() % vals.size()]; };
    const auto operand = [&] {
        switch (g() % 6) {
        case 0: return uni();
        case 1: return std::string(g() % 2 ? "0.0" : "1.0");
        default: return pick();
        }
    };
    std::string body;
    const uint32_t n = 12 + g() % 30;
    for (uint32_t i = 0; i < n; ++i) {
        const std::string t = "t" + std::to_string(i);
        std::string e;
        switch (g() % 9) {
        case 0: case 1: case 2: e = "latte_mul0(" + pick() + ", " + uni() + ")"; break;
        case 3: e = "latte_mul0(" + uni() + ", " + operand() + ")"; break;
        case 4: e = pick() + " + 0.0"; break;
        case 5: e = operand() + " + " + operand(); break;
        case 6: e = "(" + pick() + " * " + operand() + ")"; break;
        case 7: e = "-(" + pick() + ") + " + (g() % 2 ? "abs(" + operand() + ")" : operand()); break;
        default: e = "(" + operand() + " >= 0.0 ? " + operand() + " : " + operand() + ")"; break;
        }
        body += "  float " + t + " = " + e + ";\n";
        vals.push_back(t);
    }
    body += "  R[20].x = " + vals[vals.size() - 1] + ";\n  R[20].y = " + vals[vals.size() - 2] + ";\n";
    body += "  R[20].z = " + vals[vals.size() - 3] + " + " + vals[g() % vals.size()] + ";\n";
    body += "  PS = " + vals[g() % vals.size()] + " + 0.0;\n  R[20].w = PS + 0.0;\n";
    return kernel(body, inputs, blocks,
                  "  soOut[soBase0 + 0u] = floatBitsToUint(R[20].x);\n"
                  "  soOut[soBase0 + 1u] = floatBitsToUint(R[20].y);\n"
                  "  soOut[soBase0 + 2u] = floatBitsToUint(R[20].z);\n"
                  "  soOut[soBase0 + 3u] = floatBitsToUint(R[20].w);\n");
}

void test_random_programs() {
    std::mt19937 g(1234);
    size_t programs = 0, cases = 0, ops_generic = 0, ops_variant = 0;
    for (int it = 0; it < 300; ++it) {
        const uint32_t inputs = 1 + g() % 6, blocks = 1 + g() % 3;
        const auto text = random_kernel(g, inputs, blocks);
        const auto p = socpu::compile(text);
        if (!p.ok()) std::fprintf(stderr, "%s\n%s\n", p.error.c_str(), text.c_str());
        test::require(p.ok(), "random kernel accepted");
        ++programs;
        for (int k = 0; k < 12; ++k) {
            auto c = make(1 + g() % 140, inputs, 1024 + 4 * blocks, g());
            // bias the weights towards the classes the variants act on
            for (uint32_t w = 1024; w < c.uniforms.size(); ++w) {
                const uint32_t r = g() % 4;
                if (r == 0) c.uniforms[w] = 0u;
                else if (r == 1) c.uniforms[w] = 0x3F800000u;
                else if (r == 2 && g() % 2) c.uniforms[w] = 0x80000000u;
            }
            const auto [a, b] = same(p, c, "random");
            ops_generic += a;
            ops_variant += b;
            ++cases;
        }
    }
    std::printf("so_spec_test: %zu random programs x keys = %zu cases, ops %zu -> %zu\n", programs, cases,
                ops_generic, ops_variant);
}

void test_planar() {
    const auto p = socpu::compile(blend_kernel());
    for (uint32_t n : {1u, 64u, 65u, 529u}) {
        auto c = make(n, 4, 1028, 500 + n);
        const auto a = run(p, planar_reference(c));
        const auto b = run(p, c, true);
        test::require(a == b, "planar == interleaved with the plane rules");
    }
}

void test_cache() {
    const auto p = socpu::compile(blend_kernel());
    socpu::SpecCache cache(3);
    bool built = false;
    const auto* a = cache.get(p, 1, &built);
    test::require(built && a != &p, "first key builds");
    const auto* b = cache.get(p, 1, &built);
    test::require(!built && b == a, "second use hits");
    cache.get(p, 2);
    cache.get(p, 3);
    const auto* d = cache.get(p, 4, &built);
    test::require(!built && d == &p && cache.size() == 3, "past the cap: generic");
    test::require(cache.get(p, 1) == a, "addresses stay valid");
}

// SO_INLINE compiles and runs kernels on the guest thread while the render
// thread does the same: two threads, each its own program + variant cache.
void test_two_threads() {
    const std::string text = blend_kernel();
    auto c = make(529, 4, 1028, 4242);
    c.uniforms[1024] = 0x3F800000u;
    c.uniforms[1026] = 0u;
    const auto reference = run(socpu::compile(text), c);
    std::vector<uint32_t> outs[2];
    std::thread t[2];
    for (int i = 0; i < 2; ++i) {
        t[i] = std::thread([&, i] {
            for (int r = 0; r < 50; ++r) {
                const auto p = socpu::compile(text);
                socpu::SpecCache cache;
                std::vector<uint32_t> scalars;
                socpu::eval_scalars(p, c.uniforms.data(), c.uniforms.size(), scalars);
                const auto* v = cache.get(p, socpu::spec_key(p, scalars.data()));
                outs[i] = run(*v, c);
                if (outs[i] != reference) return;
            }
        });
    }
    for (auto& th : t) th.join();
    test::require(outs[0] == reference && outs[1] == reference, "two threads: same records");
}

void test_dumps() {
    const char* dir = std::getenv("SO_CPU_DUMPS");
    if (dir == nullptr) return;
    std::mt19937 g(77);
    size_t kernels = 0, keys = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() != ".comp") continue;
        std::ifstream in(entry.path());
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string glsl = ss.str();
        const auto p = socpu::compile(glsl);
        test::require(p.ok(), "dump accepted");
        uint32_t slots = 0;
        for (size_t at = 0; (at = glsl.find("soIn[gid * so.y + ", at)) != std::string::npos; ++at) ++slots;
        const uint32_t blocks = static_cast<uint32_t>(std::stoul(glsl.substr(glsl.find("vec4 b[") + 7)));
        // the uniform word behind each spec slot (direct uniform loads in these kernels)
        std::vector<int64_t> word(p.spec_slots.size(), -1);
        for (size_t i = 0; i < p.spec_slots.size(); ++i)
            for (const auto& u : p.uniform_loads)
                if (u.scalar == p.spec_slots[i]) word[i] = u.word;
        const size_t m = std::min<size_t>(p.spec_slots.size(), 12);
        size_t ops_min = p.code.size(), ops_sum = 0, runs = 0;
        // every key with <= 2 slots not zero (each of those one / other), plus random keys
        std::vector<std::vector<uint8_t>> classes;
        for (size_t i = 0; i <= m; ++i)
            for (size_t j = i; j <= m; ++j)
                for (uint8_t ci : {uint8_t{2}, uint8_t{0}})
                    for (uint8_t cj : {uint8_t{2}, uint8_t{0}}) {
                        std::vector<uint8_t> k(p.spec_slots.size(), 1);
                        if (i < m) k[i] = ci;
                        if (j < m) k[j] = cj;
                        classes.push_back(k);
                    }
        for (int r = 0; r < 40; ++r) {
            std::vector<uint8_t> k(p.spec_slots.size());
            for (auto& x : k) x = static_cast<uint8_t>(g() % 3);
            classes.push_back(k);
        }
        for (const auto& k : classes) {
            auto c = make(g() % 2 ? 126 : 529, std::max(1u, slots), 1024 + 4 * blocks, g());
            for (size_t i = 0; i < k.size(); ++i) {
                if (word[i] < 0) continue;
                c.uniforms[static_cast<size_t>(word[i])] =
                    k[i] == 1 ? (g() % 2 ? 0u : 0x80000000u) : k[i] == 2 ? 0x3F800000u : special(g) | 0x1u;
            }
            const auto [a, b] = same(p, c, entry.path().filename().c_str());
            (void)a;
            ops_min = std::min(ops_min, b);
            ops_sum += b;
            ++runs;
            ++keys;
        }
        std::printf("  %s: spec slots %zu, generic ops %zu, variant ops min %zu avg %.1f over %zu keys\n",
                    entry.path().filename().c_str(), p.spec_slots.size(), p.code.size(), ops_min,
                    static_cast<double>(ops_sum) / static_cast<double>(runs), runs);
        ++kernels;
    }
    std::printf("so_spec_test: %zu dumped kernels x %zu keys: variant == generic\n", kernels, keys);
}
}  // namespace

int main() {
    test_blend_weights();
    test_random_programs();
    test_planar();
    test_cache();
    test_two_threads();
    test_dumps();
    std::puts("so_spec_test: ok");
    return 0;
}

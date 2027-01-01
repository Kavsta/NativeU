// socpu NWIIU_SO_CPU (so_cpu.h): stream-out kernel text compiled to a CPU
// program. Synthetic kernels in the emitter's format are run through the VM
// and through an independent line-by-line scalar reference evaluator (no SSA,
// no folding, no column reuse); results must be bit-identical. Rejected forms
// must give "no program". SO_CPU_DUMPS=<dir> also runs every *.comp in that
// directory (local kernel dumps; not part of the repo).
#include "runtime/so_cpu.h"
#include "runtime/latte_shader.h"
#include "test_support.h"

#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;

// ---------------- reference evaluator (direct, per vertex) ----------------
struct Ref {
    std::string text;
    uint32_t b_count{1}, fb_vectors{}, fb_count{};
    std::vector<std::string> body;  // main body statements, trimmed

    explicit Ref(const std::string& glsl) : text(glsl) {
        std::istringstream in(glsl);
        std::string line;
        bool main = false;
        while (std::getline(in, line)) {
            size_t a = line.find_first_not_of(' ');
            if (a == std::string::npos) continue;
            line = line.substr(a);
            if (line.rfind("layout(std140, set=2, binding=0) uniform VsRegs", 0) == 0) {
                b_count = static_cast<uint32_t>(std::stoul(line.substr(line.find("vec4 b[") + 7)));
                size_t at = 0;
                while ((at = line.find("vec4 fb", at)) != std::string::npos) {
                    fb_vectors = static_cast<uint32_t>(std::stoul(line.substr(line.find('[', at) + 1)));
                    ++fb_count;
                    at += 7;
                }
            }
            if (line == "void main() {") { main = true; continue; }
            if (main) body.push_back(line);
        }
    }

    static float f(uint32_t v) { return std::bit_cast<float>(v); }
    static uint32_t u(float v) { return std::bit_cast<uint32_t>(v); }
    static uint32_t comp(char c) { return c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : 3; }

    struct Env {
        std::map<std::string, uint32_t> vars;  // "R5.x", "PV.y", "PS", "alu0_1", "a3.z"
        const uint32_t* uni{};
        uint32_t fb_base(uint32_t k, uint32_t b_count, uint32_t fbv) const { return 1024 + 4 * b_count + 4 * fbv * k; }
    };

    static std::vector<std::string> split_top(const std::string& s, const std::string& sep) {
        std::vector<std::string> parts;
        int depth = 0;
        size_t start = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '(' || s[i] == '[') ++depth;
            else if (s[i] == ')' || s[i] == ']') --depth;
            else if (depth == 0 && s.compare(i, sep.size(), sep) == 0) {
                parts.push_back(s.substr(start, i - start));
                start = i + sep.size();
                i += sep.size() - 1;
            }
        }
        parts.push_back(s.substr(start));
        return parts;
    }

    uint32_t atom(Env& e, const std::string& s) const {
        if (s.rfind("-(", 0) == 0) return atom(e, s.substr(2, s.size() - 3)) ^ 0x80000000u;
        if (s.rfind("abs(", 0) == 0) return atom(e, s.substr(4, s.size() - 5)) & 0x7FFFFFFFu;
        if (s.rfind("uintBitsToFloat(floatBitsToUint(", 0) == 0 || s.rfind("intBitsToFloat(floatBitsToInt(", 0) == 0) {
            const bool sar = s[0] == 'i';
            const std::string inner = s.substr(sar ? 15 : 16, s.size() - (sar ? 16 : 17));
            for (const char* sep : {" * ", " + ", " >> ", " << "}) {
                const auto parts = split_top(inner, sep);
                if (parts.size() != 2) continue;
                const std::string l = parts[0], r = parts[1];
                const uint32_t a = atom(e, l.substr(l.find('(') + 1, l.size() - l.find('(') - 2));
                const size_t rb = r.find("floatBitsToUint(") + 16;
                const std::string rr = r.substr(rb, r.find(')', rb) == std::string::npos ? 0 : std::string::npos);
                uint32_t b = 0;
                if (std::string(sep) == " * " || std::string(sep) == " + ") b = atom(e, r.substr(16, r.size() - 17));
                else b = atom(e, r.substr(rb, r.size() - rb - 8)) & 31u;  // "(floatBitsToUint(X) & 31u)"
                (void)rr;
                if (std::string(sep) == " * ") return a * b;
                if (std::string(sep) == " + ") return a + b;
                if (std::string(sep) == " << ") return a << b;
                return sar ? static_cast<uint32_t>(static_cast<int32_t>(a) >> b) : a >> b;
            }
        }
        if (s.rfind("uintBitsToFloat(", 0) == 0) {
            const std::string n = s.substr(16, s.size() - 18);
            return static_cast<uint32_t>(std::stoul(n, nullptr, n.rfind("0x", 0) == 0 ? 16 : 10));
        }
        if (s[0] >= '0' && s[0] <= '9') return u(std::stof(s));
        if (s.rfind("R[", 0) == 0) {
            const std::string key = "R" + s.substr(2, s.find(']') - 2) + "." + s.back();
            auto it = e.vars.find(key);
            return it == e.vars.end() ? 0u : it->second;
        }
        if (s.rfind("c[", 0) == 0) return e.uni[std::stoul(s.substr(2)) * 4 + comp(s.back())];
        if (s.rfind("b[", 0) == 0) return e.uni[1024 + std::stoul(s.substr(2)) * 4 + comp(s.back())];
        if (s.rfind("fb", 0) == 0) {
            const uint32_t k = static_cast<uint32_t>(std::stoul(s.substr(2)));
            const uint32_t i = static_cast<uint32_t>(std::stoul(s.substr(s.find('[') + 1)));
            return e.uni[e.fb_base(k, b_count, fb_vectors) + i * 4 + comp(s.back())];
        }
        auto it = e.vars.find(s);
        return it == e.vars.end() ? 0u : it->second;  // PV.x, PS, AR.x, temps, aK.c
    }
    uint32_t term(Env& e, const std::string& s) const {
        if (s.rfind("latte_mul0(", 0) == 0) {
            const auto args = split_top(s.substr(11, s.size() - 12), ", ");
            const float x = f(atom(e, args.at(0))), y = f(atom(e, args.at(1)));
            if (x == 0.0f || y == 0.0f) return 0u;
            volatile float r = x * y;
            return u(r);
        }
        std::string body = s;
        if (body.front() == '(' && body.back() == ')') body = body.substr(1, body.size() - 2);
        if (const auto q = split_top(body, " ? "); q.size() == 2) {
            const auto bc = split_top(q[1], " : ");
            std::string cond = q[0];
            const bool isint = cond.rfind("floatBitsToInt(", 0) == 0;
            for (const char* cmp : {" >= ", " == ", " > "}) {
                const auto lr = split_top(cond, cmp);
                if (lr.size() != 2) continue;
                std::string l = lr[0];
                if (isint) l = l.substr(15, l.size() - 16);
                const uint32_t a = atom(e, l);
                bool t;
                if (isint) {
                    const int32_t i = static_cast<int32_t>(a);
                    t = std::string(cmp) == " == " ? i == 0 : std::string(cmp) == " > " ? i > 0 : i >= 0;
                } else {
                    const float x = f(a);
                    t = std::string(cmp) == " == " ? x == 0.0f : std::string(cmp) == " > " ? x > 0.0f : x >= 0.0f;
                }
                return atom(e, t ? bc.at(0) : bc.at(1));
            }
        }
        const auto mul = split_top(body, " * ");
        if (mul.size() == 2) {
            volatile float r = f(atom(e, mul[0])) * f(atom(e, mul[1]));
            return u(r);
        }
        return atom(e, s);
    }
    uint32_t expr(Env& e, const std::string& s) const {
        const auto terms = split_top(s, " + ");
        uint32_t v = term(e, terms[0]);
        for (size_t i = 1; i < terms.size(); ++i) {
            volatile float r = f(v) + f(term(e, terms[i]));
            v = u(r);
        }
        return v;
    }

    void run(const socpu::Job& job) const {
        for (uint32_t v = 0; v < job.vertices; ++v) {
            Env e;
            e.uni = job.uniforms;
            e.vars["R0.x"] = job.first + v;
            std::map<std::string, uint32_t> base;
            for (const auto& line : body) {
                if (line.rfind("{ vec4 f = fb", 0) == 0) {
                    // nusoport: fbK[clamp(floatBitsToInt(X) + N, 0, fbK.length() - 1)], plain int arithmetic
                    const uint32_t k = static_cast<uint32_t>(std::stoul(line.substr(13)));
                    const size_t xa = line.find("floatBitsToInt(") + 15;
                    const size_t xe = line.find(") + ", xa);
                    const int64_t x = static_cast<int32_t>(atom(e, line.substr(xa, xe - xa)));
                    const int64_t off = static_cast<int64_t>(std::stoul(line.substr(xe + 4)));
                    int64_t i = static_cast<int32_t>(static_cast<uint32_t>(x + off));  // GLSL int + wraps
                    if (i < 0) i = 0;
                    if (i > int64_t{fb_vectors} - 1) i = int64_t{fb_vectors} - 1;
                    for (uint32_t c = 0; c < 4; ++c)
                        e.vars[std::string("f.") + "xyzw"[c]] =
                            e.uni[e.fb_base(k, b_count, fb_vectors) + static_cast<uint32_t>(i) * 4 + c];
                } else if (line.rfind("vec4 a", 0) == 0) {
                    const std::string name = line.substr(5, line.find(' ', 5) - 5);
                    const uint32_t slot = static_cast<uint32_t>(std::stoul(line.substr(line.find("so.y + ") + 7)));
                    for (uint32_t c = 0; c < 4; ++c)
                        e.vars[name + "." + "xyzw"[c]] = job.input[(size_t{v} * job.slots + slot) * 4 + c];
                } else if (line.rfind("uint soBase", 0) == 0) {
                    const uint32_t b = line[11] - '0';
                    base["soBase" + std::to_string(b)] = job.base[b] + v * job.stride[b];
                } else if (line.rfind("soOut[", 0) == 0) {
                    const std::string bname = line.substr(6, line.find(' ') - 6);
                    const uint32_t off = static_cast<uint32_t>(std::stoul(line.substr(line.find(" + ") + 3)));
                    const size_t a = line.find("floatBitsToUint(") + 16;
                    job.out[base.at(bname) + off] = atom(e, line.substr(a, line.size() - a - 2));
                } else if (line.rfind("float ", 0) == 0) {
                    const size_t eq = line.find(" = ");
                    e.vars[line.substr(6, eq - 6)] = expr(e, line.substr(eq + 3, line.size() - eq - 4));
                } else if (line.rfind("PV = vec4(", 0) == 0) {
                    const uint32_t x = atom(e, line.substr(10, line.size() - 12));
                    for (char c : std::string("xyzw")) e.vars[std::string("PV.") + c] = x;
                } else if (line.rfind("R[", 0) == 0 && line.find("] = vec4(") != std::string::npos &&
                           line.find("intBitsToFloat") == std::string::npos) {
                    const std::string n = line.substr(2, line.find(']') - 2);
                    const size_t a = line.find("vec4(") + 5;
                    const auto parts = split_top(line.substr(a, line.size() - a - 2), ", ");
                    std::array<uint32_t, 4> vals{};
                    for (int c = 0; c < 4; ++c) vals[c] = atom(e, parts.at(c));
                    for (int c = 0; c < 4; ++c) e.vars["R" + n + "." + "xyzw"[c]] = vals[c];
                } else if ((line.rfind("R[", 0) == 0 && line.find("]. ") == std::string::npos &&
                            line.find("] = ") == std::string::npos) ||
                           line.rfind("PV.", 0) == 0 || line.rfind("PS = ", 0) == 0) {
                    const size_t eq = line.find(" = ");
                    std::string lhs = line.substr(0, eq);
                    if (lhs.rfind("R[", 0) == 0) lhs = "R" + lhs.substr(2, lhs.find(']') - 2) + "." + lhs.back();
                    e.vars[lhs] = expr(e, line.substr(eq + 3, line.size() - eq - 4));
                }
            }
        }
    }
};

// ---------------- kernel text builder (emitter format) ----------------
std::string kernel(const std::string& body, uint32_t inputs, uint32_t blocks = 1, uint32_t buffers = 1,
                   bool mul0 = true, const std::string& vsregs_extra = "") {
    std::ostringstream cs;
    cs << "#version 450\n"
          "layout(local_size_x=64) in;\n"
          "layout(std430, set=0, binding=0) readonly buffer SoIn { vec4 soIn[]; };\n"
          "layout(std430, set=1, binding=0) buffer SoOut { uint soOut[]; };\n"
          "layout(std140, set=2, binding=0) uniform VsRegs { vec4 c[256]; vec4 b["
       << blocks << "]; " << vsregs_extra << "};\n"
          "layout(std140, set=2, binding=1) uniform SoParams { uvec4 so; uvec4 soBaseIn; uvec4 soStride; };\n"
          "uint mulhi_u(uint a, uint b) { uint hi, lo; umulExtended(a, b, hi, lo); return hi; }\n"
          "int mulhi_i(int a, int b) { int hi, lo; imulExtended(a, b, hi, lo); return hi; }\n";
    if (mul0) cs << "float latte_mul0(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }\n";
    cs << "void main() {\n"
          "  uint gid = gl_GlobalInvocationID.x;\n"
          "  if (gid >= so.x) return;\n"
          "  vec4 R[128]; vec4 PV=vec4(0.0); float PS=0.0;\n"
          "  vec4 AR=vec4(0.0);\n"
          "  bool execActive=true, predicateState=false; bool execStack[4]; int execStackIndex=0;\n"
          "  for (int i = 0; i < 128; ++i) R[i] = vec4(0.0);\n"
          "  R[0] = vec4(intBitsToFloat(int(so.z + gid)), 0.0, 0.0, intBitsToFloat(0));\n";
    for (uint32_t b = 0; b < buffers; ++b)
        cs << "  uint soBase" << b << " = soBaseIn[" << b << "] + gid * soStride[" << b << "];\n";
    for (uint32_t k = 0; k < inputs; ++k) {
        cs << "  vec4 a" << k << " = soIn[gid * so.y + " << k << "u];\n";
        cs << "  R[" << (k + 1) << "] = vec4(a" << k << ".x, a" << k << ".y, a" << k << ".z, "
           << (k % 2 ? "1.0" : "a" + std::to_string(k) + ".w") << ");\n";
    }
    cs << "  if (execActive) {\n" << body << "  }\n";
    return cs.str();
}
std::string with_stores(const std::string& k, const std::string& stores) { return k + stores + "}\n"; }

struct Data {
    std::vector<uint32_t> input, uniforms, out_vm, out_ref;
    socpu::Job job;
};

uint32_t rnd_float(std::mt19937& g) {
    switch (g() % 16) {
    case 0: return 0u;
    case 1: return 0x80000000u;
    case 2: return std::bit_cast<uint32_t>(1.0f);
    default: {
        std::uniform_real_distribution<float> d(-4.0f, 4.0f);
        return std::bit_cast<uint32_t>(d(g));
    }
    }
}

Data make(uint32_t vertices, uint32_t slots, uint32_t uniform_words, std::array<uint32_t, 4> stride,
          uint32_t seed, uint32_t first = 7) {
    std::mt19937 g(seed);
    Data d;
    d.input.resize(size_t{vertices} * slots * 4);
    for (auto& w : d.input) w = rnd_float(g);
    d.uniforms.resize(uniform_words);
    for (auto& w : d.uniforms) w = rnd_float(g);
    uint32_t total = 0;
    for (uint32_t b = 0; b < 4; ++b) {
        d.job.base[b] = total;
        total += vertices * stride[b];
    }
    d.out_vm.assign(total, 0xDEADBEEFu);
    d.out_ref.assign(total, 0xDEADBEEFu);
    d.job.input = d.input.data();
    d.job.slots = slots;
    d.job.uniforms = d.uniforms.data();
    d.job.uniform_words = d.uniforms.size();
    d.job.vertices = vertices;
    d.job.first = first;
    d.job.stride = stride;
    d.job.out_words = total;
    return d;
}

// VM vs reference, bit-exact; returns the VM output
std::vector<uint32_t> check(const std::string& glsl, Data d, const char* what) {
    const auto p = socpu::compile(glsl);
    if (!p.ok()) std::fprintf(stderr, "%s: %s\n", what, p.error.c_str());
    test::require(p.ok(), std::string(what) + ": accepted");
    socpu::Job j = d.job;
    j.out = d.out_vm.data();
    std::string why;
    const bool ran = socpu::run(p, j, &why);
    if (!ran) std::fprintf(stderr, "%s: run: %s\n", what, why.c_str());
    test::require(ran, std::string(what) + ": runs");
    j.out = d.out_ref.data();
    Ref(glsl).run(j);
    for (size_t i = 0; i < d.out_vm.size(); ++i) {
        if (d.out_vm[i] != d.out_ref[i]) {
            std::fprintf(stderr, "%s: word %zu vm %08X ref %08X\n", what, i, d.out_vm[i], d.out_ref[i]);
            test::require(false, std::string(what) + ": VM == reference");
        }
    }
    return d.out_vm;
}

const std::string kStoreXYZ =
    "  soOut[soBase0 + 0u] = floatBitsToUint(R[10].x);\n"
    "  soOut[soBase0 + 1u] = floatBitsToUint(R[10].y);\n"
    "  soOut[soBase0 + 2u] = floatBitsToUint(R[10].z);\n";

void test_blend() {
    // 4-key blend: sum_k mul0(key_k, weight_k), the yarn kernels' shape
    std::string body;
    for (char c : std::string("xyz")) {
        body += std::string("  float t") + c + "0 = latte_mul0(R[1]." + c + ", b[0].x);\n";
        for (int k = 1; k < 4; ++k) {
            body += std::string("  float t") + c + std::to_string(k) + " = latte_mul0(R[" + std::to_string(k + 1) +
                    "]." + c + ", b[0]." + "xyzw"[k] + ");\n";
        }
        body += std::string("  float s") + c + " = t" + c + "0 + 0.0;\n";
        body += std::string("  PV.x = s") + c + ";\n";
        body += std::string("  float u") + c + " = PV.x + t" + c + "1;\n";
        body += std::string("  PS = u") + c + ";\n";
        body += std::string("  float v") + c + " = PS + t" + c + "2;\n";
        body += std::string("  R[10].") + c + " = v" + c + " + t" + c + "3;\n";
    }
    const auto glsl = with_stores(kernel(body, 4), kStoreXYZ);
    for (uint32_t n : {1u, 63u, 64u, 65u, 126u, 529u}) {
        auto d = make(n, 4, 1028, {3, 0, 0, 0}, n);
        check(glsl, d, ("blend n=" + std::to_string(n)).c_str());
    }
}

void test_matrix_dot() {
    // 3x4 transform, both DOT4 forms (legacy mul0 lanes and IEEE (a * b) lanes) + per-lane PV and PV = vec4()
    std::string body;
    const char* axes = "xyz";
    for (int r = 0; r < 3; ++r) {
        body += "  float dotResult" + std::to_string(r) + " = ";
        for (int c = 0; c < 4; ++c) {
            if (c) body += " + ";
            const std::string a = std::string("R[1].") + "xyzw"[c];
            const std::string m = "b[" + std::to_string(r) + "]." + "xyzw"[c];
            body += r == 1 ? "(" + a + " * " + m + ")" : "latte_mul0(" + a + ", " + m + ")";
        }
        body += ";\n";
        body += std::string("  R[10].") + axes[r] + " = dotResult" + std::to_string(r) + ";\n";
        body += r == 2 ? "  PV = vec4(dotResult2);\n" : std::string("  PV.x = dotResult") + std::to_string(r) + ";\n";
    }
    body += "  float dotResult3 = latte_mul0(R[2].x, b[0].x) + latte_mul0(R[2].y, b[0].y) + "
            "latte_mul0(R[2].z, b[0].z) + latte_mul0(uintBitsToFloat(2147483648u), 0.0);\n";
    body += "  R[11].x = dotResult3;\n  R[11].y = PV.w;\n";
    const auto glsl = with_stores(kernel(body, 2, 3), kStoreXYZ +
                                      "  soOut[soBase0 + 3u] = floatBitsToUint(R[11].x);\n"
                                      "  soOut[soBase0 + 4u] = floatBitsToUint(R[11].y);\n");
    for (uint32_t n : {64u, 529u}) check(glsl, make(n, 2, 1036, {5, 0, 0, 0}, 100 + n), "matrix dot");
}

void test_mul0_special() {
    const std::string body =
        "  float m0 = latte_mul0(R[1].x, R[1].y);\n"
        "  float m1 = R[1].x * R[1].y;\n"
        "  float m2 = latte_mul0(-(R[1].z), abs(R[1].w));\n"
        "  R[10].x = m0;\n  R[10].y = m1;\n  R[10].z = m2;\n";
    const auto glsl = with_stores(kernel(body, 1), kStoreXYZ);
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<std::array<float, 4>> cases = {
        {inf, 0.0f, 2.0f, -3.0f}, {nan, 0.0f, -0.0f, 5.0f}, {-0.0f, 5.0f, 1.5f, -0.0f}, {0.0f, -inf, 2.0f, 2.0f},
        {3.0f, -2.0f, -1.0f, -4.0f}};
    auto d = make(static_cast<uint32_t>(cases.size()), 1, 1028, {3, 0, 0, 0}, 1);
    for (size_t v = 0; v < cases.size(); ++v)
        for (int c = 0; c < 4; ++c) d.input[v * 4 + c] = std::bit_cast<uint32_t>(cases[v][c]);
    const auto out = check(glsl, d, "mul0 special");
    test::require(out[0] == 0u, "mul0(inf, 0) = +0");
    test::require(std::isnan(std::bit_cast<float>(out[1])), "IEEE inf * 0 = NaN");
    test::require(out[3] == 0u && out[6] == 0u, "mul0(NaN, 0) = +0; mul0(-0, 5) = +0 (not -0)");
    test::require(out[8] == 0u, "mul0(-(1.5), abs(-0)) = +0");
    test::require(std::bit_cast<float>(out[12]) == -6.0f && std::bit_cast<float>(out[13]) == -6.0f &&
                      std::bit_cast<float>(out[14]) == 4.0f,
                  "plain values multiply; -(x) and abs(x) apply");
}

void test_uninit_vid_two_buffers() {
    const std::string body =
        "  float t0 = R[50].x + R[1].x;\n"   // R50 never written: 0.0
        "  R[10].x = t0;\n"
        "  R[10].y = R[0].x;\n"              // vertex id bits (first + v)
        "  R[10].z = AR.y;\n"
        "  R[12].w = c[3].y;\n"              // a uniform straight to the record
        "  float t1 = c[3].y * b[0].z;\n"    // scalar-only op (per job)
        "  R[12].x = t1 + R[1].y;\n";
    const auto glsl = with_stores(kernel(body, 1, 1, 2), kStoreXYZ +
                                      "  soOut[soBase1 + 1u] = floatBitsToUint(R[12].w);\n"
                                      "  soOut[soBase1 + 0u] = floatBitsToUint(R[12].x);\n");
    for (uint32_t n : {65u, 200u}) {
        auto d = make(n, 1, 1028, {3, 2, 0, 0}, 9 + n, 1000);
        const auto out = check(glsl, d, "uninit/vid/2 buffers");
        test::require(out[0] == std::bit_cast<uint32_t>(0.0f + std::bit_cast<float>(d.input[0])),
                      "uninitialised register reads +0");
        test::require(out[1] == 1000u && out[3 * 64 + 1] == 1064u, "R[0].x = first + vertex (bits)");
        test::require(out[2] == 0u, "AR reads 0");
        test::require(out[d.job.base[1] + 1] == d.uniforms[13], "uniform c[3].y stored as is");
    }
    const auto p = socpu::compile(glsl);
    test::require(p.write_mask == 3 && p.record_words[0] == 3 && p.record_words[1] == 2 && p.written[1] == 2,
                  "write mask and record coverage");
    test::require(socpu::covers(p, 0, 3) && !socpu::covers(p, 0, 4) && socpu::covers(p, 1, 2),
                  "coverage: all words of the stride written");
}

void test_fetch_blocks_and_literals() {
    const std::string body =
        "  float t0 = fb1[2].w + uintBitsToFloat(0xFFFFFFFFu);\n"
        "  float t1 = latte_mul0(fb0[0].x, 0.5) + R[1].x;\n"
        "  R[10].x = t0;\n  R[10].y = t1;\n  R[10].z = b[1].y + uintBitsToFloat(1065353216u);\n";
    const auto glsl = with_stores(kernel(body, 1, 2, 1, true, "vec4 fb0[16]; vec4 fb1[16]; "), kStoreXYZ);
    check(glsl, make(70, 1, 1024 + 8 + 128, {3, 0, 0, 0}, 5), "fetch blocks / literals");
}

void test_cnd_and_int() {
    // CND float/int selects (incl. a constant condition, folded) + MULLO_UINT and shifts on bit patterns
    const std::string body =
        "  float k0 = (R[1].x == 0.0 ? R[1].y : R[1].z);\n"
        "  float k1 = (R[1].x > 0.0 ? b[0].x : R[1].w);\n"
        "  float k2 = (R[1].y >= 0.0 ? R[1].z : 0.5);\n"
        "  float k3 = (floatBitsToInt(R[1].x) == 0 ? R[1].y : 1.0);\n"
        "  float k4 = (floatBitsToInt(R[1].w) > 0 ? R[1].x : R[1].y);\n"
        "  float k5 = (floatBitsToInt(0.0) == 0 ? R[1].z : 0.0);\n"
        "  float k6 = (floatBitsToInt(R[1].z) >= 0 ? k0 : k1);\n"
        "  float m0 = uintBitsToFloat(floatBitsToUint(R[1].x) * floatBitsToUint(uintBitsToFloat(3u)));\n"
        "  float m1 = uintBitsToFloat(floatBitsToUint(R[1].y) >> (floatBitsToUint(uintBitsToFloat(4u)) & 31u));\n"
        "  float m2 = uintBitsToFloat(floatBitsToUint(R[1].z) << (floatBitsToUint(R[1].w) & 31u));\n"
        "  float m3 = intBitsToFloat(floatBitsToInt(R[1].w) >> (floatBitsToUint(uintBitsToFloat(35u)) & 31u));\n"
        // lock60: ADD_INT forms of the 3 kernels still on the GPU (3535C084 x2, 3535BF20)
        "  float q0 = uintBitsToFloat(floatBitsToUint(0.0) + floatBitsToUint(R[1].y));\n"
        "  float q1 = uintBitsToFloat(floatBitsToUint(R[1].x) + floatBitsToUint(uintBitsToFloat(1u)));\n"
        "  float q2 = uintBitsToFloat(floatBitsToUint(R[1].z) + floatBitsToUint(R[1].w));\n"
        "  R[10].x = k0 + k1;\n  R[10].y = k2 + k3 + k4;\n  R[10].z = k5 + k6;\n"
        "  R[11].x = m0;\n  R[11].y = m1;\n  R[11].z = m2;\n  R[11].w = m3;\n"
        "  R[12].x = q0;\n  R[12].y = q1;\n  R[12].z = q2;\n";
    const auto glsl = with_stores(kernel(body, 1), kStoreXYZ +
                                      "  soOut[soBase0 + 3u] = floatBitsToUint(R[11].x);\n"
                                      "  soOut[soBase0 + 4u] = floatBitsToUint(R[11].y);\n"
                                      "  soOut[soBase0 + 5u] = floatBitsToUint(R[11].z);\n"
                                      "  soOut[soBase0 + 6u] = floatBitsToUint(R[11].w);\n"
                                      "  soOut[soBase0 + 7u] = floatBitsToUint(R[12].x);\n"
                                      "  soOut[soBase0 + 8u] = floatBitsToUint(R[12].y);\n"
                                      "  soOut[soBase0 + 9u] = floatBitsToUint(R[12].z);\n");
    for (uint32_t n : {7u, 64u, 130u}) check(glsl, make(n, 1, 1028, {10, 0, 0, 0}, 300 + n), "cnd / int ops");
}

void test_plain_mul_mode() {
    // NWIIU_MUL_NONIEEE off: no helper, IEEE multiplies; latte_mul0 then must reject
    const std::string body = "  float t0 = R[1].x * b[0].x + R[1].y;\n  R[10].x = t0;\n  R[10].y = t0;\n  R[10].z = t0;\n";
    check(with_stores(kernel(body, 1, 1, 1, false), kStoreXYZ), make(64, 1, 1028, {3, 0, 0, 0}, 77), "IEEE mul+add");
    const std::string m0 = "  float t0 = latte_mul0(R[1].x, b[0].x);\n  R[10].x = t0;\n";
    test::require(!socpu::compile(with_stores(kernel(m0, 1, 1, 1, false), kStoreXYZ)).ok(),
                  "latte_mul0 without its helper rejects");
}

void test_rejects() {
    const auto rej = [](const std::string& body, const char* what) {
        const auto p = socpu::compile(with_stores(kernel(body, 2), kStoreXYZ));
        test::require(!p.ok() && !p.error.empty(), std::string("rejects: ") + what);
    };
    rej("  float t0 = max(R[1].x, R[2].x);\n", "unknown function");
    rej("  execActive = false;\n", "assignment to execActive");
    rej("  predicateState = R[1].x > 0.0;\n", "predicate");
    rej("  R[10].xy = R[1].xy;\n", "swizzle");
    rej("  float t0 = R[1].xy;\n", "swizzle read");
    rej("  float t0 = c[3 + int(AR.x)].x;\n", "relative constant");
    rej("  float t0 = 2.0 * (R[1].x * R[2].x + R[1].y);\n", "output modifier");
    rej("  float t0 = clamp(R[1].x, 0.0, 1.0);\n", "clamp");
    rej("  float t0 = (R[1].x < 0.0 ? R[2].x : R[2].y);\n", "unknown comparison");
    rej("  float t0 = R[1].x - R[2].x;\n", "subtraction");
    rej("  float t0 = 1.0e5 + R[1].x;\n", "exponent literal");
    rej("  float t0 = 0.1 + R[1].x;\n", "inexact literal");
    rej("  float t0 = undefined_name + R[1].x;\n", "undeclared name");
    rej("  float t0 = b[7].x;\n", "block vector past the declared count");
    rej("  if (!execActive) break;\n", "control flow");
    rej("  float t0 = R[1].x + R[2].x\n", "missing semicolon");
    test::require(!socpu::compile(kernel("", 1) + "  soOut[soBase0 + 0u] = floatBitsToUint(R[1].x);\n}\n}\n").ok(),
                  "rejects: text after main");
    test::require(!socpu::compile(kernel("", 1) + "}\n").ok(), "rejects: no stream writes");
    test::require(!socpu::compile(kernel("", 1) + "  soOut[soBase3 + 0u] = floatBitsToUint(R[1].x);\n}\n").ok(),
                  "rejects: undeclared stream buffer");
    test::require(!socpu::compile("#version 450\nvoid main() {\n}\n").ok(), "rejects: no VsRegs");
    test::require(!socpu::compile("").ok(), "rejects: empty text");
}

void test_run_rejects() {
    const auto p = socpu::compile(with_stores(kernel("  R[10].x = R[2].x;\n", 2), kStoreXYZ));
    test::require(p.ok() && p.input_slots == 2, "input slots counted");
    auto d = make(10, 2, 1028, {3, 0, 0, 0}, 3);
    std::string why;
    socpu::Job j = d.job;
    j.out = d.out_vm.data();
    j.slots = 1;
    test::require(!socpu::run(p, j, &why) && why == "input slots", "fewer input slots than read: no run");
    j = d.job;
    j.out = d.out_vm.data();
    j.stride = {2, 0, 0, 0};
    test::require(!socpu::run(p, j, &why) && why == "record past stride", "record wider than stride: no run");
    j = d.job;
    j.out = d.out_vm.data();
    j.out_words = 20;
    test::require(!socpu::run(p, j, &why) && why == "record past out", "out too small: no run");
    j = d.job;
    j.out = d.out_vm.data();
    j.uniform_words = 0;
    const auto pu = socpu::compile(with_stores(kernel("  R[10].x = b[0].x;\n", 2), kStoreXYZ));
    test::require(!socpu::run(pu, j, &why) && why == "uniform words", "short uniform image: no run");
    test::require(d.out_vm[0] == 0xDEADBEEFu, "a refused job writes nothing");
}

void test_helpers() {
    test::require(socpu::parse_mode(nullptr) == 0 && socpu::parse_mode("0") == 0 && socpu::parse_mode("") == 0,
                  "unset/0 = off");
    test::require(socpu::parse_mode("1") == 1 && socpu::parse_mode("2") == 2, "1 land, 2 verify");
    test::require(socpu::ulp_distance(0x3F800000u, 0x3F800001u) == 1 && socpu::ulp_distance(0u, 0x80000000u) == 0 &&
                      socpu::ulp_distance(0x00000001u, 0x80000001u) == 2,
                  "ulp distance in sign-magnitude order (+0 == -0)");
}

// Synthetic Latte VS -> translate_streamout_compute -> socpu::compile round trip.
std::vector<uint8_t> stream_program(uint32_t mask) {
    const uint32_t w0 = 2u | (1u << 15);
    const uint32_t w1 = 3u | (mask << 12) | (1u << 21) | (0x20u << 23);
    std::vector<uint8_t> p;
    for (uint32_t w : {w0, w1})
        for (int i = 0; i < 4; ++i) p.push_back(static_cast<uint8_t>(w >> (8 * i)));
    return p;
}

void test_round_trip() {
    const std::vector<LatteVertexInput> inputs{{0, 0, 0, 35, 0, false, {0, 1, 2, 3}, 0}};
    const auto so = translate_streamout_compute(stream_program(0x7), {}, inputs);
    const auto p = socpu::compile(so.glsl);
    if (!p.ok()) std::fprintf(stderr, "round trip: %s\n", p.error.c_str());
    test::require(p.ok(), "translated MEM_STREAM kernel is accepted");
    test::require(p.write_mask == so.write_mask && p.record_words[0] == 5 && p.written[0] == 3,
                  "writes base 2..4 of the record");
    auto d = make(100, 1, 1028, {6, 0, 0, 0}, 11);
    const auto out = check(so.glsl, d, "round trip");
    for (uint32_t v = 0; v < 100; ++v)
        for (uint32_t c = 0; c < 3; ++c)
            test::require(out[v * 6 + 2 + c] == d.input[v * 4 + c], "record = input xyz");
    test::require(out[0] == 0xDEADBEEFu && out[5] == 0xDEADBEEFu, "unwritten record words untouched");
}

// Local kernel dumps (game-derived, never in the repo): all must be accepted
// and the VM must equal the reference on random inputs.
void test_dumps() {
    const char* dir = std::getenv("SO_CPU_DUMPS");
    if (dir == nullptr) return;
    size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() != ".comp") continue;
        std::ifstream in(entry.path());
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string glsl = ss.str();
        const auto p = socpu::compile(glsl);
        if (!p.ok()) std::fprintf(stderr, "%s: %s\n", entry.path().filename().c_str(), p.error.c_str());
        test::require(p.ok(), "dump accepted");
        uint32_t slots = 0;
        for (size_t at = 0; (at = glsl.find("soIn[gid * so.y + ", at)) != std::string::npos; ++at) ++slots;
        Ref r(glsl);
        const uint32_t words = 1024 + 4 * r.b_count + 4 * r.fb_vectors * r.fb_count;
        std::array<uint32_t, 4> stride{};
        for (uint32_t b = 0; b < 4; ++b) stride[b] = p.record_words[b];
        for (uint32_t n : {126u, 529u}) {
            auto d = make(n, std::max(1u, slots), words, stride, n + static_cast<uint32_t>(count));
            check(glsl, d, entry.path().filename().c_str());
        }
        std::printf("  %s ok: values %u -> columns %u, column ops %zu, scalar ops %zu, uniforms %zu, stores %zu\n",
                    entry.path().filename().c_str(), p.values, p.columns, p.code.size(), p.scalar_code.size(),
                    p.uniform_loads.size(), p.stores.size());
        ++count;
    }
    std::printf("so_cpu_test: %zu dumped kernels accepted, VM == reference\n", count);
}
}  // namespace

// nusoport NWIIU_SO_GATHER: uniform-block fetch with a per-vertex index (bone palette shape),
// exactly the latte_shader VTX_INST_FETCH text; VM == reference with in-range, negative, huge,
// NaN-pattern and offset indices, two blocks, a constant and a per-job (uniform) index.
std::string gather_block(uint32_t k, const std::string& src, uint32_t off, uint32_t dst, const char* sel) {
    std::string t = "  { vec4 f = fb" + std::to_string(k) + "[clamp(floatBitsToInt(" + src + ") + " +
                    std::to_string(off) + ", 0, fb" + std::to_string(k) + ".length() - 1)];\n    if (execActive) {\n";
    for (int c = 0; c < 4; ++c) {
        const char s = sel[c];
        if (s == '_') continue;  // component not written (sel 7)
        t += "    R[" + std::to_string(dst) + "]." + "xyzw"[c] + " = " +
             (s == '0' ? std::string("0.0") : s == '1' ? std::string("1.0") : std::string("f.") + s) + ";\n";
    }
    return t + "    }\n  }\n";
}

void test_gather() {
    socpu::set_gather_for_test(1);
    const uint32_t fbv = latte_fetch_block_vectors(2);  // two blocks: 768 vectors each
    const std::string regs = "vec4 fb0[" + std::to_string(fbv) + "]; vec4 fb1[" + std::to_string(fbv) + "]; ";
    std::string body;
    body += gather_block(0, "R[1].x", 0, 20, "xyzw");
    body += gather_block(0, "R[1].y", 3, 21, "wz1_");
    body += gather_block(1, "R[2].x", 0, 22, "yx0y");
    body += gather_block(1, "c[4].x", 2, 23, "xyzw");          // per-job index (a uniform)
    body += gather_block(0, "uintBitsToFloat(5u)", 1, 24, "zzzz");  // constant index: folds
    body += gather_block(1, "uintBitsToFloat(4000u)", 0, 25, "xyzw");        // constant past the end: n - 1
    body += gather_block(0, "uintBitsToFloat(4294967280u)", 3, 26, "xyzw");  // constant -16 + 3: 0
    body += gather_block(1, "uintBitsToFloat(2147483647u)", 2, 27, "xyzw");  // INT_MAX + 2 wraps negative: 0
    body += "  float m = latte_mul0(R[20].x, R[22].y) + R[21].x;\n  R[10].x = m;\n";
    body += "  R[10].y = R[20].w + R[23].z;\n  R[10].z = R[24].x + R[21].z;\n";
    const auto glsl = with_stores(kernel(body, 2, 1, 1, true, regs),
                                  kStoreXYZ + "  soOut[soBase0 + 3u] = floatBitsToUint(R[21].y);\n"
                                              "  soOut[soBase0 + 4u] = floatBitsToUint(R[22].z);\n"
                                              "  soOut[soBase0 + 5u] = floatBitsToUint(R[21].w);\n"
                                              "  soOut[soBase0 + 6u] = floatBitsToUint(R[25].y);\n"
                                              "  soOut[soBase0 + 7u] = floatBitsToUint(R[26].z);\n"
                                              "  soOut[soBase0 + 8u] = floatBitsToUint(R[27].x);\n");
    const auto p = socpu::compile(glsl);
    test::require(p.ok(), "gather kernel accepted");
    test::require(!p.gathers.empty() && p.uniform_words == 1028u + 2u * 4u * fbv, "gather tables + image size");
    const uint32_t words = 1028u + 2u * 4u * fbv;
    for (uint32_t n : {1u, 63u, 64u, 65u, 130u, 529u}) {
        auto d = make(n, 2, words, {9, 0, 0, 0}, 300 + n);
        std::mt19937 g(n);
        // index bit patterns: in range, at the ends, negative, past the end, huge, NaN / inf bits
        const uint32_t special[] = {0u, 1u, fbv - 1, fbv, fbv + 7, 0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu,
                                    0x7FC00000u, 0x7F800000u, 0xFFFFFFFDu, 0x3F800000u};
        for (uint32_t v = 0; v < n; ++v) {
            for (uint32_t s = 0; s < 2; ++s) {
                uint32_t& w = d.input[(size_t{v} * 2 + s) * 4];
                w = (g() % 3 == 0) ? special[g() % 12] : g() % (fbv + 8);
            }
            d.input[size_t{v} * 2 * 4 + 1] = (g() % 4 == 0) ? special[g() % 12] : g() % fbv;
        }
        d.uniforms[16] = n % 2 ? 0x7FFFFFFFu : 3u;  // c[4].x: index (+2 wraps past INT_MAX -> negative -> 0)
        const auto vm = check(glsl, d, ("gather n=" + std::to_string(n)).c_str());
        const uint32_t fb1 = 1028u + 4u * fbv;
        test::require(vm[6] == d.uniforms[fb1 + (fbv - 1) * 4 + 1] && vm[7] == d.uniforms[1028 + 2] &&
                          vm[8] == d.uniforms[fb1],
                      "constant indices clamp (past the end, negative, int wrap)");
        // SO_SPEC variants keep the gathers: every key == generic
        socpu::Job j = d.job;
        std::vector<uint32_t> gen(d.out_vm.size(), 0xDEADBEEFu), var(d.out_vm.size(), 0xDEADBEEFu);
        j.out = gen.data();
        test::require(socpu::run(p, j), "gather generic runs");
        for (uint64_t key : {uint64_t{0}, uint64_t{1}, uint64_t{2}, uint64_t{5}, uint64_t{10}}) {
            const auto v = socpu::specialise(p, key);
            std::vector<uint32_t> s(p.scalar_init.size());
            socpu::eval_scalars(p, d.uniforms.data(), d.uniforms.size(), s);
            if (socpu::spec_key(p, s.data()) != key) continue;  // only keys that match the job's values
            std::fill(var.begin(), var.end(), 0xDEADBEEFu);
            j.out = var.data();
            test::require(socpu::run(v, j), "gather variant runs");
            test::require(var == gen, "gather variant == generic");
        }
        // planar input (SO_FAST) == interleaved
        std::vector<uint32_t> planar(d.out_vm.size(), 0xDEADBEEFu);
        std::vector<std::vector<uint32_t>> planes(2, std::vector<uint32_t>(size_t{n} * 4));
        for (uint32_t v = 0; v < n; ++v)
            for (uint32_t s2 = 0; s2 < 2; ++s2)
                for (uint32_t c = 0; c < 4; ++c) planes[s2][size_t{v} * 4 + c] = d.input[(size_t{v} * 2 + s2) * 4 + c];
        const uint32_t* ptr[2] = {planes[0].data(), planes[1].data()};
        const uint32_t pw[2] = {4, 4};
        socpu::Job jp = d.job;
        jp.planes = ptr;
        jp.plane_words = pw;
        jp.out = planar.data();
        test::require(socpu::run(p, jp), "gather planar runs");
        test::require(planar == gen, "gather planar == interleaved");
    }
    {  // spot values: index 2 of fb0, offset 3 -> 5; index -1 clamps to 0; past the end clamps to n-1
        std::string b2 = gather_block(0, "R[1].x", 3, 20, "xyzw");
        b2 += "  R[10].x = R[20].x;\n  R[10].y = R[20].y;\n  R[10].z = R[20].w;\n";
        const auto k2 = with_stores(kernel(b2, 1, 1, 1, true, "vec4 fb0[" + std::to_string(fbv) + "]; "), kStoreXYZ);
        auto d = make(3, 1, 1028 + 4 * fbv, {3, 0, 0, 0}, 77);
        d.input[0] = 2u;
        d.input[4] = 0xFFFFFFF0u;  // -16 + 3 = -13 -> 0
        d.input[8] = fbv;          // fbv + 3 -> fbv - 1
        const auto out = check(k2, d, "gather spots");
        test::require(out[0] == d.uniforms[1028 + 5 * 4 + 0] && out[1] == d.uniforms[1028 + 5 * 4 + 1] &&
                          out[2] == d.uniforms[1028 + 5 * 4 + 3],
                      "fb0[2 + 3] components x, y, w");
        test::require(out[3] == d.uniforms[1028] && out[6] == d.uniforms[1028 + (fbv - 1) * 4], "clamp both ends");
        // short uniform image: run refuses, writes nothing
        auto p2 = socpu::compile(k2);
        socpu::Job j = d.job;
        j.uniform_words = 1028 + 4 * fbv - 1;
        std::vector<uint32_t> o(d.out_vm.size(), 0xDEADBEEFu);
        j.out = o.data();
        std::string why;
        test::require(!socpu::run(p2, j, &why) && why == "uniform words", "short image refused");
        test::require(o == std::vector<uint32_t>(d.out_vm.size(), 0xDEADBEEFu), "refused job writes nothing");
        // word off: the same kernel is rejected (stays on the GPU path), as before this change
        socpu::set_gather_for_test(0);
        const auto off = socpu::compile(k2);
        test::require(!off.ok() && off.error.find("statement") == 0, "NWIIU_SO_GATHER off: rejected as before");
        socpu::CompileOptions o2;
        o2.gather = true;
        test::require(socpu::compile(k2, o2).ok(), "options.gather accepts");
        socpu::set_gather_for_test(1);
        // malformed forms reject
        for (const char* bad : {"  { vec4 f = fb1[clamp(floatBitsToInt(R[1].x) + 0, 0, fb1.length() - 1)];\n",
                                "  { vec4 f = fb0[clamp(floatBitsToInt(R[1].x) + 0, 0, fb1.length() - 1)];\n",
                                "  { vec4 f = fb0[clamp(floatBitsToInt(R[1].x) - 1, 0, fb0.length() - 1)];\n",
                                "  { vec4 f = fb0[clamp(floatBitsToInt(R[1].xy) + 0, 0, fb0.length() - 1)];\n",
                                "  { vec4 f = fb0[clamp(floatBitsToInt(R[1].x) + 0, 1, fb0.length() - 1)];\n"}) {
            const std::string kb = std::string(bad) + "    R[10].x = f.x;\n  }\n";
            const auto bp = socpu::compile(with_stores(kernel(kb, 1, 1, 1, true, "vec4 fb0[" + std::to_string(fbv) + "]; "), kStoreXYZ));
            test::require(!bp.ok(), std::string("malformed gather rejected: ") + bad);
        }
        // f outside a gather / as a temp name
        const auto nf = socpu::compile(with_stores(kernel("  R[10].x = f.x;\n", 1), kStoreXYZ));
        test::require(!nf.ok(), "f without a gather rejected");
        const auto tf = socpu::compile(with_stores(kernel("  float f = R[1].x;\n  R[10].x = f;\n", 1), kStoreXYZ));
        test::require(!tf.ok(), "temp named f rejected");
    }
    {  // fill_gathers: the renderer's image layout (refs, then fbK), once per block, refusals
        const uint32_t fv2 = latte_fetch_block_vectors(2);
        std::string b3 = gather_block(1, "R[1].x", 0, 20, "xyzw") + gather_block(0, "R[1].y", 0, 21, "xyzw") +
                         gather_block(1, "R[1].z", 1, 22, "xyzw");
        b3 += "  R[10].x = R[20].x + R[21].y;\n  R[10].y = R[22].w;\n  R[10].z = R[20].z;\n";
        const auto k3 = with_stores(kernel(b3, 1, 3, 1, true,
                                           "vec4 fb0[" + std::to_string(fv2) + "]; vec4 fb1[" + std::to_string(fv2) + "]; "),
                                    kStoreXYZ);
        const auto p3 = socpu::compile(k3);
        test::require(p3.ok(), "fill kernel accepted");
        const size_t ref_words = 12, image = 1024 + ref_words + 2 * size_t{fv2} * 4;
        std::vector<uint32_t> uni(p3.uniform_words, 0);
        test::require(uni.size() == image, "uniform_words = whole image");
        int calls[2] = {};
        const auto read = [&](uint32_t k, std::span<uint32_t> out) {
            ++calls[k];
            for (size_t i = 0; i < out.size() / 2; ++i) out[i] = 0xA0000000u + k * 0x100000u + uint32_t(i);  // half a block
            return true;
        };
        test::require(socpu::fill_gathers(p3, ref_words, fv2, image, uni, read), "fill ok");
        test::require(calls[0] == 1 && calls[1] == 1, "each block read once");
        test::require(uni[1036] == 0xA0000000u && uni[1036 + fv2 * 4] == 0xA0100000u &&
                          uni[1036 + fv2 * 4 + 5] == 0xA0100005u && uni[1036 + fv2 * 4 - 1] == 0u,
                      "block words at their image offsets, rest left 0");
        // and the job reads exactly those words
        auto d = make(70, 1, static_cast<uint32_t>(image), {3, 0, 0, 0}, 5);
        d.uniforms = uni;
        d.job.uniforms = d.uniforms.data();
        for (uint32_t v = 0; v < 70; ++v) d.input[v * 4] = v * 23 % (fv2 + 4), d.input[v * 4 + 1] = v, d.input[v * 4 + 2] = v * 7;
        check(k3, d, "gather 2 blocks via fill");
        std::vector<uint32_t> small(image - 1, 0);
        test::require(!socpu::fill_gathers(p3, ref_words, fv2, image, small, read), "uni too small: refuse");
        test::require(!socpu::fill_gathers(p3, ref_words, fv2, image - 1, uni, read), "image too small: refuse");
        test::require(!socpu::fill_gathers(p3, ref_words + 4, fv2, image + 4, uni, read), "layout mismatch: refuse");
        test::require(!socpu::fill_gathers(p3, ref_words, fv2, image, uni, [](uint32_t, std::span<uint32_t>) { return false; }),
                      "read failure: refuse");
        socpu::Program none;
        test::require(socpu::fill_gathers(none, 0, 1536, 0, uni, read), "no gathers: nothing to do");
    }
    {  // review follow-ups: 1 / 3 blocks, index register == destination, DCE'd block not filled,
       // f out of scope after its block, gather + poison_dead
        for (uint32_t nb : {1u, 3u}) {
            const uint32_t fvn = latte_fetch_block_vectors(nb);
            std::string regs;
            for (uint32_t k = 0; k < nb; ++k) regs += "vec4 fb" + std::to_string(k) + "[" + std::to_string(fvn) + "]; ";
            std::string bb = gather_block(nb - 1, "R[1].x", 1, 1, "xyzw");  // R1 = fbK[R1.x + 1]
            bb += "  float q = uintBitsToFloat(floatBitsToUint(R[2].x) * floatBitsToUint(uintBitsToFloat(3u)));\n";
            bb += gather_block(0, "q", 0, 3, "yz_x");
            bb += "  R[10].x = R[1].x;\n  R[10].y = R[1].w;\n  R[10].z = R[3].x + R[3].w;\n";
            const auto kb = with_stores(kernel(bb, 2, 1, 1, true, regs), kStoreXYZ);
            const uint32_t w = 1028 + nb * 4 * fvn;
            auto d = make(97, 2, w, {3, 0, 0, 0}, 900 + nb);
            for (uint32_t v = 0; v < 97; ++v) d.input[v * 8] = (v * 37) % (fvn + 3), d.input[v * 8 + 4] = v * 11;
            check(kb, d, ("gather blocks=" + std::to_string(nb)).c_str());
        }
        {  // fb1 read only into a dead register: fill must not read block 1
            const uint32_t fv2 = latte_fetch_block_vectors(2);
            std::string bd = gather_block(0, "R[1].x", 0, 20, "xyzw") + gather_block(1, "R[1].y", 0, 21, "xyzw");
            bd += "  R[10].x = R[20].x;\n  R[10].y = R[20].y;\n  R[10].z = R[20].z;\n";
            const auto pd = socpu::compile(with_stores(
                kernel(bd, 1, 1, 1, true, "vec4 fb0[" + std::to_string(fv2) + "]; vec4 fb1[" + std::to_string(fv2) + "]; "),
                kStoreXYZ));
            test::require(pd.ok(), "dead gather kernel accepted");
            std::vector<uint32_t> uni(pd.uniform_words, 0);
            int reads[2] = {};
            test::require(socpu::fill_gathers(pd, 4, fv2, uni.size(), uni,
                                              [&](uint32_t k, std::span<uint32_t>) { ++reads[k]; return true; }),
                          "dead gather fill ok");
            test::require(reads[0] == 1 && reads[1] == 0, "dead block not read");
        }
        const uint32_t fv1 = latte_fetch_block_vectors(1);
        const std::string r1 = "vec4 fb0[" + std::to_string(fv1) + "]; ";
        const auto after = socpu::compile(with_stores(
            kernel(gather_block(0, "R[1].x", 0, 20, "xyzw") + "  R[10].x = f.x;\n", 1, 1, 1, true, r1), kStoreXYZ));
        test::require(!after.ok(), "f after its block closed: rejected");
        socpu::CompileOptions po;
        po.poison_dead = true;
        po.gather = true;
        // second gather malformed (poisoned): f.x must be poison, not the first gather's value -> store rejects
        const std::string bp = gather_block(0, "R[1].x", 0, 20, "xyzw") +
                               "  { vec4 f = fb0[clamp(floatBitsToInt(R[1].y) - 1, 0, fb0.length() - 1)];\n"
                               "    if (execActive) {\n    R[21].x = f.x;\n    }\n  }\n"
                               "  R[10].x = R[21].x;\n  R[10].y = R[20].y;\n  R[10].z = R[20].z;\n";
        const auto pp = socpu::compile(with_stores(kernel(bp, 1, 1, 1, true, r1), kStoreXYZ), po);
        test::require(!pp.ok(), "gather + poison_dead: a poisoned gather does not reuse an older f");
        socpu::set_gather_for_test(0);
        test::require(socpu::compile(with_stores(kernel("  float f = R[1].x;\n  R[10].x = f;\n", 1), kStoreXYZ)).ok(),
                      "word off: a temp named f is accepted as before");
        socpu::set_gather_for_test(1);
    }
    socpu::set_gather_for_test(-1);
}

int main() {
    test_helpers();
    test_blend();
    test_matrix_dot();
    test_mul0_special();
    test_uninit_vid_two_buffers();
    test_fetch_blocks_and_literals();
    test_plain_mul_mode();
    test_cnd_and_int();
    test_rejects();
    test_run_rejects();
    test_round_trip();
    test_gather();
    socpu::set_gather_for_test(1);  // dumps: the gather kernels are accepted with the word on
    test_dumps();
    socpu::set_gather_for_test(-1);
    std::puts("so_cpu_test: ok");
    return 0;
}

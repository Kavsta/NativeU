// nxpredgate: uniform-only predicate table and texture gate (tools/shader_preds.h) on synthetic shaders in the
// translator's shape (latte_shader.cpp emitter idioms), taken through shaderc + spirv-cross exactly as the tool does.
#include "dk_glsl.h"
#include "shader_preds.h"
#include "shader_variant.h"

#include <shaderc/shaderc.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <regex>
#include <string>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

static std::vector<uint32_t> spv(const std::string& src) {
    shaderc::Compiler compiler;
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_0);
    auto r = compiler.CompileGlslToSpv(src, shaderc_glsl_fragment_shader, "t", options);
    if (r.GetCompilationStatus() != shaderc_compilation_status_success) {
        std::fprintf(stderr, "%s\n%s\n", r.GetErrorMessage().c_str(), src.c_str());
        return {};
    }
    return {r.cbegin(), r.cend()};
}

namespace {
using nwii::nx::Built;
using nwii::nx::DkGlslStage;
using nwii::nx::VariantOptions;
namespace pc = nwii::nx::predcensus;

// Header and helpers as the translator writes them for a pixel shader (PsRegs: c, b, at, rsw).
const char* kHead = R"(#version 450
layout(set = 3, binding = 0, std140) uniform PsRegs { vec4 c[256]; vec4 b[46]; vec4 at; uvec4 rsw[4]; };
layout(set = 2, binding = 0) uniform sampler2D tex0;
layout(set = 2, binding = 1) uniform sampler2D tex1;
layout(location = 0) in vec4 v0;
layout(location = 0) out vec4 outColor0;
float latte_rsw_sel(vec4 t, uint s) {
  return s == 0u ? t.x : s == 1u ? t.y : s == 2u ? t.z : s == 3u ? t.w : s == 5u ? 1.0 : 0.0;
}
vec4 latte_rsw(vec4 t, uint m) {
  if (m == 0x00010203u) return t;
  return vec4(latte_rsw_sel(t, (m >> 24) & 0xFFu), latte_rsw_sel(t, (m >> 16) & 0xFFu),
              latte_rsw_sel(t, (m >> 8) & 0xFFu), latte_rsw_sel(t, m & 0xFFu));
}
void main() {
  vec4 PV = vec4(0.0); float PS = 0.0;
  bool execActive=true, predicateState=false; bool execStack[8]; int execStackIndex=0;
  vec4 R[16];
  for (int i = 0; i < 16; i++) R[i] = vec4(0.0);
  R[0] = v0;
)";
const char* kTail = R"(  outColor0 = R[1] + R[2];
}
)";

// One predicated clause: push, set the mask from `cond`, then a texture fetch whose result is used under the mask.
std::string clause(const std::string& pred, const std::string& cond, int tex, int dst) {
    return "  execStack[execStackIndex++] = execActive;\n"
           "  if (execActive) {\n"
           "  bool " + pred + " = " + cond + ";\n"
           "  float a_" + pred + " = uintBitsToFloat(" + pred + " ? 4294967295u : 0u);\n"
           "  predicateState = " + pred + ";\n"
           "  execActive = " + pred + ";\n"
           "  }\n"
           "  { vec4 texel = texture(tex" + std::to_string(tex) + ", vec2(R[0].x, R[0].y));\n"
           "    texel = latte_rsw(texel, rsw[0][" + std::to_string(tex) + "]);\n"
           "    if (execActive) {\n"
           "    R[" + std::to_string(dst) + "].x = texel.x;\n"
           "    R[" + std::to_string(dst) + "].y = texel.w;\n"
           "    }\n"
           "  }\n";
}
const char* kPop = "  execStackIndex -= 1; execActive = execStack[execStackIndex];\n";

std::string plain_glsl(const std::string& body) {
    const auto words = spv(std::string(kHead) + body + kTail);
    const auto r = nwii::nx::spirv_to_deko_glsl(words);
    CHECK(r.ok);
    return r.glsl;
}

size_t count_of(const std::string& s, const std::string& what) {
    size_t n = 0;
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
    return n;
}

// True when the first `texture(` call sits after the first `if (execActive)` that follows the predicate store,
// i.e. inside the block (the gate moved it).
bool fetch_inside_block(const std::string& g, const std::string& tex) {
    const size_t f = g.find("texture(" + tex);
    if (f == std::string::npos) return false;
    const size_t line = g.rfind('\n', f);
    // indent of the fetch line: 8 spaces = inside main's if block, 4 = main's top level
    return g.compare(line + 1, 8, "        ") == 0;
}

// The rebuilt GLSL must still compile (shaderc, Vulkan rules) and give a module spirv-cross can read.
bool compiles(const std::string& deko_glsl) {
    shaderc::Compiler compiler;
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_0);
    auto r = compiler.CompileGlslToSpv(deko_glsl, shaderc_glsl_fragment_shader, "g", options);
    if (r.GetCompilationStatus() != shaderc_compilation_status_success) {
        std::fprintf(stderr, "%s\n", r.GetErrorMessage().c_str());
        return false;
    }
    return true;
}

void test_pred_table() {
    const std::string g = plain_glsl(clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 0, 1) + kPop +
                                     clause("pred2_0", "b[13].x == 1.0", 1, 2) + kPop +
                                     clause("pred3_0", "floatBitsToInt(R[0].y) != 0", 0, 3) + kPop +
                                     clause("pred4_0", "0 != floatBitsToInt(b[5].y)", 1, 4) + kPop +
                                     clause("pred5_0", "0.5 > b[6].w", 0, 5) + kPop +
                                     clause("pred6_0", "floatBitsToUint(b[7].x) == 3u", 1, 6) + kPop);
    const auto s = nwii::nx::scan_preds(g);
    CHECK(s.block_ok);
    CHECK(s.preds == 6);
    CHECK(s.uniform.size() == 5 && s.simple() == 5);  // pred3_0 reads a register
    if (s.uniform.size() == 5) {
        // b[] starts after c[256]: 4096 + index * 16 + component * 4
        CHECK(s.uniform[0].name == "pred1_0" && s.uniform[0].pred.off == 4096 + 4 * 16 + 8 &&
              s.uniform[0].pred.kind == pc::Kind::i32 && s.uniform[0].pred.op == pc::Op::ge && s.uniform[0].pred.k == 2);
        CHECK(s.uniform[1].pred.off == 4096 + 13 * 16 && s.uniform[1].pred.kind == pc::Kind::f32 &&
              s.uniform[1].pred.op == pc::Op::eq && s.uniform[1].pred.k == 0x3f800000u);
        CHECK(s.uniform[2].name == "pred4_0" && s.uniform[2].pred.op == pc::Op::ne && s.uniform[2].pred.k == 0 &&
              s.uniform[2].pred.off == 4096 + 5 * 16 + 4);
        CHECK(s.uniform[3].pred.op == pc::Op::lt && s.uniform[3].pred.k == 0x3f000000u);  // 0.5 > x  ==  x < 0.5
        CHECK(s.uniform[4].pred.kind == pc::Kind::u32 && s.uniform[4].pred.k == 3);
    }
    // table text parses back with the runtime parser, same predicates
    const auto t = pc::parse(nwii::nx::pred_table_lines("0123456789abcdef", s));
    CHECK(t.bad == 0 && t.find(0x0123456789abcdefull) && t.find(0x0123456789abcdefull)->size() == 5);
    // a shader without predicates: empty scan, no lines
    const auto none = nwii::nx::scan_preds(plain_glsl(""));
    CHECK(none.block_ok && none.preds == 0 && nwii::nx::pred_table_lines("0123456789abcdef", none).empty());
}

void test_gate_uniform() {
    const std::string g = plain_glsl(clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 0, 1) + kPop);
    CHECK(!fetch_inside_block(g, "tex0"));
    const auto r = nwii::nx::tex_gate(g);
    CHECK(r.sites == 1 && r.moved == 1 && r.note.empty());
    CHECK(fetch_inside_block(r.glsl, "tex0"));
    CHECK(count_of(r.glsl, "texture(") == 1 && count_of(r.glsl, "= latte_rsw(") == 1);
    CHECK(compiles(r.glsl));
}

void test_gate_trivial_mask() {
    // no predicate has touched the mask yet (execActive is the constant true): a gate would only add a branch
    const std::string g = plain_glsl("  { vec4 texel = texture(tex0, vec2(R[0].x, R[0].y));\n"
                                     "    if (execActive) {\n    R[1].x = texel.x;\n    }\n  }\n" +
                                     clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 1, 2) + kPop +
                                     "  { vec4 texel = texture(tex0, vec2(R[0].z, R[0].w));\n"
                                     "    if (execActive) {\n    R[3].x = texel.x;\n    }\n  }\n");
    const auto r = nwii::nx::tex_gate(g);
    CHECK(r.sites == 3 && r.moved == 1 && fetch_inside_block(r.glsl, "tex1"));
}

void test_gate_register_pred() {
    const std::string g = plain_glsl(clause("pred1_0", "floatBitsToInt(R[0].y) != 0", 0, 1) + kPop);
    const auto r = nwii::nx::tex_gate(g);
    CHECK(r.sites == 1 && r.moved == 0 && r.glsl == g);
    // a uniform clause nested in a register-predicated one: the mask is not uniform either
    const std::string n = plain_glsl("  execStack[execStackIndex++] = execActive;\n"
                                     "  if (execActive) { bool pred9_0 = R[0].x > 0.5; execActive = pred9_0; }\n" +
                                     clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 0, 1) + kPop + kPop);
    CHECK(nwii::nx::tex_gate(n).moved == 0);
    // after the register clause is popped, a later uniform clause is gated again
    const std::string after = plain_glsl(clause("pred1_0", "floatBitsToInt(R[0].y) != 0", 0, 1) + kPop +
                                         clause("pred2_0", "floatBitsToInt(b[4].z) >= 3", 1, 2) + kPop);
    const auto a = nwii::nx::tex_gate(after);
    CHECK(a.sites == 2 && a.moved == 1 && fetch_inside_block(a.glsl, "tex1") && !fetch_inside_block(a.glsl, "tex0"));
    CHECK(compiles(a.glsl));
}

void test_gate_else_and_pop2() {
    // else of a uniform clause is uniform; `execStackIndex -= 2` pops two levels
    const std::string g = plain_glsl("  execStack[execStackIndex++] = execActive;\n" +
                                     clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 0, 1) +
                                     "  if (execStack[execStackIndex - 1]) execActive = !execActive;\n"
                                     "  { vec4 texel = texture(tex1, vec2(R[0].z, R[0].w));\n"
                                     "    if (execActive) {\n    R[2].x = texel.x;\n    }\n  }\n"
                                     "  execStackIndex -= 2; execActive = execStack[execStackIndex];\n");
    const auto r = nwii::nx::tex_gate(g);
    CHECK(r.sites == 2 && r.moved == 2 && r.note.empty());
    CHECK(compiles(r.glsl));
}

void test_gate_loop() {
    // a fetch inside a guest loop never moves; nor does one after the loop (mask state unknown there)
    const std::string g = plain_glsl(
        "  { bool loopActive = execActive; int loopGuard3 = 0;\n"
        "  while (execActive && loopGuard3++ < 256) {\n" +
        clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 0, 1) + kPop +
        "  if (!execActive) break;\n"
        "  }\n  execActive = loopActive; }\n" +
        clause("pred2_0", "floatBitsToInt(b[4].z) >= 3", 1, 2) + kPop);
    const auto r = nwii::nx::tex_gate(g);
    CHECK(r.moved == 0 && r.glsl == g);
}

void test_gate_unknown_store() {
    // a mask store the walk does not know (execActive from a compare of its own): whole shader left alone
    const std::string g = plain_glsl(clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 0, 1) + kPop +
                                     "  execActive = R[0].x > 0.25;\n" +
                                     clause("pred2_0", "floatBitsToInt(b[4].z) >= 3", 1, 2) + kPop);
    const auto r = nwii::nx::tex_gate(g);
    CHECK(r.moved == 0 && r.glsl == g && !r.note.empty());
}

void test_gate_used_after_block() {
    // the texel is read again after its block: not moved (it would leave scope)
    const std::string g = plain_glsl("  execStack[execStackIndex++] = execActive;\n"
                                     "  if (execActive) { bool pred1_0 = floatBitsToInt(b[4].z) >= 2; execActive = pred1_0; }\n"
                                     "  vec4 keep;\n"
                                     "  { vec4 texel = texture(tex0, vec2(R[0].x, R[0].y));\n"
                                     "    if (execActive) {\n    R[1].x = texel.x;\n    }\n    keep = texel; }\n"
                                     "  R[2] = keep;\n" + std::string(kPop));
    const auto r = nwii::nx::tex_gate(g);
    CHECK(r.moved == 0);
}

// build_variant with --tex-gate: names (the caller's) unchanged, plain build kept when nothing moves, the gated text
// is what reaches the compiler, and --pred-table data comes back in the result.
void test_variant_options() {
    const auto words = spv(std::string(kHead) + clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 0, 1) + kPop + kTail);
    std::vector<std::string> seen;
    const auto compile = [&](const std::string& g, DkGlslStage, bool) {
        seen.push_back(g);
        return Built{true, {g.begin(), g.end()}, ""};
    };
    const auto identity = [](const std::vector<uint32_t>& v) { return v; };
    VariantOptions o;
    o.tex_gate = true;
    o.pred_table = true;
    const auto r = nwii::nx::build_variant(words, o, identity, compile);
    CHECK(r.ok && !r.fallback && r.gated == 1 && r.gate_sites == 1);
    CHECK(r.preds.uniform.size() == 1 && r.preds.simple() == 1);
    CHECK(seen.size() == 2 && seen[0] != seen[1] && fetch_inside_block(seen[1], "tex0"));
    CHECK(r.dksh != r.base);
    // --pred-table alone: no variant build, plain DKSH, table filled
    VariantOptions p;
    p.pred_table = true;
    seen.clear();
    const auto q = nwii::nx::build_variant(words, p, identity, compile);
    CHECK(q.ok && q.dksh == q.base && seen.size() == 1 && q.preds.simple() == 1 && q.gated == 0);
    // nothing to gate: plain build, no second compile
    const auto w2 = spv(std::string(kHead) + clause("pred1_0", "floatBitsToInt(R[0].y) != 0", 0, 1) + kPop + kTail);
    seen.clear();
    const auto n = nwii::nx::build_variant(w2, o, identity, compile);
    CHECK(n.ok && !n.fallback && n.dksh == n.base && n.gated == 0 && seen.size() == 1);
    // --tex-gate + --opt: the gated text goes back to SPIR-V (frontend) before the optimiser
    VariantOptions g2;
    g2.tex_gate = g2.opt = true;
    int optimised = 0;
    const auto opt = [&](const std::vector<uint32_t>& v) { ++optimised; return v; };
    seen.clear();
    const auto m = nwii::nx::build_variant(words, g2, opt, compile, nwii::nx::glsl_to_spirv_fragment);
    CHECK(m.ok && m.gated == 1 && optimised == 1 && seen.size() == 2 && fetch_inside_block(seen[1], "tex0"));
    // no frontend given: gate + opt cannot chain, falls back to the plain build and says why
    seen.clear();
    const auto f = nwii::nx::build_variant(words, g2, opt, compile);
    CHECK(f.ok && f.fallback && f.dksh == f.base && !f.note.empty());
}
// item 1: predicate variants. Bits in table order (simple uniform predicates) become constants; others untouched.
void test_pred_values() {
    const std::string g = plain_glsl(clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 0, 1) + kPop +
                                     clause("pred2_0", "floatBitsToInt(R[0].y) != 0", 1, 2) + kPop +
                                     clause("pred3_0", "b[13].x == 1.0", 0, 3) + kPop);
    const auto scan = nwii::nx::scan_preds(g);
    CHECK(scan.simple() == 2);
    std::string err;
    const std::string v = nwii::nx::apply_pred_values(g, scan, "10", &err);
    CHECK(err.empty() && v != g);
    CHECK(std::regex_search(v, std::regex(R"(bool pred1_0 = true;)")) &&
          std::regex_search(v, std::regex(R"(bool pred3_0 = false;)")));
    CHECK(v.find("floatBitsToInt(R[0].y) != 0") != std::string::npos);  // register predicate kept
    CHECK(v.find("b[13].x == 1.0") == std::string::npos && v.find(".b[4].z) >= 2") == std::string::npos);
    CHECK(compiles(v));
    CHECK(nwii::nx::apply_pred_values(g, scan, "1", &err).empty() && !err.empty());   // wrong length
    CHECK(nwii::nx::apply_pred_values(g, scan, "1x", &err).empty() && !err.empty());  // not bits
    // build_variant: the compiler sees the constants (no SPIR-V option: the text goes to uam as it is; an identity
    // optimiser would count as "optimiser returned the input")
    const auto words = spv(std::string(kHead) + clause("pred1_0", "floatBitsToInt(b[4].z) >= 2", 0, 1) + kPop + kTail);
    std::vector<std::string> seen;
    const auto compile = [&](const std::string& t, DkGlslStage, bool) {
        seen.push_back(t);
        return Built{true, {t.begin(), t.end()}, ""};
    };
    VariantOptions o;
    o.pred_bits = "0";
    const auto r = nwii::nx::build_variant(words, o, [](const std::vector<uint32_t>& w) { return w; }, compile,
                                           nwii::nx::glsl_to_spirv_fragment);
    CHECK(r.ok && !r.fallback && seen.size() == 2 && seen[1].find(".b[4].z) >= 2") == std::string::npos);
    // bits that do not fit the shader: fallback to generic with a note (the tool then writes no variant)
    o.pred_bits = "01";
    seen.clear();
    const auto f = nwii::nx::build_variant(words, o, [](const std::vector<uint32_t>& w) { return w; }, compile,
                                           nwii::nx::glsl_to_spirv_fragment);
    CHECK(f.fallback && f.dksh == f.base && f.note.find("pred") != std::string::npos);
}
}  // namespace

int main() {
    test_pred_values();
    test_pred_table();
    test_gate_uniform();
    test_gate_trivial_mask();
    test_gate_register_pred();
    test_gate_else_and_pop2();
    test_gate_loop();
    test_gate_unknown_store();
    test_gate_used_after_block();
    test_variant_options();
    if (g_failures == 0) std::printf("nx_pred_gate_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}

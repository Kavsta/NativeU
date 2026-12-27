// nxmaskmerge: same-mask merge (tools/mask_merge.h) on spirv-cross-shaped text, through build_variant with the
// real optimiser, and the Maxwell opcode classes of --class-report.
#include "dk_glsl.h"
#include "mask_merge.h"
#include "shader_variant.h"
#include "runtime/shader_optimizer.h"

#include <shaderc/shaderc.hpp>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

namespace {
using nwii::nx::Built;
using nwii::nx::DkGlslStage;
using nwii::nx::VariantOptions;

std::vector<uint32_t> spv(const std::string& src) {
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
bool compiles(const std::string& g) { return !nwii::nx::glsl_to_spirv_fragment(g).empty(); }
size_t count(const std::string& s, const std::string& what) {
    size_t n = 0;
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
    return n;
}

// spirv-cross layout: 4-space indent, braces on their own lines.
const char* kTop = "#version 460\n"
                   "layout(location = 0) in vec4 v0;\n"
                   "layout(location = 0) out vec4 o;\n\n"
                   "void main()\n{\n"
                   "    bool _10 = v0.x > 0.0;\n";
const char* kEnd = "}\n\n";
std::string sel(const std::string& cond, const std::string& then_body, const std::string& else_body = "",
                const std::string& ind = "    ") {
    std::string s = ind + "if (" + cond + ")\n" + ind + "{\n" + then_body + ind + "}\n";
    if (!else_body.empty()) s += ind + "else\n" + ind + "{\n" + else_body + ind + "}\n";
    return s;
}
std::string body(const std::string& mid, const std::string& first_then = "        _20 = v0 * 2.0;\n") {
    return std::string(kTop) + "    vec4 _20;\n" + sel("_10", first_then, "        _20 = v0;\n") + mid +
           "    vec4 _30;\n" + sel("_10", "        _30 = _20 + vec4(1.0);\n", "        _30 = _20;\n") +
           "    o = _30;\n" + kEnd;
}

void test_merge_basic() {
    const std::string g = body("");
    CHECK(compiles(g));
    const auto r = nwii::nx::mask_merge(g);
    CHECK(r.note.empty());
    CHECK(r.merged == 1 && r.moved == 0);
    CHECK(count(r.glsl, "if (_10)") == 1 && count(r.glsl, "else") == 1);
    CHECK(r.glsl.find("_30 = _20 + vec4(1.0);") != std::string::npos);
    CHECK(compiles(r.glsl));
    // _10 then !_10: the second's branches swap
    const std::string n = std::string(kTop) + "    vec4 _20;\n" + sel("_10", "        _20 = v0;\n") +
                          sel("!_10", "        _20 = v0 * 3.0;\n") + "    o = _20;\n" + kEnd;
    const auto q = nwii::nx::mask_merge(n);
    CHECK(q.merged == 1 && count(q.glsl, "if (") == 1);
    const size_t at_else = q.glsl.find("else"), at3 = q.glsl.find("v0 * 3.0");
    CHECK(at_else != std::string::npos && at3 != std::string::npos && at3 > at_else);
    CHECK(compiles(q.glsl));
    // three in a row: two merges
    const std::string t = std::string(kTop) + "    vec4 _20 = v0;\n" + sel("_10", "        _20.x = 1.0;\n") +
                          sel("_10", "        _20.y = 2.0;\n") + sel("_10", "        _20.z = 3.0;\n") +
                          "    o = _20;\n" + kEnd;
    const auto c = nwii::nx::mask_merge(t);
    CHECK(c.merged == 2 && count(c.glsl, "if (") == 1 && compiles(c.glsl));
    // spirv-cross writes NaN constants with an inline comment: still parsed (a // comment is not)
    const auto nan = nwii::nx::mask_merge(body("", "        _20 = v0 * 2.0;\n        _20.z = uintBitsToFloat(0xffffffffu /* nan */);\n"));
    CHECK(nan.merged == 1 && nan.note.empty() && compiles(nan.glsl));
    CHECK(nwii::nx::mask_merge(body("", "        _20 = v0 * 2.0; // x\n")).note == "comment or preprocessor line in main");
}

void test_store_blocks() {
    // a store to the mask between the two blocks
    const auto r = nwii::nx::mask_merge(body("    _10 = v0.y > 0.0;\n"));
    CHECK(r.merged == 0);
    // the first block writes the mask
    const auto w = nwii::nx::mask_merge(body("", "        _20 = v0 * 2.0;\n        _10 = false;\n"));
    CHECK(w.merged == 0);
}

void test_kill_blocks() {
    const auto r = nwii::nx::mask_merge(body("", "        _20 = v0 * 2.0;\n        discard;\n"));
    CHECK(r.merged == 0);
    // a discard in a statement between them
    const auto m = nwii::nx::mask_merge(body(sel("v0.w > 1.0", "        discard;\n")));
    CHECK(m.merged == 0);
}

void test_loop_edge() {
    // first block inside a guest loop, second after it: not at the same level, never merged across the edge
    const std::string g = std::string(kTop) + "    vec4 _20 = v0;\n    int _40 = 0;\n    do\n    {\n" +
                          sel("_10", "            _20.x += 1.0;\n", "", "        ") +
                          "        _40++;\n    } while (_40 < 4);\n" + sel("_10", "        _20.y = 2.0;\n") +
                          "    o = _20;\n" + kEnd;
    CHECK(compiles(g));
    CHECK(nwii::nx::mask_merge(g).merged == 0);
    // a loop with a break between the blocks does not move
    const std::string b = body("    int _41 = 0;\n    for (;;)\n    {\n        _41++;\n        if (_41 > 3)\n"
                               "        {\n            break;\n        }\n    }\n");
    CHECK(compiles(b));
    CHECK(nwii::nx::mask_merge(b).merged == 0);
    // two blocks inside one loop body (no edge between them) do merge
    const std::string in = std::string(kTop) + "    vec4 _20 = v0;\n    int _40 = 0;\n    do\n    {\n" +
                           sel("_10", "            _20.x += 1.0;\n", "", "        ") +
                           sel("_10", "            _20.y += 1.0;\n", "", "        ") +
                           "        _40++;\n    } while (_40 < 4);\n    o = _20;\n" + kEnd;
    const auto r = nwii::nx::mask_merge(in);
    CHECK(r.merged == 1 && compiles(r.glsl));
}

void test_dependencies() {
    // independent statement between: moves up
    const auto up = nwii::nx::mask_merge(body("    float _41 = v0.z * 2.0;\n    o.w = _41;\n"));
    CHECK(up.merged == 1 && up.moved == 2 && compiles(up.glsl));
    CHECK(up.glsl.find("float _41") < up.glsl.find("if (_10)"));
    // reads what the first block writes, second block does not need it: moves down
    const std::string down = body("    float _42 = _20.y * 2.0;\n") ;
    const auto d = nwii::nx::mask_merge(down.substr(0, down.size() - 2 - 1) + "    o.z = _42;\n}\n\n");
    CHECK(d.merged == 1 && d.moved == 1 && compiles(d.glsl));
    CHECK(d.glsl.find("float _42") > d.glsl.find("_30 = _20 + vec4(1.0);"));
    // reads the first block's result and feeds the second: stays, no merge
    const std::string stuck = std::string(kTop) + "    vec4 _20;\n" + sel("_10", "        _20 = v0 * 2.0;\n", "        _20 = v0;\n") +
                              "    float _43 = _20.x;\n    vec4 _30 = v0;\n" + sel("_10", "        _30.x = _43;\n") +
                              "    o = _30;\n" + kEnd;
    CHECK(compiles(stuck));
    CHECK(nwii::nx::mask_merge(stuck).merged == 0);
    // writes something the first block reads: cannot move up; the second reads it: cannot move down
    const std::string war = std::string(kTop) + "    vec4 _20 = v0;\n    vec4 _21 = v0;\n" + sel("_10", "        _20 = _21 * 2.0;\n") +
                            "    _21 = vec4(3.0);\n" + sel("_10", "        _20 += _21;\n") + "    o = _20;\n" + kEnd;
    CHECK(compiles(war));
    CHECK(nwii::nx::mask_merge(war).merged == 0);
}

void test_unknown_shapes() {
    // else-if chain: the parser does not know it, whole shader untouched with a note
    const std::string g = std::string(kTop) + "    vec4 _20 = v0;\n    if (_10)\n    {\n        _20.x = 1.0;\n    }\n"
                          "    else if (v0.y > 0.0)\n    {\n        _20.y = 1.0;\n    }\n" +
                          sel("_10", "        _20.z = 1.0;\n") + "    o = _20;\n" + kEnd;
    const auto r = nwii::nx::mask_merge(g);
    CHECK(r.merged == 0 && !r.note.empty() && r.glsl == g);
    // a case label between two blocks stops the merge
    const std::string s = std::string(kTop) + "    vec4 _20 = v0;\n    int _50 = int(v0.w);\n    switch (_50)\n    {\n"
                          "        case 0:\n" + sel("_10", "            _20.x = 1.0;\n", "", "        ") +
                          "        case 1:\n" + sel("_10", "            _20.y = 1.0;\n", "", "        ") +
                          "        break;\n    }\n    o = _20;\n" + kEnd;
    CHECK(compiles(s));
    CHECK(nwii::nx::mask_merge(s).merged == 0);
    // a global bool (spirv-cross undefined-value placeholder) is not a local mask
    const std::string gl = std::string("#version 460\nlayout(location = 0) in vec4 v0;\nlayout(location = 0) out vec4 o;\n"
                                       "bool _9;\n\nvoid main()\n{\n    vec4 _20 = v0;\n") +
                           sel("_9", "        _20.x = 1.0;\n") + sel("_9", "        _20.y = 1.0;\n") + "    o = _20;\n" + kEnd;
    CHECK(nwii::nx::mask_merge(gl).merged == 0);
}

// Translator-shaped shader: two clauses under the same execActive value. After the real optimiser the mask is an SSA
// temporary; build_variant with --mask-merge must hand uam one block where the unmerged build has two.
const char* kTranslated = R"(#version 450
layout(set = 3, binding = 0, std140) uniform PsRegs { vec4 c[256]; vec4 b[46]; vec4 at; uvec4 rsw[4]; };
layout(set = 2, binding = 0) uniform sampler2D tex0;
layout(location = 0) in vec4 v0;
layout(location = 1) in vec4 v1;
layout(location = 0) out vec4 outColor0;
void main() {
  vec4 R[8];
  for (int i = 0; i < 8; i++) R[i] = vec4(0.0);
  R[0] = v0; R[2] = v1;
  bool execActive = true;
  bool pred = floatBitsToInt(R[0].y) != 0;
  execActive = pred;
  if (execActive) {
    R[1].x = R[0].x * R[2].x + c[3].x;
    R[1].y = R[0].z * R[2].y;
  }
  vec4 PV = R[1];
  if (execActive) {
    R[1].z = PV.x * R[2].z + c[4].y;
    R[1].w = PV.y * R[2].w;
  }
  if (execActive) {
    R[3] = R[1] * c[5];
  }
  execActive = true;
  outColor0 = R[1] + R[3];
}
)";

void test_build_variant() {
    if (!nwii::runtime::spirvopt::available()) {
        std::printf("nx_mask_merge_test: no SPIRV-Tools, build_variant part skipped\n");
        return;
    }
    const auto words = spv(kTranslated);
    CHECK(!words.empty());
    std::vector<std::string> seen;
    const auto compile = [&](const std::string& g, DkGlslStage, bool) {
        seen.push_back(g);
        // fake DKSH whose "instruction count" is the text size, so the merged (shorter) build wins
        Built b{true, {}, ""};
        b.dksh.assign(g.begin(), g.end());
        return b;
    };
    VariantOptions o;
    o.opt = true;
    const auto plain = nwii::nx::build_variant(words, o, nwii::runtime::spirvopt::optimize_fragment, compile,
                                               nwii::nx::glsl_to_spirv_fragment);
    CHECK(plain.ok && !plain.fallback && plain.merged_ifs == 0);
    const std::string unmerged_text = seen.back();
    VariantOptions m = o;
    m.mask_merge = true;
    seen.clear();
    const auto r = nwii::nx::build_variant(words, m, nwii::runtime::spirvopt::optimize_fragment, compile,
                                           nwii::nx::glsl_to_spirv_fragment);
    CHECK(r.ok && !r.fallback && !r.mm_fallback);
    CHECK(r.base == plain.base);  // plain build (and so every name / key) unchanged
    CHECK(r.merged_ifs >= 1);
    CHECK(count(seen.back(), "if (") < count(unmerged_text, "if ("));
    CHECK(r.glsl == seen.back());
    std::printf("nx_mask_merge_test: translated: if blocks %zu -> %zu, merged %u\n", count(unmerged_text, "if ("),
                count(seen.back(), "if ("), r.merged_ifs);
    // option off: byte-identical to the build before the option existed
    seen.clear();
    const auto off = nwii::nx::build_variant(words, o, nwii::runtime::spirvopt::optimize_fragment, compile,
                                             nwii::nx::glsl_to_spirv_fragment);
    CHECK(off.dksh == plain.dksh && off.glsl == plain.glsl);
    // the merged text does not compile back (frontend fails): the unmerged variant stays, listed
    const auto broken = [](const std::string&) { return std::vector<uint32_t>{}; };
    const auto f = nwii::nx::build_variant(words, m, nwii::runtime::spirvopt::optimize_fragment, compile, broken);
    CHECK(f.ok && f.mm_fallback && f.merged_ifs == 0 && f.dksh == plain.dksh && !f.mm_note.empty());
    // uam fails on the merged text: unmerged variant
    int calls = 0;
    const auto fail_second = [&](const std::string& g, DkGlslStage, bool) {
        Built b{true, {g.begin(), g.end()}, ""};
        if (++calls == 3) b = Built{false, {}, "uam: boom"};
        return b;
    };
    const auto u = nwii::nx::build_variant(words, m, nwii::runtime::spirvopt::optimize_fragment, fail_second,
                                           nwii::nx::glsl_to_spirv_fragment);
    CHECK(u.ok && u.mm_fallback && u.merged_ifs == 0 && u.dksh == plain.dksh);
}

// Maxwell instruction words: (hi << 32) | lo; classes by the high word.
uint64_t insn(uint32_t hi) { return uint64_t(hi) << 32; }
void test_classes() {
    CHECK(nwii::nx::maxwell_class(insn(0x5c980000u | 0x00000f00u)) == 1);  // MOV
    CHECK(nwii::nx::maxwell_class(insn(0x01000000u)) == 1);                // MOV32I
    CHECK(nwii::nx::maxwell_class(insn(0x5ca00000u)) == 1);                // SEL
    CHECK(nwii::nx::maxwell_class(insn(0xe2900000u)) == 2);                // SSY
    CHECK(nwii::nx::maxwell_class(insn(0xf0f80000u)) == 2);                // SYNC
    CHECK(nwii::nx::maxwell_class(insn(0xe2400000u)) == 2);                // BRA
    CHECK(nwii::nx::maxwell_class(insn(0xe3400000u)) == 2);                // BRK
    CHECK(nwii::nx::maxwell_class(insn(0x5c580000u)) == 0);                // FADD
    CHECK(nwii::nx::maxwell_class(insn(0xe3000000u)) == 0);                // EXIT
    // DKSH: header (control 256 bytes), 0x80 bytes of shader header, then groups of 1 schedule word + 3 insns
    std::vector<uint8_t> d(256 + 0x80 + 64, 0);
    const uint32_t h[6] = {0x48534B44u, 24, 256, 0x80 + 64, 24, 1};
    std::memcpy(d.data(), h, sizeof h);
    const uint64_t code[8] = {0x001f8000fc0007e0ull, insn(0x5c980000u), insn(0xe2400000u), insn(0x5c580000u),
                              0x001f8000fc0007e0ull, insn(0xf0f80000u), insn(0xe3000000u), 0};
    std::memcpy(d.data() + 256 + 0x80, code, sizeof code);
    const auto c = nwii::nx::class_count(d.data(), d.size());
    CHECK(c.insns == 5 && c.moves == 1 && c.flow == 2);  // trailing zero word = padding, not counted
    CHECK(nwii::nx::class_count(d.data(), 10).insns == 0);
}
}  // namespace

int main() {
    test_merge_basic();
    test_store_blocks();
    test_kill_blocks();
    test_loop_edge();
    test_dependencies();
    test_unknown_shapes();
    test_build_variant();
    test_classes();
    if (g_failures == 0) std::printf("nx_mask_merge_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}

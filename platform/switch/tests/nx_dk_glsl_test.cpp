// nxm1: SPIR-V -> deko3d GLSL conversion on synthetic shaders (SDL_GPU binding sets in, flat bindings out).
#include "dk_glsl.h"
#include "shader_variant.h"
#include "runtime/dksh_info.h"
#include "runtime/latte_shader.h"
#include "runtime/shader_optimizer.h"

#include <shaderc/shaderc.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

static std::vector<uint32_t> spv(const char* src, shaderc_shader_kind kind) {
    shaderc::Compiler compiler;
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_0);
    auto r = compiler.CompileGlslToSpv(src, kind, "t", options);
    if (r.GetCompilationStatus() != shaderc_compilation_status_success) {
        std::fprintf(stderr, "%s\n", r.GetErrorMessage().c_str());
        return {};
    }
    return {r.cbegin(), r.cend()};
}

namespace {
using nwii::nx::Built;
using nwii::nx::DkGlslStage;
using nwii::nx::VariantOptions;

// The translator's shape: the zero-wins helper, a register file initialised in a 128-step loop, and the exec stack
// pushed and popped inside a guest loop (that is what makes uam ask for scratch memory).
const char* kMulShader = R"(#version 450
layout(set = 3, binding = 0) uniform Regs { vec4 c[4]; } regs;
layout(location = 0) in vec4 a;
layout(location = 0) out vec4 col;
float latte_mul0(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }
void main() {
  vec4 R[128];
  for (int i = 0; i < 128; ++i) R[i] = vec4(0.0);
  bool execStack[32];
  int execStackIndex = 0;
  bool execActive = true;
  execStack[execStackIndex] = execActive; execStackIndex++;
  if (execActive) execActive = a.z > 0.0;
  R[1] = a; R[2] = regs.c[0];
  R[3].x = latte_mul0(R[1].x, R[2].x); R[3].y = latte_mul0(R[1].y, R[2].y);
  execStackIndex--; execActive = execStack[execStackIndex];
  int guard = 0;
  for (;;) {
    execStack[execStackIndex] = execActive; execStackIndex++;
    R[4] += R[1];
    if (execActive) execActive = R[4].x < regs.c[1].x;
    bool any = execActive;
    execStackIndex--; execActive = execStack[execStackIndex];
    if (!any || ++guard > 8) break;
  }
  R[3] += R[4];
  if (a.w > 0.5) { if (R[3].x < 0.0) discard; }
  col = execActive ? R[3] : R[1];
}
)";

size_t count_of(const std::string& s, const std::string& what) {
    size_t n = 0;
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
    return n;
}

std::vector<uint32_t> identity(const std::vector<uint32_t>& v) { return v; }
Built text_compiler(const std::string& glsl, DkGlslStage, bool) { return {true, {glsl.begin(), glsl.end()}, ""}; }

void test_fastmul() {
    auto words = spv(kMulShader, shaderc_glsl_fragment_shader);
    const auto plain = nwii::nx::spirv_to_deko_glsl(words);
    CHECK(plain.ok && count_of(plain.glsl, "||") == 1);
    CHECK(nwii::nx::replace_mul0(words) == 1);
    const auto fast = nwii::nx::spirv_to_deko_glsl(words);
    CHECK(fast.ok && count_of(fast.glsl, "||") == 0);  // the helper body is a plain multiply
    CHECK(nwii::nx::replace_mul0(words) == 1);         // stable on its own output
    auto other = spv("#version 450\nlayout(location = 0) out vec4 c;\nvoid main() { c = vec4(1.0); }\n",
                     shaderc_glsl_fragment_shader);
    const auto before = other;
    CHECK(nwii::nx::replace_mul0(other) == 0 && other == before);
    std::vector<uint32_t> junk{1, 2, 3, 4, 5, 6};
    CHECK(nwii::nx::replace_mul0(junk) == 0);
}

void test_early_z() {
    std::string one = "#version 460\nlayout(location = 0) out vec4 c;\nvoid main()\n{\n    if (c.x > 0.0) discard;\n}\n";
    CHECK(nwii::nx::force_early_z(one) && count_of(one, "layout(early_fragment_tests) in;") == 1);
    CHECK(one.rfind("#version 460", 0) == 0);
    std::string two = "#version 460\nvoid main()\n{\n    discard;\n    discard;\n}\n";
    CHECK(!nwii::nx::force_early_z(two) && two.find("early_") == std::string::npos);
    std::string depth = "#version 460\nvoid main()\n{\n    gl_FragDepth = 1.0;\n    discard;\n}\n";
    CHECK(!nwii::nx::force_early_z(depth));
    std::string none = "#version 460\nvoid main()\n{\n}\n";
    CHECK(!nwii::nx::force_early_z(none));
}

void test_variants() {
    const auto words = spv(kMulShader, shaderc_glsl_fragment_shader);
    const auto plain = nwii::nx::build_variant(words, {}, identity, text_compiler);
    CHECK(plain.ok && !plain.fallback && plain.dksh == plain.base && plain.mul0 == 0);

    VariantOptions o;
    o.opt = o.fastmul = true;
    if (nwii::runtime::spirvopt::available()) {
        const auto r = nwii::nx::build_variant(words, o, nwii::runtime::spirvopt::optimize_fragment, text_compiler);
        CHECK(r.ok && !r.fallback && r.mul0 == 1);
        CHECK(count_of(r.glsl, "latte_mul0") == 0);  // inlined: no helper left
        CHECK(count_of(r.glsl, "< 128") == 0 && count_of(r.glsl, "[128]") == 0);  // register file gone
        CHECK(r.glsl.size() < plain.glsl.size());
        CHECK(r.base == plain.dksh);
    }
    // a deliberately invalid optimised module falls back to the plain build
    const auto broken = [](const std::vector<uint32_t>&) { return std::vector<uint32_t>{1, 2, 3, 4, 5}; };
    const auto b = nwii::nx::build_variant(words, o, broken, text_compiler);
    CHECK(b.ok && b.fallback && b.dksh == plain.dksh && b.glsl == plain.glsl && !b.note.empty());
    // the variant compiles to nothing in uam: same fallback
    int calls = 0;
    const auto second_fails = [&](const std::string& g, DkGlslStage s, bool z) {
        return ++calls == 1 ? text_compiler(g, s, z) : Built{false, {}, "uam: boom"};
    };
    const auto f = nwii::nx::build_variant(words, o, identity, second_fails);
    CHECK(f.ok && f.fallback && f.dksh == plain.dksh && f.note.find("boom") != std::string::npos);
}

// nxuamzw --mulz: the helper stays (uam matches it), only the variant compile asks for zero-wins, and a shader
// without the helper is not rebuilt. Wins over --fastmul.
void test_mulz() {
    const auto words = spv(kMulShader, shaderc_glsl_fragment_shader);
    CHECK(nwii::nx::count_mul0(words) == 1);
    std::vector<bool> flags;
    const auto record = [&](const std::string& g, DkGlslStage s, bool z) {
        flags.push_back(z);
        Built b = text_compiler(g, s, z);
        if (z) b.dksh.push_back('Z'), b.mulz_hits = 2;
        return b;
    };
    VariantOptions o;
    o.mulz = o.fastmul = true;
    const auto r = nwii::nx::build_variant(words, o, identity, record);
    CHECK(r.ok && !r.fallback && r.mulz && r.mul0 == 1 && r.mulz_hits == 2);
    CHECK(flags.size() == 2 && !flags[0] && flags[1]);
    CHECK(count_of(r.glsl, "||") == 1);  // helper body kept
    CHECK(r.dksh != r.base && r.dksh.back() == 'Z');
    flags.clear();
    const auto other = spv("#version 450\nlayout(location = 0) out vec4 c;\nvoid main() { c = vec4(1.0); }\n",
                           shaderc_glsl_fragment_shader);
    CHECK(nwii::nx::count_mul0(other) == 0);
    const auto n = nwii::nx::build_variant(other, o, identity, record);
    CHECK(n.ok && !n.mulz && n.mul0 == 0 && n.dksh == n.base && flags.size() == 1 && !flags[0]);
    // a uam without -z (stock) fails the variant: plain build kept
    const auto stock = [&](const std::string& g, DkGlslStage s, bool z) {
        return z ? Built{false, {}, "uam: unrecognized option"} : text_compiler(g, s, z);
    };
    const auto f = nwii::nx::build_variant(words, o, identity, stock);
    CHECK(f.ok && f.fallback && f.dksh == f.base && !f.mulz);
}

// Our uam fork (NWIIU_UAM_MULZ): -z latte matches every latte_mul0 site, shrinks the code, and leaves a shader
// without the helper byte-identical.
void test_uam_mulz() {
    const char* env = std::getenv("NWIIU_UAM_MULZ");
    if (!env || !*env) {
        std::printf("nx_dk_glsl_test: uam mulz part skipped (set NWIIU_UAM_MULZ)\n");
        return;
    }
    const std::string uam = env;
    const auto compile = [&](const std::string& glsl, DkGlslStage, bool z) {
        const auto dir = std::filesystem::temp_directory_path();
        const auto in = dir / "nx_dk_glsl_test_z.frag.glsl", out = dir / "nx_dk_glsl_test_z.frag.dksh",
                   log = dir / "nx_dk_glsl_test_z.log";
        std::filesystem::remove(out);
        std::ofstream(in) << glsl;
        const std::string cmd = std::string(z ? "UAM_MULZ_STATS=1 " : "") + "'" + uam + "' -s frag" +
                                (z ? " -z latte" : "") + " -o '" + out.string() + "' '" + in.string() + "' > '" +
                                log.string() + "' 2>&1";
        Built b;
        if (std::system(cmd.c_str()) != 0) return b;
        std::ifstream f(out, std::ios::binary);
        b.dksh = {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        b.ok = !b.dksh.empty();
        std::ifstream l(log);
        const std::string text{std::istreambuf_iterator<char>(l), std::istreambuf_iterator<char>()};
        const size_t at = text.find("uam mulz: ");
        if (at != std::string::npos) b.mulz_hits = unsigned(std::strtoul(text.c_str() + at + 10, nullptr, 10));
        return b;
    };
    VariantOptions o;
    o.mulz = true;
    const auto r = nwii::nx::build_variant(spv(kMulShader, shaderc_glsl_fragment_shader), o, identity, compile);
    CHECK(r.ok && !r.fallback && r.mulz);
    CHECK(r.mulz_hits == 2);  // both call sites
    namespace dk = nwii::runtime::dksh;
    const auto before = dk::parse(r.base.data(), r.base.size()), after = dk::parse(r.dksh.data(), r.dksh.size());
    CHECK(before.ok && after.ok && after.code_size < before.code_size);
    std::printf("nx_dk_glsl_test: uam mulz code %u -> %u B, sites %u\n", before.code_size, after.code_size,
                r.mulz_hits);
}

// nxalphafold: the translator's pixel shader shape (anonymous PsRegs block ending in `vec4 at`, the alpha block of
// latte_alpha_test_glsl() at the end of main). `extra` goes before the alpha block.
std::string alpha_shader(const std::string& extra, int alpha_blocks = 1, bool depth = false) {
    std::string s = "#version 450\n"
                    "layout(std140, set=3, binding=0) uniform PsRegs { vec4 c[256]; vec4 b[1]; vec4 at; };\n"
                    "layout(location=0) in vec4 v0;\n"
                    "layout(location=0) out vec4 outColor0;\n"
                    "float latte_mul0(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }\n"
                    "void main() {\n"
                    "  vec4 R[128];\n"
                    "  for (int i = 0; i < 128; ++i) R[i] = vec4(0.0);\n"
                    "  R[0] = v0; R[1].x = latte_mul0(R[0].x, c[3].x);\n"
                    "  outColor0 = R[0] * c[0] + R[1];\n";
    s += extra;
    if (depth) s += "  gl_FragDepth = R[0].z;\n";
    for (int i = 0; i < alpha_blocks; ++i) s += nwii::runtime::latte_alpha_test_glsl();
    s += "}\n";
    return s;
}

void test_alpha_fold() {
    ::unsetenv("NWIIU_ALPHA_FOLD");  // the Switch form: plain `if (at.x > 0.5)`, no spec constant
    CHECK(nwii::runtime::latte_alpha_test_glsl().find("if (at.x > 0.5)") != std::string::npos);
    const auto plain_words = spv(alpha_shader("").c_str(), shaderc_glsl_fragment_shader);
    CHECK(!plain_words.empty() && nwii::nx::has_native_discard(plain_words));
    CHECK(!nwii::nx::writes_frag_depth(plain_words));
    // the branch is found once; the fold makes it constant false
    auto folded = plain_words;
    CHECK(nwii::nx::fold_alpha_branch(folded) == 1 && folded != plain_words);
    auto twice = folded;
    CHECK(nwii::nx::fold_alpha_branch(twice) == 0 && twice == folded);  // nothing left to fold
    // names: <key>.af.<stage>
    CHECK(nwii::nx::alpha_fold_name("0123456789abcdef", "frag") == "0123456789abcdef.af.frag");
    // early tests only for a shader without any discard / depth write
    std::string nd = "#version 460\nlayout(location = 0) out vec4 c;\nvoid main()\n{\n    c = vec4(1.0);\n}\n";
    CHECK(nwii::nx::force_early_z_no_discard(nd) && count_of(nd, "layout(early_fragment_tests) in;") == 1);
    std::string one = "#version 460\nvoid main()\n{\n    discard;\n}\n";
    CHECK(!nwii::nx::force_early_z_no_discard(one) && one.find("early_") == std::string::npos);
    std::string fd = "#version 460\nvoid main()\n{\n    gl_FragDepth = 1.0;\n}\n";
    CHECK(!nwii::nx::force_early_z_no_discard(fd));

    VariantOptions o;
    o.alpha_fold = true;
    // plain build: byte-identical with and without the option (alpha_fold is not a plain-build variant)
    const auto p0 = nwii::nx::build_variant(plain_words, {}, identity, text_compiler);
    const auto p1 = nwii::nx::build_variant(plain_words, o, identity, text_compiler);
    CHECK(p0.ok && p1.ok && p0.dksh == p1.dksh && p0.glsl == p1.glsl && !p1.fallback);
    // without dead-branch removal the discard stays in the module: no variant, never a half-folded one
    const auto ident = nwii::nx::build_alpha_fold(plain_words, o, identity, text_compiler);
    CHECK(!ident.made && ident.matches == 1 && ident.why.find("discard") != std::string::npos);
    if (nwii::runtime::spirvopt::available()) {
        const auto& opt = nwii::runtime::spirvopt::optimize_fragment;
        const auto r = nwii::nx::build_alpha_fold(plain_words, o, opt, text_compiler);
        CHECK(r.made && r.matches == 1 && r.why.empty());
        CHECK(count_of(r.glsl, "discard") == 0 && count_of(r.glsl, "layout(early_fragment_tests) in;") == 1);
        CHECK(std::string(r.dksh.begin(), r.dksh.end()) == r.glsl);
        // nxrswview: --litmul reaches the .af variant too
        const auto lit = spv(alpha_shader("  outColor0.y = latte_mul0(R[0].y, 0.5);\n").c_str(),
                             shaderc_glsl_fragment_shader);
        VariantOptions ol = o;
        ol.litmul = true;
        const auto a0 = nwii::nx::build_alpha_fold(lit, o, opt, text_compiler);
        const auto a1 = nwii::nx::build_alpha_fold(lit, ol, opt, text_compiler);
        CHECK(a0.made && a1.made && a0.glsl != a1.glsl);
        // a native discard besides the alpha block: no variant
        const auto native = spv(alpha_shader("  if (R[0].w < 0.25) discard;\n").c_str(), shaderc_glsl_fragment_shader);
        auto nf = native;
        CHECK(nwii::nx::fold_alpha_branch(nf) == 1);
        const auto n = nwii::nx::build_alpha_fold(native, o, opt, text_compiler);
        CHECK(!n.made && n.why.find("discard") != std::string::npos);
        // depth output: no variant
        const auto depth = spv(alpha_shader("", 1, true).c_str(), shaderc_glsl_fragment_shader);
        CHECK(nwii::nx::writes_frag_depth(depth));
        const auto d = nwii::nx::build_alpha_fold(depth, o, opt, text_compiler);
        CHECK(!d.made && d.why.find("depth") != std::string::npos);
        // uam failing on the variant: no variant (the plain build is not touched by build_alpha_fold)
        const auto boom = [](const std::string&, DkGlslStage, bool) { return Built{false, {}, "uam: boom"}; };
        const auto b = nwii::nx::build_alpha_fold(plain_words, o, opt, boom);
        CHECK(!b.made && b.why.find("boom") != std::string::npos && b.dksh.empty());
    }
    // no alpha block, or two of them: no match, no variant, module untouched
    auto none = spv(alpha_shader("", 0).c_str(), shaderc_glsl_fragment_shader);
    const auto none0 = none;
    CHECK(nwii::nx::fold_alpha_branch(none) == 0 && none == none0);
    CHECK(!nwii::nx::build_alpha_fold(none, o, identity, text_compiler).made);
    auto two = spv(alpha_shader("", 2).c_str(), shaderc_glsl_fragment_shader);
    const auto two0 = two;
    CHECK(nwii::nx::fold_alpha_branch(two) == 2 && two == two0);
    const auto t = nwii::nx::build_alpha_fold(two, o, identity, text_compiler);
    CHECK(!t.made && t.matches == 2);
    // an `at.y > 0.5` or `at.x > 0.25` branch is not the alpha block
    auto wrong = spv(alpha_shader("  if (at.y > 0.5) outColor0.x = 0.0;\n  if (at.x > 0.25) outColor0.y = 0.0;\n", 0).c_str(),
                     shaderc_glsl_fragment_shader);
    CHECK(nwii::nx::fold_alpha_branch(wrong) == 0);
    // vertex shaders: no variant
    const auto vs = spv("#version 450\nvoid main() { gl_Position = vec4(0.0); }\n", shaderc_glsl_vertex_shader);
    CHECK(!nwii::nx::build_alpha_fold(vs, o, identity, text_compiler).made);
    std::vector<uint32_t> junk{1, 2, 3, 4, 5, 6};
    CHECK(nwii::nx::fold_alpha_branch(junk) == 0);
}

// nxrswview --litmul: a call with a literal, finite, non-zero operand is a plain multiply; every other call keeps the
// helper (literal 0, denormal, uniform, register).
const char* kLitShader =
    "#version 450\n"
    "layout(set = 3, binding = 0) uniform U { float u; };\n"
    "layout(location = 0) in float r;\n"
    "layout(location = 0) out vec4 c;\n"
    "float latte_mul0(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }\n"
    "void main() {\n"
    "  c.x = latte_mul0(r, 0.5);\n"
    "  c.y = latte_mul0(uintBitsToFloat(1056964608u), r);\n"
    "  c.z = latte_mul0(r, -uintBitsToFloat(1056964608u));\n"
    "  c.w = latte_mul0(r, abs(-2.0));\n"
    "  c.x += latte_mul0(r, 0.0);\n"
    "  c.y += latte_mul0(r, uintBitsToFloat(0u));\n"
    "  c.z += latte_mul0(r, uintBitsToFloat(2147483648u));\n"  // -0
    "  c.w += latte_mul0(r, uintBitsToFloat(4294967295u));\n"  // NaN
    "  c.x += latte_mul0(r, uintBitsToFloat(1u));\n"           // denormal: FMUL flushes it to 0
    "  c.y += latte_mul0(u, r);\n"
    "  c.z += latte_mul0(r, r);\n"
    "}\n";

void test_litmul() {
    auto words = spv(kLitShader, shaderc_glsl_fragment_shader);
    CHECK(nwii::nx::replace_literal_mul0(words) == 4);
    CHECK(nwii::nx::spirv_to_deko_glsl(words).ok);
    CHECK(nwii::nx::replace_literal_mul0(words) == 0);
    VariantOptions o;
    o.litmul = true;
    const auto before = spv(kLitShader, shaderc_glsl_fragment_shader);
    const auto r = nwii::nx::build_variant(before, o, identity, text_compiler);
    CHECK(r.ok && !r.fallback && r.litmul == 4);
    CHECK(r.dksh != r.base);
    // coexists with --mulz: the helper stays for the other calls, uam still gets -z latte
    bool asked = false;
    const auto record = [&](const std::string& g, DkGlslStage s, bool z) {
        asked |= z;
        return text_compiler(g, s, z);
    };
    o.mulz = true;
    const auto m = nwii::nx::build_variant(before, o, identity, record);
    CHECK(m.ok && !m.fallback && m.litmul == 4 && m.mulz && asked);
}

// nxrswview --rsw-fold: latte_rsw() returns its texel; latte_rsw_sel() is not touched by name matching.
void test_rsw_fold() {
    const char* src =
        "#version 450\n"
        "layout(set = 3, binding = 0) uniform U { uint m; };\n"
        "layout(location = 0) in vec4 t;\n"
        "layout(location = 0) out vec4 c;\n"
        "float latte_rsw_sel(vec4 v, uint s) { return s == 0u ? v.x : 0.25; }\n"
        "vec4 latte_rsw(vec4 v, uint w) { if (w == 66051u) return v;\n"
        "  return vec4(latte_rsw_sel(v, w), latte_rsw_sel(v, w >> 8), 0.0, 1.0); }\n"
        "void main() { c = latte_rsw(t, m) + latte_rsw(t.wzyx, m); }\n";
    auto words = spv(src, shaderc_glsl_fragment_shader);
    CHECK(nwii::nx::replace_rsw(words) == 1);
    CHECK(nwii::nx::spirv_to_deko_glsl(words).ok);
    VariantOptions o;
    o.rsw_fold = true;
    const auto r = nwii::nx::build_variant(spv(src, shaderc_glsl_fragment_shader), o, identity, text_compiler);
    CHECK(r.ok && !r.fallback && r.rsw == 1);
    CHECK(r.glsl.find("66051") == std::string::npos);
    auto other = spv(kMulShader, shaderc_glsl_fragment_shader);
    CHECK(nwii::nx::replace_rsw(other) == 0);
}

// Real uam (devkitPro) when present: per-warp scratch goes to 0 and the code shrinks.
void test_uam() {
    const char* env = std::getenv("NWIIU_UAM");
    if (!env || !*env || !nwii::runtime::spirvopt::available()) {
        std::printf("nx_dk_glsl_test: uam part skipped (set NWIIU_UAM)\n");
        return;
    }
    const std::string uam = env;
    const auto compile = [&](const std::string& glsl, DkGlslStage, bool) {
        const auto dir = std::filesystem::temp_directory_path();
        const auto in = dir / "nx_dk_glsl_test.frag.glsl", out = dir / "nx_dk_glsl_test.frag.dksh";
        std::filesystem::remove(out);
        std::ofstream(in) << glsl;
        const std::string cmd = "'" + uam + "' -s frag -o '" + out.string() + "' '" + in.string() + "'";
        Built b;
        if (std::system(cmd.c_str()) != 0) return b;
        std::ifstream f(out, std::ios::binary);
        b.dksh = {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        b.ok = !b.dksh.empty();
        return b;
    };
    VariantOptions o;
    o.opt = o.fastmul = o.early_z = true;
    const auto r = nwii::nx::build_variant(spv(kMulShader, shaderc_glsl_fragment_shader), o,
                                           nwii::runtime::spirvopt::optimize_fragment, compile);
    CHECK(r.ok && !r.fallback && r.early_z);
    namespace dk = nwii::runtime::dksh;
    const auto before = dk::parse(r.base.data(), r.base.size()), after = dk::parse(r.dksh.data(), r.dksh.size());
    CHECK(before.ok && after.ok);
    CHECK(before.scratch > 0 && after.scratch == 0);
    CHECK(after.code_size < before.code_size);
    std::printf("nx_dk_glsl_test: uam code %u -> %u B, scratch %u -> %u\n", before.code_size, after.code_size,
                before.scratch, after.scratch);
}
// nxhwalpha: translator-shaped pixel shaders (PsRegs block with the `at` member, latte_alpha_test_glsl() block).
std::string alpha_shader(bool native_discard, int alpha_blocks) {
    std::string s = R"(#version 450
layout(std140, set = 3, binding = 0) uniform PsRegs { vec4 c[4]; vec4 b[1]; vec4 at; };
layout(location = 0) in vec4 v;
layout(location = 0) out vec4 outColor0;
void main() {
  outColor0 = v * c[1] + b[0];
)";
    if (native_discard) s += "  if (v.z < c[2].x) discard;\n";
    for (int i = 0; i < alpha_blocks; ++i)
        s += R"(  if (at.x > 0.5) {
    int f = int(at.x + 0.5) - 1; float aa = outColor0.a; float rf = at.y;
    bool pass = (f == 7) || (f == 1 && aa < rf) || (f == 2 && aa == rf) ||
                (f == 3 && aa <= rf) || (f == 4 && aa > rf) ||
                (f == 5 && aa != rf) || (f == 6 && aa >= rf);
    if (!pass) discard;
  }
)";
    return s + "}\n";
}

void test_alpha_hw() {
    if (!nwii::runtime::spirvopt::available()) {
        std::printf("nx_dk_glsl_test: no SPIRV-Tools, alpha-hw tests skipped\n");
        return;
    }
    const auto opt = nwii::runtime::spirvopt::optimize_fragment;
    VariantOptions hw;
    hw.alpha_hw = true;
    VariantOptions strip;
    strip.alpha_strip = true;
    // alpha block only: no discard left, `at` offset recorded (c[4] + b[1] = 80 bytes), plain build unchanged
    {
        const auto words = spv(alpha_shader(false, 1).c_str(), shaderc_glsl_fragment_shader);
        const auto copy = words;
        CHECK(nwii::nx::alpha_at_offset(words) == 80);
        const auto plain = nwii::nx::build_variant(words, {}, identity, text_compiler);
        CHECK(count_of(plain.glsl, "discard") == 1);
        const auto r = nwii::nx::build_variant(words, hw, opt, text_compiler);
        CHECK(r.ok && !r.fallback && r.alpha_removed && r.alpha_matches == 1);
        CHECK(count_of(r.glsl, "discard") == 0);
        CHECK(r.alpha_at == 80 && !r.native_kill);
        CHECK(r.base == plain.dksh);
        CHECK(words == copy);  // the input (and so the hash name) is untouched
        const auto m = nwii::nx::build_variant(words, strip, opt, text_compiler);
        CHECK(m.ok && m.alpha_removed && count_of(m.glsl, "discard") == 0 && m.glsl == r.glsl);
    }
    // native discard + alpha block: the native discard stays, only the alpha block goes
    {
        const auto words = spv(alpha_shader(true, 1).c_str(), shaderc_glsl_fragment_shader);
        const auto r = nwii::nx::build_variant(words, hw, opt, text_compiler);
        CHECK(r.ok && r.alpha_removed && r.native_kill);
        CHECK(count_of(r.glsl, "discard") == 1);
        CHECK(r.glsl.find("0.5") == std::string::npos);  // the `at.x > 0.5` test is gone
    }
    // two alpha blocks: listed (2 matches), shader left alone
    {
        const auto words = spv(alpha_shader(false, 2).c_str(), shaderc_glsl_fragment_shader);
        const auto r = nwii::nx::build_variant(words, hw, identity, text_compiler);
        CHECK(r.ok && !r.alpha_removed && r.alpha_matches == 2);
        CHECK(r.dksh == r.base && count_of(r.glsl, "discard") == 2);
    }
    // no alpha block: 0 matches, untouched
    {
        const auto words = spv(alpha_shader(true, 0).c_str(), shaderc_glsl_fragment_shader);
        const auto r = nwii::nx::build_variant(words, hw, identity, text_compiler);
        CHECK(r.ok && !r.alpha_removed && r.alpha_matches == 0 && r.dksh == r.base);
    }
    // vertex stage: never touched
    {
        const auto words = spv("#version 450\nlayout(set = 1, binding = 0) uniform V { vec4 at; };\n"
                               "void main() { gl_Position = at.x > 0.5 ? vec4(1.0) : vec4(0.0); }\n",
                               shaderc_glsl_vertex_shader);
        const auto r = nwii::nx::build_variant(words, hw, identity, text_compiler);
        CHECK(r.ok && !r.alpha_removed && r.alpha_matches == 0 && r.dksh == r.base);
    }
}
}  // namespace

int main() {
    test_alpha_hw();
    test_fastmul();
    test_early_z();
    test_variants();
    test_alpha_fold();
    test_uam();
    test_mulz();
    test_uam_mulz();
    test_litmul();
    test_rsw_fold();
    // SDL_GPU fragment conventions: set 2 = samplers, set 3 = uniform buffers
    const char* fs = "#version 450\n"
                     "layout(set = 2, binding = 1) uniform sampler2D tex1;\n"
                     "layout(set = 3, binding = 0) uniform Regs { vec4 c[4]; } regs;\n"
                     "layout(location = 0) in vec2 uv;\n"
                     "layout(location = 0) out vec4 col;\n"
                     "void main() { col = texture(tex1, uv) * regs.c[2]; }\n";
    auto r = nwii::nx::spirv_to_deko_glsl(spv(fs, shaderc_glsl_fragment_shader));
    CHECK(r.ok && r.stage == nwii::nx::DkGlslStage::fragment);
    CHECK(r.glsl.find("#version 460") != std::string::npos);
    CHECK(r.glsl.find("set =") == std::string::npos);
    CHECK(r.glsl.find("binding = 1") != std::string::npos);  // sampler keeps its binding
    CHECK(r.glsl.find("binding = 0") != std::string::npos);  // UBO keeps its binding
    CHECK(std::string(nwii::nx::uam_stage_name(r.stage)) == "frag");

    // SDL_GPU vertex conventions: set 1 = uniform buffers; vertex index builtin without Vulkan semantics
    const char* vs = "#version 450\n"
                     "layout(set = 1, binding = 0) uniform V { vec4 m[4]; } v;\n"
                     "layout(location = 0) in vec4 pos;\n"
                     "layout(location = 0) out vec2 uv;\n"
                     "void main() { uv = vec2(float(gl_VertexIndex), 0.0); gl_Position = v.m[0] * pos; }\n";
    r = nwii::nx::spirv_to_deko_glsl(spv(vs, shaderc_glsl_vertex_shader));
    CHECK(r.ok && r.stage == nwii::nx::DkGlslStage::vertex);
    CHECK(r.glsl.find("set =") == std::string::npos);
    CHECK(r.glsl.find("gl_VertexID") != std::string::npos);

    // SDL_GPU compute: set 0 readonly SSBO b0, set 1 rw SSBO b0, set 2 UBO b1 -> SSBO slots 0 and 8, UBO slot 1
    const char* cs = "#version 450\n"
                     "layout(local_size_x = 64) in;\n"
                     "layout(std430, set = 0, binding = 0) readonly buffer In { vec4 v[]; } src;\n"
                     "layout(std430, set = 1, binding = 0) buffer Out { uint w[]; } dst;\n"
                     "layout(std140, set = 2, binding = 1) uniform P { uvec4 so; } p;\n"
                     "void main() { uint i = gl_GlobalInvocationID.x; dst.w[i] = uint(src.v[i].x) + p.so.x; }\n";
    r = nwii::nx::spirv_to_deko_glsl(spv(cs, shaderc_glsl_compute_shader));
    CHECK(r.ok && r.stage == nwii::nx::DkGlslStage::compute);
    CHECK(std::string(nwii::nx::uam_stage_name(r.stage)) == "comp");
    CHECK(r.glsl.find("set =") == std::string::npos);
    CHECK(r.glsl.find("binding = 8") != std::string::npos);  // read-write storage
    CHECK(r.glsl.find("binding = 0") != std::string::npos);  // read-only storage
    CHECK(r.glsl.find("binding = 1") != std::string::npos);  // uniform buffer keeps its binding
    CHECK(r.glsl.find("local_size_x = 64") != std::string::npos);

    // garbage in -> error, no crash
    std::vector<uint32_t> junk{1, 2, 3, 4, 5};
    r = nwii::nx::spirv_to_deko_glsl(junk);
    CHECK(!r.ok && !r.error.empty());

    if (g_failures == 0) std::printf("nx_dk_glsl_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}

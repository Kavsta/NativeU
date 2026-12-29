// SPDX-License-Identifier: MPL-2.0
// (yoshi-exp bow) YEXP_STRICT_MUL (runtime/src/gfx/deko/strict_mul.h): the words, the key term, and what the decompiler
// makes of the option the deko3d renderer now passes. Synthetic Latte program only (no game data): one ALU clause,
//   R1.x = RECIPSQRT_IEEE(R0.x)      (may be infinite: rsqrt(0))
//   R0.x = MUL(R1.x, R0.y)           (Latte: 0 * inf = 0; IEEE: NaN, a black pixel on a unorm target)
// then EXPORT_DONE R0 to colour output 0. Built with tools/switch/dksh_cache (target yexp_strict_mul_test, the
// decompiler in OpenGL mode as on the console). Not covered here: the one-line wiring in shaders_dk.cpp decompile()/translate()
// and dksh_cache translate.cpp (Switch-only file; checked by review and the rig run), and vertex-shader output.
// Build:
//   cmake -S tools/switch/dksh_cache -B /tmp/dkc && cmake --build /tmp/dkc --target yexp_strict_mul_test && /tmp/dkc/yexp_strict_mul_test
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/Core/LatteShaderAssembly.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompilerInstructions.h"
#include "Cafe/HW/Latte/Renderer/OpenGL/OpenGLRenderer.h"
#include "util/helpers/StringBuf.h"

#include "strict_mul.h"

#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

std::unique_ptr<Renderer> g_renderer = std::make_unique<OpenGLRenderer>();
void cemu_shim_log(const std::string& msg) { std::fprintf(stderr, "[decompiler] %s\n", msg.c_str()); }
void cemu_shim_printf(const char*, ...) {}  // (the decompiler's debug prints; the tool defines it on yoshi-exp-g)

using namespace gfxdk;

namespace {
uint32_t alu_op2(uint32_t op, uint32_t dstGpr, uint32_t dstChan) {
    return (1u << 4) | (op << 7) | (dstGpr << 21) | (dstChan << 29);  // write mask on
}
uint32_t alu_src(uint32_t sel0, uint32_t chan0, uint32_t sel1, uint32_t chan1, bool last) {
    return sel0 | (chan0 << 10) | (sel1 << 13) | (chan1 << 23) | (last ? 0x80000000u : 0);
}

std::vector<uint32_t> program() {
    std::vector<uint32_t> w;
    // CF 0: ALU clause at 64-bit word 2, two instructions
    w.push_back(2);
    w.push_back(((2u - 1) << 18) | (8u << 26));
    // CF 1: EXPORT_DONE pixel output 0 from R0.xyzw, end of program
    w.push_back(0);
    w.push_back((GPU7_CF_INST_EXPORT_DONE << 23) | (1u << 21) | (0u << 0) | (1u << 3) | (2u << 6) | (3u << 9));
    // group 1: R1.x = RECIPSQRT_IEEE(R0.x)
    w.push_back(alu_src(0, 0, 0, 0, true));
    w.push_back(alu_op2(ALU_OP2_INST_RECIPSQRT_IEEE, 1, 0));
    // group 2: R0.x = MUL(R1.x, R0.y)
    w.push_back(alu_src(1, 0, 0, 1, true));
    w.push_back(alu_op2(ALU_OP2_INST_MUL, 0, 0));
    return w;
}

std::string translate(bool strict) {
    std::vector<uint32_t> regs(LATTE_MAX_REGISTER, 0);
    regs[mmCB_SHADER_MASK] = 0xF;  // one colour output (RGBA)
    regs[mmCB_SHADER_CONTROL] = 1;
    regs[mmSPI_PS_IN_CONTROL_0] = 1;  // one interpolated input (R0)
    auto code = program();
    LatteShader_UpdatePSInputs(regs.data());
    LatteDecompilerOptions options;
    options.strictMul = strict;  // what shaders_dk.cpp decompile() passes: strict_mul_for(strict_mul_mode(), vertex)
    LatteDecompilerOutput_t output{};
    LatteDecompiler_DecompilePixelShader(0x5A17, regs.data(), reinterpret_cast<uint8*>(code.data()),
                                         uint32(code.size() * 4), options, &output);
    assert(output.shader && !output.shader->hasError && output.shader->strBuf_shaderSource);
    return output.shader->strBuf_shaderSource->c_str();
}

bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }
}  // namespace

int main() {
    // ---- the words
    assert(strict_mul_parse(nullptr) == kStrictMulOff);
    assert(strict_mul_parse("") == kStrictMulOff);
    assert(strict_mul_parse("0") == kStrictMulOff);
    assert(strict_mul_parse("2") == kStrictMulOff);
    assert(strict_mul_parse("yes") == kStrictMulOff);
    assert(strict_mul_parse("1") == kStrictMulAll);
    assert(strict_mul_parse("all") == kStrictMulAll);
    assert(strict_mul_parse("ps") == kStrictMulPixel);
    assert(strict_mul_parse("vs") == kStrictMulVertex);
    // ---- which stages
    assert(!strict_mul_for(kStrictMulOff, false) && !strict_mul_for(kStrictMulOff, true));
    assert(strict_mul_for(kStrictMulAll, false) && strict_mul_for(kStrictMulAll, true));
    assert(strict_mul_for(kStrictMulPixel, false) && !strict_mul_for(kStrictMulPixel, true));
    assert(!strict_mul_for(kStrictMulVertex, false) && strict_mul_for(kStrictMulVertex, true));
    // ---- the key term: none without the rule (every key as before), one with it
    assert(strict_mul_key_term(false) == 0);
    assert(strict_mul_key_term(true) != 0);
    // ---- the process's mode follows YEXP_STRICT_MUL (read once)
    setenv("YEXP_STRICT_MUL", "ps", 1);
    assert(strict_mul_mode() == kStrictMulPixel);
    setenv("YEXP_STRICT_MUL", "0", 1);
    assert(strict_mul_mode() == kStrictMulPixel);  // (kept: read once)

    // ---- the decompiler: the product of a maybe-infinite and a finite value is guarded only with the rule
    const std::string plain = translate(strict_mul_for(kStrictMulOff, false));
    const std::string strict = translate(strict_mul_for(kStrictMulAll, false));
    const std::string vsOnly = translate(strict_mul_for(kStrictMulVertex, false));
    if (getenv("YEXP_TEST_DUMP")) std::printf("%s\n----\n%s\n", plain.c_str(), strict.c_str());
    assert(!has(plain, "mul_nonIEEE"));
    assert(has(plain, "R0f.x = R1f.x * R0f.y;"));                  // the plain IEEE product
    assert(has(strict, "float mul_nonIEEE1(float a, float b)"));  // the helper is declared
    assert(has(strict, "R0f.x = mul_nonIEEE1(R1f.x, R0f.y);"));    // and used for R1.x * R0.y
    assert(vsOnly == plain);                                        // ps untouched by the vs word
    assert(strict != plain);                                        // another GLSL text: another DKSH key
    std::printf("yexp_strict_mul_test: ok\n");
    return 0;
}

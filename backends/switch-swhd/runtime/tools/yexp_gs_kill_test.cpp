// SPDX-License-Identifier: MPL-2.0
// (swhd-base gskill) MPL-2.0. Host test of the Latte decompiler's KILL* instructions and of EMIT_CUT_VERTEX /
// CUT_VERTEX in geometry shaders. Synthetic Latte programs only (no game data), the GS compiled by uam as on the
// console:
//   - pixel stage: every KILL* opcode gives its comparison on its operand type, and a discard;
//   - geometry stage: a loop that emits, with the compiler's ring-full guard (KILLGE_UINT) before the EMIT_VERTEX: the
//     guard is a return (the emitted vertices stay), the cuts are EndPrimitive() under the exec mask, max_vertices
//     comes from the ring item size; EMIT_CUT_VERTEX counts as an emit, CUT_VERTEX does not.
// Run by tools/swhdbase/test_gs_kill.sh (builds tools/switch/dksh_cache's target yexp_gs_kill_test).
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/Core/LatteShaderAssembly.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompilerInstructions.h"
#include "Cafe/HW/Latte/Renderer/OpenGL/OpenGLRenderer.h"
#include "util/helpers/StringBuf.h"

#include "glsl_convert.h"
#include "uam_api.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

std::unique_ptr<Renderer> g_renderer = std::make_unique<OpenGLRenderer>();
void cemu_shim_log(const std::string& msg) { std::fprintf(stderr, "[decompiler] %s\n", msg.c_str()); }
void cemu_shim_printf(const char*, ...) {}

namespace {
int g_fails = 0;
void check(bool ok, const std::string& what) {
    if (ok) return;
    g_fails++;
    std::printf("FAIL: %s\n", what.c_str());
}
size_t count(const std::string& s, const std::string& w) {
    size_t n = 0;
    for (size_t p = s.find(w); p != std::string::npos; p = s.find(w, p + 1)) n++;
    return n;
}

constexpr uint32_t kLiteral = 253;
constexpr uint32_t kEmit = 0x15, kEmitCut = 0x16, kCut = 0x17;  // (numbers: the header's are under test)
uint32_t src(uint32_t sel0, uint32_t chan0, uint32_t sel1, uint32_t chan1, bool last = true) {
    return sel0 | (chan0 << 10) | (sel1 << 13) | (chan1 << 23) | (last ? 0x80000000u : 0);
}
uint32_t op2(uint32_t op, uint32_t gpr, uint32_t chan, bool write, bool exec = false) {
    return (exec ? 0xCu : 0u) | (write ? 0x10u : 0u) | (op << 7) | (gpr << 21) | (chan << 29);
}

// a program: CF words first, the clauses from 64-bit word kClauses on
constexpr uint32_t kClauses = 32;
struct Program {
    std::vector<uint32_t> cf, body;
    void cf_word(uint32_t op, uint32_t w0 = 0, uint32_t w1 = 0) {
        cf.push_back(w0);
        cf.push_back((op << 23) | w1);
    }
    void alu(uint32_t type, const std::vector<uint32_t>& words) {
        cf.push_back(kClauses + uint32_t(body.size() / 2));
        cf.push_back((uint32_t(words.size() / 2 - 1) << 18) | ((type & 0xF) << 26) | (2u << 28));
        body.insert(body.end(), words.begin(), words.end());
    }
    // count fetches from the GS ring (buffer 0x9F): R<first + i> = ring[R0.x + 16 * i]
    void fetch(uint32_t cfOp, uint32_t first, uint32_t n) {
        if (body.size() % 4) body.insert(body.end(), 2, 0u);  // (128-bit instructions)
        cf_word(cfOp, kClauses + uint32_t(body.size() / 2), (n - 1) << 10);
        for (uint32_t i = 0; i < n; i++)
            body.insert(body.end(), {(2u << 5) | (0x9Fu << 8), (first + i) | (1u << 12) | (2u << 15) | (3u << 18), 16 * i, 0});
    }
    // MEM_RING_WRITE, WRITE_IND: vertex record element `element` = R<gpr>, index in R<index>.x
    void ring_write(uint32_t element, uint32_t gpr, uint32_t index) {
        cf_word(GPU7_CF_INST_MEM_RING_WRITE, (element * 4) | (1u << 13) | (gpr << 15) | (index << 23) | (3u << 30), 0xF << 12);
    }
    void end() { cf_word(GPU7_CF_INST_NOP, 0, 1u << 21); }
    std::vector<uint32_t> words() const {
        std::vector<uint32_t> w = cf;
        w.resize(kClauses * 2, 0);
        w.insert(w.end(), body.begin(), body.end());
        return w;
    }
};

std::string text(const LatteDecompilerOutput_t& out) {
    if (!out.shader || out.shader->hasError || !out.shader->strBuf_shaderSource) return "";
    return out.shader->strBuf_shaderSource->c_str();
}

// pixel shader: KILL(R0.x, R0.y), colour = R0. "" = not decompiled
std::string pixel(uint32_t killOp) {
    Program p;
    p.alu(GPU7_CF_INST_ALU, {src(0, 0, 0, 1), op2(killOp, 0, 0, false)});
    p.cf_word(GPU7_CF_INST_EXPORT_DONE, 0, (1u << 21) | (1u << 3) | (2u << 6) | (3u << 9));
    std::vector<uint32_t> regs(LATTE_MAX_REGISTER, 0);
    regs[mmCB_SHADER_MASK] = 0xF;
    regs[mmCB_SHADER_CONTROL] = 1;
    regs[mmSPI_PS_IN_CONTROL_0] = 1;
    LatteShader_UpdatePSInputs(regs.data());
    auto code = p.words();
    LatteDecompilerOptions options;
    LatteDecompilerOutput_t out{};
    LatteDecompiler_DecompilePixelShader(1, regs.data(), reinterpret_cast<uint8*>(code.data()), uint32(code.size() * 4), options, &out);
    return text(out);
}

constexpr uint32_t kElements = 2, kMaxVertices = 10;  // a vertex: position + one parameter

std::string geometry(const Program& p) {
    Program copy;  // the copy shader: position from element 0, parameter 0 from element 1
    copy.fetch(GPU7_CF_INST_VTX, 1, kElements);
    const uint32_t xyzw = (1u << 3) | (2u << 6) | (3u << 9);
    copy.cf_word(GPU7_CF_INST_EXPORT_DONE, 60 | (1u << 13) | (1u << 15) | (3u << 30), xyzw);
    copy.cf_word(GPU7_CF_INST_EXPORT_DONE, 0 | (2u << 13) | (2u << 15) | (3u << 30), xyzw | (1u << 21));
    std::vector<uint32_t> regs(LATTE_MAX_REGISTER, 0);
    regs[mmVGT_PRIMITIVE_TYPE] = 4;     // triangles in
    regs[mmVGT_GS_OUT_PRIM_TYPE] = 2;  // a triangle strip out
    regs[mmSQ_GS_VERT_ITEMSIZE] = kElements * 4;
    regs[mmSQ_GSVS_RING_ITEMSIZE] = kElements * 4 * kMaxVertices;
    LatteShader_UpdatePSInputs(regs.data());
    auto code = p.words(), copyCode = copy.words();
    LatteDecompilerOptions options;
    options.usesGeometryShader = true;
    LatteDecompilerOutput_t out{};
    LatteDecompiler_DecompileGeometryShader(2, regs.data(), reinterpret_cast<uint8*>(code.data()), uint32(code.size() * 4),
                                            reinterpret_cast<uint8*>(copyCode.data()), uint32(copyCode.size() * 4), 2, options, &out);
    return text(out);
}

// for (R2.x = 4; R2.x > R3.x (0); R2.x--) { write a vertex at R1.x; if (R1.x >= the ring size) kill; emit; R1.x += 2 }
Program emitting_loop() {
    Program p;
    p.cf_word(kCut);  // compilers put one at the start
    p.fetch(GPU7_CF_INST_TEX, 4, 2);     // R4, R5 = the first input vertex
    p.alu(GPU7_CF_INST_ALU, {src(kLiteral, 0, 0, 0), op2(ALU_OP2_INST_MOV, 2, 0, true), 4, 0});
    p.cf_word(GPU7_CF_INST_LOOP_START_DX10);
    p.alu(GPU7_CF_INST_ALU_BREAK, {src(2, 0, 3, 0), op2(ALU_OP2_INST_PRED_SETGT_INT, 0, 0, false, true)});
    p.ring_write(0, 4, 1);
    p.ring_write(1, 5, 1);
    p.alu(GPU7_CF_INST_ALU, {src(1, 0, kLiteral, 0), op2(0x41, 0, 0, false), kElements * kMaxVertices, 0,
                             src(1, 0, kLiteral, 0), op2(ALU_OP2_INST_ADD_INT, 1, 0, true), kElements, 0,
                             src(2, 0, kLiteral, 0), op2(ALU_OP2_INST_SUB_INT, 2, 0, true), 1, 0});
    p.cf_word(kEmit);
    p.cf_word(GPU7_CF_INST_LOOP_END);
    p.cf_word(kCut);
    p.end();
    return p;
}

// no loop: two vertices, the second with EMIT_CUT_VERTEX, then a third and a cut of its own
Program straight() {
    Program p;
    p.fetch(GPU7_CF_INST_TEX, 4, 2);
    for (uint32_t op : {kEmit, kEmitCut, kEmit}) {
        p.ring_write(0, 4, 1);
        p.ring_write(1, 5, 1);
        p.cf_word(op);
    }
    p.cf_word(kCut);
    p.end();
    return p;
}

bool uam_geometry(const std::string& cemuGlsl, std::string* log) {
    gfxdk::ConvertedBindings b;
    const std::string glsl = gfxdk::glsl_to_deko(cemuGlsl, false, &b);
    if (glsl.empty()) {
        *log = "glsl_to_deko: " + b.error;
        return false;
    }
    const uam::Result r = uam::compile(uam::Stage::Geometry, glsl.c_str());
    *log = r.log;
    return r.ok;
}
std::string replaced(std::string s, const std::string& a, const std::string& b) {
    if (const size_t p = s.find(a); p != std::string::npos) s.replace(p, a.size(), b);
    return s;
}
}  // namespace

int main() {
    const bool dump = getenv("YEXP_TEST_DUMP") != nullptr;
    // ---- pixel stage: opcode number -> the whole statement (numbers, not the header's names: they are under test)
    // the register type follows the program: float registers with a float kill, integer ones with an integer kill
    const struct {
        uint32_t op;
        const char* want;
    } kills[] = {
        {0x2C, "if(  (R0f.x == R0f.y)) discard;"},
        {0x2D, "if(  (R0f.x > R0f.y)) discard;"},
        {0x2E, "if(  (R0f.x >= R0f.y)) discard;"},
        {0x2F, "if(  (R0f.x != R0f.y)) discard;"},
        {0x40, "if(  (uint(R0i.x) > uint(R0i.y))) discard;"},
        {0x41, "if(  (uint(R0i.x) >= uint(R0i.y))) discard;"},
        {0x46, "if(  (R0i.x == R0i.y)) discard;"},
        {0x47, "if(  (R0i.x > R0i.y)) discard;"},
        {0x48, "if(  (R0i.x >= R0i.y)) discard;"},
        {0x49, "if(  (R0i.x != R0i.y)) discard;"},
    };
    for (const auto& k : kills) {
        char name[64];
        std::snprintf(name, sizeof name, "pixel kill 0x%02X", k.op);
        const std::string g = pixel(k.op);
        if (dump) std::printf("---- %s\n%s\n", name, g.c_str());
        check(!g.empty(), std::string(name) + ": not decompiled");
        check(count(g, k.want) == 1, std::string(name) + ": no \"" + k.want + "\"");
        check(count(g, "return;") == 0, std::string(name) + ": returns in a pixel shader");
    }
    check(pixel(0x4A).empty(), "an opcode next to the kills (0x4A) still fails");

    // ---- geometry stage: the loop
    uam::init(true);
    std::string log;
    const std::string loop = geometry(emitting_loop());
    if (dump) std::printf("---- loop\n%s\n", loop.c_str());
    check(!loop.empty(), "loop: not decompiled");
    const std::string guard = "if(  (uint(R1i.x) >= uint(0x14))) return;";  // 2 elements x 10 vertices
    check(count(loop, guard) == 1, "loop: no guard \"" + guard + "\"");
    check(count(loop, "discard") == 0, "loop: discard in a geometry shader");
    check(count(loop, "max_vertices=10)") == 1, "loop: max_vertices is not the ring's 10");
    check(count(loop, "EmitVertex();") == 1, "loop: one EmitVertex");
    check(count(loop, "EndPrimitive();") == 3, "loop: 2 cuts + the program's end");
    check(count(loop, "if( activeMaskStackC[1] == true ) {\r\nEndPrimitive();\r\n}") +
                  count(loop, "if( activeMaskStackC[1] == true ) {\nEndPrimitive();\n}") == 2, "loop: the cuts are under the exec mask");
    const size_t start = loop.find("while("), kill = loop.find(guard), emit = loop.find("EmitVertex();"), end = loop.find("= loopActive;"),
                 cut = loop.find("EndPrimitive();"), cut2 = loop.find("EndPrimitive();", end);
    check(cut < start && start < kill && kill < emit && emit < end && end < cut2 && cut2 != std::string::npos,
          "loop: the order is cut, loop, guard, emit, loop end, cut");
    check(uam_geometry(loop, &log), "loop: uam: " + log);
    check(!uam_geometry(replaced(loop, ") return;", ") discard;"), &log), "uam takes discard in a geometry shader");

    // ---- geometry stage: EMIT_CUT_VERTEX, and max_vertices without a loop
    const std::string line = geometry(straight());
    if (dump) std::printf("---- straight\n%s\n", line.c_str());
    check(!line.empty(), "straight: not decompiled");
    check(count(line, "max_vertices=3)") == 1, "straight: max_vertices is not the 3 emits");
    check(count(line, "EmitVertex();") == 3 && count(line, "EndPrimitive();") == 3, "straight: 3 emits, 2 cuts + the program's end");
    const size_t second = line.find("EmitVertex();", line.find("EmitVertex();") + 1), third = line.find("EmitVertex();", second + 1);
    const size_t firstCut = line.find("EndPrimitive();");
    check(second < firstCut && firstCut < third, "straight: EMIT_CUT_VERTEX cuts after its own vertex");
    check(uam_geometry(line, &log), "straight: uam: " + log);

    std::printf(g_fails ? "yexp_gs_kill_test: %d FAILED\n" : "yexp_gs_kill_test: ALL OK\n", g_fails);
    return g_fails != 0;
}

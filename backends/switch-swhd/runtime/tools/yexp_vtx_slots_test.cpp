// SPDX-License-Identifier: MPL-2.0
// (swhd-base yexpcanon) LatteDecompiler_VertexInputSlot: a vertex shader's GLSL must not depend on the semantic slots
// SQ_VTX_SEMANTIC_CLEAR clears (values earlier shaders left there: they made one program's GLSL, and so its pack key,
// follow the play order). Synthetic Latte program only (no game data), one ALU clause and the position export:
//   R3.x = ADD(R1.x, R2.x)          (inputs: slots 0 and 1 = R1, R2; R3 is a temporary)
//   EXPORT_DONE POS0 R3
// The fetch shader gives semantics 0, 1 and 7; the shader's table has two slots (0, 1). A left-over 7 in slot 2 made
// the old decompiler import attribute 7 into R3. Built with tools/switch/dksh_cache (target yexp_vtx_slots_test).
// Not covered here: the call sites' wiring in shaders_dk.cpp variant_core (checked by review, and by the rig run's
// 0 live compiles against a pack made by dksh_cache translate with this decompiler).
#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "Cafe/HW/Latte/Core/LatteShaderAssembly.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompilerInstructions.h"
#include "Cafe/HW/Latte/Renderer/OpenGL/OpenGLRenderer.h"
#include "util/helpers/StringBuf.h"

#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

std::unique_ptr<Renderer> g_renderer = std::make_unique<OpenGLRenderer>();
void cemu_shim_log(const std::string& msg) { std::fprintf(stderr, "[decompiler] %s\n", msg.c_str()); }
void cemu_shim_printf(const char*, ...) {}

namespace {
uint32_t alu_op2(uint32_t op, uint32_t dstGpr, uint32_t dstChan) {
    return (1u << 4) | (op << 7) | (dstGpr << 21) | (dstChan << 29);
}
uint32_t alu_src(uint32_t sel0, uint32_t chan0, uint32_t sel1, uint32_t chan1, bool last) {
    return sel0 | (chan0 << 10) | (sel1 << 13) | (chan1 << 23) | (last ? 0x80000000u : 0);
}

std::vector<uint32_t> program(bool relative = false, uint32_t src1 = 2) {
    std::vector<uint32_t> w;
    w.push_back(2);                                  // CF 0: ALU clause at 64-bit word 2, one instruction
    w.push_back(((1u - 1) << 18) | (8u << 26));
    w.push_back(60u | (1u << 13) | (3u << 15));      // CF 1: EXPORT_DONE position 0 (array base 60, type POS) from R3
    w.push_back((GPU7_CF_INST_EXPORT_DONE << 23) | (1u << 21) | (0u << 0) | (1u << 3) | (2u << 6) | (3u << 9));
    w.push_back(alu_src(1, 0, src1, 0, true) | (relative ? 1u << 9 : 0));  // R3.x = ADD(R1[AR].x when relative, R<src1>.x)
    w.push_back(alu_op2(ALU_OP2_INST_ADD, 3, 0));
    return w;
}

LatteFetchShader* fetch_shader(const std::vector<uint8_t>& semantics) {
    auto* fs = new LatteFetchShader();
    auto* attrs = new LatteParsedFetchShaderAttribute[semantics.size()];
    for (size_t i = 0; i < semantics.size(); i++) {
        LatteParsedFetchShaderAttribute& a = attrs[i];
        a = {};
        a.attributeBufferIndex = 0;
        a.semanticId = semantics[i];
        a.format = (Latte::E_HWFMT)0x23;  // 32_32_32_32_FLOAT
        a.nfa = 2;
        a.endianSwap = LatteConst::VertexFetchEndianMode::SWAP_U32;
        a.fetchType = LatteConst::VertexFetchType2::VERTEX_DATA;
        a.offset = uint32_t(i * 16);
        for (int k = 0; k < 4; k++) a.ds[k] = uint8(k);
    }
    LatteParsedFetchShaderBufferGroup g{};
    g.attributeBufferIndex = 0;
    g.attribCount = (sint8)semantics.size();
    g.attrib = attrs;
    g.minOffset = 0;
    g.hasVtxIndexAccess = true;
    fs->bufferGroups.push_back(g);
    fs->attributeBufferMask = 1;
    return fs;
}

// slots: SQ_VTX_SEMANTIC_0.. as written; clear: SQ_VTX_SEMANTIC_CLEAR
std::vector<uint32_t> registers(const std::vector<uint32_t>& slots, uint32_t clear) {
    std::vector<uint32_t> regs(LATTE_MAX_REGISTER, 0);
    for (size_t i = 0; i < slots.size(); i++) regs[mmSQ_VTX_SEMANTIC_0 + i] = slots[i];
    regs[mmSQ_VTX_SEMANTIC_CLEAR] = clear;
    regs[Latte::REGADDR::PA_CL_CLIP_CNTL] = 1u << 19;  // DX clip space
    return regs;
}

std::string translate(std::vector<uint32_t> regs, LatteFetchShader* fs, bool relative = false, uint32_t src1 = 2) {
    auto code = program(relative, src1);
    LatteShader_UpdatePSInputs(regs.data());
    LatteDecompilerOptions options;
    LatteDecompilerOutput_t output{};
    LatteDecompiler_DecompileVertexShader(0x7E57, regs.data(), reinterpret_cast<uint8*>(code.data()),
                                          uint32(code.size() * 4), fs, options, &output);
    assert(output.shader && !output.shader->hasError && output.shader->strBuf_shaderSource);
    return output.shader->strBuf_shaderSource->c_str();
}

bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }
size_t count(const std::string& s, const char* what) {
    size_t n = 0;
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) n++;
    return n;
}
int checks = 0;
#define CHECK(x) do { assert(x); checks++; } while (0)
}  // namespace

int main() {
    const uint32_t two = 0xFFFFFFFFu << 2;  // GX2SetVertexShader of a shader with two semantics
    // ---- the lookup
    {
        auto r = registers({0, 1, 7, 9}, two);
        CHECK(LatteDecompiler_VertexInputSlot(r.data(), 0) == 0);
        CHECK(LatteDecompiler_VertexInputSlot(r.data(), 1) == 1);
        CHECK(LatteDecompiler_VertexInputSlot(r.data(), 7) == -1);  // only in a cleared slot
        CHECK(LatteDecompiler_VertexInputSlot(r.data(), 9) == -1);
        CHECK(LatteDecompiler_VertexInputSlot(r.data(), 5) == -1);  // nowhere
        auto all = registers({0, 1, 7, 9}, 0);  // no clear mask written: every slot, as before
        CHECK(LatteDecompiler_VertexInputSlot(all.data(), 7) == 2);
        CHECK(LatteDecompiler_VertexInputSlot(all.data(), 9) == 3);
        auto dup = registers({4, 4, 4}, 0xFFFFFFFFu << 3);  // the first slot holding it
        CHECK(LatteDecompiler_VertexInputSlot(dup.data(), 4) == 0);
        auto holes = registers({3, 5, 6}, 0xFFFFFFFFu & ~0x4u);  // only slot 2 kept
        CHECK(LatteDecompiler_VertexInputSlot(holes.data(), 3) == -1);
        CHECK(LatteDecompiler_VertexInputSlot(holes.data(), 6) == 2);
        auto full = registers(std::vector<uint32_t>(32, 0x20), 0xFFFFFFFFu);  // all cleared
        CHECK(LatteDecompiler_VertexInputSlot(full.data(), 0x20) == -1);
        std::vector<uint32_t> last(32, 0xFF);
        last[31] = 0x11;
        auto r31 = registers(last, 0x7FFFFFFFu);  // slot 31 kept
        CHECK(LatteDecompiler_VertexInputSlot(r31.data(), 0x11) == 31);
        auto whole = registers({0x17, 7}, two);  // the whole word compares
        CHECK(LatteDecompiler_VertexInputSlot(whole.data(), 7) == 1);
        CHECK(LatteDecompiler_VertexInputSlot(whole.data(), 0x17) == 0);
    }
    // ---- the GLSL: the same whatever the cleared slots hold
    LatteFetchShader* fs = fetch_shader({0, 1, 7});
    const std::string clean = translate(registers({0, 1, 0xFF, 0xFF}, two), fs);
    const std::string stale7 = translate(registers({0, 1, 7, 0xFF}, two), fs);
    const std::string stale0 = translate(registers({0, 1, 0, 7, 0x33}, two), fs);
    const std::string old7 = translate(registers({0, 1, 7, 0xFF}, 0), fs);  // no clear mask: the old reading
    if (getenv("YEXP_TEST_DUMP")) std::printf("%s\n----\n%s\n", clean.c_str(), old7.c_str());
    CHECK(has(clean, "attrDataSem0") && has(clean, "attrDataSem1") && has(clean, "attrDataSem7"));  // declared (fetch)
    CHECK(stale7 == clean);
    CHECK(stale0 == clean);
    CHECK(old7 != clean);  // R3 imported from attribute 7 when slot 2 counts
    CHECK(count(clean, "attrDecoder = attrDataSem") == 2 && count(old7, "attrDecoder = attrDataSem") == 3);
    // a program that reads R0 (the vertex id): attribute 7, in no slot, is imported nowhere
    const std::string r0 = translate(registers({0, 1, 7}, two), fs, false, 0);
    CHECK(count(r0, "attrDecoder = attrDataSem") == 1);  // R1 only (R2 is not read)
    // the inputs themselves still follow the table: swapped slots are another shader
    const std::string swapped = translate(registers({1, 0, 0xFF}, two), fs);
    CHECK(swapped != clean);
    // a table of three (7 a real input of R3) is another shader too, and the same as the old reading of it
    const std::string three = translate(registers({0, 1, 7}, 0xFFFFFFFFu << 3), fs);
    CHECK(three != clean);
    CHECK(three == old7);
    // a relative register read marks every input register used (the analyzer's own slot lookup)
    const std::string relClean = translate(registers({0, 1, 0xFF, 0xFF, 0xFF}, two), fs, true);
    const std::string relStale = translate(registers({0, 1, 0x33, 0x44, 7}, two), fs, true);
    const std::string relOld = translate(registers({0, 1, 0x33, 0x44, 7}, 0), fs, true);
    if (getenv("YEXP_TEST_DUMP")) std::printf("----\n%s\n----\n%s\n", relClean.c_str(), relOld.c_str());
    CHECK(relClean != clean);
    CHECK(relStale == relClean);
    CHECK(relOld != relClean);
    // ---- unfetched inputs (strict multiplication's trigger): the cleared slots are not inputs either
    {
        LatteFetchShader* only01 = fetch_shader({0, 1});
        auto r = registers({0, 1, 5, 7}, 0xFFFFFFFFu << 3);  // table 0, 1, 5: 5 has no attribute
        CHECK(LatteDecompiler_UnfetchedVertexInputs(r.data(), only01) == 0x4u);
        auto r2 = registers({0, 1, 5, 7}, two);  // table 0, 1: slot 2 holds a left-over 5
        CHECK(LatteDecompiler_UnfetchedVertexInputs(r2.data(), only01) == 0);
        auto r3 = registers({0, 1, 0xFF, 0xFF}, 0xFFFFFFFFu << 3);  // a 0xFF slot in the table: not an input
        CHECK(LatteDecompiler_UnfetchedVertexInputs(r3.data(), only01) == 0);
        auto r4 = registers({7, 1}, two);  // slots 0, 1 hold 7 and 1: both have an attribute
        CHECK(LatteDecompiler_UnfetchedVertexInputs(r4.data(), fs) == 0);
        auto r5 = registers({0, 9}, two);  // 9 has no attribute
        CHECK(LatteDecompiler_UnfetchedVertexInputs(r5.data(), fs) == 0x2u);
        auto r6 = registers({0, 1, 5}, 0);  // no clear mask written: nothing is known about the inputs
        CHECK(LatteDecompiler_UnfetchedVertexInputs(r6.data(), only01) == 0);
    }
    std::printf("yexp_vtx_slots_test: ok (%d checks)\n", checks);
    return 0;
}

// macyoshi-gs NWIIU_GS_EMU (gx2_gs_emu.h, latte_shader.h translate_gs_expand): the pure parts of the GS emulation
// on synthetic data. The kernel's results on a real GPU: gs_kernel_render_test.
#include "runtime/gx2_gs_emu.h"
#include "runtime/latte_shader.h"
#include "gs_test_programs.h"
#include "test_support.h"

#include <bit>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;
namespace g = nwii::runtime::gsemu;

void mode_word() {
    test::require(g::parse_mode(nullptr) == 0 && g::parse_mode("") == 0 && g::parse_mode("0") == 0, "off forms");
    test::require(g::parse_mode("1") == 1 && g::parse_mode("2") == 2 && g::parse_mode("yes") == 1, "on forms");
    g::set_mode_for_test(0);
    test::require(!g::enabled(), "override off");
    g::set_mode_for_test(2);
    test::require(g::enabled() && g::mode() == 2, "override main-queue mode");
    g::set_mode_for_test(-1);
}

void object_read() {
    std::map<uint32_t, uint32_t> mem;
    const uint32_t gs = 0x1000;
    for (uint32_t i = 0; i < g::kGsRegCount; ++i) mem[gs + 4 * i] = 0x100 + i;
    mem[gs + g::kGsShaderSize] = 0x200;
    mem[gs + g::kGsShaderPtr] = 0x8000;
    mem[gs + g::kGsCopySize] = 0;
    mem[gs + g::kGsCopyPtr] = 0;  // null: the GX2RBuffer
    mem[gs + g::kGsRBufferCopy + 4] = 4;
    mem[gs + g::kGsRBufferCopy + 8] = 0x30;
    mem[gs + g::kGsRBufferCopy + 0xC] = 0x9000;
    mem[gs + g::kGsRingItemsize] = 0x18000 | 64;  // high bits ignored
    mem[gs + g::kGsUseStreamout] = 1;
    const auto o = g::read_object(gs, [&](uint32_t a) { return mem.count(a) ? mem[a] : 0u; });
    test::require(o.regs[0] == 0x100 && o.regs[18] == 0x112, "19 register words");
    test::require(o.program == 0x8000 && o.program_size == 0x200, "GS program pointer");
    test::require(o.copy == 0x9000 && o.copy_size == 0xC0, "copy program from the GX2RBuffer");
    test::require(o.ring_itemsize == 64 && o.streamout, "ring item size (low 15 bits), stream-out flag");
}

void info_and_topology() {
    g::Object o;
    o.regs[1] = 2;
    o.regs[5] = 8;
    o.ring_itemsize = 64;
    const auto i = g::info_of(o);
    test::require(i && i->out_prim == 2 && i->vert_dwords == 8 && i->max_verts == 8, "info: 64 / 8 = 8 vertices");
    o.regs[5] = 0;
    std::string why;
    test::require(!g::info_of(o, &why) && !why.empty(), "vertex size 0 refused");
    o.regs[5] = 128;
    test::require(!g::info_of(o, &why), "zero vertices refused");
    test::require(g::index_slots(2, 4) == 6 && g::index_slots(2, 3) == 3 && g::index_slots(2, 2) == 0,
                  "strip -> list slots");
    test::require(g::index_slots(0, 8) == 0 && g::index_slots(1, 8) == 0, "points / line strips not emulated");
    test::require(g::prim_vertices(1) == 1 && g::prim_vertices(2) == 2 && g::prim_vertices(4) == 3 &&
                      g::prim_vertices(6) == 3 && g::prim_vertices(5) == 0,
                  "vertices per primitive");
    test::require(g::prim_count(4, 7) == 2 && g::prim_count(6, 5) == 3 && g::prim_count(6, 2) == 0 &&
                      g::prim_count(3, 4) == 3 && g::prim_count(1, 9) == 9,
                  "primitive counts");
    std::array<uint32_t, 3> ids;
    g::prim_vertex_ids(6, 0, ids);
    test::require(ids == std::array<uint32_t, 3>{0, 1, 2}, "strip: even triangle");
    g::prim_vertex_ids(6, 1, ids);
    test::require(ids == std::array<uint32_t, 3>{2, 1, 3}, "strip: odd triangle swaps its first two");
    g::prim_vertex_ids(4, 2, ids);
    test::require(ids == std::array<uint32_t, 3>{6, 7, 8}, "list");
    g::prim_vertex_ids(2, 1, ids);
    test::require(ids[0] == 2 && ids[1] == 3, "lines");
    g::prim_vertex_ids(3, 1, ids);
    test::require(ids[0] == 1 && ids[1] == 2, "line strip");
}

void copy_parse() {
    std::string why;
    const auto p = g::parse_copy(gstest::copy_program(), &why);
    test::require(p.has_value(), "copy shader parses: " + why);
    test::require(*p == std::vector<g::CopyParam>{{0, 1, 60}, {16, 2, 0}}, "POS0 <- ring 0, PARAM0 <- ring 16");
    test::require(g::position_offset(*p) == 0u, "position offset");
    test::require(!g::parse_copy(gstest::copy_program(true), &why) && why.find("swizzled") != std::string::npos,
                  "swizzled export refused");
    test::require(!g::parse_copy(gstest::copy_program(false, 0xA0), &why), "fetch from another buffer refused");
    auto unfetched = gstest::copy_program();
    gstest::put(unfetched, 8, 60u | 1u << 13 | 7u << 15);  // POS0 from R7, never fetched
    test::require(!g::parse_copy(unfetched, &why) && why.find("never fetched") != std::string::npos,
                  "export of an unfetched register refused");
    auto alu = gstest::copy_program();
    gstest::put(alu, 12, 8u << 26 | gstest::kBarrier);
    test::require(!g::parse_copy(alu, &why), "ALU clause refused");
    std::vector<uint8_t> no_end(16, 0);
    test::require(!g::parse_copy(no_end, &why), "no END_OF_PROGRAM refused");
    // burst export: R2..R4 -> PARAM 3..5, each from its own fetch
    std::vector<uint8_t> b;
    gstest::cf(b, 0, 4, gstest::cf_clause(2, 3));
    gstest::cf(b, 1, 3u | 2u << 13 | 2u << 15, gstest::kSelXyzw | 2u << 17 | 1u << 21 | 0x28u << 23 | gstest::kBarrier);
    for (uint32_t i = 0; i < 3; ++i) {
        gstest::put(b, 32 + 16 * i, 0x9Fu << 8);
        gstest::put(b, 36 + 16 * i, (2 + i) | gstest::kSelXyzw << 9);
        gstest::put(b, 40 + 16 * i, 48 + 16 * i);
        gstest::put(b, 44 + 16 * i, 0);
    }
    const auto burst = g::parse_copy(b, &why);
    test::require(burst && *burst == std::vector<g::CopyParam>{{48, 2, 3}, {64, 2, 4}, {80, 2, 5}},
                  "burst export: one param per register");
    test::require(!g::position_offset(*burst), "no position");
}

void passthrough_translates() {
    std::string why;
    const auto params = *g::parse_copy(gstest::copy_program(), &why);
    g::Object o;
    o.regs[3] = 0x11;
    o.regs[4] = 0x22;
    o.regs[6] = 0x33;
    o.regs[7] = 1;
    o.regs[8] = 0x44;
    const auto pass = g::make_passthrough(params, o, &why);
    test::require(pass.has_value(), "pass-through built");
    test::require(pass->vs_regs.size() == 52 && pass->vs_regs[0] == 0x22 && pass->vs_regs[2] == 0x33 &&
                      pass->vs_regs[3] == 1 && pass->vs_regs[4] == 0x44 && pass->vs_regs[14] == 0x11 &&
                      pass->vs_regs[16] == 2 && pass->vs_regs[17] == 0 && pass->vs_regs[18] == 1,
                  "pass-through registers: the copy shader's SPI words, semantics 0..n-1");
    const auto inputs = latte_vertex_inputs(pass->fs, pass->vs_regs);
    test::require(inputs.size() == 2 && inputs[0].semantic == 0 && inputs[0].offset == 0 &&
                      inputs[1].semantic == 1 && inputs[1].offset == 16 && inputs[0].data_format == 35 &&
                      inputs[0].buffer == 0 && inputs[0].endian == 0 &&
                      inputs[1].dst_sel == std::array<uint32_t, 4>{0, 1, 2, 3},
                  "fetch shader: float4 per param at its ring offset");
    // with a trivial pixel shader (exports PARAM0 colour): compiles to SPIR-V through the normal translator
    std::vector<uint8_t> ps;
    gstest::cf(ps, 0, 0u | 0u << 13 | 0u << 15, gstest::kSelXyzw | 1u << 21 | 0x28u << 23 | gstest::kBarrier);
    const std::array<uint32_t, 1> no_regs{};
    const auto t = translate_latte(LatteShaderInput{pass->vs_regs, pass->vs, no_regs, ps, pass->fs});
    test::require(!t.vertex_spirv.empty() && t.vertex_spirv.front() == 0x07230203u, "pass-through VS compiles");
    test::require(t.vertex_inputs.size() == 2, "two vertex inputs");
    test::require(t.vertex_glsl.find("gl_Position") != std::string::npos, "position exported");
    std::vector<g::CopyParam> none;
    test::require(!g::make_passthrough(none, o, &why), "no params refused");
}

void streams_split() {
    // 2 slots of 8 dwords; params at 0 and 16 bytes
    std::vector<uint32_t> rec(16);
    for (uint32_t i = 0; i < 16; ++i) rec[i] = 100 + i;
    const std::vector<g::CopyParam> params{{0, 1, 60}, {16, 2, 0}};
    std::vector<std::vector<uint8_t>> out;
    g::split_streams(rec, 8, 2, params, out);
    test::require(out.size() == 2 && out[0].size() == 32 && out[1].size() == 32, "two float4 streams of 2 vertices");
    uint32_t w;
    std::memcpy(&w, out[0].data() + 16, 4);
    test::require(w == 108, "stream 0, vertex 1, x = record 1 dword 0");
    std::memcpy(&w, out[1].data() + 12, 4);
    test::require(w == 107, "stream 1, vertex 0, w = record 0 dword 7");
    g::split_streams(rec, 8, 3, params, out);  // past the records: zero
    std::memcpy(&w, out[1].data() + 32, 4);
    test::require(w == 0, "slots past the records read 0");
}

// macyoshi-gsbatch: the GPU split (gather dispatches) must give split_streams' planes word for word, writing every
// word of every plane (the planes buffer is reused, so a word left alone would be stale data).
void plane_copies_match_split() {
    test::require(!g::parse_gpu_batch(nullptr) && !g::parse_gpu_batch("") && !g::parse_gpu_batch("0") &&
                      !g::parse_gpu_batch("2") && !g::parse_gpu_batch("10"),
                  "gpu batch word: off forms");
    test::require(g::parse_gpu_batch("1"), "gpu batch word: on");
    g::set_gpu_batch_for_test(1);
    test::require(g::gpu_batch(), "gpu batch override on");
    g::set_gpu_batch_for_test(0);
    test::require(!g::gpu_batch(), "gpu batch override off");
    g::set_gpu_batch_for_test(-1);
    uint32_t seed = 12345;
    const auto rnd = [&seed](uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; };
    for (int round = 0; round < 400; ++round) {
        const uint32_t vert_dwords = 4 + rnd(29);
        const uint32_t slots = 1 + rnd(40);
        const uint32_t n = 1 + rnd(9);
        std::vector<g::CopyParam> params;
        for (uint32_t i = 0; i < n; ++i) {
            // mostly in the record, some ending past it, some wholly past it, some unaligned
            uint32_t off = rnd(4) == 0 ? rnd(vert_dwords * 4 + 24) : 4 * rnd(vert_dwords);
            params.push_back({off, 2, i});
        }
        std::vector<uint32_t> rec(size_t{slots} * vert_dwords);
        for (auto& w : rec) w = 0x10000u + rnd(0xFFFFu);
        std::vector<std::vector<uint8_t>> cpu;
        g::split_streams(rec, vert_dwords, slots, params, cpu);
        const auto copies = g::plane_copies(vert_dwords, slots, params);
        std::vector<uint32_t> gpu(g::plane_bytes(slots, params.size()) / 4, 0xDEADBEEFu);
        g::apply_plane_copies(rec, copies, gpu);
        for (uint32_t i = 0; i < n; ++i) {
            const uint8_t* plane = reinterpret_cast<const uint8_t*>(gpu.data() + size_t{i} * slots * 4);
            test::require(cpu[i].size() == size_t{slots} * 16 && std::memcmp(plane, cpu[i].data(), cpu[i].size()) == 0,
                          "round " + std::to_string(round) + " param " + std::to_string(i) + ": GPU split == split_streams");
        }
        // reads never leave the record of their slot
        for (const auto& c : copies) {
            if (c.valid == 0) continue;
            test::require(c.comps >= 1 && c.src_dword + c.comps <= vert_dwords && c.stride_dw == vert_dwords,
                          "copy reads inside the record");
            test::require(c.count == slots && c.valid == slots && c.dst_stride_dw == 4, "one float4 per slot");
        }
    }
    // the common case is one dispatch per param
    const std::vector<g::CopyParam> yarn{{0, 1, 60}, {16, 2, 0}, {32, 2, 1}, {48, 2, 2}};
    test::require(g::plane_copies(28, 70, yarn).size() == 4, "in-record params: one copy each");
    test::require(g::plane_copies(28, 70, std::vector<g::CopyParam>{{96, 2, 0}}).size() == 1,
                  "a param ending exactly at the record end: one copy");
    test::require(g::plane_copies(28, 70, std::vector<g::CopyParam>{{104, 2, 0}}).size() == 4,
                  "a param ending past the record: per component");
}

void uniform_rename() {
    const std::string in = "R[1].x = b[0].x + c[3].y + fb0[2].z + gfb0[1].x + execStack[0] + ab[1] + b[2];";
    const std::string out = latte_gs_uniform_rename_for_test(in);
    test::require(out == "R[1].x = gb[0].x + gc[3].y + gfb0[2].z + gfb0[1].x + execStack[0] + ab[1] + gb[2];", out);
}

void kernel_text() {
    const auto es = gstest::es_program();
    const auto regs = gstest::es_regs();
    const auto inputs = gstest::es_inputs();
    const LatteGsShape shape{3, 2, 8, 8, 0};
    const auto k = translate_gs_expand(es, regs, inputs, gstest::gs_program(), shape, true);
    test::require(!k.spirv.empty() && k.spirv.front() == 0x07230203u, "GS kernel compiles:\n" + k.glsl);
    test::require(k.es_uniform_blocks.size() == 1 && k.es_uniform_blocks[0].block == 1, "ES reads block 1");
    test::require(k.gs_uniform_blocks.size() == 1 && k.gs_uniform_blocks[0].block == 2, "GS reads block 2");
    test::require(k.max_verts == 4 && k.index_slots == 6 && k.es_vec4 == 2 && k.vert_dwords == 8,
                  "loop-free GS: 4 emits = 4 vertices, 2 triangles");
    const size_t gs_fn = k.glsl.find("void gs_run()");
    const size_t es_fn = k.glsl.find("void es_run(");
    test::require(gs_fn != std::string::npos && es_fn != std::string::npos, "both bodies");
    const std::string es_body = k.glsl.substr(es_fn, gs_fn - es_fn);
    const std::string gs_body = k.glsl.substr(gs_fn);
    test::require(es_body.find("b[0]") != std::string::npos && es_body.find("gb[") == std::string::npos,
                  "ES body reads the ES image");
    test::require(gs_body.find("gb[0]") != std::string::npos && gs_body.find(" b[") == std::string::npos,
                  "GS body reads the GS image");
    test::require(gs_body.find("gs_emit()") != std::string::npos && gs_body.find("esRing[") != std::string::npos,
                  "GS emits and reads the ring");
    // a cut: emits 2, cut, emits 2
    const auto cut = translate_gs_expand(es, regs, inputs, gstest::gs_program(2), shape, true);
    test::require(cut.glsl.find("gsStrip = 0u") != std::string::npos && !cut.spirv.empty(), "CUT_VERTEX resets");
    // refusals
    bool threw = false;
    try {
        translate_gs_expand(es, regs, inputs, gstest::gs_program(), LatteGsShape{3, 0, 8, 8, 0}, false);
    } catch (const std::exception&) {
        threw = true;
    }
    test::require(threw, "point output refused");
    threw = false;
    try {
        auto no_emit = gstest::gs_program();
        for (size_t i = 0; i + 8 <= 15 * 8; i += 8) {  // turn every EMIT into a NOP (the last keeps its eop)
            uint32_t w1 = no_emit[i + 4] | no_emit[i + 5] << 8 | no_emit[i + 6] << 16 | uint32_t(no_emit[i + 7]) << 24;
            if (((w1 >> 23) & 0x7Fu) == 0x15u) gstest::put(no_emit, i + 4, w1 & ~(0x7Fu << 23));
        }
        translate_gs_expand(es, regs, inputs, no_emit, shape, false);
    } catch (const std::exception&) {
        threw = true;
    }
    test::require(threw, "GS without EMIT_VERTEX refused");
    threw = false;
    try {
        auto bad = gstest::es_program();
        gstest::put(bad, 8, gstest::ring_w0(0, 1, 2));  // indexed ring write form
        translate_gs_expand(bad, regs, inputs, gstest::gs_program(), shape, false);
    } catch (const std::exception&) {
        threw = true;
    }
    test::require(threw, "unsupported MEM_RING form refused");
    threw = false;
    try {
        auto bad = gstest::es_program();
        gstest::put(bad, 8, gstest::ring_w0(0, 1, 1));  // an indexed write in the export shader
        translate_gs_expand(bad, regs, inputs, gstest::gs_program(), shape, false);
    } catch (const std::exception&) {
        threw = true;
    }
    test::require(threw, "indexed MEM_RING write in the ES refused");
    {  // gsfur: a loop that emits with indexed ring writes + the KILLGE_UINT ring guard
        const auto has = [](const std::string& t, const char* w) { return t.find(w) != std::string::npos; };
        const auto loop = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(0, 2, 10), shape, true);
        test::require(loop.ring_addressed && !loop.spirv.empty(), "indexed write: ring-addressed kernel compiles");
        test::require(loop.max_verts == 8 && loop.index_slots == 18, "a loop keeps the register's vertex count");
        test::require(has(loop.glsl, "int ringEl = 0 + floatBitsToInt(R[6].x);") &&
                          has(loop.glsl, "int ringEl = 1 + floatBitsToInt(R[6].x);"),
                      "element = array base / 4 + the index register's x");
        test::require(has(loop.glsl, "if (ringEl >= 0 && ringEl < int(MAX_VERTS * VERT_DWORDS / 4u))"),
                      "writes outside the ring item are dropped");
        test::require(has(loop.glsl, "soOut[gsRingBase + uint(ringEl) * 4u + 3u] = floatBitsToUint(R[1].w);") &&
                          has(loop.glsl, "soOut[gsRingBase + uint(ringEl) * 4u + 0u] = floatBitsToUint(R[5].x);") &&
                          !has(loop.glsl, "+ 1u] = floatBitsToUint(R[5].y);"),
                      "component mask kept, records written in place");
        test::require(has(loop.glsl, "gsRingBase = so.z + gid * MAX_VERTS * VERT_DWORDS;") &&
                          has(loop.glsl, "soOut[gsRingBase + i] = 0u;"),
                      "the invocation's ring item is located and cleared");
        test::require(!has(loop.glsl, "soOut[rb + i] = gsV[i]"), "EMIT_VERTEX does not copy a built vertex");
        test::require(has(loop.glsl, "if (floatBitsToUint(R[6].x) >= floatBitsToUint(") && has(loop.glsl, ") return;") &&
                          !has(loop.glsl, "discard"),
                      "KILLGE_UINT ends the GS invocation");
        {  // a burst: R1, R2 to consecutive elements, both through the index
            auto burst = gstest::gs_loop_program(0, 2, 10);
            gstest::put(burst, 4 * 8 + 4, gstest::ring_w1(0x5, 1));
            const auto kb = translate_gs_expand(es, regs, inputs, burst, shape, true);
            test::require(has(kb.glsl, "int ringEl = 0 + floatBitsToInt(R[6].x);") &&
                              has(kb.glsl, "soOut[gsRingBase + uint(ringEl) * 4u + 2u] = floatBitsToUint(R[1].z);") &&
                              has(kb.glsl, "soOut[gsRingBase + uint(ringEl) * 4u + 2u] = floatBitsToUint(R[2].z);") &&
                              !has(kb.glsl, "floatBitsToUint(R[2].y)") && !has(kb.glsl, "floatBitsToUint(R[1].w)"),
                          "burst: consecutive registers, the mask on each");
            const size_t second = kb.glsl.find("floatBitsToUint(R[2].x)");
            const size_t el1 = kb.glsl.rfind("int ringEl = 1 + floatBitsToInt(R[6].x);", second);
            const size_t el0 = kb.glsl.rfind("int ringEl = 0 + floatBitsToInt(R[6].x);", second);
            test::require(second != std::string::npos && el1 != std::string::npos && el0 != std::string::npos && el1 > el0,
                          "burst: the second register lands one element on");
        }
        // plain programs keep the built-vertex form
        test::require(has(loop.glsl, "  if (execActive) { int ringEl = 0 + floatBitsToInt(R[6].x);") &&
                          !has(loop.glsl, "if (true) { int ringEl"),
                      "ring writes obey the exec mask");
        test::require(has(loop.glsl, "uint gsRingBase = 0u;"), "ring base declared");
        test::require(!k.ring_addressed && has(k.glsl, "soOut[rb + i] = gsV[i]") && !has(k.glsl, "ringEl") &&
                          !has(k.glsl, "gsRingBase") &&
                          has(k.glsl, "uint gsOut = 0u, gsStrip = 0u, gsTri = 0u, gsPrim = 0u;\nvoid es_run("),
                      "no indexed write: unchanged kernel form");
        // acknowledge forms: type 3 = indexed, type 2 = plain (absolute element)
        const auto ack = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(0, 2, 10, 3), shape, false);
        test::require(ack.ring_addressed && has(ack.glsl, "int ringEl = 0 + floatBitsToInt(R[6].x);"), "type 3");
        const auto plain = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(0, 2, 10, 2), shape, false);
        test::require(!plain.ring_addressed && has(plain.glsl, "gsV[4u] = floatBitsToUint(R[5].x)"), "type 2");
        // the reference form reads an indexed write as a plain one
        LatteGsShape ref = shape;
        ref.ring_index_ignored = true;
        const auto r = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(0, 2, 10), ref, true);
        test::require(!r.ring_addressed && has(r.glsl, "gsV[4u] = floatBitsToUint(R[5].x)") && !r.spirv.empty(),
                      "reference form: index ignored");
        // a KILL in the export shader is still refused
        threw = false;
        try {
            auto bad = gstest::es_program();
            gstest::alu_op2(bad, 16, 0x41, 1, 0, 1, 1, 0, 0, false);
            translate_gs_expand(bad, regs, inputs, gstest::gs_program(), shape, false);
        } catch (const std::exception&) {
            threw = true;
        }
        test::require(threw, "KILL in the export shader refused");
    }
    threw = false;
    try {
        translate_gs_expand(es, regs, inputs, gstest::gs_program(), LatteGsShape{3, 2, 8, 8, 6}, false);
    } catch (const std::exception&) {
        threw = true;
    }
    test::require(threw, "position past the record refused");
}

void ring_off_is_unchanged() {
    // outside GS emulation a MEM_RING write keeps its old (export) handling: no ring code in the text
    const auto so = translate_streamout_compute(gstest::es_program(), gstest::es_regs(), gstest::es_inputs(), false);
    test::require(so.glsl.find("esRing") == std::string::npos && so.glsl.find("gsV[") == std::string::npos,
                  "no ring code without ring mode");
    std::vector<uint8_t> ps;
    gstest::cf(ps, 0, 0u | 0u << 13 | 0u << 15, gstest::kSelXyzw | 1u << 21 | 0x28u << 23 | gstest::kBarrier);
    const std::array<uint32_t, 1> no_regs{};
    bool threw = false;
    try {  // a GS-only CF (EMIT_VERTEX) in a plain vertex shader is still refused
        std::vector<uint8_t> vs;
        gstest::cf(vs, 0, 0, gstest::emit_w1(true));
        std::vector<uint8_t> fs(16, 0);  // attribute-less fetch shader: a lone RETURN
        gstest::put(fs, 4, 0x14u << 23 | gstest::kBarrier);
        translate_latte(LatteShaderInput{gstest::es_regs(), vs, no_regs, ps, fs});
    } catch (const std::exception&) {
        threw = true;
    }
    test::require(threw, "EMIT_VERTEX outside GS emulation refused");
}
}  // namespace

int main() {
    mode_word();
    object_read();
    info_and_topology();
    copy_parse();
    passthrough_translates();
    streams_split();
    plane_copies_match_split();
    uniform_rename();
    kernel_text();
    ring_off_is_unchanged();
    std::puts("gx2_gs_emu_test passed");
    return 0;
}

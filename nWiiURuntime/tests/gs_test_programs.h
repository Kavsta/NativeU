// macyoshi-gs: synthetic Latte programs for the GS emulation tests (gx2_gs_emu_test, gs_kernel_render_test).
// Hand-assembled microcode (R700 ISA), no game data.
#pragma once
#include "runtime/latte_shader.h"

#include <cstdint>
#include <vector>

namespace gstest {

inline void put(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    if (b.size() < at + 4) b.resize(at + 4, 0);
    for (int i = 0; i < 4; ++i) b[at + i] = static_cast<uint8_t>(v >> (8 * i));
}
inline constexpr uint32_t kBarrier = 0x80000000u;
inline constexpr uint32_t kSelXyzw = 0u | 1u << 3 | 2u << 6 | 3u << 9;

// CF words
inline void cf(std::vector<uint8_t>& b, uint32_t index, uint32_t w0, uint32_t w1) {
    put(b, index * 8, w0);
    put(b, index * 8 + 4, w1);
}
inline uint32_t cf_clause(uint32_t op, uint32_t count, bool eop = false) {
    return op << 23 | ((count - 1) & 7u) << 10 | (eop ? 1u << 21 : 0u) | kBarrier;
}
// ALU clause: kcache bank 0 = `block`, line 0; one instruction
inline uint32_t cf_alu_w0(uint32_t address, uint32_t block) { return address | block << 22; }
inline uint32_t cf_alu_w1(uint32_t count) { return 8u << 26 | (count - 1) << 18 | kBarrier; }
// MEM_RING write (CF 0x26): array base (dwords), source gpr, mask, burst
inline uint32_t ring_w0(uint32_t base, uint32_t gpr, uint32_t type = 0, uint32_t elem = 3) {
    return base | type << 13 | gpr << 15 | elem << 30;
}
inline uint32_t ring_w1(uint32_t mask, uint32_t burst = 0, bool eop = false) {
    return mask << 12 | burst << 17 | (eop ? 1u << 21 : 0u) | 0x26u << 23 | kBarrier;
}
inline uint32_t emit_w1(bool eop, uint32_t op = 0x15) { return op << 23 | (eop ? 1u << 21 : 0u) | kBarrier; }
// ALU MOV dst.chan = src (sel, chan), last in its group
inline void alu_mov(std::vector<uint8_t>& b, size_t at, uint32_t src_sel, uint32_t src_chan, uint32_t dst,
                    uint32_t dst_chan) {
    put(b, at, src_sel | src_chan << 10 | 1u << 31);
    put(b, at + 4, 0x19u << 7 | 1u << 4 | dst << 21 | dst_chan << 29);
}
// VFETCH from the ES->GS ring: dst = ring[R0.<src_chan> + offset]
inline void ring_fetch(std::vector<uint8_t>& b, size_t at, uint32_t dst, uint32_t src_chan, uint32_t offset) {
    put(b, at, 0x9Fu << 8 | 0u << 16 | src_chan << 24);
    put(b, at + 4, dst | kSelXyzw << 9 | 35u << 22);
    put(b, at + 8, offset);
    put(b, at + 12, 0);
}

// ES: R1.w = kcache(block 1)[0].x, then MEM_RING R1, R2 -> ring vec4 0, 1 (two vec4 per vertex).
inline std::vector<uint8_t> es_program() {
    std::vector<uint8_t> b;
    cf(b, 0, cf_alu_w0(2, 1), cf_alu_w1(1));
    cf(b, 1, ring_w0(0, 1), ring_w1(0xF, 1, true));  // burst 1: R1 -> vec4 0, R2 (= 0) -> vec4 1
    alu_mov(b, 16, 128, 0, 1, 3);
    return b;
}
inline std::vector<uint32_t> es_regs() {
    std::vector<uint32_t> r(52, 0);
    r[16] = 1;  // one semantic: id 0 -> R1
    r[17] = 0;
    return r;
}
inline std::vector<nwii::runtime::LatteVertexInput> es_inputs() {
    nwii::runtime::LatteVertexInput in{};
    in.semantic = 0;
    in.buffer = 0;
    in.offset = 0;
    in.data_format = 35;  // 32_32_32_32_FLOAT
    in.dst_sel = {0, 1, 2, 3};
    return {in};
}

// GS (vertex record = 8 dwords: position 0-3, extra 4-7): R1..R3 = the three ES vertices, R5.x = kcache(block 2)[0].x;
// emits v0, v1, v2, v0 (a 4-vertex strip = 2 triangles), each with dword 4 = R5.x.
// `cut_after` > 0: CUT_VERTEX after that many emits (a strip restart).
// `emit_cut` = that emit is an EMIT_CUT_VERTEX (0x16) instead of EMIT + CUT_VERTEX.
inline std::vector<uint8_t> gs_program(uint32_t cut_after = 0, bool emit_cut = false) {
    std::vector<uint8_t> b;
    uint32_t n = 0;
    std::vector<std::pair<uint32_t, uint32_t>> cfs;
    cfs.push_back({28, cf_clause(2, 3)});  // VTX clause at byte 224 (8-byte unit 28), 3 fetches (patched below)
    cfs.push_back({cf_alu_w0(0, 2), cf_alu_w1(1)});  // ALU address patched below
    const uint32_t src[4] = {1, 2, 3, 1};
    for (uint32_t v = 0; v < 4; ++v) {
        cfs.push_back({ring_w0(0, src[v]), ring_w1(0xF)});
        cfs.push_back({ring_w0(4, 5), ring_w1(0x1)});
        ++n;
        const bool cut_here = cut_after != 0 && n == cut_after;
        cfs.push_back({0, emit_w1(v == 3, cut_here && emit_cut ? 0x16 : 0x15)});
        if (cut_here && !emit_cut) cfs.push_back({0, emit_w1(false, 0x17)});
    }
    const uint32_t alu_at = static_cast<uint32_t>(cfs.size());  // 8-byte units right after the CFs
    cfs[1].first = cf_alu_w0(alu_at, 2);
    const uint32_t vtx_at = (alu_at + 1 + 1) & ~1u;  // 16-byte aligned
    cfs[0].first = vtx_at;
    for (uint32_t i = 0; i < cfs.size(); ++i) cf(b, i, cfs[i].first, cfs[i].second);
    alu_mov(b, size_t{alu_at} * 8, 128, 0, 5, 0);
    ring_fetch(b, size_t{vtx_at} * 8 + 0, 1, 0, 0);   // R1 = vertex 0 (R0.x)
    ring_fetch(b, size_t{vtx_at} * 8 + 16, 2, 1, 0);  // R2 = vertex 1 (R0.y)
    ring_fetch(b, size_t{vtx_at} * 8 + 32, 3, 3, 0);  // R3 = vertex 2 (R0.w)
    return b;
}

// ---- gsfur: a GS that emits in a loop with indexed MEM_RING writes (the form the GX2 compiler gives a loop:
// the index register holds the ring address in vec4 elements, KILLGE_UINT guards the ring's end).
// ALU op2 instruction: dst.chan = op(src0, src1); `last` ends the group, `write` = write mask.
inline void alu_op2(std::vector<uint8_t>& b, size_t at, uint32_t op, uint32_t src0_sel, uint32_t src0_chan,
                    uint32_t src1_sel, uint32_t src1_chan, uint32_t dst, uint32_t dst_chan, bool write = true) {
    put(b, at, src0_sel | src0_chan << 10 | src1_sel << 13 | src1_chan << 23 | 1u << 31);
    put(b, at + 4, op << 7 | (write ? 1u << 4 : 0u) | dst << 21 | dst_chan << 29);
}
inline uint32_t ring_ind_w0(uint32_t base, uint32_t gpr, uint32_t index_gpr, uint32_t type = 1) {
    return base | type << 13 | gpr << 15 | index_gpr << 23 | 3u << 30;
}
// Vertex record = 8 dwords (2 vec4). R1 = ES vertex 0, R5.x = kcache(block 2)[0].x, R6.x = `start` (the ring
// index, an integer). Each loop pass: KILLGE_UINT(R6.x, kill_at) ends the invocation; element 0 + R6.x = R1,
// element 1 + R6.x (x only) = R5; EMIT_VERTEX; R6.x += step (integer), R1.x += 1.0.
// So pass j writes the vertex at element start + j * step with x = vertex0.x + j.
inline std::vector<uint8_t> gs_loop_program(int32_t start, int32_t step, uint32_t kill_at, uint32_t write_type = 1) {
    std::vector<uint8_t> b;
    cf(b, 0, 20, cf_clause(2, 3));                       // VTX clause at unit 20: R1..R3 = the ES vertices
    cf(b, 1, cf_alu_w0(10, 2), cf_alu_w1(3));            // init
    cf(b, 2, 9, 0x07u << 23 | kBarrier);                 // LOOP_START_NO_AL
    cf(b, 3, cf_alu_w0(13, 0), cf_alu_w1(2));            // the ring guard
    cf(b, 4, ring_ind_w0(0, 1, 6, write_type), ring_w1(0xF));
    cf(b, 5, ring_ind_w0(4, 5, 6, write_type), ring_w1(0x1));
    cf(b, 6, 0, emit_w1(false));
    cf(b, 7, cf_alu_w0(15, 0), cf_alu_w1(4));            // advance
    cf(b, 8, 3, 0x05u << 23 | kBarrier);                 // LOOP_END
    cf(b, 9, 0, 1u << 21 | kBarrier);                    // NOP, end of program
    alu_mov(b, 10 * 8, 128, 0, 5, 0);                    // R5.x = kcache[0].x
    alu_mov(b, 11 * 8, 253, 0, 6, 0);                    // R6.x = literal 0
    put(b, 12 * 8, static_cast<uint32_t>(start));
    put(b, 12 * 8 + 4, 0);
    alu_op2(b, 13 * 8, 0x41, 6, 0, 253, 0, 0, 0, false);  // KILLGE_UINT R6.x, literal
    put(b, 14 * 8, kill_at);
    put(b, 14 * 8 + 4, 0);
    alu_op2(b, 15 * 8, 0x34, 6, 0, 253, 0, 6, 0);        // ADD_INT R6.x += literal
    put(b, 16 * 8, static_cast<uint32_t>(step));
    put(b, 16 * 8 + 4, 0);
    alu_op2(b, 17 * 8, 0x00, 1, 0, 253, 0, 1, 0);        // ADD R1.x += 1.0
    put(b, 18 * 8, 0x3F800000u);
    put(b, 18 * 8 + 4, 0);
    put(b, 19 * 8, 0);
    put(b, 19 * 8 + 4, 0);
    ring_fetch(b, 20 * 8 + 0, 1, 0, 0);
    ring_fetch(b, 20 * 8 + 16, 2, 1, 0);
    ring_fetch(b, 20 * 8 + 32, 3, 3, 0);
    return b;
}

// Copy shader: R1 = ring[16] (dwords 4-7 of the record), R2 = ring[0]; EXPORT POS0 from R2, EXPORT_DONE PARAM0
// from R1 (end of program). Mirrors the game form (a VTX clause, then POS + PARAM exports).
inline std::vector<uint8_t> copy_program(bool swizzled_export = false, uint32_t buffer = 0x9F) {
    std::vector<uint8_t> b;
    cf(b, 0, 4, cf_clause(2, 2));  // VTX clause at byte 32
    const uint32_t sel = swizzled_export ? (1u | 0u << 3 | 2u << 6 | 3u << 9) : kSelXyzw;
    cf(b, 1, 60u | 1u << 13 | 2u << 15, sel | 0x27u << 23 | kBarrier);                // EXPORT POS0 <- R2
    cf(b, 2, 0u | 2u << 13 | 1u << 15, kSelXyzw | 1u << 21 | 0x28u << 23 | kBarrier);  // EXPORT_DONE PARAM0 <- R1
    const auto fetch = [&](size_t at, uint32_t dst, uint32_t offset) {
        put(b, at, buffer << 8);
        put(b, at + 4, dst | kSelXyzw << 9 | 35u << 22);
        put(b, at + 8, offset);
        put(b, at + 12, 0);
    };
    fetch(32, 1, 16);
    fetch(48, 2, 0);
    return b;
}

}  // namespace gstest

// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) GX2 calls Yoshi's Woolly World makes that neither Wind Waker nor Blacklist did: stream-out buffers and
// contexts, raw PM4 display lists (copy, patch, call), clear values, cull-only control, the default state, surface
// queries, and the setters this renderer has nothing for. Calls answered without their work count in
// yexp_gx2_counts.h. Layouts and register sequences follow Cemu's GX2 (GX2_Streamout.cpp, GX2_Command.cpp,
// GX2_State.cpp); the code is ours.
#include "yexp/yexp_so_cpu.h"  // (swhd-base) yexp_so_cpu_draw / yexp_so_cpu_on
#include "yexp/yexp_rect.h"    // (swhd-base) yexp_rect_on
#include "gx2_cmd.h"
#include "gx2_regs.h"
#include "gx2_surface_calc.h"
#include "runtime.h"
#include "yexp_gx2_counts.h"
#include "yexp_pm4.h"
#include "yexp/yexp_debug.h"  // yexpdebug::on

#include <vector>

using namespace Latte;
using gx2::set_reg;

namespace {
float fa(Cpu* c, int i) { return (float)c->f[1 + i].ps0; }  // i-th float argument
uint32 fbits(float f) { uint32 u; memcpy(&u, &f, 4); return u; }

// ---------------------------------------------------------------- raw PM4 lists
// Command lists of our own encoding (gx2_cmd.h) are native-endian words whose first byte is an op below OP_COUNT.
// A PM4 list is big-endian: read natively its first word has the type-3 header's opcode or the type-2 filler's 0x80
// in the low byte, both above any op, and its byte-swapped top bits say type 2 or 3.
bool is_pm4(uint32 list, uint32 size) {
    if (!list || size < 4) return false;
    uint32 w;
    memcpy(&w, mem::ptr(list), 4);
    return (w & 0xFF) >= gx2::OP_COUNT && (__builtin_bswap32(w) >> 30) >= 2;
}

// (swhd-base gx2vis) YEXP_PM4_DUMP=1: the first packets that set nothing or are skipped (empty, raw, unknown, bad), with
// the words around them, and the first lists holding one in full. A developer word, off by default.
bool pm4_dump_on() {
    static const bool on = yexpdebug::on(getenv("YEXP_PM4_DUMP"));
    return on;
}
void pm4_dump_words(uint32 list, uint32 words, uint32 from, uint32 to) {
    for (uint32 w = from; w < to; w += 8) {
        char line[128];
        int n = 0;
        for (uint32 k = w; k < w + 8 && k < to && k < words; k++)
            n += snprintf(line + n, sizeof line - n, " %08X", ld32(list + 4 * k));
        LOG("[yexp-pm4] %08X +%u:%s", list, w, n ? line : "");
    }
}
void pm4_dump_packet(uint32 list, uint32 words, uint32 i, const yexp_pm4::Packet& p) {
    static std::atomic<unsigned> packets{0}, lists{0};
    static thread_local uint32 last_list = 0;
    if (packets.fetch_add(1, std::memory_order_relaxed) >= 32) return;
    static const char* const kinds[] = {"filler", "raw", "bad", "regs", "empty", "nop", "other"};
    const uint32 hdr = ld32(list + 4 * i);
    const uint32 off = i + 1 < words ? ld32(list + 4 * (i + 1)) : 0;
    LOG("[yexp-pm4] list %08X words %u: %s at word %u header %08X opcode %02X count %u first-payload %08X", list, words,
        kinds[p.kind], i, hdr, p.opcode, p.count, off);
    pm4_dump_words(list, words, i >= 8 ? i - 8 : 0, std::min<uint32>(words, i + 8));
    if (list != last_list && lists.fetch_add(1, std::memory_order_relaxed) < 4) {
        last_list = list;
        LOG("[yexp-pm4] list %08X in full (first 256 words):", list);
        pm4_dump_words(list, words, 0, std::min<uint32>(words, 256));
    }
}

// (yexpgpucut) YEXP_DL_BLOCK=1: the commands are built into a block first and staged as one (gx2::emit_commands),
// or emitted one by one where that does not apply; the same commands either way, also for a list cut short.
struct Pm4Out {
    bool block = gx2::emit_block_enabled();
    std::vector<uint32>& buf() {
        static thread_local std::vector<uint32> b;
        return b;
    }
    Pm4Out() {
        if (block) buf().clear();
    }
    void regs(const uint32* cmd, uint32 n) {
        if (!block) {
            gx2::emit(gx2::OP_SET_REGS, cmd, n);
            return;
        }
        auto& b = buf();
        b.push_back(gx2::OP_SET_REGS | (n << 8));
        b.insert(b.end(), cmd, cmd + n);
    }
    ~Pm4Out() {
        if (!block) return;
        auto& b = buf();
        if (b.empty() || gx2::emit_commands(b.data(), uint32(b.size()))) return;
        for (size_t i = 0; i < b.size();) {
            const uint32 n = b[i] >> 8;
            gx2::emit(gx2::Op(b[i] & 0xFF), b.data() + i + 1, n);
            i += 1 + n;
        }
    }
};

// The list's register packets become OP_SET_REGS commands through emit(): into the display list being recorded,
// or onto the command stream, as values (the list's words now, as GX2 copies a list into the command buffer). Only
// register state is understood: Yoshi's NW4F lists bind shaders (SQ_PGM_*, semantics, exports). Other packets are
// counted and skipped. A SET_* packet with no values sets nothing: gx2_pm4_empty, not a gap.
void pm4_translate(uint32 list, uint32 size) {
    yexp_count(g_yexp_gx2_pm4_lists);
    const uint32 words = size / 4;
    uint32 cmd[1 + 256];
    Pm4Out out;  // (yexpgpucut) emits at the return
    uint32 i = 0;
    while (i < words) {
        const uint32 hdr = ld32(list + 4 * i);
        const yexp_pm4::Packet p = yexp_pm4::classify(hdr, i, words);
        if (p.kind == yexp_pm4::kFiller) {
            i += p.size;
            continue;
        }
        if (p.kind != yexp_pm4::kRegs && p.kind != yexp_pm4::kNop && pm4_dump_on()) pm4_dump_packet(list, words, i, p);
        if (p.kind == yexp_pm4::kRaw) {  // a raw register write: skipped, counted
            yexp_count(g_yexp_gx2_pm4_unhandled);
            i += p.size;
            continue;
        }
        if (p.kind == yexp_pm4::kBad) {
            static unsigned said = 0;
            if (said < 8 && ++said)
                LOG("[yexp-gx2] PM4 list %08X: packet %08X at word %u not understood; rest of the list skipped", list, hdr,
                    i);
            yexp_count(g_yexp_gx2_pm4_unhandled);
            return;
        }
        const uint32 count = p.count, opcode = p.opcode, base = p.base;
        if (p.kind == yexp_pm4::kRegs) {
            const uint32 first = base + (ld32(list + 4 * (i + 1)) & 0xFFFF);
            if (opcode == 0x6D)  // uniform blocks among the resources: counted as binds (7 words each)
                for (uint32 r = first; r < first + count - 1; r++)
                    for (uint32 ub : {uint32(mmSQ_VTX_UNIFORM_BLOCK_START), uint32(mmSQ_PS_UNIFORM_BLOCK_START)})
                        if (r >= ub && r < ub + 7 * 16 && (r - ub) % 7 == 1) {
                            yexp_count(g_yexp_gx2_ublock_binds);
                            yexp_count(g_yexp_gx2_ublock_bind_bytes, ld32(list + 4 * (i + 2 + (r - first))) + 1);
                        }
            uint32 left = count - 1, at = i + 2, reg = first;
            while (left) {
                const uint32 n = std::min<uint32>(left, 256);
                if (reg + n > gx2::kNumRegs) break;
                cmd[0] = reg;
                for (uint32 k = 0; k < n; k++) cmd[1 + k] = ld32(list + 4 * (at + k));
                out.regs(cmd, n + 1);
                yexp_count(g_yexp_gx2_pm4_regs, n);
                left -= n;
                at += n;
                reg += n;
            }
        } else if (p.kind == yexp_pm4::kEmpty) {  // the offset word only: no register to set (as Cemu's CP)
            yexp_count(g_yexp_gx2_pm4_empty);
        } else if (p.kind == yexp_pm4::kOther) {
            static unsigned said = 0;
            if (said < 16 && ++said) LOG("[yexp-gx2] PM4 list %08X: type-3 opcode 0x%02X skipped", list, opcode);
            yexp_count(g_yexp_gx2_pm4_unhandled);
        }
        i += p.size;
    }
}

// ---------------------------------------------------------------- stream-out (game thread)
// GX2StreamOutBuffer: +0 size, +4 dataPtr, +8 vertexStride, +0x0C GX2RBuffer {flags, elementSize, elementCount,
// ptr}, +0x1C context pointer. The write offsets are tracked here; stream-out draws are skipped (gx2_core.cpp
// execute_op), so they never advance.
uint32 g_so_offset[4];
}  // namespace

// gx2_core.cpp call_display_list: a raw PM4 list is translated here (true), else the call goes on as before
bool yexp_pm4_call(uint32 list, uint32 size) {
    if (!is_pm4(list, size)) return false;
    pm4_translate(list, size);
    return true;
}

// (list, size): GX2 copies the list's words into the current command buffer. A PM4 list is translated; one of our
// own commands is emitted command by command (into the list being recorded, or onto the stream by value: later
// writes to the source do not reach this copy). Calls inside it stay calls.
HLE(gx2, GX2CopyDisplayList) {
    const uint32 list = arg(c, 0), size = arg(c, 1);
    if (!list || size < 4) return;
    if (is_pm4(list, size)) {
        pm4_translate(list, size);
        return;
    }
    yexp_count(g_yexp_gx2_dl_copies);
    const uint32* w = (const uint32*)mem::ptr(list);
    const uint32 count = size / 4;
    // (yexpgpucut) YEXP_DL_BLOCK=1: a list of whole commands staged in one copy (checked first: anything else goes the
    // command-by-command way below, which stops at a corrupt command as before)
    if (gx2::emit_commands(w, count)) return;
    for (uint32 i = 0; i < count;) {
        const uint32 op = w[i] & 0xFF, n = w[i] >> 8;
        if (op >= gx2::OP_COUNT || i + 1 + n > count) {
            LOG("[yexp-gx2] GX2CopyDisplayList %08X: corrupt command %08X at word %u", list, w[i], i);
            return;
        }
        gx2::emit(gx2::Op(op), w + i + 1, n);
        i += 1 + n;
    }
}

// (list, type, byte offset, shader): the program address >> 8 goes into the SET_CONTEXT_REG packet at the offset
// (header, register, value). Types: 1 fetch, 2 vertex, 3 geometry copy, 4 geometry, 5 pixel shader.
HLE(gx2, GX2PatchDisplayList) {
    const uint32 list = arg(c, 0), type = arg(c, 1), offset = arg(c, 2), shader = arg(c, 3);
    if (!list || !shader || (offset & 3)) return;
    uint32 program = 0, size = 0;
    switch (type) {
    case 1: program = ld32(shader + 0x0C); break;  // GX2FetchShader: +8 size, +C program
    case 2: program = gx2::vertex_shader_program(shader, &size); break;
    case 5: program = gx2::pixel_shader_program(shader, &size); break;
    case 3: program = ld32(shader + 0x58); yexp_gx2_stub(kYexpStubPatchDisplayListGs); break;
    case 4: program = ld32(shader + 0x50); yexp_gx2_stub(kYexpStubPatchDisplayListGs); break;
    default: {
        static unsigned said = 0;
        if (said < 8 && ++said) LOG("[yexp-gx2] GX2PatchDisplayList: unknown patch type %u", type);
        return;
    }
    }
    st32(list + offset + 8, program >> 8);
}

// ---------------------------------------------------------------- stream-out
// (index, GX2StreamOutBuffer*)
HLE(gx2, GX2SetStreamOutBuffer) {
    const uint32 i = arg(c, 0) & 3, b = arg(c, 1);
    if (!b) return;
    uint32 size = ld32(b), data = ld32(b + 4);
    if (!data) {
        data = ld32(b + 0x0C + 0x0C);
        size = ld32(b + 0x0C + 4) * ld32(b + 0x0C + 8);
    }
    set_reg(mmVGT_STRMOUT_BUFFER_BASE_0 + 4 * i, data >> 8);
    set_reg(mmVGT_STRMOUT_BUFFER_SIZE_0 + 4 * i, size >> 2);
}
// (index, GX2StreamOutBuffer*, reset): reset starts the buffer at offset 0, else at the offset its context saved
// (swhd-base) YEXP_SO_CPU=1: the render thread loads / saves the offset (OP_SO_CONTEXT), after the draws before it
// have advanced it (yexp/yexp_so_glue.cpp)
HLE(gx2, GX2SetStreamOutContext) {
    const uint32 i = arg(c, 0) & 3, b = arg(c, 1);
    const uint32 ctx = b ? ld32(b + 0x1C) : 0;
    if (yexp_so_cpu_on()) {
        gx2::emit(gx2::OP_SO_CONTEXT, {arg(c, 2) || !ctx ? 2u : 0u, i, ctx});
        return;
    }
    g_so_offset[i] = arg(c, 2) || !ctx ? 0 : ld32(ctx);
    set_reg(mmVGT_STRMOUT_BUFFER_OFFSET_0 + 4 * i, g_so_offset[i]);
}
// (index, GX2StreamOutBuffer*): the write offset into the buffer's context
HLE(gx2, GX2SaveStreamOutContext) {
    const uint32 i = arg(c, 0) & 3, b = arg(c, 1);
    if (yexp_so_cpu_on()) {
        if (const uint32 ctx = b ? ld32(b + 0x1C) : 0) gx2::emit(gx2::OP_SO_CONTEXT, {1u, i, ctx});
        return;
    }
    yexp_gx2_stub(kYexpStubSaveStreamOutContext);
    if (const uint32 ctx = b ? ld32(b + 0x1C) : 0) st32(ctx, g_so_offset[i]);
}

// ---------------------------------------------------------------- depth / stencil / rasterizer
// GX2DepthBuffer +0x88 clearDepth, +0x8C clearStencil (as GX2SetClearDepthStencil)
HLE(gx2, GX2SetClearDepth) {
    if (const uint32 db = arg(c, 0)) st32(db + 0x88, fbits(fa(c, 0)));
}
HLE(gx2, GX2SetClearStencil) {
    if (const uint32 db = arg(c, 0)) st32(db + 0x8C, arg(c, 1) & 0xFF);
}
// (frontFace, cullFront, cullBack): culling only, filled triangles, no polygon offset
HLE(gx2, GX2SetCullOnlyControl) {
    LATTE_PA_SU_SC_MODE_CNTL v;
    v.set_FRONT_FACE((LATTE_PA_SU_SC_MODE_CNTL::E_FRONTFACE)(arg(c, 0) & 1));
    v.set_CULL_FRONT((arg(c, 1) & 1) != 0);
    v.set_CULL_BACK((arg(c, 2) & 1) != 0);
    v.set_FRONT_POLY_MODE(LATTE_PA_SU_SC_MODE_CNTL::E_PTYPE::TRIANGLES);
    v.set_BACK_POLY_MODE(LATTE_PA_SU_SC_MODE_CNTL::E_PTYPE::TRIANGLES);
    set_reg(REGADDR::PA_SU_SC_MODE_CNTL, v.getRawValue());
}
// (state, enable): 0 clear, 1 HiZ clear, 2 copy, 8 clear colour as depth. The game's own clear / copy helpers
// draw one rect with a state on. Counted; (swhd-base) with YEXP_RECT=1 the render thread also gets the flags in order
// with the draws (OP_SPECIAL_STATE) and draws the state-0 rects (yexp/yexp_rect.h); off, the renderer is unchanged.
HLE(gx2, GX2SetSpecialState) {
    const uint32 id = arg(c, 0);
    if (arg(c, 1) && id < 9) yexp_count(g_yexp_gx2_special_state_on[id]);
    if (yexp_rect_on()) gx2::emit(gx2::OP_SPECIAL_STATE, {id, arg(c, 1) ? 1u : 0u});
}
HLE(gx2, GX2SetHiStencilInfo) { yexp_gx2_stub(kYexpStubSetHiStencilInfo); }
// (mode): MSAA sample positions; targets are single-sampled here (resolves are copies)
// (swhd-base gx2vis) a mode other than 1X (0) asks for MSAA: counted apart, so the exit table says if the game does
HLE(gx2, GX2SetAAMode) { yexp_gx2_stub(arg(c, 0) ? kYexpStubSetAAModeMsaa : kYexpStubSetAAMode); }

// GX2's defaults (the state GX2Init leaves, as Cemu's GX2SetDefaultState sets it)
HLE(gx2, GX2SetDefaultState) {
    LATTE_DB_DEPTH_CONTROL dc;
    dc.set_Z_ENABLE(true).set_Z_WRITE_ENABLE(true).set_Z_FUNC(LATTE_DB_DEPTH_CONTROL::E_ZFUNC::LEQUAL);
    dc.set_STENCIL_ENABLE(false).set_BACK_STENCIL_ENABLE(false);
    set_reg(REGADDR::DB_DEPTH_CONTROL, dc.getRawValue());
    LATTE_DB_STENCILREFMASK f;
    f.set_STENCILREF_F(1).set_STENCILMASK_F(0xFF).set_STENCILWRITEMASK_F(0xFF);
    LATTE_DB_STENCILREFMASK_BF bf;
    bf.set_STENCILREF_B(1).set_STENCILMASK_B(0xFF).set_STENCILWRITEMASK_B(0xFF);
    set_reg(REGADDR::DB_STENCILREFMASK, f.getRawValue());
    set_reg(REGADDR::DB_STENCILREFMASK_BF, bf.getRawValue());
    LATTE_PA_SU_SC_MODE_CNTL pc;  // counter-clockwise front faces, no culling, filled, no offset
    pc.set_FRONT_POLY_MODE(LATTE_PA_SU_SC_MODE_CNTL::E_PTYPE::TRIANGLES);
    pc.set_BACK_POLY_MODE(LATTE_PA_SU_SC_MODE_CNTL::E_PTYPE::TRIANGLES);
    set_reg(REGADDR::PA_SU_SC_MODE_CNTL, pc.getRawValue());
    for (uint32 r = 0; r < 4; r++) set_reg(REGADDR::PA_SU_POLY_OFFSET_FRONT_SCALE + r, 0);
    set_reg(REGADDR::PA_SU_POLY_OFFSET_CLAMP, 0);
    set_reg(REGADDR::PA_SU_POINT_SIZE, (8u << 16) | 8u);  // 1 x 1 (12.3 fixed point, as the point-size readers)
    set_reg(REGADDR::PA_SU_POINT_MINMAX, (8u << 16) | 8u);
    set_reg(REGADDR::VGT_MULTI_PRIM_IB_RESET_INDX, 0xFFFFFFFFu);
    LATTE_SX_ALPHA_TEST_CONTROL at;
    at.set_ALPHA_FUNC(LATTE_SX_ALPHA_TEST_CONTROL::E_ALPHA_FUNC::ALWAYS).set_ALPHA_TEST_ENABLE(false);
    set_reg(REGADDR::SX_ALPHA_TEST_CONTROL, at.getRawValue());
    set_reg(REGADDR::SX_ALPHA_REF, 0);
    set_reg(REGADDR::CB_TARGET_MASK, 0xFFFFFFFFu);
    LATTE_CB_COLOR_CONTROL cc;
    cc.set_ROP((LATTE_CB_COLOR_CONTROL::E_LOGICOP)0xCC).set_BLEND_MASK(0).set_MULTIWRITE_ENABLE(false);
    cc.set_SPECIAL_OP(LATTE_CB_COLOR_CONTROL::E_SPECIALOP::NORMAL);
    set_reg(REGADDR::CB_COLOR_CONTROL, cc.getRawValue());
    LATTE_CB_BLENDN_CONTROL bc;  // one, zero, add for colour and alpha
    using BF = LATTE_CB_BLENDN_CONTROL::E_BLENDFACTOR;
    bc.set_COLOR_SRCBLEND((BF)1).set_COLOR_DSTBLEND((BF)0).set_SEPARATE_ALPHA_BLEND(true);
    bc.set_ALPHA_SRCBLEND((BF)1).set_ALPHA_DSTBLEND((BF)0);
    for (uint32 i = 0; i < 8; i++) set_reg(REGADDR::CB_BLEND0_CONTROL + i, bc.getRawValue());
    for (uint32 r = REGADDR::CB_BLEND_RED; r <= REGADDR::CB_BLEND_ALPHA; r++) set_reg(r, 0);
    set_reg(mmVGT_STRMOUT_EN, 0);
}

// ---------------------------------------------------------------- surfaces
HLE(gx2, GX2GetSurfaceSwizzle) {
    const GX2Surface* s = (const GX2Surface*)mem::ptr(arg(c, 0));
    ret(c, ((uint32)s->swizzle >> 8) & 7);
}
HLE(gx2, GX2SurfaceIsCompressed) { ret(c, IsCompressedFormat((E_GX2SURFFMT)arg(c, 0)) ? 1 : 0); }

// ---------------------------------------------------------------- nothing to do here
HLE(gx2, GX2SetComputeShader) { yexp_gx2_stub(kYexpStubSetComputeShader); }
HLE(gx2, GX2SetDebugMode) { yexp_gx2_stub(kYexpStubSetDebugMode); }
HLE(gx2, GX2DebugTagUserString) { yexp_gx2_stub(kYexpStubDebugTag); }
HLE(gx2, GX2DebugTagUserStringVA) { yexp_gx2_stub(kYexpStubDebugTag); }
HLE(gx2, GX2Shutdown) { yexp_gx2_stub(kYexpStubShutdown); }

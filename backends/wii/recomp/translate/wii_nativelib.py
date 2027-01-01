# SPDX-License-Identifier: MPL-2.0
"""The Wii native-function library: guest functions replaced by host C, found by their code's SHAPE, for any Wii title.

Nintendo's libraries (the RVL SDK: AX effects, MTX paired-single math, ...) are linked byte for byte into every game, at
other addresses and with another small-data layout. A row names such a function by its shape and gives a host body
(runtime/swhd/wii_nativelib.h) that does the same work without the translation's per-access costs. The design is the Wii
U library's (swhd-base tools/recomp/nativelib.py, "native1"): the same row fields, shape, callee check, words and test
tool, so the two read alike. Used by translate/swhd_wii.py through SWHD's nativefn.transform hook.

- `words`: the function's instruction words (entry to the next entry);
- `crc`: CRC-32 of those words after normalise(): what depends on where things landed is blanked, so the same code in
  another game has the same shape: the displacement of a relative b / bl leaving the function, the low half of a
  `lis rX` and of an addi / ori / load / store based on such an rX or on r2 / r13 (small data), as signatures.py does for
  the system functions. Everything else (registers, structure offsets, branches inside the function) must be equal;
- `variants`: more (words, crc) pairs, the same behaviour in other SDK builds;
- `calls`: {word index of a b / bl: row or part name}: that callee must have the named shape too (PARTS: functions a
  body stands in for without being rows themselves);
- `span`: (words, crc) of the code from the entry on, past the entry's own function: SWHD cuts a function at a jump
  table's cases and at a loop entered from outside its first block, and a row that does the whole of it must know the
  whole of it. The word indices of `calls` and `params` count through the span;
- `params`: read back from the game's words when the C is written and handed to the body (the constants the game's code
  reads stay where they are, in the game's memory). {name: spec}, spec one of
  ("sda", i, ...) the signed displacement of word i (several words: they must agree),
  ("abs", i, j, ...) the address built by the lis at word i and the addi at word j (several pairs: they must agree),
  ("state",) the r2 displacement every lwz from r2 in the row and its callees has (the GX library's state pointer:
  one displacement, or the row is not placed),
  ("self",) the function's own address, ("in", i, spec) spec in the callee reached from word i,
  ("near", part) the one address within 128 KiB whose code is the part,
  ("callee", i, ...) the translated function the bl at word i calls (its C name, f_X: the translator's later rename
  makes it s_X), for a body that calls it as the game's code does, with the registers the game's code sets there
  (several words: they must call one function). These words need no name in `calls` (what the callee is does not
  matter: the body hands it the game's own registers); a bl to the function itself is one too,
  ("enabled", row) 1 when that row is on in this translation, else 0;
- `batch`: rows of a named batch are off unless the title's profile (`batch gx1 on`) or
  WII_RECOMP_NATIVELIB_BATCH turns the batch on; rows without one are on with `nativelib on`;
- `body`: host C; `%(game)s` names the game's own code (kept as s_X_game), `%(name)s` a param.

A title's own function can be a row too (batch spline1: a game engine's B-spline point, named by the title's profile).

Bodies are the translation's arithmetic in the translation's order (bit-exact by construction; both builds compile with
-ffp-contract=off) and check their own preconditions (no hardware address in reach, GQR0 plain floats, ...), handing the
call to the game's code when one fails. tools/check_wii_nativelib.py runs each body against the translation of the
game's function on random inputs.

Words:
- translation: the generic set is on for a title whose configs/<title>/native.txt says `nativelib on`, or with
  WII_RECOMP_NATIVELIB=1; WII_RECOMP_NATIVELIB=0 turns it off for any title; WII_RECOMP_NATIVELIB_OFF=row,row;
  WII_RECOMP_NATIVELIB_BATCH=gx1,gx2 (or `all`, `none`): the batches on, in place of the profile's `batch` lines;
- run time (runtime/wii_nativelib.c): WII_NATIVE=0 all rows off, WII_NATIVE_OFF=row,batch,..., WII_NATIVE_<ROW>=0|1 one row,
  WII_NATIVE_COUNT=1 calls + fallbacks per row at the exit and every 262144 calls of a row ("[native] rows: ...");
  WII_NATIVE_BSPLINE_CHECK=1 (dev runs) calls of bspline2_eval both ways in the real game, compared and timed (calls
  with an interrupt pending or polled, and unfilled weights words, are not compared).
  WII_NATIVE_SUBDIV_CHECK=1 (dev runs) every outermost call of yarn_subdiv both ways, compared and timed.
- per-title rows: configs/<title>/native.txt lines `ADDR row` (where the title expects a row; a row the scan does not
  place there is reported as MISSING, so a profile notices when its code is not the expected one).

No game code is in this file: the shapes are hashes of instruction words, the bodies are written from the behaviour.
"""
import bisect
import os
import re
import zlib

MIN_WORDS = 12

# --- rows ------------------------------------------------------------------------------------------------------------


class Row:
    def __init__(self, name, words, crc, body=None, calls=None, cold=(), helper="", note="", params=None, variants=(),
                 exact=True, span=None, batch=None, shape_enough=False, over=None):
        self.name, self.words, self.crc, self.body = name, words, crc, body
        # another row's name: this one stands in for it (same shape, the same work another way) where both are on, and
        # with its own run-time state off runs that row (its state, guard and body), not the game's code
        self.over = over
        self.calls = calls or {}
        self.cold = tuple(cold)  # calls made only where the body hands back to the game's code: any target will do
        self.helper, self.note = helper, note
        self.params = params or {}
        self.variants = tuple(variants)  # ((words, crc), ...) other SDK builds of the same behaviour
        self.span = span  # (words, crc) of the whole code the body stands for, when SWHD cuts it into several functions
        self.batch = batch  # None: on with `nativelib on`; else only with the batch's word
        self.exact = exact  # False: not bit-exact against the translation: off unless named on (none so far)
        # True: under MIN_WORDS, yet its shape alone is enough: every word is kept but the small-data displacements
        # (params), so the exact words (which hold them, and differ by game) are not asked for
        self.shape_enough = shape_enough

    def shapes(self):
        return ((self.words, self.crc),) + self.variants


# Order = row id = runtime/wii_nativelib.c's table order. Append only.
ROWS = [
    # RVL SDK AX effects: the reverb kernel the AX callback runs every 3 ms frame (96 samples x 3 channels: early taps,
    # predelay, 3 combs, 2 allpass, lowpass, allpass, mix; float lines, int buffers). r3 = the three buffers, r4 = the
    # effect's state. The two bl (words 4, 324) are the compiler's register save/restore helpers, which the translation
    # does in place: the body does not call them.
    Row("axfx_reverb_kernel", 329, 0x83E5E2F3,
        params={"k_one": ("sda", 32), "k_k1": ("sda", 36), "k_k2": ("sda", 40), "k_magic": ("sda", 46),
                "k_zero": ("sda", 113)},
        body="""\
    if (__builtin_expect(!nl_axfx_reverb_kernel(c, %(k_one)s, %(k_k1)s, %(k_k2)s, %(k_magic)s, %(k_zero)s), 0)) {
        NL_FALLBACK(%(id)s); %(game)s(c); return;
    }
""", note="RVL SDK AXFX reverb kernel (AX callback, 96 x 3)"),
    # RVL SDK MTX: PSMTXConcat(a, b, ab), paired singles. The constant row (0, 0, 0, 1) is read through lis + addi.
    Row("ps_mtx_concat", 51, 0x44B4E579, params={"k_unit": ("abs", 4, 7)}, body="""\
    if (__builtin_expect(!nl_ps_mtx_concat(c, %(k_unit)s), 0)) { NL_FALLBACK(%(id)s); %(game)s(c); return; }
""", note="RVL SDK PSMTXConcat"),
    # RVL SDK MTX: PSMTXCopy(src, dst), 6 psq_l / psq_st pairs. 13 words: so short that the shape alone is not enough;
    # also its exact words (EXACT_WORDS), which hold no address.
    Row("ps_mtx_copy", 13, 0x90AEAA44, body="""\
    if (__builtin_expect(!nl_ps_mtx_copy(c), 0)) { NL_FALLBACK(%(id)s); %(game)s(c); return; }
""", note="RVL SDK PSMTXCopy"),
]


def _gx(batch, name, words, crc, args="", note="", params=None, **kw):
    """a GX library row: body nl_<name>(c, state pointer's displacement, ...args)"""
    params = dict({"k_gx": ("state",)}, **(params or {}))
    return Row(name, words, crc, batch=batch, params=params, note=note, body="""\
    if (__builtin_expect(!nl_%s(c, %%(k_gx)s%s), 0)) { NL_FALLBACK(%%(id)s); %%(game)s(c); return; }
""" % (name, args), **kw)


def _gx_plain(batch, name, words, crc, note=""):
    """a GX library row whose code reads no library state: body nl_<name>(c)"""
    return Row(name, words, crc, batch=batch, note=note, body="""\
    if (__builtin_expect(!nl_%s(c), 0)) { NL_FALLBACK(%%(id)s); %%(game)s(c); return; }
""" % name)


# RVL SDK GX: the register packers, which keep the chip's registers in the library's state block and send them through
# the write-gather pipe (0xCC008000). Every body makes the same stores to the state block and the same pipe writes in
# the same order (wii_pipe_put8/16/32), with the guard before the first of them.
_ID_TABLES = {"t%d" % i: ("sda", w) for i, w in enumerate((2, 3, 5, 7, 9, 10))}  # GXTexMapID -> the six BP registers
ROWS += [
    # -- batch gx1: per draw
    _gx("gx1", "gx_set_dirty_state", 91, 0x6630C6D7, ", %(t_comp)s, %(t_nrm)s, %(t_tex)s, %(k_half)s, %(k_zofs)s",
        span=(160, 0x476C0649), calls={9: "gx_set_su_tex_regs", 12: "gx_empty", 25: "gx_set_vcd", 28: "gx_set_vat",
                              31: "gx_calc_vlim", 141: "gx_set_matrix_index", 143: "gx_set_matrix_index",
                              146: "gx_set_viewport_regs", 149: "gx_set_projection_regs"},
        params={"t_comp": ("in", 31, ("sda", 7)), "t_nrm": ("in", 31, ("sda", 38)), "t_tex": ("in", 31, ("sda", 44)),
                "k_half": ("in", 146, ("sda", 2)), "k_zofs": ("in", 146, ("sda", 20))},
        note="GX __GXSetDirtyState and what it calls"),
    _gx("gx1", "gx_begin", 83, 0x9030E2B3, cold=(14,), note="GXBegin with nothing dirty (else the game's, which calls the row above)"),
    _gx("gx1", "gx_load_tex_obj", 21, 0x501DFB4A, ", %(region_cb)s, %(t0)s, %(t1)s, %(t2)s, %(t3)s, %(t4)s, %(t5)s",
        calls={14: "gx_load_tex_obj_preloaded"},
        params=dict({k: ("in", 14, v) for k, v in _ID_TABLES.items()}, region_cb=("near", "gx_default_tex_region")),
        note="GXLoadTexObj with the library's own region callback"),
    _gx("gx1", "gx_load_tex_obj_preloaded", 89, 0x895BFC0E, ", %(t0)s, %(t1)s, %(t2)s, %(t3)s, %(t4)s, %(t5)s",
        params=_ID_TABLES, note="GXLoadTexObjPreLoaded, no palette"),
    _gx_plain("gx1", "gx_load_pos_mtx_imm", 20, 0x098568CB, note="GXLoadPosMtxImm"),
    _gx_plain("gx1", "gx_load_tex_mtx_imm", 45, 0xBC344924, note="GXLoadTexMtxImm"),
    # -- batch gx2
    Row("gx_init_tex_obj", 81, 0xD5753481, batch="gx2", span=(131, 0xDCCF61DC), calls={15: "msl_memset"}, params={
        "t_size": ("abs", 75, 77), "k_magic": ("sda", 45), "k_scale": ("sda", 47), "self": ("self",)}, body="""\
    if (__builtin_expect(!nl_gx_init_tex_obj(c, %(self)s, %(t_size)s, %(k_magic)s, %(k_scale)s), 0)) {
        NL_FALLBACK(%(id)s); %(game)s(c); return;
    }
""", note="GXInitTexObj"),
    Row("gx_init_tex_obj_lod", 65, 0x2AF6FFC5, batch="gx2", params={
        "k_bmin": ("sda", 0), "k_bmax": ("sda", 6), "k_btop": ("sda", 10), "k_bmul": ("sda", 11),
        "k_zero": ("sda", 14, 41), "k_lmax": ("sda", 36, 50), "k_lmul": ("sda", 40, 54), "t_filt": ("sda", 18)}, body="""\
    if (__builtin_expect(!nl_gx_init_tex_obj_lod(c, %(k_bmin)s, %(k_bmax)s, %(k_btop)s, %(k_bmul)s, %(k_zero)s, %(k_lmax)s,
                                                 %(k_lmul)s, %(t_filt)s), 0)) {
        NL_FALLBACK(%(id)s); %(game)s(c); return;
    }
""", note="GXInitTexObjLOD"),
    _gx("gx2", "gx_set_vtx_desc", 8, 0xA60B3497, ", %(self)s, %(t_case)s", span=(153, 0x0BB99E0B),
        params={"self": ("self",), "t_case": ("abs", 2, 4)}, note="GXSetVtxDesc"),
    _gx("gx2", "gx_set_tev_order", 87, 0xA68CB6B0, ", %(t_chan)s", params={"t_chan": ("abs", 38, 40, 61, 63)},
        note="GXSetTevOrder"),
    _gx("gx2", "gx_set_tev_color_s10", 25, 0x6933D534, note="GXSetTevColorS10"),
    _gx("gx2", "gx_set_tev_indirect", 26, 0x99D0EF9C, note="GXSetTevIndirect"),
    # -- batch gx3
    _gx("gx3", "gx_set_tev_swap_mode_table", 31, 0x118B64B9, note="GXSetTevSwapModeTable"),
    _gx("gx3", "gx_set_tev_kcolor", 23, 0x58A7A79A, note="GXSetTevKColor"),
    _gx("gx3", "gx_set_tev_direct", 18, 0x581D4991, calls={13: "gx_set_tev_indirect"}, note="GXSetTevDirect"),
    _gx("gx3", "gx_set_tev_color_in", 16, 0xFB7E39D0, note="GXSetTevColorIn"),
    _gx("gx3", "gx_set_tev_color_op", 22, 0x3052A8BD, note="GXSetTevColorOp"),
    _gx("gx3", "gx_set_alpha_compare", 14, 0x238E08FD, note="GXSetAlphaCompare"),
    # -- batch gx4
    _gx("gx4", "gx_set_tev_alpha_in", 16, 0x80DB6308, note="GXSetTevAlphaIn"),
    _gx("gx4", "gx_set_tev_alpha_op", 22, 0x1A374E92, note="GXSetTevAlphaOp"),
    _gx("gx4", "gx_set_tev_kcolor_sel", 20, 0x50EDD39F, note="GXSetTevKColorSel"),
    _gx("gx4", "gx_set_vtx_attr_fmt", 12, 0x27396E16, ", %(self)s, %(t_case)s", span=(104, 0x9BEE8905),
        params={"self": ("self",), "t_case": ("abs", 6, 8)}, note="GXSetVtxAttrFmt"),
    _gx("gx4", "gx_set_tex_coord_gen", 11, 0xABCDDFBA, ", %(self)s, %(t_case)s", span=(145, 0xC62D95D5),
        params={"self": ("self",), "t_case": ("abs", 5, 7)}, note="GXSetTexCoordGen2"),
    _gx("gx4", "gx_set_chan_ctrl", 41, 0xF30D3329, note="GXSetChanCtrl"),
    # -- batch gx5: the small ones
    _gx("gx5", "gx_set_blend_mode", 20, 0x524C5BFB, note="GXSetBlendMode"),
    _gx_plain("gx5", "gx_set_array", 16, 0x975C495D, note="GXSetArray"),
    _gx("gx5", "gx_set_tev_swap_mode", 15, 0xB76EF5F8, note="GXSetTevSwapMode"),
    _gx("gx5", "gx_set_tev_kalpha_sel", 20, 0x5FD98BAE, note="GXSetTevKAlphaSel"),
    _gx("gx5", "gx_set_tev_color", 24, 0x18738A54, note="GXSetTevColor"),
    _gx("gx5", "gx_clear_vtx_desc", 13, 0x605860B6, note="GXClearVtxDesc"),
]


def _plain(batch, name, words, crc, note="", **kw):
    """a row whose body needs nothing but the registers: nl_<name>(c)"""
    return Row(name, words, crc, batch=batch, note=note, body="""\
    if (__builtin_expect(!nl_%s(c), 0)) { NL_FALLBACK(%%(id)s); %%(game)s(c); return; }
""" % name, **kw)


# The compiler's C library and the AX delay effect. The bodies take only ranges whole inside MEM1 or MEM2 and of 64 KiB
# at most (NL_MEM_MAX: the game's loops look for interrupts at every turn, a body at its entry), and give back the
# registers the translation writes back.
ROWS += [
    # -- batch mem1
    _plain("mem1", "c_memmove", 167, 0x94E46D23, note="MSL memcpy / memmove (one function, picks its direction)"),
    _plain("mem1", "c_memset", 12, 0x7D2AFF0C, calls={5: "msl_fill_mem"}, note="MSL memset with __fill_mem"),
    _plain("mem1", "c_strcmp", 71, 0x14ACDF38, note="MSL strcmp"),
    _plain("mem1", "c_strncmp", 16, 0xE0CE1644, note="MSL strncmp"),
    _plain("mem1", "c_strlen", 7, 0xDC373D17, note="MSL strlen"),  # short: tied to its exact words, which hold no address
    _plain("mem1", "axfx_delay_kernel", 158, 0x1E7CAF34, note="RVL SDK AXFX delay kernel (AX callback, 96 x 3)"),
]
def _ps(name, words, crc, note, args="", params=None, batch="sdk1", **kw):
    """a batch sdk1 / sdk2 row: body nl_<name>(c, ...params in order)"""
    return Row(name, words, crc, batch=batch, params=params, note=note, body="""\
    if (__builtin_expect(!nl_%s(c%s), 0)) { NL_FALLBACK(%%(id)s); %%(game)s(c); return; }
""" % (name, args), **kw)


# RVL SDK MTX / VEC, paired singles (hand-written assembly in the SDK, the same words in every build that has them, but
# for the small-data displacements of their constants). runtime/swhd/wii_nativelib.h "batch sdk1" (sdk2 too).
ROWS += [
    # -- batch sdk1
    _ps("ps_mtx_identity", 11, 0xF62B9E47, "RVL SDK PSMTXIdentity", ", %(k_zero)s, %(k_one)s",
        {"k_zero": ("sda", 0), "k_one": ("sda", 1)}, shape_enough=True),
    _ps("ps_vec_mag", 17, 0x950ED5D7, "RVL SDK PSVECMag", ", %(k_half)s, %(k_three)s",
        {"k_half": ("sda", 1), "k_three": ("sda", 10)}),
    _ps("ps_vec_normalize", 17, 0xD09D3253, "RVL SDK PSVECNormalize", ", %(k_half)s, %(k_three)s",
        {"k_half": ("sda", 3), "k_three": ("sda", 4)}),
    _ps("ps_mtx_mult_vec", 21, 0x9F064529, "RVL SDK PSMTXMultVec"),
    _ps("ps_vec_cross", 15, 0x132557E6, "RVL SDK PSVECCrossProduct"),
    _ps("ps_mtx_inverse", 62, 0xE7B1D09F, "RVL SDK PSMTXInverse"),
    # -- batch sdk2: the two with few callers
    _ps("ps_mtx_trans_apply", 19, 0x26F441E5, "RVL SDK PSMTXTransApply", batch="sdk2"),
    _ps("ps_mtx_scale_apply", 22, 0x85A3B091, "RVL SDK PSMTXScaleApply", batch="sdk2"),
]

# kirbynw4r: faster forms of rows above (`over`), bit-exact with them (runtime/swhd/wii_nativelib.h). Batch nw4r1: off
# unless the profile turns it on; WII_NATIVE_OFF=nw4r1 (or the row) at run time gives back the row it stands over.
ROWS += [
    # -- batch nw4r1
    Row("ps_mtx_concat_v", 51, 0x44B4E579, params={"k_unit": ("abs", 4, 7)}, batch="nw4r1", over="ps_mtx_concat", body="""\
    if (__builtin_expect(!nl_ps_mtx_concat_v(c, %(k_unit)s), 0)) { NL_FALLBACK(%(id)s); %(game)s(c); return; }
""", note="RVL SDK PSMTXConcat, fused form (AArch64 / FMA hosts; elsewhere the scalar body)"),
]


def _over(base_name, name, batch, note):
    """a row over another with the same shape, callees, span and params; body nl_<name>(c, the base's arguments)"""
    base = next(r for r in ROWS if r.name == base_name)
    body = base.body.replace("nl_%s(" % base_name, "nl_%s(" % name)
    assert body != base.body
    return Row(name, base.words, base.crc, body=body, calls=base.calls, cold=base.cold, helper=base.helper, params=base.params,
               variants=base.variants, exact=base.exact, span=base.span, batch=batch, shape_enough=base.shape_enough,
               over=base_name, note=note)


ROWS += [
    # -- batch nw4r1
    _over("gx_set_dirty_state", "gx_set_dirty_state_v", "nw4r1",
          "GX __GXSetDirtyState, its pipe bytes through one window test (WII_RECOMP_PIPE_INLINE builds)"),
]

# kirbyyarnnative: a game engine's planar cubic B-spline point (runtime/swhd/wii_nativelib.h "batch spline1"). Not SDK
# code: the title whose profile names it has it. The four basis functions it calls are parts (their shapes; a body stands
# in for all four), and so are its three 2-vector helpers and the unpacker of a filled weights word; the packer (an
# unfilled word) is reached only where the body hands the call back to the game's code (cold). Params: the unpacker's
# five small-data places, and the small-data displacement of every 0.0 and
# every 1.0 load of each basis function (the lists: which of a function's loads are which; they must agree, and the
# body asks that the four functions use one 0.0 and one 1.0).
_BS_ZERO = ((0, 21, 41, 62, 82, 101, 121, 142, 162, 183, 203, 222, 242, 261), (0, 21, 41, 62, 82, 101, 121, 143, 163, 185, 205, 224, 244, 263),
            (0, 22, 42, 64, 84, 103, 123, 145, 165, 186, 206, 225, 245, 264), (0, 22, 42, 63, 83, 102, 122, 143, 163, 184, 204, 223, 243, 262))
_BS_ONE = ((164,), (43, 123, 165), (1, 44, 125), (1,))
_BS_CALLS = (30, 35, 40, 45)  # the bl to each basis function (25: the unpacker; 53, the packer: only the game's code goes there)
ROWS += [
    # -- batch spline1
    Row("bspline2_eval", 102, 0x7C90F8E3, batch="spline1",
        calls={**{w: "bspline_basis%d" % k for k, w in enumerate(_BS_CALLS)}, 25: "bspline_unpack", 60: "vec2_scale", 66: "vec2_scale",
               72: "vec2_scale", 78: "vec2_scale", 82: "vec2_add", 86: "vec2_add", 90: "vec2_add", 93: "vec2_copy"},
        cold=(53,),
        params={**{"z%d" % k: ("in", w, ("sda",) + _BS_ZERO[k]) for k, w in enumerate(_BS_CALLS)},
                **{"o%d" % k: ("in", w, ("sda",) + _BS_ONE[k]) for k, w in enumerate(_BS_CALLS)},
                # the unpacker of a filled weights word: its 2^52 double, the two scales, its 1.0 and 0.0
                **{name: ("in", 25, ("sda", i)) for name, i in (("um", 6), ("ua", 8), ("ub", 12), ("uo", 14), ("uz", 19))}},
        body="""\
    static const int32_t k[13] = {%(z0)s, %(o0)s, %(z1)s, %(o1)s, %(z2)s, %(o2)s, %(z3)s, %(o3)s, %(um)s, %(ua)s, %(ub)s, %(uo)s, %(uz)s};
    if (__builtin_expect(wii_nl_bs_check, 0)) { nl_bspline2_checked(c, k, %(game)s); return; }
    if (__builtin_expect(!nl_bspline2_eval(c, %(z0)s, %(o0)s, %(z1)s, %(o1)s, %(z2)s, %(o2)s, %(z3)s, %(o3)s, k + 8), 0)) {
        NL_FALLBACK(%(id)s); %(game)s(c); return;
    }
""", note="a planar cubic B-spline point: four basis values (Cox - de Boor, written out) times four control points"),
]

# kirbyyarnfull: the same engine's adaptive subdivision of a strand between two points (runtime/swhd/wii_nativelib.h
# "batch yarn2"): a recursion that halves the parameter span until the chord is short (or ten levels deep), puts each
# end point into a staging array, and evaluates every new mid point with one of three evaluators: the spline point
# above (word 110: bspline2_eval, so its constants come along and the body calls that row's body directly) or two
# others (words 104, 116: called as the game's code calls them, `callee`). Its own two recursive calls (128, 137) are
# a callee too: the body lays the frames itself, and hands a subtree past its host depth to the function (the row).
# Params: the 0.0 (two loads) and the 0.5 in small data, the staging array and the skip table (lis + addi), the
# function's address (the return addresses its calls leave).
_BS = next(r for r in ROWS if r.name == "bspline2_eval").params
_BS_KEYS = ("z0", "o0", "z1", "o1", "z2", "o2", "z3", "o3", "um", "ua", "ub", "uo", "uz")
ROWS += [
    # -- batch yarn2
    Row("yarn_subdiv", 155, 0xD36E4BBB, batch="yarn2", calls={110: "bspline2_eval"},
        params={"k_zero": ("sda", 68, 96), "k_half": ("sda", 72), "stage": ("abs", 40, 42), "table": ("abs", 59, 62),
                "self": ("self",), "ev_a": ("callee", 104), "ev_s": ("callee", 110), "ev_b": ("callee", 116),
                "again": ("self_call", 128, 137), "bs_on": ("enabled", "bspline2_eval"),
                **{"bs_" + k: ("in", 110, _BS[k]) for k in _BS_KEYS}},
        body="""\
    static const int32_t bs[13] = {%(bs_z0)s, %(bs_o0)s, %(bs_z1)s, %(bs_o1)s, %(bs_z2)s, %(bs_o2)s, %(bs_z3)s, %(bs_o3)s,
                                   %(bs_um)s, %(bs_ua)s, %(bs_ub)s, %(bs_uo)s, %(bs_uz)s};
    static const NlSdK k = {%(k_zero)s, %(k_half)s, %(self)s, %(stage)s, %(table)s, %(bs_on)s ? %(bs_id)s : -1, bs,
                            %(ev_a)s, %(ev_s)s, %(ev_b)s, %(again)s};
    if (__builtin_expect(wii_nl_sd_check, 0)) { nl_yarn_subdiv_checked(c, &k, %(game)s); return; }
    if (__builtin_expect(!nl_yarn_subdiv(c, &k), 0)) {
        NL_FALLBACK(%(id)s); %(game)s(c); return;
    }
""", note="a strand's adaptive subdivision: chord test, staging array, mid points by the spline row, recursion in host code"),
]

# Functions the bodies above stand in for without being rows: only shapes. `exact`: CRC of the raw words, for the ones
# too short for a shape.


class Part:
    def __init__(self, name, words, crc, calls=None, exact=None):
        self.name, self.words, self.crc, self.calls, self.exact = name, words, crc, calls or {}, exact
        self.span, self.params, self.variants = None, {}, ()

    def shapes(self):
        return ((self.words, self.crc),)


PARTS = {p.name: p for p in [
    Part("gx_empty", 1, 0x80D4CB5A, exact=0x80D4CB5A),  # __GXUpdateBPMask: blr in this SDK build
    Part("gx_set_su_tex_regs", 89, 0x0A8BA463, calls={46: "gx_su_ts", 78: "gx_su_ts"}),
    Part("gx_su_ts", 36, 0xCEBEAAD8),
    Part("gx_set_vcd", 44, 0x5AB39B94),
    Part("gx_set_vat", 32, 0x993CD6C8),
    Part("gx_calc_vlim", 75, 0x6E51AED2),
    Part("gx_set_matrix_index", 34, 0xEDE363BC),
    Part("gx_set_viewport_regs", 36, 0x612E45EC),
    Part("gx_set_projection_regs", 17, 0x749D0F40),
    Part("gx_default_tex_region", 57, 0x443303BE, calls={8: "gx_tex_obj_fmt", 11: "gx_tex_obj_mipmap"}),
    Part("gx_tex_obj_fmt", 2, 0xB8B729CF, exact=0xB8B729CF),
    Part("gx_tex_obj_mipmap", 3, 0x5C9019B3, exact=0x5C9019B3),
    Part("msl_memset", 12, 0x7D2AFF0C, calls={5: "msl_fill_mem"}),
    Part("msl_fill_mem", 45, 0x69E90371),
    # batch spline1: the four basis functions (each the whole recursion, the level-0 constants in other places) and
    # the 2-vector helpers (scale by f1, add, copy: 7, 9 and 5 words that hold no address: their exact words)
    Part("bspline_basis0", 283, 0x568D2813),
    Part("bspline_basis1", 285, 0x2534310C),
    Part("bspline_basis2", 286, 0x03903706),
    Part("bspline_basis3", 284, 0xC0428DF4),
    # the unpacker of a weights word: its exact words (the shape leaves the lis of the int-to-double word out; the
    # words tie it to this build's small-data places: another build of the engine is another part)
    Part("bspline_unpack", 39, 0x8216BC89, exact=0x2B1A8924),
    Part("vec2_scale", 7, 0xFBE10348, exact=0xFBE10348),
    Part("vec2_add", 9, 0xD28736B3, exact=0xD28736B3),
    Part("vec2_copy", 5, 0x86511687, exact=0x86511687),
]}
BATCHES = tuple(sorted({r.batch for r in ROWS if r.batch}))
BY_NAME = {r.name: r for r in ROWS}
# (rows over others are tried first: row_for sorts on r.over, a stable sort over ROWS as it stands)
ROW_ID = {r.name: i for i, r in enumerate(ROWS)}
# Rows shorter than MIN_WORDS are matched on their exact words too (EXACT_WORDS[name] = CRC of the raw words).
EXACT_WORDS = {"ps_mtx_copy": {0x90AEAA44}, "c_strlen": {0xDC373D17}}  # row name -> raw CRCs (one per variant)

STATS = {"rows": {}, "shape_miss": 0}
ENABLED = None  # set by configure(); None = not configured (off)

_WORDS = re.compile(r"/\* ([0-9A-F]{8}): ([0-9A-F]{8}) \*/$", re.M)
_HEAD = re.compile(r"void (f_[0-9A-F]{8})\(Cpu\* __restrict c\) \{\n")

BRANCH, ADDI, ADDIS, ORI = 18, 14, 15, 24
LOADS_AND_STORES = set(range(32, 56))
SMALL_DATA = {2, 13}


def _branch_target(addr, w):
    li = w & 0x03FFFFFC
    if li & 0x02000000:
        li -= 0x04000000
    return (addr + li) & 0xFFFFFFFF


RA_DEST = set(range(20, 32))  # rlwimi .. andis., and opcode 31's logical forms: the result goes to the rA field


def _hardware_hi(w):
    """a lis of a hardware register's high half (0xCC00 / 0xCC01 / 0xCD00 ...): the same address in every title, so the
    shape keeps it (a store to another register is not the same code)"""
    return (w >> 8) & 0xFF in (0xCC, 0xCD)


def normalise(words, start=0):
    """the words as the shape sees them (see the module text); start = the function's address (for b / bl targets).
    A lis's low half is blanked only when the register is then used as an address (addi / ori / load / store based on
    it) before anything else writes it; a lis that loads a plain constant keeps it, and so does one of a hardware
    register's address (with the displacements based on it). r0 is never an address base."""
    out, lis, blank = [], {}, set()  # lis: register -> index of the lis word that set it
    end = start + 4 * len(words)
    for k, w in enumerate(words):
        op, d, a = w >> 26, (w >> 21) & 31, (w >> 16) & 31
        writes, keep = {d}, None
        if op == BRANCH:
            writes = set()
            if not w & 2:
                t = _branch_target(start + 4 * k, w)
                if w & 1 or not start <= t < end:
                    w &= 0xFC000003
        elif op == ADDIS and a == 0:
            writes = set()
            if d:
                keep = (d, k)
        elif op != BRANCH and a in lis and _hardware_hi(words[lis[a]]) and (op == ADDI or op in LOADS_AND_STORES):
            if op == ADDI:
                keep = (d, lis[a])
        elif op == ORI and d in lis and _hardware_hi(words[lis[d]]):
            writes, keep = {a}, (a, lis[d])
        elif op == ORI and d in lis:  # ori rA, rS, lo: rS is the d field here
            blank.add(lis[d])
            w &= 0xFFFF0000
            writes = {a}
            keep = (a, lis[d])
        elif op == ADDI and a and (a in lis or a in SMALL_DATA):
            if a in lis:
                blank.add(lis[a])
                keep = (d, lis[a])
            w &= 0xFFFF0000
        elif op in LOADS_AND_STORES and a and (a in lis or a in SMALL_DATA):
            if a in lis:
                blank.add(lis[a])
            w &= 0xFFFF0000
        if op in RA_DEST:
            writes = writes | {a}
        for r in writes:
            lis.pop(r, None)
        if keep:
            lis[keep[0]] = keep[1]
        out.append(w)
    for k in blank:
        out[k] &= 0xFFFF0000
    return out


def shape(words, start=0):
    return len(words), zlib.crc32(b"".join(w.to_bytes(4, "big") for w in normalise(words, start)))


def raw_crc(words):
    return zlib.crc32(b"".join(w.to_bytes(4, "big") for w in words))


def _s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


class NoParam(Exception):
    """a param's words disagree or its part is not found: the row is not placed"""


def _abs(words, i, j):
    hi, lo = words[i], words[j]
    lo_v = (lo & 0xFFFF) if lo >> 26 == ORI else _s16(lo)
    return (((hi & 0xFFFF) << 16) + lo_v) & 0xFFFFFFFF


def _one(values, what):
    values = set(values)
    if len(values) != 1:
        raise NoParam("%s: %d values" % (what, len(values)))
    return values.pop()


def _callee(row, words, addr, words_at, i):
    """(the shape named at word i, its address, its words)"""
    sub = named(row.calls[i])
    at = _branch_target(addr + 4 * i, words[i])
    return sub, at, whole_words(sub, words_at, at)


def _state_loads(row, words, addr, words_at):
    """the displacement of every lwz from r2, in the row's code and in its callees'"""
    out = [_s16(w) for w in words if w >> 26 == 32 and (w >> 16) & 31 == 2]
    for i in row.calls:
        sub, at, w = _callee(row, words, addr, words_at, i)
        out += _state_loads(sub, w, at, words_at)
    return out


def _near(part, words_at, addr, reach=0x20000):
    sub, found = named(part), []
    for a in range(max(addr - reach, 0), addr + reach, 4):
        if words_at(a, sub.words) and matches(sub, words_at, a):
            found.append(a)
    return _one(found, "near %s" % part)


def _param(row, p, words, addr, words_at):
    if p[0] == "sda":
        return "%d" % _one([_s16(words[i]) for i in p[1:]], "sda")
    if p[0] == "abs":
        return "0x%08Xu" % _one([_abs(words, p[k], p[k + 1]) for k in range(1, len(p), 2)], "abs")
    if p[0] == "state":
        return "%d" % _one(_state_loads(row, words, addr, words_at), "state")
    if p[0] == "self":
        return "0x%08Xu" % addr
    if p[0] == "near":
        return "0x%08Xu" % _near(p[1], words_at, addr)
    if p[0] == "in":
        sub, at, w = _callee(row, words, addr, words_at, p[1])
        return _param(sub, p[2], w, at, words_at)
    if p[0] in ("callee", "self_call"):
        for i in p[1:]:
            if words[i] >> 26 != BRANCH or words[i] & 3 != 1:
                raise NoParam("callee: word %d is no bl" % i)
        target = _one([_branch_target(addr + 4 * i, words[i]) for i in p[1:]], "callee")
        if p[0] == "self_call" and target != addr:
            raise NoParam("self_call: the calls go to %08X, not the function itself" % target)
        return "f_%08X" % target
    if p[0] == "enabled":
        return "1" if ENABLED and p[1] in ENABLED else "0"
    raise ValueError("%s: unknown param kind %r" % (row.name, p[0]))


def param_values(row, words, addr=0, words_at=None):
    """the row's params from its words (the span's, when it has one). Raises NoParam."""
    if row.span:
        words = whole_words(row, words_at, addr)
    values = {name: _param(row, p, words, addr, words_at) for name, p in row.params.items()}
    state = [values[name] for name, p in row.params.items() if p[0] == "state"]
    for name, p in row.params.items():
        if p[0] == "near" and state:  # code the body stands in for: it must use the same state block
            at, sub = int(values[name].rstrip("u"), 16), named(p[1])
            loads = _state_loads(sub, words_at(at, sub.words), at, words_at)
            _one([int(state[0])] + loads, "state of %s" % p[1])
    return values


def configure(title_on, env=None):
    """the rows on for this translation: the title's profile, then WII_RECOMP_NATIVELIB(_OFF)"""
    global ENABLED
    env = dict(os.environ if env is None else env)
    for option in ("NATIVELIB", "NATIVELIB_BATCH", "NATIVELIB_OFF"):
        key = "NATIVEU_WII_ENGINE_" + option
        if key in env:
            env["WII_RECOMP_" + option] = env[key]
    on = {"1": True, "0": False}.get(env.get("WII_RECOMP_NATIVELIB", ""), bool(title_on))
    batches = title_on if isinstance(title_on, frozenset) else frozenset()
    if "WII_RECOMP_NATIVELIB_BATCH" in env:
        batches = {x.strip() for x in env["WII_RECOMP_NATIVELIB_BATCH"].split(",") if x.strip()} - {"none"}
        batches = set(BATCHES) if batches == {"all"} else batches
        if batches - set(BATCHES):
            raise ValueError("WII_RECOMP_NATIVELIB_BATCH: unknown batches %s" % ", ".join(sorted(batches - set(BATCHES))))
    off = {x.strip() for x in env.get("WII_RECOMP_NATIVELIB_OFF", "").split(",") if x.strip()}
    unknown = off - set(BY_NAME)
    if unknown:
        raise ValueError("WII_RECOMP_NATIVELIB_OFF: unknown rows %s" % ", ".join(sorted(unknown)))
    ENABLED = {r.name for r in ROWS if on and r.name not in off and r.exact and r.crc
               and (r.batch is None or r.batch in batches)}
    ENABLED -= {r.name for r in ROWS if r.over and r.over not in ENABLED}  # a row over another: only with that one on
    STATS["rows"].clear()
    STATS["shape_miss"] = 0
    return ENABLED


def named(name):
    return BY_NAME.get(name) or PARTS[name]


def has_shape(row, words, start):
    if (len(words), shape(words, start)[1]) not in row.shapes():
        return False
    if isinstance(row, Part):
        return row.exact is None or raw_crc(words) == row.exact
    if row.span and row.words < MIN_WORDS:  # the span is the long shape
        return True
    if (row.words < MIN_WORDS and not row.shape_enough) or row.name in EXACT_WORDS:
        return raw_crc(words) in EXACT_WORDS.get(row.name, ())
    return True


def whole_words(row, words_at, addr):
    """the words `calls` and `params` count in: the span's, else the function's (None: not that code)"""
    if row.span:
        return words_at(addr, row.span[0]) if words_at else None
    for n, _ in row.shapes():
        words = words_at(addr, n) if words_at else None
        if words and len(words) == n and has_shape(row, words, addr):
            return words
    return None


def callee_words(row):
    """the words of the row's `callee` params: calls the body makes as the game's code does"""
    return {i for p in row.params.values() if p[0] in ("callee", "self_call") for i in p[1:]}


def unnamed_calls(row, words):
    return [i for i, w in enumerate(words) if w >> 26 == BRANCH and w & 1 and i not in row.calls
            and i not in getattr(row, "cold", ()) and i not in callee_words(row)]


def saves_registers(words_at, addr):
    """the compiler's helper that stores or loads rN..r31 below r11 (_savegpr_N / _restgpr_N), entered at rN"""
    first = words_at(addr, 1)
    if not first:
        return False
    op, r = first[0] >> 26, (first[0] >> 21) & 31
    want = [(op << 26) | (k << 21) | (11 << 16) | ((-4 * (32 - k)) & 0xFFFF) for k in range(r, 32)] + [0x4E800020]
    return op in (32, 36) and r >= 14 and words_at(addr, len(want)) == want


def matches(row, words_at, addr, depth=0):
    """True when the function at addr has the row's shape (its span's too), and so do the callees it names.
    words_at(addr, n) gives n instruction words (or None past the text)."""
    if depth > 4:
        return False
    for n, _ in row.shapes():
        words = words_at(addr, n)
        if words and len(words) == n and has_shape(row, words, addr):
            break
    else:
        return False
    if row.span:
        words = words_at(addr, row.span[0])
        if not words or shape(words, addr) != tuple(row.span):
            return False
    for i in unnamed_calls(row, words):  # the shape leaves the target out, so it would go unseen
        if words[i] & 2 or not saves_registers(words_at, _branch_target(addr + 4 * i, words[i])):
            return False
    for i, callee in row.calls.items():
        if words[i] >> 26 != BRANCH or words[i] & 2 or not words[i] & 1:
            return False
        if not matches(named(callee), words_at, _branch_target(addr + 4 * i, words[i]), depth + 1):
            return False
    return True


def extent(row):
    """the words a row is matched on from its entry (its function as SWHD cuts it): its longest shape's"""
    return max(n for n, _ in row.shapes())


def overlapping(ranges, entries, words_at):
    """The keys of `ranges` ({key: (lo, hi)}, code addresses lo <= a < hi) that meet a row's own words or start just
    past them: from an entry where a row on in this translation has its shape (its span's too), over the words it is
    matched on, which end where the next function starts. swhd_wii.py's WII_SWHD_JT_SWITCH leaves a switch whose site,
    cases or the code between meet them as it was: putting the cases back into the function makes its text longer
    than the row's words (or takes the row's start into another function), and the row is not placed (Kirby's
    GXInitTexObj, GXSetVtxDesc, GXSetVtxAttrFmt and GXSetTexCoordGen2 went MISSING). A switch further on in a row's
    span changes no text the row is matched on: it is taken."""
    rows = [r for r in ROWS if ENABLED and r.name in ENABLED and r.body is not None]
    if not rows:
        return set()
    reach = 4 * max(extent(r) for r in rows)
    order = sorted(entries)
    seen, out = {}, set()
    for key, (lo, hi) in ranges.items():
        for e in order[bisect.bisect_left(order, lo - reach):bisect.bisect_left(order, hi)]:
            for r in rows:
                if lo <= e + 4 * extent(r):  # (a case just past them: the function ends there)
                    if (r.name, e) not in seen:
                        seen[(r.name, e)] = matches(r, words_at, e)
                    if seen[(r.name, e)]:
                        out.add(key)
    return out


def text_words(text):
    """(address, words) of a function's C text, its words in order once each (None if they are not contiguous)"""
    seen = []
    for a, w in _WORDS.findall(text):
        a = int(a, 16)
        if not seen or seen[-1][0] != a:
            seen.append((a, int(w, 16)))
    if not seen:
        return None, None
    start = seen[0][0]
    if any(a != start + 4 * k for k, (a, _) in enumerate(seen)):
        return start, None
    return start, [w for _, w in seen]


def needs_words_at(row):
    """the row is matched or its params are read beyond its own function"""
    return bool(row.calls or row.span or any(p[0] in ("near", "in") for p in row.params.values()))


def row_for(text, words_at=None):
    """the row (on in this translation) whose shape the function's C text has, or None"""
    if not ENABLED:
        return None
    addr, words = text_words(text)
    if not words:
        return None
    for r in sorted(ROWS, key=lambda r: not r.over):
        if r.name not in ENABLED or r.body is None:
            continue
        if not any(len(words) == n for n, _ in r.shapes()) or not has_shape(r, words, addr):
            continue
        if needs_words_at(r) or unnamed_calls(r, words):
            try:
                if words_at is None or not matches(r, words_at, addr):
                    raise NoParam("callees or span")
                param_values(r, words, addr, words_at)
            except NoParam:
                STATS["shape_miss"] += 1
                continue
        STATS["rows"].setdefault(r.name, []).append(addr)
        return r
    return None


RUNTIME_INCLUDE = '#include "../../runtime/swhd/wii_nativelib.h"\n'


def body_text(row, addr, head, game_text, words, words_at=None):
    """the replacement: the game's code kept as s_X_game (cold: the run-time word's and the guards' way back), then the
    host body behind the row's run-time state"""
    game_name = "s_%08X_game" % addr
    game = "static __attribute__((noinline, cold)) " + game_text.replace(head, "void %s(Cpu* __restrict c) {\n" % game_name, 1)
    rid = ROW_ID[row.name]
    values = dict(param_values(row, words, addr, words_at), game=game_name, id=rid, bs_id=ROW_ID["bspline2_eval"])
    off = "%s(c); return;" % game_name
    if row.over and ENABLED and row.over in ENABLED:  # off: the row it stands over (its own state, count, guard, body)
        base = BY_NAME[row.over]
        bid = ROW_ID[base.name]
        bvalues = dict(param_values(base, words, addr, words_at), game=game_name, id=bid)
        off = ("\n        if (__builtin_expect(wii_nl_state[%d] != 1, 0) && !wii_nl_on(%d)) { %s(c); return; }\n"
               "        if (__builtin_expect(wii_nl_count, 0)) wii_nl_hit(%d);\n        {\n%s        }\n        return;\n    "
               % (bid, bid, game_name, bid, "".join("    " + ln + "\n" for ln in (base.body % bvalues).splitlines())))
    check = ("    if (__builtin_expect(wii_nl_state[%d] != 1, 0) && !wii_nl_on(%d)) { %s }\n"
             "    if (__builtin_expect(wii_nl_count, 0)) wii_nl_hit(%d);\n" % (rid, rid, off, rid))
    enter = "    PPC_ENTER_FN(0x%08Xu, f_%08X);\n" % (addr, addr)
    return (RUNTIME_INCLUDE + row.helper + game + "\n" + head + enter + check +
            "    /* wii_nativelib row %s at %08X */\n" % (row.name, addr) + row.body % values + "}")


_PLACED = re.compile(r"/\* wii_nativelib row ([a-z0-9_]+) at ([0-9A-F]{8}) \*/")


def collect(text):
    """the rows placed in a generated file (the translator may write functions in worker processes, whose STATS the
    parent never sees): fills STATS from the text"""
    for name, a in _PLACED.findall(text):
        at = STATS["rows"].setdefault(name, [])
        if int(a, 16) not in at:
            at.append(int(a, 16))


def transform(text, words_at=None):
    """a function's C text as SWHD's recomp.py wrote it, or its replacement (None: not a row)"""
    h = _HEAD.search(text)
    if not h or h.start() != 0:
        return None
    row = row_for(text, words_at)
    if row is None:
        return None
    addr, words = text_words(text)
    return body_text(row, addr, h.group(0), text, words, words_at)


def title_rows(path):
    """configs/<title>/native.txt: ([(address, row name)], what configure() takes: False, True, or the batches on as a
    frozenset). Lines `ADDR row  # comment`, `nativelib on|off`, `batch NAME on|off`"""
    out, on, batches = [], False, set()
    if not path or not os.path.exists(path):
        return out, on
    with open(path) as f:
        lines = f.read().splitlines()
    for ln in lines:
        ln = ln.split("#", 1)[0].strip()
        if not ln:
            continue
        parts = ln.split()
        if len(parts) < 2:
            raise ValueError("%s: line %r: want `ADDR row` or `nativelib on|off`" % (path, ln))
        a, name = parts[:2]
        if a == "nativelib":
            if name not in ("on", "off"):
                raise ValueError("%s: `nativelib %s`: on or off" % (path, name))
            on = name == "on"
            continue
        if a == "batch":
            if name not in BATCHES or len(parts) != 3 or parts[2] not in ("on", "off"):
                raise ValueError("%s: line %r: want `batch %s on|off`" % (path, ln, "|".join(BATCHES)))
            (batches.add if parts[2] == "on" else batches.discard)(name)
            continue
        if name not in BY_NAME:
            raise ValueError("%s: unknown row %s" % (path, name))
        out.append((int(a, 16), name))
    return out, frozenset(batches) if on and batches else on


def report(expected=()):
    """lines for the translation's log: rows placed, and title rows the scan did not place"""
    if ENABLED is None:
        return "wii native library: not configured\n"
    lines = ["wii native library (wii_nativelib.py): %s" % ("on, %d rows" % len(ENABLED) if ENABLED else "off")]
    for r in ROWS:
        if r.batch and r.name not in ENABLED:
            continue
        at = STATS["rows"].get(r.name, [])
        lines.append("  %-22s %s" % (r.name, " ".join("%08X" % a for a in at) if at else "-"))
    placed = {(a, n) for n, v in STATS["rows"].items() for a in v}
    placed |= {(a, BY_NAME[n].over) for a, n in placed if BY_NAME[n].over}  # a row over another places that one too
    for a, n in expected:
        if n in ENABLED and (a, n) not in placed:
            lines.append("  MISSING title row %s at %08X (its code differs from the row's shape)" % (n, a))
    if STATS["shape_miss"]:
        lines.append("  shapes whose callees, span or params differ: %d" % STATS["shape_miss"])
    return "\n".join(lines) + "\n"

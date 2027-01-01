"""Translate Espresso PowerPC instructions to C statements.

Each instruction becomes a C statement operating on `Cpu* c` (see
runtime/include/ppc.h). Control flow is handled by the caller through the
Ctx callbacks: `branch(target)` returns C for a jump, `call(target)` for a call.

Semantics follow Cemu's interpreter (src/Cafe/HW/Espresso/Interpreter).
"""
import os
import sys


def sext16(v):
    return v - 0x10000 if v & 0x8000 else v


def sext(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


def mask(mb, me):
    """PowerPC MASK(mb, me) with bit 0 = MSB."""
    m = 0
    i = mb
    while True:
        m |= 1 << (31 - i)
        if i == me:
            break
        i = (i + 1) & 31
    return m


class Unhandled(Exception):
    pass


R = lambda n: "c->r[%d]" % n
F0 = lambda n: "c->f[%d].ps0" % n
F1 = lambda n: "c->f[%d].ps1" % n

# ---- single-precision register halves (round25 left out) ----
# fmuls, fmadds and the ps_mul/ps_madd family round their multiplier operand to 25 mantissa bits
# (round25, ppc.h), as the Wii U's FPU does: on the Switch that moves the value to an integer
# register and back for every multiplication. A value that is already single precision (loaded by
# lfs or psq_l, or the result of a single-precision instruction) has no bits below those, so round25
# returns it unchanged. recomp.py follows which register halves hold such values through each
# function (forward dataflow over its branches; the callee-saved f14-f31 survive calls) and the
# translation leaves round25 out for them. WWHD_RECOMP_SINGLE=0 turns it off;
# WWHD_RECOMP_SINGLE_CHECK=1 checks every operand left as it is at run time (ppc_single_check).
_os = __import__("os")
SINGLE = _os.environ.get("WWHD_RECOMP_SINGLE", "1") != "0"
SINGLE_CHECK = _os.environ.get("WWHD_RECOMP_SINGLE_CHECK", "0") == "1"
fp_state = 0  # bit 2n + half: register n's half (0 ps0, 1 ps1) holds a single-precision value
cur_addr = 0  # the instruction being translated (for the check build)
# multiplier operands: rounded, left as they are; (recomp-fused) single-precision results computed in float
# (FUSED), of which fused multiply-adds; epilogue isyncs left out (ISYNC_EPILOGUE)
single_stats = [0, 0, 0, 0, 0, 0]  # ... and FPR slot accesses kept in locals (FPR_SLOTS)
SAVED_FPRS = sum(3 << (2 * n) for n in range(14, 32))  # f14-f31, both halves


# ---- (recomp-fused) single-precision arithmetic in float ----
# A single-precision instruction (fadds fsubs fmuls fdivs fmadds fmsubs fnmadds fnmsubs, and the paired-single
# arithmetic per slot) whose operands all hold single-precision values (fp_state) is computed in float:
# - fmadds and its family as one fused single operation (__builtin_fmaf: AArch64 fmadd s): the exact a*c+b rounded
#   once to single, which is what the PowerPC computes (Dolphin's hardware-tested NI_madd: "only rounds once to
#   32-bit"). The double form it replaces (a*c exact in double, + b rounded to double, then to single) rounds twice
#   and is one unit in the last place off when the double sum lands on a midpoint between two singles: rare, and
#   the float form is the right one there.
# - fadds fsubs fmuls fdivs as the float operation: for these, rounding first to double (53 bits) and then to single
#   (24) is the same as rounding once (53 >= 2*24 + 2), so the result is bit-identical to the double form.
# Both forms give the same result for zeros, infinities, subnormals (the host does not flush them) and overflow; a
# NaN stays a NaN (which payload, when two operands are NaNs, is the host's choice in either form; the subtracting
# forms (fmsubs ps_msub and the negated ones) negate frB first, so a NaN frB comes back with its sign flipped; the
# --ppc-nan-propagation builds wrap both in ppc_nan2/ppc_nan3). The value stays in a float register through a chain
# (clang folds (float)(double)x). WWHD_RECOMP_FUSED_SINGLE=0 keeps the double forms (A/B; tests).
_pass_on = lambda v: _os.environ.get(v, "0" if _os.environ.get("WWHD_RECOMP_PLAIN") == "1" else "1") != "0"  # = pass_on
FUSED = _pass_on("WWHD_RECOMP_FUSED_SINGLE")
# the compiler's isync after an epilogue's FPR reload (isyncfree.py) is left out: WWHD_RECOMP_ISYNC_EPILOGUE=0 keeps it
ISYNC_EPILOGUE = _pass_on("WWHD_RECOMP_ISYNC_EPILOGUE")
isync_free = frozenset()  # their addresses (fork_passes.fork_prepare)
# the compiler's FPR save slots in locals (slotelide.py): WWHD_RECOMP_FPR_SLOTS=1 (off by default: it changes the
# control flow of the functions it touches, so a PGO profile made before drops theirs; ASA has no profile)
FPR_SLOTS = _os.environ.get("WWHD_RECOMP_FPR_SLOTS", "0") == "1"
slot_at = {}  # this function's: address -> (kind, n, offset) (fork_passes.fork_begin_function)


def slot_name(off):
    return "fsl_%s%X" % ("m" if off < 0 else "", abs(off))


def slot_text(d, kind, off):
    """an FPR save slot's store or reload as a local (slotelide.py); bit for bit the memory round trip"""
    v = slot_name(off)
    single_stats[5] += 1
    if kind == "save8":
        return "%s = %s;" % (v, F0(d))
    if kind == "save4":  # stfs then lfs: a single-precision value comes back as it is
        return "%s = %s;" % (v, F0(d) if is_single(d, 0) else "ppc_stfs_lfs(%s)" % F0(d))
    if kind == "load8":
        return "%s = %s;" % (F0(d), v)
    return "{ double v = %s; %s = v; %s = v; }" % (v, F0(d), F1(d))


def is_single(n, half):
    return SINGLE and bool(fp_state >> (2 * n + half) & 1)


def fsingle(kind, x, y, z=None):
    """the float form of a single-precision operation on register halves x, y (and z), each (n, half): kind is
    div sub add mul (x op y) or madd msub nmadd nmsub (x * y +- z, negated); None unless FUSED and every operand
    holds a single-precision value"""
    ops = (x, y) if z is None else (x, y, z)
    if not FUSED or not all(is_single(*o) for o in ops):
        return None
    f = ["(float)%s" % (F0(n) if h == 0 else F1(n)) for n, h in ops]
    if SINGLE_CHECK:  # check builds: every operand taken as single is checked at run time (ppc_single_check)
        f = ["(float)ppc_single_check(%s, 0x%08Xu)" % (F0(n) if h == 0 else F1(n), cur_addr) for n, h in ops]
    single_stats[2] += 1
    if kind in ("div", "sub", "add", "mul"):
        return "(double)(%s %s %s)" % (f[0], {"div": "/", "sub": "-", "add": "+", "mul": "*"}[kind], f[1])
    single_stats[3] += 1
    neg = "-" if kind in ("msub", "nmsub") else ""
    e = "(double)__builtin_fmaf(%s, %s, %s%s)" % (f[0], f[1], neg, f[2])
    # the negation of the rounded single (ppc.h ppc_f32_rounded: clang would make it fnmadd, wrong for an exact zero)
    return "-(double)ppc_f32_rounded(%s)" % e[len("(double)"):] if kind in ("nmadd", "nmsub") else e


def M(n, half):
    """the multiplier operand of a single-precision multiplication: register n, half 0 (ps0) or 1"""
    e = F0(n) if half == 0 else F1(n)
    if SINGLE and fp_state >> (2 * n + half) & 1:
        single_stats[1] += 1
        return "ppc_single_check(%s, 0x%08Xu)" % (e, cur_addr) if SINGLE_CHECK else e
    single_stats[0] += 1
    return "round25(%s)" % e


def fp_transfer(state, w, call_keeps_saved):
    """the single-precision halves after the instruction w, given those before it. A call keeps the
    callee-saved halves only when call_keeps_saved (ordinary callees restore f14-f31)."""
    op = w >> 26
    d, a, b, cc = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31
    k = lambda n, half: bool(state >> (2 * n + half) & 1)

    def put(n, s0, s1):
        m = 3 << (2 * n)
        return (state & ~m) | (int(s0) << (2 * n)) | (int(s1) << (2 * n + 1))

    if (op in (16, 18) and w & 1) or (op == 19 and ((w >> 1) & 0x3FF) in (16, 528) and w & 1):
        return state & SAVED_FPRS if call_keeps_saved else 0
    if op in (48, 49, 56, 57):  # lfs lfsu psq_l psq_lu (both halves)
        return put(d, True, True)
    if op in (50, 51):  # lfd lfdu (ps0 only)
        return put(d, False, k(d, 1))
    if op == 59:  # single-precision arithmetic: both halves get the rounded result
        return put(d, True, True)
    if op == 31:
        xo = (w >> 1) & 0x3FF
        if xo in (535, 567):  # lfsx lfsux
            return put(d, True, True)
        if xo in (599, 631):  # lfdx lfdux
            return put(d, False, k(d, 1))
        return state
    if op == 63:  # double-precision forms write ps0 only
        xo5 = (w >> 1) & 31
        xo = (w >> 1) & 0x3FF
        if xo5 == 23:  # fsel: one of its inputs
            return put(d, k(b, 0) and k(cc, 0), k(d, 1))
        if xo5 in (18, 20, 21, 22, 25, 26, 28, 29, 30, 31):
            return put(d, False, k(d, 1))
        if xo in (0, 32, 64, 711, 134, 38, 70):  # compares, FPSCR moves: no register written
            return state
        if xo == 12:  # frsp
            return put(d, True, True)
        if xo in (72, 40, 264, 136):  # fmr fneg fabs fnabs: ps0 from frB
            return put(d, k(b, 0), k(d, 1))
        return put(d, False, k(d, 1))  # fctiw(z), mffs, anything else
    if op == 4:  # paired singles
        xo5 = (w >> 1) & 31
        xo = (w >> 1) & 0x3FF
        if xo5 == 10:  # ps_sum0: ps1 from frC
            return put(d, True, k(cc, 1))
        if xo5 == 11:  # ps_sum1: ps0 from frC
            return put(d, k(cc, 0), True)
        if xo5 == 23:  # ps_sel
            return put(d, k(b, 0) and k(cc, 0), k(b, 1) and k(cc, 1))
        if xo5 in (12, 13, 14, 15, 18, 20, 21, 24, 25, 26, 28, 29, 30, 31):
            return put(d, True, True)
        if xo5 == 6:  # psq_lx psq_lux
            return put(d, True, True)
        if xo5 == 7:  # psq_stx psq_stux
            return state
        if xo in (0, 32, 64, 96, 1014):  # compares, dcbz_l
            return state
        if xo in (40, 72, 136, 264):  # ps_neg ps_mr ps_nabs ps_abs
            return put(d, k(b, 0), k(b, 1))
        if xo in (528, 560, 592, 624):  # ps_merge
            src = {528: ((a, 0), (b, 0)), 560: ((a, 0), (b, 1)), 592: ((a, 1), (b, 0)), 624: ((a, 1), (b, 1))}[xo]
            return put(d, k(*src[0]), k(*src[1]))
        return put(d, False, False)
    return state


def pass_on(var):
    """The switch of a code-quality pass (recomp.py's usage text): on unless var=0. With
    WWHD_RECOMP_PLAIN=1 every pass is off unless its own variable is 1."""
    return os.environ.get(var, "0" if os.environ.get("WWHD_RECOMP_PLAIN") == "1" else "1") != "0"




# PowerPC NaN propagation (recomp.py --ppc-nan-propagation; off for the game port): the arithmetic float
# instructions return the NaN operand the hardware would (ppc_nan.h) instead of whichever NaN the host
# compiler's operand order gives. Off, every expression is emitted exactly as before.
NAN_PROPAGATION = False


def nan2(x, y, e):
    """e (an expression of two NaN-relevant operands, x before y) under the PowerPC NaN rule, if on."""
    return "ppc_nan2(%s, %s, %s)" % (x, y, e) if NAN_PROPAGATION else e


def nan3(a, b, c, e):
    """e (an fmadd-family expression of frA, frB, frC) under the PowerPC NaN rule, if on."""
    return "ppc_nan3(%s, %s, %s, %s)" % (a, b, c, e) if NAN_PROPAGATION else e


def ra0(a):
    """(rA|0) operand."""
    return "0u" if a == 0 else R(a)


def cond_expr(bo, bi):
    """C condition for a bc-family branch; the CTR decrement is emitted separately."""
    parts = []
    if not (bo & 0x04):
        parts.append("c->ctr == 0" if bo & 0x02 else "c->ctr != 0")
    if not (bo & 0x10):
        parts.append("c->cr[%d]" % bi if bo & 0x08 else "!c->cr[%d]" % bi)
    return " && ".join(parts) if parts else None


def rc(w, dst_expr):
    return " cr0_rc(c, %s);" % dst_expr if w & 1 else ""


def link_code(ctx, addr, tgt):
    """The return-address store of a bl: the fork's ForkPasses.link where the context has it (the game
    build), otherwise upstream's plain store (guest-mod Translator)."""
    link = getattr(ctx, "link", None)
    return link(addr, tgt) if link else "c->lr = 0x%08Xu; " % (addr + 4)


def translate(addr, w, ctx):
    """Return C source for the instruction word `w` at `addr`."""
    op = w >> 26
    d = (w >> 21) & 31
    a = (w >> 16) & 31
    b = (w >> 11) & 31
    cc = (w >> 6) & 31
    simm = sext16(w & 0xFFFF)
    uimm = w & 0xFFFF

    # --- immediate-reloc overrides (data imports) ---
    if addr in ctx.imm_override:
        value = ctx.imm_override[addr]
        # instruction forms using a relocated immediate: addi/addis/lwz etc.
        simm = sext16(value)
        uimm = value

    if op == 18:  # b / ba / bl / bla
        tgt = (sext(w & 0x03FFFFFC, 26) + (0 if w & 2 else addr)) & 0xFFFFFFFF
        if w & 1:
            if tgt == addr + 4 and w == 0x48000005:  # (pmcs-exp) "bl $+4": LR = the next address, no call (analyze.is_pic_base)
                return "c->lr = 0x%08Xu;" % (addr + 4)
            return link_code(ctx, addr, tgt) + ctx.call(addr, tgt)
        return ctx.branch(addr, tgt)

    if op == 16:  # bc
        bo, bi = d, a
        tgt = (sext(w & 0xFFFC, 16) + (0 if w & 2 else addr)) & 0xFFFFFFFF
        pre = "" if bo & 0x04 else "c->ctr--; "
        cond = cond_expr(bo, bi)
        if w & 1:
            body = link_code(ctx, addr, tgt) + ctx.call(addr, tgt)
        else:
            body = ctx.branch(addr, tgt)
        return pre + ("if (%s) { %s }" % (cond, body) if cond else body)

    if op == 19:
        xo = (w >> 1) & 0x3FF
        if xo in (16, 528):  # bclr / bcctr
            bo, bi = d, a
            if xo == 528 and not (bo & 0x04):
                raise Unhandled("bcctr with ctr decrement")
            pre = "" if bo & 0x04 else "c->ctr--; "
            cond = cond_expr(bo, bi)
            src = "c->lr" if xo == 16 else "c->ctr"
            if w & 1:
                body = "{ uint32_t t = %s; c->lr = 0x%08Xu; c->pc = t; PPC_ICALL(c, t); }" % (src, addr + 4)
            elif xo == 16:
                body = ctx.ret()
            else:
                body = ctx.indirect_jump(addr)
            return pre + ("if (%s) { %s }" % (cond, body) if cond else body)
        crop = {257: "&", 449: "|", 193: "^"}
        if xo in crop:
            return "c->cr[%d] = c->cr[%d] %s c->cr[%d];" % (d, a, crop[xo], b)
        if xo == 225:  # crnand
            return "c->cr[%d] = !(c->cr[%d] & c->cr[%d]);" % (d, a, b)
        if xo == 33:  # crnor
            return "c->cr[%d] = !(c->cr[%d] | c->cr[%d]);" % (d, a, b)
        if xo == 289:  # creqv
            return "c->cr[%d] = !(c->cr[%d] ^ c->cr[%d]);" % (d, a, b)
        if xo == 129:  # crandc
            return "c->cr[%d] = c->cr[%d] & !c->cr[%d];" % (d, a, b)
        if xo == 417:  # crorc
            return "c->cr[%d] = c->cr[%d] | !c->cr[%d];" % (d, a, b)
        if xo == 0:  # mcrf
            fd, fs = d >> 2, a >> 2
            return "memmove(&c->cr[%d], &c->cr[%d], 4);" % (4 * fd, 4 * fs)
        if xo == 150:  # isync: orders later loads after earlier ones (acquire on Espresso's lock idioms)
            if ISYNC_EPILOGUE and cur_addr in isync_free:  # (recomp-fused) the compiler's epilogue one (isyncfree.py)
                single_stats[4] += 1
                return "; /* isync (epilogue) */"
            return "__atomic_thread_fence(__ATOMIC_ACQUIRE);"
        raise Unhandled("op19 xo=%d" % xo)

    # --- integer immediate ---
    if op == 14:  # addi / li
        return "%s = %s + 0x%08Xu;" % (R(d), ra0(a), simm & 0xFFFFFFFF)
    if op == 15:  # addis / lis
        return "%s = %s + 0x%08Xu;" % (R(d), ra0(a), (uimm << 16) & 0xFFFFFFFF)
    if op in (12, 13):  # addic / addic.
        s = "{ uint64_t t = (uint64_t)%s + 0x%08Xu; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }" % (
            R(a), simm & 0xFFFFFFFF, R(d))
        return s + (" cr0_rc(c, %s);" % R(d) if op == 13 else "")
    if op == 8:  # subfic
        return "{ uint64_t t = (uint64_t)(uint32_t)~%s + 0x%08Xu + 1; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }" % (
            R(a), simm & 0xFFFFFFFF, R(d))
    if op == 7:  # mulli (unsigned: the same low 32 bits, without signed overflow in C)
        return "%s = %s * 0x%08Xu;" % (R(d), R(a), simm & 0xFFFFFFFF)
    if op == 10:  # cmpli
        return "cr_set_u(c, %d, %s, 0x%04Xu);" % (d >> 2, R(a), uimm)
    if op == 11:  # cmpi
        return "cr_set_s(c, %d, (int32_t)%s, %d);" % (d >> 2, R(a), simm)
    if op == 24:  # ori
        return ";" if (a == d == 0 and uimm == 0) else "%s = %s | 0x%04Xu;" % (R(a), R(d), uimm)
    if op == 25:
        return "%s = %s | 0x%08Xu;" % (R(a), R(d), uimm << 16)
    if op == 26:
        return "%s = %s ^ 0x%04Xu;" % (R(a), R(d), uimm)
    if op == 27:
        return "%s = %s ^ 0x%08Xu;" % (R(a), R(d), uimm << 16)
    if op == 28:  # andi.
        return "%s = %s & 0x%04Xu; cr0_rc(c, %s);" % (R(a), R(d), uimm, R(a))
    if op == 29:  # andis.
        return "%s = %s & 0x%08Xu; cr0_rc(c, %s);" % (R(a), R(d), uimm << 16, R(a))

    # --- rotates ---
    if op in (20, 21, 23):
        sh, mb, me = b, cc, (w >> 1) & 31
        m = mask(mb, me)
        if op == 21:  # rlwinm
            rot = "rotl32(%s, %d)" % (R(d), sh) if sh else R(d)
            s = "%s = %s & 0x%08Xu;" % (R(a), rot, m)
        elif op == 20:  # rlwimi
            s = "%s = (rotl32(%s, %d) & 0x%08Xu) | (%s & 0x%08Xu);" % (R(a), R(d), sh, m, R(a), (~m) & 0xFFFFFFFF)
        else:  # rlwnm
            s = "%s = rotl32(%s, %s & 31) & 0x%08Xu;" % (R(a), R(d), R(b), m)
        return s + rc(w, R(a))

    # --- load / store D-form ---
    ld = {32: ("ld32", ""), 34: ("ld8", ""), 40: ("ld16", ""), 42: ("ld16", "(uint32_t)(int32_t)(int16_t)")}
    if op in ld or op in (33, 35, 41, 43):
        upd = op in (33, 35, 41, 43)
        fn, cast = ld[op - 1 if upd else op]
        if upd:
            return "{ uint32_t ea = %s + 0x%08Xu; %s = %s%s(ea); %s = ea; }" % (
                R(a), simm & 0xFFFFFFFF, R(d), cast, fn, R(a))
        return "%s = %s%s(%s + 0x%08Xu);" % (R(d), cast, fn, ra0(a), simm & 0xFFFFFFFF)
    st = {36: "st32", 38: "st8", 44: "st16"}
    if op in st or op in (37, 39, 45):
        upd = op in (37, 39, 45)
        fn = st[op - 1 if upd else op]
        if upd:
            return "{ uint32_t ea = %s + 0x%08Xu; %s(ea, %s); %s = ea; }" % (R(a), simm & 0xFFFFFFFF, fn, R(d), R(a))
        return "%s(%s + 0x%08Xu, %s);" % (fn, ra0(a), simm & 0xFFFFFFFF, R(d))
    if op == 46:  # lmw
        return "{ uint32_t ea = %s + 0x%08Xu; %s }" % (
            ra0(a), simm & 0xFFFFFFFF, " ".join("%s = ld32(ea + %d);" % (R(r), 4 * (r - d)) for r in range(d, 32)))
    if op == 47:  # stmw
        return "{ uint32_t ea = %s + 0x%08Xu; %s }" % (
            ra0(a), simm & 0xFFFFFFFF, " ".join("st32(ea + %d, %s);" % (4 * (r - d), R(r)) for r in range(d, 32)))

    # --- FP load/store D-form ---
    if op in (48, 50, 52, 54) and a == 1 and addr in slot_at and addr == cur_addr:  # (recomp-fused) slotelide.py
        kind, n, off = slot_at[addr]
        return slot_text(d, kind, off)
    if op in (48, 49, 50, 51):  # lfs lfsu lfd lfdu
        upd = op in (49, 51)
        single = op in (48, 49)
        base = R(a) if upd else ra0(a)
        load = ("{ double v = ldf32(ea); %s = v; %s = v; }" % (F0(d), F1(d))) if single else ("%s = ldf64(ea);" % F0(d))
        return "{ uint32_t ea = %s + 0x%08Xu; %s%s }" % (base, simm & 0xFFFFFFFF, load, " %s = ea;" % R(a) if upd else "")
    if op in (52, 53, 54, 55):  # stfs stfsu stfd stfdu
        upd = op in (53, 55)
        fn = "stf32" if op in (52, 53) else "stf64"
        base = R(a) if upd else ra0(a)
        return "{ uint32_t ea = %s + 0x%08Xu; %s(ea, %s);%s }" % (
            base, simm & 0xFFFFFFFF, fn, F0(d), " %s = ea;" % R(a) if upd else "")
    if op in (56, 57, 60, 61):  # psq_l psq_lu psq_st psq_stu
        off = sext(w & 0xFFF, 12) & 0xFFFFFFFF
        pw, pi = (w >> 15) & 1, (w >> 12) & 7
        upd = op in (57, 61)
        base = R(a) if upd else ra0(a)
        fn = "psq_load" if op in (56, 57) else "psq_store"
        return "{ uint32_t ea = %s + 0x%08Xu; %s(c, %d, ea, %d, %d);%s }" % (
            base, off, fn, d, pw, pi, " %s = ea;" % R(a) if upd else "")

    if op == 31:
        return translate31(addr, w, ctx, d, a, b)
    if op == 59:
        return translate59(w, d, a, b, cc)
    if op == 63:
        return translate63(w, d, a, b, cc)
    if op == 4:
        return translate4(w, d, a, b, cc)
    if op == 3:  # twi
        to = d
        return trap_cond(to, R(a), "0x%08Xu" % (simm & 0xFFFFFFFF), addr)
    if op == 17:  # sc
        return "ppc_unimplemented(c, 0x%08Xu, 0x%08Xu); /* sc */" % (addr, w)
    raise Unhandled("op=%d" % op)


def trap_cond(to, x, y, addr):
    conds = []
    if to & 16: conds.append("(int32_t)%s < (int32_t)%s" % (x, y))
    if to & 8: conds.append("(int32_t)%s > (int32_t)%s" % (x, y))
    if to & 4: conds.append("%s == %s" % (x, y))
    if to & 2: conds.append("%s < %s" % (x, y))
    if to & 1: conds.append("%s > %s" % (x, y))
    if to == 31:
        return "ppc_trap(c, 0x%08Xu);" % addr
    if not conds:
        return ";"
    return "if (%s) ppc_trap(c, 0x%08Xu);" % (" || ".join(conds), addr)


def translate31(addr, w, ctx, d, a, b):
    xo = (w >> 1) & 0x3FF
    xo9 = (w >> 1) & 0x1FF
    oe = (w >> 10) & 1
    rD, rA, rB = R(d), R(a), R(b)

    def ov_add(x, y, res):
        return " { uint8_t o = (uint8_t)((~(%s ^ %s) & (%s ^ %s)) >> 31); c->xer_ov = o; c->xer_so |= o; }" % (x, y, x, res)

    # XO-form arithmetic (9-bit XO with OE)
    if xo9 == 266:  # add
        s = "%s = %s + %s;" % (rD, rA, rB)
        if oe:
            s = "{ uint32_t x = %s, y = %s, r = x + y; %s = r;%s }" % (rA, rB, rD, ov_add("x", "y", "r"))
        return s + rc(w, rD)
    if xo9 == 40:  # subf
        s = "%s = %s - %s;" % (rD, rB, rA)
        if oe:
            s = "{ uint32_t x = ~%s, y = %s, r = y - %s; %s = r;%s }" % (rA, rB, rA, rD, ov_add("x", "y", "r"))
        return s + rc(w, rD)
    if xo9 == 10:  # addc
        return "{ uint64_t t = (uint64_t)%s + %s; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }%s" % (rA, rB, rD, rc(w, rD))
    if xo9 == 138:  # adde
        return "{ uint64_t t = (uint64_t)%s + %s + c->xer_ca; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }%s" % (rA, rB, rD, rc(w, rD))
    if xo9 == 8:  # subfc
        return "{ uint64_t t = (uint64_t)(uint32_t)~%s + %s + 1; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }%s" % (rA, rB, rD, rc(w, rD))
    if xo9 == 136:  # subfe
        return "{ uint64_t t = (uint64_t)(uint32_t)~%s + %s + c->xer_ca; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }%s" % (rA, rB, rD, rc(w, rD))
    if xo9 == 234:  # addme
        return "{ uint64_t t = (uint64_t)%s + c->xer_ca + 0xFFFFFFFFu; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }%s" % (rA, rD, rc(w, rD))
    if xo9 == 202:  # addze
        return "{ uint64_t t = (uint64_t)%s + c->xer_ca; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }%s" % (rA, rD, rc(w, rD))
    if xo9 == 232:  # subfme
        return "{ uint64_t t = (uint64_t)(uint32_t)~%s + c->xer_ca + 0xFFFFFFFFu; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }%s" % (rA, rD, rc(w, rD))
    if xo9 == 200:  # subfze
        return "{ uint64_t t = (uint64_t)(uint32_t)~%s + c->xer_ca; %s = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }%s" % (rA, rD, rc(w, rD))
    if xo9 == 104:  # neg
        s = "%s = 0u - %s;" % (rD, rA) if not oe else \
            "{ uint8_t o = %s == 0x80000000u; %s = 0u - %s; c->xer_ov = o; c->xer_so |= o; }" % (rA, rD, rA)
        return s + rc(w, rD)
    if xo9 == 235:  # mullw (unsigned: the same low 32 bits, without signed overflow in C)
        s = "%s = %s * %s;" % (rD, rA, rB)
        if oe:
            s = "{ int64_t t = (int64_t)(int32_t)%s * (int32_t)%s; %s = (uint32_t)t; uint8_t o = t != (int32_t)t; c->xer_ov = o; c->xer_so |= o; }" % (rA, rB, rD)
        return s + rc(w, rD)
    if xo9 == 75:  # mulhw
        return "%s = (uint32_t)(((int64_t)(int32_t)%s * (int32_t)%s) >> 32);%s" % (rD, rA, rB, rc(w, rD))
    if xo9 == 11:  # mulhwu
        return "%s = (uint32_t)(((uint64_t)%s * %s) >> 32);%s" % (rD, rA, rB, rc(w, rD))
    if xo9 == 491:  # divw
        s = "%s = ppc_divw(%s, %s);" % (rD, rA, rB)
        if oe:
            s = "{ uint8_t o = %s == 0 || (%s == 0x80000000u && %s == 0xFFFFFFFFu); %s c->xer_ov = o; c->xer_so |= o; }" % (rB, rA, rB, s)
        return s + rc(w, rD)
    if xo9 == 459:  # divwu
        s = "%s = ppc_divwu(%s, %s);" % (rD, rA, rB)
        if oe:
            s = "{ uint8_t o = %s == 0; %s c->xer_ov = o; c->xer_so |= o; }" % (rB, s)
        return s + rc(w, rD)

    # X-form logical: rS = d
    rS = rD
    logic = {28: "%s & %s", 444: "%s | %s", 316: "%s ^ %s", 60: "%s & ~%s", 412: "%s | ~%s",
             476: "~(%s & %s)", 124: "~(%s | %s)", 284: "~(%s ^ %s)"}
    if xo in logic:
        if xo == 444 and d == b:  # mr
            return "%s = %s;%s" % (rA, rS, rc(w, rA))
        return "%s = %s;%s" % (rA, logic[xo] % (rS, rB), rc(w, rA))
    if xo == 24:  # slw
        return "%s = (%s & 0x20) ? 0 : %s << (%s & 31);%s" % (rA, rB, rS, rB, rc(w, rA))
    if xo == 536:  # srw
        return "%s = (%s & 0x20) ? 0 : %s >> (%s & 31);%s" % (rA, rB, rS, rB, rc(w, rA))
    if xo == 792:  # sraw
        return ("{ uint32_t n = %s & 0x3F; int32_t s = (int32_t)%s; if (n > 31) { %s = (uint32_t)(s >> 31); c->xer_ca = s < 0; }"
                " else { %s = (uint32_t)(s >> n); c->xer_ca = s < 0 && n && ((uint32_t)s << (32 - n)) != 0; } }%s") % (
            rB, rS, rA, rA, rc(w, rA))
    if xo == 824:  # srawi
        sh = b
        if sh == 0:
            return "%s = %s; c->xer_ca = 0;%s" % (rA, rS, rc(w, rA))
        return "{ int32_t s = (int32_t)%s; c->xer_ca = s < 0 && (s & 0x%08X); %s = (uint32_t)(s >> %d); }%s" % (
            rS, (1 << sh) - 1, rA, sh, rc(w, rA))
    if xo == 26:  # cntlzw
        return "%s = %s ? (uint32_t)__builtin_clz(%s) : 32;%s" % (rA, rS, rS, rc(w, rA))
    if xo == 954:  # extsb
        return "%s = (uint32_t)(int32_t)(int8_t)%s;%s" % (rA, rS, rc(w, rA))
    if xo == 922:  # extsh
        return "%s = (uint32_t)(int32_t)(int16_t)%s;%s" % (rA, rS, rc(w, rA))

    # compares
    if xo == 0:
        return "cr_set_s(c, %d, (int32_t)%s, (int32_t)%s);" % (d >> 2, rA, rB)
    if xo == 32:
        return "cr_set_u(c, %d, %s, %s);" % (d >> 2, rA, rB)

    # indexed loads/stores
    ea = "%s + %s" % (ra0(a), rB)
    ldx = {23: ("ld32", ""), 87: ("ld8", ""), 279: ("ld16", ""), 343: ("ld16", "(uint32_t)(int32_t)(int16_t)")}
    ldux = {55: 23, 119: 87, 311: 279, 375: 343}
    if xo in ldx:
        fn, cast = ldx[xo]
        return "%s = %s%s(%s);" % (rD, cast, fn, ea)
    if xo in ldux:
        fn, cast = ldx[ldux[xo]]
        return "{ uint32_t ea = %s + %s; %s = %s%s(ea); %s = ea; }" % (rA, rB, rD, cast, fn, rA)
    stx = {151: "st32", 215: "st8", 407: "st16"}
    stux = {183: 151, 247: 215, 439: 407}
    if xo in stx:
        return "%s(%s, %s);" % (stx[xo], ea, rS)
    if xo in stux:
        return "{ uint32_t ea = %s + %s; %s(ea, %s); %s = ea; }" % (rA, rB, stx[stux[xo]], rS, rA)
    if xo == 534:  # lwbrx
        return "%s = __builtin_bswap32(ld32(%s));" % (rD, ea)
    if xo == 790:  # lhbrx
        return "%s = __builtin_bswap16(ld16(%s));" % (rD, ea)
    if xo == 662:  # stwbrx
        return "st32(%s, __builtin_bswap32(%s));" % (ea, rS)
    if xo == 918:  # sthbrx
        return "st16(%s, __builtin_bswap16((uint16_t)%s));" % (ea, rS)
    if xo == 20:  # lwarx
        return "%s = ppc_lwarx(c, %s);" % (rD, ea)
    if xo == 150:  # stwcx.
        return "ppc_stwcx(c, %s, %s);" % (ea, rS)
    if xo == 597:  # lswi
        n = b or 32
        stmts, r = [], d - 1
        for i in range(n):
            if i % 4 == 0:
                r = (r + 1) & 31
                stmts.append("%s = 0;" % R(r))
            stmts.append("%s |= (uint32_t)ld8(ea + %d) << %d;" % (R(r), i, 24 - 8 * (i % 4)))
        return "{ uint32_t ea = %s; %s }" % (ra0(a), " ".join(stmts))
    if xo == 725:  # stswi
        n = b or 32
        stmts, r = [], d - 1
        for i in range(n):
            if i % 4 == 0:
                r = (r + 1) & 31
            stmts.append("st8(ea + %d, (uint8_t)(%s >> %d));" % (i, R(r), 24 - 8 * (i % 4)))
        return "{ uint32_t ea = %s; %s }" % (ra0(a), " ".join(stmts))

    # FP indexed
    fpx = {535: ("s", 0), 567: ("s", 1), 599: ("d", 0), 631: ("d", 1)}
    if xo in fpx:
        kind, upd = fpx[xo]
        base = "%s + %s" % (rA if upd else ra0(a), rB)
        load = ("{ double v = ldf32(ea); %s = v; %s = v; }" % (F0(d), F1(d))) if kind == "s" else "%s = ldf64(ea);" % F0(d)
        return "{ uint32_t ea = %s; %s%s }" % (base, load, " %s = ea;" % rA if upd else "")
    fsx = {663: ("stf32", 0), 695: ("stf32", 1), 727: ("stf64", 0), 759: ("stf64", 1)}
    if xo in fsx:
        fn, upd = fsx[xo]
        base = "%s + %s" % (rA if upd else ra0(a), rB)
        return "{ uint32_t ea = %s; %s(ea, %s);%s }" % (base, fn, F0(d), " %s = ea;" % rA if upd else "")
    if xo == 983:  # stfiwx
        return "st32(%s, (uint32_t)f64_as_u64(%s));" % (ea, F0(d))

    # cache ops are no-ops except dcbz; sync/lwsync/eieio are real barriers: the host (ARM) reorders
    # memory accesses across cores more aggressively than Espresso, and games publish data to other
    # cores with them
    if xo == 1014:  # dcbz
        return "ppc_dcbz(%s);" % ea
    if xo in (598, 854):  # sync (incl. lwsync), eieio
        return "__atomic_thread_fence(__ATOMIC_SEQ_CST);"
    if xo in (86, 54, 278, 246, 470, 982):  # dcbf dcbst dcbt dcbtst dcbi icbi
        return ";"

    # SPR
    spr = ((w >> 16) & 0x1F) | (((w >> 11) & 0x1F) << 5)
    if xo == 339:  # mfspr
        if spr == 8: return "%s = c->lr;" % rD
        if spr == 9: return "%s = c->ctr;" % rD
        if spr == 1: return "%s = ppc_mfxer(c);" % rD
        if 912 <= spr <= 919: return "%s = c->gqr[%d];" % (rD, spr - 912)
        if 896 <= spr <= 903: return "%s = c->gqr[%d];" % (rD, spr - 896)
        if spr in (268, 269): return "%s = (uint32_t)(ppc_timebase() >> %d);" % (rD, 0 if spr == 268 else 32)
        return "%s = 0; /* mfspr %d */" % (rD, spr)
    if xo == 467:  # mtspr
        if spr == 8: return "c->lr = %s;" % rS
        if spr == 9: return "c->ctr = %s;" % rS
        if spr == 1: return "ppc_mtxer(c, %s);" % rS
        if 912 <= spr <= 919: return "c->gqr[%d] = %s;" % (spr - 912, rS)
        if 896 <= spr <= 903: return "c->gqr[%d] = %s;" % (spr - 896, rS)
        return "; /* mtspr %d */" % spr
    if xo == 371:  # mftb
        return "%s = (uint32_t)(ppc_timebase() >> %d);" % (rD, 0 if spr == 268 else 32)
    if xo == 19:  # mfcr
        return "%s = ppc_mfcr(c);" % rD
    if xo == 144:  # mtcrf
        return "ppc_mtcrf(c, 0x%02X, %s);" % ((w >> 12) & 0xFF, rS)
    if xo == 512:  # mcrxr
        f = d >> 2
        return "c->cr[%d] = c->xer_so; c->cr[%d] = c->xer_ov; c->cr[%d] = c->xer_ca; c->cr[%d] = 0; c->xer_so = c->xer_ov = c->xer_ca = 0;" % (
            4 * f, 4 * f + 1, 4 * f + 2, 4 * f + 3)
    if xo == 4:  # tw
        return trap_cond(d, rA, rB, addr)
    raise Unhandled("op31 xo=%d" % xo)


def fp_rc(w):
    return " c->cr[4] = c->cr[5] = c->cr[6] = c->cr[7] = 0;" if w & 1 else ""


def translate59(w, d, a, b, cc):
    xo = (w >> 1) & 31
    fa, fb, fc = F0(a), F0(b), F0(cc)
    ex = {
        18: nan2(fa, fb, "%s / %s" % (fa, fb)),
        20: nan2(fa, fb, "%s - %s" % (fa, fb)),
        21: nan2(fa, fb, "%s + %s" % (fa, fb)),
        24: "ppc_fres(%s)" % fb,
    }
    if xo in (25, 28, 29, 30, 31):
        mc = M(cc, 0)
        ex.update({
            25: nan2(fa, fc, "%s * %s" % (fa, mc)),
            28: nan3(fa, fb, fc, "%s * %s - %s" % (fa, mc, fb)),
            29: nan3(fa, fb, fc, "%s * %s + %s" % (fa, mc, fb)),
            30: nan3(fa, fb, fc, "-(%s * %s - %s)" % (fa, mc, fb)),
            31: nan3(fa, fb, fc, "-(%s * %s + %s)" % (fa, mc, fb)),
        })
    if xo not in ex:
        raise Unhandled("op59 xo=%d" % xo)
    fl = None
    if xo in (18, 20, 21):
        fl = fsingle({18: "div", 20: "sub", 21: "add"}[xo], (a, 0), (b, 0))
        fl = fl and nan2(fa, fb, fl)
    elif xo == 25:
        fl = fsingle("mul", (a, 0), (cc, 0))
        fl = fl and nan2(fa, fc, fl)
    elif xo in (28, 29, 30, 31):
        fl = fsingle({28: "msub", 29: "madd", 30: "nmsub", 31: "nmadd"}[xo], (a, 0), (cc, 0), (b, 0))
        fl = fl and nan3(fa, fb, fc, fl)
    if fl:
        return "{ double v = to_single(%s); %s = v; %s = v; }%s" % (fl, F0(d), F1(d), fp_rc(w))
    return "{ double v = to_single(%s); %s = v; %s = v; }%s" % (ex[xo], F0(d), F1(d), fp_rc(w))


def translate63(w, d, a, b, cc):
    xo5 = (w >> 1) & 31
    fa, fb, fc = F0(a), F0(b), F0(cc)
    if xo5 in (18, 20, 21, 22, 23, 25, 26, 28, 29, 30, 31):
        ex = {
            18: nan2(fa, fb, "%s / %s" % (fa, fb)),
            20: nan2(fa, fb, "%s - %s" % (fa, fb)),
            21: nan2(fa, fb, "%s + %s" % (fa, fb)),
            22: "sqrt(%s)" % fb,
            23: "ppc_fsel(%s, %s, %s)" % (fa, fb, fc),
            25: nan2(fa, fc, "%s * %s" % (fa, fc)),
            26: "ppc_frsqrte(%s)" % fb,
            28: nan3(fa, fb, fc, "fma(%s, %s, -%s)" % (fa, fc, fb)),
            29: nan3(fa, fb, fc, "fma(%s, %s, %s)" % (fa, fc, fb)),
            30: nan3(fa, fb, fc, "-fma(%s, %s, -%s)" % (fa, fc, fb)),
            31: nan3(fa, fb, fc, "-fma(%s, %s, %s)" % (fa, fc, fb)),
        }[xo5]
        return "%s = %s;%s" % (F0(d), ex, fp_rc(w))
    xo = (w >> 1) & 0x3FF
    if xo in (0, 32):  # fcmpu / fcmpo
        return "cr_set_f(c, %d, %s, %s);" % (d >> 2, fa, fb)
    if xo == 12:  # frsp
        return "{ double v = to_single(%s); %s = v; %s = v; }%s" % (fb, F0(d), F1(d), fp_rc(w))
    if xo == 15:
        return "%s = u64_as_f64(ppc_fctiwz(%s));%s" % (F0(d), fb, fp_rc(w))
    if xo == 14:
        return "%s = u64_as_f64(ppc_fctiw(c, %s));%s" % (F0(d), fb, fp_rc(w))
    if xo == 72:  # fmr
        return "%s = %s;%s" % (F0(d), fb, fp_rc(w))
    if xo == 40:
        return "%s = -%s;%s" % (F0(d), fb, fp_rc(w))
    if xo == 264:
        return "%s = fabs(%s);%s" % (F0(d), fb, fp_rc(w))
    if xo == 136:
        return "%s = -fabs(%s);%s" % (F0(d), fb, fp_rc(w))
    if xo == 583:  # mffs
        _fpcc_reader("mffs", w)
        return "%s = u64_as_f64(0xFFF8000000000000ull | c->fpscr);" % F0(d)
    if xo == 711:  # mtfsf
        fm = (w >> 17) & 0xFF
        m = 0
        for i in range(8):
            if fm & (0x80 >> i):
                m |= 0xF0000000 >> (4 * i)
        return "c->fpscr = (c->fpscr & 0x%08Xu) | ((uint32_t)f64_as_u64(%s) & 0x%08Xu);" % ((~m) & 0xFFFFFFFF, fb, m)
    if xo == 134:  # mtfsfi
        crf = d >> 2
        imm = (w >> 12) & 0xF
        sh = 28 - 4 * crf
        return "c->fpscr = (c->fpscr & ~0x%08Xu) | 0x%08Xu;" % (0xF << sh, imm << sh)
    if xo == 38:  # mtfsb1
        return "c->fpscr |= 0x%08Xu;" % (0x80000000 >> d)
    if xo == 70:  # mtfsb0
        return "c->fpscr &= ~0x%08Xu;" % (0x80000000 >> d)
    if xo == 64:  # mcrfs
        _fpcc_reader("mcrfs", w)
        fd, fs = d >> 2, a >> 2
        sh = 28 - 4 * fs
        return "{ uint32_t v = (c->fpscr >> %d) & 0xF; c->cr[%d] = v >> 3; c->cr[%d] = (v >> 2) & 1; c->cr[%d] = (v >> 1) & 1; c->cr[%d] = v & 1; }" % (
            sh, 4 * fd, 4 * fd + 1, 4 * fd + 2, 4 * fd + 3)
    raise Unhandled("op63 xo=%d" % xo)


_fpcc_warned = set()


def _fpcc_reader(name, w):
    """fcmpu/fcmpo do not keep FPSCR's FPCC field (ppc.h cr_set_f): a game that reads it needs that back"""
    if w not in _fpcc_warned:
        _fpcc_warned.add(w)
        sys.stderr.write("warning: %s (%08X) reads FPSCR, whose FPCC field the FP compares do not update (ppc.h cr_set_f)\n" % (name, w))


def translate4(w, d, a, b, cc):
    xo5 = (w >> 1) & 31
    A0, A1, B0, B1, C0, C1 = F0(a), F1(a), F0(b), F1(b), F0(cc), F1(cc)

    def pair(e0, e1):
        return "{ double v0 = to_single(%s), v1 = to_single(%s); %s = v0; %s = v1; }%s" % (e0, e1, F0(d), F1(d), fp_rc(w))

    def L(kind, x, y, z, old):
        """one slot: the float form (fsingle) when its operands are single, else the double form `old`. x, y, z are
        (n, half); the NaN rule's operand order is the PowerPC's (A, B, C)"""
        e = fsingle(kind, x, y, z)
        if not e:
            return old
        h = lambda o: F0(o[0]) if o[1] == 0 else F1(o[0])
        return nan2(h(x), h(y), e) if z is None else nan3(h(x), h(z), h(y), e)

    if xo5 in (10, 11, 12, 13, 14, 15, 18, 20, 21, 23, 24, 25, 26, 28, 29, 30, 31):
        if xo5 == 10: return "{ double v0 = to_single(%s), v1 = %s; %s = v0; %s = v1; }" % (
            L("add", (a, 0), (b, 1), None, nan2(A0, B1, "%s + %s" % (A0, B1))), C1, F0(d), F1(d))
        if xo5 == 11: return "{ double v0 = %s, v1 = to_single(%s); %s = v0; %s = v1; }" % (
            C0, L("add", (a, 0), (b, 1), None, nan2(A0, B1, "%s + %s" % (A0, B1))), F0(d), F1(d))
        if xo5 == 12: return pair(L("mul", (a, 0), (cc, 0), None, nan2(A0, C0, "%s * %s" % (A0, M(cc, 0)))),
                                  L("mul", (a, 1), (cc, 0), None, nan2(A1, C0, "%s * %s" % (A1, M(cc, 0)))))
        if xo5 == 13: return pair(L("mul", (a, 0), (cc, 1), None, nan2(A0, C1, "%s * %s" % (A0, M(cc, 1)))),
                                  L("mul", (a, 1), (cc, 1), None, nan2(A1, C1, "%s * %s" % (A1, M(cc, 1)))))
        if xo5 == 14: return pair(L("madd", (a, 0), (cc, 0), (b, 0), nan3(A0, B0, C0, "%s * %s + %s" % (A0, M(cc, 0), B0))),
                                  L("madd", (a, 1), (cc, 0), (b, 1), nan3(A1, B1, C0, "%s * %s + %s" % (A1, M(cc, 0), B1))))
        if xo5 == 15: return pair(L("madd", (a, 0), (cc, 1), (b, 0), nan3(A0, B0, C1, "%s * %s + %s" % (A0, M(cc, 1), B0))),
                                  L("madd", (a, 1), (cc, 1), (b, 1), nan3(A1, B1, C1, "%s * %s + %s" % (A1, M(cc, 1), B1))))
        if xo5 == 18: return pair(L("div", (a, 0), (b, 0), None, nan2(A0, B0, "%s / %s" % (A0, B0))),
                                  L("div", (a, 1), (b, 1), None, nan2(A1, B1, "%s / %s" % (A1, B1))))
        if xo5 == 20: return pair(L("sub", (a, 0), (b, 0), None, nan2(A0, B0, "%s - %s" % (A0, B0))),
                                  L("sub", (a, 1), (b, 1), None, nan2(A1, B1, "%s - %s" % (A1, B1))))
        if xo5 == 21: return pair(L("add", (a, 0), (b, 0), None, nan2(A0, B0, "%s + %s" % (A0, B0))),
                                  L("add", (a, 1), (b, 1), None, nan2(A1, B1, "%s + %s" % (A1, B1))))
        if xo5 == 23:
            return "{ double v0 = ppc_fsel(%s, %s, %s), v1 = ppc_fsel(%s, %s, %s); %s = v0; %s = v1; }" % (
                A0, B0, C0, A1, B1, C1, F0(d), F1(d))
        if xo5 == 24: return pair("ppc_fres(%s)" % B0, "ppc_fres(%s)" % B1)
        if xo5 == 25: return pair(L("mul", (a, 0), (cc, 0), None, nan2(A0, C0, "%s * %s" % (A0, M(cc, 0)))),
                                  L("mul", (a, 1), (cc, 1), None, nan2(A1, C1, "%s * %s" % (A1, M(cc, 1)))))
        if xo5 == 26: return pair("ppc_frsqrte(%s)" % B0, "ppc_frsqrte(%s)" % B1)
        if xo5 == 28: return pair(L("msub", (a, 0), (cc, 0), (b, 0), nan3(A0, B0, C0, "%s * %s - %s" % (A0, M(cc, 0), B0))),
                                  L("msub", (a, 1), (cc, 1), (b, 1), nan3(A1, B1, C1, "%s * %s - %s" % (A1, M(cc, 1), B1))))
        if xo5 == 29: return pair(L("madd", (a, 0), (cc, 0), (b, 0), nan3(A0, B0, C0, "%s * %s + %s" % (A0, M(cc, 0), B0))),
                                  L("madd", (a, 1), (cc, 1), (b, 1), nan3(A1, B1, C1, "%s * %s + %s" % (A1, M(cc, 1), B1))))
        if xo5 == 30: return pair(L("nmsub", (a, 0), (cc, 0), (b, 0), nan3(A0, B0, C0, "-(%s * %s - %s)" % (A0, M(cc, 0), B0))),
                                  L("nmsub", (a, 1), (cc, 1), (b, 1), nan3(A1, B1, C1, "-(%s * %s - %s)" % (A1, M(cc, 1), B1))))
        if xo5 == 31: return pair(L("nmadd", (a, 0), (cc, 0), (b, 0), nan3(A0, B0, C0, "-(%s * %s + %s)" % (A0, M(cc, 0), B0))),
                                  L("nmadd", (a, 1), (cc, 1), (b, 1), nan3(A1, B1, C1, "-(%s * %s + %s)" % (A1, M(cc, 1), B1))))
    if xo5 in (6, 7):  # psq_lx psq_stx psq_lux psq_stux
        xo6 = (w >> 1) & 0x3F
        upd = xo6 in (38, 39)
        pw, pi = (w >> 10) & 1, (w >> 7) & 7
        base = "%s + %s" % (R(a) if upd else ra0(a), R(b))
        fn = "psq_load" if xo5 == 6 else "psq_store"
        return "{ uint32_t ea = %s; %s(c, %d, ea, %d, %d);%s }" % (base, fn, d, pw, pi, " %s = ea;" % R(a) if upd else "")
    xo = (w >> 1) & 0x3FF
    if xo in (0, 32):
        return "cr_set_f(c, %d, %s, %s);" % (d >> 2, A0, B0)
    if xo in (64, 96):
        return "cr_set_f(c, %d, %s, %s);" % (d >> 2, A1, B1)
    un = {40: "-%s", 72: "%s", 136: "-fabs(%s)", 264: "fabs(%s)"}
    if xo in un:
        e = un[xo]
        return "{ double v0 = %s, v1 = %s; %s = v0; %s = v1; }%s" % (e % B0, e % B1, F0(d), F1(d), fp_rc(w))
    merge = {528: (A0, B0), 560: (A0, B1), 592: (A1, B0), 624: (A1, B1)}
    if xo in merge:
        e0, e1 = merge[xo]
        # ps_merge rounds ps0 of the double source to single on real hardware only
        # when the source holds a non-single value; Cemu copies directly.
        return "{ double v0 = %s, v1 = %s; %s = v0; %s = v1; }%s" % (e0, e1, F0(d), F1(d), fp_rc(w))
    if xo == 1014:  # dcbz_l
        return "ppc_dcbz(%s + %s);" % (ra0(a), R(b))
    raise Unhandled("op4 xo=%d" % xo)

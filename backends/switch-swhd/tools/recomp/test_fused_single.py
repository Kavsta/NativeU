#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""(recomp-fused) Single-precision arithmetic in float (ppc2c.FUSED) and the epilogue isync (isyncfree.py):
python3 test_fused_single.py

- text: the float forms appear only when every operand holds a single, the double forms are unchanged otherwise and
  with WWHD_RECOMP_FUSED_SINGLE=0 (ppc2c.FUSED = False);
- C, randomized (-O0 and -O2, the game code's float flags): every single-precision instruction form (fadds fsubs fmuls
  fdivs fmadds fmsubs fnmadds fnmsubs, ps_add ps_sub ps_mul ps_div ps_madd ps_msub ps_nmadd ps_nmsub ps_madds0/1
  ps_muls0/1 ps_sum0/1), the code ppc2c emits for it, new (float) vs old (double): add/sub/mul/div bit-identical always;
  the multiply-adds bit-identical to an independent reference of the PowerPC's fused single (exact a*c+b rounded once,
  computed with a double multiply-add, Moller's 2Sum error and a midpoint test: no float fma), and the old double form
  differing from it only at double-rounding midpoints (shown to happen on constructed ties). Inputs: random singles of
  every exponent, values near 1 with random low bits, cancellations, subnormals, zeros of both signs, infinities,
  quiet and signalling NaNs, the largest finite. NaN outputs: both NaN (which payload, with two NaN operands, is the
  host's choice in both forms); with --ppc-nan-propagation forms (ppc_nan.h) the bits must match too;
- the C reference itself against exact rational arithmetic (fractions) on printed samples;
- isyncfree.py on synthetic code: the epilogue idiom found, lock idioms and other shapes not.
"""
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from fractions import Fraction

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import isyncfree  # noqa: E402
import ppc2c  # noqa: E402

CC = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
ALL_SINGLE = (1 << 64) - 1

# (name, op, xo5, lanes): lanes = per slot (kind, x, y, z), operands as (register letter, half)
A, B, C = "a", "b", "c"
FORMS = [
    ("fdivs", 59, 18, [("div", (A, 0), (B, 0), None)]),
    ("fsubs", 59, 20, [("sub", (A, 0), (B, 0), None)]),
    ("fadds", 59, 21, [("add", (A, 0), (B, 0), None)]),
    ("fmuls", 59, 25, [("mul", (A, 0), (C, 0), None)]),
    ("fmsubs", 59, 28, [("msub", (A, 0), (C, 0), (B, 0))]),
    ("fmadds", 59, 29, [("madd", (A, 0), (C, 0), (B, 0))]),
    ("fnmsubs", 59, 30, [("nmsub", (A, 0), (C, 0), (B, 0))]),
    ("fnmadds", 59, 31, [("nmadd", (A, 0), (C, 0), (B, 0))]),
    ("ps_sum0", 4, 10, [("add", (A, 0), (B, 1), None), None]),
    ("ps_sum1", 4, 11, [None, ("add", (A, 0), (B, 1), None)]),
    ("ps_muls0", 4, 12, [("mul", (A, 0), (C, 0), None), ("mul", (A, 1), (C, 0), None)]),
    ("ps_muls1", 4, 13, [("mul", (A, 0), (C, 1), None), ("mul", (A, 1), (C, 1), None)]),
    ("ps_madds0", 4, 14, [("madd", (A, 0), (C, 0), (B, 0)), ("madd", (A, 1), (C, 0), (B, 1))]),
    ("ps_madds1", 4, 15, [("madd", (A, 0), (C, 1), (B, 0)), ("madd", (A, 1), (C, 1), (B, 1))]),
    ("ps_div", 4, 18, [("div", (A, 0), (B, 0), None), ("div", (A, 1), (B, 1), None)]),
    ("ps_sub", 4, 20, [("sub", (A, 0), (B, 0), None), ("sub", (A, 1), (B, 1), None)]),
    ("ps_add", 4, 21, [("add", (A, 0), (B, 0), None), ("add", (A, 1), (B, 1), None)]),
    ("ps_mul", 4, 25, [("mul", (A, 0), (C, 0), None), ("mul", (A, 1), (C, 1), None)]),
    ("ps_msub", 4, 28, [("msub", (A, 0), (C, 0), (B, 0)), ("msub", (A, 1), (C, 1), (B, 1))]),
    ("ps_madd", 4, 29, [("madd", (A, 0), (C, 0), (B, 0)), ("madd", (A, 1), (C, 1), (B, 1))]),
    ("ps_nmsub", 4, 30, [("nmsub", (A, 0), (C, 0), (B, 0)), ("nmsub", (A, 1), (C, 1), (B, 1))]),
    ("ps_nmadd", 4, 31, [("nmadd", (A, 0), (C, 0), (B, 0)), ("nmadd", (A, 1), (C, 1), (B, 1))]),
]
REG = {A: 1, B: 2, C: 3}
D = 4


def word(op, xo5, d=D, a=1, b=2, c=3):
    return (op << 26) | (d << 21) | (a << 16) | (b << 11) | (c << 6) | (xo5 << 1)


def emit(op, xo5, fused, state=ALL_SINGLE, nan=False):
    """ppc2c's C for the instruction, with FUSED and fp_state as given"""
    saved = (ppc2c.FUSED, ppc2c.fp_state, ppc2c.NAN_PROPAGATION, ppc2c.SINGLE)
    try:
        ppc2c.FUSED, ppc2c.fp_state, ppc2c.NAN_PROPAGATION, ppc2c.SINGLE = fused, state, nan, True
        w = word(op, xo5)
        return (ppc2c.translate59 if op == 59 else ppc2c.translate4)(w, D, 1, 2, 3)
    finally:
        ppc2c.FUSED, ppc2c.fp_state, ppc2c.NAN_PROPAGATION, ppc2c.SINGLE = saved


class Text(unittest.TestCase):
    def test_float_forms_only_on_single_operands(self):
        for name, op, xo5, lanes in FORMS:
            new, old = emit(op, xo5, True), emit(op, xo5, False)
            self.assertNotIn("(float)", old, name)
            self.assertIn("(float)", new, name)
            fused = any(l and l[0] in ("madd", "msub", "nmadd", "nmsub") for l in lanes)
            self.assertEqual("__builtin_fmaf" in new, fused, name)
            # take each operand half away in turn: that slot goes back to the double form
            for k, lane in enumerate(lanes):
                if not lane:
                    continue
                for reg, half in [o for o in lane[1:] if o]:
                    n = REG[reg]
                    st = ALL_SINGLE & ~(1 << (2 * n + half))
                    t = emit(op, xo5, True, st)
                    self.assertTrue(t.count("(float)") < new.count("(float)"), (name, reg, half))

    def test_no_single_state_is_the_old_text(self):
        for name, op, xo5, _ in FORMS:
            self.assertEqual(emit(op, xo5, True, 0), emit(op, xo5, False, 0), name)

    def test_check_build_checks_every_operand(self):
        saved = ppc2c.SINGLE_CHECK
        try:
            ppc2c.SINGLE_CHECK = True
            t = emit(59, 29, True)
            self.assertEqual(t.count("ppc_single_check"), 3, t)
        finally:
            ppc2c.SINGLE_CHECK = saved

    def test_single_off_means_no_float(self):
        saved = ppc2c.SINGLE
        try:
            ppc2c.SINGLE = False
            ppc2c.fp_state = ALL_SINGLE
            self.assertIsNone(ppc2c.fsingle("madd", (1, 0), (3, 0), (2, 0)))
        finally:
            ppc2c.SINGLE = saved
            ppc2c.fp_state = 0


# ---- C: randomized comparison --------------------------------------------------------------------------------
MAIN = r"""
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint64_t s_ = 0x9E3779B97F4A7C15ull;
static uint64_t rnd(void) { s_ ^= s_ << 13; s_ ^= s_ >> 7; s_ ^= s_ << 17; return s_; }
static const uint32_t SP[] = {0x00000000u, 0x80000000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00001u,
                              0x7FA00001u, 0xFF812345u, 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu,
                              0x00800000u, 0x80800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x3F800000u, 0xBF800000u,
                              0x33800000u, 0x34000000u, 0x0C000000u, 0x26800000u, 0x5F800000u};
/* a single word; mode 0 random bits (any class), 1 near 1 with random low bits, 2 subnormal / tiny, 3 specials mixed,
   4 the same exponent band (cancellations), 5 tie construction partners */
static uint32_t word(int mode) {
    uint32_t r = (uint32_t)rnd();
    switch (mode) {
    case 0: return r;
    case 1: return (r & 0x80000000u) | ((126u + (r >> 29 & 3)) << 23) | (r & 0x7FFFFFu) >> (r >> 24 & 15);
    case 2: return (r & 0x80000000u) | ((r >> 20 & 7) == 0 ? 0 : ((r >> 23 & 0x1Fu) << 23)) | (r & 0x7FFFFFu);
    case 3: return rnd() % 3 == 0 ? SP[rnd() % (sizeof SP / sizeof SP[0])] : (r & 0x807FFFFFu) | ((60u + (r >> 25 & 0x7F)) << 23);
    default: return (r & 0x807FFFFFu) | (127u << 23);
    }
}
static double sv(uint32_t w) { return ppc_lfs_value(w); }
static int is_nan(double d) { return d != d; }
static uint64_t bits(double d) { return f64_as_u64(d); }
/* the PowerPC's fused single, from the definition: exact x*y+z rounded once to single (round to nearest even), no float
   fma: the double product is exact (24 x 24 bits); s = p + z rounded to double; 2Sum gives the exact error e of that
   addition; s is the correctly rounded single unless s lies exactly on a midpoint between two singles, where the
   sign of e decides. */
static float ref_fma(float x, float y, float z) {
    double p = (double)x * (double)y, zd = z;
    double s = p + zd;
    if (!isfinite(s) || !isfinite(p) || !isfinite(zd)) return (float)s;
    double bb = s - p;
    double e = (p - (s - bb)) + (zd - bb);
    float f = (float)s;
    double fd = isinf(f) ? copysign(0x1p128, s) : (double)f;
    if (fd != s && e != 0) {
        double other;
        if (fd > s) { float g = nextafterf((float)fd, -INFINITY); other = isinf(g) ? -0x1p128 : (double)g; }
        else { float g = nextafterf((float)fd, INFINITY); other = isinf(g) ? 0x1p128 : (double)g; }
        double lo = fd < other ? fd : other, hi = fd < other ? other : fd;
        if (s == lo / 2 + hi / 2) return (float)(e > 0 ? hi : lo);
    }
    return f;
}
static double ref_lane(int kind, double x, double y, double z) {
    float r = ref_fma((float)x, (float)y, (kind == 1 || kind == 3) ? -(float)z : (float)z);
    return (kind >= 2) ? -(double)r : (double)r;
}
/* the double form's sum before the single rounding is a midpoint between two singles: double rounding */
static int dr_midpoint(int kind, double x, double y, double z) {
    double s = x * y + ((kind == 1 || kind == 3) ? -z : z);
    float f = (float)s;
    if (!isfinite(s) || (double)f == s) return 0;
    double o = (double)nextafterf(f, (double)f > s ? -INFINITY : INFINITY);
    return s == (double)f / 2 + o / 2;
}
typedef void (*Fn)(Cpu*);
int main(int argc, char** argv) {
    const long rounds = strtol(argv[1], 0, 0);
    const int nanprop = argc > 2 && argv[2][0] == 'n';
    long fails = 0, dr_seen = 0, dr_bad = 0, compared = 0, samples = 0;
    for (int k = 0; k < NFORMS; k++) {
        for (long i = 0; i < rounds; i++) {
            Cpu a; memset(&a, 0, sizeof a);
            int mode = (int)(i % 6);
            for (int r = 1; r <= 3; r++) { a.f[r].ps0 = sv(word(mode)); a.f[r].ps1 = sv(word(mode)); }
            if (mode == 5) {
                /* ties: x*y = 1 + 2^-k1 + 2^-24 (25 bits) plus a tiny z of the right sign rounds up once, but the
                   double sum drops z and rounds to even */
                int k1 = 1 + (int)(rnd() % 11);
                float x = 1.0f + ldexpf(1.0f, -k1), y = 1.0f + ldexpf(1.0f, -(24 - k1));
                float z = ldexpf((rnd() & 1) ? 1.0f : 1.5f, -(60 + (int)(rnd() % 40)));
                if (rnd() & 1) z = -z;
                for (int h = 0; h < 2; h++) {
                    double* f1 = h ? &a.f[1].ps1 : &a.f[1].ps0; double* f2 = h ? &a.f[2].ps1 : &a.f[2].ps0;
                    double* f3 = h ? &a.f[3].ps1 : &a.f[3].ps0;
                    *f1 = x; *f3 = y; *f2 = z;
                }
            }
            Cpu b = a;
            T[k].nw(&a); T[k].od(&b);
            for (int h = 0; h < 2; h++) {
                const int kind = T[k].kind[h];
                if (kind < 0) continue;
                double n = h ? a.f[4].ps1 : a.f[4].ps0, o = h ? b.f[4].ps1 : b.f[4].ps0;
                compared++;
                if (kind == 9) { /* add sub mul div: identical */
                    if (bits(n) != bits(o) && !(is_nan(n) && is_nan(o) && !nanprop)) {
                        if (fails++ < 20) printf("FAIL %s slot %d: new %016llx old %016llx\n", T[k].name, h, (unsigned long long)bits(n), (unsigned long long)bits(o));
                    }
                    continue;
                }
                const int x = T[k].op[h][0], y = T[k].op[h][1], z = T[k].op[h][2];
                const double xv = (x & 1) ? b.f[x >> 1].ps1 : b.f[x >> 1].ps0;
                const double yv = (y & 1) ? b.f[y >> 1].ps1 : b.f[y >> 1].ps0;
                const double zv = (z & 1) ? b.f[z >> 1].ps1 : b.f[z >> 1].ps0;
                double r = ref_lane(kind, xv, yv, zv);
                if (is_nan(xv) || is_nan(yv) || is_nan(zv) || is_nan(r)) {
                    if (!is_nan(n) || !is_nan(o)) { if (fails++ < 20) printf("FAIL %s slot %d: NaN expected\n", T[k].name, h); }
                    else if (nanprop && bits(n) != bits(o)) { if (fails++ < 20) printf("FAIL %s slot %d: NaN bits new %016llx old %016llx\n", T[k].name, h, (unsigned long long)bits(n), (unsigned long long)bits(o)); }
                    continue;
                }
                if (bits(n) != bits(r)) {
                    if (fails++ < 20) printf("FAIL %s slot %d: new %016llx reference %016llx (x %a y %a z %a)\n", T[k].name, h, (unsigned long long)bits(n), (unsigned long long)bits(r), xv, yv, zv);
                }
                if (bits(o) != bits(r)) {
                    dr_seen++;
                    if (!dr_midpoint(kind, xv, yv, zv)) { dr_bad++; if (fails++ < 20) printf("FAIL %s slot %d: old differs off a midpoint\n", T[k].name, h); }
                }
                if (argc > 3 && samples < 20000 && (i % 7 == 0 || bits(o) != bits(r)) && isfinite(xv) && isfinite(yv) && isfinite(zv) && isfinite(n)) {
                    samples++;
                    printf("S %d %08x %08x %08x %08x\n", kind, f32_as_u32((float)xv), f32_as_u32((float)yv), f32_as_u32((float)zv), f32_as_u32((float)n));
                }
            }
        }
    }
    printf("compared %ld slots, %ld fails, old double form one rounding off (midpoints) %ld, off elsewhere %ld\n", compared, fails, dr_seen, dr_bad);
    return fails != 0 || dr_seen == 0;
}
"""


def c_source(nan=False):
    out = ['#include "ppc.h"\n', '#include "ppc_nan.h"\n' if nan else ""]
    table = []
    kinds = {"madd": 0, "msub": 1, "nmadd": 2, "nmsub": 3}
    for k, (name, op, xo5, lanes) in enumerate(FORMS):
        out.append("static void nw%d(Cpu* c) { %s }\n" % (k, emit(op, xo5, True, nan=nan)))
        out.append("static void od%d(Cpu* c) { %s }\n" % (k, emit(op, xo5, False, nan=nan)))
        kd, ops = [], []
        for h in range(2):
            lane = lanes[h] if h < len(lanes) else None
            if not lane:
                kd.append(-1)
                ops.append("{0, 0, 0}")
            elif lane[0] in kinds:
                kd.append(kinds[lane[0]])
                ops.append("{%s}" % ", ".join(str(REG[r] * 2 + hh) for r, hh in lane[1:]))
            else:
                kd.append(9)
                ops.append("{0, 0, 0}")
        if op == 59:  # both slots get the result: slot 1 checked like slot 0
            kd[1], ops[1] = kd[0], ops[0]
        table.append('{"%s", nw%d, od%d, {%d, %d}, {%s, %s}}' % (name, k, k, kd[0], kd[1], ops[0], ops[1]))
    out.append("static const struct { const char* name; void (*nw)(Cpu*); void (*od)(Cpu*); int kind[2]; int op[2][3]; } "
               "T[] = {%s};\n#define NFORMS %d\n" % (", ".join(table), len(FORMS)))
    return "".join(out) + MAIN


def f32(w):
    return struct.unpack(">f", struct.pack(">I", w))[0]


def round_single(q):
    """exact rational -> binary32, round to nearest even, gradual underflow, overflow to infinity: the bits"""
    if q == 0:
        return None  # sign of an exact zero: the caller decides
    sign = 0x80000000 if q < 0 else 0
    q = abs(q)
    e = q.numerator.bit_length() - q.denominator.bit_length()
    while Fraction(2) ** e > q:
        e -= 1
    while Fraction(2) ** (e + 1) <= q:
        e += 1
    e = max(e, -126)
    ulp = Fraction(2) ** (e - 23)
    m = q / ulp
    n = m.numerator // m.denominator
    rem = m - n
    if rem > Fraction(1, 2) or (rem == Fraction(1, 2) and n & 1):
        n += 1
    if n == 1 << 24:
        n >>= 1
        e += 1
    if e > 127:
        return sign | 0x7F800000
    if n < 1 << 23:
        return sign | n  # subnormal (e == -126)
    return sign | ((e + 127) << 23) | (n - (1 << 23))


@unittest.skipUnless(CC, "no C compiler")
class Randomized(unittest.TestCase):
    def run_c(self, opt, nan, rounds, sample=False):
        with tempfile.TemporaryDirectory() as tmp:
            src = os.path.join(tmp, "t.c")
            with open(src, "w") as f:
                f.write(c_source(nan))
            exe = os.path.join(tmp, "t")
            subprocess.run([CC, "-std=gnu11", opt, "-ffp-contract=off", "-fno-strict-aliasing", "-fwrapv", "-w",
                            "-I" + os.path.join(ROOT, "runtime", "include"), "-I" + HERE, src, "-o", exe, "-lm"],
                           check=True)
            r = subprocess.run([exe, str(rounds), "n" if nan else "-"] + (["sample"] if sample else []),
                               capture_output=True, text=True)
            return r.returncode, r.stdout

    def test_O0(self):
        rc, out = self.run_c("-O0", False, 30000)
        self.assertEqual(rc, 0, out[-3000:])

    def test_O2(self):
        rc, out = self.run_c("-O2", False, 400000)
        self.assertEqual(rc, 0, out[-3000:])
        print(out.strip().splitlines()[-1])

    def test_O2_nan_propagation(self):
        rc, out = self.run_c("-O2", True, 100000)
        self.assertEqual(rc, 0, out[-3000:])

    def test_reference_is_exact(self):
        """the C reference (and so the new code, equal to it) against rational arithmetic"""
        rc, out = self.run_c("-O2", False, 30000, sample=True)
        self.assertEqual(rc, 0, out[-3000:])
        n = 0
        for line in out.splitlines():
            if not line.startswith("S "):
                continue
            _, kind, x, y, z, got = line.split()
            kind = int(kind)
            x, y, z, got = (int(v, 16) for v in (x, y, z, got))
            fx, fy, fz = f32(x), f32(y), f32(z)
            if kind in (1, 3):
                fz = -fz
            q = Fraction(fx) * Fraction(fy) + Fraction(fz)
            want = round_single(q)
            if want is None:  # exact zero: IEEE sign rule for x*y + z (-0 only when both terms are -0)
                import math
                p_neg = math.copysign(1, fx) * math.copysign(1, fy) < 0
                z_neg = math.copysign(1, fz) < 0
                want = 0x80000000 if (fx * fy == 0 and fz == 0 and p_neg and z_neg) else 0
            if kind >= 2:
                want ^= 0x80000000
            self.assertEqual(got, want, line)
            n += 1
        self.assertGreater(n, 1000)


# ---- isyncfree on synthetic code ------------------------------------------------------------------------------
def lfd(f, d, r=1):
    return (50 << 26) | (f << 21) | (r << 16) | (d & 0xFFFF)


def lfs(f, d, r=1):
    return (48 << 26) | (f << 21) | (r << 16) | (d & 0xFFFF)


def lwz(rt, d, r=1):
    return (32 << 26) | (rt << 21) | (r << 16) | (d & 0xFFFF)


def addi(rt, ra, v):
    return (14 << 26) | (rt << 21) | (ra << 16) | (v & 0xFFFF)


ISYNC, BLR = 0x4C00012C, 0x4E800020
MTLR0 = 0x7C0803A6
FMADDS = word(59, 29)
STWCX = (31 << 26) | (5 << 21) | (0 << 16) | (3 << 11) | (150 << 1) | 1
BNE_BACK = (16 << 26) | (4 << 21) | (2 << 16) | (-12 & 0xFFFC)
SYNC = (31 << 26) | (598 << 1)
EPI = [lfs(31, 0x20), lfd(31, 0x18), FMADDS, lwz(31, 0x14), ISYNC, lwz(0, 0x2C), MTLR0, addi(1, 1, 0x28), BLR]


def check(words, at=None, base=0x02000000):
    words = list(words)
    i = words.index(ISYNC) if at is None else at
    m = {base + 4 * k: w for k, w in enumerate(words)}
    t = isyncfree.branch_targets(words, base)
    return isyncfree.epilogue_isync(m.__getitem__, m.__contains__, t, base + 4 * i)


class Ctx:
    imm_override = {}


class Isync(unittest.TestCase):
    def test_epilogue(self):
        self.assertTrue(check(EPI))

    def test_r11_epilogue_and_tail_branch(self):
        w = [addi(11, 29, 0x48), lfs(31, 8, 11), lfd(31, 0, 11), ISYNC, lwz(0, 0x14, 11), addi(11, 11, 0x10), MTLR0,
             (31 << 26) | (11 << 21) | (1 << 16) | (11 << 11) | (444 << 1), BLR]
        self.assertTrue(check(w))
        w2 = EPI[:-1] + [(18 << 26) | 0x100]  # b elsewhere (a tail call)
        self.assertTrue(check(w2))

    def test_lock_idioms_kept(self):
        self.assertFalse(check([lfd(31, 0x18), STWCX, BNE_BACK, ISYNC, BLR]))  # straight after the branch
        self.assertFalse(check([lfd(31, 0x18), SYNC, ISYNC, lwz(0, 0x2C), MTLR0, addi(1, 1, 0x28), BLR]))  # no reload in the run
        self.assertFalse(check([lwz(3, 0, 4), STWCX, ISYNC, BLR]))

    def test_needs_a_callee_saved_reload(self):
        self.assertFalse(check([lfd(13, 0x18), lwz(31, 0x14), ISYNC, lwz(0, 0x2C), MTLR0, addi(1, 1, 0x28), BLR]))
        self.assertFalse(check([lfd(31, 0x18, 5), ISYNC, lwz(0, 0x2C), MTLR0, addi(1, 1, 0x28), BLR]))  # not the frame

    def test_tail_must_be_epilogue(self):
        self.assertFalse(check(EPI[:5] + [lwz(0, 0x2C, 3)] + EPI[6:]))  # a load through another register
        self.assertFalse(check(EPI[:5] + [lwz(0, 0x2C)] * 9 + [BLR]))  # too long
        self.assertFalse(check(EPI[:5] + [SYNC] + EPI[5:]))

    def test_branch_target_on_isync_kept(self):
        w = [(16 << 26) | (12 << 21) | (2 << 16) | 0x14] + EPI  # beq to the isync (index 5)
        self.assertFalse(check(w))

    def test_translation(self):
        saved = (ppc2c.isync_free, ppc2c.cur_addr, ppc2c.ISYNC_EPILOGUE)
        try:
            ppc2c.isync_free = frozenset([0x100])
            ppc2c.cur_addr = 0x100
            ppc2c.ISYNC_EPILOGUE = True
            self.assertNotIn("fence", ppc2c.translate(0x100, ISYNC, Ctx()))
            ppc2c.ISYNC_EPILOGUE = False
            self.assertIn("__ATOMIC_ACQUIRE", ppc2c.translate(0x100, ISYNC, Ctx()))
            ppc2c.ISYNC_EPILOGUE = True
            ppc2c.cur_addr = 0x104
            self.assertIn("__ATOMIC_ACQUIRE", ppc2c.translate(0x104, ISYNC, Ctx()))
        finally:
            ppc2c.isync_free, ppc2c.cur_addr, ppc2c.ISYNC_EPILOGUE = saved


if __name__ == "__main__":
    unittest.main()

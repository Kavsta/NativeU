#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""(recomp-fused) slotelide.py (the compiler's FPR save slots in locals) and ppc.h ppc_stfs_lfs: python3 test_slotelide.py

Synthetic functions: the GHS frame idiom qualifies; each way the slots could be reached otherwise (an r11- or
copied-r1-based reload, another access overlapping a slot, a store through an update form or an indexed r1 access,
a tail branch or return with the frame still there, an indirect jump, a conditional return, a fall-through past the
end, the register written between its stfd and its stfs, a missing ps_merge) does not. ppc_stfs_lfs against
ldf32(stf32(x)) through guest memory on random doubles of every class (C, -O0 and -O2)."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import ppc2c  # noqa: E402
import slotelide  # noqa: E402

CC = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")


def D(op, rt, ra, off):
    return (op << 26) | (rt << 21) | (ra << 16) | (off & 0xFFFF)


stwu = lambda n: D(37, 1, 1, -n)
stfd = lambda f, o, r=1: D(54, f, r, o)
stfs = lambda f, o, r=1: D(52, f, r, o)
lfd = lambda f, o, r=1: D(50, f, r, o)
lfs = lambda f, o, r=1: D(48, f, r, o)
lwz = lambda rt, o, r=1: D(32, rt, r, o)
stw = lambda rs, o, r=1: D(36, rs, r, o)
addi = lambda rt, ra, v: D(14, rt, ra, v)
merge10 = lambda f: (4 << 26) | (f << 21) | (f << 16) | (f << 11) | (592 << 1)
merge11 = lambda f: (4 << 26) | (f << 21) | (f << 16) | (f << 11) | (624 << 1)
mr = lambda ra, rs: (31 << 26) | (rs << 21) | (ra << 16) | (rs << 11) | (444 << 1)
FMADDS = (59 << 26) | (31 << 21) | (1 << 16) | (2 << 11) | (3 << 6) | (29 << 1)
MFLR0, MTLR0, BLR, ISYNC = 0x7C0802A6, 0x7C0803A6, 0x4E800020, 0x4C00012C
BCTR = 0x4E800420
BEQLR = 0x4D820020


def b(off, link=False):
    return (18 << 26) | (off & 0x03FFFFFC) | int(link)


def beq(off):
    return (16 << 26) | (12 << 21) | (2 << 16) | (off & 0xFFFC)


PRO = [stwu(0x30), MFLR0, stfd(31, 0x20), merge10(31), stfs(31, 0x28), stw(0, 0x34)]
EPI = [lfs(31, 0x28), lfd(31, 0x20), ISYNC, lwz(0, 0x34), MTLR0, addi(1, 1, 0x30), BLR]
BODY = [lfs(31, 0, 3), FMADDS, b(0x100, link=True), stfs(31, 4, 3)]
BASE = 0x02000000


def slots(words):
    m = {BASE + 4 * i: w for i, w in enumerate(words)}
    return slotelide.frame_slots(m.__getitem__, BASE, BASE + 4 * len(words))


class FrameSlots(unittest.TestCase):
    def test_idiom(self):
        r = slots(PRO + BODY + EPI)
        self.assertEqual(sorted(v[0] for v in r.values()), ["load4", "load8", "save4", "save8"])
        self.assertEqual(r[BASE + 8], ("save8", 31, 0x20))
        self.assertEqual(r[BASE + 16], ("save4", 31, 0x28))
        r2 = slots([stwu(0x30), MFLR0, stfd(31, 0x20), merge11(31), stfs(31, 0x28)] + BODY + EPI)
        self.assertEqual(len(r2), 4)

    def test_two_registers_interleaved_and_a_loop(self):
        pro = [stwu(0x40), stfd(30, 0x10), merge10(30), stfd(31, 0x20), stfs(30, 0x18), merge10(31), stfs(31, 0x28)]
        loop = [lfs(30, 0, 3), FMADDS, beq(-8)]
        epi = [lfs(30, 0x18), lfs(31, 0x28), lfd(30, 0x10), lfd(31, 0x20), ISYNC, addi(1, 1, 0x40), BLR]
        self.assertEqual(len(slots(pro + loop + epi)), 8)

    def test_r11_epilogue(self):
        epi = [addi(11, 1, 0x30), lfs(31, -8, 11), lfd(31, -0x10, 11), ISYNC, mr(1, 11), BLR]
        self.assertEqual(slots(PRO + BODY + epi), {})

    def test_save_without_its_reloads(self):
        self.assertEqual(slots(PRO + [lfd(31, 0x20), addi(1, 1, 0x30), BLR]), {})  # no lfs reload
        self.assertEqual(slots(PRO + [addi(11, 1, 0x30), b(0x100, link=True), mr(1, 11), BLR]), {})  # a restore helper

    def test_rules_with_the_reloads_present(self):
        self.assertEqual(slots(PRO + [mr(29, 1), addi(11, 29, 0x8)] + EPI), {})  # r11 from r1
        self.assertEqual(slots(PRO + [mr(29, 1), lfd(31, 0x20, 29)] + EPI), {})  # a reload through a copy of r1
        self.assertEqual(slots(PRO + [beq(8), b(0x1000)] + EPI), {})  # a tail branch with the frame there
        self.assertEqual(slots(PRO + [beq(12), addi(1, 3, 0), BLR] + EPI), {})  # r1 from elsewhere, then return

    def test_copied_r1_reload(self):
        self.assertEqual(slots(PRO + [mr(29, 1), addi(11, 29, 0x20), lfd(31, 0, 11)] + EPI), {})

    def test_other_access_to_a_slot(self):
        self.assertEqual(slots(PRO + [lwz(3, 0x24)] + EPI), {})  # the double slot's low word
        self.assertEqual(slots(PRO + [stfs(0, 0x28)] + EPI), {})  # another register into the single slot
        self.assertEqual(slots(PRO + [lfd(30, 0x20)] + EPI), {})  # another register from the double slot
        self.assertEqual(slots(PRO + [D(47, 28, 1, 0x18)] + EPI), {})  # stmw r28 over 0x18..0x27

    def test_access_beside_the_slots_is_fine(self):
        self.assertEqual(len(slots(PRO + [lwz(3, 0x8), stfd(0, 0x10), lfs(31, 0x2C)] + EPI)), 4)

    def test_r1_update_and_indexed(self):
        self.assertEqual(slots(PRO + [D(37, 0, 1, -16)] + EPI), {})  # stwu r0, -16(r1): moves r1
        self.assertEqual(slots([lwz(3, -8)] + PRO + EPI), {})  # below r1 before the frame
        lwzx = (31 << 26) | (3 << 21) | (1 << 16) | (4 << 11) | (23 << 1)
        self.assertEqual(slots(PRO + [lwzx] + EPI), {})

    def test_exits(self):
        self.assertEqual(slots(PRO + [b(0x1000)] + EPI), {})  # a tail branch with the frame there
        self.assertEqual(slots(PRO + [BLR] + EPI), {})  # a return with the frame there
        self.assertEqual(slots(PRO + [BCTR] + EPI), {})
        self.assertEqual(slots(PRO + EPI[:-1] + [BCTR]), {})  # an indirect jump, even after the restore
        self.assertEqual(slots(PRO + [BEQLR] + EPI), {})
        self.assertEqual(slots(PRO + BODY + EPI[:-1]), {})  # falls off the end
        self.assertEqual(len(slots(PRO + BODY + EPI[:-1] + [b(0x1000)])), 4)  # a tail branch after the restore
        self.assertEqual(slots(PRO + [beq(0x1000)] + EPI), {})  # a branch out of the function

    def test_r1_moved_otherwise(self):
        self.assertEqual(slots(PRO + [addi(1, 1, 0x10)] + BODY + EPI), {})  # restore then more code (state conflict)
        self.assertEqual(slots(PRO + [addi(1, 3, 0)] + EPI), {})
        self.assertEqual(slots(PRO + [addi(1, 3, 0), BLR]), {})  # not a restore, then a return

    def test_prologue_shapes(self):
        self.assertEqual(slots([stwu(0x30), stfd(31, 0x20), FMADDS, merge10(31), stfs(31, 0x28)] + EPI), {})
        self.assertEqual(slots([stwu(0x30), stfd(31, 0x20), stfs(31, 0x28)] + EPI), {})  # no merge: not GHS's
        self.assertEqual(slots([stfd(31, 0x20), merge10(31), stfs(31, 0x28)] + EPI), {})  # no frame
        self.assertEqual(slots([stwu(0x30), stfd(13, 0x20), merge10(13), stfs(13, 0x28), lfs(13, 0x28), lfd(13, 0x20),
                                addi(1, 1, 0x30), BLR]), {})  # not callee-saved
        self.assertEqual(len(slots(PRO + EPI)), 4)  # no branch before the epilogue

    def test_post_restore_reload_rejected(self):
        epi = [lfs(31, 0x28), addi(1, 1, 0x30), lfd(31, 0x20 - 0x30), BLR]
        self.assertEqual(slots(PRO + epi), {})

    def test_text(self):
        saved = (ppc2c.fp_state, ppc2c.SINGLE)
        try:
            ppc2c.SINGLE = True
            ppc2c.fp_state = 0
            self.assertEqual(ppc2c.slot_text(31, "save8", 0x20), "fsl_20 = c->f[31].ps0;")
            self.assertEqual(ppc2c.slot_text(31, "save4", 0x28), "fsl_28 = ppc_stfs_lfs(c->f[31].ps0);")
            ppc2c.fp_state = 1 << 62
            self.assertEqual(ppc2c.slot_text(31, "save4", 0x28), "fsl_28 = c->f[31].ps0;")
            self.assertEqual(ppc2c.slot_text(31, "load8", -8), "c->f[31].ps0 = fsl_m8;")
            self.assertEqual(ppc2c.slot_text(31, "load4", 0x28),
                             "{ double v = fsl_28; c->f[31].ps0 = v; c->f[31].ps1 = v; }")
        finally:
            ppc2c.fp_state, ppc2c.SINGLE = saved


MAIN = r"""
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif
#include "ppc.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif
static uint64_t s_ = 0x2545F4914F6CDD1Dull;
static uint64_t rnd(void) { s_ ^= s_ << 13; s_ ^= s_ >> 7; s_ ^= s_ << 17; return s_; }
int main(void) {
    if (mmap(PPC_MEM_BASE, 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) return 2;
    long bad = 0;
    for (long i = 0; i < 4000000; i++) {
        uint64_t u = rnd();
        switch (i % 6) {
        case 0: break;                                                     /* any double, NaNs included */
        case 1: u = f64_as_u64((double)u32_as_f32((uint32_t)u)); break;    /* a single (incl. quieted NaNs, denormals) */
        case 2: u = f64_as_u64(ppc_lfs_value((uint32_t)u)); break;         /* what lfs loads (signalling NaNs too) */
        case 3: u = (u & 0x800FFFFFFFFFFFFFull) | ((uint64_t)(874 + u % 40) << 52); break; /* tiny: denormal stores */
        case 4: u &= 0x8000000000000000ull; break;                         /* zeros */
        default: u = (u & 0xFFF0000000000000ull) | 0x7FF0000000000000ull | (u & 0x000FFFFFFFFFFFFFull); break;
        }
        double d = u64_as_f64(u);
        stf32(0x100, d);
        uint64_t want = f64_as_u64(ldf32(0x100));
        uint64_t got = f64_as_u64(ppc_stfs_lfs(d));
        if (want != got && bad++ < 10) printf("FAIL %016llx: memory %016llx local %016llx\n", (unsigned long long)u,
                                              (unsigned long long)want, (unsigned long long)got);
    }
    printf("stfs/lfs round trips: %ld differ\n", bad);
    return bad != 0;
}
"""


@unittest.skipUnless(CC, "no C compiler")
class StfsLfs(unittest.TestCase):
    def run_opt(self, opt):
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = os.path.join(tmp, "t.c"), os.path.join(tmp, "t")
            with open(src, "w") as f:
                f.write(MAIN)
            subprocess.run([CC, "-std=gnu11", opt, "-ffp-contract=off", "-fno-strict-aliasing", "-fwrapv", "-w",
                            "-I" + os.path.join(ROOT, "runtime", "include"), src, "-o", exe], check=True)
            r = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_O0(self):
        self.run_opt("-O0")

    def test_O2(self):
        self.run_opt("-O2")


if __name__ == "__main__":
    unittest.main()

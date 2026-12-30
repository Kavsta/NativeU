# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""(kirbyhotfn) WII_SWHD_WB_CLEAN=1 and WII_SWHD_MFCR_BIT=1 (recomp/translate/hotfn.py; swhd-base tools/recomp/leaflocal.py
WWHD_RECOMP_WB_CLEAN; runtime/swhd/swhd_ppc.h PPC_MFCR_BIT, the check form's PPC_WB_CHECK_R / _F).

- The mfcr pass on text: the one-bit form (locals and struct form, rlwinm. with its CR0 tail), and what it never
  touches (another destination, a label between, a use that isn't one bit, a shift of 0).
- PPC_MFCR_BIT against rotl32(ppc_mfcr(c), n) & 1 for every n and random CR bytes (C), its check form, a mutant.
- Programs assembled here (test_recomp_swhd's and the branch programs, plus functions with many calls holding
  callee-saved and volatile registers across them, a callee that changes a volatile register a later callee reads,
  a conditional call, calls in a loop, register-file readers in the struct form, float compares read through mfcr)
  translated with each word, both, and neither: against emit.py's code state by state (WB_SAVED, + MEM_INLINE,
  SAFE_EABI), and against the words off with a poll at every entry and loop turn that saves the register file, lets
  another thread overwrite it and loads it back (SWHD_POLL_RT).
- The check form (WII_SWHD_HOTFN_CHECK=1): runs clean on the real words, reports a broken one.
- The words off: the same files as the tools before this change.
- Mutants (leaflocal.py's stores and its dirty rule, the pass's bit, register and adjacency rules, the macro's bit):
  each must be caught.
Everything here is synthetic: nothing comes from a disc.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))
import test_recomp_swhd as base  # noqa: E402
import test_recomp_regcc as rc  # noqa: E402

RUNTIME, TRANSLATE = base.RUNTIME, base.TRANSLATE
sys.path.insert(0, str(TRANSLATE))
import hotfn  # noqa: E402

x31, word_d = base.x31, base.word_d
_REPOS = Path(__file__).resolve().parents[5]


def _swhd_with_word():
    for p in [os.environ.get("SWHD_RECOMP", ""), str(_REPOS / "wt/swhd-base-kirby-hotfn/tools/recomp"),
              str(_REPOS / "swhd-base/tools/recomp")]:
        if p and (Path(p) / "leaflocal.py").exists() and "WB_CLEAN" in (Path(p) / "leaflocal.py").read_text():
            return Path(p)
    return None


SWHD = _swhd_with_word()
# the tools before this change, for the word-off check: swhd-base without the word, and NativeU's translate folder at
# the commit this branch starts from (a git archive of it)
REF_SWHD = next((Path(p) for p in [os.environ.get("HOTFN_REF_SWHD", ""), str(_REPOS / "swhd-base/tools/recomp")]
                 if p and (Path(p) / "leaflocal.py").exists() and "WB_CLEAN" not in (Path(p) / "leaflocal.py").read_text()), None)
REF_COMMIT = os.environ.get("HOTFN_REF_COMMIT", "9f2fedfa")
# (once swhd-base has the word: its tools at the commit before it, a git archive)
REF_SWHD_COMMIT = os.environ.get("HOTFN_REF_SWHD_COMMIT", "50b5ae3")

OFF = {"WII_SWHD_NONLEAF_SP": "1"}
WB = {**OFF, "WII_SWHD_WB_CLEAN": "1"}
BIT = {**OFF, "WII_SWHD_MFCR_BIT": "1"}
BOTH = {**OFF, "WII_SWHD_WB_CLEAN": "1", "WII_SWHD_MFCR_BIT": "1"}
CHECK = {**BOTH, "WII_SWHD_HOTFN_CHECK": "1"}
SAVED = ("-DWII_SWHD_WB_SAVED",)


def fcmpu(crf, a, b):
    return 63 << 26 | crf << 23 | a << 16 | b << 11


def cror(d, a, b):
    return 19 << 26 | d << 21 | a << 16 | b << 11 | 449 << 1


def rlwinm(a, s, sh, mb, me, rc=0):
    return 21 << 26 | s << 21 | a << 16 | sh << 11 | mb << 6 | me << 1 | rc


def mfcr(d):
    return x31(d, 0, 0, 19)


def lfs(d, a, off):
    return word_d(48, d, a, off)


def stfd(s, a, off):
    return word_d(54, s, a, off)


def stw(s, a, off):
    return word_d(36, s, a, off)


def fadds(d, a, b):
    return 59 << 26 | d << 21 | a << 16 | b << 11 | 21 << 1


def psq_st(s, a, off):
    return 60 << 26 | s << 21 | a << 16 | 0 << 15 | 0 << 12 | (off & 0xFFF)


def add(d, a, b):
    return x31(d, a, b, 266)


def cmpwi(crf, a, v):
    return 11 << 26 | crf << 23 | a << 16 | (v & 0xFFFF)


def struct_form(a):
    """an instruction hook (mfmsr / mtmsr): the function keeps the struct form and reads the register file"""
    a.word(x31(0, 0, 0, 83))            # mfmsr r0
    a.word(x31(0, 0, 0, 146))           # mtmsr r0


def leaf_g(a):
    # g: reads r3, r4, f1, f2; writes r3, f1; leaves every other register alone
    a.label("g")
    a.word(add(3, 3, 4))
    a.word(fadds(1, 1, 2))
    a.blr()


def dump(a, name="dump", hooked=False):
    # a callee that stores registers its caller held (volatile and callee-saved, ints and both float halves): it reads
    # them from the register file at its entry (a leaf with locals), or all along (hooked: the struct form)
    a.label(name)
    if hooked:
        struct_form(a)
    for k, r in enumerate((4, 5, 6, 7, 8, 9, 10, 11, 12, 28, 29, 30, 31)):
        a.word(stw(r, 31, 4 * k))
    for k, f in enumerate((1, 5, 6, 28, 29, 30, 31)):
        a.word(stfd(f, 31, 64 + 8 * k))
        a.word(psq_st(f, 31, 128 + 8 * k))
    a.blr()


def setup_regs(a):
    a.addi(31, 3, 0x100)                # callee-saved base for the dumps
    a.addi(30, 3, 0x200)
    a.addi(29, 3, 4)
    a.li(28, 3)
    for r in range(5, 13):
        a.addi(r, 3, 8 * r)
    a.word(lfs(31, 3, 0))
    a.word(lfs(30, 3, 4))
    a.word(fadds(29, 31, 30))
    a.word(fadds(28, 29, 31))
    a.word(lfs(5, 3, 8))
    a.word(fadds(6, 5, 30))


def many_calls(a):
    # registers set once, then calls of a leaf that leaves them alone, a change of one callee-saved register between
    # calls, and struct-form callees that read every one of them from the register file
    a.enter()
    setup_regs(a)
    a.branch("g", 1)
    a.addi(30, 30, 4)
    a.branch("g", 1)
    a.branch("dump", 1)
    a.branch("g", 1)
    a.word(fadds(30, 30, 1))            # a callee-saved float changed after a call
    a.branch("g", 1)
    a.branch("dump", 1)
    a.leave()
    a.mark_end = a.at
    dump(a)
    a.mark_second = a.at
    leaf_g(a)


def changed_volatile(a):
    # h writes r4 and f1 (its return registers; the caller doesn't take them, so it doesn't read them back at once);
    # a reader after it sees h's values, and so does the caller's own add after the calls
    a.enter()
    setup_regs(a)
    a.branch("h", 1)
    a.branch("dump", 1)
    a.addi(30, 30, 8)
    a.branch("h", 1)
    a.branch("dump", 1)
    a.word(add(3, 3, 4))
    a.leave()
    a.mark_end = a.at
    dump(a)
    a.mark_second = a.at
    a.label("h")
    a.li(4, 99)
    a.word(fadds(1, 5, 5))
    a.blr()


def conditional_call(a):
    # a conditional call (beql) that may not run, then registers changed, a conditional reader and a reader
    a.enter()
    setup_regs(a)
    a.word(cmpwi(0, 4, 32))
    a.conditional(12, 2, "g", 1)        # beql g
    a.addi(29, 29, 1)
    a.conditional(4, 2, "dump", 1)      # bnel dump (a reader of every register, r29 changed just before)
    a.branch("dump", 1)
    a.leave()
    a.mark_end = a.at
    dump(a)
    a.mark_second = a.at
    leaf_g(a)


def ctr_call(a):
    # bdnzl g (ctr 1 or 2 from r4: taken or not) after r29 changed, then a reader: the call may not have run
    a.enter()
    setup_regs(a)
    a.word(28 << 26 | 4 << 21 | 11 << 16 | 1)   # andi. r11, r4, 1
    a.addi(11, 11, 1)
    a.word(0x7C0903A6 | 11 << 21)               # mtctr r11
    a.addi(29, 29, 5)
    a.conditional(16, 0, "g", 1)        # bdnzl g
    a.branch("dump", 1)
    a.leave()
    a.mark_end = a.at
    dump(a)
    a.mark_second = a.at
    leaf_g(a)


def ps1_round(a):
    # f31 = two doubles (lfd, ps_merge00: ps1 not a single); h saves it as a callee does (stfd + psq_st,
    # ps1 as a single), changes it, restores it (psq_l + lfd): its ps1 may come back rounded. Without the word the
    # caller stores f31 again before the next call; the word must too.
    a.enter()
    a.addi(31, 3, 0x100)
    a.addi(30, 3, 0x200)
    a.word(50 << 26 | 31 << 21 | 3 << 16 | 16)            # lfd f31, 16(r3)
    a.word(50 << 26 | 2 << 21 | 3 << 16 | 24)             # lfd f2, 24(r3)
    a.word(4 << 26 | 31 << 21 | 31 << 16 | 2 << 11 | 528 << 1)  # ps_merge00 f31, f31, f2 (a double in ps1)
    a.branch("h", 1)
    a.branch("dump", 1)
    a.branch("h", 1)
    a.branch("dump", 1)
    a.leave()
    a.mark_end = a.at
    dump(a)
    a.mark_second = a.at
    a.label("h")
    a.word(60 << 26 | 31 << 21 | 3 << 16 | 0x300)          # psq_st f31, 0x300(r3), 0, 0
    a.word(54 << 26 | 31 << 21 | 3 << 16 | 0x308)          # stfd f31, 0x308(r3)
    a.word(fadds(31, 31, 31))
    a.word(56 << 26 | 31 << 21 | 3 << 16 | 0x300)          # psq_l f31, 0x300(r3), 0, 0
    a.word(50 << 26 | 31 << 21 | 3 << 16 | 0x308)          # lfd f31, 0x308(r3)
    a.blr()


def calls_in_loop(a):
    # 1-4 rounds of: a call, a change of r28 (the counter) and r29, a struct-form reader; then one more reader
    a.enter()
    setup_regs(a)
    a.word(28 << 26 | 28 << 21 | 4 << 16 | 3)   # andi. r28, r4, 3
    a.addi(28, 28, 1)
    a.label("top")
    a.branch("g", 1)
    a.addi(29, 29, 3)
    a.branch("dump", 1)
    a.addi(28, 28, -1)
    a.word(cmpwi(0, 28, 0))
    a.conditional(12, 1, "top")         # bgt top
    a.addi(5, 5, 1)
    a.branch("dump", 1)
    a.leave()
    a.mark_end = a.at
    dump(a)
    a.mark_second = a.at
    leaf_g(a)


def mfcr_bits(a, hooked=False):
    # float compares read through mfcr + rlwinm one bit (cror first, as compilers write a <= b), every field
    if hooked:
        struct_form(a)
    a.word(lfs(1, 3, 0))
    a.word(lfs(2, 3, 4))
    a.word(fcmpu(0, 1, 2))
    a.word(cror(2, 1, 2))               # cr0.eq = gt | eq
    a.word(mfcr(5))
    a.word(rlwinm(5, 5, 3, 31, 31))     # bit 2
    a.word(fcmpu(1, 2, 1))
    a.word(mfcr(6))
    a.word(rlwinm(6, 6, 6, 31, 31, 1))  # bit 5, rlwinm. (CR0 from the bit)
    a.word(mfcr(7))
    a.word(rlwinm(7, 7, 1, 31, 31))     # bit 0
    a.word(cmpwi(7, 4, 20))
    a.word(mfcr(8))
    a.word(rlwinm(8, 8, 31, 31, 31))    # bit 30
    a.word(mfcr(9))
    a.word(rlwinm(9, 9, 29, 31, 31))    # bit 28 (cr7.lt)
    a.word(mfcr(10))
    a.word(rlwinm(11, 10, 3, 31, 31))   # another destination: r10 keeps the whole CR
    a.word(mfcr(12))
    a.addi(12, 12, 1)                   # not one bit
    a.word(mfcr(0))
    a.word(rlwinm(0, 0, 0, 31, 31))     # shift 0: bit 31
    for k, r in enumerate((0, 5, 6, 7, 8, 9, 10, 11, 12)):
        a.word(stw(r, 1, -64 + 4 * k))
    a.word(add(3, 5, 6))
    a.word(add(3, 3, 7))
    a.word(add(4, 8, 9))
    a.blr()


def mfcr_hooked(a):
    mfcr_bits(a, hooked=True)


def mfcr_in_calls(a):
    # one-bit reads around calls in a function with locals (the bit kept in a callee-saved register across a call)
    a.enter()
    a.word(lfs(1, 3, 0))
    a.word(lfs(2, 3, 4))
    a.word(fcmpu(0, 1, 2))
    a.word(mfcr(31))
    a.word(rlwinm(31, 31, 2, 31, 31))   # bit 1
    a.addi(5, 3, 64)
    a.branch("g", 1)
    a.word(fcmpu(0, 1, 2))
    a.word(cror(2, 0, 2))
    a.word(mfcr(30))
    a.word(rlwinm(30, 30, 3, 31, 31))
    a.word(add(3, 30, 31))
    a.leave()
    a.mark_end = a.at
    leaf_g(a)


def mfcr_label(a):
    # the bit line is also reached by a jump that skips the mfcr: there r3 is all ones (bit 1), not the CR (EQ 0)
    a.li(3, -1)
    a.word(cmpwi(0, 4, 10))
    a.conditional(12, 1, "skip")        # bgt skip
    a.word(mfcr(3))
    a.label("skip")
    a.word(rlwinm(3, 3, 3, 31, 31))
    a.blr()


def struct_reader(a):
    # many_calls with a struct-form reader (an instruction hook: the differential driver's polling mode can't follow
    # its split, so this one is compared with emit.py's code only)
    a.enter()
    setup_regs(a)
    a.branch("g", 1)
    a.addi(30, 30, 4)
    a.branch("g", 1)
    a.branch("dump", 1)
    a.word(fadds(30, 30, 1))
    a.branch("g", 1)
    a.branch("dump", 1)
    a.leave()
    a.mark_end = a.at
    dump(a, hooked=True)
    a.mark_second = a.at
    leaf_g(a)


PROGRAMS = [("many_calls", many_calls), ("changed_volatile", changed_volatile), ("conditional_call", conditional_call),
            ("ctr_call", ctr_call), ("ps1_round", ps1_round),
            ("calls_in_loop", calls_in_loop), ("mfcr_bits", mfcr_bits), ("mfcr_hooked", mfcr_hooked),
            ("mfcr_in_calls", mfcr_in_calls), ("mfcr_label", mfcr_label),
            ("struct_reader", struct_reader)]
POLLED = [n for n, _ in PROGRAMS if n not in ("struct_reader", "mfcr_hooked")]


def all_programs():
    return PROGRAMS + rc.REGCC_PROGRAMS + rc._BASE_PROGRAMS()


def program_starts():
    return [0x80200000 + i * 0x1000 for i in range(len(all_programs()))]


# Word off (before this change too): a call in "c->ctr--; if (...) { call }" (bdnzl/bdzl) is taken as surely run, so
# registers dirty before it (r1, callee-saved ones) are left unstored when it doesn't run. ctr_call shows it: the word-off
# write-backs (off, bit) fail it against emit.py's code; WB_CLEAN's own rule keeps them dirty and passes.
KNOWN_OFF = {0x80200000 + 0x1000 * [n for n, _ in all_programs()].index("ctr_call")}


def failing(r):
    """The programs (first addresses) with a failing state in a differential run's output."""
    return {int(x, 16) for x in re.findall(r"^([0-9a-f]{8}) state \d+:", r.stdout, re.M)}


class Translated(rc.Translated):
    def __init__(self, words, swhd=None, translate=TRANSLATE):
        old = rc.all_programs
        rc.all_programs = all_programs
        try:
            super().__init__(words, swhd=swhd or SWHD, translate=translate)
        finally:
            rc.all_programs = old


def mutant_swhd(edits):
    old = rc.SWHD
    rc.SWHD = SWHD
    try:
        return rc.mutant_swhd(edits)
    finally:
        rc.SWHD = old


def against_emit(t, extra=SAVED, mutate=None):
    return rc.against_emit(t, extra, mutate)


def against_off(on, off, extra=SAVED, runtime=RUNTIME):
    return rc.against_off(on, off, extra=extra, runtime=runtime)


def call_stores(text):
    """register-file stores written before calls (plain and PPC_WB_SAVED's) in the generated text"""
    n = 0
    for m in re.finditer(r"\{ ([^{}]*?)\b(?:s_[0-9A-F]{8})\(c\);", text):
        n += len(re.findall(r"c->[rfp]\[\d+\] = ", m.group(1)))
    return n


class TransformTest(unittest.TestCase):
    def run_pass(self, text, mutant=""):
        old = hotfn.MUTANT
        hotfn.MUTANT = mutant
        try:
            counts = {"mfcr": 0, "bit": 0}
            return hotfn.transform(text, counts), counts
        finally:
            hotfn.MUTANT = old

    def test_one_bit(self):
        text = ("    r16 = ppc_mfcr(c); /* 80245A64: 7E000026 */\n"
                "    r16 = rotl32(r16, 3) & 0x00000001u; cr0_rc_m(c, r16, 4); /* 80245A68: 56101FFF */\n"
                "    if (!c->crb[2]) { goto L_80245B6C; } /* 80245A6C: 40820100 */\n")
        out, counts = self.run_pass(text)
        self.assertEqual(counts, {"mfcr": 1, "bit": 1})
        self.assertEqual(out, "    ; /* 80245A64: 7E000026 */\n"
                              "    r16 = PPC_MFCR_BIT(c, 3); cr0_rc_m(c, r16, 4); /* 80245A68: 56101FFF */\n"
                              "    if (!c->crb[2]) { goto L_80245B6C; } /* 80245A6C: 40820100 */\n")

    def test_struct_form(self):
        text = ("    c->r[0] = ppc_mfcr(c); /* 80000000: 7C000026 */\n"
                "    c->r[0] = rotl32(c->r[0], 1) & 0x00000001u; /* 80000004: 54000FFE */\n")
        out, counts = self.run_pass(text)
        self.assertEqual(counts["bit"], 1)
        self.assertIn("c->r[0] = PPC_MFCR_BIT(c, 1); /* 80000004", out)
        self.assertNotIn("ppc_mfcr", out)

    def test_untouched(self):
        for text in [
            # another destination: the mfcr's register keeps the whole CR
            "    r10 = ppc_mfcr(c); /* 80000000: 7D400026 */\n    r11 = rotl32(r10, 3) & 0x00000001u; /* 80000004: 554B1FFE */\n",
            # a label between: the bit line is reached from elsewhere
            "    r3 = ppc_mfcr(c); /* 80000000: 7C600026 */\nL_80000004: ;\n    r3 = rotl32(r3, 3) & 0x00000001u; /* 80000004: 54631FFE */\n",
            # not one bit
            "    r3 = ppc_mfcr(c); /* 80000000: 7C600026 */\n    r3 = rotl32(r3, 3) & 0x00000003u; /* 80000004: 54631FFC */\n",
            "    r3 = ppc_mfcr(c); /* 80000000: 7C600026 */\n    r3 = r3 + 0x00000001u; /* 80000004: 38630001 */\n",
            # a shift of 0 (bit 31): left as it is
            "    r3 = ppc_mfcr(c); /* 80000000: 7C600026 */\n    r3 = rotl32(r3, 0) & 0x00000001u; /* 80000004: 546307FE */\n",
            # another register read in the bit line
            "    r3 = ppc_mfcr(c); /* 80000000: 7C600026 */\n    r3 = rotl32(r4, 3) & 0x00000001u; /* 80000004: 54831FFE */\n",
        ]:
            out, counts = self.run_pass(text)
            self.assertEqual(out, text)
            self.assertEqual(counts["bit"], 0)

    def test_mutant_changes_the_bit(self):
        text = ("    r3 = ppc_mfcr(c); /* 80000000: 7C600026 */\n"
                "    r3 = rotl32(r3, 3) & 0x00000001u; /* 80000004: 54631FFE */\n")
        self.assertIn("PPC_MFCR_BIT(c, 4)", self.run_pass(text, "off1")[0])


MACRO_TEST = r"""
#include <stdio.h>
#include <stdlib.h>
#include "swhd/swhd_glue.h"
Cpu cpu;
int main(void) {
    unsigned long long rng = 88172645463325252ull, bad = 0;
    for (int round = 0; round < 20000; round++) {
        for (int i = 0; i < 32; i++) {
            rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
            cpu.crb[i] = (uint8_t)(round & 1 ? rng & 1 : rng);  /* booleans, and any byte (only bit 0 counts) */
        }
        uint32_t cr = ppc_mfcr(&cpu);
        for (int n = 1; n < 32; n++) {
            uint32_t want = rotl32(cr, (uint32_t)n) & 1u;
            uint32_t got;
            switch (n) {
#define C(k) case k: got = PPC_MFCR_BIT(&cpu, k); break;
            C(1) C(2) C(3) C(4) C(5) C(6) C(7) C(8) C(9) C(10) C(11) C(12) C(13) C(14) C(15) C(16) C(17) C(18) C(19)
            C(20) C(21) C(22) C(23) C(24) C(25) C(26) C(27) C(28) C(29) C(30) C(31)
            default: got = 2;
            }
            if (got != want) { if (bad++ < 5) printf("n %d: %u vs %u\n", n, got, want); }
        }
    }
#ifdef WII_SWHD_HOTFN_CHECK
    printf("checks %llu differ %llu\n", (unsigned long long)swhd_hotfn_checks[0], (unsigned long long)swhd_hotfn_checks[1]);
#endif
    printf("bad %llu\n", bad);
    return bad != 0;
}
"""


class MacroTest(unittest.TestCase):
    def run_macro(self, extra=(), header=None):
        with tempfile.TemporaryDirectory() as folder:
            src = Path(folder) / "m.c"
            src.write_text(MACRO_TEST)
            first = None
            if header is not None:
                first = Path(folder) / "inc"
                (first / "swhd").mkdir(parents=True)
                (first / "swhd/swhd_ppc.h").write_text(header.replace('"../cpu.h"', '"%s"' % (RUNTIME / "cpu.h")))
                shutil.copy(RUNTIME / "swhd/swhd_glue.h", first / "swhd/swhd_glue.h")
                for h in (RUNTIME / "swhd").glob("*.h"):
                    if not (first / "swhd" / h.name).exists():
                        shutil.copy(h, first / "swhd" / h.name)
            return base.run_c(src, Path(folder) / "m", extra=list(extra), include_first=first)

    def test_same_as_mfcr(self):
        r = self.run_macro()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("bad 0", r.stdout)

    def test_check_form(self):
        r = self.run_macro(("-DWII_SWHD_HOTFN_CHECK",))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("checks 620000 differ 0", r.stdout)
        self.assertNotIn("DIFFER", r.stderr)

    def test_mutants(self):
        text = (RUNTIME / "swhd/swhd_ppc.h").read_text()
        good = "#define PPC_MFCR_BIT(c, n) ((uint32_t)((c)->crb[((n) + 31) & 31] & 1u))"
        self.assertIn(good, text)
        for bad in ("#define PPC_MFCR_BIT(c, n) ((uint32_t)((c)->crb[((n) + 30) & 31] & 1u))",
                    "#define PPC_MFCR_BIT(c, n) ((uint32_t)((c)->crb[((n) + 31) & 31]))",
                    "#define PPC_MFCR_BIT(c, n) ((uint32_t)((c)->crb[(32 - (n)) & 31] & 1u))"):
            r = self.run_macro(header=text.replace(good, bad))
            self.assertNotEqual(r.returncode, 0, bad + r.stdout)
        # and the check form reports its own difference
        fast = "uint32_t fast = (uint32_t)(c->crb[(n + 31) & 31] & 1u)"
        self.assertIn(fast, text)
        r = self.run_macro(("-DWII_SWHD_HOTFN_CHECK",), header=text.replace(fast, fast.replace("31) & 31", "30) & 31")))
        self.assertIn("hotfn-check DIFFER: mfcr bit", r.stderr)


@unittest.skipUnless(SWHD, "needs SWHD's translator with WWHD_RECOMP_WB_CLEAN (SWHD_RECOMP=.../tools/recomp)")
class ProgramsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.t = {k: Translated(w) for k, w in (("off", OFF), ("wb", WB), ("bit", BIT), ("both", BOTH), ("check", CHECK))}

    @classmethod
    def tearDownClass(cls):
        for t in cls.t.values():
            t.close()

    def ok(self, r, what="", names=None, known=frozenset()):
        if not (known and failing(r) and failing(r) <= known and "escaped" not in r.stdout):
            self.assertEqual(r.returncode, 0, what + r.stdout[-4000:] + r.stderr[-2000:])
        compared = int(re.search(r"states compared (\d+)", r.stdout).group(1))
        self.assertGreater(compared, 30 * len(program_starts()), what + r.stdout[-2000:])
        never = {int(x, 16) for x in re.findall(r"^([0-9a-f]{8}) never compared", r.stdout, re.M)}
        mine = [a for (n, _), a in zip(PROGRAMS, program_starts()) if names is None or n in names]
        self.assertFalse(never & set(mine), r.stdout[-3000:])
        self.assertNotIn("DIFFER", r.stderr)

    def test_translated(self):
        for k, t in self.t.items():
            self.assertEqual(t.run.returncode, 0, k + t.log)
        self.assertIn("wb-clean: WWHD_RECOMP_WB_CLEAN=1:", self.t["wb"].run.stderr)
        self.assertRegex(self.t["bit"].run.stdout, r"hotfn: WII_SWHD_MFCR_BIT=1: [1-9]\d* of \d+ mfcr one bit")
        funcs = {k: (t.generated / "swhd_funcs.h").read_text() for k, t in self.t.items()}
        self.assertNotIn("WII_SWHD_WB_CLEAN", funcs["off"] + funcs["bit"])
        self.assertIn("#define WII_SWHD_WB_CLEAN 1", funcs["wb"])
        self.assertIn("#define WII_SWHD_MFCR_BIT 1", funcs["bit"])
        self.assertIn("#define WII_SWHD_HOTFN_CHECK 1", funcs["check"])

    def test_text(self):
        off, wb, bit = self.t["off"].text(), self.t["wb"].text(), self.t["bit"].text()
        # fewer register-file stores before calls; none through PPC_WB_SAVED
        self.assertLess(call_stores(wb), call_stores(off) * 0.8, (call_stores(wb), call_stores(off)))
        self.assertIn("PPC_WB_SAVED((", off)
        self.assertNotIn("PPC_WB_SAVED((", wb)
        # the mfcr pass: the other destination and the non-bit use keep ppc_mfcr
        self.assertIn("PPC_MFCR_BIT(c, 3)", bit)
        self.assertIn("PPC_MFCR_BIT(c, 29)", bit)
        self.assertIn("c->r[5] = PPC_MFCR_BIT(c, 3)", bit)  # mfcr_hooked: the struct form
        self.assertEqual(bit.count("ppc_mfcr(c)"), off.count("ppc_mfcr(c)") - bit.count("PPC_MFCR_BIT(c,"))
        self.assertNotIn("PPC_MFCR_BIT", off + wb)
        self.assertIn("PPC_WB_CHECK_R(c, ", self.t["check"].text())

    def test_same_results_as_emit(self):
        for k in ("wb", "bit", "both"):
            # (TRUST_EABI too with WB_CLEAN: its plain stores make even that form store what a callee may save on its
            # stack; the word off in that form isn't emit.py's results, see test_same_results_as_off_under_polls)
            forms = (SAVED, SAVED + ("-DWII_SWHD_MEM_INLINE",), ("-DWII_SWHD_SAFE_EABI",)) + ((rc.TRUST,) if k != "bit" else ())
            for extra in forms:
                with self.subTest(word=k, extra=extra):
                    self.ok(against_emit(self.t[k], extra), "%s %s " % (k, extra), known=KNOWN_OFF if k == "bit" else ())

    def test_same_results_as_off_under_polls(self):
        # the title's form (WB_SAVED); under TRUST_EABI the word stores what the word off leaves stale (a callee's
        # stack save of a callee-saved register): more exact, so not the same, and emit.py's results are the measure
        for k in ("wb", "both"):
            with self.subTest(word=k):
                self.ok(against_off(self.t[k], self.t["off"]), k + " ", names=POLLED, known=KNOWN_OFF)

    def test_check_form(self):
        r = against_emit(self.t["check"], SAVED)
        self.ok(r, "check ")
        m = re.findall(r"hotfn-check: mfcr bits (\d+) \(differ (\d+)\), clean registers (\d+) \(differ (\d+)\)", r.stderr)
        self.assertTrue(m, r.stderr[-2000:])
        bits, bdiff, regs, rdiff = map(int, m[-1])
        self.assertGreater(bits, 0)
        self.assertGreater(regs, 0)
        self.assertEqual((bdiff, rdiff), (0, 0))

    def test_word_off_same_bytes(self):
        with tempfile.TemporaryDirectory() as ref:
            top = subprocess.run(["git", "-C", str(HERE), "rev-parse", "--show-toplevel"], capture_output=True,
                                 text=True).stdout.strip() or str(HERE)
            arch = subprocess.run(["git", "-C", top, "archive", REF_COMMIT, "backends/wii/recomp/translate"],
                                  capture_output=True)
            if arch.returncode:
                self.skipTest("no git archive of %s" % REF_COMMIT)
            subprocess.run(["tar", "x", "-C", ref], input=arch.stdout, check=True)
            ref_swhd = REF_SWHD
            if ref_swhd is None:
                arch = subprocess.run(["git", "-C", str(_REPOS / "swhd-base"), "archive", REF_SWHD_COMMIT, "tools/recomp"],
                                      capture_output=True)
                if arch.returncode:
                    self.skipTest("no swhd-base without the word (HOTFN_REF_SWHD or a git archive of %s)" % REF_SWHD_COMMIT)
                subprocess.run(["tar", "x", "-C", ref], input=arch.stdout, check=True)
                ref_swhd = Path(ref) / "tools/recomp"
            plain = Translated(OFF, swhd=ref_swhd, translate=Path(ref) / "backends/wii/recomp/translate")
            try:
                self.assertEqual(plain.run.returncode, 0, plain.log)
                names = sorted(p.name for p in self.t["off"].generated.glob("swhd_*") if p.is_file())
                self.assertGreater(len(names), 3)
                self.assertEqual(names, sorted(p.name for p in plain.generated.glob("swhd_*") if p.is_file()))
                for name in names:
                    self.assertEqual((self.t["off"].generated / name).read_bytes(), (plain.generated / name).read_bytes(), name)
            finally:
                plain.close()


# a call under an if counted as surely run (only bdnzl's form still seen as conditional)
COND_MUTANT = {"leaflocal.py": [('''        if m.string[:m.start()].lstrip().startswith("if ("):
            return set(d)
        if clean:''', '''        if clean:'''), ('re.compile(r"\\bif \\(|\\?")', 're.compile(r"c->ctr--")')]}


@unittest.skipUnless(SWHD, "needs SWHD's translator with WWHD_RECOMP_WB_CLEAN (SWHD_RECOMP=.../tools/recomp)")
class MutantTest(unittest.TestCase):
    """Each rule broken once: a check above must fail."""

    @classmethod
    def setUpClass(cls):
        cls.off = Translated(OFF)

    @classmethod
    def tearDownClass(cls):
        cls.off.close()

    def translated(self, words, edits=None):
        swhd = mutant_swhd(edits) if edits else None
        try:
            t = Translated(words, swhd=swhd)
        finally:
            if swhd:
                shutil.rmtree(swhd.parent, ignore_errors=True)
        self.addCleanup(t.close)
        self.assertEqual(t.run.returncode, 0, t.log)
        return t

    def caught(self, t, check=False, off_form=False):
        # (ctr_call fails wherever the word-off write-backs run, see KNOWN_OFF: not a catch there)
        rs = [against_emit(t), against_off(t, self.off)]
        if check:
            rs.append(against_emit(t, SAVED))
        known = [KNOWN_OFF if off_form else set(), KNOWN_OFF] + [set()] * check
        if any((r.returncode != 0 and not (failing(r) and failing(r) <= k)) or "DIFFER" in r.stderr
               for r, k in zip(rs, known)):
            return rs
        self.fail("the mutant went unnoticed: " + "".join(r.stdout[-800:] for r in rs))

    def test_conditional_call_cleans(self):
        # a call that may not run counted as having stored everything
        self.caught(self.translated(WB, COND_MUTANT))

    def test_ctr_call_cleans(self):
        # a call after "c->ctr--; if (...)" (bdnzl) counted as surely run
        self.caught(self.translated(WB, {"leaflocal.py": [(
            "            if _COND_BEFORE.search(m.string[:m.start()]):\n                return set(d)\n", "")]}))

    def test_plain_call_without_callee_saved_stores(self):
        self.caught(self.translated(WB, {"leaflocal.py": [(
            'pieces.append("{ %s %s %s }" % (wb(d), callx, after.strip()))\n            elif is_plain(m):',
            'pieces.append("{ %s %s %s }" % (wb(d - elide), callx, after.strip()))\n            elif is_plain(m):')]}))

    def test_summarised_call_without_skipped_stores(self):
        # the volatile registers a callee leaves alone not stored, but counted clean after the call
        self.caught(self.translated(WB, {"leaflocal.py": [(
            'pieces.append("{ %s %s %s }" % (wb(d), callx, after))',
            'pieces.append("{ %s %s %s }" % (wb(store | (d - dv)), callx, after))')]}))

    def test_check_form_reports(self):
        # the check form sees the conditional-call mutant at run time
        rs = self.caught(self.translated(CHECK, COND_MUTANT), check=True)
        self.assertTrue(any("hotfn-check DIFFER: clean register" in r.stderr for r in rs), [r.stderr[-500:] for r in rs])

    def test_bit_off_by_one(self):
        t = self.translated({**BIT, "WII_SWHD_MFCR_BIT_MUTANT": "off1"})
        self.assertIn("MUTANT off1", t.run.stdout)
        self.caught(t, off_form=True)

    def test_pass_across_a_label(self):
        t = self.translated({**BIT, "WII_SWHD_MFCR_BIT_MUTANT": "label"})
        self.assertIn("MUTANT label", t.run.stdout)
        self.caught(t, off_form=True)

    def test_other_destination_taken(self):
        # mfcr_bits' r10 (the whole CR, stored) / r11 (one bit of it): the pair taken as one bit
        t = self.translated(BIT)
        text = t.text()
        mutated = re.sub(r"(\n[ \t]+)r10 = ppc_mfcr\(c\);( /\* [0-9A-F]{8}: [0-9A-F]{8} \*/)(\n[ \t]+)r11 = rotl32\(r10, (\d+)\) & 0x00000001u;",
                         r"\1;\2\3r11 = PPC_MFCR_BIT(c, \4);", text, count=1)
        self.assertNotEqual(mutated, text)
        self.caught_text(t, text, mutated)

    def test_summarised_call_without_read_backs(self):
        # a summarised call's volatile registers the callee writes not read again (counted clean): h's r7
        self.caught(self.translated(WB, {"leaflocal.py": [(
            'pieces.append("{ %s %s %s }" % (wb(d), callx, after))',
            'pieces.append("{ %s %s %s }" % (wb(d), callx, keep))')]}))

    def caught_text(self, t, text, mutated):
        files = sorted(t.generated.glob("swhd_code_*.c"))

        def mutate(paths):
            for p in paths:
                s = p.read_text()
                for old_line, new_line in zip(text.split("\n"), mutated.split("\n")):
                    if old_line != new_line and old_line in s:
                        s = s.replace(old_line, new_line)
                p.write_text(s)
        self.assertTrue(files)
        with tempfile.TemporaryDirectory() as folder:
            r = base.link_harness(folder, t.generated, t.emit_copy, t.starts, t.starts, mutate=mutate, extra=SAVED)
        self.assertNotEqual(r.returncode, 0, "the mutant went unnoticed: " + r.stdout[-800:])


if __name__ == "__main__":
    unittest.main()

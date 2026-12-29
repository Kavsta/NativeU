# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""The Wii native-function library (recomp/translate/wii_nativelib.py, runtime/wii_nativelib.c, swhd/wii_nativelib.h).

- Shapes: what normalise() blanks (calls leaving the function, lis-built addresses, small data) and what it keeps;
  params read back from the words; short rows need their exact words; callee checks.
- The translation words (configure), the profile file, the report, and the text a row turns a function into.
- The runtime's row table agrees with the translator's; the C test of the words and the bodies' guards and results.
- A mutation of a body (runtime/swhd/wii_nativelib.h) fails the C test.
Everything is synthetic: made-up instruction words, no game code. The equivalence against a game's own translated
functions is recomp/tools/check_wii_nativelib.py (it needs a game's generated code, which stays local).
"""
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
WII = HERE.parent
RUNTIME = WII / "recomp/runtime"
sys.path.insert(0, str(WII / "recomp/translate"))
import wii_nativelib as nl  # noqa: E402

FLAGS = ["-w", "-O1", "-fno-strict-aliasing", "-fwrapv", "-fsigned-char", "-ffp-contract=off"]


def lis(d, v):
    return (15 << 26) | (d << 21) | (v & 0xFFFF)


def addi(d, a, v):
    return (14 << 26) | (d << 21) | (a << 16) | (v & 0xFFFF)


def ori(a, s, v):
    return (24 << 26) | (s << 21) | (a << 16) | (v & 0xFFFF)


def lfs(d, a, v):
    return (48 << 26) | (d << 21) | (a << 16) | (v & 0xFFFF)


def bl(frm, to):
    return (18 << 26) | ((to - frm) & 0x03FFFFFC) | 1


def b(frm, to):
    return (18 << 26) | ((to - frm) & 0x03FFFFFC)


BLR = 0x4E800020
ADD = 0x7C632214  # add r3, r3, r4


def body(start, r2_off=-100, addr=0x80123450, call_to=0x80001000, n_pad=10):
    """a made-up function: a call, a branch inside, an address built by lis + addi, a small-data load"""
    w = [lis(5, addr >> 16), addi(5, 5, addr & 0xFFFF), lfs(1, 2, r2_off), bl(start + 12, call_to)]
    w += [ADD] * n_pad
    w += [b(start + 4 * len(w), start + 4 * (len(w) + 2)), ADD, BLR]
    return w


class Shapes(unittest.TestCase):
    def test_same_code_elsewhere_has_the_same_shape(self):
        x = body(0x80010000)
        y = body(0x80420000, r2_off=-200, addr=0x808E45B0, call_to=0x80002000)
        self.assertEqual(nl.shape(x, 0x80010000), nl.shape(y, 0x80420000))
        self.assertNotEqual(nl.raw_crc(x), nl.raw_crc(y))

    def test_real_differences_change_the_shape(self):
        x = body(0x80010000)
        for k, w in [(4, 0x7C632215), (2, lfs(2, 2, -100)), (1, addi(6, 5, 0x3450))]:
            y = list(x)
            y[k] = w
            self.assertNotEqual(nl.shape(x, 0x80010000), nl.shape(y, 0x80010000), k)

    def test_a_branch_inside_keeps_its_target(self):
        start = 0x80010000
        x = body(start)
        y = list(x)
        y[-3] = b(start + 4 * (len(y) - 3), start + 4 * (len(y) - 2))  # another place inside
        self.assertNotEqual(nl.shape(x, start), nl.shape(y, start))
        # a b leaving the function (a tail call) is blanked like a bl
        z1, z2 = list(x), list(x)
        z1[-3] = b(start + 4 * (len(x) - 3), 0x80500000)
        z2[-3] = b(start + 4 * (len(x) - 3), 0x80600000)
        self.assertEqual(nl.shape(z1, start), nl.shape(z2, start))

    def test_ori_after_lis_and_other_bases(self):
        x = [lis(4, 0x8000), ori(4, 4, 0x1234), lfs(1, 13, 8), lfs(1, 3, 8)]
        y = [lis(4, 0x8100), ori(4, 4, 0x5678), lfs(1, 13, 12), lfs(1, 3, 8)]
        self.assertEqual(nl.normalise(x), nl.normalise(y))
        y[3] = lfs(1, 3, 12)  # r3 is no address the shape blanks
        self.assertNotEqual(nl.normalise(x), nl.normalise(y))

    def test_lis_constants_and_reused_registers(self):
        # a lis that loads a plain constant (no address use after it) keeps its value in the shape
        x = [lis(4, 0x4330), lfs(1, 3, 8)]
        y = [lis(4, 0x4340), lfs(1, 3, 8)]
        self.assertNotEqual(nl.normalise(x), nl.normalise(y))
        # once the register is written again (here: addi from another register), its offsets count again
        x = [lis(4, 0x8000), addi(4, 3, 16), lfs(1, 4, 8)]
        y = [lis(4, 0x8000), addi(4, 3, 16), lfs(1, 4, 12)]
        self.assertNotEqual(nl.normalise(x), nl.normalise(y))
        # lis r0 is not an address base: li (addi rD, 0, v) and absolute loads keep their immediates
        x = [lis(0, 0x4330), addi(5, 0, 96), lfs(1, 0, 8)]
        y = [lis(0, 0x4330), addi(5, 0, 64), lfs(1, 0, 8)]
        self.assertNotEqual(nl.normalise(x), nl.normalise(y))
        y = [lis(0, 0x4330), addi(5, 0, 96), lfs(1, 0, 12)]
        self.assertNotEqual(nl.normalise(x), nl.normalise(y))
        # an address carried to another register by addi is still an address there
        x = [lis(4, 0x8000), addi(5, 4, 0x100), lfs(1, 5, 8)]
        y = [lis(4, 0x8100), addi(5, 4, 0x200), lfs(1, 5, 12)]
        self.assertEqual(nl.normalise(x), nl.normalise(y))

    def test_params(self):
        row = nl.Row("t", 4, 0, params={"k": ("sda", 2), "a": ("abs", 0, 1)})
        w = body(0x80010000, r2_off=-7584, addr=0x808E45B0)
        self.assertEqual(nl.param_values(row, w), {"k": "-7584", "a": "0x808E45B0u"})
        w2 = [lis(4, 0x8000), ori(4, 4, 0x9234)]
        self.assertEqual(nl.param_values(nl.Row("t", 2, 0, params={"a": ("abs", 0, 1)}), w2), {"a": "0x80009234u"})

    def test_short_rows_need_their_exact_words(self):
        start = 0x80010000
        w = body(start, n_pad=0)[:8]
        row = nl.Row("shorty", len(w), nl.shape(w, start)[1])
        saved = dict(nl.EXACT_WORDS)
        try:
            nl.EXACT_WORDS["shorty"] = {nl.raw_crc(w)}
            self.assertTrue(nl.has_shape(row, w, start))
            other = body(start, r2_off=-4, n_pad=0)[:8]
            self.assertEqual(nl.shape(w, start), nl.shape(other, start))
            self.assertFalse(nl.has_shape(row, other, start))
        finally:
            nl.EXACT_WORDS.clear()
            nl.EXACT_WORDS.update(saved)

    def test_callees_are_checked(self):
        start, callee = 0x80010000, 0x80001000
        leaf = [ADD] * 12 + [BLR]
        caller = body(start, call_to=callee)
        leaf_row = nl.Row("leaf", len(leaf), nl.shape(leaf, callee)[1])
        row = nl.Row("caller", len(caller), nl.shape(caller, start)[1], calls={3: "leaf"})
        mem = {start: caller, callee: leaf}

        def words_at(a, n):
            return mem[a][:n] if a in mem and len(mem[a]) >= n else None
        saved = dict(nl.BY_NAME)
        try:
            nl.BY_NAME.update(leaf=leaf_row, caller=row)
            self.assertTrue(nl.matches(row, words_at, start))
            mem[callee] = [ADD] * 11 + [0x7C632215, BLR]
            self.assertFalse(nl.matches(row, words_at, start))
        finally:
            nl.BY_NAME.clear()
            nl.BY_NAME.update(saved)

    def test_variants(self):
        x = body(0x80010000)
        y = body(0x80010000, n_pad=11)
        row = nl.Row("v", len(x), nl.shape(x, 0x80010000)[1], variants=(nl.shape(y, 0x80010000),))
        self.assertTrue(nl.has_shape(row, y, 0x80010000))


def text_of(start, words):
    lines = ["void f_%08X(Cpu* __restrict c) {\n" % start, "    PPC_ENTER_FN(0x%08Xu, f_%08X);\n" % (start, start)]
    lines += ["    c->r[3] = c->r[3]; /* %08X: %08X */\n" % (start + 4 * k, w) for k, w in enumerate(words)]
    return "".join(lines) + "}"


class Translation(unittest.TestCase):
    def setUp(self):
        self.saved = (list(nl.ROWS), dict(nl.BY_NAME), dict(nl.ROW_ID))
        self.start = 0x80010000
        self.words = body(self.start, r2_off=-7584)
        row = nl.Row("fake_row", len(self.words), nl.shape(self.words, self.start)[1], params={"k": ("sda", 2)},
                     body="    if (!nl_fake(c, %(k)s)) { NL_FALLBACK(%(id)s); %(game)s(c); return; }\n")
        nl.ROWS[:] = nl.ROWS + [row]
        nl.BY_NAME["fake_row"] = row
        nl.ROW_ID["fake_row"] = len(nl.ROWS) - 1

    def tearDown(self):
        nl.ROWS[:], d, i = self.saved[0], self.saved[1], self.saved[2]
        nl.BY_NAME.clear(); nl.BY_NAME.update(d)
        nl.ROW_ID.clear(); nl.ROW_ID.update(i)
        nl.configure(False, {})

    def test_configure(self):
        self.assertEqual(nl.configure(False, {}), set())
        self.assertIn("fake_row", nl.configure(True, {}))
        self.assertEqual(nl.configure(True, {"WII_RECOMP_NATIVELIB": "0"}), set())
        self.assertIn("fake_row", nl.configure(False, {"WII_RECOMP_NATIVELIB": "1"}))
        self.assertNotIn("fake_row", nl.configure(True, {"WII_RECOMP_NATIVELIB_OFF": "fake_row"}))
        with self.assertRaises(ValueError):
            nl.configure(True, {"WII_RECOMP_NATIVELIB_OFF": "nope"})

    def test_a_matching_function_becomes_the_row(self):
        nl.configure(True, {})
        text = text_of(self.start, self.words)
        new = nl.transform(text)
        self.assertIsNotNone(new)
        rid = nl.ROW_ID["fake_row"]
        self.assertIn("static __attribute__((noinline, cold)) void s_%08X_game(Cpu* __restrict c) {" % self.start, new)
        self.assertIn("wii_nl_state[%d] != 1" % rid, new)
        self.assertIn("nl_fake(c, -7584)", new)
        self.assertIn("NL_FALLBACK(%d); s_%08X_game(c); return;" % (rid, self.start), new)
        self.assertTrue(new.startswith(nl.RUNTIME_INCLUDE))
        self.assertIn("    PPC_ENTER_FN(0x%08Xu, f_%08X);\n    if (" % (self.start, self.start), new)
        self.assertEqual(nl.STATS["rows"]["fake_row"], [self.start])
        nl.STATS["rows"].clear()
        nl.collect(new)  # as swhd_wii.py reads it back from the files the translator's workers wrote
        self.assertEqual(nl.STATS["rows"]["fake_row"], [self.start])

    def test_other_functions_stay(self):
        nl.configure(True, {})
        other = list(self.words)
        other[4] = 0x7C632215
        self.assertIsNone(nl.transform(text_of(self.start, other)))
        nl.configure(False, {})
        self.assertIsNone(nl.transform(text_of(self.start, self.words)))
        self.assertIsNone(nl.transform("// hooked\n" + text_of(self.start, self.words)))

    def test_profile_and_report(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "native.txt"
            p.write_text("# c\nnativelib on\n%08X fake_row  # here\n80020000 fake_row\n" % self.start)
            rows, on = nl.title_rows(str(p))
            self.assertTrue(on)
            self.assertEqual(rows, [(self.start, "fake_row"), (0x80020000, "fake_row")])
            nl.configure(on, {})
            nl.transform(text_of(self.start, self.words))
            rep = nl.report(rows)
            self.assertIn("fake_row               %08X" % self.start, rep)
            self.assertIn("MISSING title row fake_row at 80020000", rep)
            for bad in ("80020000 nope\n", "80020000\n", "nativelib On\n"):
                p.write_text(bad)
                with self.assertRaises(ValueError):
                    nl.title_rows(str(p))
        self.assertEqual(nl.title_rows("/no/such/file"), ([], False))


class Runtime(unittest.TestCase):
    def test_row_tables_agree(self):
        text = (RUNTIME / "wii_nativelib_rows.h").read_text()
        names = re.findall(r'^\s+"([a-z0-9_]+)",$', text, re.M)
        self.assertEqual(names, [r.name for r in nl.ROWS])

    def test_profiles_name_known_rows(self):
        for p in (WII.parents[1] / "configs").glob("*/native.txt"):
            rows, _ = nl.title_rows(str(p))
            self.assertTrue(all(name in nl.BY_NAME for _, name in rows), p)

    def run_c(self, runtime_dir):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "t"
            subprocess.run(["clang", str(HERE / "c/test_wii_nativelib.c"), str(RUNTIME / "wii_nativelib.c"), *FLAGS,
                            f"-I{runtime_dir}", f"-I{RUNTIME}", "-lm", "-o", str(out)], check=True, capture_output=True, text=True)
            return subprocess.run([str(out)], capture_output=True, text=True, timeout=60)

    def test_words_guards_and_bodies(self):
        r = self.run_c(RUNTIME)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])
        self.assertIn("all passed", r.stdout)

    def test_a_broken_body_fails(self):
        text = (RUNTIME / "swhd/wii_nativelib.h").read_text()
        for old, new in [("if (ei[k] >= elen || ci[k] >= clen[k] || li[k] >= llen[k]) return 0;",
                          "if (ci[k] >= clen[k] || li[k] >= llen[k]) return 0;"),
                         ("nl_stf(B, e + 4u * ei[2], f11);", "nl_stf(B, e + 4u * ei[0], f11);"),
                         ("if (i == 16) { c->f[2] = single_to_double(w0); c->p[2] = single_to_double(w1); }", ""),
                         ("v0 = to_single(f9_0 * f0_1 + f13_0);", "v0 = to_single(f9_0 * f0_0 + f13_0);")]:
            self.assertIn(old, text)
            with tempfile.TemporaryDirectory() as d:
                (Path(d) / "swhd").mkdir()
                (Path(d) / "swhd/wii_nativelib.h").write_text(text.replace(old, new, 1).replace(
                    '#include "swhd_ppc.h"', f'#include "{RUNTIME / "swhd/swhd_ppc.h"}"'))
                r = self.run_c(d)
                self.assertNotEqual(r.returncode, 0, "mutant went unnoticed: %s" % old)


if __name__ == "__main__":
    unittest.main()

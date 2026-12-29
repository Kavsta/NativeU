# SPDX-License-Identifier: MPL-2.0
"""(native1) nativelib.py: shape matching, callee checks, gates, the generated text, the run-time table. Synthetic words
only (no game code). The bodies themselves: check_nativelib.py against generated code."""
import os
import re
import sys
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import nativefn  # noqa: E402
import nativelib  # noqa: E402

HEAD = "void f_%08X(Cpu* __restrict c) {\n    PPC_ENTER(0x%08Xu);\n"


def text(addr, words):
    lines = ["    ; /* %08X: %08X */" % (addr + 4 * i, w) for i, w in enumerate(words)]
    return HEAD % (addr, addr) + "\n".join(lines) + "\n    __builtin_unreachable();\n}"


def bl(frm, to):
    return 0x48000001 | ((to - frm) & 0x03FFFFFC)


LEAF = [0x38600001, 0x7C632214, 0x4E800020]  # li r3,1; add r3,r3,r4; blr


def caller(addr, leaf_at):
    return [0x7C0802A6, bl(addr + 4, leaf_at), 0x7C0803A6, 0x4E800020]


class Mem:
    def __init__(self):
        self.m = {}

    def put(self, addr, words):
        for i, w in enumerate(words):
            self.m[addr + 4 * i] = w

    def words_at(self, addr, n):
        out = [self.m.get(addr + 4 * i) for i in range(n)]
        return None if None in out else out


class Synthetic(unittest.TestCase):
    def setUp(self):
        self.saved = (nativelib.ROWS, nativelib.BY_NAME, nativelib.ROW_ID, nativelib.ENABLED)
        n, crc = nativelib.shape(LEAF)
        leaf = nativelib.Row("t_leaf", n, crc)
        n2, crc2 = nativelib.shape(caller(0x02000000, 0x02100000))
        call = nativelib.Row("t_call", n2, crc2, calls={1: "t_leaf"}, body="    c->r[3] = 7;\n")
        nativelib.ROWS = [leaf, call]
        nativelib.BY_NAME = {r.name: r for r in nativelib.ROWS}
        nativelib.ROW_ID = {r.name: i for i, r in enumerate(nativelib.ROWS)}
        nativelib.STATS["rows"] = {}
        nativelib.configure(True, env={})

    def tearDown(self):
        nativelib.ROWS, nativelib.BY_NAME, nativelib.ROW_ID, nativelib.ENABLED = self.saved

    def place(self, a, leaf_at, leaf=LEAF):
        mem = Mem()
        mem.put(leaf_at, leaf)
        mem.put(a, caller(a, leaf_at))
        return mem, text(a, caller(a, leaf_at))

    def test_shape_ignores_call_displacement(self):
        self.assertEqual(nativelib.shape(caller(0x02000000, 0x02100000)), nativelib.shape(caller(0x03000000, 0x02F00000)))

    def test_shape_keeps_other_words(self):
        w = caller(0x02000000, 0x02100000)
        w2 = list(w)
        w2[2] ^= 0x00200000
        self.assertNotEqual(nativelib.shape(w), nativelib.shape(w2))

    def test_plain_branch_not_masked(self):
        w = caller(0x02000000, 0x02100000)
        w2 = list(w)
        w[2], w2[2] = 0x48000008, 0x4800000C  # b +8 / b +12 inside the function
        self.assertNotEqual(nativelib.shape(w), nativelib.shape(w2))

    def test_site_or_mod_hook_keeps_code(self):
        mem, t = self.place(0x02000000, 0x02100000)
        for extra in ("    site_02000004(c);\n", "    PPC_MOD_HOOK(3, 0x02000000u);\n"):
            t2 = t.replace("    PPC_ENTER(0x02000000u);\n", "    PPC_ENTER(0x02000000u);\n" + extra)
            self.assertIs(nativefn.transform(t2, lambda x: None, mem.words_at), t2)

    def test_uses_rows_checked_at_run_time(self):
        nativelib.ROWS[1].uses = ("t_leaf",)
        try:
            mem, t = self.place(0x02000000, 0x02100000)
            out = nativefn.transform(t, lambda x: None, mem.words_at)
            self.assertIn("yexp_nl_state[1] != 1", out)
            self.assertIn("yexp_nl_state[0] != 1", out)
        finally:
            nativelib.ROWS[1].uses = ()

    def test_placed_in_reads_markers(self):
        import tempfile
        mem, t = self.place(0x0300F000, 0x02F00000)
        out = nativefn.transform(t, lambda x: None, mem.words_at)
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "code_000.c"), "w") as f:
                f.write(out)
            self.assertEqual(nativelib.placed_in(d), {"t_call": [0x0300F000]})
            nativelib.STATS["rows"] = {}
            self.assertIn("0300F000", nativelib.report([], d))

    def test_absolute_branch_not_masked(self):
        self.assertEqual(nativelib.normalise(0x48000102 | 0x100), 0x48000102 | 0x100)

    def test_branch_target_backwards(self):
        self.assertEqual(nativelib.branch_target(0x02000010, bl(0x02000010, 0x01FFFF00)), 0x01FFFF00)

    def test_placed_at_any_address(self):
        for a, leaf_at in ((0x02000000, 0x02100000), (0x0300F000, 0x02F00000)):
            mem, t = self.place(a, leaf_at)
            out = nativefn.transform(t, lambda x: None, mem.words_at)
            self.assertIn("nativelib row t_call", out)
            self.assertIn("void f_%08X_game(Cpu* __restrict c)" % a, out)
            self.assertIn("yexp_nl_state[1] != 1", out)
            self.assertIn("c->r[3] = 7;", out)

    def test_callee_must_match(self):
        bad = list(LEAF)
        bad[1] = 0x7C632215
        mem, t = self.place(0x02000000, 0x02100000, bad)
        self.assertIs(nativefn.transform(t, lambda x: None, mem.words_at), t)
        self.assertEqual(nativelib.STATS["shape_miss"] > 0, True)

    def test_callee_outside_text(self):
        mem, t = self.place(0x02000000, 0x02100000)
        self.assertIs(nativefn.transform(t, lambda x: None, lambda a, n: None), t)

    def test_no_reader_no_row_with_callees(self):
        mem, t = self.place(0x02000000, 0x02100000)
        self.assertIs(nativefn.transform(t, lambda x: None), t)

    def test_changed_word_keeps_code(self):
        mem, _ = self.place(0x02000000, 0x02100000)
        w = caller(0x02000000, 0x02100000)
        w[0] = 0x7C0902A6
        t = text(0x02000000, w)
        self.assertIs(nativefn.transform(t, lambda x: None, mem.words_at), t)

    def test_gate_off(self):
        for env, on in (({"WWHD_RECOMP_NATIVELIB": "0"}, True), ({}, False)):
            nativelib.configure(on, env=env)
            mem, t = self.place(0x02000000, 0x02100000)
            self.assertIs(nativefn.transform(t, lambda x: None, mem.words_at), t)

    def test_gate_env_on_and_row_off(self):
        nativelib.configure(False, env={"WWHD_RECOMP_NATIVELIB": "1"})
        mem, t = self.place(0x02000000, 0x02100000)
        self.assertIn("nativelib row", nativefn.transform(t, lambda x: None, mem.words_at))
        nativelib.configure(True, env={"WWHD_RECOMP_NATIVELIB_OFF": "t_call"})
        self.assertIs(nativefn.transform(t, lambda x: None, mem.words_at), t)

    def test_unknown_off_row_refused(self):
        with self.assertRaises(ValueError):
            nativelib.configure(True, env={"WWHD_RECOMP_NATIVELIB_OFF": "nope"})

    def test_hooked_function_untouched(self):
        mem, t = self.place(0x02000000, 0x02100000)
        hooked = "    hook_line();\n" + t
        self.assertIs(nativefn.transform(hooked, lambda x: None, mem.words_at), hooked)

    def test_report_lists_missing_title_row(self):
        mem, t = self.place(0x02000000, 0x02100000)
        nativefn.transform(t, lambda x: None, mem.words_at)
        rep = nativelib.report([(0x02000000, "t_call"), (0x02400000, "t_call")])
        self.assertIn("t_call", rep)
        self.assertIn("02000000", rep)
        self.assertIn("MISSING title row t_call at 02400000", rep)
        self.assertNotIn("MISSING title row t_call at 02000000", rep)


class RealRows(unittest.TestCase):
    def test_rows_well_formed(self):
        for r in nativelib.ROWS:
            self.assertTrue(re.fullmatch(r"[a-z0-9_]+", r.name))
            for i, callee in r.calls.items():
                self.assertLess(i, r.words)
                self.assertIn(callee, nativelib.BY_NAME)

    def test_bodies_write_only_r3_r4(self):
        for r in nativelib.ROWS:
            if r.body:
                self.assertEqual(set(re.findall(r"c->r\[(\d+)\]\s*=[^=]", r.body)) - {"3", "4"}, set(), r.name)
                self.assertNotRegex(r.body, r"\bst(8|16|32)\(", r.name)

    def test_runtime_table_matches(self):
        with open(os.path.join(HERE, "..", "..", "runtime", "src", "yexp", "yexp_nativelib.h")) as f:
            h = f.read()
        table = re.search(r"kRows\[\] = \{(.*?)\};", h, re.S).group(1)
        self.assertEqual(re.findall(r'"([a-z0-9_]+)"', table), [r.name for r in nativelib.ROWS])

    def test_title_rows_files(self):
        titles = os.path.join(HERE, "..", "..", "titles")
        for t in os.listdir(titles) if os.path.isdir(titles) else []:
            for a, n in nativelib.title_rows(os.path.join(titles, t, "native.txt")):
                self.assertIn(n, nativelib.BY_NAME)
                self.assertEqual(a & 3, 0)

    def test_shape_values_are_crc(self):
        self.assertEqual(nativelib.shape([1, 2]), (2, zlib.crc32(bytes([0, 0, 0, 1, 0, 0, 0, 2]))))


class HeapRows(unittest.TestCase):
    """(heapidx) the gf_heap_* rows: one family (all on or all off), the walk-free body only with the run-time word,
    the hot game copies restart themselves after a yield"""
    FAM = ("gf_heap_free", "gf_heap_alloc", "gf_heap_init", "gf_heap_clear")

    def gen(self, name, addr):
        r = nativelib.BY_NAME[name]
        head = "void f_%08X(Cpu* __restrict c) {\n" % addr
        game = head + "    PPC_ENTER_FN(0x%08Xu, f_%08X);\n    ;\n}" % (addr, addr)
        return nativelib.body_text(r, addr, head, game)

    def test_family_toggles_together(self):
        for n in self.FAM:
            r = nativelib.BY_NAME[n]
            linked = set(r.uses) | {n}
            self.assertIn("gf_heap_free", linked, n)
        self.assertEqual(set(nativelib.BY_NAME["gf_heap_free"].uses), set(self.FAM[1:]))

    def test_free_body_gated_by_word(self):
        t = self.gen("gf_heap_free", 0x02000000)
        self.assertIn("if (!NL_HX_ON()) { f_02000000_game(c); return; }", t)
        self.assertLess(t.index("NL_HX_ON()) {"), t.index("yexp_hx_free(c);"))
        self.assertIn("noinline, cold", t)  # the free's copy runs only with the word off

    def test_hot_copies_restart_themselves(self):
        for n in self.FAM[1:]:
            t = self.gen(n, 0x02000100)
            self.assertIn("PPC_ENTER_FN(0x02000100u, f_02000100_game);", t, n)
            self.assertNotIn("noinline, cold", t, n)
            self.assertEqual(t.count("f_02000100_game(c);"), 1 + len(nativelib.BY_NAME[n].uses) + 1, n)
            self.assertLess(t.index("f_02000100_game(c);\n    if (NL_HX_ON())"), len(t), n)

    def test_cold_rows_unchanged(self):
        t = self.gen("g3d_resdic_find", 0x02000200)
        self.assertIn("PPC_ENTER_FN(0x02000200u, f_02000200);", t.split("void f_02000200(Cpu")[0])

    def test_family_all_or_none(self):
        saved = (nativelib.ENABLED, nativelib.FAMILY_AT, nativelib.matches)
        try:
            nativelib.matches = lambda r, w, a, depth=0: True
            nativelib.ENABLED = set(nativelib.BY_NAME)
            fam = [(0x100 * (i + 1), n) for i, n in enumerate(self.FAM)]
            nativelib.FAMILY_AT = fam
            self.assertTrue(nativelib.family_ok(lambda a, n: [0] * n))
            nativelib.FAMILY_AT = fam[:3]  # clear not listed
            self.assertFalse(nativelib.family_ok(lambda a, n: [0] * n))
            nativelib.FAMILY_AT = fam + [(0x900, "gf_heap_init")]  # init twice
            self.assertFalse(nativelib.family_ok(lambda a, n: [0] * n))
            nativelib.FAMILY_AT = fam
            nativelib.ENABLED = set(nativelib.BY_NAME) - {"gf_heap_init"}  # WWHD_RECOMP_NATIVELIB_OFF
            self.assertFalse(nativelib.family_ok(lambda a, n: [0] * n))
            nativelib.ENABLED = set(nativelib.BY_NAME)
            nativelib.matches = lambda r, w, a, depth=0: r.name != "gf_heap_clear"  # hooked / other code
            self.assertFalse(nativelib.family_ok(lambda a, n: [0] * n))
        finally:
            nativelib.ENABLED, nativelib.FAMILY_AT, nativelib.matches = saved

    def test_shapes_distinct(self):
        seen = {}
        for r in nativelib.ROWS:
            self.assertNotIn((r.words, r.crc), seen, r.name)
            seen[(r.words, r.crc)] = r.name


if __name__ == "__main__":
    unittest.main()

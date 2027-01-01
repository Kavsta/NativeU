# SPDX-License-Identifier: MPL-2.0
"""The Wii native-function library (recomp/translate/wii_nativelib.py, runtime/wii_nativelib.c, swhd/wii_nativelib.h).

- Shapes: what normalise() blanks (calls leaving the function, lis-built addresses, small data) and what it keeps;
  params read back from the words; short rows need their exact words; callee checks.
- The translation words (configure), the profile file, the report, and the text a row turns a function into.
- The runtime's row table agrees with the translator's; the C test of the words and the bodies' guards and results.
- A mutation of a body (runtime/swhd/wii_nativelib.h) fails the C test.
- GX rows: spans, callees and params past the function (state / in / near / self), hardware addresses kept in the shape,
  the batches' words; the check tool's pipe capture finds a deliberately wrong body on a made-up function.
- Batch mem1 (memory, strings, the delay): what its rows match and what they do not; the bodies on the runtime's own
  watched, held and guard pages (test_wii_nativelib_watch.c).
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
sys.path.insert(0, str(WII / "recomp/tools"))
import wii_nativelib as nl  # noqa: E402
import check_wii_nativelib as check  # noqa: E402

FLAGS = ["-w", "-O1", "-fno-strict-aliasing", "-fwrapv", "-fsigned-char", "-ffp-contract=off"]


def lis(d, v):
    return (15 << 26) | (d << 21) | (v & 0xFFFF)


def addi(d, a, v):
    return (14 << 26) | (d << 21) | (a << 16) | (v & 0xFFFF)


def ori(a, s, v):
    return (24 << 26) | (s << 21) | (a << 16) | (v & 0xFFFF)


def lwz(d, a, v):
    return (32 << 26) | (d << 21) | (a << 16) | (v & 0xFFFF)


def stw(s, a, v):
    return (36 << 26) | (s << 21) | (a << 16) | (v & 0xFFFF)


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


class Memory:
    """words_at over a made-up program"""

    def __init__(self, *functions):
        self.words = {}
        for start, words in functions:
            self.put(start, words)

    def put(self, start, words):
        self.words.update({start + 4 * k: w for k, w in enumerate(words)})

    def __call__(self, a, n):
        out = [self.words.get(a + 4 * k) for k in range(n)]
        return None if None in out else out


class WiderShapes(unittest.TestCase):
    """spans, callee parts and the params read beyond the function"""

    def setUp(self):
        self.saved = dict(nl.PARTS)
        self.at, self.leaf_at, self.case_at = 0x80010000, 0x80001000, 0x80010000 + 4 * 16
        self.leaf = [lwz(4, 2, -80), addi(5, 13, -40)] + [ADD] * 10 + [BLR]
        self.code = [lwz(3, 2, -80), bl(self.at + 4, self.leaf_at), lis(6, 0x8080), addi(6, 6, 0x10)] + [ADD] * 11 + [BLR]
        self.case = [lwz(3, 2, -80), ADD, BLR]  # the switch's case: a function of its own to SWHD
        nl.PARTS["t_leaf"] = nl.Part("t_leaf", len(self.leaf), nl.shape(self.leaf, self.leaf_at)[1])
        whole = self.code + self.case
        self.row = nl.Row("t_row", len(self.code), nl.shape(self.code, self.at)[1], calls={1: "t_leaf"},
                          span=nl.shape(whole, self.at),
                          params={"k": ("state",), "t": ("in", 1, ("sda", 1)), "me": ("self",), "tab": ("abs", 2, 3),
                                  "cb": ("near", "t_leaf")})
        self.mem = Memory((self.at, whole), (self.leaf_at, self.leaf))

    def tearDown(self):
        nl.PARTS.clear()
        nl.PARTS.update(self.saved)

    def values(self):
        return nl.param_values(self.row, self.code, self.at, self.mem)

    def test_match_and_params(self):
        self.assertTrue(nl.matches(self.row, self.mem, self.at))
        self.assertEqual(self.values(), {"k": "-80", "t": "-40", "me": "0x80010000u", "tab": "0x80800010u", "cb": "0x80001000u"})

    def test_a_changed_case_or_callee_is_no_match(self):
        self.mem.put(self.case_at + 4, [0x7C632215])
        self.assertFalse(nl.matches(self.row, self.mem, self.at))
        self.mem.put(self.case_at + 4, [ADD])
        self.assertTrue(nl.matches(self.row, self.mem, self.at))
        self.mem.put(self.leaf_at + 8, [0x7C632215])
        self.assertFalse(nl.matches(self.row, self.mem, self.at))
        self.assertFalse(nl.matches(self.row, Memory((self.at, self.code), (self.leaf_at, self.leaf)), self.at))  # no case there

    def test_state_loads_must_agree(self):
        for at in (self.case_at, self.leaf_at):  # another small-data variable: the same shape, not the same state
            self.mem.put(at, [lwz(3 if at == self.case_at else 4, 2, -84)])
            self.assertTrue(nl.matches(self.row, self.mem, self.at))
            with self.assertRaises(nl.NoParam):
                self.values()
            self.mem.put(at, [lwz(3 if at == self.case_at else 4, 2, -80)])

    def test_a_call_nobody_named_is_no_match(self):
        self.row.calls = {}
        self.assertFalse(nl.matches(self.row, self.mem, self.at))
        self.row.cold = (1,)  # made only on the way back to the game's code
        self.assertTrue(nl.matches(self.row, self.mem, self.at))

    def test_placing_checks_a_plain_row_s_calls_too(self):
        self.row.calls, self.row.params, self.row.span, self.row.body = {}, {}, None, "    ;\n"
        saved = list(nl.ROWS), dict(nl.ROW_ID)
        nl.ROWS[:], nl.ROW_ID["t_row"], nl.ENABLED = [self.row], 0, {"t_row"}
        try:
            self.assertIsNone(nl.row_for(text_of(self.at, self.code), self.mem))
            self.row.cold = (1,)
            self.assertIs(nl.row_for(text_of(self.at, self.code), self.mem), self.row)
        finally:
            nl.ROWS[:] = saved[0]
            nl.ROW_ID.clear(); nl.ROW_ID.update(saved[1])
            nl.configure(False, {})

    def test_register_save_helpers_need_no_name(self):
        helper = 0x80004000
        save = [stw(k, 11, -4 * (32 - k)) for k in range(29, 32)] + [BLR]
        self.code[5] = bl(self.at + 20, helper)
        whole = self.code + self.case
        self.row.crc, self.row.span = nl.shape(self.code, self.at)[1], nl.shape(whole, self.at)
        self.mem.put(self.at, whole)
        self.assertFalse(nl.matches(self.row, self.mem, self.at))  # nothing there
        self.mem.put(helper, save)
        self.assertTrue(nl.matches(self.row, self.mem, self.at))
        self.mem.put(helper + 4, [stw(30, 11, -12)])
        self.assertFalse(nl.matches(self.row, self.mem, self.at))

    def test_near_code_must_use_the_same_state(self):
        other = [lwz(4, 2, -80)] + [ADD] * 13 + [BLR]
        nl.PARTS["t_near"] = nl.Part("t_near", len(other), nl.shape(other, 0x80003000)[1])
        self.row.params["cb"] = ("near", "t_near")
        self.mem.put(0x80003000, other)
        self.assertEqual(self.values()["cb"], "0x80003000u")
        self.mem.put(0x80003000, [lwz(4, 2, -84)])
        with self.assertRaises(nl.NoParam):
            self.values()

    def test_near_wants_one(self):
        self.mem.put(0x80002000, self.leaf)
        with self.assertRaises(nl.NoParam):
            self.values()

    def test_equal_words(self):
        w = [lfs(1, 2, -8), lfs(2, 2, -8), lfs(3, 2, -12)] + [lis(4, 0x8000), addi(4, 4, 4), lis(5, 0x8000), addi(5, 5, 8)]
        self.assertEqual(nl.param_values(nl.Row("t", 7, 0, params={"a": ("sda", 0, 1)}), w), {"a": "-8"})
        for p in (("sda", 0, 2), ("abs", 3, 4, 5, 6)):
            with self.assertRaises(nl.NoParam):
                nl.param_values(nl.Row("t", 7, 0, params={"a": p}), w)

    def test_a_row_with_disagreeing_params_is_not_placed(self):
        saved = list(nl.ROWS), dict(nl.BY_NAME), dict(nl.ROW_ID)
        self.row.body = "    (void)%(k)s;\n"
        nl.ROWS.append(self.row)
        nl.BY_NAME["t_row"], nl.ROW_ID["t_row"] = self.row, len(nl.ROWS) - 1
        try:
            nl.configure(True, {})
            self.assertIn("(void)-80;", nl.transform(text_of(self.at, self.code), self.mem))
            self.assertIsNone(nl.transform(text_of(self.at, self.code)))  # no reader: a span cannot be checked
            self.mem.put(self.case_at, [lwz(3, 2, -84)])
            self.assertIsNone(nl.transform(text_of(self.at, self.code), self.mem))
            self.assertEqual(nl.STATS["shape_miss"], 2)
        finally:
            nl.ROWS[:] = saved[0]
            nl.BY_NAME.clear(); nl.BY_NAME.update(saved[1])
            nl.ROW_ID.clear(); nl.ROW_ID.update(saved[2])
            nl.configure(False, {})

    def test_hardware_addresses_stay_in_the_shape(self):
        pipe = [lis(5, 0xCC01), stw(0, 5, -0x8000), BLR]
        other = [lis(5, 0xCC01), stw(0, 5, -0x7FF0), BLR]
        memory = [lis(5, 0x8001), stw(0, 5, -0x8000), BLR]
        self.assertEqual(nl.normalise(pipe), pipe)
        self.assertEqual(len({tuple(nl.normalise(w)) for w in (pipe, other, memory)}), 3)
        by_addi = [lis(5, 0xCC01), addi(4, 5, -0x8000), stw(0, 4, 0), BLR]
        self.assertEqual(nl.normalise(by_addi), by_addi)


class Batches(unittest.TestCase):
    def tearDown(self):
        nl.configure(False, {})

    def test_nativeu_options(self):
        options = {"NATIVEU_WII_ENGINE_NATIVELIB": "1", "NATIVEU_WII_ENGINE_NATIVELIB_BATCH": "gx1",
                   "NATIVEU_WII_ENGINE_NATIVELIB_OFF": "ps_mtx_copy", "WII_RECOMP_NATIVELIB": "0"}
        expected = nl.configure(True, {"WII_RECOMP_NATIVELIB_BATCH": "gx1", "WII_RECOMP_NATIVELIB_OFF": "ps_mtx_copy"})
        self.assertEqual(nl.configure(False, options), expected)
        self.assertEqual(options["WII_RECOMP_NATIVELIB"], "0")

    def test_off_without_the_word(self):
        self.assertEqual(nl.configure(True, {}), {"axfx_reverb_kernel", "ps_mtx_concat", "ps_mtx_copy"})
        gx1 = {r.name for r in nl.ROWS if r.batch == "gx1"}
        self.assertEqual(nl.configure(frozenset({"gx1"}), {}) - nl.configure(True, {}), gx1)
        self.assertEqual(nl.configure(True, {"WII_RECOMP_NATIVELIB_BATCH": "gx1"}) & gx1, gx1)
        self.assertEqual(len(nl.configure(True, {"WII_RECOMP_NATIVELIB_BATCH": "all"})), len(nl.ROWS))
        self.assertFalse(nl.configure(frozenset({"gx1"}), {"WII_RECOMP_NATIVELIB_BATCH": "none"}) & gx1)
        self.assertEqual(nl.configure(False, {"WII_RECOMP_NATIVELIB_BATCH": "all"}), set())
        self.assertNotIn("gx_begin", nl.configure(frozenset({"gx1"}), {"WII_RECOMP_NATIVELIB_OFF": "gx_begin"}))
        with self.assertRaises(ValueError):
            nl.configure(True, {"WII_RECOMP_NATIVELIB_BATCH": "gx9"})

    def test_batches_are_small_and_every_row_has_a_shape(self):
        for b in nl.BATCHES:
            self.assertLessEqual(sum(r.batch == b for r in nl.ROWS), 6)
        for r in list(nl.ROWS) + list(nl.PARTS.values()):
            self.assertTrue(r.crc and (not r.span or r.span[1]) and all(c in nl.PARTS or c in nl.BY_NAME for c in r.calls.values()), r.name)

    def test_profile_lines(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "native.txt"
            p.write_text("nativelib on\nbatch gx1 on\nbatch gx2 on # x\nbatch gx2 off\n80010000 gx_begin\n80010000 gx_set_array\n")
            rows, on = nl.title_rows(str(p))
            self.assertEqual(on, frozenset({"gx1"}))
            nl.configure(on, {})
            rep = nl.report(rows)
            self.assertIn("MISSING title row gx_begin", rep)
            self.assertNotIn("gx_set_array", rep)  # its batch is off: not expected
            p.write_text("batch gx1 on\n")
            self.assertEqual(nl.title_rows(str(p)), ([], False))
            for bad in ("batch gx9 on\n", "batch gx1\n", "batch gx1 yes\n"):
                p.write_text(bad)
                with self.assertRaises(ValueError):
                    nl.title_rows(str(p))

    def test_runtime_batches_agree(self):
        text = (RUNTIME / "wii_nativelib_rows.h").read_text()
        got = [(n, int(a), int(k)) for n, a, k in re.findall(r'^\s+\{"(\w+)", (\d+), (\d+)\},$', text, re.M)]
        ids = {b: [i for i, r in enumerate(nl.ROWS) if r.batch == b] for b in nl.BATCHES}
        self.assertEqual(got, [(b, v[0], len(v)) for b, v in ids.items()])
        self.assertTrue(all(v == list(range(v[0], v[-1] + 1)) for v in ids.values()))
        self.assertLessEqual(len(nl.ROWS), 64)
        names = sum(len(r.name) + 1 for r in nl.ROWS)
        size = int(re.search(r'char on\[(\d+)\]', (RUNTIME / "wii_nativelib.c").read_text()).group(1))
        self.assertLess(names, size)


class MemoryRows(unittest.TestCase):
    """the rows of batch mem1 as they are defined, their shapes swapped for made-up code of the same length"""
    AT, FILL = 0x80010000, 0x80020000

    def setUp(self):
        self.rows = [r for r in nl.ROWS if r.batch == "mem1"]
        self.saved = [(r, r.crc) for r in self.rows] + [(nl.PARTS["msl_fill_mem"], nl.PARTS["msl_fill_mem"].crc)]
        self.exact = dict(nl.EXACT_WORDS)
        self.words = {}
        for k, r in enumerate(self.rows):
            w = [0x38600000 | (100 * k + i) for i in range(r.words - 1)] + [BLR]  # li r3, a number
            if r.name == "c_memset":
                w[5] = bl(self.AT + 20, self.FILL)
            self.words[r.name] = w
            r.crc = nl.shape(w, self.AT)[1]
        self.fill = [ADD] * 44 + [BLR]
        nl.PARTS["msl_fill_mem"].crc = nl.shape(self.fill, self.FILL)[1]
        nl.EXACT_WORDS["c_strlen"] = {nl.raw_crc(self.words["c_strlen"])}
        nl.configure(frozenset({"mem1"}), {})

    def tearDown(self):
        for r, crc in self.saved:
            r.crc = crc
        nl.EXACT_WORDS.clear(); nl.EXACT_WORDS.update(self.exact)
        nl.configure(False, {})

    def place(self, words, fill=None):
        mem = {self.AT + 4 * k: w for k, w in enumerate(words)}
        mem.update({self.FILL + 4 * k: w for k, w in enumerate(fill or self.fill)})

        def at(addr, n):
            out = [mem.get(addr + 4 * k) for k in range(n)]
            return None if None in out else out
        return nl.transform(text_of(self.AT, words), at)

    def test_each_row_is_placed(self):
        self.assertEqual([r.name for r in self.rows],
                         ["c_memmove", "c_memset", "c_strcmp", "c_strncmp", "c_strlen", "axfx_delay_kernel"])
        for r in self.rows:
            new = self.place(self.words[r.name])
            self.assertIsNotNone(new, r.name)
            self.assertIn("if (__builtin_expect(!nl_%s(c), 0)) { NL_FALLBACK(%d); s_%08X_game(c); return; }"
                          % (r.name, nl.ROW_ID[r.name], self.AT), new)

    def test_near_misses_stay(self):
        for r in self.rows:
            w = self.words[r.name]
            for k in (0, len(w) // 2 + 1, len(w) - 1):
                self.assertIsNone(self.place(w[:k] + [w[k] ^ 1] + w[k + 1:]), "%s word %d" % (r.name, k))
            self.assertIsNone(self.place(w[:-1]), r.name)
            self.assertIsNone(self.place(w + [BLR]), r.name)

    def test_memset_needs_its_fill(self):
        w = self.words["c_memset"]
        self.assertIsNone(self.place(w, [ADD ^ 0x800] + self.fill[1:]))
        self.assertIsNone(self.place(w[:5] + [w[5] & ~1] + w[6:]))  # a jump, not a call
        self.assertIsNone(nl.transform(text_of(self.AT, w)))  # no reader: the callee cannot be checked

    def test_an_unnamed_call_is_no_match(self):
        r = nl.BY_NAME["c_strcmp"]
        w = list(self.words["c_strcmp"])
        w[9] = bl(self.AT + 36, self.FILL)
        r.crc = nl.shape(w, self.AT)[1]
        self.assertIsNone(self.place(w))

    def test_the_short_row_needs_its_exact_words(self):
        nl.EXACT_WORDS["c_strlen"] = {0}
        self.assertIsNone(self.place(self.words["c_strlen"]))

    def test_off_with_the_batch_off(self):
        nl.configure(True, {})
        for r in self.rows:
            self.assertIsNone(self.place(self.words[r.name]), r.name)


class SdkRows(unittest.TestCase):
    """batches sdk1 / sdk2 (PSMTX / PSVEC) as defined, their shapes swapped for made-up code of the same length: lfs
    from small data at the params' words, made-up words elsewhere"""
    AT = 0x80030000

    def setUp(self):
        self.rows = [r for r in nl.ROWS if r.batch in ("sdk1", "sdk2")]
        self.saved = [(r, r.crc) for r in self.rows]
        self.words = {}
        for k, r in enumerate(self.rows):
            w = [0x10000000 | (k << 16) | i for i in range(r.words - 1)] + [BLR]  # paired-single forms (opcode 4)
            for i, (name, p) in enumerate(sorted(r.params.items())):
                w[p[1]] = lfs(1 + i, 2, -0x1E00 - 4 * i)
            self.words[r.name] = w
            r.crc = nl.shape(w, self.AT)[1]
        nl.configure(frozenset({"sdk1", "sdk2"}), {})

    def tearDown(self):
        for r, crc in self.saved:
            r.crc = crc
        nl.configure(False, {})

    def test_rows_and_batches(self):
        self.assertEqual([r.name for r in self.rows],
                         ["ps_mtx_identity", "ps_vec_mag", "ps_vec_normalize", "ps_mtx_mult_vec", "ps_vec_cross",
                          "ps_mtx_inverse", "ps_mtx_trans_apply", "ps_mtx_scale_apply"])
        self.assertEqual({r.batch for r in self.rows[:6]}, {"sdk1"})
        self.assertEqual({r.batch for r in self.rows[6:]}, {"sdk2"})
        self.assertTrue(all(r.exact for r in self.rows))

    def test_each_row_is_placed_with_its_constants(self):
        for r in self.rows:
            new = nl.transform(text_of(self.AT, self.words[r.name]))
            self.assertIsNotNone(new, r.name)
            call = re.search(r"if \(__builtin_expect\(!nl_%s\(c([^)]*)\), 0\)\) \{ NL_FALLBACK\(%d\); s_%08X_game\(c\); return; \}"
                             % (r.name, nl.ROW_ID[r.name], self.AT), new)
            self.assertIsNotNone(call, r.name)
            want = {p[1]: -0x1E00 - 4 * i for i, (_, p) in enumerate(sorted(r.params.items()))}  # word -> displacement
            # the body's arguments: (name, the word its lfs is) as the SDK code has them, written out here
            fixed = {"ps_mtx_identity": [0, 1], "ps_vec_mag": [1, 10], "ps_vec_normalize": [3, 4]}.get(r.name, [])
            self.assertEqual(sorted(p[1] for p in r.params.values()), sorted(fixed), r.name)
            self.assertEqual(call.group(1), "".join(", %d" % want[k] for k in fixed), r.name)

    def test_the_short_identity_needs_no_exact_words_but_its_shape(self):
        r = nl.BY_NAME["ps_mtx_identity"]
        self.assertLess(r.words, nl.MIN_WORDS)
        self.assertNotIn(r.name, nl.EXACT_WORDS)
        w = self.words[r.name]
        other = list(w)
        other[0] = (w[0] & 0xFFFF0000) | (-0x10 & 0xFFFF)  # another game's small-data layout: same shape
        self.assertIsNotNone(nl.transform(text_of(self.AT, other)))
        for k in range(len(w)):
            if k in (0, 1):
                continue
            self.assertIsNone(nl.transform(text_of(self.AT, w[:k] + [w[k] ^ 0x20] + w[k + 1:])), k)  # a register changed
        self.assertIsNone(nl.transform(text_of(self.AT, w[:-1])))

    def test_near_misses_stay(self):
        for r in self.rows:
            w = self.words[r.name]
            for k in (len(w) // 2, len(w) - 2):
                if any(p[1] == k for p in r.params.values()):
                    continue
                self.assertIsNone(nl.transform(text_of(self.AT, w[:k] + [w[k] ^ 1] + w[k + 1:])), "%s word %d" % (r.name, k))

    def test_off_with_the_batches_off(self):
        nl.configure(frozenset({"sdk1"}), {})
        for r in self.rows:
            got = nl.transform(text_of(self.AT, self.words[r.name]))
            self.assertEqual(got is not None, r.batch == "sdk1", r.name)
        nl.configure(frozenset({"sdk1", "sdk2"}), {"WII_RECOMP_NATIVELIB_OFF": "ps_vec_mag"})
        self.assertIsNone(nl.transform(text_of(self.AT, self.words["ps_vec_mag"])))


class Nw4rRows(unittest.TestCase):
    """batch nw4r1: rows `over` others (same shape; a faster body). Placed in their base's stead when the batch is on;
    their run-time word off runs the base row; the report counts the base as placed. Shapes swapped for made-up code."""
    AT = 0x80040000

    def setUp(self):
        # placement on a made-up shape: the concat (no callees; gx_set_dirty_state_v's base is one of the GX rows' shapes)
        r = nl.BY_NAME["ps_mtx_concat_v"]
        base = nl.BY_NAME[r.over]
        self.pairs = [(r, base)]
        self.saved = [(r, r.crc), (base, base.crc)]
        w = [0x10000000 | i for i in range(base.words - 1)] + [BLR]
        w[4], w[7] = lis(6, 0x8050), addi(6, 6, 0x1230)  # k_unit: lis + addi
        r.crc = base.crc = nl.shape(w, self.AT)[1]
        self.words = {r.name: w}

    def tearDown(self):
        for r, crc in self.saved:
            r.crc = crc
        nl.configure(False, {})
        nl.STATS["rows"].clear()

    def test_rows(self):
        self.assertEqual([(r.name, b.name) for r, b in [(r, nl.BY_NAME[r.over]) for r in nl.ROWS if r.batch == "nw4r1"]],
                         [("ps_mtx_concat_v", "ps_mtx_concat"), ("gx_set_dirty_state_v", "gx_set_dirty_state")])
        for r in (nl.BY_NAME["ps_mtx_concat_v"], nl.BY_NAME["gx_set_dirty_state_v"]):
            b = nl.BY_NAME[r.over]
            self.assertEqual((r.words, r.crc, r.params, r.calls, r.span, r.variants), (b.words, b.crc, b.params, b.calls, b.span, b.variants))
            self.assertIsNone(b.over)
            self.assertIn("nl_%s(" % r.name, r.body)
        self.assertNotIn("ps_mtx_concat_v", nl.configure(True, {}))  # the batch is off without its word
        # only with its base on
        self.assertNotIn("gx_set_dirty_state_v", nl.configure(frozenset({"nw4r1"}), {}))  # gx1 off
        self.assertIn("gx_set_dirty_state_v", nl.configure(frozenset({"nw4r1", "gx1"}), {}))
        self.assertNotIn("ps_mtx_concat_v", nl.configure(frozenset({"nw4r1"}), {"WII_RECOMP_NATIVELIB_OFF": "ps_mtx_concat"}))

    def test_runtime_over_table_agrees(self):
        text = (RUNTIME / "wii_nativelib_rows.h").read_text()
        got = [(int(a), int(b)) for a, b in re.findall(r"^\s+\{(\d+), (\d+)\},$", text, re.M)]
        self.assertEqual(got, [(nl.ROW_ID[r.name], nl.ROW_ID[r.over]) for r in nl.ROWS if r.over])

    def placed(self, r, on, env=None):
        nl.configure(on, env or {})
        new = nl.transform(text_of(self.AT, self.words[r.name]))
        self.assertIsNotNone(new, r.name)
        return re.search(r"/\* wii_nativelib row ([a-z0-9_]+) at", new).group(1), new

    def test_over_rows_win_when_their_batch_is_on(self):
        for r, b in self.pairs:
            got, new = self.placed(r, frozenset({"nw4r1"}))
            self.assertEqual(got, r.name)
            rid, bid = nl.ROW_ID[r.name], nl.ROW_ID[b.name]
            # the row's word off: the base row's state, count and body, the game's code only past that
            off = new.split("/* wii_nativelib row")[0]
            self.assertIn("wii_nl_state[%d] != 1, 0) && !wii_nl_on(%d)) { \n" % (rid, rid), off)
            self.assertIn("wii_nl_state[%d] != 1, 0) && !wii_nl_on(%d)) { s_%08X_game(c); return; }" % (bid, bid, self.AT), off)
            self.assertIn("wii_nl_hit(%d);" % bid, off)
            self.assertIn("nl_%s(" % b.name, off)
            self.assertIn("NL_FALLBACK(%d)" % bid, off)
            self.assertNotIn("nl_%s(" % r.name, off)
            self.assertIn("NL_FALLBACK(%d)" % rid, new.split("/* wii_nativelib row")[1])
            self.assertEqual(self.placed(r, True)[0], b.name, "batch off: the base row")
            self.assertEqual(self.placed(r, frozenset({"nw4r1"}), {"WII_RECOMP_NATIVELIB_OFF": r.name})[0], b.name)
            nl.configure(frozenset({"nw4r1"}), {"WII_RECOMP_NATIVELIB_OFF": b.name})
            self.assertIsNone(nl.transform(text_of(self.AT, self.words[r.name])), "the base off: neither placed")

    def test_report_counts_the_base_as_placed(self):
        for r, b in self.pairs:
            nl.STATS["rows"].clear()
            nl.configure(frozenset({"nw4r1"}), {})
            nl.collect(nl.transform(text_of(self.AT, self.words[r.name])))
            rep = nl.report([(self.AT, b.name), (self.AT + 0x100, b.name)])
            self.assertNotIn("MISSING title row %s at %08X" % (b.name, self.AT), rep)
            self.assertIn("MISSING title row %s at %08X" % (b.name, self.AT + 0x100), rep)
            self.assertIn("%s %08X" % (r.name.ljust(22), self.AT), rep)

    def test_profile_turns_the_batch_on(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "native.txt"
            p.write_text("nativelib on\nbatch nw4r1 on\n80040000 ps_mtx_concat\n")
            rows, on = nl.title_rows(str(p))
            self.assertEqual(on, frozenset({"nw4r1"}))
            self.assertEqual(rows, [(0x80040000, "ps_mtx_concat")])
        text = (WII.parents[1] / "configs/wii-epic-yarn/native.txt").read_text()
        self.assertRegex(text, r"(?m)^batch nw4r1 on$")  # on with the play line (kirbymac-parity 12-31)


class SplineRows(unittest.TestCase):
    """batch spline1 (kirbyyarnnative): bspline2_eval as defined, its shape and its parts' swapped for made-up code of
    the same lengths: the calls at the row's words, each basis function's small-data loads at the listed words"""
    AT, SAVE, REST, COLD = 0x80050000, 0x80058000, 0x80058100, 0x80058200
    BASIS = [0x80051000, 0x80052000, 0x80053000, 0x80054000]
    VEC = {"vec2_scale": 0x80055000, "vec2_add": 0x80055100, "vec2_copy": 0x80055200}
    UNPACK = 0x80056000
    Z, O = -0x7FCC, -0x7FD8
    UM, UA, UB = -0x7F70, -0x7EF4, -0x7EF0  # the unpacker's 2^52 double and two scales

    def setUp(self):
        self.row = r = nl.BY_NAME["bspline2_eval"]
        parts = [nl.PARTS["bspline_basis%d" % k] for k in range(4)] + [nl.PARTS[n] for n in self.VEC] + [nl.PARTS["bspline_unpack"]]
        self.saved = [(x, x.crc, getattr(x, "exact", None)) for x in [r] + parts]
        self.mem = Memory((self.SAVE, [stw(k, 11, -4 * (32 - k)) for k in range(25, 32)] + [BLR]),
                          (self.REST, [lwz(k, 11, -4 * (32 - k)) for k in range(25, 32)] + [BLR]))
        self.basis = []
        for k in range(4):
            part = nl.PARTS["bspline_basis%d" % k]
            w = [0xFC000000 | (k << 21) | (i << 6) for i in range(part.words - 1)] + [BLR]  # made-up float forms
            for i in nl._BS_ZERO[k]:
                w[i] = lfs(1, 2, self.Z)
            for i in nl._BS_ONE[k]:
                w[i] = lfs(2, 2, self.O)
            part.crc = nl.shape(w, self.BASIS[k])[1]
            self.basis.append(w)
            self.mem.put(self.BASIS[k], w)
        for name, at in self.VEC.items():
            part = nl.PARTS[name]
            w = [0xC0030000 | i for i in range(part.words - 1)] + [BLR]
            part.crc, part.exact = nl.shape(w, at)[1], nl.raw_crc(w)
            self.mem.put(at, w)
        part = nl.PARTS["bspline_unpack"]  # made-up words with the five small-data loads where the row's params look
        w = [0xD0040000 | i for i in range(part.words - 1)] + [BLR]
        for i, d in ((6, self.UM), (8, self.UA), (12, self.UB), (14, self.O), (19, self.Z)):
            w[i] = lfs(3, 2, d)
        part.crc, part.exact = nl.shape(w, self.UNPACK)[1], nl.raw_crc(w)
        self.unpack = w
        self.mem.put(self.UNPACK, w)
        w = [ADD] * (r.words - 1) + [BLR]
        for i, name in r.calls.items():
            to = self.BASIS[int(name[-1])] if name.startswith("bspline_basis") else self.UNPACK if name == "bspline_unpack" else self.VEC[name]
            w[i] = bl(self.AT + 4 * i, to)
        w[6], w[97] = bl(self.AT + 24, self.SAVE), bl(self.AT + 4 * 97, self.REST)
        for i in r.cold:
            w[i] = bl(self.AT + 4 * i, self.COLD)  # the packer of an unfilled weights word: nobody checks it (nothing there)
        r.crc = nl.shape(w, self.AT)[1]
        self.words = w
        self.mem.put(self.AT, w)
        nl.configure(frozenset({"spline1"}), {})

    def tearDown(self):
        for x, crc, exact in self.saved:
            x.crc = crc
            if isinstance(x, nl.Part):
                x.exact = exact
        nl.configure(False, {})

    def place(self, mem=None):
        return nl.transform(text_of(self.AT, self.words), mem or self.mem)

    def test_row_and_batch(self):
        r = self.row
        self.assertEqual([x.name for x in nl.ROWS if x.batch == "spline1"], ["bspline2_eval"])
        self.assertEqual([x.name for x in nl.ROWS][-2:], ["bspline2_eval", "yarn_subdiv"])  # appended: the ids before them stay
        self.assertEqual(sorted(r.calls), [25, 30, 35, 40, 45, 60, 66, 72, 78, 82, 86, 90, 93])
        self.assertEqual(r.calls[25], "bspline_unpack")
        self.assertEqual(r.cold, (53,))
        self.assertGreaterEqual(r.words, nl.MIN_WORDS)
        self.assertNotIn("bspline2_eval", nl.configure(True, {}))  # off without its batch
        self.assertIn("bspline2_eval", nl.configure(True, {"WII_RECOMP_NATIVELIB_BATCH": "spline1"}))
        self.assertNotIn("bspline2_eval", nl.configure(frozenset({"spline1"}), {"WII_RECOMP_NATIVELIB_OFF": "bspline2_eval"}))
        for k in range(4):  # every basis function: 14 loads of 0.0, the 1.0 loads beside them, no word twice
            self.assertEqual(len(nl._BS_ZERO[k]), 14)
            self.assertFalse(set(nl._BS_ZERO[k]) & set(nl._BS_ONE[k]))
            self.assertLess(max(nl._BS_ZERO[k] + nl._BS_ONE[k]), nl.PARTS["bspline_basis%d" % k].words)
        self.assertEqual([len(x) for x in nl._BS_ONE], [1, 3, 3, 1])  # the level-0 values that are 1.0: C(3, k)
        text = (WII.parents[1] / "configs/wii-epic-yarn/native.txt").read_text()
        self.assertRegex(text, r"(?m)^batch spline1 on$")  # default on since the HW A/B (12-30)
        self.assertRegex(text, r"(?m)^80013E7C bspline2_eval")

    def test_placed_with_its_constants_and_the_check_word(self):
        new = self.place()
        self.assertIsNotNone(new)
        args = ", ".join(["%d, %d" % (self.Z, self.O)] * 4)
        self.assertIn("if (__builtin_expect(!nl_bspline2_eval(c, %s, k + 8), 0)) {\n        NL_FALLBACK(%d); s_%08X_game(c); return;"
                      % (args, nl.ROW_ID["bspline2_eval"], self.AT), new)
        self.assertIn("static const int32_t k[13] = {%s, %d, %d, %d, %d, %d};\n    if (__builtin_expect(wii_nl_bs_check, 0)) { nl_bspline2_checked(c, k, s_%08X_game); return; }"
                      % (args, self.UM, self.UA, self.UB, self.O, self.Z, self.AT), new)
        self.assertLess(new.index("wii_nl_state[%d]" % nl.ROW_ID["bspline2_eval"]), new.index("wii_nl_bs_check"))  # the row's word first

    def test_each_basis_function_passes_its_own_constants(self):
        # another displacement in one function: the body gets it (and hands every call back: its own guard)
        w = list(self.basis[2])
        for i in nl._BS_ONE[2]:
            w[i] = lfs(2, 2, self.O - 4)
        self.mem.put(self.BASIS[2], w)
        new = self.place()
        self.assertIn("nl_bspline2_eval(c, %d, %d, %d, %d, %d, %d, %d, %d, k + 8)" % (self.Z, self.O, self.Z, self.O, self.Z, self.O - 4, self.Z, self.O), new)
        self.assertIn("k[13] = {%d, %d, %d, %d, %d, %d, %d, %d, " % (self.Z, self.O, self.Z, self.O, self.Z, self.O - 4, self.Z, self.O), new)  # the check word's too

    def test_the_unpacker_passes_its_own_constants_and_must_be_the_part(self):
        w = list(self.unpack)
        w[8] = lfs(3, 2, self.UA - 8)  # another scale place: other words, so the exact part does not match
        mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
        mem.put(self.UNPACK, w)
        self.assertIsNone(self.place(mem))
        part = nl.PARTS["bspline_unpack"]
        part.exact = nl.raw_crc(w)  # that build's part: its place is passed
        new = self.place(mem)
        self.assertIn("%d, %d, %d, %d, %d};" % (self.UM, self.UA - 8, self.UB, self.O, self.Z), new)
        mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
        other = list(self.words)
        other[25] = bl(self.AT + 100, self.COLD)  # the unpacker's call to somewhere else
        mem.put(self.AT, other)
        self.assertIsNone(nl.transform(text_of(self.AT, other), mem))

    def test_loads_that_disagree_inside_a_function_are_not_placed(self):
        for k, lists in ((0, nl._BS_ZERO), (1, nl._BS_ONE), (3, nl._BS_ZERO)):
            w = list(self.basis[k])
            w[lists[k][-1]] = (w[lists[k][-1]] & 0xFFFF0000) | ((self.Z - 8) & 0xFFFF)  # one load from elsewhere: same shape, not the same constant
            mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
            mem.put(self.BASIS[k], w)
            self.assertTrue(nl.matches(self.row, mem, self.AT), k)
            self.assertIsNone(self.place(mem), k)

    def test_near_misses_stay(self):
        w = self.words
        for i in (0, 50, 101):  # the function's own words
            mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
            mem.put(self.AT + 4 * i, [w[i] ^ 0x800])
            self.assertIsNone(nl.transform(text_of(self.AT, w[:i] + [w[i] ^ 0x800] + w[i + 1:]), mem), i)
        for at in self.BASIS + list(self.VEC.values()):  # a callee's word: a register (the basis), any bit (the short ones)
            mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
            mem.put(at + 8, [self.mem.words[at + 8] ^ (1 << 21)])
            self.assertIsNone(self.place(mem), "%08X" % at)
        for i in (30, 45, 60, 93):  # a named call to somewhere else / a jump
            mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
            other = w[:i] + [bl(self.AT + 4 * i, self.COLD)] + w[i + 1:]
            mem.put(self.AT, other)
            self.assertIsNone(nl.transform(text_of(self.AT, other), mem), i)
        mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
        swapped = list(w)
        swapped[30], swapped[35] = bl(self.AT + 120, self.BASIS[1]), bl(self.AT + 140, self.BASIS[0])  # two basis calls swapped
        mem.put(self.AT, swapped)
        self.assertIsNone(nl.transform(text_of(self.AT, swapped), mem))
        self.assertIsNone(nl.transform(text_of(self.AT, w)))  # no reader: the callees cannot be checked
        mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
        mem.put(self.SAVE, [stw(26, 11, -24)])  # the unnamed call is not the register helper
        self.assertIsNone(self.place(mem))

    def test_off_with_the_batch_off(self):
        nl.configure(True, {})
        self.assertIsNone(self.place())


class SubdivRows(unittest.TestCase):
    """batch yarn2 (kirbyyarnfull): yarn_subdiv as defined, its shape swapped for made-up words with the row's loads,
    calls and addresses where its params look; bspline2_eval's made-up program (SplineRows) as the callee at word 110"""
    AT = 0x80060000
    EV_A, EV_B = 0x80061000, 0x80061100
    STAGE, TABLE = 0x808F4E38, 0x807E3E98
    Z, H = -0x7FCC, -0x7FA4

    def setUp(self):
        self.sp = SplineRows("test_row_and_batch")
        self.sp.setUp()
        self.row = r = nl.BY_NAME["yarn_subdiv"]
        self.saved_crc = r.crc
        self.words = self.make()
        r.crc = nl.shape(self.words, self.AT)[1]
        self.mem = Memory(*[(a, [x]) for a, x in self.sp.mem.words.items()])
        self.mem.put(self.AT, self.words)
        self.mem.put(self.EV_A, [ADD, BLR])
        self.mem.put(self.EV_B, [ADD, ADD, BLR])
        nl.configure(frozenset({"spline1", "yarn2"}), {})

    def make(self, stage=None, table=None, z=(None, None)):
        stage, table = stage or self.STAGE, table or self.TABLE
        w = [ADD] * 154 + [BLR]
        at = self.AT
        w[12], w[150] = bl(at + 48, self.sp.SAVE), bl(at + 600, self.sp.REST)
        w[104], w[110], w[116] = bl(at + 416, self.EV_A), bl(at + 440, self.sp.AT), bl(at + 464, self.EV_B)
        w[128], w[137] = bl(at + 512, at), bl(at + 548, at)
        w[68], w[96] = lfs(0, 2, z[0] or self.Z), lfs(0, 2, z[1] or self.Z)
        w[72] = lfs(1, 2, self.H)
        hi = lambda v: ((v >> 16) + ((v >> 15) & 1)) & 0xFFFF
        w[40], w[42] = lis(4, hi(stage)), addi(4, 4, stage & 0xFFFF)
        w[59], w[62] = lis(5, hi(table)), addi(5, 5, table & 0xFFFF)
        return w

    def tearDown(self):
        self.row.crc = self.saved_crc
        self.sp.tearDown()

    def place(self, words=None, mem=None):
        return nl.transform(text_of(self.AT, words or self.words), mem or self.mem)

    def test_row_and_batch(self):
        r = self.row
        self.assertEqual([x.name for x in nl.ROWS if x.batch == "yarn2"], ["yarn_subdiv"])
        self.assertEqual(nl.ROWS[-1].name, "yarn_subdiv")  # appended: the ids before it stay
        self.assertEqual((r.words, r.crc if r is not self.row else self.saved_crc), (155, 0xD36E4BBB))
        self.assertEqual(r.calls, {110: "bspline2_eval"})
        self.assertEqual(nl.callee_words(r), {104, 110, 116, 128, 137})
        self.assertNotIn("yarn_subdiv", nl.configure(True, {}))
        self.assertNotIn("yarn_subdiv", nl.configure(frozenset({"spline1"}), {}))
        self.assertIn("yarn_subdiv", nl.configure(True, {"WII_RECOMP_NATIVELIB_BATCH": "yarn2"}))
        text = (WII.parents[1] / "configs/wii-epic-yarn/native.txt").read_text()
        self.assertRegex(text, r"(?m)^batch yarn2 off$")  # default off until the HW A/B
        self.assertRegex(text, r"(?m)^80016898 yarn_subdiv")

    def test_placed_with_its_params(self):
        new = self.place()
        self.assertIsNotNone(new)
        bs = nl.ROW_ID["bspline2_eval"]
        self.assertIn("static const NlSdK k = {%d, %d, 0x%08Xu, 0x%08Xu, 0x%08Xu, 1 ? %d : -1, bs," % (self.Z, self.H, self.AT, self.STAGE, self.TABLE, bs), new)
        # the callees by the names the later rename turns into the translation's (s_X); the recursion: the row itself
        self.assertIn("f_%08X, f_%08X, f_%08X, f_%08X};" % (self.EV_A, self.sp.AT, self.EV_B, self.AT), new)
        sp = self.sp
        self.assertIn("bs[13] = {%s, %d, %d, %d, %d, %d};" % (", ".join(["%d, %d" % (sp.Z, sp.O)] * 4), sp.UM, sp.UA, sp.UB, sp.O, sp.Z), re.sub(r",\s+", ", ", new))
        self.assertIn("if (__builtin_expect(wii_nl_sd_check, 0)) { nl_yarn_subdiv_checked(c, &k, s_%08X_game); return; }" % self.AT, new)
        self.assertIn("NL_FALLBACK(%d); s_%08X_game(c); return;" % (nl.ROW_ID["yarn_subdiv"], self.AT), new)

    def test_spline_row_off_is_passed(self):
        nl.configure(frozenset({"yarn2"}), {})
        new = self.place()
        self.assertIsNotNone(new)  # the spline part must still be the shape; its body not placed: -1
        self.assertIn("0 ? %d : -1, bs," % nl.ROW_ID["bspline2_eval"], new)

    def test_disagreeing_params_are_not_placed(self):
        w = self.make(z=(None, self.Z - 4))  # the two 0.0 loads from two places
        r = self.row
        r.crc = nl.shape(w, self.AT)[1]
        mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
        mem.put(self.AT, w)
        self.assertIsNone(self.place(w, mem))
        w = list(self.words)
        w[137] = bl(self.AT + 548, self.EV_A)  # the second recursion to somewhere else
        mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
        mem.put(self.AT, w)
        self.assertIsNone(self.place(w, mem))

    def test_the_recursion_must_be_the_function_itself(self):
        w = list(self.words)
        w[128], w[137] = bl(self.AT + 512, self.EV_A), bl(self.AT + 548, self.EV_A)  # both calls elsewhere: they agree, still no row
        mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
        mem.put(self.AT, w)
        self.assertIsNone(self.place(w, mem))

    def test_callee_words_must_be_calls(self):
        for i in (104, 116, 128):
            w = list(self.words)
            w[i] = b(self.AT + 4 * i, self.EV_A) if i != 128 else b(self.AT + 512, self.AT)  # a jump, not a call
            mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
            mem.put(self.AT, w)
            self.assertIsNone(self.place(w, mem), i)

    def test_near_misses_stay(self):
        w = self.words
        for i in (0, 77, 154):
            other = w[:i] + [w[i] ^ 0x800] + w[i + 1:]
            mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
            mem.put(self.AT, other)
            self.assertIsNone(self.place(other, mem), i)
        mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
        mem.put(self.sp.BASIS[0] + 8, [self.mem.words[self.sp.BASIS[0] + 8] ^ (1 << 21)])  # the spline part's callee
        self.assertIsNone(self.place(mem=mem))
        mem = Memory(*[(a, [x]) for a, x in self.mem.words.items()])
        mem.put(self.sp.SAVE, [stw(26, 11, -24)])  # the register helper is not one
        self.assertIsNone(self.place(mem=mem))
        self.assertIsNone(nl.transform(text_of(self.AT, w)))  # no reader

    def test_off_with_the_batch_off(self):
        nl.configure(frozenset({"spline1"}), {})
        self.assertIsNone(self.place())

    def test_unnamed_call_rule_skips_callee_words_only(self):
        self.assertEqual(nl.unnamed_calls(self.row, self.words), [12, 150])




class PipeCapture(unittest.TestCase):
    """the check tool on a made-up function that packs a register and sends it: r3 into the state's word 0x10"""
    AT = 0x80010000
    WORDS = [lwz(4, 2, -80)] + [ADD] * 12 + [BLR]
    GAME = """void s_80010000(Cpu* __restrict c) {
    PPC_ENTER_FN(0x80010000u, s_80010000);
    uint32_t gx = ld32(c->r[2] - 80u), v = (ld32(gx + 0x10) & 0xFFFFFF00u) | (c->r[3] & 0xFFu);
    st32(gx + 0x10, v);
    st8(0xCC008000u, 0x61);
    st32(0xCC008000u, v);
    st16(gx + 2, 0);
%s
}""" % "\n".join("    /* %08X: %08X */" % (0x80010000 + 4 * k, w) for k, w in enumerate(WORDS))
    BODY = """    { NL_GX_FAKE
      const uint32_t v = nl_ins(nl_rd32(B, gx + 0x10), c->r[3], 0, 24, 31);
      nl_wr32(B, gx + 0x10, v);
      wii_pipe_put8(0x61);
      wii_pipe_put32(v);
      nl_wr16(B, gx + 2, 0); }
""".replace("NL_GX_FAKE", "uint8_t* const B = GUEST_BASE; uint32_t gx; "
            "if (!nl_gx_state(c, B, %(k_gx)s, &gx)) { NL_FALLBACK(%(id)s); %(game)s(c); return; }")

    def setUp(self):
        self.saved = list(nl.ROWS), dict(nl.BY_NAME), dict(nl.ROW_ID)
        self.row = nl.Row("gx_fake", len(self.WORDS), nl.shape(self.WORDS, self.AT)[1], params={"k_gx": ("state",)}, batch="gx1")
        nl.ROWS.append(self.row)
        nl.BY_NAME["gx_fake"], nl.ROW_ID["gx_fake"] = self.row, len(nl.ROWS) - 1

    def tearDown(self):
        nl.ROWS[:] = self.saved[0]
        nl.BY_NAME.clear(); nl.BY_NAME.update(self.saved[1])
        nl.ROW_ID.clear(); nl.ROW_ID.update(self.saved[2])

    def run_body(self, body):
        self.row.body = body
        return check.build_and_run({self.AT: self.GAME}, [("gx_fake", self.AT)], 400)

    def test_the_right_body_passes(self):
        rc, out = self.run_body(self.BODY)
        self.assertEqual(rc, 0, out)
        self.assertRegex(out, r"hardware stores compared [1-9]")

    def test_wrong_bodies_fail(self):
        for what, old, new in [
                ("dropped byte", "      wii_pipe_put8(0x61);\n", ""),
                ("byte order", "wii_pipe_put32(v);", "wii_pipe_put32(__builtin_bswap32(v));"),
                ("two halves", "wii_pipe_put32(v);", "wii_pipe_put16(v >> 16); wii_pipe_put16(v);"),
                ("extra write", "wii_pipe_put32(v);", "wii_pipe_put32(v); wii_pipe_put8(0);"),
                ("store after the pipe", "nl_wr32(B, gx + 0x10, v);\n      wii_pipe_put8(0x61);\n      wii_pipe_put32(v);",
                 "wii_pipe_put8(0x61);\n      wii_pipe_put32(v);\n      nl_wr32(B, gx + 0x10, v);"),
                ("missed flag", "nl_wr16(B, gx + 2, 0);", ""),
                ("mask", "0, 24, 31", "0, 25, 31")]:
            self.assertIn(old, self.BODY)
            rc, out = self.run_body(self.BODY.replace(old, new))
            self.assertEqual(rc, 1, "%s: %s" % (what, out))
            self.assertIn("FAIL gx_fake", out)


def text_of(start, words):
    lines = ["void f_%08X(Cpu* __restrict c) {\n" % start, "    PPC_ENTER_FN(0x%08Xu, f_%08X);\n" % (start, start)]
    lines += ["    c->r[3] = c->r[3]; /* %08X: %08X */\n" % (start + 4 * k, w) for k, w in enumerate(words)]
    return "".join(lines) + "}"


class Translation(unittest.TestCase):
    def setUp(self):
        self.saved = (list(nl.ROWS), dict(nl.BY_NAME), dict(nl.ROW_ID))
        self.start = 0x80010000
        self.words = body(self.start, r2_off=-7584)
        row = nl.Row("fake_row", len(self.words), nl.shape(self.words, self.start)[1], params={"k": ("sda", 2)}, cold=(3,),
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

    def run_c(self, runtime_dir, extra=()):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "t"
            subprocess.run(["clang", str(HERE / "c/test_wii_nativelib.c"), str(RUNTIME / "wii_nativelib.c"), *FLAGS, *extra,
                            f"-I{runtime_dir}", f"-I{RUNTIME}", "-lm", "-o", str(out)], check=True, capture_output=True, text=True)
            return subprocess.run([str(out)], capture_output=True, text=True, timeout=60)

    def test_words_guards_and_bodies(self):
        r = self.run_c(RUNTIME)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])
        self.assertIn("all passed", r.stdout)

    def test_the_other_builds(self):  # batch nw4r1: the scalar concat_v, the dirty state through the window
        for extra in (["-DNL_PS_SCALAR"], ["-DWII_RECOMP_PIPE_INLINE"], ["-DWII_RECOMP_PIPE_INLINE", "-DNL_PS_SCALAR"]):
            r = self.run_c(RUNTIME, extra)
            self.assertEqual(r.returncode, 0, "%s: %s" % (extra, r.stdout[-3000:] + r.stderr[-2000:]))
            self.assertIn("all passed", r.stdout)

    # batch nw4r1: each caught by test_nw4r (the build named: the fused concat; the window in an inline-pipe build)
    NW4R_MUTANTS = [
        ([], "l = (float)__builtin_fma((double)bm[4 + j], a1, l);", "l = (float)__builtin_fma((double)bm[4 + j], a2, l);"),
        ([], "o[4 * r + 2 + j] = (float)__builtin_fma(j ? u1 : u0, a3, q);", "o[4 * r + 2 + j] = (float)__builtin_fma(j ? u0 : u1, a3, q);"),
        ([], "q = (float)__builtin_fma((double)bm[10 + j], a2, q);", "q = __builtin_fma((double)bm[10 + j], a2, q);"),
        ([], "w = w & 0x7f800000u ? w : w & 0x80000000u;", ""),
        ([], "c->p[14] = o[5]; c->p[15] = o[7];", "c->p[14] = o[5]; c->p[15] = o[6];"),
        ([], "for (int i = 0; i < 12; i++) bad |= nl_f_bad(o[i]);", "for (int i = 0; i < 11; i++) bad |= nl_f_bad(o[i]);"),
        ([], "|| !nl_range_ok(b, 48) || !nl_range_ok(ab, 48) || !nl_range_ok(k_unit, 8)) return 0;\n    const uint8_t* const pa", "|| !nl_range_ok(b, 48) || !nl_range_ok(k_unit, 8)) return 0;\n    const uint8_t* const pa"),
        ([], "    if (!nl_gqr0_floats(c) || !nl_range_ok(a, 48) || !nl_range_ok(b, 48) || !nl_range_ok(ab, 48) || !nl_range_ok(k_unit, 8)) return 0;\n    const uint8_t* const pa", "    if (!nl_range_ok(a, 48) || !nl_range_ok(b, 48) || !nl_range_ok(ab, 48) || !nl_range_ok(k_unit, 8)) return 0;\n    const uint8_t* const pa"),
        (["-DWII_RECOMP_PIPE_INLINE"], "if ((uintptr_t)end - (uintptr_t)at < bound) return 0;", "if ((uintptr_t)end - (uintptr_t)at < 16) return 0;"),
        (["-DWII_RECOMP_PIPE_INLINE"], "memcpy(p->w, &s, 4); p->w += 4; }", "memcpy(p->w, &s, 4); p->w += 3; }"),
        (["-DWII_RECOMP_PIPE_INLINE"], "    if (p->w) { __atomic_store_n(&gx_pipe.lin_at, p->w, __ATOMIC_RELAXED); p->w = 0; }", "    p->w = 0;"),
        (["-DWII_RECOMP_PIPE_INLINE"], "    nl_pw_close(p);\n    return 1;\n}\nstatic inline int nl_gx_set_dirty_state(", "    return 1;\n}\nstatic inline int nl_gx_set_dirty_state("),
    ]

    def test_nw4r_mutants(self):
        import platform
        fused = platform.machine() in ("arm64", "aarch64")  # the fused concat is built on AArch64 (or __FP_FAST_FMA) hosts
        text = (RUNTIME / "swhd/wii_nativelib.h").read_text()
        for extra, old, new in self.NW4R_MUTANTS:
            if not fused and not extra:
                continue
            self.assertEqual(text.count(old), 1, old)
            with tempfile.TemporaryDirectory() as d:
                (Path(d) / "swhd").mkdir()
                (Path(d) / "swhd/wii_nativelib.h").write_text(text.replace(old, new, 1).replace(
                    '#include "swhd_ppc.h"', f'#include "{RUNTIME / "swhd/swhd_ppc.h"}"'))
                r = self.run_c(d, extra)
                self.assertNotEqual(r.returncode, 0, "mutant went unnoticed: %s" % old)

    def test_memory_rows_on_watched_pages(self):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "t"
            subprocess.run(["clang", str(HERE / "c/test_wii_nativelib_watch.c"), str(RUNTIME / "guest_memory.c"),
                            str(RUNTIME / "memory_watch.c"), *FLAGS, f"-I{RUNTIME}", "-lm", "-o", str(out)],
                           check=True, capture_output=True, text=True)
            r = subprocess.run([str(out)], capture_output=True, text=True, timeout=60)
            self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])

    def test_a_broken_body_fails(self):
        text = (RUNTIME / "swhd/wii_nativelib.h").read_text()
        for old, new in [("if (ei[k] >= elen || ci[k] >= clen[k] || li[k] >= llen[k]) return 0;",
                          "if (ci[k] >= clen[k] || li[k] >= llen[k]) return 0;"),
                         ("nl_stf(B, e + 4u * ei[2], f11);", "nl_stf(B, e + 4u * ei[0], f11);"),
                         ("if (i == 16) { c->f[2] = single_to_double(w0); c->p[2] = single_to_double(w1); }", ""),
                         ("v0 = to_single(f9_0 * f0_1 + f13_0);", "v0 = to_single(f9_0 * f0_0 + f13_0);"),
                         ("(bytes + 3) >> 2", "bytes >> 2"),
                         ("nl_ram_left(d) < n || ", ""),
                         ("if (i >= left) return -1;", ""),
                         ("n > 32 ? 16 : 0;  /* 33", "0;  /* 33"),
                         ("fresh * x[k]", "old * x[k]"),
                         ("wii_pipe_put8(8); wii_pipe_put8(reg);", "wii_pipe_put8(reg); wii_pipe_put8(8);"),
                         ("const double f2_0 = o, f2_1 = z;  /* ps_merge10", "const double f2_0 = z, f2_1 = o;  /* ps_merge10"),
                         ("!nl_range_ok(m, 48) || !nl_range_ok(NL_SDA(k_zero), 4)", "!nl_range_ok(NL_SDA(k_zero), 4)"),
                         ("NL_PS_ST1(f3_0, d + 8);", "NL_PS_ST(f3_0, f3_1, d + 8);"),
                         ("NL_PS_ST(-f5_0, -f8_1, d + 4);", "NL_PS_ST(f5_0, -f8_1, d + 4);"),
                         ("f8_1 = to_single(f3 + f8_1);", "f8_1 = to_single(f2 + f8_1);"),
                         ("NL_TS2(f2_0, f2_1, f2_0 * f3, f2_1 * f3);", "NL_TS2(f2_0, f2_1, f2_0 * y, f2_1 * y);"),
                         ("    if (f7_0 == f6_0) {  /* ps_cmpo0", "    if (0) {  /* ps_cmpo0"),
                         ("c->r[3] = 1;\n    c->f[1] = f1_0;", "c->r[3] = 0;\n    c->f[1] = f1_0;")]:
            self.assertIn(old, text)
            with tempfile.TemporaryDirectory() as d:
                (Path(d) / "swhd").mkdir()
                (Path(d) / "swhd/wii_nativelib.h").write_text(text.replace(old, new, 1).replace(
                    '#include "swhd_ppc.h"', f'#include "{RUNTIME / "swhd/swhd_ppc.h"}"'))
                r = self.run_c(d)
                self.assertNotEqual(r.returncode, 0, "mutant went unnoticed: %s" % old)


    # WII_RECOMP_AX_FX_FAST (kirbyaxframe): the reverb's single-precision loop; test_reverb_f32 must catch each
    REVERB_F32_MUTANTS = [
    ("NlV4 f8 = vg0 * ve0,", "NlV4 f8 = vg1 * ve0,"),
    ("nl_v_st(E[0] + e2, E[1] + e2, E[2] + e2, vx);", "nl_v_st(E[0] + e1, E[1] + e1, E[2] + e1, vx);"),
    ("                f10 = f10 + f8;", "                f10 = f10 + f7;"),
    ("            f7 = vf1 * f7;", "            f7 = vf4 * f7;"),
    ("for (int ch = 0; ch < 3; ch++) if (++lx[ch] >= llen[ch]) lx[ch] = 0;", "for (int ch = 0; ch < 3; ch++) if (++lx[ch] > llen[ch]) lx[ch] = 0;"),
    ("        const float f13 = t[0] + t[1];", "        const float f13 = t[0] + t[2];"),
    ("            if (snd) x = nl_rdp(S[ch] + 4u * s) + x;", ""),
    ("    if (bus) *r3 += BUF;", ""),
    ("        if (hi[i - 1] > lo[i]) return 0;", "        if (hi[i - 1] > lo[i] + 4) return 0;"),
    ("    NL_SPAN(zero_at, 4);", ""),
    ("#define NL_SPAN(a, bytes) (lo[n] = (a) & 0x3fffffffu,", "#define NL_SPAN(a, bytes) (lo[n] = (a),"),
    ("        if (snd) NL_SPAN(snd[ch], BUF);", ""),
    ("        if (bus) NL_SPAN(bus[ch], BUF);", ""),
    ("        NL_SPAN(in[ch], BUF);", ""),
    ("((u << 8) & 0xff0000u)", "((u << 8) & 0xff00u)"),
    ("L[2] + 4u * lx[2]);\n", "L[2] + 4u * lx[1]);\n"),
    ("const NlV4 vpd = plen ? nl_v_ld(P[0] + p0, P[1] + p0, P[2] + p0) : vx;", "const NlV4 vpd = plen ? nl_v_ld(P[0] + p0, P[1] + p0, P[2] + p0) : vzero;"),
    ("            vlp = f9;", ""),
    ("        lp[k] = f32_as_u32(vlp[k]);", "        lp[k] = f32_as_u32(vlp[0]);"),
    ("    *f2_0 = r2_0; *f2_1 = r2_1;", "    *f2_0 = r2_0;"),
    ("            r2_1 = (double)f2;\n            r2_0", "            r2_0"),
    ("if (plen) nl_v_st(P[0] + p0, P[1] + p0, P[2] + p0, vx);", ""),
    ("    if (wii_nl_ax_fx_fast && nl_reverb_frame_f32(", "    if (nl_reverb_frame_f32("),
    ("        nl_wrp(I[0] + 4u * s, (uint32_t)ppc_fctiwz((double)(f9 * og)));", "        nl_wrp(I[0] + 4u * s, (uint32_t)ppc_fctiwz((double)(f9 * og)) ^ (f9 < 0));"),
    ("    *f2_0 = r2_0; *f2_1 = r2_1;", "    *f2_0 = u64_as_f64(f64_as_u64(r2_0) ^ 1); *f2_1 = r2_1;"),
    ("for (int k = 0; k < 2; k++) if (++ax[k] >= alen[k]) ax[k] = 0;\n        for (int ch", "for (int k = 0; k < 2; k++) if (++ax[k] > alen[k]) ax[k] = 0;\n        for (int ch"),
    ]

    def test_reverb_f32_mutants(self):
        text = (RUNTIME / "swhd/wii_nativelib.h").read_text()
        for old, new in self.REVERB_F32_MUTANTS:
            self.assertEqual(text.count(old), 1, old)
            with tempfile.TemporaryDirectory() as d:
                (Path(d) / "swhd").mkdir()
                (Path(d) / "swhd/wii_nativelib.h").write_text(text.replace(old, new, 1).replace(
                    '#include "swhd_ppc.h"', f'#include "{RUNTIME / "swhd/swhd_ppc.h"}"'))
                r = self.run_c(d)
                self.assertNotEqual(r.returncode, 0, "mutant went unnoticed: %s" % old)

    # batch spline1 (kirbyyarnnative): bspline2_eval's body, its guards and the check word; test_spline must catch each
    # (the exactness against a game's translated code, dead frame and all: check_wii_nativelib.py's SPLINE_MUTANTS)
    SPLINE_MUTANTS = [
        ("return (float)(-((double)den * (double)sq - (double)two));", "return e;"),
        ("return (float)((double)num * (double)recip + (double)acc);", "return num * recip + acc;"),
        ("if (value == 0.0f || d == 0.0f) return acc;", "if (value == 0.0f || d == 0.0f) return 0.0f;"),
        ("l1 = tf - km1,", "l1 = tf - k0,"),
        ("r3 = k3 - tf;", "r3 = k2 - tf;"),
        ("q2m1 = nl_bs_recip(k2 - km1)", "q2m1 = nl_bs_recip(k2 - k0)"),
        ("const float n2c = nl_bs_term(zero, n1b, l0, q20);", "const float n2c = nl_bs_term(zero, n1b, l0, q10);"),
        ("    w0 = nl_bs_term(zero, n2a, r1, q1m2);", "    w0 = nl_bs_term(zero, n2a, r2d, q1m2);"),
        # a filled weights word
        ("const uint32_t ia = word >> 22,", "const uint32_t ia = word >> 21,"),
        ("ib = (word >> 11) & 0x7ffu,", "ib = (word >> 10) & 0x7ffu,"),
        ("ic = word & 0x7ffu;", "ic = word & 0x3ffu;"),
        ("w1 = kb * (float)ib;", "w1 = ka * (float)ib;"),
        ("w0 = ka * (float)ia;", "w0 = kb * (float)ia;"),
        ("const float sum = w2 + (w0 + w1);", "const float sum = (w2 + w0) + w1;"),
        ("        w3 = one - sum;", "        w3 = sum - one;"),
        ("        if (w3 < zero) w3 = zero;\n", ""),
        ("        if (word == 0xFFFFFFFFu) return 0; ", "        "),
        ("if (nl_rd32(B, km) != 0x43300000u || nl_rd32(B, km + 4) != 0) return 0;", "if (nl_rd32(B, km) != 0x43300000u) return 0;"),
        ("if (nl_rd32(B, km) != 0x43300000u || nl_rd32(B, km + 4) != 0) return 0;", "if (nl_rd32(B, km + 4) != 0) return 0;"),
        ("        if (u[3] != o0 || u[4] != z0) return 0;", "        if (u[4] != z0) return 0;"),
        ("        if (u[3] != o0 || u[4] != z0) return 0;", "        if (u[3] != o0) return 0;"),
        ("if (!nl_range_ok(lo, 0xA8) || !nl_range_ok(wp, 4) || ", "if (!nl_range_ok(lo, 0xA8) || "),
        ("if (!nl_apart(lo, 0xA8, wp, 4) || ", "if (!nl_apart(fr, 0x88, wp, 4) || "),
        ("if (!nl_apart(lo, 0xA8, wp, 4) || ", "if (!nl_apart(lo, 0xA4, wp, 4) || "),
        ("!nl_apart(lo, 0xA8, km, 8) || ", "!nl_apart(lo, 0xA8, km, 4) || "),
        ("!nl_apart(lo, 0xA8, kaa, 4) || ", ""),
        (" || !nl_apart(lo, 0xA8, kba, 4)) return 0;", ") return 0;"),
        ("if (!nl_apart(lo, 0x20, curve + 4, 8) || ", "if ("),
        ("!nl_apart(lo, 0x20, out, 8) || ", ""),
        ("!nl_apart(lo, 0x20, NL_BS_SDA(z0), 4) ||\n            !nl_apart(lo, 0x20, NL_BS_SDA(o0), 4)) return 0;", "!nl_apart(lo, 0x20, NL_BS_SDA(o0), 4)) return 0;"),
        (" ||\n            !nl_apart(lo, 0x20, NL_BS_SDA(o0), 4)) return 0;", ") return 0;"),
        ("    if (wp && !nl_apart(fr - 0x20u, 0x20, cp, 68)) return 0;\n", ""),
        ("    if (wp && !nl_apart(fr - 0x20u, 0x20, cp, 68)) return 0;\n", "    if (wp && !nl_apart(fr - 0x20u, 0x20, cp, 64)) return 0;\n"),
        ("        nl_bs_st(pf - 0x20, fr);\n", ""),
        ("nl_bs_st(pf - 0x14, ia);", "nl_bs_st(pf - 0x14, ib);"),
        ("nl_bs_st(pf - 0x08, 0x43300000u); nl_bs_st(pf - 0x04, ic);", "nl_bs_st(pf - 0x04, ic);"),
        ("const float s3x = s2x + a3x,", "const float s3x = s1x + (a2x + a3x),"),
        ("nl_bs_ld(pc + 64) * w3;", "nl_bs_ld(pc + 68) * w3;"),
        ("(span - 3u) * 20u;", "(span - 3u) * 16u;"),
        ("((span - 2u) << 2);", "((span - 1u) << 2);"),
        ("f64_as_u64((double)tf) != f64_as_u64(t) || ", ""),
        ("span - 3u > 0x00FFFFFFu || ", ""),
        ("span - 3u > 0x00FFFFFFu || ", "span - 3u > 0x00FFFFFEu || "),
        (" || !nl_gqr0_floats(c)) return 0;", ") return 0;"),
        ("if (!nl_range_ok(fr, 0x88) || ", "if ("),
        ("!nl_range_ok(curve + 4, 8) || ", ""),
        ("!nl_range_ok(out, 8) || ", ""),
        ("!nl_range_ok(NL_BS_SDA(z0), 4) ||\n        !nl_range_ok(NL_BS_SDA(o0), 4)) return 0;", "0) return 0;"),
        ("if (!nl_range_ok(cp, 68) || ", "if ("),
        ("!nl_range_ok(kn, 24) || ", ""),
        ("if (!nl_apart(fr, 0x88, curve + 4, 8) || ", "if ("),
        ("if (!nl_apart(fr, 0x88, curve + 4, 8) || ", "if (!nl_apart(fr, 0x88, curve + 8, 4) || "),
        ("!nl_apart(fr, 0x88, out, 8) || ", "!nl_apart(fr, 0x84, out, 8) || "),
        ("!nl_apart(fr, 0x88, out, 8) || ", "!nl_apart(fr + 4, 0x84, out, 8) || "),
        ("!nl_apart(fr, 0x88, cp, 68)", "!nl_apart(fr, 0x88, cp, 64)"),
        ("!nl_apart(fr, 0x88, cp, 68)", "!nl_apart(fr, 0x88, cp + 4, 64)"),
        ("!nl_apart(fr, 0x88, kn, 24)", "!nl_apart(fr, 0x88, kn + 4, 20)"),
        ("!nl_apart(fr, 0x88, kn, 24)", "!nl_apart(fr, 0x88, kn, 20)"),
        ("!nl_apart(fr, 0x88, NL_BS_SDA(z0), 4) ||", "0 ||"),
        (" ||\n        !nl_apart(fr, 0x88, NL_BS_SDA(o0), 4)) return 0;", ") return 0;"),
        ("nl_rd32(B, NL_BS_SDA(z0)) != 0 || ", ""),
        (" || nl_rd32(B, NL_BS_SDA(o0)) != 0x3F800000u) return 0;", ") return 0;"),
        ("if (z0 != z1 || z0 != z2 || z0 != z3 || o0 != o1 || o0 != o2 || o0 != o3 || z0 == o0) return 0;", "if (z0 != z1 || z0 != z2 || z0 != z3 || o0 != o1 || o0 != o2 || z0 == o0) return 0;"),
        ("if (z0 != z1 || z0 != z2 || z0 != z3 || o0", "if (z0 != z2 || z0 != z3 || o0"),
        ("if (z0 != z1 || z0 != z2 || z0 != z3 || o0", "if (z0 != z1 || z0 != z3 || o0"),
        ("if (z0 != z1 || z0 != z2 || z0 != z3 || o0", "if (z0 != z1 || z0 != z2 || o0"),
        ("|| o0 != o1 || o0 != o2 || o0 != o3 || z0 == o0) return 0;", "|| o0 != o2 || o0 != o3 || z0 == o0) return 0;"),
        ("|| o0 != o1 || o0 != o2 || o0 != o3 || z0 == o0) return 0;", "|| o0 != o1 || o0 != o3 || z0 == o0) return 0;"),
        # (z0 == o0 dropped is no mutant: one place cannot hold both 0.0 and 1.0, the constants' own check refuses)
        ("    if (!nl_bs_nearest()) return 0;\n", ""),
        ("const int took = nl_bspline2_eval(c, k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], k + 8);\n        tr = nl_bs_ticks() - at;\n        if (!took) { game(c);", "const int took = nl_bspline2_eval(c, k[0], k[1], k[0], k[1], k[0], k[1], k[0], k[1], k + 8);\n        tr = nl_bs_ticks() - at;\n        if (!took) { game(c);"),
        ("if (__builtin_expect(nl_bs_bad(s3x) | nl_bs_bad(s3y), 0)) return 0;", "if (__builtin_expect(nl_bs_bad(s3x), 0)) return 0;"),
        ("    NL_BSPLINE_HIT();\n", ""),
        ("nl_bs_st(pf + 0x84, c->lr);", "nl_bs_st(pf + 0x80, c->lr);"),
        ("nl_bs_st(pf + 0x78, double_to_single_flushed(c->f[31]));", "nl_bs_st(pf + 0x78, double_to_single(c->f[31]));"),
        ("nl_bs_stf(pf + 0x14, w0); nl_bs_stf(pf + 0x10, w1);", "nl_bs_stf(pf + 0x10, w0); nl_bs_stf(pf + 0x14, w1);"),
        ("nl_bs_stf(pf + 0x40, s2x);", "nl_bs_stf(pf + 0x40, s1x);"),
        ("c->r[3] = out; c->r[4] = fr + 0x48u;", "c->r[3] = out; c->r[4] = fr + 0x40u;"),
        ("c->f[1] = x; c->p[1] = x; c->f[2] = x; c->p[2] = x;", "c->f[1] = x; c->p[1] = x; c->f[2] = x;"),
        ("c->p[31] = single_to_double(f31b);", ""),
        ("c->r[11] = fr + 0x70u;", "c->r[11] = fr + 0x74u;"),
        # the check word
        ("    if (c->preempt || !nl_range_ok(fr, 0xA8) || !nl_range_ok(out, 8)) { game(c);", "    if (!nl_range_ok(fr, 0xA8) || !nl_range_ok(out, 8)) { game(c);"),
        ("        nl_bs_put(c, &after); memcpy(pf, f1, 0xA8); memcpy(po, o1, 8);", "        memcpy(pf, f1, 0xA8); memcpy(po, o1, 8);"),
        ("        nl_bs_put(c, &after); memcpy(pf, f1, 0xA8); memcpy(po, o1, 8);", "        nl_bs_put(c, &after); memcpy(pf, f1, 0xA8);"),
        ("        nl_bs_put(c, &in); memcpy(po, o0, 8); memcpy(pf, f0, 0xA8);\n        at = nl_bs_ticks();\n        game(c);", "        memcpy(po, o0, 8); memcpy(pf, f0, 0xA8);\n        at = nl_bs_ticks();\n        game(c);"),
        ("    memcpy(s->mem, pf, 0xA8); memcpy(s->mem + 0xA8, po, 8);", "    memcpy(s->mem, pf, 0xA8);"),
        ("    memcpy(s->mem, pf, 0xA8); memcpy(s->mem + 0xA8, po, 8);", "    memcpy(s->mem, pf + 0x30, 0x78); memcpy(s->mem + 0xA8, po, 8);"),
        ("    memcpy(s->mem, pf, 0xA8); memcpy(s->mem + 0xA8, po, 8);", "    memcpy(s->mem, pf + 0x20, 0x88); memcpy(s->mem + 0xA8, po, 8);"),
        ("s->f[0] = c->f[1]; s->p[0] = c->p[1]; s->f[1] = c->f[2]; s->p[1] = c->p[2];", "s->f[0] = c->f[1]; s->p[0] = c->p[1]; s->f[1] = c->f[2];"),
        ("for (int i = 0; i < 19; i++) s->r[4 + i] = c->r[13 + i];", "for (int i = 0; i < 18; i++) s->r[4 + i] = c->r[13 + i];"),
        ("wii_nl_bs_note(regs ? 1 : bytes ? 2 : 0, tg, tr, span, t);", "wii_nl_bs_note(0, tg, tr, span, t);"),
        ("    if (wp && !filled) { game(c); wii_nl_bs_note(3, 0, 0, span, t); return; }\n", ""),
        ("static inline int nl_bs_polled(unsigned long before) { return swhd_polls != before; }", "static inline int nl_bs_polled(unsigned long before) { (void)before; return 0; }"),
    ]

    def test_spline_mutants(self):
        import platform
        if platform.machine() not in ("arm64", "aarch64"):
            self.skipTest("bspline2_eval's body is built on AArch64 hosts")
        text = (RUNTIME / "swhd/wii_nativelib.h").read_text()
        at = text.index("batch spline1 (kirbyyarnnative)")
        for old, new in self.SPLINE_MUTANTS:
            self.assertEqual(text.count(old, at), 1, old)
            with tempfile.TemporaryDirectory() as d:
                (Path(d) / "swhd").mkdir()
                (Path(d) / "swhd/wii_nativelib.h").write_text((text[:at] + text[at:].replace(old, new, 1)).replace(
                    '#include "swhd_ppc.h"', f'#include "{RUNTIME / "swhd/swhd_ppc.h"}"'))
                r = self.run_c(d)
                self.assertNotEqual(r.returncode, 0, "mutant went unnoticed: %s" % old)

    # batch yarn2 (kirbyyarnfull): yarn_subdiv's body, its guards and the check word; test_subdiv must catch each
    SUBDIV_MUTANTS = [
        ("    nl_bs_st(pf, sp0);\n", ""),
        ("nl_bs_st(pf + 0x74, lr);", "nl_bs_st(pf + 0x70, lr);"),
        ("nl_bs_st(pf + 0x3C + 0x10 * i, double_to_single_flushed(in->f[i][1]));", "nl_bs_st(pf + 0x3C + 0x10 * i, double_to_single_flushed(in->f[i][0]));"),
        ("nl_bs_st(pf + 0x38 + 0x10 * i, double_to_single_flushed(in->f[i][0]));", "nl_bs_st(pf + 0x38 + 0x10 * i, f32_as_u32((float)in->f[i][0]));"),
        ("for (int i = 0; i < 5; i++) nl_bs_st(pf + 0x1C + 4 * i, in->r[i]);", "for (int i = 0; i < 5; i++) nl_bs_st(pf + 0x1C + 4 * i, s->c->r[27 + i]);"),
        ("if (tA == tB) { out[0] = obj; out[1] = A; return; }", "if (tA == tB) { out[0] = obj; out[1] = Bp; return; }"),
        ("double f4 = to_single(ay - by);", "double f4 = to_single(by - ay);"),
        ("nl_bs_st(pf + 0x0C, f32_as_u32((float)f4));\n    f4 = to_single(f4 * f4);\n    nl_bs_st(pf + 0x08, f32_as_u32((float)f5));", "f4 = to_single(f4 * f4);\n    nl_bs_st(pf + 0x0C, f32_as_u32((float)f4));\n    nl_bs_st(pf + 0x08, f32_as_u32((float)f5));"),
        ("f4 = to_single(f5 * f5 + f4);", "f4 = to_single(f5 * f5);"),
        ("if (!(f4 < tol || f4 == tol)) {", "if (!(f4 < tol)) {"),
        ("if (d < 10) goto split;", "if (d < 9) goto split;"),
        ("if (!(e0 < (int32_t)n)) { out[0] = obj; out[1] = n; return; }", "if (!(e0 <= (int32_t)n)) { out[0] = obj; out[1] = n; return; }"),
        ("nl_wr32(B, obj + 0xE4, tv + e4 - 1u);", "nl_wr32(B, obj + 0xE4, tv + e4);"),
        ("r5 = r7 ? r7 + ((r5 + (uint32_t)po[0x11] * (s->span - 3u)) << 2) : 0;", "r5 = r7 ? r7 + ((r5 + (uint32_t)po[0x11] * (s->span - 2u)) << 2) : 0;"),
        ("nl_wr32(B, obj + 0xE4, nl_rd32(B, obj + 0xE4) + 1u);\n    }", "}"),
        ("const uint32_t flags = (((uint32_t)po[0x14] << 8) | po[0x15]) & 2u;", "const uint32_t flags = po[0x15] & 1u;"),
        ("c->r[6] = sp + 0x10u;", "c->r[6] = sp + 0x18u;"),
        ("c->f[1] = mid; c->p[1] = kh;", "c->f[1] = sum; c->p[1] = kh;"),
        ("            c->f[2] = w;\n", ""),
        ("c->lr = k->self + NL_SD_LR_A;", "c->lr = k->self + NL_SD_LR_S;"),
        ("if (z == w) {", "if (z != w) {"),
        ("me.f[3][0] = me.f[3][1] = mid;", "me.f[3][0] = mid;"),
        ("nl_wr32(B, obj + 0xE0, e0 + 1u);", "nl_wr32(B, obj + 0xE0, e0);"),
        ("nl_sd_call(s, sp, k->self + NL_SD_LR_2, sp + 0x10u, Bp, mid, tB, w, &me, o, depth + 1, e0 + 1u);", "nl_sd_call(s, sp, k->self + NL_SD_LR_2, sp + 0x10u, Bp, mid, tB, w, &me, o, depth + 1, e0 + 1u);\n    nl_sd_call(s, sp, k->self + NL_SD_LR_2, sp + 0x10u, Bp, mid, tB, w, &me, o, depth + 1, e0 + 1u);"),
        ("nl_sd_call(s, sp, k->self + NL_SD_LR_1, A, sp + 0x10u, tA, mid, w, &me, o, depth + 1, e0 + 1u);", "nl_sd_call(s, sp, k->self + NL_SD_LR_1, A, sp + 0x10u, tA, mid, 0.0, &me, o, depth + 1, e0 + 1u);"),
        ("out[0] = e0b; out[1] = o[1];", "out[0] = e0b - 1u; out[1] = o[1];"),
        ("if (depth < NL_SD_DEPTH) {", "if (1) {"),
        ("    if (!nl_gqr0_floats(c)) return 0;\n", ""),
        ("if (!(__builtin_fabs(tA) <= 0x1p126) || !(__builtin_fabs(tB) <= 0x1p126)) return 0;", "if (!(__builtin_fabs(tA) <= 0x1p126) || !(__builtin_fabs(tB) <= 0x1p127)) return 0;"),
        ("if (nl_rd32(B, kh) != 0x3F000000u) return 0;", ""),
        ("!nl_range_ok(at, 16) || ", ""),
        ("!nl_range_ok(Bp, 8) || ", ""),
        ("!nl_range_ok(sp0 - NL_SD_DEPTH * NL_SD_FRAME, NL_SD_DEPTH * NL_SD_FRAME + 8u) || ", "!nl_range_ok(sp0 - NL_SD_FRAME, NL_SD_FRAME + 8u) || "),
        ("    NL_SUBDIV_HIT();\n    nl_sd_node", "    nl_sd_node"),
        ("c->p[28 + i] = ppc_lfs_value(__builtin_bswap32(lo));", "c->p[28 + i] = c->f[28 + i];"),
        ("{ uint32_t v; memcpy(&v, pf + 0x74, 4); c->lr = __builtin_bswap32(v); }", ""),
        ("c->r[1] = sp0; c->r[3] = out[0]; c->r[4] = out[1];", "c->r[1] = sp0; c->r[3] = out[0];"),
        # the check word
        ("        nl_sd_all_put(c, &after); nl_sd_copy_in(&m, ga);", "        nl_sd_copy_in(&m, ga);"),
        ("    if (swhd_polls != polls) { wii_nl_sd_note(5, 0, 0); return; }  /* (a poll in the second run", "    if (0) { wii_nl_sd_note(5, 0, 0); return; }  /* (a poll in the second run"),
        ("    int plain = !c->preempt && nl_range_ok", "    int plain = nl_range_ok"),
        ("wii_nl_sd_note(regs ? 1 : mem ? 2 : 0, tg, tr);", "wii_nl_sd_note(regs ? 1 : 0, tg, tr);"),
        ("for (int i = 14; i < 32; i++) { s->f[i - 14] = c->f[i]; s->p[i - 14] = c->p[i]; }", "for (int i = 14; i < 32; i++) { s->f[i - 14] = c->f[i]; }"),
        ("for (int i = 13; i < 32; i++) s->r[i - 9] = c->r[i];", "for (int i = 13; i < 31; i++) s->r[i - 9] = c->r[i];"),
    ]

    def test_subdiv_mutants(self):
        import platform
        if platform.machine() not in ("arm64", "aarch64"):
            self.skipTest("yarn_subdiv's body is built on AArch64 hosts")
        text = (RUNTIME / "swhd/wii_nativelib.h").read_text()
        at = text.index("batch yarn2 (kirbyyarnfull)")
        for old, new in self.SUBDIV_MUTANTS:
            self.assertEqual(text.count(old, at), 1, old)
            with tempfile.TemporaryDirectory() as d:
                (Path(d) / "swhd").mkdir()
                (Path(d) / "swhd/wii_nativelib.h").write_text((text[:at] + text[at:].replace(old, new, 1)).replace(
                    '#include "swhd_ppc.h"', f'#include "{RUNTIME / "swhd/swhd_ppc.h"}"'))
                r = self.run_c(d)
                self.assertNotEqual(r.returncode, 0, "mutant went unnoticed: %s" % old)

if __name__ == "__main__":
    unittest.main()

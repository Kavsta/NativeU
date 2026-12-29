# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""WII_CPU_MODEL=yoshi (recomp/translate/yoshicpu.py, runtime/swhd/yoshi_mem.h, guest_memory.c's yoshi checks).

- The rules: which accesses keep the hardware test (taint through copies, constants, stack slots, call arguments;
  hardware-pointer globals from the data and from stores; the list file), on synthetic words.
- Whole programs assembled here, translated by emit.py and by SWHD's translator with the model, run state by state
  against each other (test/c/swhd_differential.c): pipe stores through a tainted base, a hardware pointer passed as
  an argument, one through memory with its function listed, the ordinary programs of test_recomp_swhd.py; a hardware
  access the rules miss faults (the window's hardware block is closed) instead of reading memory.
- Mutants: taint dropped across a copy, the list ignored, the mask dropped: each fails.
- The host's check of the hardware block, and the Mac fault handler doing a missed access (verify) or crashing (strict).
Everything is synthetic: nothing comes from a disc.
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
WII = HERE.parent
RUNTIME = WII / "recomp/runtime"
TRANSLATE = WII / "recomp/translate"
sys.path.insert(0, str(TRANSLATE))
sys.path.insert(0, str(HERE))

import test_recomp_swhd as swhd_tests  # noqa: E402
import yoshicpu  # noqa: E402

SWHD = swhd_tests.SWHD
DATA_AT = 0x80190000  # the program's data section (a hardware address at its first word)
GLOBAL_AT = 0x80180000  # a global a function stores a hardware address to


def lis(d, imm):
    return 15 << 26 | d << 21 | imm & 0xFFFF


def ori(a, s, imm):
    return 24 << 26 | s << 21 | a << 16 | imm & 0xFFFF


def dform(op, s, a, d):
    return op << 26 | s << 21 | a << 16 | d & 0xFFFF


def mr(a, s):
    return 31 << 26 | s << 21 | a << 16 | s << 11 | 444 << 1


LWZ, STW, LFS, STFS = 32, 36, 48, 52


def yoshi_programs():
    """(name, builder): the model's own programs (hardware through registers the rules must see or the list)."""

    def pipe_stores(a):
        # the write-gather pipe through a lis base, and through a copy of it (the copy mutant drops this)
        a.word(lis(4, 0xCC01))
        a.word(dform(STW, 3, 4, -0x8000))      # stw r3, -0x8000(r4)
        a.word(mr(5, 4))                       # mr r5, r4
        a.word(dform(STW, 3, 5, -0x8000))      # stw r3, -0x8000(r5)
        a.word(dform(STFS, 1, 4, -0x8000))     # stfs f1, -0x8000(r4)
        a.word(60 << 26 | 1 << 21 | 5 << 16 | 0 << 15 | 0 << 12 | (-0x8000 & 0xFFF))  # psq_st f1, -0x8000(r5), 0, 0
        a.word(dform(LWZ, 6, 3, 0))            # lwz r6, 0(r3): memory, unchecked
        a.word(dform(STW, 6, 3, 8))            # stw r6, 8(r3)
        a.blr()

    def argument_pointer(a):
        # f passes a hardware address in r3 to g; g reads through it (g starts with r3 tainted)
        a.enter()
        a.word(lis(3, 0xCC00))
        a.word(ori(3, 3, 0x3000))
        a.branch("g", 1)
        a.leave()
        a.mark_end = a.at
        a.label("g")
        a.word(dform(LWZ, 4, 3, 0))            # lwz r4, 0(r3)
        a.word(dform(LWZ, 5, 3, 0x10))         # lwz r5, 0x10(r3)
        a.word(31 << 26 | 3 << 21 | 4 << 16 | 5 << 11 | 266 << 1)  # add r3, r4, r5
        a.blr()

    def stack_slot(a):
        # a hardware address spilled to the stack and loaded back
        a.word(lis(5, 0xCC00))
        a.word(ori(5, 5, 0x6000))
        a.word(dform(STW, 5, 1, -8))           # stw r5, -8(r1)
        a.word(dform(LWZ, 6, 1, -8))           # lwz r6, -8(r1)
        a.word(dform(LWZ, 7, 6, 4))            # lwz r7, 4(r6): hardware
        a.word(dform(STW, 7, 3, 0))            # stw r7, 0(r3): memory
        a.blr()

    def through_memory(a):
        # a hardware address stored to memory and loaded back through another register: no rule can see it
        a.word(lis(5, 0xCC00))
        a.word(ori(5, 5, 0x2000))
        a.word(dform(STW, 5, 3, 0))            # stw r5, 0(r3)
        a.word(dform(LWZ, 6, 3, 0))            # lwz r6, 0(r3)
        a.word(dform(LWZ, 7, 6, 4))            # lwz r7, 4(r6): hardware, unseen
        a.word(dform(STW, 7, 3, 16))
        a.blr()

    def stored_global(a):
        # f stores a hardware address to a global; g loads the global and reads through it (g all-checked)
        a.word(lis(5, 0xCC00))
        a.word(ori(5, 5, 0x5000))
        a.word(lis(6, GLOBAL_AT >> 16))
        a.word(dform(STW, 5, 6, GLOBAL_AT & 0xFFFF))  # stw r5, global
        a.word(dform(LWZ, 7, 6, GLOBAL_AT & 0xFFFF))  # lwz r7, global
        a.word(dform(LWZ, 8, 7, 0))            # lwz r8, 0(r7): hardware
        a.blr()
        a.mark_end = a.at
        a.label("g")
        a.word(lis(6, GLOBAL_AT >> 16))
        a.word(dform(LWZ, 7, 6, GLOBAL_AT & 0xFFFF))
        a.word(dform(LWZ, 8, 7, 0))
        a.word(dform(STW, 8, 3, 4))
        a.blr()

    def data_global(a):
        # the program's data holds a hardware address; a function loads it and reads through it (all-checked)
        a.word(lis(6, DATA_AT >> 16))
        a.word(dform(LWZ, 7, 6, DATA_AT & 0xFFFF))
        a.word(dform(LWZ, 8, 7, 4))
        a.word(dform(STW, 8, 3, 0))
        a.blr()

    def lr_reader(a):
        # f calls g, which returns LR's value (as OSSaveContext / setjmp shapes read it): its caller keeps the store
        a.enter()
        a.branch("g", 1)
        a.leave()
        a.mark_end = a.at
        a.label("g")
        a.word(0x7C6802A6)                     # mflr r3
        a.blr()

    return [("lr_reader", lr_reader), ("pipe_stores", pipe_stores), ("argument_pointer", argument_pointer), ("stack_slot", stack_slot),
            ("through_memory", through_memory), ("through_memory_listed", through_memory),
            ("stored_global", stored_global), ("data_global", data_global)]


NAMES = [n for n, _ in yoshi_programs()]
BASE = 0x80200000


def start_of(name):
    return BASE + NAMES.index(name) * 0x1000


def all_programs():
    return yoshi_programs() + [("swhd_" + n, b) for n, b in swhd_tests.programs()]


def build(folder):
    """A DOL with text (all programs) and data (DATA_AT: a hardware address), emit.py's part file, the starts."""
    from emit import emit_function, function_name, localize
    from test_recomp_differential import Assembler, FakeProgram, bodies_of
    words, bodies = {}, {}
    for index, (name, builder) in enumerate(all_programs()):
        start = BASE + index * 0x1000
        a = Assembler(start)
        builder(a)
        words.update(a.finish())
        bodies.update(bodies_of(a, start))
    lo, hi = min(words), max(words) + 4
    text = b"".join(struct.pack(">I", words.get(x, 0)) for x in range(lo, hi, 4))
    data = struct.pack(">4I", 0xCC003000, 0, 0, 0)
    header = bytearray(0x100)
    struct.pack_into(">I", header, 0, 0x100)
    struct.pack_into(">I", header, 72, lo)
    struct.pack_into(">I", header, 144, len(text))
    struct.pack_into(">I", header, 4 * 7, 0x100 + len(text))  # data section 0
    struct.pack_into(">I", header, 72 + 4 * 7, DATA_AT)
    struct.pack_into(">I", header, 144 + 4 * 7, len(data))
    struct.pack_into(">I", header, 0xE0, lo)
    dol = Path(folder) / "main.dol"
    dol.write_bytes(bytes(header) + text + data)
    program = FakeProgram(words)
    starts = set(bodies)
    generated = Path(folder) / "recomp/build-T/generated"
    generated.mkdir(parents=True)
    (Path(folder) / "recomp/runtime").symlink_to(RUNTIME)
    (generated / "functions.h").write_text(f'#include "{RUNTIME / "cpu.h"}"\n' + "".join(f"void {function_name(a)}(void);\n" for a in sorted(starts)))
    part = '#include "functions.h"\n' + "\n".join(localize(emit_function(program, a, bodies[a], starts)[0]) for a in sorted(starts)) + "\n"
    (generated / "part0000.c").write_text(part)
    emit_copy = Path(folder) / "emit"
    shutil.copytree(generated, emit_copy)
    return dol, generated, emit_copy, sorted(starts)


def translate(words, mutant_source=None):
    """Builds the programs and translates them with the model (and `words`). mutant_source: a changed yoshicpu.py."""
    folder = tempfile.mkdtemp()
    dol, generated, emit_copy, starts = build(folder)
    translate_dir = TRANSLATE
    if mutant_source is not None:
        translate_dir = Path(folder) / "translate"
        shutil.copytree(TRANSLATE, translate_dir, ignore=shutil.ignore_patterns("__pycache__"))
        (translate_dir / "yoshicpu.py").write_text(mutant_source)
    listed = Path(folder) / "hw_funcs.txt"
    listed.write_text("# test list\n%08X\n" % start_of("through_memory_listed"))
    env = {**os.environ, "WWHD_RECOMP_JOBS": "1", "WII_CPU_MODEL": "yoshi", "WII_YOSHI_HW_FUNCS": str(listed), **words}
    r = subprocess.run([sys.executable, str(translate_dir / "swhd_wii.py"), str(dol), str(generated), "--swhd", str(SWHD)],
                       capture_output=True, text=True, timeout=600, env=env)
    return folder, generated, emit_copy, starts, r


def function_text(generated, address):
    text = "".join(p.read_text() for p in sorted(generated.glob("swhd_code_*.c")))
    head = "void s_%08X(Cpu* __restrict c)" % address
    at = text.find(head)
    if at < 0:
        return ""
    end = text.find("\nvoid s_", at + 1)
    return text[at:end if end > 0 else len(text)]


Y_ACCESS = re.compile(r"\by(?:ld|st)(?:f?)(?:8|16|32|64)\(|\bypsq_(?:load|store)")
C_ACCESS = re.compile(r"(?<![a-z_])(?:ld|st)(?:f?)(?:8|16|32|64)\(|(?<![a-z_])psq_(?:load|store)")


class RulesTest(unittest.TestCase):
    """The model's rules on words, without the translator."""

    def model(self, functions, data=()):
        image = object.__new__(yoshicpu.Image)
        image.text = {}
        for start, words in functions.items():
            for k, w in enumerate(words):
                image.text[start + 4 * k] = w
        image.data_words = list(data)
        image.sda = {13: 0x80400000, 2: 0x80500000}
        return yoshicpu.Model(image, sorted(functions), listed=())

    def test_lis_base_and_copy(self):
        m = self.model({0x80001000: [lis(4, 0xCC01), mr(5, 4), dform(STW, 3, 5, -0x8000), dform(LWZ, 6, 3, 0), 0x4E800020]})
        self.assertTrue(m.checked(0x80001008))
        self.assertFalse(m.checked(0x8000100C))

    def test_ordinary_memory_is_unchecked(self):
        m = self.model({0x80001000: [dform(LWZ, 3, 3, 0), dform(STW, 3, 4, 8), 0x4E800020]})
        self.assertFalse(m.checked(0x80001000))
        self.assertFalse(m.checked(0x80001004))

    def test_absolute_zero_base_is_checked(self):
        m = self.model({0x80001000: [dform(LWZ, 3, 0, 0x100), 0x4E800020]})
        self.assertTrue(m.checked(0x80001000))

    def test_small_data_hardware_global(self):
        # stw of a hardware address to r13-relative global, another function loads it: all-checked
        f = [lis(5, 0xCD00), ori(5, 5, 0x6800), dform(STW, 5, 13, -0x7000), 0x4E800020]
        g = [dform(LWZ, 7, 13, -0x7000), dform(LWZ, 8, 3, 0), 0x4E800020]
        m = self.model({0x80001000: f, 0x80002000: g})
        self.assertIn(0x80002000, m.rules["stored"])
        self.assertTrue(m.checked(0x80002004))  # even the access through r3

    def test_data_global(self):
        g = [lis(6, 0x8030), dform(LWZ, 7, 6, 0x10), dform(LWZ, 8, 7, 0), 0x4E800020]
        m = self.model({0x80001000: g}, data=[(0x80300010, 0xCC00C000)])
        self.assertIn(0x80001000, m.rules["data"])
        self.assertTrue(m.checked(0x80001008))

    def test_argument_seeds_the_callee(self):
        disp = 0x1000 - 8
        f = [lis(3, 0xCC00), 0, 18 << 26 | disp | 1, 0x4E800020]
        f[1] = ori(3, 3, 0x3000)
        g = [dform(LWZ, 4, 3, 0), dform(LWZ, 5, 6, 0), 0x4E800020]
        m = self.model({0x80001000: f, 0x80002000: g})
        self.assertIn(0x80002000, m.rules["seeded"])
        self.assertTrue(m.checked(0x80002000))   # through r3 (passed tainted)
        self.assertFalse(m.checked(0x80002004))  # through r6 (not)

    def test_float_register_is_not_a_base(self):
        # lfs f3 doesn't taint r3
        m = self.model({0x80001000: [lis(4, 0xCC01), dform(LFS, 3, 4, -0x8000), dform(LWZ, 5, 3, 0), 0x4E800020]})
        self.assertTrue(m.checked(0x80001004))
        self.assertFalse(m.checked(0x80001008))

    def test_fallthrough_into_a_split(self):
        # lis r31 in f, which falls into g (a function start SWHD made): g's access through r31 stays checked
        f = [lis(31, 0xCC01), dform(LWZ, 3, 3, 0)]
        g = [dform(STW, 3, 31, -0x8000), 0x4E800020]
        m = self.model({0x80001000: f, 0x80001008: g})
        self.assertTrue(m.checked(0x80001008))

    def test_branch_into_another_function(self):
        disp = 0x1000 - 4
        f = [lis(30, 0xCC01), 18 << 26 | disp]  # b g
        g = [dform(STW, 3, 30, -0x8000), dform(STW, 3, 4, 0), 0x4E800020]
        m = self.model({0x80001000: f, 0x80002000: g})
        self.assertTrue(m.checked(0x80002000))
        self.assertFalse(m.checked(0x80002004))

    def test_returned_pointer(self):
        # g returns a hardware address in r3; f's access through r3 after the call stays checked
        disp = 0x1000
        f = [18 << 26 | disp | 1, dform(LWZ, 4, 3, 0), 0x4E800020]
        g = [lis(3, 0xCC00), ori(3, 3, 0x3000), 0x4E800020]
        m = self.model({0x80001000: f, 0x80002000: g})
        self.assertTrue(m.checked(0x80001004))

    def test_returned_argument(self):
        # g returns what it was given (mr r3, r3 -> or r3,r3,r3); f1 gives it a hardware address, f2 a plain one
        g = [0x7C631B78, 0x4E800020]
        f1 = [lis(3, 0xCC00), 18 << 26 | 0x1000 - 4 | 1, dform(LWZ, 4, 3, 0), 0x4E800020]
        f2 = [lis(3, 0x8030), 18 << 26 | 0x0F00 - 4 | 1, dform(LWZ, 4, 3, 0), 0x4E800020]
        m = self.model({0x80001000: f1, 0x80001100: f2, 0x80002000: g})
        self.assertTrue(m.checked(0x80001008))
        self.assertFalse(m.checked(0x80001108))

    def test_constant_kept_across_a_call(self):
        # lis r31, hi; bl h; stw rHW, lo(r31): the global is found though a call came between
        f = [lis(5, 0xCC00), lis(31, 0x8030), 18 << 26 | 0x1000 - 8 | 1, dform(STW, 5, 31, 0x40), 0x4E800020]
        g = [lis(6, 0x8030), dform(LWZ, 7, 6, 0x40), dform(LWZ, 8, 3, 0), 0x4E800020]
        m = self.model({0x80001000: f, 0x80002000: g, 0x80001ff0: [0x4E800020]})
        self.assertIn(0x80002000, m.rules["stored"])

    def test_count_register(self):
        m = self.model({0x80001000: [lis(4, 0xCC01), 0x7C8903A6, 0x7CA902A6, dform(STW, 3, 5, 0), 0x4E800020]})
        self.assertTrue(m.checked(0x8000100C))

    def test_list_names(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "l.txt"
            path.write_text("s_80001000\nsi_80002000_orig  # inlined\n80003000\n")
            self.assertEqual(yoshicpu.load_list(str(path)), {0x80001000, 0x80002000, 0x80003000})
            path.write_text("nonsense\n")
            with self.assertRaises(SystemExit):
                yoshicpu.load_list(str(path))

    def test_codegen2_words_dropped(self):
        os.environ["WII_SWHD_GQR_STATIC"] = "1"
        yoshicpu.drop_codegen2_words()
        self.assertNotIn("WII_SWHD_GQR_STATIC", os.environ)

    def test_transform_renames_one_line(self):
        m = self.model({0x80001000: [dform(LWZ, 3, 3, 0), lis(4, 0xCC01), dform(STW, 3, 4, -0x8000), 0x4E800020]})
        counts = {"checked": 0, "unchecked": 0, "checked_other": 0}
        text = ("    c->r[3] = ld32(c->r[3] + 0x00000000u); /* 80001000: 80630000 */\n"
                "    st32(c->r[4] + 0xFFFF8000u, c->r[3]); /* 80001008: 90648000 */\n"
                "    st32(c->r[9], 0);\n")
        out = yoshicpu.transform(text, m, counts)
        self.assertIn("yld32(c->r[3]", out)
        self.assertIn("    st32(c->r[4]", out)
        self.assertEqual(counts, {"checked": 1, "unchecked": 1, "checked_other": 1})


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class ProgramsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.t = translate({})

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.t[0], ignore_errors=True)

    def test_translated(self):
        r = self.t[4]
        self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-3000:])
        self.assertIn("yoshi: memory model on", r.stdout)
        self.assertIn("#define WII_CPU_MODEL_YOSHI 1", (self.t[1] / "swhd_funcs.h").read_text())
        glue = "".join(p.read_text() for p in self.t[1].glob("swhd_glue_*.c"))
        self.assertIn("wii_recomp_title_yoshi_mem", glue)

    def test_classification(self):
        g = self.t[1]
        pipe = function_text(g, start_of("pipe_stores"))
        self.assertEqual(len(Y_ACCESS.findall(pipe)), 2, pipe)  # lwz r6 / stw r6 only
        stored_g = function_text(g, self.second("stored_global"))
        self.assertEqual(len(Y_ACCESS.findall(stored_g)), 0, stored_g)
        self.assertEqual(len(Y_ACCESS.findall(function_text(g, start_of("data_global")))), 0)
        self.assertEqual(len(Y_ACCESS.findall(function_text(g, start_of("through_memory_listed")))), 0)
        self.assertGreater(len(Y_ACCESS.findall(function_text(g, start_of("through_memory")))), 0)
        callee = function_text(g, self.second("argument_pointer"))
        self.assertEqual(len(Y_ACCESS.findall(callee)), 0, callee)
        report = (g / "yoshi_report.txt").read_text()
        self.assertIn("list 1 (of 1 listed)", report)

    def second(self, name):
        return next(a for a in self.t[3] if start_of(name) < a < start_of(name) + 0x1000)

    def passing_cases(self):
        return [a for a in self.t[3] if not start_of("through_memory") <= a < start_of("through_memory") + 0x1000]

    def test_same_results_as_emit(self):
        with tempfile.TemporaryDirectory() as folder:
            r = swhd_tests.link_harness(folder, self.t[1], self.t[2], self.t[3], self.passing_cases())
            if r.returncode == 9:  # the driver's _exit(9): its timer fired between two runs (a loaded machine); once more
                r = swhd_tests.link_harness(folder, self.t[1], self.t[2], self.t[3], self.passing_cases())
            self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-2000:])
            compared = int(re.search(r"states compared (\d+)", r.stdout).group(1))
            self.assertGreater(compared, 30 * len(self.passing_cases()), r.stdout)

    def test_a_missed_hardware_access_faults(self):
        # through_memory isn't listed: its unchecked load reaches the closed hardware block and faults, never memory
        with tempfile.TemporaryDirectory() as folder:
            r = swhd_tests.link_harness(folder, self.t[1], self.t[2], self.t[3], [start_of("through_memory")])
            self.assertNotEqual(r.returncode, 0, r.stdout)
            self.assertIn("%08x state 0: emit.py's code ran, SWHD's escaped or faulted" % start_of("through_memory"), r.stdout)

    def test_mask_mutant(self):
        # yoshi_mem.h without the mask: 0x80... addresses leave the window
        with tempfile.TemporaryDirectory() as folder:
            r = swhd_tests.link_harness(folder, self.t[1], self.t[2], self.t[3], [start_of("pipe_stores")],
                                        extra=["-DYOSHI_MASK=0xffffffffu"])
            self.assertNotEqual(r.returncode, 0, "the mask mutant went unnoticed: " + r.stdout[-2000:])


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class MutantsTest(unittest.TestCase):
    def run_mutant(self, mutant, case):
        folder, generated, emit_copy, starts, r = translate({"WII_YOSHI_MUTANT": mutant})
        try:
            self.assertEqual(r.returncode, 0, r.stderr[-2000:])
            self.assertIn("MUTANT " + mutant, r.stdout)
            with tempfile.TemporaryDirectory() as f2:
                h = swhd_tests.link_harness(f2, generated, emit_copy, starts, [start_of(case)])
                self.assertNotEqual(h.returncode, 0, "mutant %s went unnoticed: %s" % (mutant, h.stdout[-2000:]))
        finally:
            shutil.rmtree(folder, ignore_errors=True)

    def test_copy_mutant(self):
        self.run_mutant("copy", "pipe_stores")

    def test_list_mutant(self):
        self.run_mutant("list", "through_memory_listed")


HOST_TEST = r'''
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "guest_memory.h"
void gap_hit(const char *k, unsigned long v) { (void)k; (void)v; }
unsigned last_read;
uint32_t hw_read(uint32_t a, int b) { last_read = a; return 0x11223344u >> (32 - 8 * b); }
void hw_write(uint32_t a, uint32_t v, int b) { (void)a; (void)v; (void)b; }
int main(int argc, char **argv) {
  guest_yoshi_mem = 1;
  if (argc > 1 && !strcmp(argv[1], "strict")) setenv("WII_YOSHI_STRICT", "1", 1);
  guest_memory_init();
  if (!guest_hardware_block_closed()) { printf("FAIL: closed after init\n"); return 1; }
  if (argc > 1 && !strcmp(argv[1], "open")) {
    if (mprotect(GUEST_BASE + 0x0c004000u, 0x4000, PROT_READ | PROT_WRITE)) { printf("FAIL: mprotect\n"); return 1; }
    guest_yoshi_check();  /* must stop */
    printf("FAIL: an open block went unnoticed\n");
    return 0;
  }
  volatile uint32_t *reg = (volatile uint32_t *)(GUEST_BASE + 0x0c003000u);
  uint32_t v = *reg;  /* a missed hardware read: the handler does it through hw_read */
  if (last_read != 0xcc003000u || v != __builtin_bswap32(0x11223344u)) { printf("FAIL: %08x %08x\n", last_read, v); return 1; }
  if (guest_mmio_faults() != 1) { printf("FAIL: faults %lu\n", guest_mmio_faults()); return 1; }
  if (!guest_hardware_block_closed()) { printf("FAIL: the handler opened the block\n"); return 1; }
  printf("OK\n");
  return 0;
}
'''


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class SubwordsTest(unittest.TestCase):
    """Stage-2 sub-words: NO_LR keeps the store where LR is read; HOST_F32 differs only where it is known to."""

    def test_no_lr(self):
        folder, generated, emit_copy, starts, r = translate({"WII_YOSHI_NO_LR": "1"})
        try:
            self.assertEqual(r.returncode, 0, r.stderr[-2000:])
            self.assertIn("yoshi: sub-words: no_lr", r.stdout)
            self.assertIn("#define WII_SWHD_NO_LR 1", (generated / "swhd_funcs.h").read_text())
            self.assertIn("PPC_SET_LR_KEEP(", function_text(generated, start_of("lr_reader")))
            with tempfile.TemporaryDirectory() as f2:
                h = swhd_tests.link_harness(f2, generated, emit_copy, starts, [start_of("lr_reader")])
                self.assertEqual(h.returncode, 0, h.stdout[-2000:])
        finally:
            shutil.rmtree(folder, ignore_errors=True)

    def test_no_lr_mutant(self):
        folder, generated, emit_copy, starts, r = translate({"WII_YOSHI_NO_LR": "1", "WII_YOSHI_MUTANT": "noreaders"})
        try:
            self.assertNotIn("PPC_SET_LR_KEEP(", function_text(generated, start_of("lr_reader")))
            with tempfile.TemporaryDirectory() as f2:
                h = swhd_tests.link_harness(f2, generated, emit_copy, starts, [start_of("lr_reader")])
                self.assertNotEqual(h.returncode, 0, "an LR reader not kept went unnoticed")
        finally:
            shutil.rmtree(folder, ignore_errors=True)


class HostF32Test(unittest.TestCase):
    """WII_YOSHI_HOST_F32's known difference: loads differ only for NaNs (signalling ones come back quiet)."""

    def test_host_f32_differs_only_for_nans(self):
        src = r'''
#include "swhd/swhd_ppc.h"
#include <stdio.h>
Cpu cpu; int interrupt_budget; GxPipe gx_pipe; int gx_efb_pokes_waiting;
uint32_t hw_read(uint32_t a, int b) { (void)a; (void)b; return 0; } void hw_write(uint32_t a, uint32_t v, int b) {}
int main(void) {
  uint64_t x = 88172645463325252ull; long nan_diff = 0, other_diff = 0, round_diff = 0;
  for (long i = 0; i < 4000000; i++) {
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    uint32_t w = (uint32_t)x; double h = (double)u32_as_f32(w), e = single_to_double(w);
    if (memcmp(&h, &e, 8)) { if ((w & 0x7fffffff) > 0x7f800000) nan_diff++; else other_diff++; }
    double d = u64_as_f64(x >> 2 | 0x3000000000000000ull);  /* doubles from 2^-255 .. not singles mostly */
    if (f32_as_u32((float)d) != double_to_single(d)) round_diff++;
  }
  printf("nan %ld other %ld rounding %ld\\n", nan_diff, other_diff, round_diff);
  return 0;
}
'''
        with tempfile.TemporaryDirectory() as folder:
            c = Path(folder) / "f32.c"
            c.write_text(src)
            r = subprocess.run(["clang", str(c), *swhd_tests.FLAGS, "-o", str(Path(folder) / "f32"), "-lm"], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr[-3000:])
            out = subprocess.run([str(Path(folder) / "f32")], capture_output=True, text=True).stdout
            nan, other, rounding = map(int, re.findall(r"\d+", out))
            self.assertEqual(other, 0, out)      # loads: only NaNs differ (signalling ones come back quiet)
            self.assertGreater(nan, 0, out)
            print("HOST_F32 expected differences: " + out.strip())


@unittest.skipUnless(sys.platform == "darwin" and os.uname().machine == "arm64", "the Mac's handler (arm64)")
class HostWindowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.mkdtemp()
        src = Path(cls.folder) / "host.c"
        src.write_text(HOST_TEST)
        cls.exe = Path(cls.folder) / "host"
        stubs = Path(cls.folder) / "stubs.c"
        stubs.write_text("")
        sources = [src, RUNTIME / "guest_memory.c", RUNTIME / "memory_watch.c", stubs]
        for _ in range(4):
            r = subprocess.run(["clang", *map(str, sources), "-w", "-O1", f"-I{RUNTIME}", "-o", str(cls.exe)],
                               capture_output=True, text=True)
            if not r.returncode:
                break
            missing = sorted(set(re.findall(r'"_([A-Za-z_][A-Za-z0-9_]*)", referenced from', r.stderr)))
            if not missing:
                raise RuntimeError(r.stderr[-3000:])
            stubs.write_text(stubs.read_text() + "".join("void %s(void) {}\n" % n for n in missing))
        else:
            raise RuntimeError(r.stderr[-3000:])

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.folder, ignore_errors=True)

    def test_missed_access_done_and_logged(self):
        r = subprocess.run([str(self.exe)], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("OK", r.stdout)
        self.assertIn("yoshi-mmio cc003000", r.stderr)

    def test_strict_crashes(self):
        r = subprocess.run([str(self.exe), "strict"], capture_output=True, text=True, timeout=30)
        self.assertNotEqual(r.returncode, 0)
        self.assertNotIn("OK", r.stdout)

    def test_open_block_refused(self):
        r = subprocess.run([str(self.exe), "open"], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 11, r.stdout + r.stderr)
        self.assertIn("not closed", r.stderr)


if __name__ == "__main__":
    unittest.main()

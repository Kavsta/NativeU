# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""kirbyicache: WII_SWHD_ICACHE=N (an indirect call / jump site remembers N targets: swhd_ppc.h PPC_ICALL / PPC_IJUMP,
swhd/swhd_icache.h) and WII_SWHD_FIND_PAIRS (the miss lookup table holds address + function in one word:
swhd_glue_title.h). Both default off.

- test/c/test_swhd_icache.c: every call / jump reaches the right function or the runtime, and the table is asked as
  often as a reference model of an N-entry most-recent-first list says (ways 2, 3, 4, 8; plain search, find cache,
  pairs). test/c/test_swhd_find.c with the pairs: the same function as the plain search for every address.
- Mutants of the new code, each caught (an unmutated control passes).
- Off: the one-entry macros unchanged (no SwhdSite, the old miss functions).
- Programs with polymorphic indirect calls (bctrl, 8 targets a site) and jumps (bctr), translated by SWHD's translator
  and run against emit.py's code (test/c/swhd_differential.c) with 2 and 4 entries, and a mutant caught there too.
Synthetic only.
"""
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
from test_recomp_swhd import RUNTIME, SWHD, run_c  # noqa: E402

ICACHE_H = RUNTIME / "swhd/swhd_icache.h"
GLUE_TITLE_H = RUNTIME / "swhd/swhd_glue_title.h"
PPC_H = RUNTIME / "swhd/swhd_ppc.h"


def copy_runtime_swhd(folder, changes=()):
    """runtime/swhd/*.h into folder/swhd (cpu.h by absolute path), with (file name, old, new) changes."""
    (Path(folder) / "swhd").mkdir(exist_ok=True)
    for h in (RUNTIME / "swhd").glob("*.h"):
        text = h.read_text().replace('"../cpu.h"', f'"{RUNTIME / "cpu.h"}"')
        for name, old, new in changes:
            if name == h.name:
                assert old in text, (name, old)
                text = text.replace(old, new, 1)
        (Path(folder) / "swhd" / h.name).write_text(text)


def run_icache(folder, ways, find=(), include_first=None):
    flags = [f"-DWII_SWHD_ICACHE={ways}", "-DWII_SWHD_COUNT", *find, "-lpthread"]
    return run_c(HERE / "c/test_swhd_icache.c", Path(folder) / f"icache{ways}", flags, include_first=include_first)


class UnitTest(unittest.TestCase):
    def test_ways_and_tables(self):
        for ways in (2, 3, 4, 8):
            for find in ([], ["-DWII_SWHD_FIND_CACHE"], ["-DWII_SWHD_FIND_PAIRS"]):
                with self.subTest(ways=ways, find=find), tempfile.TemporaryDirectory() as folder:
                    r = run_icache(folder, ways, find)
                    self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])
                    self.assertIn(f"ways {ways}:", r.stdout)

    def test_pairs_same_as_search(self):
        with tempfile.TemporaryDirectory() as folder:
            r = run_c(HERE / "c/test_swhd_find.c", Path(folder) / "find", ["-DWII_SWHD_FIND_PAIRS", "-DWII_SWHD_COUNT", "-lpthread"])
            self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])
            self.assertIn("pair slots in use", r.stdout)

    def test_ways_out_of_range_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            for ways in (1, 9):
                with self.assertRaises(subprocess.CalledProcessError):
                    run_icache(folder, ways)

    def test_off_is_the_one_entry_form(self):
        # The word off: PPC_ICALL / PPC_IJUMP expand to the one-entry statics and the old miss functions.
        probe = '#include "swhd/swhd_ppc.h"\nvoid p(Cpu* c, uint32_t t) { PPC_ICALL(c, t); }\nPpcFunc q(Cpu* c) { return PPC_IJUMP(c); }\n'
        with tempfile.TemporaryDirectory() as folder:
            src = Path(folder) / "p.c"
            src.write_text(probe)
            out = subprocess.run(["clang", "-E", "-P", str(src), *base.FLAGS], capture_output=True, text=True, check=True).stdout
            body = out[out.index("void p("):]
            self.assertIn("static uint32_t ia_; static PpcFunc if_;", body)
            self.assertIn("swhd_icall_miss(c, t_, &ia_, &if_)", body)
            self.assertIn("swhd_ijump_miss((c), &ja_, &jf_)", body)
            self.assertNotIn("SwhdSite", body)
            self.assertNotIn("itrace", body)
            on = subprocess.run(["clang", "-E", "-P", "-DWII_SWHD_ICACHE=4", str(src), *base.FLAGS], capture_output=True, text=True,
                                check=True).stdout
            self.assertIn("swhd_icall_ways(c, t_, &is_)", on)


# (file, old, new): each must fail test_swhd_icache.c (ways 4) or test_swhd_find.c (pairs).
MUTANTS = [
    ("swhd_icache.h", "if (s->w[k].a == t && s->w[k].f != 0) break;", "if (s->w[k].f != 0) break;"),            # no address check
    ("swhd_icache.h", "for (k = 1; k < WII_SWHD_ICACHE; k++)", "for (k = 1; k < WII_SWHD_ICACHE - 1; k++)"),  # last entry unused
    ("swhd_icache.h", "  for (; k > 0; k--) s->w[k] = s->w[k - 1];\n", "  if (k == WII_SWHD_ICACHE - 1) for (; k > 0; k--) s->w[k] = s->w[k - 1];\n"),  # a hit not moved
    ("swhd_icache.h", "for (; k > 0; k--) s->w[k] = s->w[k - 1];", "for (; k > 1; k--) s->w[k] = s->w[k - 1];"),  # entry 1 lost
    ("swhd_icache.h", "    if (!f) return 0;\n", ""),                                                     # unknown target kept
    ("swhd_icache.h", "  return f ? f : swhd_runtime_jump;", "  return f;"),                             # jump to 0
    ("swhd_ppc.h", "if (__builtin_expect(is_.w[0].a == t_ && is_.w[0].f != 0, 1))", "if (__builtin_expect(is_.w[0].a == t_, 1))"),  # empty entry called
    ("swhd_ppc.h", "(__builtin_expect(js_.w[0].a == (c)->pc && js_.w[0].f != 0, 1))", "(__builtin_expect(js_.w[0].f != 0, 1))"),  # jump: no address check
]
PAIR_MUTANTS = [
    ("swhd_glue_title.h", "if (w && (uint32_t)(w >> 32) == address) return", "if ((uint32_t)(w >> 32) == address) return"),  # empty = address 0
    ("swhd_glue_title.h", "if (w && (uint32_t)(w >> 32) == address) return", "if (w) return"),                            # no address check
    ("swhd_glue_title.h", "if (d == (intptr_t)(int32_t)d) __atomic_store_n", "__atomic_store_n"),                        # far function cut to 32 bits
    ("swhd_glue_title.h", "(uintptr_t)(intptr_t)(int32_t)(uint32_t)w)", "(uintptr_t)(uint32_t)w)"),                       # offset not sign-extended
    ("swhd_glue_title.h", "if (w && (uint32_t)(w >> 32) == address) return", "if (0) return"),                            # never hits
]


class MutantTest(unittest.TestCase):
    def test_control_passes(self):
        with tempfile.TemporaryDirectory() as folder:
            copy_runtime_swhd(folder)
            r = run_icache(folder, 4, ["-DWII_SWHD_FIND_PAIRS"], include_first=folder)
            self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-2000:])
            r = run_c(HERE / "c/test_swhd_find.c", Path(folder) / "find", ["-DWII_SWHD_FIND_PAIRS", "-DWII_SWHD_COUNT", "-lpthread"], include_first=folder)
            self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-2000:])

    def test_mutants_caught(self):
        for change in MUTANTS:
            with self.subTest(change=change[2][:60]), tempfile.TemporaryDirectory() as folder:
                copy_runtime_swhd(folder, [change])
                try:
                    r = run_icache(folder, 4, include_first=folder)
                except subprocess.CalledProcessError:
                    continue  # does not build: caught
                self.assertNotEqual(r.returncode, 0, "mutant not caught: " + r.stdout[-1500:])

    def test_pair_mutants_caught(self):
        for change in PAIR_MUTANTS:
            with self.subTest(change=change[2][:60]), tempfile.TemporaryDirectory() as folder:
                copy_runtime_swhd(folder, [change])
                r = run_c(HERE / "c/test_swhd_find.c", Path(folder) / "find", ["-DWII_SWHD_FIND_PAIRS", "-DWII_SWHD_COUNT", "-lpthread"], include_first=folder)
                self.assertNotEqual(r.returncode, 0, "mutant not caught: " + r.stdout[-1500:])


# ---- translated programs: polymorphic indirect calls and jumps against emit.py's code ----

def rlwinm(a_, s, sh, mb, me):
    return 21 << 26 | s << 21 | a_ << 16 | sh << 11 | mb << 6 | me << 1


def add(d, a_, b):
    return 31 << 26 | d << 21 | a_ << 16 | b << 11 | 266 << 1


def callees(a, count=8):
    """count functions of 4 words each at label c0 (16 bytes apart): r3 changed a different way by each."""
    from test_recomp_differential import primary_word
    starts = []
    for j in range(count):
        if j == 0:
            a.label("c0")
        starts.append(a.at)
        a.word(primary_word("xori", 3, 3, j * 0x111 + 1))
        a.word(primary_word("mulli", 3, 3, 2 * j + 3))
        a.addi(3, 3, j + 1)
        a.blr()
    return starts


def poly_call(a):
    """Eight bctrl sites in a row, site k to callee (r4 + 3k) & 7 (each site sees several targets over the states), and
    a ninth site taken three times in a loop, to (r4 + 24) & 7, (r4 + 29) & 7, (r4 + 34) & 7 (several targets a run)."""
    a.enter()
    for k in range(8):
        a.word(rlwinm(12, 4, 4, 25, 27))   # r12 = (r4 & 7) << 4
        a.load_address(11, "c0")
        a.word(add(12, 12, 11))
        a.move_to_special(9, 12)           # mtctr r12
        a.word(0x4E800421)                 # bctrl
        a.addi(4, 4, 3)
    a.li(5, 3)
    a.label("again")
    a.word(rlwinm(12, 4, 4, 25, 27))
    a.load_address(11, "c0")
    a.word(add(12, 12, 11))
    a.move_to_special(9, 12)
    a.word(0x4E800421)                     # bctrl (one site, three targets a run)
    a.addi(4, 4, 5)
    a.addi(5, 5, -1)
    from test_recomp_differential import primary_word
    a.word(primary_word("cmpi", 0, 5, 0))
    a.conditional(4, 2, "again")           # bne
    a.leave()
    a.marks = [a.at]
    a.marks += callees(a)[1:]


def poly_jump(a):
    """A tail jump (bctr) to callee r4 & 7."""
    a.word(rlwinm(12, 4, 4, 25, 27))
    a.load_address(11, "c0")
    a.word(add(12, 12, 11))
    a.move_to_special(9, 12)
    a.word(0x4E800420)                     # bctr
    a.marks = [a.at]
    a.marks += callees(a)[1:]


def build_poly_programs(folder):
    """As test_recomp_swhd.build_programs, for the two programs here (each a few functions)."""
    import struct
    from emit import emit_function, function_name, localize
    from test_recomp_differential import Assembler, FakeProgram
    words, bodies, entries = {}, {}, []
    for index, build in enumerate((poly_call, poly_jump)):
        start = 0x80300000 + index * 0x1000
        a = Assembler(start)
        build(a)
        words.update(a.finish())
        edges = [start] + a.marks + [a.at]
        for i in range(len(edges) - 1):
            bodies[edges[i]] = set(range(edges[i], edges[i + 1], 4))
        entries.append(start)
    lo, hi = min(words), max(words) + 4
    text = b"".join(struct.pack(">I", words.get(x, 0)) for x in range(lo, hi, 4))
    header = bytearray(0x100)
    struct.pack_into(">I", header, 0, 0x100)
    struct.pack_into(">I", header, 72, lo)
    struct.pack_into(">I", header, 144, len(text))
    struct.pack_into(">I", header, 0xE0, lo)
    dol = Path(folder) / "main.dol"
    dol.write_bytes(bytes(header) + text)
    program = FakeProgram(words)
    starts = set(bodies)
    generated = Path(folder) / "recomp/build-T/generated"
    generated.mkdir(parents=True)
    (Path(folder) / "recomp/runtime").symlink_to(RUNTIME)
    (generated / "functions.h").write_text(f'#include "{RUNTIME / "cpu.h"}"\n' + "".join(f"void {function_name(x)}(void);\n" for x in sorted(starts)))
    part = '#include "functions.h"\n' + "\n".join(localize(emit_function(program, x, bodies[x], starts)[0]) for x in sorted(starts)) + "\n"
    (generated / "part0000.c").write_text(part)
    emit_copy = Path(folder) / "emit"
    shutil.copytree(generated, emit_copy)
    return dol, generated, emit_copy, sorted(starts), entries


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class ProgramsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        import os
        cls.folder = tempfile.mkdtemp()
        cls.dol, cls.generated, cls.emit_copy, cls.starts, cls.entries = build_poly_programs(cls.folder)
        cls.translated = subprocess.run([sys.executable, str(base.TRANSLATE / "swhd_wii.py"), str(cls.dol), str(cls.generated), "--swhd", str(SWHD)],
                                        capture_output=True, text=True, timeout=600, env={**os.environ, "WWHD_RECOMP_JOBS": "1"})

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.folder, ignore_errors=True)

    def harness(self, extra):
        # exit 9 = the driver's run-time alarm landed outside a case (a loaded machine; not the code): run once more
        for _ in range(2):
            with tempfile.TemporaryDirectory() as folder:
                r = base.link_harness(folder, self.generated, self.emit_copy, self.starts, self.starts, extra=extra)
            if r.returncode != 9:
                return r
        return r

    def test_translated_with_indirect_sites(self):
        self.assertEqual(self.translated.returncode, 0, self.translated.stdout[-2000:] + self.translated.stderr[-3000:])
        text = "".join(p.read_text() for p in self.generated.glob("swhd_code_*.c"))
        self.assertGreaterEqual(text.count("PPC_ICALL("), 9)
        self.assertGreaterEqual(text.count("PPC_IJUMP("), 1)

    def test_same_results_as_emit(self):
        for extra in ([], ["-DWII_SWHD_ICACHE=2"], ["-DWII_SWHD_ICACHE=4"], ["-DWII_SWHD_ICACHE=8"]):
            with self.subTest(extra=extra):
                r = self.harness(extra)
                self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-2000:])
                compared = int(re.search(r"states compared (\d+)", r.stdout).group(1))
                self.assertGreater(compared, 60 * len(self.starts) // 2, r.stdout)

    def test_a_mutant_is_caught(self):
        # The out-of-line side without its address check: a site hands back another target's function.
        with tempfile.TemporaryDirectory() as folder:
            mutant = Path(folder) / "icache_mutant.h"
            text = ICACHE_H.read_text()
            old = "if (s->w[k].a == t && s->w[k].f != 0) break;"
            self.assertIn(old, text)
            mutant.write_text(text.replace(old, "if (s->w[k].f != 0) break;"))
            r = self.harness(["-DWII_SWHD_ICACHE=4", f'-DSWHD_ICACHE_HEADER="{mutant}"'])
            self.assertEqual(r.returncode, 1, "the mutant went unnoticed: " + r.stdout[-2000:] + r.stderr[-500:])
            self.assertGreater(int(re.search(r"cases failing (\d+)", r.stdout).group(1)), 0, r.stdout[-2000:])


if __name__ == "__main__":
    unittest.main()

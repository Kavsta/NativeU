# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""SWHD's translator for a Wii program (recomp/translate/swhd_wii.py, runtime/swhd/).

- The crossings and the adapter's conversions (test/c/test_swhd_glue.c), and that the test sees a broken
  crossing (a mutated condition-register conversion fails it).
- The Wii's own instructions as swhd_wii.py writes them, and its helpers.
- Small programs assembled here, translated by emit.py and by SWHD's translator through swhd_wii.py, run from the
  same pseudo-random state under both (test/c/swhd_differential.c), and a mutation of SWHD's output caught.

SWHD's translator isn't part of this repository (SwitchWakerHD, MPL-2.0): set SWHD_RECOMP to its tools/recomp
folder, or the parts that need it are skipped. Everything here is synthetic: nothing comes from a disc.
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

FLAGS = ["-w", "-O1", "-fno-strict-aliasing", "-fwrapv", "-fsigned-char", "-ffp-contract=off", f"-I{RUNTIME}"]


def swhd_folder():
    candidates = [os.environ.get("SWHD_RECOMP", ""), str(WII.parents[3] / "swhd-base/tools/recomp"),
                  str(WII.parents[5] / "swhd-base/tools/recomp")]
    return next((Path(c) for c in candidates if c and (Path(c) / "recomp.py").exists()), None)


SWHD = swhd_folder()


def run_c(source, out, extra=(), include_first=None):
    flags = ([f"-I{include_first}"] if include_first else []) + FLAGS
    subprocess.run(["clang", str(source), *flags, *extra, "-lm", "-o", str(out)], check=True, capture_output=True, text=True)
    return subprocess.run([str(out)], capture_output=True, text=True, timeout=60)


class GlueTest(unittest.TestCase):
    def test_crossings_and_conversions(self):
        with tempfile.TemporaryDirectory() as folder:
            r = run_c(HERE / "c/test_swhd_glue.c", Path(folder) / "glue")
            self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])

    def test_a_broken_crossing_fails(self):
        # The same test against a condition-register conversion with two bits swapped.
        with tempfile.TemporaryDirectory() as folder:
            mutated = Path(folder) / "swhd"
            mutated.mkdir()
            text = (RUNTIME / "swhd/swhd_glue.h").read_text()
            broken = text.replace("c->crb[4 * f + 0] = (v >> 3) & 1; c->crb[4 * f + 1] = (v >> 2) & 1;",
                                  "c->crb[4 * f + 0] = (v >> 2) & 1; c->crb[4 * f + 1] = (v >> 3) & 1;")
            self.assertNotEqual(text, broken)
            (mutated / "swhd_glue.h").write_text(broken)
            (mutated / "swhd_ppc.h").write_text((RUNTIME / "swhd/swhd_ppc.h").read_text().replace('"../cpu.h"', f'"{RUNTIME / "cpu.h"}"'))
            r = run_c(HERE / "c/test_swhd_glue.c", Path(folder) / "glue", include_first=folder)
            self.assertNotEqual(r.returncode, 0, "a swapped bit went unnoticed")
            self.assertIn("FAIL", r.stdout)


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class TranslateTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        sys.argv = [sys.argv[0], "--swhd", str(SWHD)]
        import swhd_wii
        cls.w = swhd_wii

    def text(self, word, addr=0x80004000):
        class Ctx:
            cur_start, cur_end = addr, addr + 64

            class p:
                @staticmethod
                def in_text(a):
                    return False

                @staticmethod
                def word(a):
                    return 0
        self.w.FOLDED.clear()
        return self.w.wii_translate(addr, word, Ctx, _base=lambda a, w, c: "BASE")

    def test_wii_instructions(self):
        self.assertEqual(self.text(0x7C6000A6), "c->r[3] = c->msr;")  # mfmsr r3
        self.assertEqual(self.text(0x7C600124), "hook_80004002(c);")  # mtmsr r3: may take an interrupt
        self.assertEqual(self.text(0x7C7602A6), "c->r[3] = decrementer_get();")  # mfdec r3
        self.assertEqual(self.text(0x7C7603A6), "hook_80004002(c);")  # mtdec r3
        self.assertEqual(self.text(0x7C6004A6), "c->r[3] = c->sr[0];")  # mfsr r3, 0
        self.assertEqual(self.text(0x44000002), "hook_80004002(c);")  # sc
        self.assertEqual(self.text(0x4C000064), "hook_80004002(c); return;")  # rfi
        self.assertEqual(self.text(0xFDFE058E), "hook_80004002(c);")  # mtfsf 0xff, f0: emit.py's FPSCR
        self.assertEqual(self.text(0xFC00048E), "hook_80004002(c);")  # mffs f0
        self.assertEqual(self.text(0x7C6802A6), "BASE")  # mflr: SWHD's own

    def test_hook_bodies(self):
        body = self.w.instruction_hook_body
        self.assertEqual(body(0x80004000, 0x7C600124), "cpu.msr = cpu.r[3]; if (cpu.msr & 0x8000u) interrupts_turned_on();")
        self.assertEqual(body(0x80004000, 0x7C7603A6), "decrementer_set(cpu.r[3]);")
        self.assertEqual(body(0x80004000, 0x4C000064), "cpu.msr = cpu.spr[27]; dispatch(cpu.spr[26]);")
        self.assertEqual(body(0x80004000, 0xFDFE058E), "fpscr_write_fields(255, (uint32_t)double_bits(cpu.f[0]));")
        self.assertEqual(body(0x80004000, 0xFC00048E), "cpu.f[0] = fpscr_as_double();")
        self.assertIsNone(body(0x80004000, 0x7C6803A6))  # mtlr: no hook

    def test_stack_pointer_stays_in_the_register_file(self):
        self.assertEqual(self.w._R1.sub("c->r[R1]", "c->r[1] = c->r[1] + 0x10u;"), "c->r[R1] = c->r[R1] + 0x10u;")
        self.assertEqual(self.w.stack_plain("st32(c->r[R1] + 0x00000008u, r0);"), "st32s(c->r[R1] + 0x00000008u, r0);")
        self.assertEqual(self.w.stack_plain("st32(c->r[3] + 0x00000008u, r0);"), "st32(c->r[3] + 0x00000008u, r0);")

    def test_helpers(self):
        self.assertTrue(self.w.keeps_emit_form("void f_80001000(void) { /* OSSaveContext: ... */ save_context(); }\n"))
        self.assertTrue(self.w.keeps_emit_form("void f_80001000(void) { POLL();\n{ extern void idle_wait(void); idle_wait(); }\n"))
        self.assertFalse(self.w.keeps_emit_form("void f_80001000(void) { POLL();\ncpu.r[3] = 1;\n"))
        entries = [0x80001000, 0x80002000, 0x80003000]
        self.assertEqual(self.w.outside_only(entries, ""), set())
        self.assertEqual(self.w.outside_only(entries, "80002000-80003000"), {0x80001000, 0x80003000})
        self.assertEqual(self.w.fit("c->f[3].ps0 = c->f[4].ps1; c->cr[2] = c->xer_ca; f_80001000(c); c->gqr[2] = 0;"),
                         "c->f[3] = c->p[4]; c->crb[2] = c->ca; s_80001000(c); c->spr[914] = 0;")


# ---- whole programs ----

def word_d(op, d, a, imm):
    return op << 26 | d << 21 | a << 16 | (imm & 0xFFFF)


def x31(d, a, b, xo, rc=0):
    return 31 << 26 | d << 21 | a << 16 | b << 11 | xo << 1 | rc


def programs():
    """(name, builder): each builds one function at the assembler's start, perhaps with callees after
    mark_end / mark_second (test_recomp_differential's layout)."""
    from test_recomp_differential import Assembler  # noqa: F401 (the builders take one)

    def arithmetic(a):
        a.word(x31(5, 3, 4, 266))          # add r5, r3, r4
        a.word(x31(6, 5, 4, 235, 1))       # mullw. r6, r5, r4
        a.word(21 << 26 | 6 << 21 | 7 << 16 | 2 << 11 | 0 << 6 | 29 << 1 | 1)  # rlwinm. r7, r6, 2, 0, 29
        a.word(x31(8, 7, 3, 40))           # subf r8, r7, r3
        a.word(11 << 26 | 2 << 23 | 8 << 16 | 0x40)  # cmpwi cr2, r8, 0x40
        a.word(x31(9, 3, 4, 8))            # subfc r9, r3, r4
        a.word(x31(10, 9, 0, 202))         # addze r10, r9
        a.word(x31(4, 0, 0, 19))           # mfcr r4
        a.word(x31(10, 3, 0, 26))          # cntlzw r3, r10
        a.blr()

    def count_loop(a):
        a.word(28 << 26 | 4 << 21 | 4 << 16 | 15)  # andi. r4, r4, 15
        a.addi(4, 4, 1)
        a.move_to_special(9, 4)            # mtctr r4
        a.li(5, 0)
        a.label("top")
        a.word(x31(5, 5, 4, 266))          # add r5, r5, r4
        a.addi(4, 4, -1)
        a.conditional(16, 0, "top")        # bdnz top
        a.word(x31(5, 3, 5, 444))          # or r3, r5, r5 (mr r3, r5)
        a.blr()

    def callee_saved(a):
        # f: keeps r3 in r31 across a call to g (which uses r31 itself), returns r3 + r31.
        a.enter()
        a.word(word_d(36, 31, 1, 12))      # stw r31, 12(r1)
        a.word(x31(3, 31, 3, 444))         # mr r31, r3
        a.branch("g", 1)
        a.word(x31(3, 3, 31, 266))         # add r3, r3, r31
        a.word(word_d(32, 31, 1, 12))      # lwz r31, 12(r1)
        a.leave()
        a.mark_end = a.at
        a.label("g")
        a.enter()
        a.word(word_d(36, 31, 1, 12))      # stw r31, 12(r1)
        a.li(31, 7)
        a.word(x31(3, 4, 31, 266))         # add r3, r4, r31
        a.word(11 << 26 | 0 << 23 | 3 << 16 | 100)  # cmpwi r3, 100
        a.word(word_d(32, 31, 1, 12))      # lwz r31, 12(r1)
        a.leave()

    def interrupts_off(a):
        a.word(x31(3, 0, 0, 83))           # mfmsr r3
        a.word(21 << 26 | 3 << 21 | 4 << 16 | 0 << 11 | 17 << 6 | 15 << 1)  # rlwinm r4, r3, 0, 17, 15
        a.word(x31(4, 0, 0, 146))          # mtmsr r4
        a.word(21 << 26 | 3 << 21 | 3 << 16 | 17 << 11 | 31 << 6 | 31 << 1)  # extrwi r3, r3, 1, 16
        a.blr()

    def memory(a):
        a.word(word_d(32, 5, 3, 0))        # lwz r5, 0(r3)
        a.word(word_d(36, 5, 3, 8))        # stw r5, 8(r3)
        a.word(word_d(40, 6, 3, 2))        # lhz r6, 2(r3)
        a.word(word_d(44, 6, 3, 12))       # sth r6, 12(r3)
        a.word(word_d(34, 7, 3, 5))        # lbz r7, 5(r3)
        a.word(word_d(38, 7, 3, 15))       # stb r7, 15(r3)
        a.word(x31(8, 0, 3, 534))          # lwbrx r8, 0, r3
        a.blr()

    def floats(a):
        a.word(word_d(48, 1, 3, 0))        # lfs f1, 0(r3)
        a.word(word_d(48, 2, 3, 4))        # lfs f2, 4(r3)
        a.word(59 << 26 | 3 << 21 | 1 << 16 | 2 << 11 | 21 << 1)  # fadds f3, f1, f2
        a.word(63 << 26 | 4 << 21 | 0 << 16 | 3 << 11 | 15 << 1)  # fctiwz f4, f3
        a.word(word_d(54, 4, 3, 16))       # stfd f4, 16(r3)
        a.word(word_d(52, 3, 3, 24))       # stfs f3, 24(r3)
        a.word(63 << 26 | 0 << 23 | 1 << 16 | 2 << 11 | 0 << 1)   # fcmpu cr0, f1, f2
        a.word(x31(3, 0, 0, 19))           # mfcr r3
        a.blr()

    def paired(a):
        a.word(56 << 26 | 1 << 21 | 3 << 16 | 0 << 15 | 1 << 12 | 0)    # psq_l f1, 0(r3), 0, 1
        a.word(56 << 26 | 2 << 21 | 3 << 16 | 1 << 15 | 2 << 12 | 8)    # psq_l f2, 8(r3), 1, 2
        a.word(4 << 26 | 3 << 21 | 1 << 16 | 2 << 11 | 21 << 1)          # ps_add f3, f1, f2
        a.word(60 << 26 | 3 << 21 | 3 << 16 | 0 << 15 | 3 << 12 | 16)   # psq_st f3, 16(r3), 0, 3
        a.word(60 << 26 | 1 << 21 | 3 << 16 | 0 << 15 | 0 << 12 | 24)   # psq_st f1, 24(r3), 0, 0
        a.blr()

    def cache_walk(a):
        a.word(28 << 26 | 4 << 21 | 4 << 16 | 7)   # andi. r4, r4, 7
        a.addi(4, 4, 1)
        a.move_to_special(9, 4)
        a.label("top")
        a.word(0x7C0018AC)                 # dcbf r0, r3
        a.addi(3, 3, 32)
        a.conditional(16, 0, "top")
        a.blr()

    def indirect_float(a):
        # lfs f1; a call through ctr that returns a float in f1; stfs f1: the store is the callee's value
        # (SWHD's rawstore.py kept the word from before the call: swhd_wii.py counts indirect calls as calls).
        a.enter()
        a.load_address(12, "callee")
        a.move_to_special(9, 12)           # mtctr r12
        a.word(word_d(48, 1, 3, 0))        # lfs f1, 0(r3)
        a.word(0x4E800421)                 # bctrl
        a.word(word_d(52, 1, 3, 8))        # stfs f1, 8(r3)
        a.leave()
        a.mark_end = a.at
        a.label("callee")
        a.word(word_d(48, 2, 3, 4))        # lfs f2, 4(r3)
        a.word(59 << 26 | 1 << 21 | 2 << 16 | 2 << 11 | 21 << 1)  # fadds f1, f2, f2
        a.blr()

    import test_recomp_differential as branches
    # test_recomp_differential's branch programs too (conditions, returns, loops, calls, tail jumps, sc, rfi).
    return [("arithmetic", arithmetic), ("count_loop", count_loop), ("callee_saved", callee_saved),
            ("interrupts_off", interrupts_off), ("memory", memory), ("floats", floats), ("paired", paired),
            ("cache_walk", cache_walk), ("indirect_float", indirect_float)] + [(name, build) for name, build, _ in branches.programs()]


def build_programs(folder):
    """A DOL with the programs, emit.py's part file for it, and the function starts."""
    from emit import emit_function, function_name, localize
    from test_recomp_differential import Assembler, FakeProgram, bodies_of
    words, bodies = {}, {}
    for index, (name, build) in enumerate(programs()):
        start = 0x80200000 + index * 0x1000
        a = Assembler(start)
        build(a)
        made = a.finish()
        words.update(made)
        bodies.update(bodies_of(a, start))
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
    # The title's layout: <recomp>/build-X/generated beside <recomp>/runtime, as its includes expect.
    generated = Path(folder) / "recomp/build-T/generated"
    generated.mkdir(parents=True)
    (Path(folder) / "recomp/runtime").symlink_to(RUNTIME)
    (generated / "functions.h").write_text(f'#include "{RUNTIME / "cpu.h"}"\n' + "".join(f"void {function_name(a)}(void);\n" for a in sorted(starts)))
    part = '#include "functions.h"\n' + "\n".join(localize(emit_function(program, a, bodies[a], starts)[0]) for a in sorted(starts)) + "\n"
    (generated / "part0000.c").write_text(part)
    emit_copy = Path(folder) / "emit"
    shutil.copytree(generated, emit_copy)
    return dol, generated, emit_copy, sorted(starts)


def link_harness(folder, generated, emit_copy, starts, cases, mutate=None):
    """The differential driver over `cases` (program starts): emit.py's form against SWHD's (with its hooks
    into emit.py's form). `mutate` changes SWHD's text first. Returns the driver's result."""
    folder = Path(folder)
    swhd_sources = sorted(generated.glob("swhd_code_*.c"))
    if mutate:
        mutated = generated.parent.parent / ("build-M%d/generated" % os.getpid())
        shutil.rmtree(mutated, ignore_errors=True)
        mutated.mkdir(parents=True)
        for src in swhd_sources:
            shutil.copy(src, mutated / src.name)
        for name in ("swhd_funcs.h", "swhd_inline_leaves.h"):
            shutil.copy(generated / name, mutated / name)
        swhd_sources = sorted(mutated.glob("swhd_code_*.c"))
        mutate(swhd_sources)
    hooks = [f'#include "{emit_copy / "functions.h"}"', f'#include "{generated / "swhd_funcs.h"}"', '#include "swhd/swhd_glue.h"']
    for path in sorted(generated.glob("swhd_glue_*.c")):
        hooks += [line for line in path.read_text().splitlines() if line.startswith("void hook_")]
    (folder / "hooks.c").write_text("\n".join(hooks) + "\n")
    (folder / "cases.h").write_text("".join("void f_%08x(void); void s_%08X(Cpu*);\n" % (a, a) for a in cases) +
                                    "static const Case cases[] = {\n" + ",\n".join("{0x%08xu, f_%08x, s_%08X}" % (a, a, a) for a in cases) +
                                    "};\nstatic const int case_count = %d;\n" % len(cases))
    stubs = folder / "stubs.c"
    stubs.write_text("void escape_now(void);\nvoid interrupts_turned_on(void) {}\n")
    sources = [HERE / "c/swhd_differential.c", emit_copy / "part0000.c", *swhd_sources, folder / "hooks.c", stubs]
    out = folder / "harness"
    for _ in range(3):
        r = subprocess.run(["clang", *map(str, sources), *FLAGS, "-DSWHD_TEST_NO_ROUND25", f'-DSWHD_CASES="{folder / "cases.h"}"',
                            "-lm", "-o", str(out)], capture_output=True, text=True)
        if not r.returncode:
            break
        missing = sorted(set(re.findall(r'"_([A-Za-z_][A-Za-z0-9_]*)", referenced from', r.stderr)))
        if not missing:
            raise RuntimeError(r.stderr[-3000:])
        stubs.write_text(stubs.read_text() + "".join("void %s(void) { escape_now(); }\n" % n for n in missing))
    else:
        raise RuntimeError(r.stderr[-3000:])
    return subprocess.run([str(out), "60"], capture_output=True, text=True, timeout=120)


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class ProgramsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.mkdtemp()
        cls.dol, cls.generated, cls.emit_copy, cls.starts = build_programs(cls.folder)
        r = subprocess.run([sys.executable, str(TRANSLATE / "swhd_wii.py"), str(cls.dol), str(cls.generated), "--swhd", str(SWHD)],
                           capture_output=True, text=True, timeout=600, env={**os.environ, "WWHD_RECOMP_JOBS": "1"})
        cls.translated = r
        cls.program_starts = [0x80200000 + i * 0x1000 for i in range(len(programs()))]

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.folder, ignore_errors=True)

    def test_translated(self):
        self.assertEqual(self.translated.returncode, 0, self.translated.stdout[-2000:] + self.translated.stderr[-3000:])
        self.assertIn("swhd:", self.translated.stdout)
        text = "".join(p.read_text() for p in self.generated.glob("swhd_code_*.c"))
        for a in self.program_starts:
            self.assertIn("void s_%08X(Cpu* __restrict c)" % a, text)
        self.assertIn("c->r[R1]", text)  # the stack pointer stays in the register file
        self.assertIn("c->msr", text)

    def test_same_results_as_emit(self):
        with tempfile.TemporaryDirectory() as folder:
            r = link_harness(folder, self.generated, self.emit_copy, self.starts, self.starts)
            self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-2000:])
            compared = int(re.search(r"states compared (\d+)", r.stdout).group(1))
            self.assertGreater(compared, 60 * len(self.program_starts) // 2, r.stdout)

    def test_a_mutation_is_caught(self):
        # SWHD's add in the first program becomes a subtract: the driver must see it.
        def mutate(sources):
            for src in sources:
                text = src.read_text()
                head = "void s_%08X(Cpu* __restrict c)" % self.program_starts[0]
                at = text.find(head)
                if at < 0:
                    continue
                plus = text.find(" + ", at)
                src.write_text(text[:plus] + " - " + text[plus + 3:])
                return
            raise AssertionError("program not found")
        with tempfile.TemporaryDirectory() as folder:
            r = link_harness(folder, self.generated, self.emit_copy, self.starts, self.program_starts, mutate)
            self.assertNotEqual(r.returncode, 0, "the mutation went unnoticed: " + r.stdout[-2000:])
            self.assertIn("%08x state" % self.program_starts[0], r.stdout)


if __name__ == "__main__":
    unittest.main()

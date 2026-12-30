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


def link_harness(folder, generated, emit_copy, starts, cases, mutate=None, extra=(), verbose=False):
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
        r = subprocess.run(["clang", *map(str, sources), *FLAGS, *extra, "-DSWHD_TEST_NO_ROUND25", f'-DSWHD_CASES="{folder / "cases.h"}"',
                            "-lm", "-o", str(out)], capture_output=True, text=True)
        if not r.returncode:
            break
        missing = sorted(set(re.findall(r'"_([A-Za-z_][A-Za-z0-9_]*)", referenced from', r.stderr)))
        if not missing:
            raise RuntimeError(r.stderr[-3000:])
        stubs.write_text(stubs.read_text() + "".join("void %s(void) { escape_now(); }\n" % n for n in missing))
    else:
        raise RuntimeError(r.stderr[-3000:])
    return subprocess.run([str(out), "60"] + (["v"] if verbose else []), capture_output=True, text=True, timeout=120)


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



# ---- kirbycputune: translation word WII_SWHD_NONLEAF_SP, build options WII_SWHD_MEM_INLINE / BASE_REG / FIND_CACHE ----

def translate_programs(words):
    folder = tempfile.mkdtemp()
    dol, generated, emit_copy, starts = build_programs(folder)
    if callable(words):
        words = words(folder, starts)
    r = subprocess.run([sys.executable, str(TRANSLATE / "swhd_wii.py"), str(dol), str(generated), "--swhd", str(SWHD)],
                       capture_output=True, text=True, timeout=600, env={**os.environ, "WWHD_RECOMP_JOBS": "1", **words})
    return folder, generated, emit_copy, starts, r


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class NonleafSPTest(unittest.TestCase):
    """WII_SWHD_NONLEAF_SP=1: the stack pointer written PPC_SP, so functions with calls get their registers in locals;
    the same results as emit.py's code state by state, with cpu.h's accessors and with SWHD's own inline ones."""

    @classmethod
    def setUpClass(cls):
        cls.plain = translate_programs({})
        cls.sp = translate_programs({"WII_SWHD_NONLEAF_SP": "1"})
        cls.program_starts = [0x80200000 + i * 0x1000 for i in range(len(programs()))]

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.plain[0], ignore_errors=True)
        shutil.rmtree(cls.sp[0], ignore_errors=True)

    def count(self, translated):
        m = re.findall(r"functions with calls with registers in locals: (\d+)", translated[4].stdout)
        self.assertTrue(m, translated[4].stdout[-2000:] + translated[4].stderr[-2000:])
        return int(m[-1])

    def test_translated_with_the_word(self):
        r = self.sp[4]
        self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-3000:])
        self.assertIn("swhd: stack pointer as PPC_SP", r.stdout)
        text = "".join(p.read_text() for p in self.sp[1].glob("swhd_code_*.c"))
        self.assertIn("PPC_SP", text)
        self.assertNotIn("c->r[R1]", text)
        self.assertNotIn("c->r[1]", text)  # never in a register local either: always the register file
        self.assertIn("#define WII_SWHD_NONLEAF_SP 1", (self.sp[1] / "swhd_funcs.h").read_text())

    def test_more_functions_with_calls_get_locals(self):
        # callee_saved and indirect_float (and the branch programs' callers) touch the stack and call:
        # the plain form leaves them in the struct, the word takes them into locals.
        self.assertGreater(self.count(self.sp), self.count(self.plain))

    def test_same_results_as_emit(self):
        # with the write-back before calls (NX_WII_SWHD_WB_SAVED); SWHD's own Switch form (trusting the EABI, no
        # write-back) leaves a callee's saved copy of a callee-saved register stale on the stack: test_trusted_form
        for extra in (("-DWII_SWHD_WB_SAVED",), ("-DWII_SWHD_WB_SAVED", "-DWII_SWHD_MEM_INLINE")):
            with self.subTest(extra=extra), tempfile.TemporaryDirectory() as folder:
                r = link_harness(folder, self.sp[1], self.sp[2], self.sp[3], self.sp[3], extra=extra)
                self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-2000:])
                compared = int(re.search(r"states compared (\d+)", r.stdout).group(1))
                self.assertGreater(compared, 60 * len(self.program_starts) // 2, r.stdout)

    def test_trusted_form(self):
        # WII_SWHD_TRUST_EABI (no write-back): only stack memory differs (the stale saved copy), never a register
        # (verbose driver: every mismatch of every state printed)
        with tempfile.TemporaryDirectory() as folder:
            r = link_harness(folder, self.sp[1], self.sp[2], self.sp[3], self.sp[3], extra=("-DWII_SWHD_TRUST_EABI",), verbose=True)
            self.assertIn(r.returncode, (0, 1), r.stdout[-3000:] + r.stderr[-2000:])
            compared = int(re.search(r"states compared (\d+)", r.stdout).group(1))
            self.assertGreater(compared, 60 * len(self.program_starts) // 2, r.stdout[-2000:])
            fails = re.findall(r"state \d+: (\w+)", r.stdout)
            self.assertTrue(fails, "the trusting form was expected to leave a stale stack copy: " + r.stdout[-2000:])
            self.assertTrue(set(fails) <= {"memory"}, r.stdout[-3000:])

    def test_word_takes_the_write_back(self):
        # a tree translated with the word, built without any option, gets WB_SAVED (swhd_funcs.h defines the word)
        with tempfile.TemporaryDirectory() as folder:
            r = link_harness(folder, self.sp[1], self.sp[2], self.sp[3], self.sp[3])
            self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-2000:])

    def test_a_mutation_is_caught(self):
        # a register write-back before a call dropped in the locals form: the callee or the caller's caller sees
        # an old value
        def mutate(sources):
            for src in sources:
                text = src.read_text()
                head = "void s_%08X(Cpu* __restrict c)" % self.program_starts[2]  # callee_saved
                at = text.find(head)
                if at < 0:
                    continue
                end = text.find("\n}\n", at)
                body = text[at:end]
                m = re.search(r"c->r\[3\] = r3;", body)
                if not m:
                    continue
                src.write_text(text[:at] + body[:m.start()] + body[m.end():] + text[end:])
                return
            raise AssertionError("no write-back of r3 in callee_saved")
        with tempfile.TemporaryDirectory() as folder:
            r = link_harness(folder, self.sp[1], self.sp[2], self.sp[3], self.program_starts, mutate, extra=("-DWII_SWHD_WB_SAVED",))
            self.assertNotEqual(r.returncode, 0, "the mutation went unnoticed: " + r.stdout[-2000:])


MEM_FLAGS = [["-DWII_SWHD_MEM_INLINE"], ["-DWII_SWHD_MEM_INLINE", "-DWII_RECOMP_PIPE_INLINE"], []]


class MemoryAccessorsTest(unittest.TestCase):
    """SWHD's own accessors (WII_SWHD_MEM_INLINE) against cpu.h's: memory bytes, values, hardware calls, pipe."""

    def run_mem(self, flags, include_first=None):
        with tempfile.TemporaryDirectory() as folder:
            return run_c(HERE / "c/test_swhd_mem.c", Path(folder) / "mem", flags, include_first)

    def test_same_as_cpu_h(self):
        for flags in MEM_FLAGS:
            with self.subTest(flags=flags):
                r = self.run_mem(flags)
                self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])

    def test_glue_with_own_accessors(self):
        with tempfile.TemporaryDirectory() as folder:
            r = run_c(HERE / "c/test_swhd_glue.c", Path(folder) / "glue", ["-DWII_SWHD_MEM_INLINE"])
            self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])

    MUTANTS = [
        ("(ea & 0x3fffffffu)", "(ea & 0x1fffffffu)"),
        ("if (__builtin_expect(swhd_is_hw(ea), 0)) { swhd_hw_st(ea, v, 4); return; }", ""),
        ("if (__builtin_expect(swhd_is_hw(ea), 0)) return swhd_hw_ld(ea, 4);", ""),
        ("return bytes == 1 ? rd8(ea) : bytes == 2 ? rd16(ea) : rd32(ea);", "return bytes == 1 ? rd8(ea) : rd32(ea);"),
        ("if (bytes == 1) wr8(ea, v); else if (bytes == 2) wr16(ea, v); else wr32(ea, v);", "wr32(ea, v);"),
        ("uint16_t s = __builtin_bswap16(v); memcpy(swhd_flat(ea), &s, 2);\n}", "uint16_t s = v; memcpy(swhd_flat(ea), &s, 2);\n}"),
        ("SWHD_MEM uint64_t ld64s(uint32_t ea) { uint64_t v; memcpy(&v, swhd_flat(ea), 8); return __builtin_bswap64(v); }",
         "SWHD_MEM uint64_t ld64s(uint32_t ea) { uint64_t v; memcpy(&v, swhd_flat(ea), 8); return v; }"),
        ("if (__builtin_expect((v & 0x7f800000u) == 0x7f800000u, 0))", "if (0)"),
        ("if (__builtin_expect(d != d, 0)) {", "if (0) {"),
        ("return (ea & 0x38000000u) == 0x08000000u;", "return (ea & 0x30000000u) == 0x08000000u;"),
                ("static SWHD_HW_PATH uint64_t swhd_hw_ld64(uint32_t ea) { return rd64(ea); }",
         "static SWHD_HW_PATH uint64_t swhd_hw_ld64(uint32_t ea) { return rd32(ea); }"),
    ]

    def test_mutants_are_caught(self):
        source = (RUNTIME / "swhd/swhd_ppc.h").read_text()
        caught = 0
        for old, new in self.MUTANTS:
            with self.subTest(old=old[:50]), tempfile.TemporaryDirectory() as folder:
                self.assertIn(old, source)
                (Path(folder) / "swhd").mkdir()
                for h in (RUNTIME / "swhd").glob("*.h"):
                    (Path(folder) / "swhd" / h.name).write_text(h.read_text())
                (Path(folder) / "swhd/swhd_ppc.h").write_text(
                    source.replace(old, new, 1).replace('"../cpu.h"', f'"{RUNTIME / "cpu.h"}"'))
                r = run_c(HERE / "c/test_swhd_mem.c", Path(folder) / "mem", ["-DWII_SWHD_MEM_INLINE", "-DWII_RECOMP_PIPE_INLINE"],
                          include_first=folder)
                self.assertNotEqual(r.returncode, 0, "mutant survived: %s" % new[:80])
                caught += r.returncode != 0
        self.assertEqual(caught, len(self.MUTANTS))


def devkita64_gcc():
    candidates = [os.environ.get("DEVKITPRO", ""), str(WII.parents[5] / "nx/root/opt/devkitpro"),
                  str(Path.home() / "fast/nx/root/opt/devkitpro")]
    for c in candidates:
        gcc = Path(c) / "devkitA64/bin/aarch64-none-elf-gcc"
        if c and gcc.exists():
            return gcc
    return None


GCC = devkita64_gcc()


@unittest.skipUnless(GCC, "needs devkitA64 (DEVKITPRO)")
class CodegenTest(unittest.TestCase):
    """What the build options make of SWHD-form code (test/c/swhd_codegen_probe.c), read from GCC's assembly. Inlining
    is held back (-fno-inline; always_inline still applies) as in the title's 30,000-instruction files, where
    GCC left the accessors out of line."""

    def asm(self, *flags, first=None):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder) / "probe.s"
            subprocess.run([str(GCC), "-S", "-O3", "-mcpu=cortex-a57", "-fPIC", "-w", "-fno-strict-aliasing", "-fwrapv",
                            "-ffunction-sections", "-D__SWITCH__", "-fno-inline",
                            *([f"-I{first}"] if first else []), f"-I{RUNTIME}", f"-I{WII / 'platform/switch/include'}", *flags, str(HERE / "c/swhd_codegen_probe.c"),
                            "-o", str(out)], check=True, capture_output=True, text=True)
            text = out.read_text()
        funcs = {}
        for name in ("s_probe", "f_probe"):
            m = re.search(r"^%s:\n(.*?)\.size\t%s" % (name, name), text, re.S | re.M)
            self.assertTrue(m and m.group(1).strip(), "%s not found in the assembly" % name)
            funcs[name] = m.group(1)
        return funcs

    @staticmethod
    def calls(body):
        return re.findall(r"^\s+bl\s+(\S+)", body, re.M)

    def test_default_calls_the_accessors(self):
        # the control: without the option the accessors stay calls (what the hw9 NRO had)
        f = self.asm()
        self.assertTrue(any(c.split(".")[0] in ("ld32", "st32", "rd32", "wr32", "ldf32") for c in self.calls(f["s_probe"])), f["s_probe"][:2000])

    def test_mem_inline(self):
        f = self.asm("-DWII_SWHD_MEM_INLINE")
        called = {c.split(".")[0] for c in self.calls(f["s_probe"])}
        self.assertFalse(called & {"ld32", "st32", "st16", "ldf32", "rd32", "wr32", "wr16", "flat"}, called)
        self.assertTrue(called <= {"swhd_hw_ld", "swhd_hw_st", "swhd_hw_ld64", "swhd_hw_st64", "s_probe"}, called)

    def test_base_reg(self):
        flags = ("-DWII_SWHD_MEM_INLINE", "-ffixed-x28", "-include", str(RUNTIME / "swhd/swhd_basereg.h"))
        f = self.asm(*flags)
        body = f["s_probe"]
        self.assertNotIn("guest_window", body)  # never read from the variable
        self.assertRegex(body, r"\[x28, [wx]\d+|\[x\d+, x28\]")  # accesses are base x28 + offset
        self.assertNotRegex(body, r"mov\s+x28,|ldr\s+x28,|ldp\s+x\d+, x28,")  # never changed by SWHD's code
        entry = f["f_probe"]
        self.assertRegex(entry, r"guest_window")  # the entry sets x28 from the window's address ...
        self.assertRegex(entry, r"ldr\s+x28, \[")  # ... and puts the caller's back
        self.assertRegex(entry, r"str\s+x28, \[|stp\s+x\d+, x28, \[|mov\s+x\d+, x28")

    def test_base_reg_entry_mutant(self):
        # an entry that doesn't set x28 must fail test_base_reg's checks
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "swhd").mkdir()
            for h in (RUNTIME / "swhd").glob("*.h"):
                (Path(folder) / "swhd" / h.name).write_text(h.read_text().replace('"../cpu.h"', f'"{RUNTIME / "cpu.h"}"'))
            glue = (Path(folder) / "swhd/swhd_glue.h")
            text = glue.read_text()
            self.assertIn("swhd_base_reg = GUEST_BASE;", text)
            glue.write_text(text.replace("swhd_base_reg = GUEST_BASE;", ""))
            f = self.asm("-DWII_SWHD_MEM_INLINE", "-ffixed-x28", "-include", str(RUNTIME / "swhd/swhd_basereg.h"), first=folder)
            self.assertNotRegex(f["f_probe"], r"guest_window")

    def test_hidden(self):
        f = self.asm("-DWII_SWHD_MEM_INLINE", "-fvisibility=hidden", "-include", str(WII / "platform/switch/include/nx_hidden.h"))
        self.assertNotIn(":got:", f["s_probe"] + f["f_probe"])
        f0 = self.asm("-DWII_SWHD_MEM_INLINE")
        self.assertIn(":got:", f0["s_probe"] + f0["f_probe"])  # the control: -fPIC alone loads through the GOT


class FindCacheTest(unittest.TestCase):
    """swhd_glue_title.h's swhd_find with WII_SWHD_FIND_CACHE: the same function as the plain search for every address,
    hits and misses, slots shared by several addresses (test/c/test_swhd_find.c)."""

    def test_same_as_search(self):
        for flags in ([], ["-DWII_SWHD_FIND_CACHE"]):
            with self.subTest(flags=flags), tempfile.TemporaryDirectory() as folder:
                r = run_c(HERE / "c/test_swhd_find.c", Path(folder) / "find", flags + ["-lpthread"])
                self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])
                if flags:
                    self.assertIn("cache hits", r.stdout)

    def test_a_wrong_slot_check_fails(self):
        source = (RUNTIME / "swhd/swhd_glue_title.h").read_text()
        old = "if (s && swhd_table[s - 1].address == address) return swhd_table[s - 1].run;"
        self.assertIn(old, source)
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "swhd").mkdir()
            for h in (RUNTIME / "swhd").glob("*.h"):
                (Path(folder) / "swhd" / h.name).write_text(h.read_text().replace('"../cpu.h"', f'"{RUNTIME / "cpu.h"}"'))
            (Path(folder) / "swhd/swhd_glue_title.h").write_text(source.replace(old, "if (s) return swhd_table[s - 1].run;"))
            r = run_c(HERE / "c/test_swhd_find.c", Path(folder) / "find", ["-DWII_SWHD_FIND_CACHE", "-lpthread"], include_first=folder)
            self.assertNotEqual(r.returncode, 0, "a slot used without its address check went unnoticed")


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class HotListTest(unittest.TestCase):
    """WII_SWHD_HOT_LIST: SWHD's hot layout and inline copies of the small hot leaves, from our list (every program
    function listed here); the same results as emit.py's code."""

    @classmethod
    def setUpClass(cls):
        def words(folder, starts):
            hot = Path(folder) / "hot.txt"
            hot.write_text("# test\n" + "".join("%08X\n" % a for a in reversed(starts)))
            return {"WII_SWHD_HOT_LIST": str(hot), "WII_SWHD_NONLEAF_SP": "1"}
        cls.t = translate_programs(words)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.t[0], ignore_errors=True)

    def test_listed_and_inlined(self):
        out = self.t[4].stdout
        self.assertEqual(self.t[4].returncode, 0, out[-2000:] + self.t[4].stderr[-2000:])
        self.assertRegex(out, r"swhd: hot list .*: %d functions" % len(self.t[3]))
        self.assertGreater(int(re.search(r"hot functions \(hot_functions.txt\) in code_hot_\*.c: (\d+)", out).group(1)), 0, out)
        self.assertGreater(int(re.search(r"small hot leaves inlined into callers: (\d+)", out).group(1)), 0, out)
        self.assertIn("static inline", (self.t[1] / "swhd_inline_leaves.h").read_text())

    def test_same_results_as_emit(self):
        with tempfile.TemporaryDirectory() as folder:
            r = link_harness(folder, self.t[1], self.t[2], self.t[3], self.t[3], extra=("-DWII_SWHD_WB_SAVED", "-DWII_SWHD_MEM_INLINE"))
            self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-2000:])

    def test_without_the_word_no_list(self):
        # SWHD's own hot_functions.txt (another game's addresses) is never used: no hot files without the word
        t = translate_programs({"WII_SWHD_NONLEAF_SP": "1"})
        try:
            self.assertNotIn("swhd: hot list", t[4].stdout)
            self.assertIn("in code_hot_*.c: 0", t[4].stdout)
        finally:
            shutil.rmtree(t[0], ignore_errors=True)


if __name__ == "__main__":
    unittest.main()

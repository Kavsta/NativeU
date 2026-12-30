# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""kirbyregcc: SWHD's register calling convention for a Wii program (translation word WII_REGCC=1; swhd-base
tools/recomp/regcc.py, word SWHD_REGCC; runtime/swhd/swhd_ppc.h PPC_ENTER_RC).

- Programs assembled here (test_recomp_swhd's and the branch programs, plus calls with seven arguments, direct and
  through ctr, tail-call chains, a tail-call loop across a function split, arguments passed through a function that
  does not use them into a struct-form one, a callee that leaves r4 alone) translated with and without the word.
- The word's translation against emit.py's code, state by state (test/c/swhd_differential.c).
- The word's translation against the translation without it, with a poll at every function entry and loop turn that
  saves the whole register file, lets another thread overwrite it and loads it back (SWHD_POLL_RT): a register held
  only in a local at an entry check comes back wrong.
- The rules on the generated text: fast bodies only tail-call fast bodies; their wrappers; the word off = same bytes.
- Mutants of the rules (the entry check without its spill, arguments not dirty at entry, r3 not taken from the pair,
  the wrapper without its r4 store, an argument not passed): each must be caught.
Everything here is synthetic: nothing comes from a disc."""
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

RUNTIME, TRANSLATE, SWHD = base.RUNTIME, base.TRANSLATE, base.SWHD
x31, word_d = base.x31, base.word_d
OFF = {"WII_SWHD_NONLEAF_SP": "1"}
# the trees before the change, for the word-off check (local checkouts beside this one)
_REPOS = Path(__file__).resolve().parents[5]
REF_SWHD = next((Path(p) for p in [os.environ.get("REGCC_REF_SWHD", ""), _REPOS / "swhd-base/tools/recomp"]
                 if p and (Path(p) / "recomp.py").exists() and not (Path(p) / "regcc.py").exists()), None)
REF_TRANSLATE = next((Path(p) for p in [os.environ.get("REGCC_REF_TRANSLATE", ""),
                                        _REPOS / "wt/nu-kirby-engine2c/backends/wii/recomp/translate"]
                      if p and (Path(p) / "swhd_wii.py").exists()), None)
ON = {"WII_SWHD_NONLEAF_SP": "1", "WII_REGCC": "1"}


def add(d, a, b):
    return x31(d, a, b, 266)


def set_args(a):
    """r4-r9 from r3 (r3 is the pointer or small number the state gave)"""
    for n in range(4, 10):
        a.addi(n, 3, 8 * (n - 3))


def sum_callee(a, write_r4=True):
    """r3 = r3 + ... + r9; r4 = r3 + r9 (or left alone): a leaf"""
    for n in range(4, 10):
        a.word(add(3, 3, n))
    if write_r4:
        a.word(add(4, 3, 9))
    a.blr()


def args7(a):
    a.enter()
    set_args(a)
    a.branch("g", 1)
    a.word(add(3, 3, 4))
    a.leave()
    a.mark_end = a.at
    a.label("g")
    sum_callee(a)


def args7_indirect(a):
    a.enter()
    set_args(a)
    a.load_address(12, "g")
    a.move_to_special(9, 12)            # mtctr r12
    a.word(0x4E800421)                  # bctrl
    a.word(add(3, 3, 4))
    a.leave()
    a.mark_end = a.at
    a.label("g")
    sum_callee(a)


def relay(a):
    # h reads only r3 itself (arity 2) and calls g, which reads r3-r9: r5-r9 reach g through the register file,
    # stored by this caller (g's summary reads them, h's parameters do not hold them)
    a.enter()
    set_args(a)
    a.branch("h", 1)
    a.word(add(3, 3, 4))
    a.leave()
    a.mark_end = a.at
    a.label("h")
    a.enter()
    a.addi(3, 3, 1)
    a.branch("g", 1)
    a.leave()
    a.mark_second = a.at
    a.label("g")
    sum_callee(a)


def r4_untouched(a):
    # the callee writes r3 only: the caller's r4 after the call is its own (the pair gives it back unchanged)
    a.enter()
    set_args(a)
    a.branch("g", 1)
    a.word(add(3, 3, 4))
    a.leave()
    a.mark_end = a.at
    a.label("g")
    sum_callee(a, write_r4=False)


def tail_chain(a):
    a.addi(3, 3, 1)
    a.branch("g")
    a.mark_end = a.at
    a.label("g")
    a.addi(4, 4, 2)
    a.branch("h")
    a.mark_second = a.at
    a.label("h")
    a.word(add(3, 3, 4))
    a.word(add(3, 3, 9))
    a.blr()


def split_loop(a):
    # entry2 jumps into the loop: its head and its middle become functions that tail-call each other every round
    a.word(28 << 26 | 4 << 21 | 4 << 16 | 15)   # andi. r4, r4, 15
    a.addi(4, 4, 1)
    a.label("top")
    a.addi(3, 3, 3)
    a.word(add(5, 5, 3))
    a.label("mid")
    a.addi(4, 4, -1)
    a.word(11 << 26 | 0 << 23 | 4 << 16 | 0)     # cmpwi r4, 0
    a.conditional(12, 1, "top")                 # bgt top
    a.word(add(3, 3, 5))
    a.blr()
    a.mark_end = a.at
    a.label("entry2")
    a.li(4, 5)
    a.branch("mid")


def passthrough(a):
    # f never touches r5-r7; g keeps the struct form (an mtmsr hook); h reads r5-r7: f must store its arguments for g
    a.enter()
    a.branch("g", 1)
    a.word(add(3, 3, 4))
    a.leave()
    a.mark_end = a.at
    a.label("g")
    a.word(x31(0, 0, 0, 83))            # mfmsr r0
    a.word(x31(0, 0, 0, 146))           # mtmsr r0
    a.enter()
    a.branch("h", 1)
    a.leave()
    a.mark_second = a.at
    a.label("h")
    a.word(add(3, 5, 6))
    a.word(add(3, 3, 7))
    a.blr()


def deep(a):
    # f -> g -> h, every level with a frame, h adds r3..r9: arguments through two fast calls
    a.enter()
    set_args(a)
    a.branch("g", 1)
    a.word(add(3, 3, 4))                # (r4 is a return register; r5-r9 are not read after a call: EABI)
    a.leave()
    a.mark_end = a.at
    a.label("g")
    a.enter()
    a.addi(9, 9, 1)
    a.branch("h", 1)
    a.word(add(4, 4, 3))
    a.leave()
    a.mark_second = a.at
    a.label("h")
    sum_callee(a)


def pass2(a):
    # A changes r5/r6 and calls B (fast: they go as arguments, not stored); B leaves them alone and calls C, which keeps
    # the struct form (an mtmsr hook) and reads them from the register file: B must store its arguments first
    a.enter()
    a.addi(5, 5, 1)
    a.addi(6, 6, 2)
    a.branch("b", 1)
    a.leave()
    a.mark_end = a.at
    a.label("b")
    a.enter()
    a.branch("c", 1)
    a.leave()
    a.mark_second = a.at
    a.label("c")
    a.word(x31(0, 0, 0, 83))            # mfmsr r0
    a.word(x31(0, 0, 0, 146))           # mtmsr r0
    a.word(add(3, 5, 6))
    a.blr()


def pass_r3(a):
    # as pass2 with r3/r4, which a fast body always takes as parameters (dirty at its entry): A changes them, B calls
    # C (struct form) without touching them, C reads them from the register file: B must store them first
    a.enter()
    a.addi(3, 3, 5)
    a.addi(4, 4, 7)
    a.branch("b", 1)
    a.leave()
    a.mark_end = a.at
    a.label("b")
    a.enter()
    a.branch("c", 1)
    a.leave()
    a.mark_second = a.at
    a.label("c")
    a.word(x31(0, 0, 0, 83))            # mfmsr r0
    a.word(x31(0, 0, 0, 146))           # mtmsr r0
    a.word(add(3, 3, 4))
    a.blr()


def maybe_writes(a):
    # g may write r5 (never does: r0 is 0) and f reads r5 after the call (outside the EABI, as Green Hills code does
    # with a callee it knows): f must store r5 before the call, as it reads it back from the register file after
    a.enter()
    a.addi(5, 5, 3)
    a.branch("g", 1)
    a.word(add(3, 3, 5))
    a.leave()
    a.mark_end = a.at
    a.label("g")
    a.li(0, 0)
    a.word(11 << 26 | 0 << 23 | 0 << 16 | 1)     # cmpwi r0, 1
    a.conditional(4, 2, "done")                 # bne done
    a.li(5, 99)
    a.label("done")
    a.blr()


def cond_and_loop(a):
    # a conditional call (beql) of a fast leaf, then the same leaf called in a loop of 1-4 rounds
    a.enter()
    set_args(a)
    a.conditional(12, 2, "g", 1)               # beql g (cr0.eq from the state)
    a.word(28 << 26 | 10 << 21 | 10 << 16 | 3)  # andi. r10, r10, 3
    a.addi(10, 10, 1)
    a.label("top")
    a.word(word_d(36, 10, 1, 8))               # stw r10, 8(r1)
    a.branch("g", 1)
    a.word(word_d(32, 10, 1, 8))               # lwz r10, 8(r1)
    a.addi(10, 10, -1)
    a.word(11 << 26 | 0 << 23 | 10 << 16 | 0)  # cmpwi r10, 0
    a.conditional(12, 1, "top")                # bgt top
    a.leave()
    a.mark_end = a.at
    a.label("g")
    sum_callee(a)


def tail_merge(a):
    # (kirbyregccfix) f tail-calls g in its own file; g has a musttail call (to h) and a plain return: GCC inlined g at
    # f's musttail call and stopped ("cannot tail-call: other reasons"), so g must stay out of line (regcc.py NOINLINE)
    a.word(11 << 26 | 0 << 23 | 3 << 16 | 0)    # cmpwi r3, 0
    a.word(0x4D820020)                          # beqlr
    a.branch("g")
    a.mark_end = a.at
    a.label("g")
    a.word(11 << 26 | 0 << 23 | 5 << 16 | 0)    # cmpwi r5, 0
    a.conditional(12, 2, "z")                   # beq z
    a.blr()
    a.label("z")
    a.li(5, 7)
    a.branch("h")
    a.mark_second = a.at
    a.label("h")
    a.word(add(3, 3, 5))
    a.blr()


REGCC_PROGRAMS = [("args7", args7), ("args7_indirect", args7_indirect), ("r4_untouched", r4_untouched),
                  ("tail_chain", tail_chain), ("split_loop", split_loop), ("passthrough", passthrough), ("deep", deep),
                  ("pass2", pass2), ("maybe_writes", maybe_writes), ("cond_and_loop", cond_and_loop), ("relay", relay),
                  ("pass_r3", pass_r3), ("tail_merge", tail_merge)]
_BASE_PROGRAMS = base.programs


def all_programs():
    return REGCC_PROGRAMS + _BASE_PROGRAMS()


class Translated:
    def __init__(self, words, swhd=None, translate=TRANSLATE):
        """The programs translated with these words, by SWHD's tools at `swhd` (a mutant's copy) or the real ones, and
        swhd_wii.py from `translate`."""
        base.programs = all_programs
        try:
            self.folder = Path(tempfile.mkdtemp())
            self.dol, self.generated, self.emit_copy, self.starts = base.build_programs(self.folder)
        finally:
            base.programs = _BASE_PROGRAMS
        clean = {k: v for k, v in os.environ.items() if not k.startswith(("WII_SWHD_", "WII_REGCC", "SWHD_REGCC"))}
        self.run = subprocess.run([sys.executable, str(Path(translate) / "swhd_wii.py"), str(self.dol), str(self.generated),
                                   "--swhd", str(swhd or SWHD)], capture_output=True, text=True, timeout=600,
                                  env={**clean, "WWHD_RECOMP_JOBS": "1", **words})
        self.log = self.run.stdout[-3000:] + self.run.stderr[-3000:]

    def text(self):
        return "".join(p.read_text() for p in sorted(self.generated.glob("swhd_code_*.c")))

    def close(self):
        shutil.rmtree(self.folder, ignore_errors=True)


def program_starts():
    return [0x80200000 + i * 0x1000 for i in range(len(all_programs()))]


def mutant_swhd(edits):
    """a copy of SWHD's tools/recomp with edits {file: [(old, new)]}"""
    folder = Path(tempfile.mkdtemp()) / "recomp"
    shutil.copytree(SWHD, folder, ignore=shutil.ignore_patterns("__pycache__"))
    for py in Path(SWHD).parent.glob("*.py"):  # (recomp.py's siblings: rpx.py)
        shutil.copy(py, folder.parent / py.name)
    for name, changes in edits.items():
        text = (folder / name).read_text()
        for old, new in changes:
            assert old in text, old
            text = text.replace(old, new, 1)
        (folder / name).write_text(text)
    return folder


TRUST = ("-DWII_SWHD_TRUST_EABI",)


def against_emit(t, extra=("-DWII_SWHD_WB_SAVED",), mutate=None):
    with tempfile.TemporaryDirectory() as folder:
        return base.link_harness(folder, t.generated, t.emit_copy, t.starts, t.starts, mutate=mutate, extra=extra)


def against_off(on, off, extra=("-DWII_SWHD_WB_SAVED",), states=60, runtime=RUNTIME):
    """on's translation against off's, polls at every entry and loop turn (SWHD_POLL_RT, SWHD_ON_OFF)."""
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        flags = [f"-I{runtime}", f'-DSWHD_CASES="{folder / "cases.h"}"', "-DSWHD_TEST_NO_ROUND25", "-DSWHD_ON_OFF",
                 "-DSWHD_POLL_RT", *extra]
        objects = []

        def side(t, prefix):
            sub = folder / prefix
            sub.mkdir()
            for path in [*t.generated.glob("swhd_code_*.c"), *t.generated.glob("swhd_*.h")]:
                text = path.read_text().replace("../../runtime/", f"{runtime}/")
                text = re.sub(r"\bs_([0-9A-F]{8}(?:_orig|_rc)?)\b", prefix + r"_\1", text)
                (sub / path.name).write_text(text)
            for i, path in enumerate(sorted(sub.glob("swhd_code_*.c"))):
                out = folder / f"{prefix}{i}.o"
                r = subprocess.run(["clang", "-c", str(path), f"-I{sub}", *base.FLAGS[:-1], *flags, "-o", str(out)],
                                   capture_output=True, text=True)
                if r.returncode:
                    raise RuntimeError(r.stderr[-3000:])
                objects.append(str(out))
        side(on, "on")
        side(off, "off")
        hooks = [f'#include "{on.emit_copy / "functions.h"}"', f'#include "{on.generated / "swhd_funcs.h"}"', '#include "swhd/swhd_glue.h"']
        for path in sorted(on.generated.glob("swhd_glue_*.c")):
            hooks += [line for line in path.read_text().splitlines() if line.startswith("void hook_")]
        (folder / "hooks.c").write_text("\n".join(hooks).replace("../../runtime/", f"{runtime}/") + "\n")
        head = "".join("void f_%08x(void); void on_%08X(Cpu*); void off_%08X(Cpu*);\n"
                       "static void first_%08x(void) { swhd_cr_in(&cpu); off_%08X(&cpu); swhd_cr_out(&cpu); }\n"
                       % (x, x, x, x, x) for x in on.starts)
        head += "static const PpcFunc off_functions[] = {%s};\n" % ", ".join("off_%08X" % x for x in on.starts)
        rows = ",\n".join("{0x%08xu, first_%08x, on_%08X}" % (x, x, x) for x in on.starts)
        (folder / "cases.h").write_text(head + "static const Case cases[] = {\n" + rows +
                                        "};\nstatic const int case_count = %d;\n" % len(on.starts))
        stubs = folder / "stubs.c"
        stubs.write_text("void escape_now(void);\nvoid interrupts_turned_on(void) {}\n")
        sources = [HERE / "c/swhd_differential.c", on.emit_copy / "part0000.c", folder / "hooks.c", stubs]
        out = folder / "driver"
        for _ in range(3):
            r = subprocess.run(["clang", *map(str, sources), *objects, *base.FLAGS[:-1], *flags, "-lm", "-o", str(out)],
                               capture_output=True, text=True)
            if not r.returncode:
                break
            missing = sorted(set(re.findall(r'"_([A-Za-z_][A-Za-z0-9_]*)", referenced from', r.stderr)))
            if not missing:
                raise RuntimeError(r.stderr[-3000:])
            stubs.write_text(stubs.read_text() + "".join("void %s(void) { escape_now(); }\n" % n for n in missing))
        else:
            raise RuntimeError(r.stderr[-3000:])
        return subprocess.run([str(out), str(states)], capture_output=True, text=True, timeout=300,
                              env={**os.environ, "SWHD_DIFF_UNCOMPARED": "1"})


def fast_bodies(text):
    return set(re.findall(r"^(?:__attribute__\(\(noinline\)\) )?PpcRet s_([0-9A-F]{8})_rc\(Cpu\* __restrict c, uint32_t r3, uint32_t r4(?:, uint32_t r\d)*\) \{", text, re.M))


def _devkita64_gcc():
    for p in [os.environ.get("DEVKITA64_GCC", ""),
              os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "devkitA64/bin/aarch64-none-elf-gcc"),
              str(_REPOS.parents[1] / "tools/devkitpro-root/devkitpro/devkitA64/bin/aarch64-none-elf-gcc")]:
        if p and Path(p).is_file():
            return Path(p)
    return None


GCC_A64 = _devkita64_gcc()  # (DEVKITA64_GCC=...: devkitA64's aarch64-none-elf-gcc, as the NRO builds with)


def gcc_a64_errors(t):
    """t's code files compiled as the NRO's title files are (devkitA64 GCC, -O3 -mcpu=cortex-a57, the title's flags):
    the files that fail, with GCC's words"""
    nx = HERE.parent / "platform/switch/include"
    flags = ["-DWII_RECOMP_PIPE_INLINE", "-DWII_SWHD_FIND_CACHE", "-DWII_SWHD_MEM_INLINE", "-DWII_SWHD_WB_SAVED",
             f"-I{nx}", "-isystem", str(GCC_A64.parents[2] / "libnx/include"), "-mcpu=cortex-a57+crypto", "-mtp=soft",
             "-ftls-model=local-exec", "-ffunction-sections", "-fdata-sections", "-D__SWITCH__", "-DNDEBUG", "-std=gnu11",
             "-fPIC", "-fvisibility=hidden", "-include", str(nx / "nx_hidden.h"), "-ffixed-x28", "-w",
             "-fno-strict-aliasing", "-fwrapv", "-fsigned-char", "-ffp-contract=off", "-O3", "-mcpu=cortex-a57",
             "-include", str(RUNTIME / "swhd/swhd_basereg.h")]
    bad = []
    for path in sorted(t.generated.glob("swhd_code_*.c")):
        r = subprocess.run([str(GCC_A64), *flags, "-c", str(path), "-o", os.devnull], capture_output=True, text=True)
        if r.returncode:
            bad.append(path.name + ": " + r.stderr[-1500:])
    return bad


def noinline_rule_errors(t):
    """regcc.py NOINLINE on the text, file by file: exactly the fast bodies that have a musttail call and are the
    musttail target of a body in their own file are noinline"""
    bad = []
    for path in sorted(t.generated.glob("swhd_code_*.c")):
        text = path.read_text()
        bodies = {m.group(2): m.group(0) for m in re.finditer(
            r"^(__attribute__\(\(noinline\)\) )?PpcRet (s_[0-9A-F]{8})_rc\(Cpu\* __restrict c, .*?^\}$", text, re.S | re.M)}
        kept = set(re.findall(r"^__attribute__\(\(noinline\)\) PpcRet (s_[0-9A-F]{8})_rc\(", text, re.M))
        tails = set(re.findall(r"MUSTTAIL return (s_[0-9A-F]{8})_rc\(c, ", text))
        want = {n for n in tails if n in bodies and "MUSTTAIL return s_" in bodies[n]}
        if kept != want:
            bad.append("%s: noinline %s, want %s" % (path.name, sorted(kept), sorted(want)))
        if text.count("noinline") != len(kept):
            bad.append("%s: noinline elsewhere" % path.name)
    return bad


def _tail_merge_g():
    return "s_%08X_rc" % (program_starts()[[n for n, _ in REGCC_PROGRAMS].index("tail_merge")] + 12)


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class RegccTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.off = Translated(OFF)
        cls.on = Translated(ON)
        # with the hot layout and inline copies of every small leaf (a struct-form caller of a fast leaf among them:
        # passthrough's g), GQR0's two bodies, and several workers, as a title is translated
        cls.lists = tempfile.TemporaryDirectory()
        hot = Path(cls.lists.name) / "hot.txt"
        hot.write_text("".join("%08X\n" % a for a in cls.on.starts))
        cls.hot = Translated({**ON, "WII_SWHD_HOT_LIST": str(hot), "WII_SWHD_GQR_STATIC": "1", "WWHD_RECOMP_JOBS": "4"})

    @classmethod
    def tearDownClass(cls):
        cls.off.close()
        cls.on.close()
        cls.hot.close()
        cls.lists.cleanup()

    def ok(self, r, what=""):
        self.assertEqual(r.returncode, 0, what + r.stdout[-4000:] + r.stderr[-2000:])
        compared = int(re.search(r"states compared (\d+)", r.stdout).group(1))
        self.assertGreater(compared, 30 * len(program_starts()), what + r.stdout[-2000:])
        never = {int(x, 16) for x in re.findall(r"^([0-9a-f]{8}) never compared", r.stdout, re.M)}
        self.assertFalse(never & set(program_starts()[:len(REGCC_PROGRAMS)]), r.stdout[-3000:])

    def test_translated(self):
        for t in (self.off, self.on):
            self.assertEqual(t.run.returncode, 0, t.log)
        self.assertRegex(self.on.run.stderr, r"regcc: \d+ of \d+ functions fast")
        self.assertIn("#define WII_REGCC 1", (self.on.generated / "swhd_funcs.h").read_text())
        self.assertNotIn("PpcRet", self.off.text())

    def test_rules_on_the_text(self):
        text = self.on.text()
        fast = fast_bodies(text)
        self.assertGreater(len(fast), len(REGCC_PROGRAMS))
        starts = program_starts()
        for name, a in zip([n for n, _ in REGCC_PROGRAMS], starts):
            if name != "passthrough":
                self.assertIn("%08X" % a, fast, name)
        # every fast body has its wrapper; a fast body tail-calls fast bodies only, with the arguments
        for f in fast:
            self.assertIn("void s_%s(Cpu* __restrict c) { /* regcc wrapper */" % f, text)
        for m in re.finditer(r"^(?:__attribute__\(\(noinline\)\) )?PpcRet s_([0-9A-F]{8})_rc\(.*?^\}$", text, re.S | re.M):
            body = m.group(0)
            for tail in re.findall(r"MUSTTAIL return ([^;]*);", body):
                self.assertRegex(tail, r"^s_[0-9A-F]{8}_rc\(c, r3, r4(?:, r\d)*\)$", m.group(1))
                self.assertIn(tail[2:10], fast)
            self.assertNotIn("return;", body.replace("return PPC_RC_RET;", ""), m.group(1))
            self.assertRegex(body, r"PPC_ENTER(_FN)?_RC\(")
            # a body with a call has the one-poll form, as PPC_ENTER (fork_frame_free sees the fast calls)
            if "q_ = s_" in body:
                self.assertIn("PPC_ENTER_RC(", body, m.group(1))
            self.assertNotIn("swhd_poll_again", body)
        # functions with an instruction hook (passthrough's g: mtmsr) keep the struct form, never a fast body
        for m in re.finditer(r"^(?:__attribute__\(\(noinline\)\) )?PpcRet s_([0-9A-F]{8})_rc\(.*?^\}$", text, re.S | re.M):
            self.assertNotIn("hook_", m.group(0))
        self.assertIn("void s_", text)
        # the direct calls with seven arguments in host registers, the indirect one through the table's entry
        self.assertIn("_rc(c, r3, r4, r5, r6, r7, r8, r9); r3 = (uint32_t)q_.r3; r4 = (uint32_t)q_.r4;", text)
        # arity: a body takes the arguments its summary may read (r3/r4 always); args7's callee reads all seven
        self.assertRegex(text, r"PpcRet s_[0-9A-F]{8}_rc\(Cpu\* __restrict c, uint32_t r3, uint32_t r4\) \{")
        # relay: the caller stores r5-r9 for h's callee, h passes them on from the register file
        self.assertRegex(text, r"_rc\(c, r3, r4, c->r\[5\], c->r\[6\], c->r\[7\], c->r\[8\], c->r\[9\]\)")
        self.assertIn("PPC_ICALL(c, t)", text)

    def test_noinline_musttail_targets(self):
        # (kirbyregccfix) the rule on the plain and the hot layouts; tail_merge's g is one, the word off has none
        for t in (self.on, self.hot):
            self.assertEqual(noinline_rule_errors(t), [])
            self.assertRegex(t.run.stderr, r"regcc: [1-9]\d* fast bodies noinline")
        self.assertIn("__attribute__((noinline)) PpcRet %s(" % _tail_merge_g(), self.on.text())
        self.assertNotIn("noinline", self.off.text())

    @unittest.skipUnless(GCC_A64, "needs devkitA64 GCC (DEVKITA64_GCC=.../aarch64-none-elf-gcc)")
    def test_devkita64_gcc_compiles(self):
        # (kirbyregccfix) GCC 16.1 -O3 refused a musttail call of a body inlined at a musttail call (tail_merge)
        for t in (self.on, self.hot):
            self.assertEqual(gcc_a64_errors(t), [])

    def test_noinline_unit(self):
        sys.path.insert(0, str(SWHD))
        try:
            import regcc
        finally:
            sys.path.remove(str(SWHD))

        def body(n, tail=None, call=None):
            return ("PpcRet f_%s_rc(Cpu* __restrict c, uint32_t r3, uint32_t r4) {\n" % n +
                    ("    { PpcRet q_ = f_%s_rc(c, r3, r4); r3 = (uint32_t)q_.r3; r4 = (uint32_t)q_.r4; }\n" % call if call else "") +
                    ("    if (r3) { MUSTTAIL return f_%s_rc(c, r3, r4); }\n" % tail if tail else "") +
                    "    return PPC_RC_RET;\n}")
        a, b, c, d = "8000000A", "8000000B", "8000000C", "8000000D"
        funcs = [body(a, tail=b), body(b, tail=c), body(c), body(d, call=b)]
        out, marked = regcc.noinline_tail_targets(funcs)
        self.assertEqual(marked, {"f_" + b})  # c: no musttail of its own; d's plain call is no musttail
        self.assertEqual(out[1], regcc.NOINLINE + funcs[1])
        self.assertEqual([out[0], out[2], out[3]], [funcs[0], funcs[2], funcs[3]])
        self.assertEqual(regcc.noinline_tail_targets([body(a, tail=b)])[1], set())  # b in another file
        self.assertEqual(regcc.noinline_tail_targets([body(b, tail=c)])[1], set())  # b no one's tail target here
        self.assertEqual(regcc.noinline_tail_targets([body(a, tail=b) + "\n\n" + body(b, tail=a)])[1], {"f_" + a, "f_" + b})

    @unittest.skipUnless(REF_SWHD and REF_TRANSLATE, "needs the reference trees (REGCC_REF_SWHD, REGCC_REF_TRANSLATE)")
    def test_word_off_same_bytes(self):
        # the word off: the same files as the tools before this change (swhd-base base/main, NativeU nu/kirby-engine2c)
        plain = Translated(OFF, swhd=REF_SWHD, translate=REF_TRANSLATE)
        try:
            for path in sorted(self.off.generated.glob("swhd_*")):
                if path.is_file():
                    self.assertEqual(path.read_bytes(), (plain.generated / path.name).read_bytes(), path.name)
        finally:
            plain.close()

    def test_same_results_as_emit(self):
        for extra in (("-DWII_SWHD_WB_SAVED",), ("-DWII_SWHD_WB_SAVED", "-DWII_SWHD_MEM_INLINE"), ("-DWII_SWHD_SAFE_EABI",)):
            with self.subTest(extra=extra):
                self.ok(against_emit(self.on, extra), str(extra))

    def test_hot_list_and_gqr(self):
        self.assertEqual(self.hot.run.returncode, 0, self.hot.log)
        leaves = (self.hot.generated / "swhd_inline_leaves.h").read_text()
        self.assertIn("PpcRet si_", leaves)  # fast leaves inlined in their fast form
        self.ok(against_emit(self.hot, ("-DWII_SWHD_WB_SAVED", "-DWII_SWHD_MEM_INLINE")), "hot")

    def test_same_results_as_off_under_polls_trusting(self):
        self.ok(against_off(self.on, self.off, extra=TRUST), "TRUST_EABI")

    def test_same_results_as_off_under_polls(self):
        r = against_off(self.on, self.off)
        self.ok(r)
        # and the round trip really bites: the off side against itself is clean, so a failure here is the word's
        self.assertIn("states compared", r.stdout)


def _first_fast(text):
    m = re.search(r"^(?:__attribute__\(\(noinline\)\) )?PpcRet s_([0-9A-F]{8})_rc\(", text, re.M)
    return m.group(1)


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class RegccMutantTest(unittest.TestCase):
    """Each rule broken once: a test above must fail."""

    @classmethod
    def setUpClass(cls):
        cls.off = Translated(OFF)

    @classmethod
    def tearDownClass(cls):
        cls.off.close()

    def translated_mutant(self, edits):
        swhd = mutant_swhd(edits)
        try:
            t = Translated(ON, swhd=swhd)
        finally:
            shutil.rmtree(swhd.parent, ignore_errors=True)
        self.addCleanup(t.close)
        self.assertEqual(t.run.returncode, 0, t.log)
        return t

    def caught(self, t, runtime=RUNTIME):
        # WB_SAVED (the title's build) and SAFE_EABI store skipped registers before calls anyway (PPC_WB_SAVED),
        # which hides a missing store
        rs = [against_emit(t), against_off(t, self.off, runtime=runtime)]
        if any(r.returncode != 0 for r in rs):
            return
        # the trusting form (no PPC_WB_SAVED stores, which also store what a call's elision skipped): against the
        # word off in the same form
        rs.append(against_off(t, self.off, extra=TRUST, runtime=runtime))
        if rs[-1].returncode != 0:
            return
        self.fail("the mutant went unnoticed: " + "".join(r.stdout[-800:] for r in rs))

    def test_arguments_not_dirty_at_entry(self):
        # leaflocal: a fast body's arguments taken as already in the register file: no store before a struct-form
        # or indirect callee
        self.caught(self.translated_mutant({"leaflocal.py": [(
            "d_in[0] = set(args) if fast is not None else set()", "d_in[0] = set()")]}))

    def test_r3_not_from_the_pair(self):
        self.caught(self.translated_mutant({"regcc.py": [("r3 = (uint32_t)q_.r3; r4", "r4")]}))

    def test_wrapper_without_r4(self):
        self.caught(self.translated_mutant({"regcc.py": [("c->r[3] = (uint32_t)q_.r3; c->r[4] = (uint32_t)q_.r4;",
                                                          "c->r[3] = (uint32_t)q_.r3;")]}))

    def test_argument_not_passed(self):
        self.caught(self.translated_mutant({"regcc.py": [(
            'args = ", ".join(("r%d" if n in locals_ else "c->r[%d]") % n for n in sorted(args_of(name)))',
            'args = ", ".join([("r%d" if n in locals_ else "c->r[%d]") % n for n in sorted(args_of(name))][:-1] + ["0"])')]}))

    def test_relay_without_the_callers_stores(self):
        # arguments past the callee's parameters that its summary reads: not stored before a fast call
        self.caught(self.translated_mutant({"leaflocal.py": [(
            "store = {r for r in dv if (r not in passed and li >> r & 1)", "store = {r for r in dv if (False)")]}))


    def test_fast_call_stores_too_little(self):
        # r5-r9 the caller reads back after the call (the callee may write them) not stored first
        self.caught(self.translated_mutant({"leaflocal.py": [(
            "or (r not in regcc.RET and md >> r & 1 and lout >> r & 1)}\n                    skip",
            "}\n                    skip")]}))

    def test_entry_check_without_its_spill(self):
        # the runtime's entry checks poll with the arguments only in locals: the poll's round trip loses them
        t = Translated(ON)
        self.addCleanup(t.close)
        mutant = ("-DPPC_ENTER_RC(a,k)=do { if (c->preempt) { swhd_poll(c); PPC_RC_FILL(c, k); } } while (0)",
                  "-DPPC_ENTER_FN_RC(a,k)=do { while (c->preempt) { swhd_poll(c); PPC_RC_FILL(c, k); } } while (0)")
        r = against_off(t, self.off, extra=("-DWII_SWHD_WB_SAVED",) + mutant)
        self.assertNotEqual(r.returncode, 0, "the mutant went unnoticed: " + r.stdout[-2000:])
        self.assertEqual(against_off(t, self.off).returncode, 0)  # and the real header passes the same check


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class RegccNoinlineMutantTest(unittest.TestCase):
    """(kirbyregccfix) regcc.py's NOINLINE rule broken once: a check above must fail."""

    def mutant(self, edits, words=ON):
        swhd = mutant_swhd(edits)
        try:
            t = Translated(words, swhd=swhd)
        finally:
            shutil.rmtree(swhd.parent, ignore_errors=True)
        self.addCleanup(t.close)
        self.assertEqual(t.run.returncode, 0, t.log)
        return t

    @unittest.skipUnless(GCC_A64, "needs devkitA64 GCC (DEVKITA64_GCC=.../aarch64-none-elf-gcc)")
    def test_no_noinline(self):
        t = self.mutant({"regcc.py": [('NOINLINE = "__attribute__((noinline)) "', 'NOINLINE = ""')]})
        self.assertTrue(any("cannot tail-call" in e for e in gcc_a64_errors(t)))

    def test_targets_without_musttail_too(self):
        t = self.mutant({"regcc.py": [(" and _TAIL_FAST_NAME.search(_body(funcs[where[n]], n))", "")]})
        self.assertNotEqual(noinline_rule_errors(t), [])

    def test_hot_files_left_out(self):
        with tempfile.TemporaryDirectory() as lists:
            hot = Path(lists) / "hot.txt"
            plain = Translated(OFF)  # (every function start, callees too, as RegccTest's hot list)
            plain.close()
            hot.write_text("".join("%08X\n" % a for a in plain.starts))
            t = self.mutant({"fork_passes.py": [("for gs in (files, hot_files):", "for gs in (files,):")]},
                            {**ON, "WII_SWHD_HOT_LIST": str(hot)})
        self.assertNotEqual(noinline_rule_errors(t), [])

    def test_caller_marked(self):
        # the calling body marked instead of its musttail target
        t = self.mutant({"regcc.py": [("marked.add(n)", "marked.add(_BODY_DEF.search(text).group(2))")]})
        self.assertNotEqual(noinline_rule_errors(t), [])


if __name__ == "__main__":
    unittest.main()

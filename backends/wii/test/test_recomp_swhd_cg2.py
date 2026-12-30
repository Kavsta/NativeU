# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""Codegen round 2 of SWHD's translation: the words WII_SWHD_PS_BYVALUE, WII_SWHD_GQR_STATIC and WII_SWHD_JT_SWITCH
(recomp/translate/swhd_wii.py, swhd_gqr.py, swhd_tables.py; runtime/swhd/swhd_ppc.h).

- Programs with switch statements and with GQR0 changing under them (by themselves, in a callee, in an interrupt taken
  at a loop turn), run against emit.py's code and against SWHD's translation without the words
  (test/c/swhd_differential.c), and mutants of both passes.
- Which tables are taken and which are left alone; the words off leave the output as it was.
The paired-single accessors have their own (test_swhd_psq.py).

Everything here is synthetic: nothing comes from a disc."""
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
sys.path.insert(0, str(HERE))
import test_recomp_swhd as base  # noqa: E402

RUNTIME, TRANSLATE, SWHD = base.RUNTIME, base.TRANSLATE, base.SWHD
TABLES = 0x80180000
WORDS = {"WII_SWHD_NONLEAF_SP": "1", "WII_SWHD_PS_BYVALUE": "1", "WII_SWHD_GQR_STATIC": "1", "WII_SWHD_JT_SWITCH": "1"}


# ---- programs ----

def cmplwi(a, r, n):
    a.word(10 << 26 | r << 16 | n)


def rlwinm(a, d, s, sh, mb, me):
    a.word(21 << 26 | s << 21 | d << 16 | sh << 11 | mb << 6 | me << 1)


def lwzx(a, d, x, y):
    a.word(base.x31(d, x, y, 23))


def table_address(a, r):
    """lis/addi of the program's table (a.table: 0x100 bytes for each)."""
    low = a.table & 0xFFFF
    a.word(15 << 26 | r << 21 | (a.table >> 16) + (low >> 15))
    a.addi(r, r, low)


def dispatch(a, r=3, limit=5, count=None, form="lwzx", check=True, target="default"):
    """The compilers' switch on register r (0 to limit)."""
    if check:
        cmplwi(a, r, limit)
        a.conditional(12, 1, target)       # bgt
    table_address(a, 5)
    if form == "lwzx":
        rlwinm(a, 0, r, 2, 0, 29)
        lwzx(a, 0, 5, 0)
    elif form == "same register":          # the index doesn't survive
        rlwinm(a, r, r, 2, 0, 29)
        lwzx(a, r, 5, r)
        a.word(base.x31(r, 0, r, 444))     # mr r0, r
    else:                                  # add, lwz
        rlwinm(a, 0, r, 2, 0, 29)
        a.word(base.x31(5, 5, 0, 266))
        a.word(base.word_d(32, 0, 5, 0))
    a.move_to_special(9, 0)
    a.word(0x4E800420)


def cases(a, names, limit=5):
    a.cases = names
    a.tables = [(a.table, names)]


def switch_simple(a):
    rlwinm(a, 3, 3, 0, 29, 31)             # 0 to 7: two of them outside
    dispatch(a)
    a.label("a"); a.addi(4, 4, 1); a.branch("end")
    a.label("b"); a.addi(4, 4, 2)          # falls into c
    a.label("c"); a.addi(4, 4, 40); a.branch("end")
    a.label("d"); a.word(base.x31(4, 4, 4, 266)); a.blr()
    a.label("default"); a.li(4, -1)
    a.label("end"); a.word(base.word_d(36, 4, 6, 0))
    a.word(base.x31(3, 4, 4, 444)); a.blr()
    cases(a, ["a", "b", "c", "d", "b", "default"])


def switch_loop(a, form="lwzx"):
    # a walk over bytes, a call in one case, another jumping back above the switch
    a.enter()
    a.word(base.word_d(36, 31, 1, 8))      # stw r31, 8(r1)
    a.li(31, 20)
    a.label("top")
    a.word(base.word_d(34, 3, 6, 0))       # lbz r3, 0(r6)
    a.addi(6, 6, 1)
    a.label("again")
    a.addi(31, 31, -1)
    a.word(11 << 26 | 31 << 16)            # cmpwi r31, 0
    a.conditional(4, 1, "done")            # ble
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a, form=form)
    a.label("a"); a.addi(4, 4, 3); a.branch("top")
    a.label("b"); a.branch("helper", 1); a.branch("top")
    a.label("c"); a.addi(3, 4, 1); a.branch("again")
    a.label("default"); a.addi(4, 4, 7); a.branch("top")
    a.label("done")
    a.word(base.x31(4, 3, 4, 444))         # mr r3, r4
    a.word(base.word_d(32, 31, 1, 8))
    a.leave()
    a.label("helper"); a.addi(4, 4, 11); a.word(base.x31(3, 4, 4, 266)); a.blr()
    cases(a, ["a", "b", "top", "c", "b", "a"])
    a.functions = ["helper"]


def switch_overwritten(a):
    switch_loop(a, "same register")


def switch_add(a):
    rlwinm(a, 3, 3, 0, 29, 31)
    cmplwi(a, 3, 4)
    a.conditional(4, 0, "default")         # bge
    dispatch(a, check=False, form="add")
    a.label("a"); a.li(3, 5); a.blr()
    a.label("b"); a.li(3, 6); a.blr()
    a.label("default"); a.li(3, 9); a.blr()
    cases(a, ["b", "a", "b", "b"])


def switch_nested(a):
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a)
    a.label("a"); a.addi(4, 4, 1); a.blr()
    a.label("b")
    rlwinm(a, 3, 4, 0, 30, 31)             # 0 to 3
    first, a.table = a.table, a.table + 0x80
    dispatch(a, limit=2)
    a.table = first
    a.label("x"); a.li(3, 77); a.blr()
    a.label("y"); a.li(3, 78); a.branch("a")
    a.label("default"); a.li(3, 1); a.blr()
    a.tables = [(first, ["a", "b", "b", "a", "default", "b"]), (first + 0x80, ["x", "y", "x"])]


def refused_called(a):
    # a case that is a function as well
    a.enter()
    rlwinm(a, 3, 3, 0, 29, 31)
    a.branch("b", 1)
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a)
    a.label("a"); a.addi(4, 4, 1); a.leave()
    a.label("default"); a.li(3, 1); a.leave()
    a.label("b"); a.addi(3, 3, 3); a.blr()
    cases(a, ["a", "a", "b", "a", "b", "a"])
    a.functions = ["b"]


def refused_unchecked(a):
    # the bounds check looks at another register
    rlwinm(a, 3, 3, 0, 29, 31)
    cmplwi(a, 4, 5)
    a.conditional(12, 1, "default")
    dispatch(a, check=False)
    a.label("a"); a.li(3, 5); a.blr()
    a.label("default"); a.li(3, 9); a.blr()
    cases(a, ["a"] * 6 + ["default"] * 2)


def refused_joined(a):
    # another path arrives between the check and the jump
    rlwinm(a, 3, 3, 0, 29, 31)
    cmplwi(a, 4, 9)
    a.conditional(12, 2, "inside")         # beq
    cmplwi(a, 3, 5)
    a.conditional(12, 1, "default")
    a.label("inside")
    dispatch(a, check=False)
    a.label("a"); a.li(3, 5); a.blr()
    a.label("default"); a.li(3, 9); a.blr()
    cases(a, ["a"] * 6 + ["default"] * 2)


def refused_outside(a):
    # another function jumps to a case
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a)
    a.label("a"); a.li(3, 5); a.blr()
    a.label("b"); a.addi(3, 4, 5); a.blr()
    a.label("default"); a.li(3, 9); a.blr()
    a.label("other"); a.li(4, 3); a.branch("b")
    cases(a, ["a", "b", "a", "a", "b", "a"])
    a.functions = ["other"]


def kept_middle(a):
    # jumps into the middle of another function, at a word SWHD has no translation for (as in the games'
    # exception vectors): SWHD's entry there has no function of emit.py's to be kept in
    cmplwi(a, 3, 8)
    a.conditional(12, 0, "middle")         # blt
    a.li(3, 4)
    a.blr()
    a.label("other")
    a.li(3, 2)
    a.label("middle")
    a.li(4, 2)
    a.word(19 << 26 | 569 << 1)
    a.blr()
    a.functions = ["other"]


def psq(op, f, r, offset, w=0, i=0):
    return op << 26 | f << 21 | r << 16 | w << 15 | i << 12 | offset & 0xFFF


def psq_l(*x, **k):
    return psq(56, *x, **k)


def psq_st(*x, **k):
    return psq(60, *x, **k)


def merge(d, x, y):                        # ps_merge10: no arithmetic, so NaNs compare bit for bit in memory
    return 4 << 26 | d << 21 | x << 16 | y << 11 | 592 << 1


def gqr_leaf(a):
    for i in range(4):
        a.word(psq_l(i, 3, 8 * i, w=i == 3))
    a.word(psq_l(5, 3, 40, i=1))
    a.word(merge(4, 0, 1))
    a.word(merge(6, 2, 5))
    a.word(4 << 26 | 7 << 21 | 0 << 16 | 1 << 11 | 21 << 1)  # ps_add f7, f0, f1
    a.word(psq_st(4, 4, 0))
    a.word(psq_st(6, 4, 8))                # (what came through GQR1 is in here)
    a.word(psq_st(4, 4, 16, w=1))
    a.word(psq_st(7, 4, 20, i=2))
    a.word(psq(57, 1, 3, 48))              # psq_lu
    a.word(psq(61, 1, 4, 32))              # psq_stu
    a.word(4 << 26 | 2 << 21 | 0 << 16 | 3 << 11 | 6 << 1)   # psq_lx f2, 0, r3
    a.word(4 << 26 | 2 << 21 | 0 << 16 | 4 << 11 | 7 << 1)   # psq_stx f2, 0, r4
    a.blr()


def mtgqr0(a, s):
    a.move_to_special(912, s)


def gqr_call(a):
    # saved registers through GQR0 around calls that change it
    a.enter()
    a.word(psq_st(31, 1, 8))
    for i in range(3):
        a.word(psq_l(i, 3, 8 * i))
    a.word(base.x31(3, 31, 3, 444))        # mr r31, r3 (a callee-saved register held over the calls)
    a.branch("change", 1)
    for i in range(3):
        a.word(psq_st(i, 31, 32 + 8 * i))
    a.branch("change", 1)
    a.branch("change", 1)
    for i in range(3):
        a.word(psq_l(i + 1, 31, 8 * i))
    a.word(psq_l(31, 1, 8))
    a.leave()
    a.label("change")
    a.word(base.word_d(32, 5, 4, 0))       # lwz r5, 0(r4)
    a.addi(4, 4, 4)
    rlwinm(a, 5, 5, 0, 29, 15)             # any types and the load's scale
    mtgqr0(a, 5)
    a.blr()
    a.functions = ["change"]


def gqr_own(a):
    # the function's own mtspr, in a loop
    rlwinm(a, 4, 4, 0, 30, 31)
    a.addi(4, 4, 1)
    a.move_to_special(9, 4)
    a.label("top")
    a.word(psq_l(1, 3, 0))
    a.word(psq_l(2, 3, 8))
    a.word(psq_st(2, 3, 16))
    a.word(psq_st(1, 3, 24))
    a.word(base.word_d(32, 5, 3, 4))       # lwz r5, 4(r3)
    mtgqr0(a, 5)
    a.word(psq_l(1, 3, 32))
    a.word(psq_l(2, 3, 40))
    a.word(psq_st(2, 3, 48))
    a.addi(3, 3, 8)
    a.conditional(16, 0, "top")            # bdnz
    a.blr()


def gqr_loop(a):
    # nothing here changes it: only an interrupt at a loop turn can
    a.li(5, 6)
    a.move_to_special(9, 5)
    a.label("top")
    for i in range(3):
        a.word(psq_l(i, 3, 8 * i))
    for i in range(3):
        a.word(psq_st(i, 3, 24 + 8 * i))
    a.addi(3, 3, 8)
    a.conditional(16, 0, "top")
    a.word(psq_l(1, 3, 0))
    a.blr()


def gqr_switch_loop(a):
    # both: a loop closed by the switch itself, with accesses in its cases
    a.li(7, 12)
    a.label("top")
    a.word(psq_l(1, 6, 0))
    a.word(psq_l(2, 6, 8))
    a.addi(7, 7, -1)
    cmplwi(a, 7, 0)
    a.conditional(12, 2, "default")        # beq
    a.word(psq_st(1, 6, 16))
    a.word(psq_st(2, 6, 24))
    a.word(base.word_d(34, 3, 6, 3))       # lbz r3, 3(r6)
    a.addi(6, 6, 4)
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a)
    a.label("a"); a.word(psq_st(2, 6, 0)); a.branch("top")
    a.label("default"); a.li(3, 1); a.blr()
    cases(a, ["top", "a", "top", "a", "top", "top"])


PROGRAMS = [switch_simple, switch_loop, switch_overwritten, switch_add, switch_nested,
            refused_called, refused_unchecked, refused_joined, refused_outside,
            gqr_leaf, gqr_call, gqr_own, gqr_loop, gqr_switch_loop, kept_middle]
START = {program.__name__: 0x80200000 + i * 0x1000 for i, program in enumerate(PROGRAMS)}
SWITCHES = {"switch_simple": 1, "switch_loop": 1, "switch_overwritten": 1, "switch_add": 1, "switch_nested": 2,
            "gqr_switch_loop": 1}  # tables taken; none of the others'
GQR = {"gqr_leaf", "gqr_call", "gqr_own", "gqr_loop", "gqr_switch_loop"}  # a body without GQR0's test


def build(folder, programs=None):
    """A DOL with the programs and their tables, emit.py's part file for it, the function starts, the table words.
    programs: [(program, start)] (PROGRAMS at START by default)."""
    from emit import emit_function, function_name, localize
    from functions import walk
    from test_recomp_differential import Assembler, FakeProgram
    words, starts, table_words = {}, set(), {}
    for index, (program, start) in enumerate(programs or [(x, START[x.__name__]) for x in PROGRAMS]):
        a = Assembler(start)
        a.table, a.tables, a.functions = TABLES + 0x100 * index, [], []
        program(a)
        words.update(a.finish())
        starts |= {start} | {a.labels[f] for f in a.functions}
        for address, names in a.tables:
            table_words.update({address + 4 * k: a.labels[n] for k, n in enumerate(names)})
    starts |= set(table_words.values())  # as functions.py finds them: data that points at code
    lo, hi = min(words), max(words) + 4
    text = b"".join(struct.pack(">I", words.get(x, 0x60000000)) for x in range(lo, hi, 4))
    data_words = max(table_words) + 4 - TABLES
    data = b"".join(struct.pack(">I", table_words.get(x, 0)) for x in range(TABLES, TABLES + data_words, 4))
    header = bytearray(0x100)
    for at, value in ((0, 0x100), (72, lo), (144, len(text)), (28, 0x100 + len(text)), (72 + 28, TABLES),
                      (144 + 28, len(data)), (0xE0, lo)):
        struct.pack_into(">I", header, at, value)
    dol = Path(folder) / "main.dol"
    dol.write_bytes(bytes(header) + text + data)
    program = FakeProgram(words)
    program.is_code = lambda address: address in words
    generated = Path(folder) / "recomp/build-T/generated"
    generated.mkdir(parents=True)
    (Path(folder) / "recomp/runtime").symlink_to(RUNTIME)
    (generated / "functions.h").write_text(f'#include "{RUNTIME / "cpu.h"}"\n' + "".join(f"void {function_name(x)}(void);\n" for x in sorted(starts)))
    parts = [localize(emit_function(program, x, walk(program, x)[0], starts)[0]) for x in sorted(starts)]
    (generated / "part0000.c").write_text('#include "functions.h"\n' + "\n".join(parts) + "\n")
    shutil.copytree(generated, Path(folder) / "emit")
    return dol, generated, sorted(starts), table_words


class Translated:
    def __init__(self, words, change=None, programs=None, args=()):
        """The programs translated with these words; change: {file of recomp/translate: [(old, new)]} (a mutant);
        programs: build()'s; args: more of swhd_wii.py's arguments."""
        self.folder = Path(tempfile.mkdtemp())
        self.dol, self.generated, self.starts, self.table_words = build(self.folder, programs)
        translate = TRANSLATE
        if change:
            translate = self.folder / "translate"
            shutil.copytree(TRANSLATE, translate, ignore=shutil.ignore_patterns("__pycache__"))
            for name, edits in change.items():
                text = (translate / name).read_text()
                for old, new in edits:
                    assert text.count(old) >= 1, old
                    text = text.replace(old, new, 1)
                (translate / name).write_text(text)
        clean = {k: v for k, v in os.environ.items() if not k.startswith("WII_SWHD_")}
        self.run = subprocess.run([sys.executable, str(translate / "swhd_wii.py"), str(self.dol), str(self.generated),
                                   "--swhd", str(SWHD), *args], capture_output=True, text=True, timeout=600,
                                  env={**clean, "WWHD_RECOMP_JOBS": "1", **words})
        self.log = self.run.stdout[-3000:] + self.run.stderr[-3000:]

    def text(self):
        return "".join(p.read_text() for p in sorted(self.generated.glob("swhd_code_*.c")))

    def function(self, address):
        m = re.search(r"^void s_%08X\(Cpu\* __restrict c\) \{\n.*?^\}\n" % address, self.text(), re.S | re.M)
        return m.group(0) if m else ""  # (one kept in emit.py's form)

    def has(self):
        return {int(x, 16) for x in re.findall(r"^void s_([0-9A-F]{8})\(Cpu\* __restrict c\) \{", self.text(), re.M)}

    def close(self):
        shutil.rmtree(self.folder, ignore_errors=True)


def compare(on, off=None, extra=(), states=120):
    """Runs the programs of `on` against emit.py's code, or against `off` (another translation of them) with a poll at
    every loop turn. Returns the driver's result."""
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        sources = [HERE / "c/swhd_differential.c", on.folder / "emit/part0000.c"]
        flags = [f"-I{on.generated}", f"-I{RUNTIME}", "-DSWHD_RANDOM_GQR0", f'-DSWHD_CASES="{folder / "cases.h"}"',
                 "-DSWHD_TABLES", "-DSWHD_TEST_NO_ROUND25", *extra]

        def side(t, prefix):
            build_folder = folder / prefix
            build_folder.mkdir()
            for path in [*t.generated.glob("swhd_code_*.c"), *t.generated.glob("swhd_*.h")]:
                text = path.read_text().replace("../../runtime/", f"{RUNTIME}/")
                if off is not None:
                    text = re.sub(r"PPC_ENTER(_FN)?\([^;]*\);", "c->preempt = 1;", text)
                    text = re.sub(r"\bs_([0-9A-F]{8}(?:_orig)?)\b", prefix + r"_\1", text)
                (build_folder / path.name).write_text(text)
            present = t.has()
            # What a translation has no function for keeps emit.py's: reached through dispatch, as in a title.
            bridge = ['#include "swhd_funcs.h"', '#include "swhd/swhd_glue.h"'] + [
                "void f_%08x(void);\nvoid %s_%08X(Cpu* c) { swhd_cr_out(c); f_%08x(); swhd_cr_in(c); }" % (x, prefix, x, x)
                for x in t.starts if x not in present]
            hooks = sorted(set(re.findall(r"^void hook_([0-9A-F]{8})\(Cpu\* c\);", (t.generated / "swhd_funcs.h").read_text(), re.M)))
            bridge += ["void f_%s(void);\n__attribute__((weak)) void hook_%s(Cpu* c) { swhd_cr_out(c); f_%s(); swhd_cr_in(c); }"
                       % (x.lower(), x, x.lower()) for x in hooks]
            (build_folder / "bridge.c").write_text("\n".join(bridge) + "\n")
            return [*sorted(build_folder.glob("swhd_code_*.c")), build_folder / "bridge.c"]

        objects = []

        def compile_side(files, name):
            for i, path in enumerate(files):
                out = folder / f"{name}{i}.o"
                subprocess.run(["clang", "-c", str(path), f"-I{path.parent}", *base.FLAGS, *flags, "-o", str(out)],
                               check=True, capture_output=True, text=True)
                objects.append(str(out))

        prefix = "s" if off is None else "on"
        compile_side(side(on, prefix), "on")
        head = "".join("void f_%08x(void); void %s_%08X(Cpu*);\n" % (x, prefix, x) for x in on.starts)
        ours = "f_%08x"
        if off is not None:
            compile_side(side(off, "off"), "off")
            flags.append("-DSWHD_ON_OFF")
            head += "".join("void off_%08X(Cpu*);\nstatic void first_%08x(void) { swhd_cr_in(&cpu); off_%08X(&cpu); swhd_cr_out(&cpu); }\n"
                            % (x, x, x) for x in on.starts)
            head += "static const PpcFunc off_functions[] = {%s};\n" % ", ".join("off_%08X" % x for x in on.starts)
            ours = "first_%08x"
        rows = ",\n".join(("{0x%08xu, " + ours + ", %s_%08X}") % (x, x, prefix, x) for x in on.starts)
        (folder / "cases.h").write_text(
            "static const struct { uint32_t address, value; } table_words[] = {\n" +
            ",\n".join("{0x%08xu, 0x%08xu}" % x for x in sorted(on.table_words.items())) + "};\n" + head +
            "static const Case cases[] = {\n" + rows + "};\nstatic const int case_count = %d;\n" % len(on.starts))
        out = folder / "driver"
        r = subprocess.run(["clang", *map(str, sources), *objects, *base.FLAGS, *flags, "-lm", "-o", str(out)],
                           capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(r.stderr[-3000:])
        return subprocess.run([str(out), str(states)], capture_output=True, text=True, timeout=300,
                              env={**os.environ, "SWHD_DIFF_UNCOMPARED": "1"})


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class ProgramsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.off = Translated({"WII_SWHD_NONLEAF_SP": "1"})
        cls.on = Translated(WORDS)
        # each word alone, and all three without NONLEAF_SP (registers in the Cpu struct where there are calls)
        cls.arms = {w: Translated({"WII_SWHD_NONLEAF_SP": "1", w: "1"}) for w in list(WORDS)[1:]}
        cls.arms["struct"] = Translated({w: "1" for w in list(WORDS)[1:]})
        # the hot list's layout and inline copies of small leaves, by several workers as a title is translated
        cls.lists = tempfile.TemporaryDirectory()
        hot = Path(cls.lists.name) / "hot.txt"
        hot.write_text("".join("%08X\n" % a for a in cls.on.starts))
        cls.arms["hot"] = Translated({**WORDS, "WII_SWHD_HOT_LIST": str(hot), "WWHD_RECOMP_JOBS": "4"})
        cls.arms["all"] = cls.on

    @classmethod
    def tearDownClass(cls):
        for t in [cls.off, *cls.arms.values()]:
            t.close()
        cls.lists.cleanup()

    def check(self, r, name=""):
        self.assertEqual(r.returncode, 0, name + r.stdout[-4000:] + r.stderr[-2000:])
        self.assertGreater(int(re.search(r"states compared (\d+)", r.stdout).group(1)), 100 * len(PROGRAMS), name + r.stdout[-2000:])
        never = {int(x, 16) for x in re.findall(r"^([0-9a-f]{8}) never compared", r.stdout, re.M)}
        self.assertFalse(never & set(START.values()), r.stdout[-3000:])

    def test_translated(self):
        for name, t in [("off", self.off), *self.arms.items()]:
            self.assertEqual(t.run.returncode, 0, name + t.log)
        self.assertIn("9 found, 7 in their functions", self.on.run.stdout)

    def test_same_results_as_emit(self):
        for name, t in self.arms.items():
            for extra in ((), ("-DWII_SWHD_MEM_INLINE",)):
                with self.subTest(arm=name, extra=extra):
                    self.check(compare(t, extra=extra), name)

    def reference(self, name):
        """What an arm is compared with under polls: a case merged into its function polls at the loop turn that reaches
        it and no longer as a function entered, so an arm with switches is compared with switches alone."""
        return self.arms["WII_SWHD_JT_SWITCH"] if name in ("all", "struct", "hot") else self.off

    def test_same_results_as_without_the_words(self):
        # with a poll at every loop turn, some of which leave another GQR0 behind: as many polls on both sides
        for name, t in self.arms.items():
            if name != "WII_SWHD_JT_SWITCH":
                with self.subTest(arm=name):
                    self.check(compare(t, self.reference(name)), name)

    def test_tables_taken(self):
        for name, start in START.items():
            text = self.on.function(start)
            self.assertEqual(len(re.findall(r"\bswitch \(", text.split("G_ENTRY: ")[0])), SWITCHES.get(name, 0), name + text)
            self.assertNotIn("switch (", self.off.function(start))
        self.assertIn("switch (c->ctr)", self.on.function(START["switch_overwritten"]))  # the index was overwritten
        self.assertRegex(self.on.function(START["switch_simple"]), r"case 1: case 4: if \(c->ctr == 0x[0-9A-F]{8}u\) goto L_[0-9A-F]{8}; break;")
        self.assertRegex(self.on.function(START["switch_simple"]), r"\} c->pc = c->ctr; .*MUSTTAIL return PPC_IJUMP\(c\)\(c\);")
        self.assertRegex(self.on.function(START["switch_loop"]), r"PPC_LOOP\(\); switch")  # one case goes back

    def test_cases_keep_a_function(self):
        # a case is no function of SWHD's form any more, but its address still leads to emit.py's
        merged = (self.off.has() - self.on.has()) & set(self.on.starts)
        self.assertGreater(len(merged), 10)
        kept = (self.on.generated / "swhd_kept.c").read_text()
        for address in merged:
            self.assertIn("void f_%08x(void)" % address, kept)
            self.assertNotIn("s_%08X" % address, "".join(p.read_text() for p in self.on.generated.glob("swhd_glue_*.c")))

    def test_kept_functions_are_emits(self):
        for name, t in [("off", self.off), *self.arms.items()]:
            self.assertIn("ppc_unimplemented(", t.text(), name)  # (kept_middle does what it's for)
            glue = "".join(p.read_text() for p in t.generated.glob("swhd_glue_*.c"))
            hooks = {int(x, 16) for x in re.findall(r"^void hook_([0-9A-F]{8})\(Cpu\* c\) \{[^\n]*; f_", glue, re.M)}
            self.assertLessEqual(hooks, set(t.starts), name)

    def test_gqr0_bodies(self):
        for name, start in START.items():
            text = self.on.function(start)
            self.assertEqual("G_ENTRY" in text, name in GQR, text)
            if name in GQR:
                first, second = text.split("G_ENTRY: PPC_COLD_LABEL;")
                self.assertNotRegex(first, r"psq_\w+\(c, [^;]*, 0\);")
                self.assertIn("psq_load_plain", first)
                self.assertNotIn("_plain", second)
        leaf = self.on.function(START["gqr_leaf"]).split("G_ENTRY: PPC_COLD_LABEL;")[0]
        self.assertEqual(leaf.count("PPC_CHECK_GQR0("), 1)  # once, on entry
        self.assertRegex(leaf, r"psq_load_l\(c, [^;]*, 1\);")  # GQR1 keeps its test
        call = self.on.function(START["gqr_call"]).split("G_ENTRY: PPC_COLD_LABEL;")[0]
        self.assertEqual(call.count("PPC_CHECK_GQR0("), 3)  # entry, and two of the three calls: nothing reads between two

    def test_gqr0_leaves_a_native_rows_two_functions_alone(self):
        # A native row (wii_nativelib.py) writes the game's code and its own wrapper as one text: two functions. Two
        # bodies over "the function's locals" would cross from one into the other (it did not compile, kirbyengine2).
        sys.path.insert(0, str(HERE.parent / "recomp/translate"))
        import swhd_gqr
        single = self.off.function(START["gqr_leaf"]).strip("\n")
        self.assertNotEqual(swhd_gqr.transform(single), single)
        both = single + "\nvoid wrapper(Cpu* __restrict c) {\n    row(c);\n}"
        self.assertEqual(swhd_gqr.transform(both), both)

    def test_words_off_change_nothing(self):
        text = self.off.text() + (self.off.generated / "swhd_funcs.h").read_text()
        for mark in ("_plain", "GQR0", "PS_BYVALUE", "JT_SWITCH", "switch ("):
            self.assertNotIn(mark, text)

    MUTANTS = {
        "case address not compared": {"swhd_tables.py": [('goto = "if (c->ctr == 0x%08Xu) goto L_%08X; break;"', 'goto = "if (0x%08Xu) goto L_%08X; break;"')]},
        "cases shifted by one": {"swhd_tables.py": [('" ".join("case %d:" % k', '" ".join("case %d:" % (k + 1)'), ('"if (c->ctr == 0x%08Xu) goto', '"if (0x%08Xu) goto')]},
        "no poll at a switch that goes back": {"swhd_tables.py": [('back = "PPC_LOOP(); " if', 'back = "" if')]},
        "GQR0 not looked at on entry": {"swhd_gqr.py": [('if addresses[0] in needed else []', 'if 0 else []')]},
        "GQR0 not looked at after a call": {"swhd_gqr.py": [('return bool(_WRITES_GQR0.search(s)) or any(m.group(1) not in _QUIET for m in _USES_CPU.finditer(s))',
                                                             'return bool(_WRITES_GQR0.search(s))')]},
        "GQR0 not looked at after its own mtspr": {"swhd_gqr.py": [("return bool(_WRITES_GQR0.search(s)) or any(", "return any(")]},
        "GQR0 not looked at after a poll": {"swhd_gqr.py": [("if m.group(1) in needed else m.group(0), s)", "if 0 else m.group(0), s)"),
                                                            ('if "PPC_LOOP()" in _LOOP_GOTO.sub("", s) and', "if 0 and"),
                                                            ('if s.startswith(_LOOP + "switch (") and', "if 0 and")]},
        "the second body resumes one instruction late": {"swhd_gqr.py": [
            ('resumed.add(after[address])\n                looks += 1\n                s += " PPC_CHECK_GQR0(G_%s);" % after[address]',
             'late = after[after[address]] or after[address]\n                resumed.add(late)\n                looks += 1\n'
             '                s += " PPC_CHECK_GQR0(G_%s);" % late')]},
        "the second body jumps into the first": {"swhd_gqr.py": [('re.sub(r"\\bgoto L_", "goto G_", statement)', "statement")]},
        "GQR1 taken for GQR0": {"swhd_gqr.py": [('([^;]*?), 0\\);")', '([^;]*?), [01]\\);")')]},
    }

    def test_mutants_are_caught(self):
        survived = []
        for name, change in self.MUTANTS.items():
            t = Translated(WORDS, change)
            try:
                self.assertEqual(t.run.returncode, 0, name + t.log)
                if not compare(t).returncode and not compare(t, self.reference("all")).returncode:
                    survived.append(name)
            finally:
                t.close()
        self.assertEqual(survived, [])

    def test_strictness_mutants_are_caught(self):
        # The code a loosely recognised table gives stays right (the address is compared), so what these change is
        # which tables are taken: test_tables_taken's counts.
        for name, change in {
            "the compared register isn't the index": [("ctr[2] not in bounds", "not bounds"), ("bounds[index]", "max(bounds.values())")],
            "paths that join are ignored": [("if a in resets:", "if 0:")],
            "a called case is taken": [("if not hard.intersection(t.cases)}", "}"), ("if hard.intersection(between):", "if 0:")],
            "jumps from outside are ignored": [("left = grow(left)", "pass")],
        }.items():
            with self.subTest(name=name):
                t = Translated(WORDS, {"swhd_tables.py": change})
                try:
                    taken = re.search(r"found, (\d+) in their", t.run.stdout)
                    self.assertEqual(t.run.returncode, 0, t.log)
                    self.assertNotEqual(taken.group(1), "7", t.log)
                finally:
                    t.close()


def row_switch(a, offset=0):
    # a native row's code with what each word takes: accesses through GQR0 (GQR_STATIC; PS_BYVALUE: psq loads) and a
    # switch (JT_SWITCH), whose cases cut the row's function (the row's span goes on through them), as in Kirby's
    # GXSetVtxDesc / GXInitTexObj
    a.word(psq_l(1, 6, offset))
    a.word(psq_l(2, 6, 8))
    a.word(psq_st(1, 7, 0))
    a.word(psq_st(2, 7, 8))
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a)
    a.label("a"); a.word(psq_st(1, 7, 16)); a.li(3, 5); a.blr()
    a.label("b"); a.word(psq_st(2, 7, 24)); a.li(3, 6); a.blr()
    a.label("default"); a.li(3, 9); a.blr()
    cases(a, ["a", "b", "a", "b", "default", "a"])


def plain_switch(a):
    row_switch(a, 16)  # the same code with another shape: no row, so the words take it


def switch_around(a):
    # a row between a switch and its cases, entered by its address only: the cases going back into the switch's
    # function would take the row's start with them
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a)
    a.label("row")
    for i in range(4):
        a.word(psq_l(i, 6, 8 * i))
    for i in range(4):
        a.word(psq_st(i, 7, 8 * i))
    a.addi(3, 3, 1)
    a.addi(4, 4, 2)
    a.addi(5, 5, 3)
    a.blr()
    a.label("a"); a.li(3, 5); a.blr()
    a.label("b"); a.li(3, 6); a.blr()
    a.label("default"); a.li(3, 9); a.blr()
    cases(a, ["a", "b", "a", "b", "default", "a"])
    a.functions = ["row"]


def row_before_cases(a):
    # a row whose function ends where a switch's first case starts, the switch further on: the cases going back into
    # their function would make the row's function run on through them
    for i in range(4):
        a.word(psq_l(i, 6, 8 * i))
    for i in range(4):
        a.word(psq_st(i, 7, 8 * i))
    a.addi(3, 3, 1)
    a.addi(4, 4, 2)
    a.addi(5, 5, 3)
    a.branch("dispatch")
    a.label("a"); a.li(3, 5); a.blr()
    a.label("b"); a.li(3, 6); a.blr()
    a.label("dispatch")
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a)
    a.label("default"); a.li(3, 9); a.blr()
    cases(a, ["a", "b", "a", "b", "a", "a"])


def row_cases_spanned(a):
    # a row's switch (left alone) whose cases another switch, in one of those cases, spans: that one going back into
    # its function would take a case of the row's switch with it
    first = a.table
    for i in range(4):
        a.word(psq_l(i, 6, 40 + 8 * i))
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a)
    a.label("c1"); a.li(3, 1); a.blr()
    a.label("c2")
    rlwinm(a, 3, 4, 0, 29, 31)
    a.table = first + 0x80
    dispatch(a)
    a.table = first
    a.label("d1"); a.li(3, 2); a.blr()
    a.label("c3"); a.li(3, 3); a.blr()
    a.label("d2"); a.li(3, 4); a.blr()
    a.label("default"); a.li(3, 9); a.blr()
    a.tables = [(first, ["c1", "c2", "c3", "c1", "c2", "c3"]), (first + 0x80, ["d1", "d2", "d1", "d2", "d1", "d2"])]


def switch_past_row(a):
    # a switch whose first case starts one word past the word right after a row: nothing of the row's: taken
    for i in range(4):
        a.word(psq_l(i, 6, 64 + 8 * i))
    for i in range(4):
        a.word(psq_st(i, 7, 64 + 8 * i))
    a.addi(3, 3, 1)
    a.addi(4, 4, 2)
    a.addi(5, 5, 3)
    a.blr()
    a.label("next"); a.branch("dispatch")  # a function of one word
    a.label("a"); a.li(3, 5); a.blr()
    a.label("b"); a.li(3, 6); a.blr()
    a.label("dispatch")
    rlwinm(a, 3, 3, 0, 29, 31)
    dispatch(a)
    a.label("default"); a.li(3, 9); a.blr()
    cases(a, ["a", "b", "a", "b", "a", "a"])
    a.functions = ["next"]


ROW_AT = 0x80300000
ROW_PROGRAMS = [(row_switch, ROW_AT), (gqr_leaf, ROW_AT + 0x1000), (plain_switch, ROW_AT + 0x2000),
                (switch_around, ROW_AT + 0x3000), (row_before_cases, ROW_AT + 0x4000),
                (row_cases_spanned, ROW_AT + 0x5000), (switch_past_row, ROW_AT + 0x6000)]


def assembled(program, start):
    from test_recomp_differential import Assembler
    a = Assembler(start)
    a.table, a.tables, a.functions = TABLES, [], []
    program(a)
    words = a.finish()
    return [words[x] for x in sorted(words)], a


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class NativeRowsTest(unittest.TestCase):
    """The codegen words leave a native row's site as the row's shape (wii_nativelib.py) knows it: Kirby's GX rows with a
    switch went MISSING with WII_SWHD_JT_SWITCH, whose cases made the function longer than the row's words."""

    @classmethod
    def row_edit(cls):
        sys.path.insert(0, str(TRANSLATE))
        import wii_nativelib
        rows = []
        words, a = assembled(row_switch, ROW_AT)
        first = (a.labels["a"] - ROW_AT) // 4  # the function as SWHD cuts it at the first case; the span: all of it
        rows.append('Row("test_switch_row", %d, 0x%08X, span=(%d, 0x%08X), body=BODY)' % (
            *wii_nativelib.shape(words[:first], ROW_AT), *wii_nativelib.shape(words, ROW_AT)))
        words, _ = assembled(gqr_leaf, ROW_AT + 0x1000)
        rows.append('Row("test_leaf_row", %d, 0x%08X, body=BODY)' % wii_nativelib.shape(words, ROW_AT + 0x1000))
        words, a = assembled(switch_around, ROW_AT + 0x3000)
        at, end = a.labels["row"], a.labels["a"]
        cut = words[(at - ROW_AT - 0x3000) // 4:(end - ROW_AT - 0x3000) // 4]
        rows.append('Row("test_between_row", %d, 0x%08X, body=BODY)' % wii_nativelib.shape(cut, at))
        words, a = assembled(row_before_cases, ROW_AT + 0x4000)
        rows.append('Row("test_before_cases_row", %d, 0x%08X, body=BODY)' % wii_nativelib.shape(
            words[:(a.labels["a"] - ROW_AT - 0x4000) // 4], ROW_AT + 0x4000))
        words, a = assembled(row_cases_spanned, ROW_AT + 0x5000)
        cls.spanned = a.labels
        rows.append('Row("test_spanned_row", %d, 0x%08X, body=BODY)' % wii_nativelib.shape(
            words[:(a.labels["c1"] - ROW_AT - 0x5000) // 4], ROW_AT + 0x5000))
        words, a = assembled(switch_past_row, ROW_AT + 0x6000)
        cls.past = a.labels
        assert a.labels["a"] == a.labels["next"] + 4
        rows.append('Row("test_past_row", %d, 0x%08X, body=BODY)' % wii_nativelib.shape(
            words[:(a.labels["next"] - ROW_AT - 0x6000) // 4], ROW_AT + 0x6000))
        cls.first = first
        cls.expected = {"test_switch_row": ROW_AT, "test_leaf_row": ROW_AT + 0x1000, "test_between_row": at,
                        "test_before_cases_row": ROW_AT + 0x4000, "test_spanned_row": ROW_AT + 0x5000,
                        "test_past_row": ROW_AT + 0x6000}
        return ("BATCHES = tuple(", 'BODY = "    %%(game)s(c); return;\\n"\nROWS += [%s]\nBATCHES = tuple(' % ", ".join(rows))

    @classmethod
    def translate(cls, words, edits=()):
        return Translated(words, {"wii_nativelib.py": [cls.edit, *edits]}, ROW_PROGRAMS, ["--native-profile", str(cls.profile)])

    @classmethod
    def setUpClass(cls):
        cls.edit = cls.row_edit()
        cls.lists = tempfile.TemporaryDirectory()
        cls.profile = Path(cls.lists.name) / "native.txt"
        cls.profile.write_text("nativelib on\n" + "".join("%08X %s\n" % (x, n) for n, x in cls.expected.items()))
        cls.off = cls.translate({"WII_SWHD_NONLEAF_SP": "1"})
        cls.arms = {w: cls.translate({"WII_SWHD_NONLEAF_SP": "1", w: "1"}) for w in list(WORDS)[1:]}
        cls.arms["all"] = cls.translate(WORDS)

    @classmethod
    def tearDownClass(cls):
        for t in [cls.off, *cls.arms.values()]:
            t.close()
        cls.lists.cleanup()

    def placed(self, t):
        self.assertEqual(t.run.returncode, 0, t.log)
        return sorted(re.findall(r"/\* wii_nativelib row (\w+) at ([0-9A-F]{8}) \*/", t.text()))

    def game(self, t, address):
        m = re.search(r"void s_%08X_game\(Cpu\* __restrict c\) \{\n.*?^\}\n" % address, t.text(), re.S | re.M)
        return m.group(0) if m else ""

    def test_rows_placed_with_the_words(self):
        self.assertEqual(self.placed(self.off), sorted((n, "%08X" % x) for n, x in self.expected.items()))
        self.assertGreater(self.first, 12)  # (a row of its own words, not only its exact ones)
        for name, t in self.arms.items():
            with self.subTest(arm=name):
                self.assertEqual(self.placed(t), self.placed(self.off))  # placement count and places as without
                self.assertNotIn("MISSING", t.run.stdout)
                for at in self.expected.values():  # the text the rows were matched on, as without the words
                    self.assertTrue(self.game(t, at))
                    self.assertEqual(self.game(t, at), self.game(self.off, at))

    def test_words_still_take_the_rest(self):
        on = self.arms["all"]
        other = on.function(ROW_AT + 0x2000)
        self.assertIn("switch (", other)
        self.assertIn("G_ENTRY: PPC_COLD_LABEL;", other)
        self.assertIn("psq_load_plain", other)
        self.assertNotIn("switch (", self.off.function(ROW_AT + 0x2000))
        self.assertIn("#define WII_SWHD_PS_BYVALUE 1", (on.generated / "swhd_funcs.h").read_text())
        self.assertIn("7 found, 2 in their functions", on.run.stdout)  # plain_switch's and switch_past_row's
        self.assertIn("4 left alone in native rows", on.run.stdout)
        self.assertNotIn("switch (", on.text().split("void s_%08X_game" % ROW_AT)[1].split("\n}\n")[0])

    def test_a_row_turned_off_leaves_its_switch_to_the_word(self):
        t = self.translate({**WORDS, "WII_RECOMP_NATIVELIB_OFF": "test_switch_row"})
        try:
            self.assertEqual([n for n, _ in self.placed(t)], ["test_before_cases_row", "test_between_row", "test_leaf_row",
                                                             "test_past_row", "test_spanned_row"])
            self.assertIn("switch (", t.function(ROW_AT))
            self.assertIn("3 left alone in native rows", t.run.stdout)
        finally:
            t.close()

    def test_cases_of_a_rows_switch_stay_functions(self):
        # the row's switch is left alone, so its cases are still entered by address: none may go into another function
        # (the switch spanning one of them stays an indirect jump instead)
        on = self.arms["all"]
        for case in ("c1", "c2", "c3"):
            self.assertIn(self.spanned[case], on.has(), case)
        self.assertNotIn("switch (", on.function(self.spanned["c2"]))

    def test_a_switch_one_word_past_a_row_is_taken(self):
        on = self.arms["all"]
        self.assertIn("switch (", on.function(self.past["next"]))
        self.assertNotIn(self.past["a"], on.has())
        self.assertIn(("test_past_row", "%08X" % (ROW_AT + 0x6000)), self.placed(on))

    def test_words_alone_place_as_many(self):
        # each word alone: the switch was the one that cost the rows; the others keep them too
        counts = {name: len(self.placed(t)) for name, t in self.arms.items()}
        self.assertEqual(counts, {name: len(self.placed(self.off)) for name in self.arms})
        self.assertEqual(len(self.placed(self.off)), 6)


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class TablesTest(unittest.TestCase):
    def test_targets(self):
        sys.path.insert(0, str(TRANSLATE))
        import copy
        import swhd_tables
        first = swhd_tables.Targets([0x80001000, 0x80001040, 0x80002000])
        for t in (first, copy.copy(first)):  # as SWHD reads (address, count): address + 4 * k
            self.assertEqual([t + 4 * k for k in range(3)], [0x80001000, 0x80001040, 0x80002000])
        self.assertEqual(int(first), 0x80001000)


if __name__ == "__main__":
    unittest.main()

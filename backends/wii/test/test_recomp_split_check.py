"""The split check (runtime/split_check.c, tools/split_report.py) on a made-up program with a known set of conflicts.

The record must hold exactly that set, and each deliberate fault put into the logging must be noticed.
"""
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
TOOLS = HERE.parent / "recomp/tools"
sys.path.insert(0, str(TOOLS))
import split_report

OTHERS = [RUNTIME / name for name in ("dispatch.c", "interp.c", "quantized.c", "modules.c", "profile.c")]
FLAGS = ["-w", "-O1", "-fwrapv", "-fno-strict-aliasing", "-DWII_RECOMP_SPLIT_CHECK", f"-I{RUNTIME}", f"-I{HERE}", f"-I{HERE / 'c'}", "-lm"]
DATA = 0x00180000
A, B, HANDLER = 0x80100200, 0x80100300, 0x80100600
# test_split_check.c's words, and what each is between the two functions.
FLOW, ANTI, OUTPUT, RESTORED, BYTES, SCRATCH, BOTH_READ, HANDLED, SAME, MOVED = 0, 4, 8, 12, 20, 24, 28, 40, 48, 256
EXPECTED = {("flow", DATA + FLOW, 15), ("anti", DATA + ANTI, 15), ("output", DATA + OUTPUT, 15), ("restored", DATA + RESTORED, 15),
            ("output", DATA + SCRATCH, 15), ("restored", DATA + SAME, 15), ("flow", DATA + MOVED, 15)}
MUTANTS = {
    "locked cache transfers not logged": ("if (spr == SPR_DMA_LOW) note_transfer(pc, cpu.r[d_of(word)]);", ""),
    "reads not logged": ("word->exposed |= exposed;", ""),
    "a part's own writes don't hide its reads": ("mask & (uint8_t)~word->written", "mask"),
    "writes not logged": ("word->written |= mask;", ""),
    "whole words, not bytes": ("uint8_t mask = (uint8_t)(((1u << here) - 1) << lane);", "uint8_t mask = 15;"),
    "values before not kept": (".before = rd32(physical | 0x80000000u)", ".before = 0"),
    "marks never close": ("if (marks != run->marks) {", "if (0) {"),
    "tail calls end a mark early": ("(depth > 0 && run->frames[depth - 1].back != target) depth--;\n      if (depth > 0) {",
                                    "(depth > 0 && run->frames[depth - 1].back != target) depth--;\n      if (depth > 0) { depth = depth > 1 ? depth - 1 : depth;"),
    "a handler counted in the part it interrupts": ("run->is_interrupt = 1, run->depth", "run->is_interrupt = 0, run->depth"),
    "no slice of its own after an interrupt": ("if (current != run) slice_next(run);", ""),
    "pipe not logged": ("pipe_count += stored_bytes(word, pipe_bytes + pipe_count);", ""),
    "a store's size wrong": ("case 38: case 39: bytes = 1;", "case 38: case 39: bytes = 4;"),
    "quantized sizes wrong": ("(w ? 1 : 2)", "2"),
}


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class SplitCheck(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        self.record, self.piped = self.folder / "record", self.folder / "piped"

    def run_program(self, source=RUNTIME / "split_check.c", flags=(), setting=""):
        """Builds and runs the made-up program. Returns its output, or None if it failed."""
        program, settings = self.folder / "program", self.folder / "settings"
        subprocess.run(["clang", str(HERE / "c/test_split_check.c"), str(source), *map(str, OTHERS), *FLAGS, *flags, "-o", str(program)],
                       check=True, capture_output=True, text=True)
        settings.write_text("anchor 80100100\nnative 80100700\nnative 80100800\nfunc 80100200\nfunc 80100300\n"
                            f"burst 0 2\nout {self.record}\n{setting}")
        try:
            result = subprocess.run([str(program)], capture_output=True, text=True, timeout=60,
                                    env={"WII_RECOMP_SPLIT_CHECK": str(settings), "PIPED": str(self.piped)})
        except subprocess.TimeoutExpired:
            return None
        return result.stdout if result.returncode == 0 and result.stdout.endswith("ok\n") else None

    def problem(self):
        """What the record says that it shouldn't, or None."""
        slices = split_report.read_record(self.record)
        if {one.picture for one in slices} != {1, 2}:
            return "pictures"
        for picture in (1, 2):
            here = [one for one in slices if one.picture == picture and not one.is_interrupt]
            a, b = (split_report.Part([one for one in here if one.under("func", at)]) for at in (A, B))
            found = {(name, address, mask) for name, address, mask, _, _ in split_report.conflicts(a, b)
                     if split_report.class_of(address, [], a, b) != "own stack"}
            if found != EXPECTED:
                return f"conflicts {sorted(found ^ EXPECTED)}"
            if DATA + HANDLED in a.words or DATA + HANDLED in b.words:
                return "the handler's write in a part"
            if a.words[DATA + BOTH_READ][:3] != [15, 15, 0]:
                return "a read"
            if [key[0] for key in a.events] != [7, 7, 3] or [key[0] for key in b.events] != [1]:
                return "events"
            if (a.instructions, b.instructions) != (42, 26):
                return f"instructions {a.instructions} {b.instructions}"
        handled = [one for one in slices if one.is_interrupt]
        if len(handled) != 1 or [row[0] for row in handled[0].words] != [DATA + HANDLED]:
            return "the handler"
        if b"".join(one.pipe for one in slices) != self.piped.read_bytes():
            return "pipe bytes"
        return None

    def test_the_known_conflicts_and_no_others(self):
        self.assertIsNotNone(self.run_program(flags=["-fsanitize=undefined", "-fno-sanitize-recover=all"]))
        self.assertIsNone(self.problem())

    def test_handlers_off(self):
        self.assertIsNotNone(self.run_program(setting="handlers off\n"))
        self.assertEqual([one for one in split_report.read_record(self.record) if one.is_interrupt], [])
        self.assertEqual(self.problem(), "the handler")  # And nothing else: that check comes after the parts'.

    def test_each_fault_is_noticed(self):
        text = (RUNTIME / "split_check.c").read_text()
        for name, (old, new) in MUTANTS.items():
            with self.subTest(name):
                self.assertEqual(text.count(old), 1)
                source = self.folder / "split_check.c"
                source.write_text(text.replace(old, new))
                self.record.unlink(missing_ok=True)
                self.assertTrue(self.run_program(source) is None or self.problem(), "not noticed")

    def test_the_report(self):
        self.assertIsNotNone(self.run_program())
        report = [sys.executable, str(TOOLS / "split_report.py"), str(self.record)]
        text = subprocess.run([*report, "--a", "func:80100200", "--b", "func:80100300"], check=True, capture_output=True, text=True).stdout
        self.assertEqual(text.count("  flow      MEM1                     8 bytes"), 2, text)
        self.assertEqual(text.count("a->b MEM1"), 4, text)
        self.assertNotIn("b->a", text)
        self.assertIn("b: register read at 80100344, cc002000: 1", re.sub(" +", " ", text))
        tree = subprocess.run([*report, "--tree"], check=True, capture_output=True, text=True).stdout
        self.assertIn("func 80100200 -> 80100200: 1.0 times, 42 instructions a picture", tree)

    def slice(self, side, *words):
        one = split_report.Slice()
        one.marks, one.words = [("func", side, 0, 0, 0)], [(*word, 0x1000 + side, 0x2000 + side) for word in words]
        return one

    def in_time(self, *slices):
        return split_report.flows_in_time(slices, lambda one: one.marks[0][1])

    def test_parts_that_take_turns(self):
        writes = lambda side, before, after: self.slice(side, (0x40, 0, 0, 15, before * 0x01010101, after * 0x01010101))
        reads = lambda side, value: self.slice(side, (0x40, 15, 15, 0, value * 0x01010101, value * 0x01010101))
        # The second side writes between the first side's own write and read: hidden when each is taken as one piece.
        self.assertEqual(self.in_time(writes(0, 1, 2), writes(1, 2, 3), reads(0, 3)), [(1, 0x40, 15, 0x2001, 0x1000)])
        self.assertEqual(self.in_time(writes(0, 1, 2), writes(1, 2, 3), writes(0, 3, 4), reads(0, 4)), [])
        self.assertEqual(self.in_time(writes(0, 1, 2), writes(0, 2, 1), reads(1, 1)), [])  # Put back.
        self.assertEqual(self.in_time(writes(0, 1, 2), reads(1, 2), reads(1, 2)), [(0, 0x40, 15, 0x2000, 0x1001)])
        # Only the byte that changed, and only if it was the one read.
        self.assertEqual(self.in_time(self.slice(0, (0x40, 0, 0, 8, 1, 2)), self.slice(1, (0x40, 1, 1, 0, 2, 2))), [])

    def test_a_record_cut_short_is_refused(self):
        self.assertIsNotNone(self.run_program())
        self.record.write_bytes(self.record.read_bytes()[:-12])
        with self.assertRaises(SystemExit):
            split_report.read_record(self.record)

    def test_an_ordinary_build_has_none_of_it(self):
        built = self.folder / "plain.o"
        subprocess.run(["clang", "-c", str(RUNTIME / "split_check.c"), "-o", str(built)], check=True)
        names = subprocess.run(["nm", str(built)], capture_output=True, text=True).stdout
        self.assertNotIn("split_check", names)
        main = (RUNTIME / "main.c").read_text()
        self.assertRegex(main, r"#ifdef WII_RECOMP_SPLIT_CHECK\n  split_check_arm\(\);[^\n]*\n#endif")


if __name__ == "__main__":
    unittest.main()

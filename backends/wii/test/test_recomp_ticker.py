# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""The deadline ticker (NX_WII_TICK_DEADLINE=1: runtime/interrupts.c, runtime/swhd/swhd_glue_title.h).

A synthetic guest program with every kind of interrupt source runs on a clock of its own with the word off and on
(test/c/test_tick_deadline.c): the same interrupts, in the same order, at the same checks; each source alone no later
than a tick; what has no deadline within the floor. Mutants of the runtime must each be caught. Then the real ticker
thread with a second thread raising signals, under TSan. The counts are checks and requests, not speed."""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
TIMED = ("vi", "audio", "dsp", "gx", "disc", "net", "ai", "timer")
TICK, STRETCH, FLOOR = 250.0, 21.0, 1000.0  # Microseconds: a tick, the program's longest way to a function entry, the floor.

# (what breaks, file, text, replacement)
MUTANTS = [
    ("vi left out", "interrupts.c", "due = earlier(UINT64_MAX, vi_next_due(now));", "due = UINT64_MAX;"),
    ("graphics left out", "interrupts.c", "  due = earlier(due, graphics_next_due());\n", ""),
    ("audio left out", "interrupts.c", "  due = earlier(due, audio_next_due());\n", ""),
    ("dsp left out", "interrupts.c", "  due = earlier(due, dsp_next_due());", ""),
    ("disc worker left out", "interrupts.c", "(interrupts_io_busy && interrupts_io_busy()) || ", ""),
    ("interpreter left out", "interrupts.c", "int busy = dsp_interpreting() || ", "int busy = "),
    ("network left out", "interrupts.c", "net_waiting() ||\n", "\n"),
    ("sample counter left out", "interrupts.c", "== AI_COUNTS_TO_INTERRUPT;", "== 99;"),
    ("decrementer left out", "interrupts.c", "return TICK_DECREMENTER;", ";"),
    ("line up left out", "interrupts.c", "if (irq_pending()) return TICK_LINE_UP;", ""),
    ("register writes left out", "interrupts.c", "return TICK_REGISTER_WRITTEN;", ";"),
    ("checks elsewhere left out", "interrupts.c", "return TICK_CHECKED_ELSEWHERE;", ";"),
    ("deadline a tick late", "interrupts.c", "if (now >= due) return", "if (now >= due + TIME_BASE_HZ / 4000) return"),
    ("floor removed", "interrupts.c", "return TICK_FLOOR_REACHED;", "return 0;"),
    ("floor a tick late", "interrupts.c", ">= settled + TICK_FLOOR)", ">= settled + TICK_FLOOR + TIME_BASE_HZ / 2000)"),
    ("signals ask nothing", "interrupts.c", "memory_order_relaxed)) cpu.preempt = 1;", "memory_order_relaxed)) ;"),
    ("nothing settled", "swhd/swhd_glue_title.h", "if (swhd_tick_deadline) swhd_tick_settled();", ""),
    ("condition register not moved for a check", "swhd/swhd_glue_title.h", "  swhd_cr_out(c);\n  poll_interrupts();", "  poll_interrupts();"),
]


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class DeadlineTicker(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory()
        cls.folder = Path(cls.temporary.name)
        cls.program = cls.build(cls.folder / "program")

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    @staticmethod
    def build(out, flags=(), test=HERE, runtime=RUNTIME):
        subprocess.run(["clang", "-w", "-O1", "-fwrapv", *flags, f"-I{runtime}", f"-I{test}", str(test / "c/test_tick_deadline.c"),
                        "-lm", "-lpthread", "-o", str(out)], check=True, capture_output=True, text=True)
        return out

    def run_one(self, program, word, seed, seconds, mode):
        r = subprocess.run([str(program), word, str(seed), str(seconds), mode], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout[-1500:] + r.stderr[-1500:])
        out = r.stdout
        late = {m[1]: (int(m[2]), float(m[3]), float(m[4])) for m in re.finditer(r"^late (\w+) (\d+) most ([\d.]+) mean ([\d.]+)", out, re.M)}
        ticks, sets, polls, unshown = re.search(r"^count ticks (\d+) sets (\d+) polls (\d+) unshown ([\d.]+)", out, re.M).groups()
        return {"events": re.findall(r"^take .*", out, re.M), "late": late, "ticks": int(ticks), "sets": int(sets), "polls": int(polls),
                "unshown": float(unshown), "cr": "cr kept" in out}

    def check(self, program, seconds=4):
        """Everything the word promises; raises AssertionError where it doesn't hold."""
        for mode in ("timed", "switch"):
            for seed in (1, 2, 3):
                off, on = (self.run_one(program, word, seed, seconds, mode) for word in ("off", "on"))
                self.assertGreater(len(off["events"]), 300 * seconds, mode)
                for kind in TIMED:
                    self.assertGreater(off["late"][kind][0], 0, kind)
                self.assertEqual(off["events"], on["events"], f"{mode} {seed}")
                self.assertLess(on["sets"], off["sets"])
                self.assertTrue(on["cr"], "a check saw another condition register than the code's")
                self.assertLessEqual(on["unshown"], FLOOR + STRETCH)
        for kind in TIMED:
            for seed in (1, 2):
                for word in ("off", "on"):
                    count, most, _ = self.run_one(program, word, seed, seconds, kind)["late"][kind]
                    self.assertGreater(count, 50, kind)
                    self.assertLessEqual(most, TICK + STRETCH, f"{kind} alone, word {word}")
        self.assertLessEqual(self.run_one(program, "on", 1, seconds, "interpreted")["late"]["dsp"][1], TICK + STRETCH)
        for seed in (1, 2):  # Alone: only the floor brings it.
            count, most, _ = self.run_one(program, "on", seed, seconds, "input")["late"]["input"]
            self.assertGreater(count, 90 * seconds)
            self.assertLessEqual(most, FLOOR + STRETCH)

    def test_same_interrupts_and_bounds(self):
        self.check(self.program)

    def test_mutants(self):
        for index, (name, file, old, new) in enumerate(MUTANTS):
            with self.subTest(name):
                source = (RUNTIME / file).read_text()
                self.assertEqual(source.count(old), 1, old)
                root = self.folder / f"m{index}"
                runtime = root / "recomp/runtime"
                (runtime / "swhd").mkdir(parents=True)
                for path in [*RUNTIME.glob("*.[ch]"), *RUNTIME.glob("swhd/*.h")]:
                    to = runtime / path.relative_to(RUNTIME)
                    if str(path.relative_to(RUNTIME)) == file or path.parent.name == "swhd":
                        shutil.copy(path, to)
                    else:
                        to.symlink_to(path)
                (runtime / file).write_text(source.replace(old, new))
                (root / "test/c").mkdir(parents=True)
                shutil.copy(HERE / "c/test_tick_deadline.c", root / "test/c")
                shutil.copy(HERE / "harness.h", root / "test")
                program = self.build(root / "program", test=root / "test", runtime=runtime)
                with self.assertRaises(AssertionError, msg=name):
                    self.check(program, seconds=2)

    def test_threads(self):
        """The real ticker and a thread raising signals: every source comes, and TSan sees no race but the ticker's
        looks at the game's own plain variables, which are each one word and looked at again a tick later."""
        suppressions = self.folder / "suppressions"
        suppressions.write_text("".join(f"race:^{name}$\n" for name in
                                        ("cpu", "interrupt_polls", "decrementer_deadline", "decrementer_armed", "hw_registers_written")))
        program = self.build(self.folder / "threads", ["-g", "-fsanitize=thread", "-DREAL_THREADS"])
        r = subprocess.run([str(program)], capture_output=True, text=True, timeout=120,
                           env={**os.environ, "NX_WII_TICK_DEADLINE": "1", "TSAN_OPTIONS": f"suppressions={suppressions}"})
        self.assertNotIn("WARNING: ThreadSanitizer", r.stderr, r.stderr[:3000])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-1500:])

    def test_undefined_behaviour(self):
        program = self.build(self.folder / "ubsan", ["-fsanitize=undefined", "-fno-sanitize-recover=all"])
        self.run_one(program, "on", 5, 2, "switch")

    def test_graphics_signals_ask_for_a_check(self):
        fifo = (RUNTIME / "gx_fifo.c").read_text()
        # Each queued signal (gx_fifo.c's signal_add: a draw done, a token) is followed by the ask.
        for queued in (r"signal_add\(1, 0\);", r"if \(reg == BP_TOKEN\) signal_add\(0, data & 0xffff\);"):
            self.assertRegex(fifo, queued + r"\n\s*interrupts_signal_sent\(\);")
        self.assertRegex(fifo, r"if \(signal_count == 1\) atomic_store\(&signal_next_due, due\);")

    def test_word_is_exactly_1(self):
        glue = (RUNTIME / "swhd/swhd_glue_title.h").read_text()
        self.assertIn('getenv("NX_WII_TICK_DEADLINE");\n  if (!v || strcmp(v, "1")) return;', glue)
        start = glue[glue.index("void wii_swhd_ticker_start(void)"):]
        self.assertLess(start.index("swhd_tick_choose();"), start.index("threadCreate("))


if __name__ == "__main__":
    unittest.main()

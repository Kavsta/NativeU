"""The AX audio programs (recomp/runtime/ax.c), GameCube and Wii, in a small C harness."""
import os
import re
import shutil
import sys
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
FLAGS = ["-w", "-O1", "-fno-strict-aliasing", "-fwrapv", "-fsigned-char", "-ffp-contract=off",
         f"-I{RUNTIME}", f"-I{HERE}", "-lm"]


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class AxPrograms(unittest.TestCase):
    def build(self, folder, *flags):
        program = Path(folder) / "program"
        subprocess.run(["clang", str(HERE / "c/test_ax.c"), str(RUNTIME / "dsp_accelerator.c"), *FLAGS, *flags,
                        "-o", str(program)], check=True, capture_output=True, text=True)
        return program

    def run_program(self, program, *arguments, worker=False, timeout=60, stop_after=None):
        env = {k: v for k, v in os.environ.items() if k not in ("WII_RECOMP_MIX_WORKER", "TEST_AX_STOP_AFTER")}
        if worker:
            env["WII_RECOMP_MIX_WORKER"] = "1"
        if stop_after:
            env["TEST_AX_STOP_AFTER"] = str(stop_after)
        result = subprocess.run([str(program), *arguments], capture_output=True, text=True, timeout=timeout, env=env)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)
        return result

    def test_versions_filters_and_commands(self):
        with tempfile.TemporaryDirectory() as folder:
            program = self.build(folder)
            for worker in (False, True):
                with self.subTest(worker=worker):
                    result = self.run_program(program, worker=worker)
                    self.assertEqual("AX mix on a worker thread" in result.stderr, worker)

    def test_the_mix_worker_writes_the_same_bytes(self):
        """WII_RECOMP_MIX_WORKER: made-up frames of every layout, every byte of memory and mail, worker on and off."""
        with tempfile.TemporaryDirectory() as folder:
            program = self.build(folder)
            outs = [self.run_program(program, "random", "150", worker=w).stdout for w in (False, True)]
        lines = [re.search(r"random: .*", out).group(0) for out in outs]
        self.assertEqual(lines[0], lines[1])
        self.assertIn("gaps 0", lines[0])
        self.assertEqual(re.search(r"worker lists (\d+)", outs[1]).group(1), str(150 * 3))

    def test_the_next_mail_waits_for_the_worker(self):
        """A mail written while the worker still mixes (no mailbox read between) waits for it: the same bytes."""
        with tempfile.TemporaryDirectory() as folder:
            program = self.build(folder)
            plain = self.run_program(program, "random", "60").stdout
            env = dict(os.environ, TEST_AX_NO_COLLECT="1", WII_RECOMP_MIX_WORKER="1")
            rushed = subprocess.run([str(program), "random", "60"], capture_output=True, text=True, timeout=60, env=env)
        self.assertEqual(rushed.returncode, 0, rushed.stdout + rushed.stderr)
        line = lambda out: re.search(r"random: .*", out).group(0)
        self.assertEqual(line(plain), line(rushed.stdout))

    def test_the_exit_stops_the_worker_after_its_list(self):
        """ax_worker_stop (the exit paths): the list in flight is finished, the thread joined, later lists run on the
        caller; the same bytes as the worker off."""
        with tempfile.TemporaryDirectory() as folder:
            program = self.build(folder)
            plain = self.run_program(program, "random", "60").stdout
            stopped = self.run_program(program, "random", "60", worker=True, stop_after=50).stdout
            again = self.run_program(program, "random", "60", worker=False, stop_after=5).stdout  # No worker: nothing to stop.
        line = lambda out: re.search(r"random: .*", out).group(0)
        self.assertEqual(line(plain), line(stopped))
        self.assertEqual(line(plain), line(again))
        self.assertEqual(re.search(r"worker lists (\d+)", stopped).group(1), "50")  # Its 50th was its last.

    @unittest.skipUnless(sys.platform == "darwin" or sys.platform.startswith("linux"), "TSan on macOS or Linux")
    def test_the_mix_worker_under_thread_sanitizer(self):
        with tempfile.TemporaryDirectory() as folder:
            try:
                program = self.build(folder, "-fsanitize=thread", "-g")
            except subprocess.CalledProcessError as error:
                self.skipTest("no thread sanitizer: " + error.stderr[-300:])
            env_extra = {"TSAN_OPTIONS": "halt_on_error=1"}
            os.environ.update(env_extra)
            result = self.run_program(program, "random", "40", worker=True, timeout=300)
            self.assertNotIn("ThreadSanitizer", result.stderr)

    def mix_interrupts(self, folder, *flags):
        program = Path(folder) / "interrupts"
        sources = [RUNTIME / name for name in ("ios.c", "dsp.c", "ax.c", "gx_zones.c", "dsp_accelerator.c")]
        subprocess.run(["clang", str(HERE / "c/test_mix_interrupts.c"), *map(str, sources), *FLAGS, *flags,
                        "-o", str(program)], check=True, capture_output=True, text=True)
        return program

    def test_only_the_games_thread_sends_the_workers_mail_and_interrupts(self):
        """The real hardware.c, ios.c, dsp.c: the worker's mails wait for the game's thread, and no interrupt is lost
        (an IPC reply's, lost, ends every IOS request, the Bluetooth reads too)."""
        with tempfile.TemporaryDirectory() as folder:
            program = self.mix_interrupts(folder)
            for worker in (False, True):
                with self.subTest(worker=worker):
                    self.run_program(program, worker=worker)
                    self.assertIn("never lost", self.run_program(program, "stress", "20000", worker=worker).stdout)

    @unittest.skipUnless(sys.platform == "darwin" or sys.platform.startswith("linux"), "TSan on macOS or Linux")
    def test_the_workers_mail_and_interrupts_under_thread_sanitizer(self):
        with tempfile.TemporaryDirectory() as folder:
            try:
                program = self.mix_interrupts(folder, "-fsanitize=thread", "-g")
            except subprocess.CalledProcessError as error:
                self.skipTest("no thread sanitizer: " + error.stderr[-300:])
            result = self.run_program(program, "stress", "2000", worker=True, timeout=300)
            self.assertNotIn("ThreadSanitizer", result.stderr)


if __name__ == "__main__":
    unittest.main()

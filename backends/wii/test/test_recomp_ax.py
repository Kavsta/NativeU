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

    def run_program(self, program, *arguments, worker=False, timeout=60):
        env = {k: v for k, v in os.environ.items() if k != "WII_RECOMP_MIX_WORKER"}
        if worker:
            env["WII_RECOMP_MIX_WORKER"] = "1"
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


if __name__ == "__main__":
    unittest.main()

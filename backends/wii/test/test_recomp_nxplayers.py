# SPDX-License-Identifier: MPL-2.0
# nxplayers.h (the Switch player assignment shared with swhd-base): its tests as C and as C++, and the mutation check.
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
HEADER_DIR = HERE.parent / "platform/switch/src"


class NxPlayers(unittest.TestCase):
    def run_as(self, compiler, *flags, test="c/test_nxplayers.c"):
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "t"
            subprocess.run([compiler, *flags, f"-I{HEADER_DIR}", f"-I{HERE / 'c/nxfake'}", str(HERE / test), "-o", str(program),
                            "-lm"], check=True, capture_output=True, text=True)
            result = subprocess.run([str(program)], capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout)
            self.assertIn(", 0 failed", result.stdout)

    def test_c(self):
        self.run_as("clang", "-std=c99", "-Wall", "-Werror")

    def test_cpp(self):
        self.run_as("clang++", "-x", "c++", "-std=c++17", "-Wall", "-Werror")

    def test_glue_c(self):  # the libnx glue against a fake libnx (c/nxfake/switch.h)
        self.run_as("clang", "-std=c99", "-Wall", "-Wextra", "-Werror", test="c/test_nxplayers_glue.c")

    def test_glue_cpp(self):
        self.run_as("clang++", "-x", "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", test="c/test_nxplayers_glue.c")

    def test_mutations_killed(self):
        result = subprocess.run([sys.executable, str(HERE / "mutate_nxplayers.py"), str(HEADER_DIR / "nxplayers.h"),
                                 str(HERE / "c/test_nxplayers.c")], capture_output=True, text=True, timeout=600)
        self.assertEqual(result.returncode, 0, result.stdout[-3000:])


if __name__ == "__main__":
    unittest.main()

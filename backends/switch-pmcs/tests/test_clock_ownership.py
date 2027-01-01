"""Exercise clock ownership without touching device clocks."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
HERE = Path(__file__).resolve().parent
class ClockOwnership(unittest.TestCase):
    @unittest.skipUnless(shutil.which("clang++"), "needs clang++")
    def test_ownership_transitions(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "clock"
            include = HERE.parents[1] / "switch-swhd/runtime/src"
            subprocess.run(["clang++", "-std=c++17", "-O1", "-fsanitize=address,undefined",
                            "-I", include, HERE / "check_clock_ownership.cpp", "-o", exe], check=True)
            subprocess.run([exe], check=True)

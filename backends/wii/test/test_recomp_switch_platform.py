"""The Switch platform's host-testable parts (platform/switch/src/nx_portable.c and the guest
window's Horizon branch), compiled with the host's clang and run on synthetic data."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
PLATFORM = HERE.parent / "platform/switch/src"


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class SwitchPlatform(unittest.TestCase):
    def run_harness(self, defines):
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "program"
            subprocess.run(["clang", "-w", "-O1", *defines, f"-I{RUNTIME}", str(HERE / "c/test_switch_platform.c"),
                            str(PLATFORM / "nx_portable.c"), "-o", str(program)], check=True, capture_output=True, text=True)
            result = subprocess.run([str(program), folder], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("all passed", result.stdout)

    def test_portable_parts(self):
        self.run_harness([])

    def test_guest_window_switch_branch(self):
        # guest_memory.h as the Switch build sees it: no fixed address, no mmap.
        self.run_harness(["-D__SWITCH__", "-DSWITCH_WINDOW"])


if __name__ == "__main__":
    unittest.main()

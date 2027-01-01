# SPDX-License-Identifier: MPL-2.0
# boomblox-switch-1231: nxpointer.h (the Switch's Wii Remote pointer) and nxfps.h (the on-screen frame-rate meter),
# their C tests (nxfps also as C++), and their mutation check; (boomblox-nxmeter-1231) nxmeter.h, the throw meter.
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
RUNTIME = HERE.parent / "recomp/runtime"


class NxPointerFps(unittest.TestCase):
    def run_test(self, compiler, flags, test, extra=()):
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "t"
            built = subprocess.run([compiler, *flags, f"-I{RUNTIME}", str(HERE / "c" / test), *[str(RUNTIME / e) for e in extra],
                                    "-o", str(program), "-lm"], capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr[-3000:])
            result = subprocess.run([str(program)], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout[-3000:])
            self.assertTrue(result.stdout.endswith("ok\n"), result.stdout[-3000:])

    def test_pointer_c(self):
        self.run_test("clang", ["-std=c99", "-Wall", "-Wextra", "-Werror", "-O1"], "test_nxpointer.c", ["pad_map.c"])

    def test_meter_c(self):  # (boomblox-nxmeter-1231) nxmeter.h, the throw meter per player, with swing.c
        self.run_test("clang", ["-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-O1"], "test_nxmeter.c",
                      ["swing.c", "pad_map.c"])

    def test_fps_c(self):
        self.run_test("clang", ["-std=c99", "-Wall", "-Wextra", "-Werror", "-O1"], "test_nxfps.c")

    def test_fps_cpp(self):
        self.run_test("clang++", ["-x", "c++", "-std=c++17", "-Wall", "-Werror", "-O1"], "test_nxfps.c")

    def test_mutations_killed(self):
        result = subprocess.run([sys.executable, str(HERE / "mutate_nxpointer.py")], capture_output=True, text=True, timeout=900)
        self.assertEqual(result.returncode, 0, result.stdout[-3000:])


if __name__ == "__main__":
    unittest.main()

"""The Switch platform's host-testable parts (platform/switch/src/nx_portable.c and the guest
window's Horizon branch), compiled with the host's clang and run on synthetic data."""
import shutil
import sys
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

    def test_the_linked_in_title_and_its_markers(self):
        # Mach-O wants weak references that stay undefined named; ELF doesn't.
        undefined = [f"-Wl,-U,_wii_recomp_title_{name}" for name in ("charges", "defers_interrupts", "flat")] \
            if sys.platform == "darwin" else []
        for defines in ([], ["-DDEFERS"], ["-DFLAT"]):
            with tempfile.TemporaryDirectory() as folder:
                program = Path(folder) / "program"
                subprocess.run(["clang", "-w", *defines, f"-I{HERE.parent / 'platform/switch/include'}",
                                str(HERE / "c/test_switch_title_link.c"), str(PLATFORM / "nx_title_link.c"), *undefined,
                                "-o", str(program)], check=True, capture_output=True, text=True)
                result = subprocess.run([str(program)], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, (defines, result.stdout))

    def test_a_constant_window_is_read_once_per_loop(self):
        # WII_RECOMP_CONST_BASE: guest stores no longer force the window's address to be read again.
        source = ('#include "guest_memory.h"\n'
                  "void f(uint32_t *r) { for (int i = 0; i < 8; i++) { GUEST_BASE[r[i] & 0x3fffffff] = (uint8_t)r[i + 8];"
                  " r[i] = *(uint32_t *)(GUEST_BASE + (r[i] & 0x3fffffff)); } }\n")
        loads = {}
        headers = tempfile.TemporaryDirectory()  # The header needs no C library for this: empty stand-ins.
        self.addCleanup(headers.cleanup)
        for name in ("stdio.h", "stdlib.h"):
            (Path(headers.name) / name).write_text("")
        for name, defines in (("plain", []), ("constant", ["-DWII_RECOMP_CONST_BASE"])):
            listing = subprocess.run(["clang", "--target=aarch64-none-elf", "-ffreestanding", "-isystem", headers.name, "-O2",
                                      "-fno-unroll-loops", "-S", "-o", "-", "-D__SWITCH__", *defines, f"-I{RUNTIME}",
                                      "-x", "c", "-"], input=source, check=True, capture_output=True, text=True).stdout
            loads[name] = sum("ldr" in line and "guest_window" in line for line in listing.splitlines())
        self.assertEqual(loads["constant"], 1)
        self.assertGreater(loads["plain"], 1)

    def test_guest_window_switch_branch(self):
        # guest_memory.h as the Switch build sees it: no fixed address, no mmap.
        self.run_harness(["-D__SWITCH__", "-DSWITCH_WINDOW"])


if __name__ == "__main__":
    unittest.main()

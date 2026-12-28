"""The Switch platform's host-testable parts (platform/switch/src/nx_portable.c and the guest
window's Horizon branch), compiled with the host's clang and run on synthetic data."""
import importlib.util
import os
import shutil
import struct
import sys
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
PLATFORM = HERE.parent / "platform/switch/src"
TOOLS = HERE.parent / "platform/switch/tools"
# deko3d.h only (its enums); the backend's console-free logic needs nothing else from devkitPro.
DEKO_INCLUDE = Path(os.environ.get("DEVKITPRO", "/opt/devkitpro")) / "libnx/include"


def load_pack_tool():
    spec = importlib.util.spec_from_file_location("wii_dksh_pack", TOOLS / "wii_dksh_pack.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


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


@unittest.skipUnless(shutil.which("clang") and (DEKO_INCLUDE / "deko3d.h").exists(), "needs clang and devkitPro's deko3d.h")
class DekoLogic(unittest.TestCase):
    """platform/switch/src/gx_deko_logic.c and tools/wii_dksh_pack.py agree, on synthetic shaders."""

    def test_logic_and_pack(self):
        tool = load_pack_tool()
        # Synthetic "DKSH" blobs of odd sizes: the pack only carries bytes.
        entries = {(0x9E3779B97F4A7C15 * (i + 1)) & 0xFFFFFFFFFFFFFFFF: bytes([i + 1]) * (37 + 300 * i) for i in range(7)}
        with tempfile.TemporaryDirectory() as folder:
            pack_path, expected = Path(folder) / "s.dkp", Path(folder) / "expected.txt"
            pack_path.write_bytes(tool.pack(entries))
            expected.write_text("".join(f"{key:016x} {len(blob)} {blob[0]}\n" for key, blob in entries.items()))
            program = Path(folder) / "program"
            subprocess.run(["clang", "-Wall", "-Wextra", "-Wno-unused-parameter", "-O1", "-fsanitize=address,undefined",
                            f"-I{RUNTIME}", "-idirafter", str(DEKO_INCLUDE), str(HERE / "c/test_deko_logic.c"),
                            str(PLATFORM / "gx_deko_logic.c"), str(PLATFORM / "nx_portable.c"), "-o", str(program)],
                           check=True, capture_output=True, text=True)
            result = subprocess.run([str(program), str(pack_path), str(expected)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("all passed", result.stdout)
        printed = dict(line.split(" ", 1) for line in result.stdout.splitlines() if " " in line)
        # The console and the build tool agree on the prefix and on the text keys.
        self.assertEqual(int(printed["prefix"], 16), tool.fnv32(tool.PREFIX.encode()))
        self.assertEqual(int(printed["key-v"], 16), tool.glsl_key(0, b"void main() {}\n"))
        self.assertEqual(int(printed["key-f"], 16), tool.glsl_key(1, b"void main() {}\n"))

    def test_pack_layout(self):
        tool = load_pack_tool()
        data = tool.pack({5: b"abc", 1: b"x" * 300})
        magic, version, count, prefix = struct.unpack_from("<4sIII", data)
        self.assertEqual((magic, version, count, prefix), (b"WDKP", 1, 2, tool.fnv32(tool.PREFIX.encode())))
        (k0, o0, s0), (k1, o1, s1) = struct.unpack_from("<QII", data, 16), struct.unpack_from("<QII", data, 32)
        self.assertEqual((k0, s0, k1, s1), (1, 300, 5, 3))  # Sorted by key.
        self.assertEqual((o0 % 256, o1 % 256), (0, 0))
        self.assertEqual(data[o0:o0 + s0], b"x" * 300)
        self.assertEqual(data[o1:o1 + s1], b"abc")


if __name__ == "__main__":
    unittest.main()

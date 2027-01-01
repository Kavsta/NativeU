"""The Switch platform's host-testable parts (platform/switch/src/nx_portable.c and the guest
window's Horizon branch), compiled with the host's clang and run on synthetic data."""
import importlib.util
import os
import re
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
        undefined = [f"-Wl,-U,_{name}" for name in ("wii_recomp_title_charges", "wii_recomp_title_defers_interrupts",
                                                    "wii_recomp_title_flat", "wii_recomp_title_yoshi_mem",
                                                    "wii_recomp_title_cpu_crb_at", "wii_entry_watch", "wii_entry_skip",
                                                    "wii_entry_hook_profile", "wii_entry_extra_profile")] if sys.platform == "darwin" else []
        for defines in ([], ["-DDEFERS"], ["-DFLAT"], ["-DENTRY"]):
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


def load_prof_tool():
    spec = importlib.util.spec_from_file_location("wii_prof", TOOLS / "wii_prof.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


NM = """0000000000000000 a __start__
0000000000001000 T svcWaitSynchronization
0000000000001010 T svcSleepThread
0000000000002000 T hw_write
0000000000002400 t feed_stream
0000000000003000 T f_80012340
0000000000003800 T f_80045670
0000000000004000 D some_data
"""
# Threads: game (0), gx (1). Offsets are ELF addresses (__start__ is 0).
SAMPLES = """YEXPPROFT1 2
game
gx
base 7100000000
0 3010 3804 g80045674 g80001000
0 3020 3804 g80045674
0 2004 2410 3010 g80012344
0 2008 3010 3014
0 1004 3010
1 1014 x10
1 2404
"""


class ProfileTable(unittest.TestCase):
    """tools/wii_prof.py: the sampler's text file named from nm's symbols (synthetic data)."""

    def setUp(self):
        self.tool = load_prof_tool()

    def test_parse_reads_tags_base_and_frames(self):
        tags, base, records = self.tool.parse(SAMPLES)
        self.assertEqual(tags, ["game", "gx"])
        self.assertEqual(base, 0x7100000000)
        self.assertEqual(records[0], (0, [("p", 0x3010), ("p", 0x3804), ("g", 0x80045674), ("g", 0x80001000)]))
        self.assertEqual(records[5], (1, [("p", 0x1014), ("x", 0x10)]))

    def test_parse_refuses_damaged_files(self):
        for text in ("", "YEXPPROFT2 1\na\nbase 0\n", "YEXPPROFT1 1\na\n", "YEXPPROFT1 1\na\nbase 0\n1 10\n",
                     "YEXPPROFT1 1\na\nbase 0\n0 zz\n", "YEXPPROFT1 1\na\nbase 0\n0 g\n"):
            with self.assertRaises(self.tool.Bad, msg=text):
                self.tool.parse(text)

    def test_symbols_take_text_only_and_the_start(self):
        symbols = self.tool.Symbols(NM)
        self.assertEqual(symbols.name(0x3010), "f_80012340")
        self.assertEqual(symbols.name(0x37ff), "f_80012340")
        self.assertEqual(symbols.name(0x3800), "f_80045670")
        self.assertEqual(symbols.name(0x4010), "f_80045670")  # Data isn't a function: the last one before.
        moved = self.tool.Symbols(NM.replace("0000000000000000 a __start__", "0000000000001000 a __start__"))
        self.assertEqual(moved.name(0x2010), "f_80012340")  # Offsets count from __start__.

    def test_summary_splits_waits_and_ranks_self_inside_and_guest(self):
        tags, _, records = self.tool.parse(SAMPLES)
        text = self.tool.summarise(tags, records, self.tool.Symbols(NM), top=30, ms_per_picture=40.0)
        lines = text.splitlines()
        self.assertIn("thread game: 5 samples, 20.0 % waiting in the kernel, 4 busy", lines)
        self.assertIn("thread gx: 2 samples, 50.0 % waiting in the kernel, 1 busy", lines)
        game = lines[lines.index("thread game: 5 samples, 20.0 % waiting in the kernel, 4 busy"):lines.index("thread gx: 2 samples, 50.0 % waiting in the kernel, 1 busy")]
        self_part = game[game.index("  self (where the pc was):") + 1:game.index("  inside (any frame):")]
        # 2 of 4 busy samples in f_80012340, 2 in hw_write; 40 ms a picture over 4 busy samples = 10 ms each.
        self.assertEqual(self_part[0], "     50.00 %       2   20.00 ms/picture  f_80012340 (guest 80012340)")
        self.assertEqual(self_part[1], "     50.00 %       2   20.00 ms/picture  hw_write")
        inside = game[game.index("  inside (any frame):") + 1:game.index("  under the guest return address:")]
        self.assertEqual(inside[0], "    100.00 %       4   40.00 ms/picture  f_80012340 (guest 80012340)")
        under = game[game.index("  under the guest return address:") + 1:]
        self.assertEqual(under[0], "     50.00 %       2   20.00 ms/picture  guest 80045674")
        self.assertIn("     25.00 %       1   10.00 ms/picture  guest 80012344", under)
        self.assertIn("     25.00 %       1   10.00 ms/picture  (no guest frame)", under)
        gx = lines[lines.index("thread gx: 2 samples, 50.0 % waiting in the kernel, 1 busy"):]
        self.assertIn("    100.00 %       1  feed_stream", gx)  # No ms for threads other than the game's.

    def test_swhd_bodies_are_named_as_guest_code(self):
        self.assertEqual(self.tool.label("s_80045670"), "s_80045670 (guest 80045670)")
        self.assertEqual(self.tool.label("f_80045670"), "f_80045670 (guest 80045670)")
        for other in ("s_8004567", "s_80045670x", "s_8004567g", "f_8004567A", "hw_write", "sub_80045670"):
            self.assertEqual(self.tool.label(other), other)

    def test_one_thread_and_top(self):
        tags, _, records = self.tool.parse(SAMPLES)
        text = self.tool.summarise(tags, records, self.tool.Symbols(NM), thread="gx", top=1)
        self.assertNotIn("thread game", text)
        with self.assertRaises(self.tool.Bad):
            self.tool.summarise(tags, records, self.tool.Symbols(NM), thread="sound")
        text = self.tool.summarise(tags, records, self.tool.Symbols(NM), thread="game", top=1)
        self.assertEqual(sum(1 for line in text.splitlines() if "%" in line and "samples" not in line), 3)

    def test_log_line_gives_ms_and_the_command_line_runs(self):
        log = "prof: 20 samples in 20.0 s (260 pictures), 0 failed (last 0), paused 9.0 us a sample (worst 40 us); game thread 63.5 ms of processor a picture\n"
        self.assertEqual(self.tool.ms_from_log(log), 63.5)
        self.assertIsNone(self.tool.ms_from_log("nothing"))
        with tempfile.TemporaryDirectory() as folder:
            paths = {name: Path(folder) / name for name in ("s.txt", "nm.txt", "log.txt")}
            paths["s.txt"].write_text(SAMPLES)
            paths["nm.txt"].write_text(NM)
            paths["log.txt"].write_text(log)
            result = subprocess.run([sys.executable, "-I", str(TOOLS / "wii_prof.py"), str(paths["s.txt"]), "--nm", str(paths["nm.txt"]),
                                     "--log", str(paths["log.txt"]), "--thread", "game"], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("31.75 ms/picture  hw_write", result.stdout)  # 63.5 / 4 busy * 2.
            self.assertIn("15.88 ms/picture  feed_stream", result.stdout)
            paths["s.txt"].write_text("nope\n")
            result = subprocess.run([sys.executable, "-I", str(TOOLS / "wii_prof.py"), str(paths["s.txt"]), "--nm", str(paths["nm.txt"])],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)
            self.assertIn("not a YEXPPROFT1 file", result.stderr)

    def test_each_thread_has_its_own_ms_line(self):
        # kirbyhw8slow: the sampler logs every sampled thread's ms; the gx table is scaled by the gx line.
        log = ("prof: 20 samples in 20.0 s (260 pictures), 0 failed (last 0), paused 9.0 us a sample (worst 40 us); game thread 63.5 ms of processor a picture\n"
               "prof: thread game 63.5 ms of processor a picture\nprof: thread gx 20.0 ms of processor a picture\n"
               "prof: thread sound output 1.5 ms of processor a picture\n")
        self.assertEqual(self.tool.thread_ms_from_log(log), {"game": 63.5, "gx": 20.0, "sound output": 1.5})
        old = log.splitlines()[0] + "\n"  # hw8: the game thread's number alone.
        self.assertEqual(self.tool.thread_ms_from_log(old), {"game": 63.5})
        self.assertIsNone(self.tool.thread_ms_from_log("nothing"))
        tags, _, records = self.tool.parse(SAMPLES)
        text = self.tool.summarise(tags, records, self.tool.Symbols(NM), thread="gx", ms_per_picture={"game": 63.5, "gx": 20.0})
        self.assertIn("    100.00 %       1   20.00 ms/picture  feed_stream", text.splitlines())  # 1 busy gx sample = all 20 ms.
        text = self.tool.summarise(tags, records, self.tool.Symbols(NM), thread="gx", ms_per_picture=63.5)
        self.assertIn("    100.00 %       1  feed_stream", text.splitlines())  # A bare number is the game thread's only.
        with tempfile.TemporaryDirectory() as folder:
            paths = {name: Path(folder) / name for name in ("s.txt", "nm.txt", "log.txt")}
            paths["s.txt"].write_text(SAMPLES)
            paths["nm.txt"].write_text(NM)
            paths["log.txt"].write_text(log)
            result = subprocess.run([sys.executable, "-I", str(TOOLS / "wii_prof.py"), str(paths["s.txt"]), "--nm", str(paths["nm.txt"]),
                                     "--log", str(paths["log.txt"]), "--thread", "gx"], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("20.00 ms/picture  feed_stream", result.stdout)


class BenchZones(unittest.TestCase):
    """tools/wii_bench_summary.py: zone lines with and without kirbyengine1's game and mix zones."""

    def test_old_and_new_zone_lines(self):
        spec = importlib.util.spec_from_file_location("wii_bench_summary", TOOLS / "wii_bench_summary.py")
        tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(tool)
        old = tool.zone_values("zones game 1.000 ring-full 2.000 handed 0.500 idle 3.000 audio 4.000 | gx parse 5.000 idle 6.000")
        self.assertEqual(old, {"game": 1.0, "ring-full": 2.0, "handed": 0.5, "idle": 3.0, "audio": 4.0, "gx-parse": 5.0, "gx-idle": 6.0})
        new = tool.zone_values("zones game 1.000 audio 4.000 pipe 7.000 disc 0.250 irq 2.500 | gx parse 5.000 yield 1.500 idle 6.000"
                               " | mix run 3.000 wait 9.000")
        self.assertEqual(new["pipe"], 7.0)
        self.assertEqual(new["irq"], 2.5)
        self.assertEqual(new["gx-yield"], 1.5)
        self.assertEqual(new["gx-idle"], 6.0)
        self.assertEqual(new["mix-run"], 3.0)
        self.assertEqual(new["mix-wait"], 9.0)
        self.assertNotIn("gx-run", new)
        for zone in ("pipe", "disc", "irq", "mix-run", "mix-wait"):
            self.assertIn(zone, tool.ZONES)


class ProfileRanges(unittest.TestCase):
    """tools/wii_prof.py --ranges (kirbyengine1 step 0): the game thread's busy samples by guest address range."""

    def setUp(self):
        self.tool = load_prof_tool()

    def test_samples_go_to_the_innermost_guest_function_then_the_ranges(self):
        tags, _, records = self.tool.parse(SAMPLES)
        symbols = self.tool.Symbols(NM)
        # Every busy game sample has f_80012340 on its host stack (pc or under hw_write): all in "lib".
        text = self.tool.split_by_ranges(tags, records, symbols, self.tool.parse_ranges("lib=80012000-80013000,game=80045000-80046000"),
                                         "game", {"game": 40.0})
        lines = text.splitlines()
        self.assertEqual(lines[0], "split of thread game by guest range: 4 busy samples")
        self.assertIn("  100.00 %       4   40.00 ms/picture  lib", lines)
        self.assertIn("    0.00 %       0    0.00 ms/picture  game", lines)
        # A range that ends where the function starts takes nothing (hi is exclusive); first match wins.
        text = self.tool.split_by_ranges(tags, records, symbols, self.tool.parse_ranges("x=80000000-80012340,y=80012340-80012341,z=80012340-80013000"))
        self.assertIn("  100.00 %       4  y", text.splitlines())
        self.assertIn("    0.00 %       0  z", text.splitlines())
        # The gx thread's busy sample has no translated frame and no guest return: runtime.
        text = self.tool.split_by_ranges(tags, records, symbols, [], "gx")
        self.assertIn("  100.00 %       1  (runtime, no guest code)", text.splitlines())

    def test_bad_ranges_and_threads_are_refused(self):
        for bad in ("lib", "lib=1-", "lib=2-1", "lib=1-1", "a b=1-2", "lib=123456789-1234567890"):
            with self.assertRaises(self.tool.Bad, msg=bad):
                self.tool.parse_ranges(bad)
        tags, _, records = self.tool.parse(SAMPLES)
        with self.assertRaises(self.tool.Bad):
            self.tool.split_by_ranges(tags, records, self.tool.Symbols(NM), [], "sound")
        self.assertEqual(self.tool.parse_ranges(" a=10-20 , b=20-30,"), [("a", 0x10, 0x20), ("b", 0x20, 0x30)])


class PackNames(unittest.TestCase):
    """wii_dksh_pack.py takes the console's run-folder names (glsl_<key>.<v|f>.glsl) as well (kirbyhw8slow)."""

    def test_run_folder_names(self):
        tool = load_pack_tool()
        self.assertEqual(tool.text_name("2e6ae62b1c0ddca5.f.glsl"), "2e6ae62b1c0ddca5")
        self.assertEqual(tool.text_name("glsl_2e6ae62b1c0ddca5.f.glsl"), "2e6ae62b1c0ddca5")
        self.assertEqual(tool.text_name("glslx_2e6ae62b1c0ddca5.f.glsl"), "glslx_2e6ae62b1c0ddca5")

    def test_a_renamed_text_is_refused_and_a_run_folder_text_is_compiled(self):
        tool = load_pack_tool()
        text = b"void main() {}\n"
        key = tool.glsl_key(1, text)
        with tempfile.TemporaryDirectory() as folder:
            good = Path(folder) / ("glsl_%016x.f.glsl" % key)
            bad = Path(folder) / ("glsl_%016x.f.glsl" % (key ^ 1))
            good.write_bytes(text)
            bad.write_bytes(text)
            fake_uam = Path(folder) / "uam.sh"  # Writes a stand-in DKSH where uam would: the name check is what's tested.
            fake_uam.write_text('#!/bin/sh\nwhile [ "$1" != "-o" ]; do shift; done; printf DKSH > "$2"\n')
            fake_uam.chmod(0o755)
            work = Path(folder) / "work"
            work.mkdir()
            _, result, why = tool.compile_one(str(fake_uam), good, work)
            self.assertEqual(result, (key, b"DKSH"), why)
            _, result, why = tool.compile_one(str(fake_uam), bad, work)
            self.assertIsNone(result)
            self.assertIn("doesn't match", why)


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class RemoteRuns(unittest.TestCase):
    """kirbyremote: unattended runs (platform/switch/src/nx_remote.h). The logic on synthetic data, and
    the console glue's wiring read from the sources (no devkitPro needed)."""

    def test_logic(self):
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "program"
            subprocess.run(["clang", "-w", "-O1", str(HERE / "c/test_switch_remote.c"), str(PLATFORM / "nx_remote_logic.c"),
                            "-o", str(program)], check=True, capture_output=True, text=True)
            result = subprocess.run([str(program), folder], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("all passed", result.stdout)

    def test_every_way_out_goes_through_the_remote_exit(self):
        cmake = (PLATFORM.parent / "CMakeLists.txt").read_text()
        self.assertIn("-Wl,--wrap=__libnx_exit -Wl,--wrap=abort -Wl,--wrap=diagAbortWithResult", cmake)
        self.assertIn("${S}/nx_remote_logic.c ${S}/nx_remote_nx.c", cmake)
        glue = (PLATFORM / "nx_remote_nx.c").read_text()
        for name in ("void __wrap___libnx_exit(int rc)", "void __wrap_abort(void)",
                     "void __libnx_exception_handler(ThreadExceptionDump *context)", "appletRestartProgram(", "svcExitProcess()"):
            self.assertIn(name, glue)
        # The end record before the way home; the start record at the start.
        do_exit = glue[glue.index("static void do_exit(void)"):]
        self.assertLess(do_exit.index("record_end();"), do_exit.index("say("))
        self.assertLess(do_exit.index("record_end();"), do_exit.index("restart_program(status)"))
        # last.txt through the file system service, no devoptab / malloc; the guard writes it too.
        self.assertIn("fsFsOpenFile(fs, fs_path, FsOpenMode_Write | FsOpenMode_Append", glue)
        guard = glue[glue.index("static void guard_main("):]
        self.assertLess(guard.index("record_end();"), guard.index('end_process("guard")'))
        # Never back to the loader with threads running (HW crash 12-29): record, clocks, card, process end.
        wrap = glue[glue.index("void __wrap___libnx_exit(int rc) {"):]
        wrap = wrap[:wrap.index("\n}\n")]
        order = [wrap.index(s) for s in ("nx_remote_leave(NX_END_QUIT", "nx_clocks_put_back();",
                                         'fsdevCommitDevice("sdmc");', "end_process(")]
        self.assertEqual(order, sorted(order))
        self.assertNotIn("__real___libnx_exit", glue)
        self.assertIn("nx_remote_fresh_wanted(", glue)
        start = glue[glue.index("int nx_remote_start("):]
        self.assertIn('record_last("running", -1)', start)
        self.assertIn("NX_REMOTE_LATEST", start)
        # The exit and guard threads never take their stacks from the heap (malloc's lock may be a crashed thread's).
        self.assertIn("exit_stack[0x8000] __attribute__((aligned(0x1000)))", glue)

    def test_main_starts_it_after_the_env_file_and_checks_before_the_disc(self):
        main = (PLATFORM / "nx_wii_main.c").read_text()
        self.assertLess(main.index("nx_wii_load_env(env_file)"), main.index("nx_remote_start(&remote_args"))
        self.assertLess(main.index("if (!nx_remote_fresh_home()) return 1;"), main.index("set_defaults();\n  {"))
        self.assertLess(main.index("if (!nx_remote_preflight_boot()) return 1;"), main.index("drive_insert(packed)"))
        self.assertIn('nx_remote_leave(NX_END_PREFLIGHT, 3, "no disc")', main)

    def test_gpu_waits_are_bounded(self):
        deko = (PLATFORM / "gx_deko.c").read_text()
        body = deko[deko.index("static DkResult fence_wait("):]
        self.assertEqual(body.count("dkFenceWait(&slot->fence, -1)"), 0)
        self.assertIn('fence_wait(&slot->fence, "frame slot")', deko)
        self.assertIn('fence_wait(&reads[i].fence, "read back")', deko)
        self.assertIn("nx_remote_leave(NX_END_GPU_HANG", deko)

    def test_gpu_timestamps_stay_out_of_the_draw_path(self):
        """kirbyengine1 step 0: the GPU counter is in frame_begin / present only, behind NX_WII_PROF_SPLIT."""
        deko = (PLATFORM / "gx_deko.c").read_text()

        def body(name):
            start = deko.index("\nstatic " + name)
            return deko[start:deko.index("\n}\n", start)]

        for name in ("GxStage stage_compile(", "void draw(", "void vertices_send(", "void texture_upload("):
            self.assertNotIn("prof", body(name), name)
        self.assertEqual(deko.count("dkCmdBufReportCounter("), 2)
        self.assertIn("if (prof_split) dkCmdBufReportCounter(cmd, DkCounter_TimestampPipelineTop", body("void frame_begin("))
        self.assertIn("if (prof_split) dkCmdBufReportCounter(cmd, DkCounter_Timestamp,", body("void present("))
        self.assertIn('prof_split = nx_wii_prof_split();', deko)
        dev = (PLATFORM / "nx_dev.h").read_text()
        self.assertIn('X("NX_WII_PROF_SPLIT")', dev)
        main = (PLATFORM / "nx_wii_main.c").read_text()
        # Split profiling defaults to coarse zones. Respect explicit fine-grained overrides.
        self.assertIn('if (nx_wii_prof_split()) setenv("WII_RECOMP_GX_ZONES", "1", 0);', main)
        self.assertIn('if (gx_zones_on >= 2)', deko)

    def test_periodic_lines_and_recipes_stay_off_hot_threads(self):
        """kirbyhitch-1231: the 5 s statistics at present and the route steps never flush the log on their thread;
        new shader recipes can be written by the log writer (WII_RECOMP_RECIPES_LATER) and before the exit's records."""
        deko = (PLATFORM / "gx_deko.c").read_text()

        def body(text, name):
            start = text.index("\nstatic " + name)
            return text[start:text.index("\n}\n", start)]

        for name in ("void log_now(", "void prof_log("):
            self.assertIn("nx_wii_log_soon(", body(deko, name), name)
            self.assertNotIn("nx_wii_log(", body(deko, name), name)
        self.assertIn('nx_wii_log_soon("input: %s%s"', body((PLATFORM / "nx_pads.c").read_text(), "void run_script_command("))
        self.assertIn('nx_wii_log_soon("present %llu: %llu draws so far', (PLATFORM / "gx_nx.c").read_text())
        main = (PLATFORM / "nx_wii_main.c").read_text()
        log = main[main.index("void nx_wii_log(const char *format, ...) {"):main.index("static void *flush_log(")]
        self.assertIn("nx_wii_log_put(stderr, 1, format, list);", log)
        self.assertIn("nx_wii_log_put(stderr, 0, format, list);", log)
        flusher = body(main, "void *flush_log(")
        self.assertLess(flusher.index("gx_recipes_write_waiting();"), flusher.index("fflush(stderr);"))
        self.assertLess(flusher.index("nx_census_start()"), flusher.index("gx_recipes_write_waiting();"))
        self.assertLess(main.index("gx_recipes_later_pump = 1;"), main.index("gx_recipes_later_on()"))
        self.assertLess(main.index("nx_wii_load_env(env_file)"), main.index("gx_recipes_later_on()"))
        self.assertIn("nx_remote_before_end = gx_recipes_write_last;", main)
        say = body(remote := (PLATFORM / "nx_remote_nx.c").read_text(), "void say(")
        self.assertIn("nx_wii_log_direct(stderr, fd, line, (size_t)n, 250, fd_write, sleep_ms)", say)
        self.assertNotIn("write(fd", say)
        self.assertEqual(remote.count("fileno(stderr)"), 1)
        self.assertIn("if (fd == -2) fd = fileno(stderr);", say)
        console = (RUNTIME / "console.c").read_text()
        self.assertIn("gx_recipes_write_last();", console[console.index("void console_power_off("):])
        self.assertIn("atexit(gx_recipes_write_last);", (RUNTIME / "gx_recipes.c").read_text())
        remote = (PLATFORM / "nx_remote_nx.c").read_text()
        exit_body = body(remote, "void do_exit(")
        self.assertLess(exit_body.index('record_folder("end"'), exit_body.index("before_end(end_kind);"))
        self.assertLess(exit_body.index("before_end(end_kind);"), exit_body.index('fsdevCommitDevice("sdmc");'))
        guard = body(remote, "void before_end(")
        for kind in ("NX_END_CRASH", "NX_END_ABORT", "NX_END_GPU_HANG", "NX_END_WATCHDOG"):
            self.assertIn("end != " + kind, guard)
        leave = remote[remote.index("void nx_remote_leave("):remote.index("void __wrap___libnx_exit(int rc) {")]
        self.assertLess(leave.index('record_folder("end", status, nx_remote_exit_code'), leave.index("before_end(end);"))


    def test_chord_and_route_in_the_pads(self):
        pads = (PLATFORM / "nx_pads.c").read_text()
        self.assertIn("nx_remote_buttons(nx_exit_keys(held | others_held,", pads)
        self.assertIn("if (exit_keys & NX_KEY_PLUS) state.buttons &= ~PAD_PLUS;", pads)
        self.assertIn("if (exit_keys & NX_KEY_UP) state.buttons &= ~PAD_UP;", pads)
        self.assertLess(pads.index("uint64_t held = p1 ? p1->buttons : padGetButtons(&pad);"), pads.index("nx_remote_buttons(nx_exit_keys(held | others_held,"))
        self.assertIn("nx_remote_route_split(", pads)
        self.assertIn('getenv("NX_WII_INPUT_FILE")', pads)


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class DevOnlyWords(unittest.TestCase):
    """kirbydevonly: a release build (no NX_WII_DEV) never reads the dev words, so the 60 fps cap holds."""

    def run_dev(self, defines, portable=None):
        with tempfile.TemporaryDirectory() as folder:
            source = PLATFORM / "nx_portable.c"
            if portable is not None:
                source = Path(folder) / "nx_portable.c"
                source.write_text(portable)
            program = Path(folder) / "program"
            subprocess.run(["clang", "-w", "-O1", *defines, f"-I{PLATFORM}", f"-I{RUNTIME}", str(HERE / "c/test_switch_dev.c"),
                            str(source), "-o", str(program)], check=True, capture_output=True, text=True)
            run = Path(folder) / "run"
            run.mkdir()
            return subprocess.run([str(program)], capture_output=True, text=True,
                                  env=dict(os.environ, TEST_RUN_FOLDER=str(run)))

    def test_release_default_and_dev(self):
        for defines in ([], ["-DNX_WII_DEV=0"], ["-DNX_WII_DEV=1"]):
            result = self.run_dev(defines)
            self.assertEqual(result.returncode, 0, (defines, result.stderr))

    def test_the_build_is_release_unless_asked(self):
        cmake = (PLATFORM.parent / "CMakeLists.txt").read_text()
        self.assertIn('option(NX_WII_DEV "read the dev-only words (src/nx_dev.h)" OFF)', cmake)
        self.assertIn("target_compile_definitions(wii_runtime_nx PRIVATE NX_WII_DEV=$<BOOL:${NX_WII_DEV}>)", cmake)

    def test_the_console_code_goes_through_the_gate(self):
        dev = (PLATFORM / "nx_dev.h").read_text()
        words = re.findall(r'X\("(\w+)"\)', dev)
        self.assertIn("NX_WII_SWAP_INTERVAL", words)
        cmake = (PLATFORM.parent / "CMakeLists.txt").read_text()
        library = cmake[cmake.index("add_library(wii_runtime_nx"):]
        self.assertIn("${S}/nx_portable.c", library[:library.index(")\n")])  # The define is private to this target.
        sources = {p.name: p.read_text() for p in [*PLATFORM.glob("*.c"), *RUNTIME.rglob("*.[chm]")]}
        for word in words:
            for name, text in sources.items():
                self.assertNotIn(f'getenv("{word}")', text, name)
        self.assertEqual(sum(t.count("dkSwapchainSetSwapInterval(") for t in sources.values()), 1)
        self.assertIn("dkSwapchainSetSwapInterval(swapchain, nx_wii_swap_interval());", sources["gx_deko.c"])
        main = sources["nx_wii_main.c"]
        self.assertLess(main.index("nx_wii_load_env(env_file)"), main.index("nx_wii_dev_summary(dev_line"))

    def test_mutants_of_the_gate_are_caught(self):
        source = (PLATFORM / "nx_portable.c").read_text()
        gate = "return NX_WII_DEV ? getenv(name) : 0;"
        word = 'nx_wii_dev_word("NX_WII_SWAP_INTERVAL")'
        for old, new, defines in ((gate, "return getenv(name);", []),
                                  (word, 'getenv("NX_WII_SWAP_INTERVAL")', []),
                                  (gate, "return 0;", ["-DNX_WII_DEV=1"]),
                                  ("(uint32_t)atoi(interval) : 1;", "(uint32_t)atoi(interval) : 0;", [])):
            self.assertEqual(source.count(old), 1, old)
            self.assertNotEqual(self.run_dev(defines, source.replace(old, new)).returncode, 0, new)


class PlayerBuildGate(unittest.TestCase):
    """A player build (NX_WII_DEV off) is a plain launch. A test agent's launch words, its fresh way
    home, the pristine-home copy, the rig's words and the picture chord are dev-only; the recipe harvest files are
    written only under the agent."""

    def setUp(self):
        self.main = (PLATFORM / "nx_wii_main.c").read_text()
        self.words = re.findall(r'X\("(\w+)"\)', (PLATFORM / "nx_dev.h").read_text())

    def test_agent_and_rig_words_are_dev_words(self):
        for word in ("NX_WII_SHOT_CHORD", "NX_WII_REMOTE_FRESH", "YEXP_REMOTE_FRESH", "NWIIU_NX_REMOTE_FRESH",
                     "NX_WII_FRESH_DRYRUN", "NX_WII_SAVES_FROM", "NX_WII_RIG_ARGV"):
            self.assertIn(word, self.words)
        self.assertIn('nx_wii_dev_word("NX_WII_SHOT_CHORD")', (PLATFORM / "nx_pads.c").read_text())
        remote = (PLATFORM / "nx_remote_nx.c").read_text()
        for word in ("NX_WII_REMOTE_FRESH", "YEXP_REMOTE_FRESH", "NWIIU_NX_REMOTE_FRESH", "NX_WII_FRESH_DRYRUN"):
            self.assertIn(f'nx_wii_dev_word("{word}")', remote)
        self.assertEqual(remote.count('nx_wii_dev_word("NX_WII_SAVES_FROM")'), 2)  # The boot check and the copy.

    def test_launch_words_cut_before_they_are_read(self):
        cut = "if (!NX_WII_DEV) count = count > 1 ? 1 : count;"
        self.assertEqual(self.main.count(cut), 1)
        at = self.main.index(cut)
        self.assertLess(at, self.main.index("nx_wii_launch_words(count, arguments, &launch);"))
        self.assertLess(at, self.main.index("nx_remote_parse_args(count, arguments, &remote_args);"))
        self.assertIn('int rig_found = !NX_WII_DEV || launch.overlay || launch.remote_home ? 0 : nx_remote_env_value(NX_WII_ROOT '
                      '"/env.txt", "NX_WII_RIG_ARGV"', self.main)
        self.assertEqual(self.main.count('"NX_WII_RIG_ARGV", rig_text'), 1)  # read in this one guarded place only
        # The harvest files and the run folder only exist under the agent's words.
        self.assertIn("if (launch.remote_home) gx_recipe_harvest_hook = harvest_recipe;", self.main)
        self.assertEqual(self.main.count("gx_recipe_harvest_hook ="), 1)

    def test_parse_of_a_cut_launch_is_a_plain_launch(self):
        # nx_remote_parse_args on argv[0] alone, as a player build passes it: no agent, no kit, nothing refused.
        logic = (PLATFORM / "nx_remote_logic.c").read_text()
        self.assertIn("for (int i = 1; words && i < count; i++)", logic)
        self.assertIn("if (!any) return;", logic)


class TitleDefaults(unittest.TestCase):
    """The title's built-in settings (NX_WII_ENV_PRESET). For Kirby the AX mix worker and the fast
    reverb are on by default (hardware-tested); NX_WII_MIX_WORKER=0 / NX_WII_AX_FX_FAST=0 in env.txt turn them off."""

    PRESET = HERE.parents[2] / "configs/wii-epic-yarn/env.txt"

    def setUp(self):
        self.main = (PLATFORM / "nx_wii_main.c").read_text()
        self.lines = [l.strip() for l in self.PRESET.read_text().splitlines() if l.strip() and not l.lstrip().startswith("#")]

    def preset_value(self, word):
        values = [l.split("=", 1)[1] for l in self.lines if l.split("=", 1)[0] == word]
        self.assertEqual(len(values), 1, word)
        return values[0]

    def test_mix_worker_on_by_default(self):
        self.assertEqual(self.preset_value("NATIVEU_WII_MIX_WORKER"), "1")
        self.assertIn('mix = nx_wii_word_on(getenv("NX_WII_MIX_WORKER"))', self.main)  # Exactly "1": "0" is off.
        self.assertIn('if (mix) setenv("WII_RECOMP_MIX_WORKER", "1", 1);', self.main)

    def test_ax_fx_fast_on_by_default(self):
        self.assertEqual(self.preset_value("NATIVEU_WII_AX_FX_FAST"), "1")
        self.assertIn('int fx = nx_wii_word_on(getenv("NX_WII_AX_FX_FAST"));', self.main)
        self.assertIn('if (fx) setenv("WII_RECOMP_AX_FX_FAST", "1", 1);', self.main)

    def test_preset_has_no_dev_or_path_words(self):
        dev = set(re.findall(r'X\("(\w+)"\)', (PLATFORM / "nx_dev.h").read_text()))
        for line in self.lines:
            word, _, value = line.partition("=")
            self.assertTrue(word.startswith("NATIVEU_WII_"))
            self.assertNotIn("NX_WII_" + word.removeprefix("NATIVEU_WII_"), dev)
            self.assertNotIn("sdmc:", value)
        self.assertEqual(sorted(l.split("=")[0] for l in self.lines), ["NATIVEU_WII_AX_FX_FAST", "NATIVEU_WII_MIX_WORKER"])

    def test_preset_read_after_env_txt_and_before_the_engine_words(self):
        env = self.main.index("int read = nx_wii_load_env(env_file);")
        preset = self.main.index("int preset = nx_wii_load_env_text(nx_wii_env_preset);")
        self.assertLess(env, preset)
        self.assertLess(preset, self.main.index('getenv("NX_WII_MIX_WORKER")'))
        self.assertLess(preset, self.main.index('getenv("NX_WII_AX_FX_FAST")'))
        self.assertIn("__attribute__((weak)) const char *nx_wii_env_preset = 0;", self.main)

    def test_cmake_builds_the_preset_in(self):
        cmake = (PLATFORM.parent / "CMakeLists.txt").read_text()
        self.assertIn('set(NX_WII_ENV_PRESET "" CACHE FILEPATH', cmake)
        self.assertIn("const char *nx_wii_env_preset = text;", cmake)
        self.assertIn("target_sources(${NX_WII_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/env_preset.c)", cmake)

    def test_the_mac_build_is_unchanged(self):
        # The defaults are the Switch title's: the shared runtime still reads WII_RECOMP_MIX_WORKER / _AX_FX_FAST as off
        # unless set (ax.c, wii_nativelib.c).
        ax = (RUNTIME / "ax.c").read_text()
        self.assertIn('getenv("WII_RECOMP_MIX_WORKER")', ax)
        self.assertNotIn('setenv("WII_RECOMP_MIX_WORKER"', ax)


class SwhdTicker(unittest.TestCase):
    """kirbyhw8slow: on Horizon the SWHD ticker starts after env.txt is read (a constructor never saw
    NX_WII_TICK_CORE / WII_SWHD_TICK_US, which come from that file), and says where it runs."""

    def test_started_from_main_after_the_env_file(self):
        main = (PLATFORM / "nx_wii_main.c").read_text()
        self.assertIn("__attribute__((weak)) void wii_swhd_ticker_start(void);", main)
        self.assertLess(main.index("nx_wii_load_env(env_file)"), main.index("if (wii_swhd_ticker_start) wii_swhd_ticker_start();"))
        self.assertIn('nx_wii_log("code: emit form (no SWHD ticker)")', main)
        glue = (RUNTIME / "swhd/swhd_glue_title.h").read_text()
        switch_part = glue[glue.index("#ifdef __SWITCH__\nstatic Thread swhd_ticker_thread;"):]
        switch_part = switch_part[:switch_part.index("#else")]
        self.assertNotIn("__attribute__((constructor))", switch_part)
        self.assertIn("void wii_swhd_ticker_start(void)", switch_part)
        self.assertIn('getenv("NX_WII_TICK_CORE")', switch_part)
        self.assertIn("ticker every %ld us on core %d", switch_part)


class PackReport(unittest.TestCase):
    """The console's missing-shaders.txt (NX_WII_SHADER_REPORT) as a source of texts for the pack."""

    @staticmethod
    def record(tool, stage, text, key=None, length=None):
        key = tool.glsl_key(tool.STAGES[stage], text) if key is None else key
        return b"== %016x %s %d\n" % (key, stage.encode(), len(text) if length is None else length) + text + b"\n"

    def test_whole_records_only_and_keys_checked(self):
        tool = load_pack_tool()
        first, second = b"void main() {\n}\n", b"void main() { }"
        report = (self.record(tool, "f", first) + self.record(tool, "v", second, length=999)  # Torn.
                  + self.record(tool, "v", second, key=5) + self.record(tool, "v", second, length=3)
                  + self.record(tool, "v", second) + self.record(tool, "f", first)[:-4])
        found = list(tool.report_texts(report))
        self.assertEqual([(s, t) for _, s, t in found], [("f", first), ("v", second)])
        self.assertEqual(found[0][0], "%016x" % tool.glsl_key(1, first))
        cut = self.record(tool, "f", first)[:-6]  # A failed write: no newline before the next record.
        self.assertEqual([t for _, _, t in tool.report_texts(cut + self.record(tool, "v", second))], [second])

    def test_a_report_folder_packs_with_a_glsl_folder(self):
        tool = load_pack_tool()
        dumped, reported = b"void main() { /* dumped */ }\n", b"void main() { /* reported */ }\n"
        with tempfile.TemporaryDirectory() as folder:
            run, glsl = Path(folder) / "run", Path(folder) / "glsl"
            run.mkdir()
            glsl.mkdir()
            (run / "missing-shaders.txt").write_bytes(self.record(tool, "f", reported) + self.record(tool, "v", dumped))
            (glsl / ("%016x.v.glsl" % tool.glsl_key(0, dumped))).write_bytes(dumped)
            fake_uam = Path(folder) / "uam.sh"
            fake_uam.write_text('#!/bin/sh\nwhile [ "$1" != "-o" ]; do shift; done; printf DKSH > "$2"\n')
            fake_uam.chmod(0o755)
            out = Path(folder) / "s.dkp"
            self.assertEqual(tool.main([str(out), str(run), str(glsl), "--uam", str(fake_uam), "--strict"]), 0)
            data = out.read_bytes()
        count = int.from_bytes(data[8:12], "little")
        keys = {int.from_bytes(data[16 + 16 * i:24 + 16 * i], "little") for i in range(count)}
        self.assertEqual(keys, {tool.glsl_key(1, reported), tool.glsl_key(0, dumped)})

    def test_the_console_reports_from_the_missing_text_path(self):
        gx = (PLATFORM / "gx_nx.c").read_text()
        body = gx[gx.index("void nx_wii_dump_glsl("):]
        self.assertLess(body.index("nx_wii_shader_report(nx_wii_out_dir, NX_WII_ROOT, key, kind == GX_STAGE_VERTEX, text);"),
                        body.index("if (dump_glsl < 0)"))


class PackOnePerKey(unittest.TestCase):
    """Review fix: the same key from two folders is compiled once (two jobs would share work files)."""

    def test_duplicates_dropped(self):
        tool = load_pack_tool()
        paths = [Path("b/glsl_00000000000000aa.f.glsl"), Path("a/00000000000000aa.f.glsl"), Path("a/00000000000000aa.v.glsl"),
                 Path("c/00000000000000bb.f.glsl")]
        chosen = tool.one_per_key(paths)
        self.assertEqual(chosen, [Path("a/00000000000000aa.f.glsl"), Path("a/00000000000000aa.v.glsl"), Path("c/00000000000000bb.f.glsl")])


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class GotoStage(unittest.TestCase):
    """kirbygoto: direct level entry (platform/switch/src/nx_goto_logic.h). The logic on synthetic data, and the
    console glue's wiring read from the sources."""

    def test_logic(self):
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "program"
            subprocess.run(["clang", "-Wall", "-Werror", "-O1", str(HERE / "c/test_switch_goto.c"), str(PLATFORM / "nx_goto_logic.c"),
                            "-o", str(program)], check=True, capture_output=True, text=True)
            result = subprocess.run([str(program)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("goto logic ok", result.stdout)

    def test_dev_words_only_and_wired_into_the_run_control(self):
        dev = (PLATFORM / "nx_dev.h").read_text()
        for word in ("NX_WII_GOTO_STAGE", "NX_WII_GOTO_LIST", "NX_WII_GOTO_SECONDS", "NX_WII_GOTO_NEXT"):
            self.assertIn('X("%s")' % word, dev)
        glue = (PLATFORM / "nx_goto_nx.c").read_text()
        self.assertNotIn("getenv(", glue)
        # the hook is set only after the words and the built-in profile were accepted
        self.assertLess(glue.index("nx_goto_profile_parse(wii_entry_hook_profile"), glue.index("wii_entry_hook = hook;"))
        self.assertIn("__attribute__((weak))", glue)
        remote = (PLATFORM / "nx_remote_nx.c").read_text()
        self.assertLess(remote.index("nx_goto_start(goto_mark"), remote.index('mark_part = getenv("NX_WII_MARK_FILE")'))
        self.assertIn("if (!mark_part && goto_mark[0]) mark_part = goto_mark;", remote)
        self.assertIn("else if (goto_seconds > 0) rc.exit_after_mark_s = goto_seconds;", remote)
        self.assertIn("|| goto_seconds > 0 || goto_list_done;", remote)
        cmake = (PLATFORM.parent / "CMakeLists.txt").read_text()
        self.assertIn("${S}/nx_goto_logic.c ${S}/nx_goto_nx.c", cmake)

    def test_the_profile_in_the_repo_parses(self):
        profile = (HERE.parent.parent.parent / "configs/wii-epic-yarn/goto.txt").read_text()
        sys.path.insert(0, str(HERE.parent / "recomp/translate"))
        import entryhooks
        hooks, lines = entryhooks.read_profile(profile)
        self.assertEqual([r for _, r in hooks], ["enter_code", "start_config"])
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "t.c"
            source.write_text('#include <stdio.h>\n#include "nx_goto_logic.h"\nstatic const char text[] =\n%s;\n'
                              'int main(void) { NxGotoProfile p; char why[120];\n'
                              '  if (!nx_goto_profile_parse(text, &p, why, sizeof why)) { puts(why); return 1; }\n'
                              '  return !(p.has_config && p.has_table && p.enter_code && p.start_config); }\n'
                              % entryhooks.c_string(lines))
            program = Path(folder) / "program"
            subprocess.run(["clang", "-w", "-O1", f"-I{PLATFORM}", str(source), str(PLATFORM / "nx_goto_logic.c"), "-o", str(program)],
                           check=True, capture_output=True, text=True)
            result = subprocess.run([str(program)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout)

"""The commands ring that isn't mapped twice (the Switch's) and the pipe's fast path, through the
real gx_fifo.c on synthetic commands (test/c/test_fifo_ring.c), and the FIFO tests in every mode."""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
FLAGS = ["-w", "-O1", "-fwrapv", f"-I{RUNTIME}", f"-I{HERE}", "-lm"]
MODES = {
    "thread, mapped twice": {},
    "thread, mapped twice, fast": {"WII_RECOMP_PIPE_FAST": "1"},
    "inline": {"WII_RECOMP_GX_INLINE": "1"},
    "inline, fast": {"WII_RECOMP_GX_INLINE": "1", "WII_RECOMP_PIPE_FAST": "1"},
    "thread, plain ring": {"WII_RECOMP_GX_RING": "copy"},
    "thread, plain ring, fast": {"WII_RECOMP_GX_RING": "copy", "WII_RECOMP_PIPE_FAST": "1"},
    # Fast bursts shown to the commands thread a block at a time (WII_RECOMP_PIPE_BLOCK): every sync point still sees all.
    "thread, mapped twice, fast, block": {"WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_BLOCK": "1024"},
    "thread, plain ring, fast, block": {"WII_RECOMP_GX_RING": "copy", "WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_BLOCK": "65536"},
    # The linear pipe (WII_RECOMP_PIPE_LINEAR): stores straight into the ring, bookkeeping later; the same bytes everywhere.
    "thread, mapped twice, fast, linear": {"WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_LINEAR": "1"},
    "thread, plain ring, fast, linear": {"WII_RECOMP_GX_RING": "copy", "WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_LINEAR": "1"},
    "thread, plain ring, fast, linear, block 64": {"WII_RECOMP_GX_RING": "copy", "WII_RECOMP_PIPE_FAST": "1",
                                                   "WII_RECOMP_PIPE_LINEAR": "1", "WII_RECOMP_PIPE_LINEAR_BLOCK": "64"},
    "inline, fast, linear (needs the thread: stays off)": {"WII_RECOMP_GX_INLINE": "1", "WII_RECOMP_PIPE_FAST": "1",
                                                           "WII_RECOMP_PIPE_LINEAR": "1"},
}


def environment(extra):
    env = {k: v for k, v in os.environ.items() if not k.startswith("WII_RECOMP_")}
    env.update(extra)
    return env


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class FifoRing(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.folder = Path(self.temporary.name)

    def build(self, source, *flags, name="program"):
        program = self.folder / name
        subprocess.run(["clang", str(source), *flags, *FLAGS, "-o", str(program)], check=True, capture_output=True, text=True)
        return program

    def run_program(self, program, *arguments, env=None, timeout=120):
        result = subprocess.run([str(program), *arguments], capture_output=True, text=True, timeout=timeout,
                                env=environment(env or {}))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)
        return result.stdout

    def test_a_plain_ring_reads_commands_across_its_end_whole(self):
        out = self.run_program(self.build(HERE / "c/test_fifo_ring.c"), "ring")
        self.assertIn("ring: 1000000 commands", out)

    def test_a_breakpoint_stops_the_chip_there_with_or_without_the_fast_path(self):
        program = self.build(HERE / "c/test_fifo_ring.c", "-DWII_RECOMP_PIPE_INLINE")
        outs = [self.run_program(program, "breakpoint", env=dict(MODES[m])) for m in ("inline", "inline, fast")]
        self.assertIn("breakpoint: fast 0", outs[0])
        self.assertIn("breakpoint: fast 1", outs[1])

    def test_work_handed_over_at_any_moment_comes_after_the_commands_before_it(self):
        """The commands thread stopped after each of its atomic loads in turn, and work handed over there."""
        for inline_appends in (False, True):
            program = self.build(HERE / "c/test_fifo_ring.c", *(["-DWII_RECOMP_PIPE_INLINE"] if inline_appends else []))
            for mode, env in MODES.items():
                if "inline" in mode:
                    continue  # No commands thread.
                with self.subTest(mode=mode, inline_appends=inline_appends):
                    out = self.run_program(program, "handover", env=env)
                    self.assertIn("handover: 960 stops, early 0, late 0", out)

    def test_every_mode_reads_the_same_and_leaves_the_same_fifo(self):
        for inline_appends in (False, True):
            program = self.build(HERE / "c/test_fifo_ring.c", *(["-DWII_RECOMP_PIPE_INLINE"] if inline_appends else []))
            results, fast_counts = {}, {}
            for mode, env in MODES.items():
                with self.subTest(mode=mode, inline_appends=inline_appends):
                    out = self.run_program(program, "pipe", str(24 << 20), env=env)
                    modes = re.search(r"modes: threaded (\d), plain ring (\d), fast (\d); bursts (\d+) fast (\d+); "
                                      r"stores (\d+) through hw_write (\d+)", out)
                    threaded, plain, fast, bursts, fast_bursts, stores, calls = map(int, modes.groups())
                    entries, leaves, polls = map(int, re.search(r"linear: entries (\d+) leaves (\d+); (\d+) shown by an interrupt", out).groups())
                    self.assertGreater(polls, 10)  # The token + spin shape: one interrupt check shows every whole burst.
                    self.assertEqual(entries > 0, "linear" in mode and "inline" not in mode, out)
                    self.assertEqual(entries, leaves)
                    self.assertEqual(threaded, 0 if "inline" in mode else 1)
                    self.assertEqual(plain, 1 if "plain" in mode else 0)
                    self.assertEqual(fast, 1 if "fast" in mode else 0)
                    if fast:
                        self.assertGreater(fast_bursts, bursts * 9 // 10)  # Nearly every burst takes the fast path,
                        if inline_appends and entries:
                            self.assertLess(calls, stores // 20)  # Linear: a call only at a window's end.
                        if inline_appends:
                            self.assertLess(calls, stores // 3)  # and most stores never reach hw_write.
                        else:
                            self.assertEqual(calls, stores)
                    else:
                        self.assertEqual(fast_bursts, 0)
                        self.assertEqual(calls, stores)
                    results[mode] = re.search(r"pipe: .*", out).group(0)
                    if fast:
                        fast_counts.setdefault("fast", {})[mode] = (bursts, fast_bursts)
            self.assertEqual(len(set(results.values())), 1, results)
            # The linear pipe keeps fast_burst's count (the registers' bookkeeping) as the fast path does.
            counts = fast_counts.pop("fast")
            for mode in counts:
                if "linear" in mode and "inline" not in mode:
                    self.assertEqual(counts[mode], counts[mode.replace(", linear", "").replace(", block 64", "")], mode)

    def test_bytes_written_unlinked_never_reach_the_chip(self):
        """boomblox-fifo-0101: unlinked bytes, then linked again with the CPU's position put back over them."""
        for inline_appends in (False, True):
            program = self.build(HERE / "c/test_fifo_ring.c", *(["-DWII_RECOMP_PIPE_INLINE"] if inline_appends else []))
            digests = set()
            for mode, env in MODES.items():
                with self.subTest(mode=mode, inline_appends=inline_appends):
                    out = self.run_program(program, "relink", str(2 << 20), env=env)
                    digests.add(re.search(r"relink: .*", out).group(0))
            self.assertEqual(len(digests), 1, digests)

    def test_an_abort_while_the_chip_is_held_up_keeps_every_token_in_order(self):
        """boomblox-abortfix-0101: GXAbortFrame twice while the chip is held up, the FIFO handed back, a present
        list in a second FIFO: every token once, in order, no unknown command; with the reset's wait (default)
        the frame's tokens come before the reset returns, and without it (0) every cut still stands."""
        program = self.build(HERE / "c/test_fifo_ring.c", "-DWII_RECOMP_PIPE_INLINE")
        for mode, env in MODES.items():
            for wait in ("", "0"):
                with self.subTest(mode=mode, wait=wait):
                    extra = dict(env, WII_RECOMP_GX_STALL_TEST="300@0t8000")
                    if wait:
                        extra["WII_RECOMP_ABORT_WAIT_MS"] = wait
                    out = self.run_program(program, "abort", env=extra)
                    self.assertIn("tokens: 8000 8001 9000 8002 8003 8004 8005, 0 unknown", out)

    def test_the_linear_words(self):
        """WII_RECOMP_PIPE_LINEAR=1 needs the fast path; the block is whole bursts, 64 B to 1 MiB, else 4096."""
        program = self.build(HERE / "c/test_fifo_ring.c", "-DWII_RECOMP_PIPE_INLINE")
        cases = [({"WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_LINEAR": "1", "WII_RECOMP_PIPE_LINEAR_BLOCK": block}, want)
                 for block, want in (("100", "96"), ("64", "64"), ("1048576", "1048576"), ("1048577", "4096"), ("63", "4096"),
                                     ("junk", "4096"))]
        cases += [({"WII_RECOMP_PIPE_LINEAR": "1"}, None), ({"WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_LINEAR": "yes"}, None)]
        for env, want in cases:
            with self.subTest(env=env):
                result = subprocess.run([str(program), "pipe", str(1 << 20)], capture_output=True, text=True, timeout=120,
                                        env=environment(dict(env, WII_RECOMP_GX_RING="copy")))
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                said = re.search(r"linear pipe on \(shown every (\d+) bytes\)", result.stderr)
                self.assertEqual(said.group(1) if said else None, want)
                entries = int(re.search(r"linear: entries (\d+)", result.stdout).group(1))
                self.assertEqual(entries > 0, want is not None)

    @unittest.skipUnless(os.environ.get("WII_TEST_PIPE_RECORDING"), "WII_TEST_PIPE_RECORDING=<a .dff> (game data: local only)")
    def test_a_recorded_stream_reads_the_same_linear_or_not(self):
        """Differential: a recorded stream's bytes through the old fast path and the linear pipe, byte for byte."""
        recording = os.environ["WII_TEST_PIPE_RECORDING"]
        frames = os.environ.get("WII_TEST_PIPE_RECORDING_FRAMES", "120")
        program = self.build(HERE / "c/test_fifo_ring.c", "-DWII_RECOMP_PIPE_INLINE")
        results = {}
        for mode in ("thread, plain ring, fast", "thread, plain ring, fast, linear", "thread, plain ring, fast, linear, block 64",
                     "thread, mapped twice, fast", "thread, mapped twice, fast, linear"):
            with self.subTest(mode=mode):
                out = self.run_program(program, "recorded", recording, frames, env=dict(MODES[mode]), timeout=600)
                entries = int(re.search(r"linear: entries (\d+)", out).group(1))
                self.assertEqual(entries > 0, "linear" in mode)
                results[mode] = re.search(r"recorded: .*", out).group(0)
        self.assertEqual(len(set(results.values())), 1, results)
        print(next(iter(results.values())))

    def test_the_fifo_tests_in_every_mode(self):
        sources = {"test_fifo.c": [], "test_fifo_reset.c": [], "test_fifo_rare.c": []}
        for source in sources:
            program = self.build(HERE / "c" / source, name=source)
            for mode, env in MODES.items():
                with self.subTest(source=source, mode=mode):
                    self.run_program(program, env=env)

    @unittest.skipUnless(sys.platform == "darwin" or sys.platform.startswith("linux"), "TSan on macOS or Linux")
    def test_the_plain_ring_under_thread_sanitizer(self):
        program = self.folder / "tsan"
        built = subprocess.run(["clang", str(HERE / "c/test_fifo_ring.c"), "-fsanitize=thread", "-g", "-DWII_RECOMP_PIPE_INLINE",
                                *FLAGS, "-o", str(program)], capture_output=True, text=True)
        if built.returncode:
            self.skipTest("no thread sanitizer: " + built.stderr[-300:])
        for mode in ("thread, plain ring", "thread, plain ring, fast", "thread, plain ring, fast, block",
                     "thread, plain ring, fast, linear", "thread, plain ring, fast, linear, block 64"):
            env = dict(MODES[mode], TSAN_OPTIONS="halt_on_error=1 second_deadlock_stack=1")
            result = subprocess.run([str(program), "pipe", str(6 << 20)], capture_output=True, text=True, timeout=300,
                                    env=environment(env))
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr[-4000:])
            self.assertNotIn("ThreadSanitizer", result.stderr)


if __name__ == "__main__":
    unittest.main()

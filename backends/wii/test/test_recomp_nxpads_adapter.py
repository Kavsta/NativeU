# SPDX-License-Identifier: MPL-2.0
# The Switch adapter of nxplayers.h (platform/switch/src/nx_pads.c, NX_PLAYERS) on a fake libnx: the single-player path
# byte-identical with the one before it, the 2-4 player checks (c/nxpads/checks.c) and their mutation check.
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE / "c/nxpads"))
import build  # noqa: E402

BEFORE = "46fcc046"  # the last commit before nxinput
# (boomblox-switch-1231) the pointer (nxpointer.h) is new: its start-up reads the four players' settings and logs one
# line; with no pointer setting (the scripts' players) it sends nothing. Everything else must stay byte-identical.
POINTER_START = re.compile(rb"(player\? [0-3]\n){4}log controllers: pointer [^\n]*\n")


def without_pointer_start(log):
    stripped, n = POINTER_START.subn(b"", log, count=1)
    return stripped if n == 1 else log + b"\n(no pointer start block)"


class NxPadsAdapter(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory()
        cls.objects = build.objects(cls.folder.name)
        cls.source = (build.SRC / "nx_pads.c").read_text()
        cls.checks = build.program(cls.folder.name, "checks", "checks.c", cls.source, cls.objects)

    @classmethod
    def tearDownClass(cls):
        cls.folder.cleanup()

    def run_checks(self, *words):
        result = subprocess.run([str(self.checks), *words], capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout[-3000:])
        self.assertIn(", 0 failed", result.stdout)

    def test_players(self):
        self.run_checks()

    def test_single_player_path_unchanged(self):
        old = subprocess.run(["git", "show", f"{BEFORE}:backends/wii/platform/switch/src/nx_pads.c"], cwd=build.WII,
                             capture_output=True, text=True)
        if old.returncode:
            self.skipTest(f"commit {BEFORE} is not in this clone")
        before = build.program(self.folder.name, "golden_old", "golden.c", old.stdout, self.objects)
        after = build.program(self.folder.name, "golden_new", "golden.c", self.source, self.objects)
        scenarios = build.scenarios(before)
        self.assertEqual(len(scenarios), 15)
        seen = b""
        for scenario in scenarios:
            expected = build.golden_log(before, scenario)
            seen += expected
            for word in (None, "1", "0", "5", "two"):
                with self.subTest(scenario=scenario, NX_PLAYERS=word):
                    self.assertEqual(without_pointer_start(build.golden_log(after, scenario, word)), expected)
        for part in (b"\nshake 0", b"\nmotion 0", b"\ngyro 0", b"\nshot", b"\nclassic 0", b"\nnunchuk 0", b"\nrun accel",
                     b"hid hidStopSixAxisSensor", b"buttons 0 0x8000"):
            self.assertIn(part, seen, "the scripts must reach this")

    def test_every_remote_way_out_stops_the_pads(self):  # nx_remote_nx.c is console-only: its calls, by text
        glue = (build.SRC / "nx_remote_nx.c").read_text()
        # (review 12-30) every way out: the quiet one (no log) where a crashed thread may hold stdio's lock
        ways = {"static void do_exit(void)": "nx_pads_stop", "void __wrap___libnx_exit(int rc)": "nx_pads_stop();",
                "void __libnx_exception_handler(": "nx_pads_stop_quiet();", "static void end_process(": "nx_pads_stop_quiet();",
                "void __wrap_abort(void)": "nx_pads_stop_quiet();", "void __wrap_diagAbortWithResult(": "nx_pads_stop_quiet();"}
        for start, call in ways.items():
            body = glue[glue.index(start):]
            body = body[:body.index("\n}\n")]
            self.assertIn(call, body, start)
        do_exit = glue[glue.index("static void do_exit(void)"):]
        self.assertIn("NX_END_CRASH || end_kind == NX_END_ABORT) nx_pads_stop_quiet();", do_exit[:do_exit.index("\n}\n")])

    # Bugs found by these tests, fixed 12-30 (review round 1).
    def test_bug_tilt_latched_when_player_1_moves_off_no1(self):
        self.run_checks("stuck_tilt")

    def test_bug_pro_player_1_reads_the_handheld_sensor_of_player_2(self):
        self.run_checks("handheld_sensor_for_pro")

    def test_mutations_killed(self):
        result = subprocess.run([sys.executable, str(HERE / "c/nxpads/mutate_nxpads.py")], capture_output=True, text=True,
                                timeout=900)
        self.assertEqual(result.returncode, 0, result.stdout[-3000:] + result.stderr[-2000:])


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""Unit test for tools/run_health.py (the Wii U HEALTH line) on synthetic runner logs only: every rule, thresholds, frozen detection,
crash records, JSON / history output, CLI exit codes, edge cases (truncated, empty, missing files, mixed formats), and the link to
pm_shadergate.py (the same log patterns)."""
import contextlib, io, json, os, shutil, sys, tempfile, time, unittest, warnings
warnings.simplefilter("ignore", ResourceWarning)

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import run_health as H  # noqa: E402
import pm_shadergate as G  # noqa: E402

PREP = """SHADER-PREPARE-SCAN ran=1 skipped=0 ms=2100 files=48 variants=12/12 failures=0
SHADER-PREWARM-LIST list ok entries=420 merged=430 active=410
SHADER-PREWARM-LIST built=410 staged=400 skipped=0 failed=0 ps_exact=300 unresolved_vs=0 unresolved_ps=0 unresolved_legacy=0
SHADER-PREWARM entries=410 built=410 skipped=0 failed=0 hold=1 ms=9000 opt_runs=0 opt_cache=1
SHADER-PREPARE scan_ms=2100 prewarm_ms=9000 total_ms=11100 hold=1
SHADER-FIRSTFRAME ms=11300
"""


def play(live="translate=0 pipeline=0 async=0 stalls=0 stall_ms=0", swaps=(600, 1200, 1800), fps=30.0, ratio=1.0, exit_swap=1800):
    out = []
    for s in swaps:
        out.append("FPS nWiiURecomp | %.1f fps | 33.3 ms | swap %d" % (fps, s))
        out.append("PACE-STATS flips/s=30.00 vsync_waits/s=0.00 interval=2 guest_time_ratio=%.3f os_time_reads/s=10" % ratio)
    out.append("SHADER-LIVE-COUNT %s swap=%d at=periodic" % (live, swaps[-1]))
    if exit_swap:
        out.append("EXIT-SWAP swap=%d" % exit_swap)
    return "\n".join(out) + "\n"


class T(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)

    def an(self, text, **kw):
        return H.analyze(text, "t.log", **kw)

    def cli(self, *argv):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = H.main(list(argv))
        return rc, out.getvalue(), err.getvalue()

    def log(self, text, name="run.log", d=None):
        d = d or self.tmp
        os.makedirs(d, exist_ok=True)
        p = os.path.join(d, name)
        with open(p, "w") as f:
            f.write(text)
        return p

    # ---- verdict basics
    def test_clean_play_run_is_ok(self):
        r = self.an(PREP + play())
        self.assertEqual((H.verdict_of(r), r["fails"], r["warns"]), ("OK", [], []))
        self.assertEqual(H.line_of(r), "HEALTH OK live=0/0/0 stalls=0(0ms) list=420 prewarm=410/0 skipped=0 unresolved=0 variants=12/12 crash=none exit=1800 frozen=no fps=30.0 speed=1.000")

    def test_empty_log(self):
        r = self.an("")
        self.assertEqual(H.verdict_of(r), "WARN")          # nothing proves 0 live compiles
        self.assertIn("live=? stalls=?", H.line_of(r))

    def test_truncated_lines_do_not_match(self):
        r = self.an("SHADER-LIVE-COUNT translate=1 pipel\nFPS nWiiURecomp | 30.0 fps | 33.3 ms | sw\nSHADER-PREWARM-LIST built=4 sta")
        self.assertEqual((r["live"], r["fps"], r["built"]), (None, None, None))

    def test_mixed_formats_crlf_and_junk(self):
        t = (PREP + play()).replace("\n", "\r\n") + "\xff junk\n\n  indented\n"
        r = self.an(t)
        self.assertEqual(r["live"], (0, 0, 0))
        self.assertEqual(r["list"], "420")

    # ---- live compiles
    def test_live_compiles_warn(self):
        for live, want in (("translate=1 pipeline=0 async=0 stalls=0 stall_ms=0", "translate 1"), ("translate=0 pipeline=2 async=0 stalls=0 stall_ms=0", "pipeline 2"),
                           ("translate=0 pipeline=0 async=3 stalls=0 stall_ms=0", "async 3")):
            r = self.an(play(live=live))
            self.assertEqual(H.verdict_of(r), "WARN", live)
            self.assertTrue(any(want in w for w in r["warns"]), r["warns"])

    def test_stalls_warn(self):
        r = self.an(play(live="translate=0 pipeline=0 async=0 stalls=4 stall_ms=210"))
        self.assertTrue(any("4 shader stalls = 210 ms" in w for w in r["warns"]))
        self.assertIn("stalls=4(210ms)", H.line_of(r))

    def test_last_count_line_wins(self):
        t = "SHADER-LIVE-COUNT translate=5 pipeline=0 async=0 stalls=0 stall_ms=0 swap=600 at=periodic\nSHADER-LIVE-COUNT translate=0 pipeline=0 async=0 stalls=0 stall_ms=0 swap=900 at=exit-swap\n"
        self.assertEqual(self.an(t)["live"], (0, 0, 0))

    def test_live_lines_after_last_count_are_added(self):
        t = play() + "SHADER-LIVE translate key=1\nSHADER-LIVE pipeline key=2\nSHADER-LIVE pipeline key=3\n"
        r = self.an(t)
        self.assertEqual(r["live"], (1, 2, 0))
        self.assertEqual(H.verdict_of(r), "WARN")
        r = self.an("SHADER-LIVE translate key=1\n" + play())     # before the count: already in it
        self.assertEqual(r["live"], (0, 0, 0))

    def test_no_count_line_in_play_warns_but_not_in_prepare(self):
        self.assertTrue(any("no SHADER-LIVE-COUNT" in w for w in self.an(PREP + "FPS nWiiURecomp | 30.0 fps | 33.3 ms | swap 600\n")["warns"]))
        r = self.an(PREP)
        self.assertEqual((r["kind"], H.verdict_of(r)), ("prepare", "OK"))

    # ---- shader list / prewarm / scan
    def test_list_refused_fails(self):
        r = self.an(PREP.replace("list ok entries=420 merged=430 active=410", "list refused: pipeline key version 3 != 2") + play())
        self.assertEqual((H.verdict_of(r), r["list"]), ("FAIL", "REFUSED"))

    def test_failed_builds_fail(self):
        r = self.an(PREP.replace("skipped=0 failed=0 ps_exact", "skipped=0 failed=2 ps_exact") + play())
        self.assertTrue(any("2 list pipelines failed" in f for f in r["fails"]))
        r = self.an(PREP.replace("built=410 skipped=0 failed=0 hold=1", "built=409 skipped=0 failed=1 hold=1") + play())
        self.assertTrue(any("1 prewarm entries failed" in f for f in r["fails"]))

    def test_skipped_and_unresolved_warn(self):
        r = self.an(PREP.replace("skipped=0 failed=0 ps_exact=300 unresolved_vs=0 unresolved_ps=0 unresolved_legacy=0", "skipped=3 failed=0 ps_exact=300 unresolved_vs=1 unresolved_ps=2 unresolved_legacy=4") + play())
        self.assertEqual((r["skipped"], r["unresolved"]), (3, 7))
        self.assertEqual(H.verdict_of(r), "WARN")

    def test_old_list_line_without_resolve_fields(self):
        r = self.an(PREP.replace(" ps_exact=300 unresolved_vs=0 unresolved_ps=0 unresolved_legacy=0", "") + play())
        self.assertEqual((r["unresolved"], H.verdict_of(r)), (0, "OK"))

    def test_list_loaded_without_result_warns(self):
        r = self.an("\n".join(l for l in PREP.splitlines() if "built=410 staged" not in l) + "\n" + play())
        self.assertTrue(any("no list result" in w for w in r["warns"]))

    def test_hold_zero_fails(self):
        self.assertTrue(any("hold=0" in f for f in self.an(PREP.replace("total_ms=11100 hold=1", "total_ms=11100 hold=0") + play())["fails"]))
        self.assertTrue(any("without the hold" in f for f in self.an(PREP.replace("ms=9000 opt_runs", "ms=9000 opt_runs").replace("failed=0 hold=1", "failed=0 hold=0") + play())["fails"]))

    def test_missing_card_line_warns_when_a_list_loaded(self):
        r = self.an("\n".join(l for l in PREP.splitlines() if not l.startswith("SHADER-PREPARE ")) + "\n" + play())
        self.assertTrue(any("card never completed" in w for w in r["warns"]))

    def test_scan_variants(self):
        r = self.an(PREP.replace("variants=12/12", "variants=10/12") + play())
        self.assertTrue(any("rebuilt 10 of 12" in f for f in r["fails"]))
        r = self.an(PREP.replace("ran=1", "ran=0").replace("variants=12/12", "variants=0/12") + play())
        self.assertEqual(r["fails"], [])
        r = self.an(PREP.replace("failures=0", 'failures=0 why="refusing to scan"') + play())
        self.assertTrue(any("did not run cleanly" in w for w in r["warns"]))
        r = self.an(PREP.replace("failures=0", 'failures=0 why="marker"') + play())
        self.assertEqual(r["warns"], [])

    def test_patterns_agree_with_the_gate(self):
        # the health rules read the same lines as pm_shadergate: a clean log passes both, a refused list fails both
        ok, _ = G.judge_prepare(PREP); self.assertTrue(ok)
        ok, _ = G.judge_game(play()); self.assertTrue(ok)
        bad = PREP.replace("list ok entries=420 merged=430 active=410", "list refused: x")
        ok, _ = G.judge_prepare(bad); self.assertFalse(ok)
        self.assertEqual(H.verdict_of(self.an(bad + play())), "FAIL")
        live = play(live="translate=2 pipeline=0 async=0 stalls=0 stall_ms=0")
        ok, _ = G.judge_game(live); self.assertFalse(ok)
        self.assertEqual(H.verdict_of(self.an(live)), "WARN")

    # ---- prepare kind
    def test_prepare_kind_detection(self):
        self.assertEqual(self.an(PREP)["kind"], "prepare")
        self.assertEqual(self.an(PREP + play())["kind"], "play")
        self.assertEqual(self.an(PREP + play(), kind="prepare")["kind"], "prepare")
        self.assertEqual(self.an(PREP, kind="play")["kind"], "play")

    def test_prepare_skips_live_and_frozen_rules(self):
        r = self.an(PREP + "SHADER-LIVE-COUNT translate=40 pipeline=3 async=0 stalls=9 stall_ms=99 swap=1 at=x\n", kind="prepare")
        self.assertEqual((H.verdict_of(r), r["frozen"]), ("OK", "n/a"))

    def test_prepare_still_fails_on_crash(self):
        self.assertEqual(H.verdict_of(self.an(PREP + "GuestFault at 0x0\n")), "FAIL")

    # ---- crash / rc / exit
    def test_crash_lines(self):
        for bad in ("GuestFault: bad read", "Segmentation fault: 11", "Bus error", "Abort trap: 6", "terminate called after throwing", "STOP unsupported opcode",
                    "unhandled exception X", "FATAL: no", "Assertion failed: x", "panic: y"):
            r = self.an(play() + bad + "\n")
            self.assertEqual(H.verdict_of(r), "FAIL", bad)
            self.assertEqual(r["crash"], 1)
        self.assertIn("crash=1", H.line_of(self.an(play() + "FATAL x\n")))

    def test_non_crash_stop_is_fine(self):
        self.assertEqual(self.an(play() + "STOP instruction_budget\n")["fails"], [])

    def test_rc(self):
        for rc, bad in ((0, False), (124, False), (1, True), (134, True), (-11, True)):
            self.assertEqual(bool(self.an(play(), rc=rc)["fails"]), bad, rc)

    def test_exit_swap(self):
        self.assertEqual(self.an(play(), exit_swap=1800)["fails"], [])
        r = self.an(play(exit_swap=None), exit_swap=1800)
        self.assertTrue(any("not reached" in f for f in r["fails"]))
        r = self.an(play(exit_swap=1700), exit_swap=1800)
        self.assertTrue(any("EXIT-SWAP 1700 (wanted 1800)" in f for f in r["fails"]))
        self.assertEqual(self.an(play(exit_swap=None))["fails"], [])   # no --exit-swap: not required
        self.assertIn("exit=no", H.line_of(self.an(play(exit_swap=None))))

    # ---- frozen
    def test_frozen_by_swap_counter(self):
        r = self.an(play(swaps=(900, 900, 900)))
        self.assertEqual((r["frozen"], H.verdict_of(r)), ("FROZEN", "FAIL"))
        self.assertEqual(self.an(play(swaps=(1, 900, 900)))["frozen"], "no")
        self.assertEqual(self.an(play(swaps=(900, 900)))["frozen"], "n/a")
        self.assertEqual(self.an(play(swaps=(5, 5, 5, 6)))["frozen"], "no")

    def frames(self, data, ages):
        d = os.path.join(self.tmp, "fr%d" % len(os.listdir(self.tmp))); os.makedirs(d)
        for i, (b, a) in enumerate(zip(data, ages)):
            p = os.path.join(d, "frame_%04d.bmp" % i); open(p, "wb").write(b); os.utime(p, (time.time() - a,) * 2)
        return d

    def test_frozen_by_frame_dumps(self):
        d = self.frames([b"same"] * 4, [100, 80, 60, 40])
        r = self.an(play(swaps=(1, 2)), frames=d)
        self.assertEqual((r["frozen"], H.verdict_of(r)), ("FROZEN", "FAIL"))
        self.assertEqual(self.an(play(swaps=(1, 2)), frames=self.frames([b"same"] * 4, [5, 5, 5, 5]))["frozen"], "burst")
        self.assertEqual(self.an(play(swaps=(1, 2)), frames=self.frames([b"a", b"b", b"c", b"d"], [100, 80, 60, 40]))["frozen"], "no")
        self.assertEqual(self.an(play(swaps=(1, 2)), frames=self.frames([b"a", b"a"], [100, 80]))["frozen"], "n/a")
        self.assertEqual(self.an(play(swaps=(1, 2)), frames="/no/such/dir")["frozen"], "n/a")

    def test_moving_swaps_but_frozen_frames_still_fails(self):
        d = self.frames([b"same"] * 5, [200, 150, 100, 60, 20])
        self.assertEqual(self.an(play(), frames=d)["frozen"], "FROZEN")

    # ---- speed
    def test_fps_and_speed(self):
        r = self.an(play(fps=24.0, ratio=0.5))
        self.assertEqual((r["fps"], r["speed"]), (24.0, 0.5))
        self.assertIn("fps=24.0 speed=0.500", H.line_of(r))
        self.assertEqual(H.median([3.0, 1.0, 2.0, 10.0]), 2.5)

    def test_fps_min(self):
        self.assertEqual(self.an(play(fps=30.0), fps_min=25.0)["fails"], [])
        self.assertTrue(any("below 25.0" in f for f in self.an(play(fps=20.0), fps_min=25.0)["fails"]))
        self.assertTrue(any("mean fps -" in f for f in self.an("SHADER-LIVE-COUNT translate=0 pipeline=0 async=0 stalls=0 stall_ms=0 swap=1 at=x\n", fps_min=25.0)["fails"]))

    # ---- output / CLI
    def test_json_and_record(self):
        p = self.log(PREP + play())
        rc, out, _ = self.cli(p, "--json")
        d = json.loads(out)
        self.assertEqual((rc, d[0]["health"], d[0]["log"]), (0, "OK", "run.log"))
        rec = os.path.join(self.tmp, "hist.tsv")
        self.cli(p, "--record", rec); self.cli(p, "--record", rec)
        rows = open(rec).read().splitlines()
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[1].split("\t")[:3], ["run.log", "OK", "0"])
        self.assertEqual(rows[0].split("\t"), H.HIST_COLS)

    def test_exit_codes(self):
        ok = self.log(PREP + play(), "ok.log")
        warn = self.log(play(live="translate=1 pipeline=0 async=0 stalls=0 stall_ms=0"), "warn.log")
        bad = self.log(play() + "FATAL x\n", "bad.log")
        self.assertEqual(self.cli(ok)[0], 0)
        self.assertEqual(self.cli(warn)[0], 0)
        self.assertEqual(self.cli(warn, "--strict")[0], 1)
        self.assertEqual(self.cli(bad)[0], 1)
        self.assertEqual(self.cli(ok, bad)[0], 1)
        self.assertEqual(self.cli(ok, "--rc", "3")[0], 1)
        self.assertEqual(self.cli(ok, "--exit-swap", "1800")[0], 0)
        self.assertEqual(self.cli(ok, "--exit-swap", "99")[0], 1)

    def test_quiet_and_reason_lines(self):
        bad = self.log(play() + "FATAL x\n", "bad.log")
        rc, out, _ = self.cli(bad)
        self.assertTrue(out.startswith("HEALTH FAIL")); self.assertIn("    FAIL 1 crash line", out)
        self.assertEqual(len(self.cli(bad, "--quiet")[1].splitlines()), 1)

    def test_run_dir_judges_each_log(self):
        d = os.path.join(self.tmp, "rd")
        self.log(PREP + play(), "a.log", d); self.log(play() + "FATAL x\n", "b.log", d); self.log("x", "note.txt", d)
        rc, out, _ = self.cli(d)
        self.assertEqual(rc, 1)
        lines = [l for l in out.splitlines() if "HEALTH" in l]
        self.assertEqual([l.split()[0] for l in lines], ["a.log", "b.log"])

    def test_usage_and_errors(self):
        self.assertEqual(self.cli()[0], 2)
        rc, out, _ = self.cli("--help"); self.assertEqual(rc, 0); self.assertIn("HEALTH", out)
        p = self.log(play())
        for argv in ([p, "--nope"], [p, "--rc"], [p, "--rc", "x"], [p, "--kind", "weird"], [p, "--fps-min", "x"]):
            self.assertEqual(self.cli(*argv)[0], 2, argv)
        rc, _, err = self.cli("/no/such.log"); self.assertEqual(rc, 2); self.assertIn("run_health:", err)
        empty = os.path.join(self.tmp, "empty"); os.makedirs(empty)
        self.assertEqual(self.cli(empty)[0], 2)
        rc, out, _ = self.cli("/no/such.log", p); self.assertEqual(rc, 2); self.assertIn("HEALTH OK", out)     # the readable log is still judged


if __name__ == "__main__":
    unittest.main(verbosity=1)

#!/usr/bin/env python3
"""Unit tests for tools/yoshi_route.py (pad route maker for the Yoshi shader harvest): pure text, no game data."""
import os, sys, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import yoshi_route as R  # noqa: E402


def parse(lines):
    out = []
    for l in lines:
        p = l.split()
        out.append((int(p[0]), p[1], int(p[2])))
    return out


class TapRouteTest(unittest.TestCase):
    def test_taps_then_three_a(self):
        r = parse(R.tap_route("UP:25,LEFT:25", end=6000))
        taps = [x for x in r if x[1] in ("UP", "LEFT") and x[0] < 3600]
        self.assertEqual(taps, [(3300, "UP", 25), (3400, "LEFT", 25)])
        late_a = [x for x in r if 3500 <= x[0] < 4900 and x[1] == "A"]
        self.assertEqual(len(late_a), 10)
        self.assertEqual([x[0] for x in r], sorted(x[0] for x in r))
        self.assertTrue(all(x[0] < 6000 + 300 for x in r))  # wander cycles may overshoot `end` slightly

    def test_empty_spec_and_no_stray_taps(self):
        r = parse(R.tap_route("-", end=4000, style="none"))
        self.assertFalse(any(x[1] in ("UP", "RIGHT", "LEFT", "DOWN") for x in r))
        self.assertEqual([x for x in r if x[0] >= 3300 and x[1] == "A"][0][0], 3600)


class RouteTest(unittest.TestCase):
    def test_boot_spam_then_walk(self):
        r = parse(R.route(end=4000))
        self.assertEqual(r[0], (200, "A", 4))
        self.assertEqual([x[0] for x in r], sorted(x[0] for x in r))
        self.assertTrue(any(x[1] == "RIGHT" and x[0] >= 3700 for x in r))
        self.assertTrue(all(x[0] < 4000 for x in r))

    def test_rightrun_is_periodic_and_deterministic(self):
        a = R.route(end=6000, style="rightrun")
        self.assertEqual(a, R.route(end=6000, style="rightrun"))
        r = parse(a)
        jumps = [x[0] for x in r if x[1] == "A" and x[0] >= 3700]
        self.assertTrue(all(b - a_ == 90 for a_, b in zip(jumps, jumps[1:])))
        self.assertTrue(any(x[1] == "Y" for x in r))
        self.assertTrue(all(x[0] < 6000 for x in r))

    def test_cli_accepts_every_style(self):
        # nucps1: the CLI choices missed rightrun (yoshi_profile.sh failed before the boot).
        import subprocess
        with tempfile.TemporaryDirectory() as d:
            for style in ("plain", "flutter", "wander", "rightrun"):
                out = os.path.join(d, style + ".txt")
                subprocess.run([sys.executable, os.path.join(os.path.dirname(HERE), "yoshi_route.py"), out,
                                "--style", style, "--end", "5000"], check=True, capture_output=True)
                self.assertTrue(os.path.getsize(out) > 0)

    def test_rightrun_door_every_taps_up_alone(self):
        # nucps1: W1-7 needs UP alone at the first door; RIGHT must be released before every UP tap.
        r = parse(R.route(walk_from=3000, end=6000, style="rightrun", door_every=300))
        ups = [x for x in r if x[1] == "UP"]
        self.assertEqual(len(ups), 10)
        for t, _, n in ups:
            held = [x for x in r if x[1] == "RIGHT" and x[0] <= t < x[0] + x[2]]
            self.assertEqual(held, [], "RIGHT held during UP at %d" % t)
        self.assertEqual(parse(R.route(walk_from=3000, end=6000, style="rightrun")),
                         parse(R.route(walk_from=3000, end=6000, style="rightrun", door_every=0)))

    def test_flutter_style_has_held_jumps(self):
        r = parse(R.route(end=5000, style="flutter"))
        self.assertTrue(any(x[1] == "A" and x[2] >= 40 for x in r))
        self.assertTrue(any(x[1] == "Y" for x in r))
        self.assertTrue(all(x[0] < 5000 for x in r))

    def test_wander_style_backs_off_and_stays_in_range(self):
        r = parse(R.route(end=6000, style="wander"))
        self.assertTrue(any(x[1] == "LEFT" for x in r))
        self.assertTrue(any(x[1] == "A" and x[2] == 70 for x in r))
        self.assertEqual([x[0] for x in r], sorted(x[0] for x in r))

    def test_map_steps_hops_in_order(self):
        steps, walk = R.map_steps([("UP", 40), ("RIGHT", 15)], ["LEFT", "UP"])
        p = parse(steps)
        dirs = [x[1] for x in p if x[1] != "A"]
        self.assertEqual(dirs[:4], ["UP", "RIGHT", "LEFT", "UP"])
        self.assertEqual(dirs[4:], ["RIGHT", "UP"])  # Solo Start / card selection moves
        self.assertEqual(sum(1 for x in p if x[1] == "A"), 9)
        self.assertGreater(walk, max(x[0] for x in p))
        self.assertEqual([x[0] for x in p], sorted(x[0] for x in p))

    def test_cli_gate_writes_pad(self):
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "pad.txt")
            sys.argv = ["yoshi_route.py", out, "--gate", "UP:25", "--hops", "", "--end", "9000"]
            R.main()
            lines = open(out).read().splitlines()
            self.assertIn("3300 UP 25", lines)
            self.assertTrue(lines[-1].endswith(" A 8") or lines[-1].endswith(" RIGHT 100"))


if __name__ == "__main__":
    unittest.main()

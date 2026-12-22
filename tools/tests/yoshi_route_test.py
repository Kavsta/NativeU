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


class RouteTest(unittest.TestCase):
    def test_boot_spam_then_walk(self):
        r = parse(R.route(end=4000))
        self.assertEqual(r[0], (200, "A", 4))
        self.assertEqual([x[0] for x in r], sorted(x[0] for x in r))
        self.assertTrue(any(x[1] == "RIGHT" and x[0] >= 3700 for x in r))
        self.assertTrue(all(x[0] < 4000 for x in r))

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

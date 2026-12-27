#!/usr/bin/env python3
"""Unit test for tools/yoshi_profsum.py (synthetic log lines)."""
import os, sys, unittest
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import yoshi_profsum as P  # noqa: E402

LOG = """FPS nWiiURecomp | 30.0 fps | 33.4 ms | swap 650
RT-STATS swap=650 cmds=360 busy_ms=17.5 fences(n/ms per frame): serial=0.0/0.00ms drawdone=1.7/0.61ms swap=0.0/0.00ms
GPU-STAGE swap=650 reuse=0 frames=30 batches=90 draws=9000 passes=900 uploaded=90000000 vertex_requested=0
FPS nWiiURecomp | 50.0 fps | 20.0 ms | swap 1250
"""


class SumTest(unittest.TestCase):
    def test_parse_and_window(self):
        rows = P.parse(LOG.splitlines())
        self.assertEqual(rows[650]["cmds"], 360)
        self.assertAlmostEqual(rows[650]["draws"], 300.0)
        self.assertAlmostEqual(rows[650]["up_mb"], 3.0)
        w = dict(P.windows(rows))
        self.assertAlmostEqual(w[600]["busy"], 17.5)
        self.assertAlmostEqual(w[1200]["fps"], 50.0)
        self.assertEqual(P.windows(rows, lo=1000)[0][0], 1200)


if __name__ == "__main__":
    unittest.main()

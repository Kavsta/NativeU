#!/usr/bin/env python3
"""nxabwifi: tests for nxab.py (W-line parsing, CI math, ABBA order, block means, a fake server end to end)."""
import math
import os
import socket
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nxab  # noqa: E402

W = "W seq=7 arm=A1 settle=0 ms=500.0 frames=15 wall_ms_f=33.333 main_ms_f=30.000 render_ms_f=20.000 " \
    "cafe0_ms_f=-1.000 draws_f=3000.0 pi_mean=34.965 pi_p95=33.300 pi_max=66.600 pi_n=20"


class ParseTest(unittest.TestCase):
    def test_w(self):
        w = nxab.parse_w(W)
        self.assertEqual(w["arm"], "A1")
        self.assertAlmostEqual(w["main_ms_f"], 30.0)
        self.assertEqual(w["cafe0_ms_f"], -1.0)
        self.assertEqual(w["pi_n"], 20)

    def test_not_w(self):
        self.assertIsNone(nxab.parse_w("OK ARM A0"))
        self.assertIsNone(nxab.parse_w("HELLO nxab 1"))

    def test_words(self):
        self.assertEqual(nxab.parse_words(["NWIIU_NX_CORE3=audio,cafe2"]), [("NWIIU_NX_CORE3", "audio,cafe2")])
        with self.assertRaises(SystemExit):
            nxab.parse_words(["NOEQUALS"])


class StatsTest(unittest.TestCase):
    def test_mean_ci(self):
        m, h, n = nxab.mean_ci([10, 12, 14])
        self.assertAlmostEqual(m, 12)
        self.assertAlmostEqual(h, 4.303 * 2 / math.sqrt(3), places=3)
        self.assertEqual(n, 3)
        self.assertTrue(math.isnan(nxab.mean_ci([5])[1]))
        self.assertEqual(nxab.mean_ci([])[2], 0)

    def test_t95(self):
        self.assertAlmostEqual(nxab.t95(1), 12.706)
        self.assertAlmostEqual(nxab.t95(100), 1.96)
        self.assertTrue(math.isnan(nxab.t95(0)))

    def test_welch(self):
        d, h, df = nxab.welch_delta([10, 11, 10, 11], [8, 9, 8, 9])
        self.assertAlmostEqual(d, -2)
        self.assertLess(h, 2)  # clear difference
        d2, h2, _ = nxab.welch_delta([10, 11], [10, 11])
        self.assertAlmostEqual(d2, 0)
        self.assertGreater(h2, 0)
        self.assertTrue(math.isnan(nxab.welch_delta([1], [2])[1]))

    def test_abba(self):
        self.assertEqual(nxab.abba(2), ["A", "B", "B", "A", "A", "B", "B", "A"])

    def test_blocks(self):
        mk = lambda v, f=15: {"wall_ms_f": float(v), "frames": float(f)}
        wins = [(0, "A", mk(30)), (0, "A", mk(32)), (1, "B", mk(28)), (2, "B", mk(26)), (3, "A", mk(34)),
                (3, "A", mk(-1)), (3, "A", mk(50, 0))]
        b = nxab.block_means(wins, "wall_ms_f")
        self.assertEqual(b["A"], [31.0, 34.0])  # -1 (unknown) and 0-frame windows skipped
        self.assertEqual(b["B"], [28.0, 26.0])
        out = nxab.summarize(wins, "wall_ms_f")
        self.assertTrue(out[-1].startswith("delta B-A: -5.500"))


class FakeServer(threading.Thread):
    """Speaks the server side of nx/ab_proto.h well enough for one ABBA rep."""

    def __init__(self):
        super().__init__(daemon=True)
        self.ls = socket.socket()
        self.ls.bind(("127.0.0.1", 0))
        self.ls.listen(1)
        self.port = self.ls.getsockname()[1]
        self.sets = []

    def run(self):
        c, _ = self.ls.accept()
        f = c.makefile("rw")
        arm, seq, core3 = "-", 0, "off"
        c.settimeout(0.05)
        buf = ""
        while True:
            try:
                d = c.recv(4096).decode()
                if not d:
                    break
                buf += d
            except socket.timeout:
                pass
            while "\n" in buf:
                line, buf = buf.split("\n", 1)
                p = line.split()
                if p[0] == "HELLO":
                    c.sendall(b"HELLO nxab 1 port=0 win_ms=50 core3=1 pre=dns_blocked=4 dns_real=0 emummc=yes blank_prodinfo=on\n")
                elif p[0] == "SET":
                    self.sets.append((p[1], p[2]))
                    core3 = p[2]
                    c.sendall(f"OK SET {p[1]} {p[2]} use={p[2]}\n".encode())
                elif p[0] == "ARM":
                    arm = p[1]
                    c.sendall(f"OK ARM {arm}\n".encode())
                    seq += 1
                    c.sendall(f"W seq={seq} arm={arm} settle=1 ms=50 frames=2 wall_ms_f=99 main_ms_f=1 render_ms_f=1 cafe0_ms_f=1 draws_f=1 pi_mean=1 pi_p95=1 pi_max=1 pi_n=1\n".encode())
                elif p[0] == "QUIT":
                    c.sendall(b"BYE\n")
                    c.close()
                    return
            if arm != "-":
                seq += 1
                v = 30.0 if core3 == "off" else 27.0
                c.sendall(f"W seq={seq} arm={arm} settle=0 ms=50 frames=2 wall_ms_f={v + (seq % 3) * 0.1:.2f} main_ms_f=25 render_ms_f=20 cafe0_ms_f=5 draws_f=3000 pi_mean={v} pi_p95={v + 1} pi_max={v + 5} pi_n=2\n".encode())


class EndToEnd(unittest.TestCase):
    def test_abba_run(self):
        srv = FakeServer()
        srv.start()
        with tempfile.TemporaryDirectory() as d:
            rc = nxab.main(["127.0.0.1", "--port", str(srv.port), "--a", "NWIIU_NX_CORE3=off", "--b", "NWIIU_NX_CORE3=cafe2",
                            "--secs", "0.4", "--settle", "0", "--reps", "1", "--out", d])
            self.assertEqual(rc, 0)
            logs = sorted(os.listdir(d))
            self.assertEqual(len(logs), 2)
            tsv = open(os.path.join(d, [x for x in logs if x.endswith(".tsv")][0])).read().splitlines()
            self.assertGreater(len(tsv), 4)
            self.assertNotIn("\t99", "\n".join(tsv))  # settle windows dropped
            log = open(os.path.join(d, [x for x in logs if x.endswith(".log")][0])).read()
            self.assertIn("delta B-A: -3.0", log)
        self.assertEqual([v for _, v in srv.sets], ["off", "cafe2", "cafe2", "off"])


if __name__ == "__main__":
    unittest.main()

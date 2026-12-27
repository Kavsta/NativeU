#!/usr/bin/env python3
"""nxlive49: tests for nxlivelib.py + the live modes of nxdbg.py (synthetic data, fake server over a socketpair)."""
import io
import os
import socket
import struct
import sys
import tempfile
import threading
import unittest
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nxlivelib as lv  # noqa: E402
import nxdbg  # noqa: E402


def img(w, h, f):
    return w, h, bytes(c for y in range(h) for x in range(w) for c in f(x, y))


def stored_png(w, h, rgb):
    """PNG with stored deflate blocks, like the console encoder (nx/shot.h)."""
    raw = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    z = b"\x78\x01"
    for o in range(0, len(raw), 65535):
        blk = raw[o:o + 65535]
        z += bytes([1 if o + 65535 >= len(raw) else 0]) + struct.pack("<HH", len(blk), len(blk) ^ 0xFFFF) + blk
    z += struct.pack(">I", zlib.adler32(raw))

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)

    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", z) + chunk(b"IEND", b"")


def dksh(stage_type, code=64):
    ctl = 32 + 64
    b = bytearray(ctl + code)
    b[0:24] = struct.pack("<6I", 0x48534B44, 24, ctl, code, 32, 1)
    b[32:36] = struct.pack("<I", stage_type)
    return bytes(b)


class Pictures(unittest.TestCase):
    def test_png_roundtrip_and_ppm(self):
        a = img(300, 230, lambda x, y: ((x * 7) & 255, (y * 3) & 255, (x ^ y) & 255))
        self.assertEqual(lv.decode_image(stored_png(*a)), a)  # console format, several stored blocks
        self.assertEqual(lv.decode_image(lv.encode_png(*a)), a)
        ppm = b"P6\n2 1\n255\n" + bytes([1, 2, 3, 4, 5, 6])
        self.assertEqual(lv.decode_image(ppm), (2, 1, bytes([1, 2, 3, 4, 5, 6])))
        bad = bytearray(stored_png(*a))
        bad[20] ^= 1
        with self.assertRaises(ValueError):
            lv.decode_image(bytes(bad))

    def test_diff_stats_heatmap(self):
        a = img(10, 10, lambda x, y: (100, 100, 100))
        self.assertEqual(lv.diff_stats(a, a), {"max": 0, "mean": 0.0, "pct_over": 0.0, "psnr": float("inf")})
        b = img(10, 10, lambda x, y: (120, 100, 100) if x < 5 else (100, 100, 100))
        d = lv.diff_stats(a, b)
        self.assertEqual(d["max"], 20)
        self.assertAlmostEqual(d["mean"], 10.0)
        self.assertAlmostEqual(d["pct_over"], 50.0)
        self.assertAlmostEqual(d["psnr"], 10 * __import__("math").log10(255 * 255 / (400 / 6)), places=6)
        h = lv.heatmap(a, b)
        self.assertEqual(h[2][0:3], bytes([25 + 80, 25, 25]))
        self.assertEqual(h[2][3 * 9:3 * 9 + 3], bytes([25, 25, 25]))
        with self.assertRaises(ValueError):
            lv.diff_stats(a, img(5, 5, lambda x, y: (0, 0, 0)))

    def test_saturation_crop(self):
        grey = img(8, 8, lambda x, y: (90, 90, 90))
        green = img(8, 8, lambda x, y: (40, 160, 40) if x >= 4 else (90, 90, 90))
        self.assertEqual(lv.region_saturation(grey, (0, 0, 8, 8)), 0.0)
        self.assertAlmostEqual(lv.region_saturation(green, (4, 0, 4, 8)), 0.75)
        self.assertEqual(lv.crop(green, (4, 0, 4, 2)), (4, 2, bytes([40, 160, 40] * 8)))


class Draws(unittest.TestCase):
    def test_parse_and_keys(self):
        lines = ["R 0 pass=0 rt=640x360 fmt=4 ncol=1 depth=1 vs=00000000000000aa fs=0123456789abcdef fsv=plain prim=3 idx=36 inst=1 hwalpha=0 blend=0",
                 "R 1 pass=0 rt=640x360 fmt=4 ncol=1 depth=1 vs=00000000000000aa fs=fedcba9800000001 fsv=af prim=3 idx=6 inst=1 hwalpha=1 blend=1",
                 "R 2 pass=1 rt=320x180 fmt=4 ncol=1 depth=0 vs=00000000000000bb fs=0123456789abcdef fsv=pred prim=3 vtx=3 inst=1 hwalpha=0 blend=0",
                 "OK DRAWS n=3"]
        d = [x for x in map(lv.parse_draw, lines) if x]
        self.assertEqual(len(d), 3)
        self.assertEqual(d[1]["fsv"], "af")
        self.assertEqual(d[0]["idx"], 36)
        self.assertEqual(lv.keys_of(d, "frag"), ["0123456789abcdef.frag", "fedcba9800000001.frag"])
        self.assertEqual(lv.keys_of(d, "vert"), ["00000000000000aa.vert", "00000000000000bb.vert"])
        self.assertEqual(len(lv.keys_of(d, "both")), 4)


class Bisect(unittest.TestCase):
    def run_one(self, n, culprits):
        cands = ["k%03d" % i for i in range(n)]
        calls = []

        def fixed(sub):
            calls.append(len(sub))
            return all(c in sub for c in culprits)

        return lv.bisect(cands, fixed), calls

    def test_single_culprit_everywhere(self):
        for n in (1, 2, 3, 7, 64, 100):
            for pos in range(n):
                (keys, note), calls = self.run_one(n, ["k%03d" % pos])
                self.assertEqual((keys, note), (["k%03d" % pos], "found"))
                self.assertLessEqual(len(calls), 1 + 2 * max(1, (n - 1).bit_length()))

    def test_not_in_set_and_two_culprits(self):
        cands = ["a", "b", "c", "d"]
        self.assertEqual(lv.bisect(cands, lambda s: False)[0], [])
        (keys, note), _ = self.run_one(8, ["k001", "k006"])
        self.assertIn("both halves", note)
        self.assertTrue({"k001", "k006"} <= set(keys))
        (keys, note), _ = self.run_one(8, ["k000", "k001"])  # same half: still converges to that pair
        self.assertEqual(set(keys), {"k000", "k001"})
        self.assertEqual(lv.bisect([], lambda s: True), ([], "no candidates"))


class Dksh(unittest.TestCase):
    def test_check(self):
        self.assertEqual(lv.dksh_check(dksh(1), "frag"), "")
        self.assertIn("stage", lv.dksh_check(dksh(1), "vert"))
        self.assertIn("magic", lv.dksh_check(b"XXXX" + dksh(1)[4:], "frag"))
        self.assertIn("sizes", lv.dksh_check(dksh(1)[:-1], "frag"))
        self.assertEqual(lv.dksh_check(b"\0" * 10, "frag"), "too short")


class FakeConsole(threading.Thread):
    """Speaks the server protocol on one socket: noise lines between replies, SHOT binary, inject payload."""

    def __init__(self, sock, leaves_key="0123456789abcdef.frag"):
        super().__init__(daemon=True)
        self.s, self.buf, self.ovr, self.injected, self.sets = sock, b"", {}, {}, []
        self.leaves_key = leaves_key

    def picture(self):
        fixed = self.ovr.get(self.leaves_key) in ("plain", "base")
        return img(16, 9, lambda x, y: (40, 160, 40) if (fixed and x >= 8) else (90, 90, 90))

    def line(self):
        while b"\n" not in self.buf:
            d = self.s.recv(65536)
            if not d:
                return None
            self.buf += d
        l, self.buf = self.buf.split(b"\n", 1)
        return l.decode()

    def out(self, t, data=b""):
        self.s.sendall(b"S swaps=1 noise\nL log noise\n" + t.encode() + b"\n" + data)

    def run(self):
        while True:
            l = self.line()
            if l is None or l == "QUIT":
                return
            t = l.split()
            if t[0] == "HELLO":
                self.out("HELLO nxab 1 port=28780")
            elif t[0] == "SET":
                self.sets.append((t[1], t[2]))
                self.out("OK SET %s %s applied=gpu gen=%d" % (t[1], t[2], len(self.sets)))
            elif t[0] == "LIST":
                self.out("LW NWIIU_NX_BIND_SHADOW=1 dom=gpu src=boot values=0|1\nOK LIST")
            elif t[0] == "SHOT":
                p = stored_png(*self.picture())
                self.out("B shot %d png 16 9 present=5 ms=12" % len(p), p)
            elif t[0] == "DRAWS":
                self.out("R 0 pass=0 rt=640x360 fmt=4 ncol=1 depth=1 vs=00000000000000aa fs=1111111111111111 fsv=plain prim=3 idx=3 inst=1 hwalpha=0 blend=0\n"
                         "R 1 pass=0 rt=640x360 fmt=4 ncol=1 depth=1 vs=00000000000000aa fs=0123456789abcdef fsv=plain prim=3 idx=3 inst=1 hwalpha=0 blend=0\n"
                         "R 2 pass=0 rt=640x360 fmt=4 ncol=1 depth=1 vs=00000000000000aa fs=2222222222222222 fsv=af prim=3 idx=3 inst=1 hwalpha=0 blend=0\n"
                         "OK DRAWS n=3 present=7")
            elif t[0] == "SHADER" and t[1] == "override":
                self.ovr[t[2]] = t[3]
                self.out("OK SHADER %s %s" % (t[2], t[3]))
            elif t[0] == "SHADER" and t[1] == "revert":
                self.ovr.pop(t[2], None)
                self.out("OK SHADER %s default" % t[2])
            elif t[0] == "SHADER" and t[1] == "inject":
                n = int(t[3])
                while len(self.buf) < n:
                    self.buf += self.s.recv(65536)
                self.injected[t[2]], self.buf = self.buf[:n], self.buf[n:]
                self.ovr[t[2]] = "inject"
                self.out("OK SHADER %s inject %d B" % (t[2], n))
            else:
                self.out("ERR bad command")


class EndToEnd(unittest.TestCase):
    def setUp(self):
        a, b = socket.socketpair()
        self.console = FakeConsole(b)
        self.console.start()
        self.sock = a
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        self.console.join(2)
        self.console.s.close()

    def run_cli(self, argv, ask=None):
        out = io.StringIO()
        rc = nxdbg.run(["127.0.0.1"] + argv + ["--out", self.tmp, "--settle", "0"], out=out,
                       live_connect=lambda: lv.Live(None, sock=self.sock), ask=ask or (lambda q: "n"))
        return rc, out.getvalue()

    def test_set_list(self):
        rc, o = self.run_cli(["set", "NWIIU_NX_BIND_SHADOW", "0", "NWIIU_NX_DRAW_CULL", "verify"])
        self.assertEqual(rc, 0)
        self.assertEqual(self.console.sets, [("NWIIU_NX_BIND_SHADOW", "0"), ("NWIIU_NX_DRAW_CULL", "verify")])
        self.assertIn("applied=gpu", o)

    def test_shot_saved(self):
        rc, o = self.run_cli(["shot"])
        self.assertEqual(rc, 0)
        p = o.strip().split(" -> ")[-1]
        with open(p, "rb") as f:
            self.assertEqual(lv.decode_image(f.read())[:2], (16, 9))

    def test_inject(self):
        path = os.path.join(self.tmp, "fix.dksh")
        with open(path, "wb") as f:
            f.write(dksh(1))
        rc, o = self.run_cli(["inject", "0123456789abcdef.frag", path])
        self.assertEqual(rc, 0, o)
        self.assertEqual(self.console.injected["0123456789abcdef.frag"], dksh(1))

    def test_inject_stage_refused_on_laptop(self):
        path = os.path.join(self.tmp, "fix.dksh")
        with open(path, "wb") as f:
            f.write(dksh(1))
        rc, _ = self.run_cli(["inject", "0123456789abcdef.vert", path])
        self.assertEqual(rc, 2)
        self.assertEqual(self.console.injected, {})

    def test_bisect_saturation_oracle(self):
        rc, o = self.run_cli(["bisect", "--sat", "8,0,8,9", "0.5"])
        self.assertEqual(rc, 0, o)
        self.assertIn("bisect: found: 0123456789abcdef.frag", o)
        self.assertEqual(self.console.ovr, {}, "overrides reverted at the end")

    def test_bisect_interactive(self):
        answers = iter(["n", "y", "y", "n", "y"])  # baseline broken, all fixed, then halves
        rc, o = self.run_cli(["bisect"], ask=lambda q: next(answers))
        self.assertEqual(rc, 0, o)
        self.assertIn("bisect:", o)

    def test_compare_table(self):
        rc, o = self.run_cli(["compare", "0123456789abcdef.frag", "--b", "plain", "--shots", "2", "--tag", "t"])
        self.assertEqual(rc, 0, o)
        row = [l for l in o.splitlines() if l.startswith("| 0123")][0].split("|")
        self.assertEqual(float(row[2]), 70.0)        # max diff grey 90 -> green 160
        self.assertAlmostEqual(float(row[4]), 50.0)  # half the pixels
        self.assertEqual(float(row[6]), 0.0)         # noise floor of a still scene
        self.assertTrue(os.path.exists(os.path.join(self.tmp, "cmp-t-0123456789abcdef.frag-heat.png")))


if __name__ == "__main__":
    unittest.main()

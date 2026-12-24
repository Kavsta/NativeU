#!/usr/bin/env python3
"""wiiu_hot_order.py on synthetic profiles and a synthetic symbol table."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import wiiu_hot_order as hot  # noqa: E402


class HotOrderTest(unittest.TestCase):
    def test_tiers_and_address_order(self):
        counts = {0x02000100: 600, 0x02000010: 300, 0x02000200: 90, 0x02000004: 9, 0x02000300: 1,
                  0x02000400: 0}
        rows = hot.order([counts], hot=0.90, warm=0.999)
        self.assertEqual([(pc, tier) for pc, _, tier in rows],
                         [(0x02000010, 0), (0x02000100, 0),      # 60 % + 30 % reach the hot share
                          (0x02000004, 1), (0x02000200, 1),      # up to 99.9 %
                          (0x02000300, 2)])                      # ran, but in the tail; count 0 left out
        self.assertAlmostEqual(sum(share for _, share, _ in rows), 1.0)

    def test_profiles_are_normalised(self):
        long_run = {0x02000000: 1_000_000, 0x02000004: 1}
        short_run = {0x02000008: 10}
        rows = hot.order([long_run, short_run], hot=0.75, warm=1.0)
        shares = {pc: share for pc, share, _ in rows}
        self.assertAlmostEqual(shares[0x02000008], 0.5)           # the whole short run = half the weight
        self.assertEqual({pc for pc, _, tier in rows if tier == 0}, {0x02000000, 0x02000008})
        self.assertEqual(hot.order([{}, {0x02000000: 0}]), [])
        with self.assertRaises(ValueError):
            hot.order([long_run], hot=0.9, warm=0.5)

    def test_files_and_sizes(self):
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            (folder / "a.txt").write_text("02000100 600\n02000010 300\n02000200 100\n")
            self.assertEqual(hot.main(["order", str(folder / "a.txt"), "-o", str(folder / "o.txt"),
                                       "--hot", "0.9", "--warm", "1"]), 0)
            self.assertEqual((folder / "o.txt").read_text(),
                             "02000010 300000 0\n02000100 600000 0\n02000200 100000 1\n")
            # hot blocks packed at 0x4000 (two of 0x100 bytes), the warm one a page further on
            (folder / "nm.txt").write_text(
                "0000000000004000 T _recomp_02000010\n0000000000004100 T _recomp_02000100\n"
                "0000000000004200 T _other\n0000000000008000 T _recomp_02000200\n"
                "0000000000008040 T _end\n0000000000009000 D _data\n")
            report = hot.sizes(hot.read_order(folder / "o.txt"), hot.read_symbols(folder / "nm.txt"),
                               page=0x4000)
            self.assertEqual(report[0], {"blocks": 2, "bytes": 0x200, "span": 0x200, "pages": 1})
            self.assertEqual(report[1], {"blocks": 1, "bytes": 0x40, "span": 0x40, "pages": 1})
            (folder / "bad.txt").write_text("02000100 x\n")
            self.assertEqual(hot.main(["order", str(folder / "bad.txt"), "-o", str(folder / "o2.txt")]), 1)


if __name__ == "__main__":
    unittest.main()

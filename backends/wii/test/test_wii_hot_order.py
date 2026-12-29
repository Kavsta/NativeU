# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""platform/switch/tools/wii_hot_order.py: the section ordering file from a sampler profile. Synthetic samples."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "platform/switch/tools"))
import wii_hot_order  # noqa: E402
import wii_prof  # noqa: E402

NM = """0000000000000000 T __start__
0000000000000000 T _start
0000000000001000 T s_80001000
0000000000001100 T s_80002000
0000000000001200 t rd32
0000000000001300 T svcArbitrateLock
0000000000001400 T helper.part.0
0000000000001500 T cold_one
"""


def samples(rows):
    return "YEXPPROFT1 2\ngame\ngx\nbase 5240dbd000\n" + "\n".join(rows) + "\n"


class HotOrderTest(unittest.TestCase):
    def order(self, rows, **kw):
        tags, base, records = wii_prof.parse(samples(rows))
        w = wii_hot_order.weights(records, wii_prof.Symbols(NM))
        return w, wii_hot_order.order_text(w, **kw)

    def test_weights_and_order(self):
        rows = ["0 1210 1010 g80001000"] * 5 + ["0 1010"] * 3 + ["1 1110"] * 2 + ["0 1310 1010"] * 50 + ["1 1404"] + ["0 1510"]
        w, (text, names) = self.order(rows)
        # rd32: 5 running samples (10); s_80001000: 3 own (6) + caller of 5 rd32 samples (5) = 11; the kernel wait
        # (svcArbitrateLock) never counts, its caller only through running samples
        self.assertEqual(w["rd32"], 10)
        self.assertEqual(w["s_80001000"], 11)
        self.assertNotIn("svcArbitrateLock", w)
        self.assertEqual(names[:3], ["s_80001000", "rd32", "s_80002000"])
        self.assertIn("helper.part.0", names)
        lines = text.splitlines()
        self.assertEqual(lines[1], ".text : {")
        self.assertIn("KEEP (*(.crt0))", lines[2])  # libnx's crt0 stays first
        self.assertEqual(lines[3], "  *(.text.s_80001000 .text.hot.s_80001000)")
        self.assertEqual(lines[-1], "}")

    def test_minimum_align_and_cap(self):
        rows = ["0 1210"] * 4 + ["0 1510"]
        _, (text, names) = self.order(rows, minimum=3)
        self.assertEqual(names, ["rd32"])  # cold_one (2) under the minimum
        _, (text, names) = self.order(rows, align=64)
        self.assertEqual(text.count(". = ALIGN(64);"), len(names))
        _, (text, names) = self.order(rows, most=1)
        self.assertEqual(names, ["rd32"])

    def test_same_profile_same_file(self):
        rows = ["0 1210", "0 1510", "0 1110", "0 1010"]
        self.assertEqual(self.order(rows)[1][0], self.order(list(reversed(rows)))[1][0])

    def test_swhd_hot_list(self):
        w = {"s_80001000": 60, "s_80002000": 30, "s_80003000.part.0": 8, "s_80003000": 1, "rd32": 500, "s_80004000": 1}
        text, listed = wii_hot_order.swhd_hot_text(w, share=0.9)
        self.assertEqual(listed, ["80001000", "80002000"])  # 90 of 100: rd32 (not guest code) never listed
        _, listed = wii_hot_order.swhd_hot_text(w, share=0.99)
        self.assertEqual(listed, ["80001000", "80002000", "80003000"])
        _, listed = wii_hot_order.swhd_hot_text(w, share=1.0)
        self.assertEqual(listed, ["80001000", "80002000", "80003000", "80004000"])  # a clone counts for its function
        self.assertTrue(text.startswith("# "))
        self.assertEqual(text.splitlines()[1], "80001000")

    def test_cli(self):
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "p.txt").write_text(samples(["0 1210"] * 3))
            (Path(folder) / "nm.txt").write_text(NM)
            out = Path(folder) / "o.ld"
            self.assertEqual(wii_hot_order.main([str(Path(folder) / "p.txt"), "--nm", str(Path(folder) / "nm.txt"), "-o", str(out)]), 0)
            self.assertIn("*(.text.rd32 .text.hot.rd32)", out.read_text())


if __name__ == "__main__":
    unittest.main()

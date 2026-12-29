#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) Tests of tools/swhdbase/so_aot_count.py on synthetic nm output (no game data, no ELF).
import os, subprocess, sys, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import so_aot_count as s  # noqa: E402

TABLE = "000000000319fd78 0000000000000720 d yexp_so::aot_table(unsigned long*)::t\n"
FUNC = "00000000000de210 0000000000000018 T yexp_so::aot_table(unsigned long*)\n"


class AotCountTest(unittest.TestCase):
    def test_table(self):
        self.assertEqual(s.count_from_nm(FUNC + TABLE), 38)  # 0x720 / 0x30 (base/p7 build, 38 kernels)

    def test_stub(self):
        self.assertEqual(s.count_from_nm(FUNC), 0)
        self.assertEqual(s.count_from_nm(""), 0)

    def test_other_t_ignored(self):
        self.assertEqual(s.count_from_nm(FUNC + "0000000000000010 0000000000000028 d other::f()::t\n"), 0)

    def test_bad_size(self):
        with self.assertRaises(ValueError):
            s.count_from_nm("0000000000000010 0000000000000029 d yexp_so::aot_table(unsigned long*)::t\n")
        with self.assertRaises(ValueError):  # (the p6 layout, 38 x 0x28: not a whole number of p7 entries)
            s.count_from_nm("0000000000000010 00000000000005f0 d yexp_so::aot_table(unsigned long*)::t\n")

    def test_two_tables(self):
        with self.assertRaises(ValueError):
            s.count_from_nm(TABLE + TABLE)

    def test_cli(self):
        with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as f:
            f.write(FUNC + TABLE)
        try:
            r = subprocess.run([sys.executable, os.path.join(HERE, "so_aot_count.py"), "--nm-output", f.name],
                               capture_output=True, text=True)
            self.assertEqual((r.returncode, r.stdout.strip()), (0, "38"))
        finally:
            os.unlink(f.name)
        r = subprocess.run([sys.executable, os.path.join(HERE, "so_aot_count.py")], capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)


if __name__ == "__main__":
    unittest.main()

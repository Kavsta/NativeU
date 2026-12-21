#!/usr/bin/env python3
"""Exercise the save editor against synthetic data, including nested sections."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zlib

TOOL = Path(__file__).resolve().parents[1] / "pm_save_warp.py"

BODY = (b"<Header\ncourseName=Fld_AA\n>\n<Pouch\ncourse_name=Fld_AA\nmap_name=Fld_AA_Room1\n"
        b"bero_name=*1.00,2.00,3.00,4.00\nis_world_map=01\nlast_play_course=Fld_AA\n>\n")
FLAT = b"<Fld_AA\n>\n<Fld_AA_Room1\n>\n<Fld_BB\n>\n<Fld_BB_Yard\n>\n"
NESTED = (b"<Dispos\n<MOBJ\n<Fld_AA\n<Fld_AA_Room1\n>\n>\n<Fld_BB\n"
          b"<Fld_BB_Yard\n<Fld_BB_Decoration\n>\n>\n<Fld_BB_Room_2\n>\n>\n>\n>\n")


def save(body):
    return body + ("%08x" % zlib.crc32(body)).encode()


def run(*args):
    return subprocess.run([sys.executable, "-I", "-B", TOOL, *args], capture_output=True, text=True)


class WarpTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.src = Path(temp.name) / "in.bin"
        self.out = Path(temp.name) / "out.bin"
        self.src.write_bytes(save(BODY + FLAT))

    def warp(self, *options):
        return run("warp", self.src, "--map", "Fld_BB_Yard", "--out", self.out, *options)

    def test_round_trip(self):
        self.assertIn("map_name=Fld_AA_Room1", run("check", self.src).stdout)
        self.assertEqual(run("list", self.src).stdout.split(), ["Fld_AA_Room1", "Fld_BB_Yard"])
        result = self.warp("--bero", "*0.00,1.00,0.00,0.00", "--world-map", "0")
        self.assertEqual(result.returncode, 0, result.stderr)
        result = run("check", self.out)
        self.assertEqual(result.returncode, 0, result.stderr)
        for want in ("OK", "courseName=Fld_BB", "course_name=Fld_BB", "map_name=Fld_BB_Yard",
                     "bero_name=*0.00,1.00,0.00,0.00", "is_world_map=00", "last_play_course=Fld_AA"):
            self.assertIn(want, result.stdout)
        raw = self.out.read_bytes()
        self.assertEqual(raw, save(raw[:-8]))
        self.assertEqual(self.src.read_bytes(), save(BODY + FLAT))

    def test_nested_save(self):
        sub = b"<binder\nmap_name=do_not_edit\nother=\xff\n>\n"
        body = BODY.replace(b"<Pouch\n", b"<Pouch\n" + sub) + NESTED
        self.src.write_bytes(save(body.replace(b"\n", b"\r\n")))
        self.assertEqual(run("list", self.src).stdout.split(), ["Fld_AA_Room1", "Fld_BB_Yard", "Fld_BB_Room_2"])
        result = self.warp("--world-map", "1")
        self.assertEqual(result.returncode, 0, result.stderr)
        expected = body.replace(b"courseName=Fld_AA", b"courseName=Fld_BB").replace(
            b"course_name=Fld_AA", b"course_name=Fld_BB").replace(b"map_name=Fld_AA_Room1", b"map_name=Fld_BB_Yard")
        self.assertEqual(self.out.read_bytes(), save(expected.replace(b"\n", b"\r\n")))

    def test_refuses_overwrite(self):
        self.out.write_bytes(b"existing save")
        self.assertNotEqual(self.warp().returncode, 0)
        self.assertEqual(self.out.read_bytes(), b"existing save")
        self.assertNotEqual(run("warp", self.src, "--map", "Fld_BB_Yard", "--out", self.src).returncode, 0)
        self.assertEqual(self.src.read_bytes(), save(BODY + FLAT))

    @unittest.skipUnless(os.name == "posix", "POSIX file aliases")
    def test_refuses_aliases(self):
        for link in (os.link, os.symlink):
            link(self.src, self.out)
            self.assertNotEqual(self.warp().returncode, 0)
            self.assertEqual(self.src.read_bytes(), save(BODY + FLAT))
            self.out.unlink()

    def test_invalid_inputs_leave_no_output(self):
        for args in (("--world-map", "2"), ("--bero", "entry\nnew=field"), ("--bero", "a\rb"), ("--typo", "x")):
            with self.subTest(args=args):
                self.assertNotEqual(self.warp(*args).returncode, 0)
                self.assertFalse(self.out.exists())
        self.assertNotEqual(run("warp", self.src, "--map", "Fld_BB_Unknown", "--out", self.out).returncode, 0)
        self.assertFalse(self.out.exists())
        for bad in (BODY.replace(b"<Pouch\n", b"<Pouch\nmap_name=duplicate\n"),
                    BODY.replace(b"courseName", b"missing"), BODY + b"<open\n"):
            self.src.write_bytes(save(bad + FLAT))
            self.assertNotEqual(self.warp().returncode, 0)
            self.assertFalse(self.out.exists())
        self.src.write_bytes(BODY + FLAT + b"00000000")
        self.assertNotEqual(run("check", self.src).returncode, 0)
        self.assertNotEqual(self.warp().returncode, 0)
        self.assertFalse(self.out.exists())


if __name__ == "__main__":
    unittest.main()

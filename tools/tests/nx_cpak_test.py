#!/usr/bin/env python3
"""nx_cpak.py on synthetic trees: determinism, part split, verify (pack + source), interrupted packs, name clashes.
Set CPAK_READER=<content_pack_test binary> to also read the pack back with the C++ runtime reader (cross-check)."""
import os
import random
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parent.parent / "nx_cpak.py"


def run(*args, ok=True):
    r = subprocess.run([sys.executable, str(TOOL), *map(str, args)], capture_output=True, text=True)
    if ok and r.returncode != 0:
        raise AssertionError(r.stdout + r.stderr)
    return r


def tree(root):
    rnd = random.Random(5)
    files = {"Common/Big.BIN": 300000, "Common/a.txt": 5, "Common/Sub/Mid.dat": 70000, "Model/x.bfres": 1000,
             "empty.bin": 0}
    for name, size in files.items():
        p = root / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(bytes(rnd.getrandbits(8) for _ in range(size)))
    (root / "EmptyDir").mkdir()
    (root / "Common" / "._Big.BIN").write_bytes(b"appledouble")   # skipped
    (root / ".DS_Store").write_bytes(b"x")                         # skipped
    return files


class CpakTest(unittest.TestCase):
    def test_pack_verify_determinism(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            files = tree(t / "content")
            run("pack", t / "content", t / "a", "--part-cap", 350000)
            run("pack", t / "content", t / "b", "--part-cap", 350000)
            names = sorted(os.listdir(t / "a"))
            self.assertEqual(names, ["content.cpak", "content.cpak.000", "content.cpak.001"])
            for n in names:
                self.assertEqual((t / "a" / n).read_bytes(), (t / "b" / n).read_bytes(), f"deterministic {n}")
            info = run("info", t / "a" / "content.cpak").stdout
            self.assertIn(f"{len(files)} files, 4 dirs, 2 parts", info)
            run("verify", t / "a" / "content.cpak", "--src", t / "content")
            reader = os.environ.get("CPAK_READER")
            if reader:
                r = subprocess.run([reader, t / "a" / "content.cpak", t / "content"], capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertIn("cross-check OK: 5 files", r.stdout)
            # corruption in a part and a changed source are both caught
            p = t / "a" / "content.cpak.001"
            data = bytearray(p.read_bytes())
            data[100] ^= 1
            p.write_bytes(bytes(data))
            self.assertNotEqual(run("verify", t / "a" / "content.cpak", ok=False).returncode, 0)
            (t / "content" / "Common" / "a.txt").write_bytes(b"HELLO")
            self.assertNotEqual(run("verify", t / "b" / "content.cpak", "--src", t / "content", ok=False).returncode, 0)

    def test_repack_replaces_and_clash(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            tree(t / "content")
            run("pack", t / "content", t / "o", "--part-cap", 350000)
            # repack with one part: the old .001 must be gone (stale parts never survive)
            run("pack", t / "content", t / "o")
            self.assertEqual(sorted(os.listdir(t / "o")), ["content.cpak", "content.cpak.000"])
            (t / "content" / "Model" / "X.BFRES").write_bytes(b"y")
            r = run("pack", t / "content", t / "o2", ok=False)
            if os.path.exists(t / "content" / "Model" / "x.bfres") and os.path.samefile(
                    t / "content" / "Model" / "x.bfres", t / "content" / "Model" / "X.BFRES"):
                self.skipTest("case-insensitive host filesystem")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("clash", r.stdout + r.stderr)
            self.assertFalse((t / "o2" / "content.cpak").exists())


if __name__ == "__main__":
    unittest.main()

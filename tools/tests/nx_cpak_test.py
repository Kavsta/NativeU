#!/usr/bin/env python3
"""nx_cpak.py on synthetic trees: determinism, part split, verify (pack + source), interrupted packs, name clashes.
Set CPAK_READER=<content_pack_test binary> to also read the pack back with the C++ runtime reader (cross-check)."""
import os
import random
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parent.parent / "nx_cpak.py"
sys.path.insert(0, str(TOOL.parent))
import nx_cpak  # noqa: E402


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


def tree2(root):
    """Compressible, incompressible and mixed files (relsize: chunked zstd packs)."""
    rnd = random.Random(9)
    words = [b"yarn", b"wool", b"stitch", b"bead", b"button", b"\n", b"0123"]
    text = lambda n: b"".join(rnd.choice(words) for _ in range(n // 4))[:n]
    noise = lambda n: bytes(rnd.getrandbits(8) for _ in range(n))
    files = {"Stage/Text.gfa": text(700000), "Stage/noise.bfstm": noise(150000),
             "Stage/Sub/Mixed.bin": text(90000) + noise(80000) + text(50000), "a.txt": b"hello", "empty.bin": b""}
    for name, data in files.items():
        p = root / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    (root / "EmptyDir").mkdir()
    return files


class CpakZstdTest(unittest.TestCase):
    Z = ("--zstd", "--level", "5", "--chunk-kb", "64", "--threads", "3")

    def test_min_file_gain(self):
        # a file that shrinks less than --min-file-gain stays raw (streams: no decode on their reads)
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            rnd = random.Random(4)
            (t / "content").mkdir()
            # ~6 % compressible: 60 KiB of zeros in 1 MiB of noise
            (t / "content" / "bgm.bfstm").write_bytes(bytes(rnd.getrandbits(8) for _ in range(1 << 20)) + bytes(60 << 10))
            run("pack", t / "content", t / "a", *self.Z)
            self.assertIn("0 chunked files", run("info", t / "a" / "content.cpak").stdout)
            run("pack", t / "content", t / "b", *self.Z, "--min-file-gain", "3")
            self.assertIn("1 chunked files", run("info", t / "b" / "content.cpak").stdout)
            for d in "ab":
                self.assertIn("OK", run("verify", t / d / "content.cpak", "--src", t / "content").stdout)

    def test_only_prefix(self):
        # --only PREFIX: a sub-tree pack holds exactly the files below the prefixes, and equals those files
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            rnd = random.Random(6)
            for name in ("map/a.gfa", "map/deep/b.gfa", "snd/c.gfa", "top.txt"):
                (t / "content" / name).parent.mkdir(parents=True, exist_ok=True)
                (t / "content" / name).write_bytes(bytes(rnd.choice(b"abcd") for _ in range(90000)))
            run("pack", t / "content", t / "full")
            run("compress", t / "full" / "content.cpak", t / "sub", "--chunk-kb", 64, "--only", "map/")
            info = run("info", t / "sub" / "content.cpak").stdout
            self.assertIn("2 files", info)
            sub = t / "subsrc"
            shutil.copytree(t / "content" / "map", sub / "map")
            self.assertIn("OK", run("verify", t / "sub" / "content.cpak", "--src", sub).stdout)

    def test_zstd_pack_verify_determinism_reader(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            files = tree2(t / "content")
            run("pack", t / "content", t / "p1", *self.Z, "--part-cap", 200000)
            run("pack", t / "content", t / "p2", *self.Z, "--part-cap", 200000)
            names = sorted(p.name for p in (t / "p1").iterdir())
            self.assertGreaterEqual(len(names), 3)                       # index + at least 2 parts
            for n in names:
                self.assertEqual((t / "p1" / n).read_bytes(), (t / "p2" / n).read_bytes(), n)
            self.assertFalse(list((t / "p1").glob("*.tmp")))
            raw = sum(len(v) for v in files.values())
            stored = sum(p.stat().st_size for p in (t / "p1").iterdir())
            self.assertLess(stored, raw * 0.6)
            info = run("info", t / "p1" / "content.cpak").stdout
            self.assertIn("version 2: chunk 64 KiB", info)
            self.assertIn("2 chunked files", info)                       # noise, a.txt and the empty file stay raw
            self.assertIn("OK", run("verify", t / "p1" / "content.cpak", "--src", t / "content").stdout)
            reader = os.environ.get("CPAK_READER")
            if reader:
                r = subprocess.run([reader, str(t / "p1" / "content.cpak"), str(t / "content")], capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertIn("cross-check OK", r.stdout)

    def test_compress_from_pack_equals_pack_from_files(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            tree2(t / "content")
            run("pack", t / "content", t / "v1")                         # version 1
            run("pack", t / "content", t / "direct", *self.Z)
            run("compress", t / "v1" / "content.cpak", t / "conv", *self.Z[1:])
            for n in sorted(p.name for p in (t / "direct").iterdir()):
                self.assertEqual((t / "direct" / n).read_bytes(), (t / "conv" / n).read_bytes(), n)
            # version 2 -> version 2 with another chunk size: same content
            run("compress", t / "conv" / "content.cpak", t / "again", "--level", "3", "--chunk-kb", "16", "--threads", "2")
            self.assertIn("OK", run("verify", t / "again" / "content.cpak", "--src", t / "content").stdout)
            self.assertIn("chunk 16 KiB", run("info", t / "again" / "content.cpak").stdout)
            r = run("compress", t / "v1" / "content.cpak", t / "v1", ok=False)
            self.assertNotEqual(r.returncode, 0)                          # never onto the source pack

    def test_dry_run_and_corruption(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            tree2(t / "content")
            out = run("pack", t / "content", t / "dry", *self.Z, "--dry-run").stdout
            self.assertIn("dry run", out)
            self.assertFalse((t / "dry").exists())
            run("pack", t / "content", t / "p", *self.Z)
            part = t / "p" / "content.cpak.000"
            data = bytearray(part.read_bytes())
            data[4096 + 30] ^= 0x40                                       # inside a chunk of an early file
            part.write_bytes(bytes(data))
            r = run("verify", t / "p" / "content.cpak", ok=False)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("BAD", r.stdout)
            r = run("pack", t / "content", t / "q", "--zstd", "--chunk-kb", "100", ok=False)
            self.assertNotEqual(r.returncode, 0)                          # not a power of two

    def test_streamed_big_files(self):
        # files above WHOLE_MAX are streamed in segments (decided on the first one): same content, reader agrees
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            tree2(t / "content")
            env = dict(os.environ, NX_CPAK_WHOLE_MAX="100000", NX_CPAK_SEGMENT="131072")
            r = subprocess.run([sys.executable, str(TOOL), "pack", str(t / "content"), str(t / "p"), *self.Z],
                               capture_output=True, text=True, env=env)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("OK", run("verify", t / "p" / "content.cpak", "--src", t / "content").stdout)
            reader = os.environ.get("CPAK_READER")
            if reader:
                r = subprocess.run([reader, str(t / "p" / "content.cpak"), str(t / "content")], capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_dictionary(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            files = tree2(t / "content")
            (t / "dict.bin").write_bytes(files["Stage/Text.gfa"][:20000])
            run("pack", t / "content", t / "p", *self.Z, "--dict", t / "dict.bin")
            self.assertIn("dict 20000 B", run("info", t / "p" / "content.cpak").stdout)
            self.assertIn("OK", run("verify", t / "p" / "content.cpak", "--src", t / "content").stdout)
            reader = os.environ.get("CPAK_READER")
            if reader:
                r = subprocess.run([reader, str(t / "p" / "content.cpak"), str(t / "content")], capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


class CpakLz4Test(unittest.TestCase):
    """--lz4: LZ4-HC block chunks (method 2) in the same version-2 index."""
    L = ("--lz4", "--chunk-kb", "64", "--threads", "3")

    def test_lz4_pack_verify_determinism_methods(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            files = tree2(t / "content")
            run("pack", t / "content", t / "p1", *self.L, "--part-cap", 200000)
            run("pack", t / "content", t / "p2", *self.L, "--part-cap", 200000)
            for n in sorted(p.name for p in (t / "p1").iterdir()):
                self.assertEqual((t / "p1" / n).read_bytes(), (t / "p2" / n).read_bytes(), n)
            info = run("info", t / "p1" / "content.cpak").stdout
            self.assertIn("2 chunked files (2 lz4)", info)
            self.assertIn("OK", run("verify", t / "p1" / "content.cpak", "--src", t / "content").stdout)
            idx = nx_cpak.read_index(str(t / "p1" / "content.cpak"))
            self.assertEqual({f[7] for f in idx["files"] if f[7]}, {nx_cpak.METHOD_LZ4})
            stored = sum(p.stat().st_size for p in (t / "p1").iterdir())
            self.assertLess(stored, sum(len(v) for v in files.values()) * 0.8)
            # zstd -> lz4 and back through compress: same content
            run("compress", t / "p1" / "content.cpak", t / "z", "--level", "3", "--chunk-kb", "16", "--threads", "2")
            self.assertIn("OK", run("verify", t / "z" / "content.cpak", "--src", t / "content").stdout)
            self.assertIn("(0 lz4)", run("info", t / "z" / "content.cpak").stdout)
            run("compress", t / "z" / "content.cpak", t / "l", "--lz4", "--threads", "2")
            self.assertIn("OK", run("verify", t / "l" / "content.cpak", "--src", t / "content").stdout)

    def test_lz4_damage_and_options(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            tree2(t / "content")
            run("pack", t / "content", t / "p", *self.L)
            idx = nx_cpak.read_index(str(t / "p" / "content.cpak"))
            entry = next(f for f in idx["files"] if f[0] == "Stage/Text.gfa")
            part = t / "p" / f"content.cpak.{entry[1]:03d}"
            data = bytearray(part.read_bytes())
            data[entry[2]] ^= 0xF0                                         # the first block's first token
            part.write_bytes(bytes(data))
            r = run("verify", t / "p" / "content.cpak", ok=False)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("BAD", r.stdout)
            r = run("pack", t / "content", t / "d", *self.L, "--dict", t / "content" / "a.txt", ok=False)
            self.assertNotEqual(r.returncode, 0)                          # dictionaries are zstd only



if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""tools/shader_seed.sh: skip-log keys -> seed -> merged into a cache (synthetic blobs)."""
import pathlib
import subprocess
import tempfile
import unittest

SEED = pathlib.Path(__file__).resolve().parents[1] / "shader_seed.sh"
A, B, C = "a" * 32, "0123456789abcdef" * 2, "c" * 32


def skip(key):
    return f"PREWARM-SKIP idx=1 why=vs key={key} vs_id={'0' * 32} cube=0 have_src=0\n"


def run(*args):
    return subprocess.run(["bash", str(SEED), *map(str, args)], capture_output=True, text=True)


class ShaderSeedTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        self.cache, self.seed, self.log = self.root / "cache", self.root / "seed", self.root / "log"
        (self.cache / "src").mkdir(parents=True)
        for key in (A, B, C):
            (self.cache / "src" / f"{key}.nwsrc").write_text("src " + key)
        (self.cache / "src" / f"{A}.nwcm").write_text("cube")
        self.log.write_text("noise\n" + skip(A) + skip(B) + skip(A))

    def names(self, path):
        return sorted(p.name for p in path.iterdir())

    def test_extract_takes_only_skipped_keys_with_sidecar(self):
        r = run("extract", self.log, self.cache, self.seed)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.names(self.seed), sorted([f"{A}.nwcm", f"{A}.nwsrc", f"{B}.nwsrc"]))

    def test_extract_missing_source_writes_nothing(self):
        (self.cache / "src" / f"{B}.nwsrc").unlink()
        r = run("extract", self.log, self.cache, self.seed)
        self.assertEqual(r.returncode, 4)
        self.assertFalse(self.seed.exists())

    def test_extract_log_without_skips_fails(self):
        self.log.write_text("SHADER-PREWARM entries=1 skipped=0\n")
        self.assertEqual(run("extract", self.log, self.cache, self.seed).returncode, 3)

    def test_install_merges_and_keeps_existing(self):
        run("extract", self.log, self.cache, self.seed)
        player = self.root / "player"
        (player / "src").mkdir(parents=True)
        (player / "src" / f"{A}.nwsrc").write_text("player's own")
        (player / "src" / f"{C}.nwsrc").write_text("other")
        r = run("install", self.seed, player)
        self.assertEqual((r.returncode, r.stdout), (0, "SHADER-SEED installed=2\n"), r.stderr)
        self.assertEqual((player / "src" / f"{A}.nwsrc").read_text(), "player's own")
        self.assertEqual((player / "src" / f"{B}.nwsrc").read_text(), "src " + B)
        self.assertEqual(self.names(player / "src"),
                         sorted([f"{A}.nwcm", f"{A}.nwsrc", f"{B}.nwsrc", f"{C}.nwsrc"]))
        self.assertEqual(run("install", self.seed, player).stdout, "SHADER-SEED installed=0\n")

    def test_install_without_seed_is_a_no_op(self):
        r = run("install", self.root / "none", self.root / "player")
        self.assertEqual(r.returncode, 0)
        self.assertFalse((self.root / "player").exists())


if __name__ == "__main__":
    unittest.main()

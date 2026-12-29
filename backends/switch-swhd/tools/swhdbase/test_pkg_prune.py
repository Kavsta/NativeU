#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Tests of tools/swhdbase/pkg_prune.py on synthetic package folders (no game data).
#   python3 tools/swhdbase/test_pkg_prune.py
import io, os, subprocess, sys, tempfile, time, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import pkg_prune  # noqa: E402


class PruneTest(unittest.TestCase):
    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.d = os.path.join(self.t.name, "pkg")
        os.makedirs(self.d)
        self.age = 0

    def tearDown(self):
        self.t.cleanup()

    def pkg(self, name, slot=None, branch=None, extra=""):
        p = os.path.join(self.d, name)
        os.makedirs(p)
        with open(os.path.join(p, "yexp-dkshcache.nxpak"), "w") as f: f.write("x")
        if slot is not None:
            with open(os.path.join(p, "PKGMETA"), "w") as f:
                f.write(f"slot={slot}\nbranch={branch}\nstamp={name}\n{extra}")
        self.age += 1  # later calls are newer
        t = time.time() - 10000 + self.age * 10
        os.utime(p, (t, t))
        return p

    def run_prune(self, **kw):
        kw.setdefault("out", io.StringIO())
        return pkg_prune.prune(self.d, kw.pop("slot", "int"), kw.pop("branch", "base/int"), **kw)

    def left(self):
        return sorted(os.listdir(self.d))

    def test_keeps_newest_three_of_own_line(self):
        for n in "abcde": self.pkg(n, "int", "base/int")
        removed = self.run_prune()
        self.assertEqual(sorted(os.path.basename(p) for p in removed), ["a", "b"])
        self.assertEqual(self.left(), ["c", "d", "e"])

    def test_other_slot_branch_and_legacy_untouched(self):
        self.pkg("exp-1228b-vs")                      # another build's pack: no PKGMETA
        self.pkg("exp-1228b-off")
        self.pkg("pmcs-32bde78f")
        self.pkg("bb403d9", "pack", "base/pack")      # other slot + branch
        self.pkg("o1", "int", "base/other")           # same slot, other branch
        self.pkg("o2", "intp", "base/int")            # same branch, other slot
        for n in ("n1", "n2", "n3", "n4"): self.pkg(n, "int", "base/int")
        self.run_prune()
        self.assertEqual(self.left(), sorted(["exp-1228b-vs", "exp-1228b-off", "pmcs-32bde78f", "bb403d9", "o1", "o2",
                                              "n2", "n3", "n4"]))

    def test_keep_file_and_protect_and_current(self):
        for n in ("k1", "k2", "k3", "k4", "x5", "x6", "x7"): self.pkg(n, "int", "base/int")
        kf = os.path.join(self.t.name, "KEEP")
        with open(kf, "w") as f: f.write("# hand kept\nk1   # console run\n\n")
        self.run_prune(keep_files=[kf, os.path.join(self.t.name, "missing")], protect=["k2,zz", " "], current="k3")
        self.assertEqual(self.left(), ["k1", "k2", "k3", "x5", "x6", "x7"])

    def test_referenced_by_arm_env_only(self):
        for n in ("r1", "r2", "r3", "s4", "s5", "s6"): self.pkg(n, "int", "base/int")
        refs = os.path.join(self.t.name, "refs")
        os.makedirs(os.path.join(refs, "arms", "yi-x"))
        os.makedirs(os.path.join(refs, "notes"))
        with open(os.path.join(refs, "arms", "yi-x", "nro.txt"), "w") as f: f.write("yexp-pkg/r1/yexp-r1.nro\n")
        with open(os.path.join(refs, "notes", "run-env.txt"), "w") as f: f.write("PKG=.../pkg/r2\n")
        with open(os.path.join(refs, "notes", "BOARD.md"), "w") as f: f.write("r3 mentioned on the board\n")
        os.makedirs(os.path.join(refs, "runs"))
        with open(os.path.join(refs, "runs", "env.txt"), "w") as f: f.write("r3\n")  # runs/ is skipped
        self.run_prune(refs=[refs])
        self.assertEqual(self.left(), ["r1", "r2", "s4", "s5", "s6"])

    def test_dry_run_and_keep_zero_and_missing_dir(self):
        for n in ("a", "b"): self.pkg(n, "int", "base/int")
        removed = self.run_prune(keep=0, dry_run=True)
        self.assertEqual(len(removed), 2)
        self.assertEqual(self.left(), ["a", "b"])
        self.assertEqual(pkg_prune.prune(os.path.join(self.t.name, "nope"), "int", "base/int", out=io.StringIO()), [])

    def test_symlink_and_files_never_removed(self):
        for n in ("a", "b", "c", "d"): self.pkg(n, "int", "base/int")
        os.symlink(os.path.join(self.d, "a"), os.path.join(self.d, "lnk"))
        with open(os.path.join(self.d, "x.log"), "w") as f: f.write("log")
        self.run_prune()
        self.assertEqual(self.left(), ["b", "c", "d", "lnk", "x.log"])

    def test_cli_prune_and_referenced(self):
        for n in ("a", "b", "c", "d"): self.pkg(n, "int", "base/int")
        env = os.path.join(self.t.name, "arm-env.txt")
        with open(env, "w") as f: f.write("pkg/b\n")
        py = [sys.executable, "-I", os.path.join(HERE, "pkg_prune.py")]
        r = subprocess.run(py + ["--referenced", "a b,zz", "--refs", env], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "b")
        r = subprocess.run(py + ["--dir", self.d, "--slot", "int", "--branch", "base/int", "--keep", "2",
                                 "--protect", "a"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.left(), ["a", "c", "d"])
        self.assertIn("kept a: protected", r.stdout)
        r = subprocess.run(py + ["--dir", self.d], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)


if __name__ == "__main__":
    unittest.main()

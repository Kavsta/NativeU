#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) Tests of tools/swhdbase/pkg_env_check.py on synthetic package/env files (no game data).
import os, subprocess, sys, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import pkg_env_check as c  # noqa: E402


class EnvCheckTest(unittest.TestCase):
    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.pkg = os.path.join(self.t.name, "pkg")
        os.makedirs(self.pkg)

    def tearDown(self):
        self.t.cleanup()

    def write(self, name, text):
        p = os.path.join(self.t.name, name)
        with open(p, "w") as f:
            f.write(text)
        return p

    def run_cli(self, *envs):
        r = subprocess.run([sys.executable, os.path.join(HERE, "pkg_env_check.py"), self.pkg] + list(envs),
                           capture_output=True, text=True)
        return r.returncode, r.stdout

    def test_words(self):
        w = c.read_words("# YEXP_REMOTE_FRESH=1\n\nA=1\n B = x=y \nno equals\n")
        self.assertEqual(w, {"A": "1", "B": "x=y"})

    def test_ok(self):
        with open(os.path.join(self.pkg, "PKGMETA"), "w") as f:
            f.write("slot=intp\nstrict_mul=vs\n")
        e = self.write("e.txt", "# c\nYEXP_STRICT_MUL=vs\nYEXP_REMOTE_FRESH=1\n")
        rc, out = self.run_cli(e)
        self.assertEqual(rc, 0, out)
        self.assertIn("strict_mul vs", out)

    def test_fresh_missing_or_commented_or_zero(self):
        for text in ("YEXP_STRICT_MUL=vs\n", "YEXP_STRICT_MUL=vs\n# YEXP_REMOTE_FRESH=1\n",
                     "YEXP_STRICT_MUL=vs\nYEXP_REMOTE_FRESH=0\n"):
            p = c.env_problems(c.read_words(text), "vs")
            self.assertEqual(len(p), 1, text)
            self.assertIn("YEXP_REMOTE_FRESH", p[0])

    def test_strict_mismatch_and_default_off(self):
        self.assertEqual(len(c.env_problems({"YEXP_REMOTE_FRESH": "1", "YEXP_STRICT_MUL": "all"}, "vs")), 1)
        self.assertEqual(len(c.env_problems({"YEXP_REMOTE_FRESH": "1"}, "vs")), 1)
        self.assertEqual(c.env_problems({"YEXP_REMOTE_FRESH": "1"}, "off"), [])
        self.assertEqual(c.env_problems({"YEXP_REMOTE_FRESH": "1", "YEXP_STRICT_MUL": "all"}, None), [])

    def test_cli_fails_any_bad(self):
        with open(os.path.join(self.pkg, "PKGMETA"), "w") as f:
            f.write("strict_mul=vs\n")
        good = self.write("g.txt", "YEXP_STRICT_MUL=vs\nYEXP_REMOTE_FRESH=1\n")
        bad = self.write("b.txt", "YEXP_STRICT_MUL=vs\n")
        rc, out = self.run_cli(good, bad)
        self.assertEqual(rc, 1)
        self.assertIn("b.txt", out)
        self.assertNotIn("g.txt", out)

    def test_cli_usage(self):
        r = subprocess.run([sys.executable, os.path.join(HERE, "pkg_env_check.py")], capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)


if __name__ == "__main__":
    unittest.main()

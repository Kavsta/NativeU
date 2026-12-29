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

    def test_aot_refused_on_empty_table(self):
        base = {"YEXP_REMOTE_FRESH": "1", "YEXP_STRICT_MUL": "vs"}
        for v in ("1", "2", "yes"):
            p = c.env_problems(dict(base, YEXP_SO_AOT=v), "vs", 0)
            self.assertEqual(len(p), 1, v)
            self.assertIn("so_aot_kernels=0", p[0])
        for v in ("0", "", "00"):
            self.assertEqual(c.env_problems(dict(base, YEXP_SO_AOT=v), "vs", 0), [], v)
        self.assertEqual(c.env_problems(base, "vs", 0), [])
        self.assertEqual(c.env_problems(dict(base, YEXP_SO_AOT="1"), "vs", 38), [])
        self.assertEqual(c.env_problems(dict(base, YEXP_SO_AOT="1"), "vs", None), [])  # older package: unknown

    def test_whole_needs_aot_and_kernels(self):  # (base/p7) YEXP_SO_WHOLE
        ok = {"YEXP_REMOTE_FRESH": "1", "YEXP_STRICT_MUL": "vs", "YEXP_SO_WHOLE": "1"}
        p6 = dict(c.P6_DEFAULTS)
        self.assertEqual(c.env_problems(ok, "vs", 38, p6), [])                      # AOT on by the built-in default
        self.assertEqual(len(c.env_problems(ok, "vs", 0, p6)), 2)                    # AOT refused + WHOLE refused
        self.assertIn("YEXP_SO_AOT is off", c.env_problems(dict(ok, YEXP_SO_AOT="0"), "vs", 38, p6)[0])
        self.assertIn("needs it", c.env_problems(ok, "vs", 38, {})[0])               # a pre-p6 package: AOT unset = off
        self.assertEqual(c.env_problems(dict(ok, YEXP_SO_WHOLE="0"), "vs", 0, {}), [])

    def test_aot_count_from_package_files(self):
        with open(os.path.join(self.pkg, "PACKAGE.txt"), "w") as f:
            f.write("package abc (built ...; run env MUST have YEXP_STRICT_MUL=vs)\n" + "a" * 64 + "  x.nro\nso_aot_kernels=0\n")
        self.assertEqual(c.package_aot_kernels(self.pkg), 0)
        self.assertIsNone(c.package_strict(self.pkg))  # (PACKAGE.txt gives only the count)
        with open(os.path.join(self.pkg, "PKGMETA"), "w") as f:
            f.write("strict_mul=vs\nso_aot_kernels=38\n")
        self.assertEqual(c.package_aot_kernels(self.pkg), 38)  # PKGMETA wins
        e = self.write("aot.txt", "YEXP_STRICT_MUL=vs\nYEXP_REMOTE_FRESH=1\nYEXP_SO_AOT=1\n")
        rc, out = self.run_cli(e)
        self.assertEqual(rc, 0, out)
        self.assertIn("so_aot_kernels 38", out)
        with open(os.path.join(self.pkg, "PKGMETA"), "w") as f:
            f.write("strict_mul=vs\nso_aot_kernels=0\n")
        rc, out = self.run_cli(e)
        self.assertEqual(rc, 1, out)
        self.assertIn("aot.txt", out)

    def test_aot_unknown_count_value(self):
        with open(os.path.join(self.pkg, "PKGMETA"), "w") as f:
            f.write("strict_mul=vs\nso_aot_kernels=x\n")
        self.assertIsNone(c.package_aot_kernels(self.pkg))

    def test_p6_defaults_match_header(self):
        import re
        with open(os.path.join(HERE, "..", "..", "runtime", "src", "yexp", "yexp_word_defaults.h")) as f:
            h = f.read()
        rows = []
        for name in ("kYoshiP6[]", "kYoshiP6Core3[]"):
            table = h[h.index(name):]
            rows += re.findall(r'\{"(\w+)", "([^"]*)"\}', table[:table.index("};")])
        self.assertEqual(rows, c.P6_DEFAULTS)

    def test_p6_unset_aot_counts_as_on(self):
        base = {"YEXP_REMOTE_FRESH": "1", "YEXP_STRICT_MUL": "vs"}
        d = dict(c.P6_DEFAULTS)
        p = c.env_problems(base, "vs", 0, d)
        self.assertEqual(len(p), 1)
        self.assertIn("built-in default", p[0])
        self.assertEqual(c.env_problems(dict(base, YEXP_SO_AOT="0"), "vs", 0, d), [])
        self.assertEqual(c.env_problems(base, "vs", 38, d), [])
        self.assertEqual(c.env_problems(base, "vs", 0, {}), [])  # older package: unset = off

    def test_p6_package_meta_and_info(self):
        with open(os.path.join(self.pkg, "PACKAGE.txt"), "w") as f:
            f.write("package p (x)\nso_aot_kernels=38\nword_defaults=p6\n")
        self.assertEqual(c.package_defaults(self.pkg), dict(c.P6_DEFAULTS))
        with open(os.path.join(self.pkg, "PKGMETA"), "w") as f:
            f.write("strict_mul=vs\nso_aot_kernels=38\nword_defaults=p6\n")
        plain = self.write("plain.txt", "YEXP_STRICT_MUL=vs\nYEXP_REMOTE_FRESH=1\nYEXP_TEX_FIRST_N=256\n")
        off = self.write("off.txt", "YEXP_STRICT_MUL=vs\nYEXP_REMOTE_FRESH=1\nWWHD_DYNAMIC_RES=0\nYEXP_RDV_FAST=0\n")
        rc, out = self.run_cli(plain, off)
        self.assertEqual(rc, 0, out)
        self.assertIn("plain.txt: info: built-in defaults changed by the env: none (plain)", out)
        self.assertIn("off.txt: info: built-in defaults changed by the env: YEXP_RDV_FAST=0 (default 1), "
                      "WWHD_DYNAMIC_RES=0 (default 0.6)", out)
        with open(os.path.join(self.pkg, "PKGMETA"), "w") as f:
            f.write("strict_mul=vs\nso_aot_kernels=0\nword_defaults=p6\n")
        rc, out = self.run_cli(plain)
        self.assertEqual(rc, 1, out)
        with open(os.path.join(self.pkg, "PKGMETA"), "w") as f:
            f.write("strict_mul=vs\nso_aot_kernels=38\n")
        with open(os.path.join(self.pkg, "PACKAGE.txt"), "w") as f:
            f.write("package p (x)\nso_aot_kernels=38\n")
        self.assertEqual(c.package_defaults(self.pkg), {})
        rc, out = self.run_cli(plain)
        self.assertNotIn("info:", out)

    def test_p8_defaults_match_header(self):  # (base/p8)
        import re
        with open(os.path.join(HERE, "..", "..", "runtime", "src", "yexp", "yexp_word_defaults.h")) as f:
            h = f.read()
        table = h[h.index("kYoshiP8[]"):]
        self.assertEqual(re.findall(r'\{"(\w+)", "([^"]*)"\}', table[:table.index("};")]), c.P8_DEFAULTS)
        d = c.defaults_of("p8")
        self.assertEqual(d["YEXP_SO_WHOLE"], "1")
        self.assertEqual(d["YEXP_MUTEX_SPIN_US"], "50")
        self.assertNotIn("YEXP_IDX_KEEP", d)
        self.assertEqual(list(d)[:7], [k for k, _ in c.P6_DEFAULTS[:7]])
        self.assertEqual(c.defaults_of("p6"), dict(c.P6_DEFAULTS))
        self.assertEqual(c.defaults_of(None), {})

    def test_p8_default_whole_with_aot_off_is_fine(self):
        base = {"YEXP_REMOTE_FRESH": "1", "YEXP_STRICT_MUL": "vs", "YEXP_SO_AOT": "0"}
        self.assertEqual(c.env_problems(base, "vs", 38, c.defaults_of("p8")), [])
        self.assertEqual(len(c.env_problems(dict(base, YEXP_SO_WHOLE="1"), "vs", 38, c.defaults_of("p8"))), 1)

    def test_train_words_parse(self):
        self.assertIsNone(c.parse_train_words(""))
        self.assertIsNone(c.parse_train_words("A"))
        self.assertEqual(c.parse_train_words("default"), [("default", {})])
        self.assertEqual(c.parse_train_words("YEXP_SO_CPU=1|YEXP_SO_CPU=1,YEXP_IDX_KEEP=1"),
                         [("YEXP_SO_CPU=1", {"YEXP_SO_CPU": "1"}),
                          ("YEXP_SO_CPU=1,YEXP_IDX_KEEP=1", {"YEXP_SO_CPU": "1", "YEXP_IDX_KEEP": "1"})])

    def test_pgo_leaves(self):
        d = c.defaults_of("p8")
        conf = c.parse_train_words("YEXP_SO_CPU=1|YEXP_SO_CPU=1,YEXP_IDX_KEEP=1,YEXP_IDX_PERSIST=1")
        plain = {"YEXP_SO_CPU": "1", "YEXP_STATS": "300", "SCBL_PROFILE": "1"}  # (diag words are not PGO words)
        self.assertEqual(c.pgo_leaves(plain, d, conf), [])
        self.assertEqual(c.pgo_leaves(dict(plain, YEXP_IDX_KEEP="1", YEXP_IDX_PERSIST="1"), d, conf), [])
        self.assertEqual(c.pgo_leaves(dict(plain, YEXP_SO_WHOLE="1", YEXP_JOIN_FAST="0", YEXP_SO_AOT=""), d, conf),
                         [("YEXP_JOIN_FAST", "", "1"), ("YEXP_SO_AOT", "", "1")])  # 0 and "" are both off
        self.assertEqual(c.pgo_leaves(dict(plain, YEXP_SO_HELPER="1"), d, conf), [("YEXP_SO_HELPER", "1", "")])
        self.assertEqual(c.pgo_leaves(dict(plain, YEXP_IDX_KEEP="2", YEXP_IDX_PERSIST="2"), d, conf),
                         [("YEXP_IDX_KEEP", "2", ""), ("YEXP_IDX_PERSIST", "2", "")])  # a tie: the first config
        self.assertEqual(c.pgo_leaves(dict(plain, YEXP_IDX_KEEP="2", YEXP_IDX_PERSIST="1"), d, conf),
                         [("YEXP_IDX_KEEP", "2", "1")])  # the nearest config named
        self.assertEqual(c.pgo_leaves({}, d, conf), [("YEXP_SO_CPU", "", "1")])

    def test_train_words_cli_and_warning(self):
        env = self.write("train.txt", "YEXP_SO_CPU=1\nYEXP_SO_FAST=1\nYEXP_STATS=300\nYEXP_IDX_KEEP=0\n")
        r = subprocess.run([sys.executable, os.path.join(HERE, "pkg_env_check.py"), "--train-words", env, "YEXP_IDX_KEEP=1",
                            "YEXP_IDX_PERSIST=1"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "YEXP_IDX_KEEP=1,YEXP_IDX_PERSIST=1,YEXP_SO_CPU=1,YEXP_SO_FAST=1")
        self.assertEqual(c.train_words({"YEXP_STATS": "300"}), "default")
        # (review p8) an off value is recorded: a built-in default turned off is not the default config
        self.assertEqual(c.train_words({"YEXP_STATS": "300", "YEXP_IDX_KEEP": "0"}), "YEXP_IDX_KEEP=0")
        self.assertEqual(c.train_words({"YEXP_SO_WHOLE": ""}), "YEXP_SO_WHOLE=0")
        self.assertIn("YEXP_SO_MEMO_INVAL", c.PGO_WORDS)
        with open(os.path.join(self.pkg, "PACKAGE.txt"), "w") as f:
            f.write("package p (x)\nso_aot_kernels=38\nword_defaults=p8\npgo_train_words=YEXP_SO_CPU=1|YEXP_SO_CPU=1,YEXP_IDX_KEEP=1\n")
        with open(os.path.join(self.pkg, "PKGMETA"), "w") as f:
            f.write("strict_mul=vs\nso_aot_kernels=38\nword_defaults=p8\n")
        plain = self.write("plain.txt", "YEXP_STRICT_MUL=vs\nYEXP_REMOTE_FRESH=1\nYEXP_SO_CPU=1\n")
        helper = self.write("helper.txt", "YEXP_STRICT_MUL=vs\nYEXP_REMOTE_FRESH=1\nYEXP_SO_CPU=1\nYEXP_SO_HELPER=1\n")
        rc, out = self.run_cli(plain, helper)
        self.assertEqual(rc, 0, out)  # a warning is not a problem
        self.assertNotIn("plain.txt: warning", out)
        self.assertIn("helper.txt: warning: runs outside the PGO-trained configs", out)
        self.assertIn("YEXP_SO_HELPER=1 (trained off)", out)
        with open(os.path.join(self.pkg, "PKGMETA"), "a") as f:
            f.write("pgo_train_words=x\n")
        rc, out = self.run_cli(plain)
        self.assertIn("pgo_train_words=x cannot be read", out)

    def test_cli_usage(self):
        r = subprocess.run([sys.executable, os.path.join(HERE, "pkg_env_check.py")], capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""The unity checker against a small synthetic repository: it passes a full merge and fails when (a) a strand commit is
dropped, (b) a default is changed, (c) a test file is deleted, (d) a word is renamed; plus the port-in-another-repository
form, the waivers, the test runner and words_diff. Host only; needs git."""
import contextlib
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import unity_check  # noqa: E402
import unity_manifest  # noqa: E402
import unity_tests  # noqa: E402
import words_diff  # noqa: E402

H = "runtime/src/yexp/yexp_word_defaults.h"
C = "runtime/src/yexp/a.cpp"
TA = "tools/swhdbase/test_alpha.py"
TB = "tools/swhdbase/test_beta.py"


def table(spin):
    return 'inline constexpr Default kYoshi[] = {\n    {"YEXP_ALPHA", "1"},\n    {"YEXP_SPIN_US", "%s"},\n};\n' % spin


class Unity(unittest.TestCase):
    @classmethod
    def git(cls, *a, repo=None):
        env = dict(os.environ, GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@invalid", GIT_COMMITTER_NAME="t",
                   GIT_COMMITTER_EMAIL="t@invalid", GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
        return subprocess.run(["git", "-C", repo or cls.repo, *a], check=True, capture_output=True, env=env).stdout.decode()

    @classmethod
    def commit(cls, files, msg, repo=None):
        repo = repo or cls.repo
        for p, text in files.items():
            full = os.path.join(repo, p)
            if text is None:
                os.remove(full)
                continue
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "w") as f:
                f.write(text)
        cls.git("add", "-A", repo=repo)
        cls.git("commit", "-qm", msg, repo=repo)
        return cls.git("rev-parse", "HEAD", repo=repo).strip()

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="unity_st.")
        cls.repo = os.path.join(cls.tmp, "r")
        os.makedirs(cls.repo)
        cls.git("init", "-q", "-b", "main")
        cls.root = cls.commit({"CMakeLists.txt": "project(x)\n"}, "root")
        cls.git("checkout", "-qb", "base/a")
        cls.commit({H: table(50), TA: "def test_a():\n    assert 'YEXP_ALPHA'\n    assert 1\n",
                    C: 'int yexp_alpha_read() {\n    return getenv("YEXP_DIAG") ? 1 : 7;\n}\n'}, "strand a")
        cls.git("checkout", "-qb", "base/b", cls.root)
        cls.commit({"runtime/src/yexp/b.cpp": 'static bool beta = getenv("YEXP_BETA");\n',
                    TB: "def test_b():\n    assert 'YEXP_BETA'\n"}, "strand b")
        cls.git("checkout", "-qb", "good", "base/a")
        cls.git("merge", "-q", "--no-edit", "base/b")
        cls.strands = os.path.join(cls.tmp, "strands.tsv")
        with open(cls.strands, "w") as f:
            for n in ("a", "b"):
                f.write("%s\tbase/%s\t%s\tcommit\n" % (n, n, cls.root))
        cls.manifest = os.path.join(cls.tmp, "m.tsv")
        with contextlib.redirect_stdout(io.StringIO()):
            unity_manifest.main(["--repo", cls.repo, "--strands", cls.strands, "-o", cls.manifest])

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp)

    def check(self, target, waivers="", extra=()):
        w = os.path.join(self.tmp, "w.tsv")
        with open(w, "w") as f:
            f.write(waivers)
        out = os.path.join(self.tmp, "UNITY.txt")
        with contextlib.redirect_stdout(io.StringIO()):
            rc = unity_check.main([target, "--repo", self.repo, "--strands", self.strands, "--manifest", self.manifest,
                                   "--waivers", w, "-o", out, *extra])
        with open(out) as f:
            return rc, f.read()

    def mutant(self, name, files, frm="good"):
        self.git("checkout", "-qB", name, frm)
        self.commit(files, name)
        return self.check(name)

    def test_good_merge_passes(self):
        rc, out = self.check("good")
        self.assertEqual(rc, 0, out)
        self.assertIn("RESULT: PASS", out)

    def test_a_dropped_commit(self):
        rc, out = self.check("base/a")  # strand b never merged
        self.assertEqual(rc, 1)
        self.assertIn("strand b", out)
        self.assertIn("FAIL word     YEXP_BETA", out)

    def test_a_merge_that_keeps_ancestry_but_drops_the_content(self):
        rc, out = self.mutant("ours", {"runtime/src/yexp/b.cpp": None})
        self.assertEqual(rc, 1)
        self.assertIn("ancestor", out)
        self.assertIn("FAIL word     YEXP_BETA", out)

    def test_b_changed_default(self):
        rc, out = self.mutant("def", {H: table(200)})
        self.assertEqual(rc, 1)
        self.assertIn("FAIL default  kYoshi/YEXP_SPIN_US", out)
        self.assertIn("target has 200", out)

    def test_b_changed_fallback(self):
        rc, out = self.mutant("fall", {C: 'int yexp_alpha_read() {\n    return getenv("YEXP_DIAG") ? 1 : 8;\n}\n'})
        self.assertEqual(rc, 1, out)
        self.assertIn("FAIL reader   YEXP_DIAG", out)

    def test_c_deleted_test(self):
        rc, out = self.mutant("notest", {TA: None})
        self.assertEqual(rc, 1)
        self.assertIn("FAIL test     " + TA, out)

    def test_c_weakened_test(self):
        rc, out = self.mutant("weak", {TA: "def test_a():\n    assert 'YEXP_ALPHA'\n"})
        self.assertEqual(rc, 1)
        self.assertIn("FAIL asserts  " + TA, out)

    def test_c_commented_out_check(self):
        rc, out = self.mutant("comm", {TA: "def test_a():\n    assert 'YEXP_ALPHA'\n    # assert 1\n"})
        self.assertEqual(rc, 1, out)

    def test_c_one_strands_checks_lost_in_a_shared_file(self):
        self.git("checkout", "-qB", "s/x", "base/a")
        self.commit({TA: "def test_a():\n    assert 'YEXP_ALPHA'\n    assert 1\n    assert 'x'\n"}, "x")
        self.git("checkout", "-qB", "s/y", "base/a")
        self.commit({TA: "def test_a():\n    assert 'YEXP_ALPHA'\n    assert 1\n    assert 'y'\n"}, "y")
        strands = os.path.join(self.tmp, "s3.tsv")
        with open(strands, "w") as f:
            for n in ("x", "y"):
                f.write("%s\ts/%s\t%s\tcommit\n" % (n, n, self.root))
        rows = unity_manifest.build(self.repo, unity_check.load_strands(strands))
        lines = {r[3] for r in rows if r[0] == "asserts" and r[1] == TA}
        self.assertLessEqual({"assert 'x'#1", "assert 'y'#1"}, lines)

    def test_code_in_comments_is_not_there(self):
        rc, out = self.mutant("blk", {"runtime/src/yexp/b.cpp": '/*\nstatic bool beta = getenv("YEXP_BETA");\n*/\n'})
        self.assertIn("FAIL word     YEXP_BETA", out)
        rc, out = self.mutant("if0", {"runtime/src/yexp/b.cpp": '#if 0\nstatic bool beta = getenv("YEXP_BETA");\n#endif\n'})
        self.assertIn("FAIL word     YEXP_BETA", out)

    def test_default_moved_to_another_table(self):
        rc, out = self.mutant("tab", {H: table(50).replace("kYoshi", "kOther")})
        self.assertIn("FAIL default  kYoshi/YEXP_SPIN_US", out)

    def test_manifest_cannot_be_thinned(self):
        with open(self.manifest) as f:
            full = f.read()
        try:
            with open(self.manifest, "w") as f:
                f.write("".join(line for line in full.splitlines(True) if "YEXP_BETA" not in line))
            rc, out = self.check("good")
            self.assertIn("FAIL manifest stale", out)
        finally:
            with open(self.manifest, "w") as f:
                f.write(full)
        with self.assertRaises(SystemExit):  # dropping a strand needs --allow-rewind
            one = os.path.join(self.tmp, "one.tsv")
            with open(one, "w") as f:
                f.write("a\tbase/a\t%s\tcommit\n" % self.root)
            unity_manifest.main(["--repo", self.repo, "--strands", one, "-o", self.manifest])

    def test_regenerating_with_a_tree_strand(self):
        strands = os.path.join(self.tmp, "st.tsv")
        with open(strands, "w") as f:
            f.write("up\t%s\t%s\ttree\n" % (self.git("rev-parse", "base/a^{tree}").strip(), self.root))
        out = os.path.join(self.tmp, "mt.tsv")
        with contextlib.redirect_stdout(io.StringIO()):
            for _ in range(2):
                unity_manifest.main(["--repo", self.repo, "--strands", strands, "-o", out])

    def test_strand_on_the_shared_line_excuses_nothing(self):
        start = self.git("rev-parse", "good").strip()  # the shared line begins with the merge
        self.git("checkout", "-qB", "shared", "good")
        lost = self.commit({"runtime/src/yexp/b.cpp": None}, "shared line loses b's word")
        self.git("checkout", "-qB", "base/c", lost)
        self.commit({"runtime/src/yexp/c.cpp": 'static bool c = getenv("YEXP_GAMMA");\n'}, "strand c")
        strands = os.path.join(self.tmp, "s4.tsv")
        for kind, base in (("commit", self.root), ("ontop", lost)):
            with open(strands, "w") as f:
                for n in ("a", "b"):
                    f.write("%s\tbase/%s\t%s\tcommit\n" % (n, n, self.root))
                f.write("c\tbase/c\t%s\t%s\n" % (base, kind))
            if kind == "commit":
                with self.assertRaises(SystemExit):
                    unity_manifest.build(self.repo, unity_check.load_strands(strands), start)
            else:
                rows = unity_manifest.build(self.repo, unity_check.load_strands(strands), start)
                words = {r[1] for r in rows if r[0] == "word"}
                self.assertLessEqual({"YEXP_BETA", "YEXP_GAMMA"}, words)

    def test_d_renamed_word(self):
        rc, out = self.mutant("ren", {"runtime/src/yexp/b.cpp": 'static bool beta = getenv("YEXP_BETTA");\n'})
        self.assertEqual(rc, 1)
        self.assertIn("FAIL word     YEXP_BETA", out)

    def test_waiver(self):
        self.mutant("ren2", {"runtime/src/yexp/b.cpp": 'static bool beta = getenv("YEXP_BETTA");\n'})
        rc, out = self.check("ren2", "word:YEXP_BETA\trenamed\tme\nreader:YEXP_BETA\trenamed\tme\n")
        self.assertEqual(rc, 0, out)
        with self.assertRaises(SystemExit):
            self.check("ren2", "word:YEXP_BETA\t\n")

    def test_folder_target(self):
        self.git("checkout", "-q", "good")
        rc, out = self.check(self.repo)
        self.assertEqual(rc, 0, out)

    def test_later_value_replaces_the_older(self):
        self.git("checkout", "-qB", "base/a2", "base/a")
        self.commit({H: table(80)}, "newer default")
        strands = os.path.join(self.tmp, "s2.tsv")
        with open(strands, "w") as f:
            for n in ("a", "a2", "b"):
                f.write("%s\tbase/%s\t%s\tcommit\n" % (n, n, self.root))
        rows = unity_manifest.build(self.repo, unity_check.load_strands(strands))
        self.assertEqual({r[3] for r in rows if r[0] == "default" and r[1] == "kYoshi/YEXP_SPIN_US"}, {"80"})

    def test_port_in_another_repository(self):
        nu = os.path.join(self.tmp, "nu")
        os.makedirs(nu)
        self.git("init", "-q", "-b", "main", repo=nu)
        self.commit({"README": "x\n"}, "nativeu", repo=nu)
        self.git("checkout", "-q", "good")
        files = {}
        for p in (H, C, TA, TB, "runtime/src/yexp/b.cpp"):
            with open(os.path.join(self.repo, p)) as f:
                files["backends/sw/" + p] = f.read()
        self.commit(files, "squashed port", repo=nu)
        args = ["--target-repo", nu, "--prefix", "backends/sw/", "--overlay-base", self.root]
        rc, out = self.check("main", extra=args)
        self.assertEqual(rc, 0, out)
        self.assertIn("no-twin", out)
        rc, out = self.check("main", extra=args + ["--strict-commits"])
        self.assertEqual(rc, 1)
        os.remove(os.path.join(nu, "backends/sw", TB))
        self.commit({}, "drop a test", repo=nu)
        rc, out = self.check("main", extra=args)
        self.assertIn("FAIL test     " + TB, out)

    def test_patch_id_twin_across_repositories(self):
        nu = os.path.join(self.tmp, "nu2")
        os.makedirs(nu)
        self.git("init", "-q", "-b", "main", repo=nu)
        self.commit({"backends/sw/CMakeLists.txt": "project(x)\n"}, "base", repo=nu)
        for ref in ("base/a", "base/b"):
            files = {}
            for p in self.git("diff", "--name-only", self.root, ref).split():
                files["backends/sw/" + p] = self.git("show", "%s:%s" % (ref, p))
            self.commit(files, "port of " + ref, repo=nu)
        rc, out = self.check("main", extra=["--target-repo", nu, "--prefix", "backends/sw/", "--overlay-base", self.root,
                                            "--strict-commits"])
        self.assertEqual(rc, 0, out)

    def test_runner(self):
        d = tempfile.mkdtemp(dir=self.tmp)
        for name, body in (("tools/swhdbase/test_ok.py", ""), ("tools/swhdbase/test_bad.py", "raise SystemExit(1)\n"),
                           ("runtime/tools/new_thing_test.cpp", "")):
            os.makedirs(os.path.dirname(os.path.join(d, name)), exist_ok=True)
            with open(os.path.join(d, name), "w") as f:
                f.write(body)
        with contextlib.redirect_stdout(io.StringIO()):
            res = {p: (s, n) for s, p, n in unity_tests.run_tests(
                d, ["tools/swhdbase/test_ok.py", "tools/swhdbase/test_bad.py", "runtime/tools/new_thing_test.cpp",
                    "tools/swhdbase/test_gone.py"])}
        self.assertEqual(res["tools/swhdbase/test_ok.py"][0], "PASS")
        self.assertEqual(res["tools/swhdbase/test_bad.py"][0], "FAIL")
        self.assertIn("no runner", res["runtime/tools/new_thing_test.cpp"][1])
        self.assertEqual(res["tools/swhdbase/test_gone.py"], ("FAIL", "missing"))


class Words(unittest.TestCase):
    LOG = ("[env] --overlay x -> y: read OK, 1 words\n[env] YEXP_A=1\n[env] default YEXP_B=2\n"
           "[env] argument YEXP_C=3\n[words] YEXP_D=4 src=default\n[env] word defaults p8 (no core 3: x)\n")

    def cmp(self, want, **kw):
        return words_diff.compare(self.LOG, want, **kw)[0]

    def test_match_and_failures(self):
        want = {"YEXP_A": ("1", "env", ""), "YEXP_B": ("2", "default", ""), "YEXP_C": ("3", "env", ""),
                "YEXP_D": ("4", "default", ""), "YEXP_E": ("1", "default", "core3")}
        self.assertTrue(self.cmp(want))  # the core3 row is required ...
        self.assertEqual(self.cmp(want, no_core3=True), [])  # ... unless told, and the log agrees
        want.pop("YEXP_E")
        self.assertEqual(self.cmp(want), [])
        self.assertTrue(self.cmp(dict(want, YEXP_B=("9", "default", ""))))
        self.assertTrue(self.cmp(dict(want, YEXP_F=("1", "env", ""))))
        self.assertTrue(self.cmp(dict(want, YEXP_A=("1", "default", "")), strict_src=True))
        self.assertTrue(words_diff.compare("nothing", want)[0])

    def test_run_local_words(self):
        want = {"YEXP_SAVE_DIR": ("a", "env", "")}
        log = "[env] YEXP_SAVE_DIR=b\n"
        self.assertEqual(words_diff.compare(log, want)[0], [])
        self.assertTrue(words_diff.compare(log, want, strict_local=True)[0])

    def test_golden_from_tables(self):
        defaults = 'inline constexpr Default kYoshiP6[] = {\n    {"YEXP_A", "5"},  // {"YEXP_NOT", "1"}\n    {"YEXP_B", "2"},\n};\n'
        main = 'static constexpr Default kDefaults[] = {\n    {"YEXP_DIR", HOME "/save"}, {"YEXP_B", "9"},\n};\n'
        g = words_diff.golden({"YEXP_A": "1"}, main, defaults, "yoshi")
        self.assertEqual(g, {"YEXP_A": ("1", "env", ""), "YEXP_B": ("2", "default", "")})


if __name__ == "__main__":
    unittest.main()

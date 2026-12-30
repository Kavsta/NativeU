#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""(base/generic) Tests of generic_gen.py on synthetic sets, and of the checked-in set. pytest or plain python3."""
import contextlib
import io
import os
import shutil
import tempfile
import unittest

import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import generic_gen as g  # noqa: E402

SET = [("YEXP_A", "1", "runtime", "on", "e", "switch", "g1"),
       ("YEXP_B", "7", "runtime", "opt-in", "e", "switch", "g1"),
       ("YEXP_C", "1", "runtime", "on-detected", "e", "switch", "g1"),
       ("YEXP_H", "1", "harness", "on", "e", "switch", "g1")]
TABLES = """inline constexpr Default kYoshiP6[] = {
    {"YEXP_X", "1"},
};
inline constexpr Default kYoshiP8[] = {
    {"YEXP_Y", "1"},
};
inline constexpr Default kYoshiS2[] = {
    {"YEXP_S", "1"},
};
inline constexpr Default kYoshiP6Core3[] = {
    {"YEXP_Z", "1"},
};
inline constexpr char kHud[] = "YEXP_HUD";
inline constexpr Default kPmcs[] = {
    {kHud, "1"},
};
"""
COMMON = """static constexpr yexpwords::Default kDefaults[] = {
    {"YEXP_W", "1"}, %s
};
"""


class Tree(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.root)
        self.dir = os.path.join(self.root, "tools/swhdbase/generic")
        os.makedirs(self.dir)
        os.makedirs(os.path.join(self.root, "runtime/src/yexp"))
        self.put(g.TABLES_REL, TABLES)
        self.put(g.COMMON_REL, COMMON % "")
        self.tsv("generic_set", SET)
        self.tsv("overrides", [])
        self.tsv("detected", [])

    def put(self, rel, text):
        with open(os.path.join(self.root, rel), "w") as f:
            f.write(text)

    def tsv(self, name, rows):
        self.put("tools/swhdbase/generic/%s.tsv" % name, "# c\n" + "".join("\t".join(r) + "\n" for r in rows))

    def run_gen(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = g.main(["--root", self.root, *args])
        return rc, out.getvalue()

    def tables(self):
        return g.outputs(self.dir)[2]

    def test_policy_filter(self):
        for t in g.TITLES:
            self.assertEqual(self.tables()[t], [("YEXP_A", "1")])  # no opt-in, no undetected, no harness row
        self.tsv("detected", [("pmcs", "YEXP_C", "counter")])
        self.assertEqual(self.tables()["pmcs"], [("YEXP_A", "1"), ("YEXP_C", "1")])
        self.assertEqual(self.tables()["yoshi"], [("YEXP_A", "1")])

    def test_override_precedence(self):
        self.tsv("overrides", [("yoshi", "YEXP_A", "-", "why", "who"), ("pmcs", "YEXP_A", "2", "why", "who"),
                               ("pmcs", "YEXP_B", "9", "why", "who"), ("other", "YEXP_C", "-", "why", "who")])
        self.tsv("detected", [("other", "YEXP_C", "counter")])
        t = self.tables()
        self.assertEqual(t["yoshi"], [])
        self.assertEqual(t["pmcs"], [("YEXP_A", "2"), ("YEXP_B", "9")])
        self.assertEqual(t["other"], [("YEXP_A", "1")])

    def test_stale(self):
        self.assertEqual(self.run_gen()[0], 0)
        self.assertEqual(self.run_gen("--check")[0], 0)
        for rel in (g.HEADER_REL, g.GOLDEN_REL % "pmcs"):
            path = os.path.join(self.root, rel)
            with open(path) as f:
                good = f.read()
            self.put(rel, good.replace('"1"', '"2"').replace("\t1\t", "\t2\t"))
            rc, out = self.run_gen("--check")
            self.assertEqual(rc, 1)
            self.assertIn("stale: " + rel, out)
            self.put(rel, good)
        self.tsv("generic_set", SET[1:])  # a row dropped without regenerating
        self.assertEqual(self.run_gen("--check")[0], 1)
        os.remove(os.path.join(self.root, g.HEADER_REL))
        self.assertEqual(self.run_gen("--check")[0], 1)

    def test_check_writes_nothing(self):
        self.run_gen("--check")
        self.assertFalse(os.path.exists(os.path.join(self.root, g.HEADER_REL)))

    def test_bad_rows(self):
        for name, rows in (
                ("overrides", [("yoshi", "YEXP_A", "0", "", "who")]),        # no reason
                ("overrides", [("yoshi", "YEXP_A", "0", "why", "")]),        # no reviewer
                ("overrides", [("yoshi", "YEXP_A", "0", "why", "REVIEW-PENDING")]),
                ("overrides", [("yoshi", "YEXP_A", "0", "why", "PENDING-SONNET")]),
                ("overrides", [("yoshi", "YEXP_A", "0", "why")]),
                ("overrides", [("mario", "YEXP_A", "0", "why", "who")]),
                ("overrides", [("yoshi", "YEXP_NONE", "0", "why", "who")]),
                ("overrides", [("yoshi", "YEXP_H", "0", "why", "who")]),
                ("overrides", [("yoshi", "YEXP_A", "dev:1", "why", "who")]),
                ("overrides", [("yoshi", "YEXP_A", "0", "why", "who")] * 2),
                ("detected", [("pmcs", "YEXP_A", "counter")]),
                ("generic_set", SET + [SET[0]]),
                ("generic_set", [("YEXP_A", "1", "runtime", "maybe", "e", "switch", "g1")]),
                ("generic_set", [("YEXP_A", "1", "fw", "on", "e", "switch", "g1")]),
                ("generic_set", [("YEXP_A", "1", "runtime", "on", "", "switch", "g1")]),
                ("generic_set", [("YEXP_A", "-", "runtime", "on", "e", "switch", "g1")]),
                ("generic_set", [("HOME", "1", "runtime", "on", "e", "switch", "g1")])):
            self.tsv("generic_set", SET)
            self.tsv("overrides", [])
            self.tsv("detected", [])
            self.tsv(name, rows)
            rc, out = self.run_gen()
            self.assertEqual(rc, 1, (name, rows, out))
            self.assertFalse(os.path.exists(os.path.join(self.root, g.HEADER_REL)))

    def test_title_table_contradiction(self):
        self.put(g.TABLES_REL, TABLES.replace('{"YEXP_Y", "1"}', '{"YEXP_A", "0"}'))
        rc, out = self.run_gen()
        self.assertEqual(rc, 1)
        self.assertIn("kYoshiP8 sets YEXP_A=0", out)
        self.tsv("overrides", [("yoshi", "YEXP_A", "0", "why", "who")])
        self.assertEqual(self.run_gen()[0], 0)


    def test_override_on_opt_in_word_is_not_beaten_silently(self):
        self.put(g.TABLES_REL, TABLES.replace('{"YEXP_Y", "1"}', '{"YEXP_B", "1"}'))
        self.assertEqual(self.run_gen()[0], 0)  # opt-in, no override: the title table is free
        self.tsv("overrides", [("yoshi", "YEXP_B", "0", "why", "who")])
        rc, out = self.run_gen()
        self.assertEqual(rc, 1)
        self.assertIn("kYoshiP8 sets YEXP_B=1", out)

    def test_common_table_contradiction(self):
        self.put(g.COMMON_REL, COMMON % '{"YEXP_A", "0"},')
        rc, out = self.run_gen()
        self.assertEqual(rc, 1)
        self.assertIn("kDefaults sets YEXP_A=0", out)


    DIAG = SET + [("YEXP_STATS", "-", "diag", "off-in-release", "e", "switch", "g1")]

    def test_diag_word_is_never_a_default(self):
        self.tsv("generic_set", self.DIAG)
        for t in g.TITLES:
            self.assertNotIn("YEXP_STATS", dict(self.tables()[t]))
        for table, row in ((g.TABLES_REL, TABLES.replace('{"YEXP_Y", "1"}', '{"YEXP_STATS", "300"}')),
                           (g.TABLES_REL, TABLES.replace('{"YEXP_Y", "1"}', '{"YEXP_NEW_CENSUS", "1"}')),
                           (g.TABLES_REL, TABLES.replace('{"YEXP_Y", "1"}', '{"YEXP_SO_AOT", "2"}')),
                           (g.TABLES_REL, TABLES.replace('{"YEXP_Y", "1"}', '{"YEXP_JUMP_PROBE", "1"}'))):
            self.put(table, row)
            rc, out = self.run_gen()
            self.assertEqual(rc, 1, out)
        self.put(g.TABLES_REL, TABLES)
        self.put(g.COMMON_REL, COMMON % '{"YEXP_STATS", "300"},')
        self.assertIn("kDefaults sets diagnostic word YEXP_STATS", self.run_gen()[1])
        self.put(g.COMMON_REL, COMMON % "")
        for value in ("300", "1", "dev:"):  # an override without the dev: mark is refused
            self.tsv("overrides", [("yoshi", "YEXP_STATS", value, "why", "who")])
            self.assertEqual(self.run_gen()[0], 1, value)
        for name, rows in (("generic_set", SET + [("YEXP_STATS", "1", "diag", "off-in-release", "e", "switch", "g1")]),
                           ("generic_set", SET + [("YEXP_STATS", "1", "runtime", "on", "e", "switch", "g1")]),
                           ("generic_set", SET + [("YEXP_STATS", "-", "diag", "on", "e", "switch", "g1")])):
            self.tsv("overrides", [])
            self.tsv(name, rows)
            self.assertEqual(self.run_gen()[0], 1, rows[-1])

    def test_dev_only_override_is_left_out_of_release(self):
        self.tsv("generic_set", self.DIAG)
        self.tsv("overrides", [("yoshi", "YEXP_STATS", "dev:300", "why", "who")])
        self.assertEqual(self.run_gen()[0], 0)
        with open(os.path.join(self.root, g.HEADER_REL)) as f:
            dev, release = f.read().split("#ifndef YEXP_RELEASE")[1].split("#else")
        self.assertIn('{"YEXP_STATS", "300"}', dev)
        self.assertNotIn("YEXP_STATS", release)
        self.assertNotIn("YEXP_STATS", dict(self.tables()["yoshi"]))


class CheckedIn(unittest.TestCase):
    # catalog 3.1: these stay on for every title (a title leaves only by a reviewed override)
    PINNED = {"YEXP_AUDOUT_DRAIN": ("1", "runtime"), "YEXP_FS_CPAK": ("1", "runtime"),
              "YEXP_DYNRES_STEADY": ("1", "runtime"),
              "YEXP_PACK_REQUIRED": ("1", "harness")}

    def test_pinned_rows(self):
        have = {r["word"]: r for r in g.load()[0]}
        for word, (value, layer) in self.PINNED.items():
            self.assertIn(word, have)
            self.assertEqual((have[word]["value"], have[word]["layer"], have[word]["policy"]), (value, layer, "on"), word)

    def test_only_pinned_rows_default_on(self):
        self.assertEqual({r["word"] for r in g.load()[0] if r["policy"] in ("on", "on-detected")}, set(self.PINNED))

    OPT_IN = {"YEXP_AUDIO_PRIO", "WWHD_DK_DEPTH_COMPRESSION", "YEXP_LATE_FLIP_NOWAIT", "YEXP_LOAD_BOOST", "YEXP_NATIVE",
              "YEXP_JOIN_FAST", "YEXP_MUTEX_SPIN_US", "YEXP_DK_CANON_FETCH", "YEXP_TEX_FIRST_N",
              "YEXP_SHADER_SPEC"}

    def test_no_row_lost(self):
        rows = g.load()[0]
        self.assertEqual({r["word"] for r in rows if r["layer"] != "diag"}, set(self.PINNED) | self.OPT_IN)
        self.assertEqual(len([r for r in rows if r["layer"] == "diag"]), 28)  # (shared2: + YEXP_REMOTE_FRESH, the agent word)

    def test_opt_in_rows_say_what_they_need(self):
        for r in g.load()[0]:
            if r["policy"] == "opt-in":
                self.assertIn("needs: HW A/B on 2 titles", r["evidence"], r["word"])

    def test_current(self):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            rc = g.main(["--check"])
        self.assertEqual(rc, 0, out.getvalue())

    def test_overrides(self):
        _, overrides, _ = g.load()
        want = {(t, w): v for t in g.TITLES for w, v in (("WWHD_FPS", "dev:1"), ("YEXP_STATS", "dev:300"),
                                                  ("YEXP_SHOT_CHORD", "dev:1"))}
        want["yoshi", "YEXP_REMOTE_FRESH"] = "-"
        want["pmcs", "YEXP_REMOTE_FRESH"] = want["other", "YEXP_REMOTE_FRESH"] = "dev:1"  # (shared2: dev builds only)
        self.assertEqual({k: v["value"] for k, v in overrides.items()}, want)

    def test_shot_chord_is_not_read_in_release(self):
        with open(os.path.join(g.ROOT, "runtime/src/yexp/yexp_exit_switch.cpp")) as f:
            # (shared2) one switch: YEXP_DEV_TOOLS=OFF is the player build (CMake also defines YEXP_RELEASE=1 then)
            self.assertIn('    static const bool on = YEXP_DEV_TOOLS ? keys::shot_chord_on(getenv("YEXP_SHOT_CHORD")) : false;\n',
                          f.read())

    def test_cpak_reader_treats_1_as_unset(self):
        with open(os.path.join(g.ROOT, "runtime/src/hle/yexp_cpak_fs.cpp")) as f:
            self.assertIn('if (e && *e && strcmp(e, "1") != 0) {', f.read())


if __name__ == "__main__":
    unittest.main()

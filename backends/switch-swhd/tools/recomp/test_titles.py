#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""titles.py: the two title profiles, what is generated from them, and every refusal (synthetic folders)."""
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import builds  # noqa: E402
import titles  # noqa: E402

GOOD = '''name = "t1"
recomp_name = "T1"
title_id = "0005000010000001"
rpx = "a.rpx"
rpx_sha256 = "%s"
nacp_name = "t1 (research)"
game_dir = "sdmc:/switch/t1/content"
home = "sdmc:/switch/t1"
words = "other"

[features]
codecs = false
nativelib = false
frame_mode = false
thread_probes = false
audio_meter = false
lab_recorder = false

[build]
dir = "swhd-t1"
package_prefix = "t1"
remote_home = "sdmc:/switch/nxremote/t1"
strict_mul = "vs"
gen = "gen"
cmake = []
so_aot = false
''' % ("a" * 64)


def load_text(text, name="t1"):
    with tempfile.TemporaryDirectory() as d:
        os.mkdir(os.path.join(d, name))
        with open(os.path.join(d, name, "title.toml"), "w") as f:
            f.write(text)
        return titles.load(name, d)


class Repo(unittest.TestCase):
    def test_both_titles(self):
        self.assertEqual(titles.names(), ["pmcs", "yoshi"])
        y, p = titles.load("yoshi"), titles.load("pmcs")
        self.assertEqual((y["recomp_name"], y["title_id"], y["rpx"], y["words"]),
                         ("YOSHI", "0005000010184E00", "pj023.rpx", "yoshi"))
        self.assertEqual(y["rpx_sha256"], "30a26c9dacbb32e8c3dee0d7c080daf8499cba046e3b719ec127a7e3fc79f0fb")
        self.assertEqual((p["recomp_name"], p["title_id"], p["rpx"], p["words"]),
                         ("CNFP01", "000500001F600B00", "main.rpx", "pmcs"))
        self.assertEqual(p["rpx_sha256"], "6c6369eaf984994ac64cde79b4244a4622bab5dc153e0e07a4fe5f5d60d7f7b2")

    def test_builds_reads_the_same_files(self):
        self.assertEqual(set(builds.TITLES), {"blacklist", "yoshi", "pmcs"})
        self.assertEqual(builds.TITLES["yoshi"], {"name": "YOSHI", "title_id": "0005000010184E00",
                                                  "rpx_sha256": titles.load("yoshi")["rpx_sha256"],
                                                  "nativelib": True})
        old = os.environ.get("YEXP_TITLE")
        try:
            for t in ("yoshi", "pmcs"):
                builds.set_title(t)
                self.assertEqual(builds.hook_files(), [os.path.join(titles.TITLES_DIR, t, "hooks.txt")])
                self.assertTrue(os.path.isfile(builds.hook_files()[0]))
        finally:
            os.environ.pop("YEXP_TITLE") if old is None else os.environ.__setitem__("YEXP_TITLE", old)

    def test_generated_cmake(self):
        y, p = titles.cmake_text(titles.load("yoshi")), titles.cmake_text(titles.load("pmcs"))
        self.assertIn('set(YEXP_TITLE_DEFINES "YEXP_TITLE_YOSHI=1;YEXP_WORDS_TITLE=yoshi;YEXP_TITLE_FRAME_MODE=1")\n', y)
        self.assertIn('set(YEXP_TITLE_LINK_WRAP "f_02B38D54")\n', y)
        self.assertIn("set(YEXP_TITLE_CODECS OFF)\n", y)
        self.assertIn('set(YEXP_DEFAULT_HOME "sdmc:/switch/yexp")\n', y)
        self.assertIn('set(YEXP_TITLE_DEFINES "YEXP_TITLE_PMCS=1;YEXP_WORDS_TITLE=pmcs;YEXP_TITLE_THREAD_PROBES=1;'
                      'YEXP_TITLE_AUDIO_METER=1;YEXP_TITLE_LAB_RECORDER=1")\n', p)
        self.assertIn('set(YEXP_TITLE_LINK_WRAP "")\n', p)
        self.assertIn("set(YEXP_TITLE_CODECS ON)\n", p)
        self.assertIn('set(YEXP_DEFAULT_GAME_DIR "sdmc:/switch/nxport-pmcs/content")\n', p)

    def test_shell_round_trip(self):
        for n in titles.names():
            out = subprocess.run(["bash", "-c", 'eval "$1"; printf "%s|" "$T_NAME" "$T_PREFIX" "$T_CMAKE" "$T_GEN_HOOKS"',
                                  "x", titles.shell_text(titles.load(n))], capture_output=True, text=True, check=True).stdout
            b = titles.load(n)["build"]
            self.assertEqual(out.split("|")[:4], [n, b["package_prefix"], " ".join(b["cmake"]), " ".join(b["gen_hooks"])])


class Refused(unittest.TestCase):
    def bad(self, text, match, name="t1"):
        with self.assertRaisesRegex(titles.TitleError, match):
            load_text(text, name)

    def test_the_good_one_loads(self):
        t = load_text(GOOD)
        self.assertEqual(t["switch"]["link_wrap"], [])
        self.assertEqual((t["build"]["gen_hooks"], t["build"]["zstd"]), ([], False))

    def test_refusals(self):
        sub = lambda a, b: GOOD.replace(a, b, 1)
        self.bad(GOOD + "x = [", "title.toml")
        self.bad(sub('rpx = "a.rpx"\n', ""), "key rpx is missing")
        self.bad(sub("nativelib = false\n", ""), "key nativelib is missing")
        self.bad(sub('words = "other"', 'words = "other"\nwrods = "x"'), "unknown key wrods")
        self.bad(sub("cmake = []", "cmake = []\nturbo = true"), "unknown key turbo")
        self.bad(GOOD + "\n[extra]\na = 1\n", r"unknown table \[extra\]")
        self.bad(GOOD[:GOOD.index("[build]")], r"table \[build\] is missing")
        self.bad(sub('rpx = "a.rpx"', 'rpx = "a.rpx"\nrpx = "b.rpx"'), "title.toml")
        self.bad(sub("codecs = false", 'codecs = "false"'), "true or false")
        self.bad(sub('rpx = "a.rpx"', "rpx = 1"), "a string")
        self.bad(sub("a" * 64, "a" * 63), "not a sha256")
        self.bad(sub("0005000010000001", "000500001000000g"), "not a title_id")
        self.bad(sub('name = "t1"', 'name = "t2"'), "folder is 't1'")
        for evil in ('x\\"', "x;y", "x$y", "x`y", "x\\\\y", "x\\ny", ""):
            self.bad(sub('nacp_name = "t1 (research)"', 'nacp_name = "%s"' % evil), "not allowed")
        self.bad(sub('home = "sdmc:/switch/t1"', 'home = "/switch/t1"'), "sdmc:/")
        self.bad(sub('dir = "swhd-t1"', 'dir = "../up"'), "relative")
        self.bad(sub('dir = "swhd-t1"', 'dir = "/abs"'), "relative")
        self.bad(sub('strict_mul = "vs"', 'strict_mul = "vss"'), "not a strict")
        self.bad(sub("cmake = []", 'cmake = ["-DA=1; rm -rf /"]'), "a list of defines")
        self.bad(sub("cmake = []", 'cmake = "-DA=1"'), "a list of defines")
        self.bad(sub("[build]", '[switch]\nlink_wrap = ["f(1)"]\n\n[build]'), "a list of symbols")
        self.bad(sub("so_aot = false\n", ""), "key so_aot is missing")
        self.bad(sub("cmake = []", 'cmake = []\ngen_hooks = ["tools/no/such.py:code_001.c"]'), "not in the tree")
        self.bad(sub("cmake = []", 'cmake = []\ngen_hooks = ["/bin/sh:code_001.c"]'), "a list of hooks")
        with self.assertRaisesRegex(titles.TitleError, "bad title name"):
            titles.load("../yoshi")
        with self.assertRaisesRegex(titles.TitleError, "no such title"):
            titles.load("nope")

    def test_cli(self):
        exe = [sys.executable, os.path.join(HERE, "titles.py")]
        self.assertEqual(subprocess.run(exe + ["shell", "nope"], capture_output=True).returncode, 1)
        self.assertEqual(subprocess.run(exe + ["bogus"], capture_output=True).returncode, 2)
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "title.cmake")
            subprocess.run(exe + ["cmake", "yoshi", out], check=True)
            os.utime(out, (1, 1))
            subprocess.run(exe + ["cmake", "yoshi", out], check=True)
            self.assertEqual(os.path.getmtime(out), 1)  # unchanged: not rewritten (no reconfigure)
            subprocess.run(exe + ["cmake", "pmcs", out], check=True)
            self.assertNotEqual(os.path.getmtime(out), 1)


if __name__ == "__main__":
    unittest.main()

# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""platform/switch/tools/wii_pgo_profile.py: an instrumented run's counts, put where GCC looks for them."""
import importlib.util
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).parent.parent / "platform/switch/tools/wii_pgo_profile.py"
spec = importlib.util.spec_from_file_location("wii_pgo_profile", TOOL)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
GCC = Path(os.environ.get("DEVKITPRO", "/opt/devkitpro")) / "devkitA64/bin/aarch64-none-elf-gcc"
RULES = """build CMakeFiles/wii_title_nx.dir/gen/swhd_code_0001.c.o: C_COMPILER__wii_title_nx_unscanned_Release /x/swhd_code_0001.c
build CMakeFiles/wii_title_nx.dir/gen/swhd_code_0002.c.o: C_COMPILER__wii_title_nx_unscanned_Release /x/swhd_code_0002.c
build CMakeFiles/wii_runtime_nx.dir/Users/x/runtime/gx_fifo.c.o: C_COMPILER__wii_runtime_nx_unscanned_Release /x/gx_fifo.c
build kirby_nx.elf: C_EXECUTABLE_LINKER__x CMakeFiles/wii_title_nx.dir/gen/swhd_code_0001.c.o
"""


class PgoProfileTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(os.path.realpath(folder.name))
        self.build, self.profile = self.root / "build", self.root / "profile"
        self.build.mkdir(), self.profile.mkdir()
        (self.build / "build.ninja").write_text(RULES)

    def run_tool(self):
        return subprocess.run([sys.executable, str(TOOL), str(self.build), str(self.profile)], capture_output=True, text=True)

    def test_links(self):
        for name in ("swhd_code_0001.c", "gx_fifo.c", "other.c"):
            (self.profile / (name + ".gcda")).write_text(name)
        (self.build / "pgo").mkdir()
        (self.build / "pgo/stale.gcda").write_text("an earlier profile's")
        r = self.run_tool()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("wii_title_nx: counts for 1 of 2 files", r.stdout)
        names = {p.name: p.read_text() for p in (self.build / "pgo").iterdir()}
        start = str(self.build).replace("/", "#") + "#CMakeFiles#"
        self.assertEqual(names, {start + "wii_title_nx.dir#gen#swhd_code_0001.c.gcda": "swhd_code_0001.c",
                                 start + "wii_runtime_nx.dir#Users#x#runtime#gx_fifo.c.gcda": "gx_fifo.c"})

    def test_another_programs_counts(self):
        (self.profile / "gx_fifo.c.gcda").write_text("x")
        r = self.run_tool()
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("no counts for the game's code", r.stderr)

    def test_two_files_of_one_name(self):
        (self.build / "build.ninja").write_text(RULES + RULES.splitlines()[0].replace("dir/gen", "dir/other") + "\n")
        (self.profile / "swhd_code_0001.c.gcda").write_text("x")
        r = self.run_tool()
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("share one file", r.stderr)

    @unittest.skipUnless(GCC.exists(), "needs devkitA64 (DEVKITPRO)")
    def test_name_is_where_gcc_looks(self):
        source, objects = self.root / "swhd_code_0001.c", self.build / "CMakeFiles/wii_title_nx.dir/gen"
        source.write_text("int f(int a) { return a > 3 ? a * 2 : a + 1; }\n")
        objects.mkdir(parents=True)
        r = subprocess.run([str(GCC), "-O2", "-fprofile-use=" + str(self.build / "pgo"), "-Wmissing-profile", "-c", str(source),
                            "-o", "CMakeFiles/wii_title_nx.dir/gen/swhd_code_0001.c.o"], cwd=self.build, capture_output=True, text=True)
        looked = re.search(r"'([^']*\.gcda)' profile count data file not found", r.stderr).group(1)
        (self.profile / "swhd_code_0001.c.gcda").write_text("x")
        self.assertEqual(self.run_tool().returncode, 0)
        self.assertTrue(Path(looked).is_symlink(), looked)


if __name__ == "__main__":
    unittest.main()

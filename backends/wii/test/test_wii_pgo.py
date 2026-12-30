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
        for name in ("swhd_code_0001.c", "swhd_code_0002.c"):
            (self.profile / (name + ".gcda")).write_text(name)
        r = self.run_tool()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("share one file", r.stderr)
        self.assertIn("wii_title_nx: counts for 1 of 3 files", r.stdout)
        names = sorted(p.name for p in (self.build / "pgo").iterdir())
        self.assertEqual(len(names), 1)  # only swhd_code_0002: neither of the two swhd_code_0001 objects
        self.assertTrue(names[0].endswith("#gen#swhd_code_0002.c.gcda"), names)

    def test_only_the_shared_name_alone(self):
        (self.build / "build.ninja").write_text(RULES + RULES.splitlines()[0].replace("dir/gen", "dir/other") + "\n")
        (self.profile / "swhd_code_0001.c.gcda").write_text("x")
        r = self.run_tool()
        self.assertNotEqual(r.returncode, 0)  # the shared file was the game's only counts
        self.assertIn("no counts for the game's code", r.stderr)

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


SWITCH = Path(__file__).parent.parent / "platform/switch"
PROGRAM = """typedef int (*fn)(int);
__attribute__((noinline)) int twice(int a) { return a * 2; }
__attribute__((noinline)) int call(fn f, int a) { return f(a); }
int main(void) { return call(twice, 3); }
"""


class PgoThreadPointerTest(unittest.TestCase):
    """devkitA64's libgcov reads TPIDR_EL0, which Horizon leaves at 0 (libnx: -mtp=soft): src/nx_pgo_tls.c replaces it."""

    def test_in_the_program_not_the_instrumented_library(self):
        text = (SWITCH / "CMakeLists.txt").read_text()
        block = text[text.index("if(NX_WII_PGO_GEN)\n    message"):]
        block = block[:block.index("elseif(NX_WII_PGO_USE)")]
        self.assertIn("target_sources(${NX_WII_NAME} PRIVATE ${S}/nx_pgo_tls.c)", block)
        self.assertNotRegex(text, r"wii_runtime_nx[^)]*nx_pgo_tls")
        self.assertNotRegex(text, r"wii_title_nx[^)]*nx_pgo_tls")

    @unittest.skipUnless(GCC.exists(), "needs devkitA64 (DEVKITPRO)")
    def test_link_reads_no_hardware_thread_pointer(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = Path(folder.name)
        (root / "program.c").write_text(PROGRAM)
        tls = ["-O2", "-mtp=soft", "-ftls-model=local-exec", "-c"]
        for args in ([str(root / "program.c"), "-fprofile-generate", "-fprofile-update=single", "-o", "program.o"],
                     [str(SWITCH / "src/nx_pgo_tls.c"), "-o", "tls.o"]):
            r = subprocess.run([str(GCC)] + tls + args, cwd=root, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)

        def link(objects):
            out = root / "a.elf"
            r = subprocess.run([str(GCC), "-nostdlib", "-Wl,--unresolved-symbols=ignore-all", "-Wl,-e,main"] + objects
                               + ["-lgcov", "-o", str(out)], cwd=root, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            objdump = str(GCC).replace("-gcc", "-objdump")
            return subprocess.run([objdump, "-d", str(out)], capture_output=True, text=True, check=True).stdout

        self.assertIn("tpidr_el0", link(["program.o"]))  # The fault: libgcov's own profiler.
        code = link(["program.o", "tls.o"])
        self.assertNotIn("tpidr_el0", code)
        self.assertEqual(code.count("<__gcov_indirect_call_profiler_v4>:"), 1)  # Ours: libgcov's member was not pulled.


if __name__ == "__main__":
    unittest.main()

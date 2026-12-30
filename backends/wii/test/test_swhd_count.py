# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""swhd_ppc.h's inline dev counters (WII_SWHD_COUNT, kirbybranchx): counts right with the word, no reference to the
counters without it, the same behaviour either way, and mutants of the counting macros caught (test/c/test_swhd_count.c).
The glue's miss/find/poll counters (swhd_glue_title.h) are not covered.
Synthetic only."""
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))
import test_recomp_swhd as base  # noqa: E402

RUNTIME = base.RUNTIME


def run(flags, include_first=None):
    with tempfile.TemporaryDirectory() as folder:
        return base.run_c(HERE / "c/test_swhd_count.c", Path(folder) / "count", flags, include_first)


class CountTest(unittest.TestCase):
    def test_counts(self):
        for flags in (["-DWII_SWHD_COUNT"], ["-DWII_SWHD_COUNT", "-O2"]):
            with self.subTest(flags=flags):
                r = run(flags)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertIn("counted", r.stdout)

    def test_off_is_nothing(self):
        # Without the word the test does not define swhd_n: a counting macro left on fails to link.
        for flags in ([], ["-O2"]):
            with self.subTest(flags=flags):
                r = run(flags)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertNotIn("counted", r.stdout)

    MUTANTS = [
        ("        SWHD_COUNT(SWHD_N_ICALL);", "        SWHD_COUNT(SWHD_N_IJUMP);"),
        ("        SWHD_COUNT(SWHD_N_IJUMP);", ""),
        ("        SWHD_COUNT(SWHD_N_LOOP);", "        SWHD_COUNT(SWHD_N_ENTER);"),
        ("        SWHD_COUNT(SWHD_N_ENTER);", "        (void)0;"),
        # (old, new, n): the n-th occurrence (0 = the first): PPC_ENTER_FN's entry count, PPC_LOOP_GQR0's loop count
        ("        SWHD_COUNT(SWHD_N_ENTER);", "        (void)0;", 1),
        ("        SWHD_COUNT(SWHD_N_LOOP);", "        (void)0;", 1),
        ("#define SWHD_COUNT(i) ((void)(swhd_n[i]++))", "#define SWHD_COUNT(i) ((void)0)"),
    ]

    def copy_run(self, source):
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "swhd").mkdir()
            for h in (RUNTIME / "swhd").glob("*.h"):
                text = source if h.name == "swhd_ppc.h" else h.read_text()
                (Path(folder) / "swhd" / h.name).write_text(text.replace('"../cpu.h"', f'"{RUNTIME / "cpu.h"}"'))
            return run(["-DWII_SWHD_COUNT"], folder)  # a build error raises: not a kill

    def test_mutants_are_caught(self):
        source = (RUNTIME / "swhd/swhd_ppc.h").read_text()
        control = self.copy_run(source)  # the unmutated copy passes, so a kill below is the mutant's
        self.assertEqual(control.returncode, 0, control.stdout + control.stderr)
        for old, new, *nth in self.MUTANTS:
            n = nth[0] if nth else 0
            with self.subTest(new=new[:60], n=n):
                parts = source.split(old)
                self.assertGreater(len(parts), n + 1, old)
                mutated = old.join(parts[:n + 1]) + new + old.join(parts[n + 1:])
                r = self.copy_run(mutated)
                self.assertNotEqual(r.returncode, 0, "survived: " + new)
                self.assertIn("FAIL", r.stdout)


if __name__ == "__main__":
    unittest.main()

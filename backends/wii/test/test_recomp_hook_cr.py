# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""WII_SWHD_HOOK_LAZY_CR=1 (translate/swhd_wii.py): instruction hooks that move the condition register only for a check
that runs. Every kind of hook in both forms from the same states, interrupts pending and not (test/c/test_hook_cr.c),
mutants of the lazy form, and test_recomp_swhd's whole programs translated with the word."""
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))
from test_recomp_swhd import SWHD, link_harness, run_c, translate_programs  # noqa: E402


def mtspr(spr, r):
    return 31 << 26 | r << 21 | (spr & 31) << 16 | (spr >> 5) << 11 | 467 << 1


# name -> (instruction, whether the condition register still makes the plain round trip)
KINDS = {
    "mtmsr": (31 << 26 | 3 << 21 | 146 << 1, False), "mtmsr_r0": (31 << 26 | 146 << 1, False),
    "mtdec": (mtspr(22, 3), False), "mtdmal": (mtspr(923, 4), False), "mtwpar": (mtspr(921, 5), False),
    "mttbl": (mtspr(284, 6), False), "mttbu": (mtspr(285, 7), False),
    "mffs": (63 << 26 | 2 << 21 | 583 << 1, False), "mtfsf": (0xFDFE058E, False), "mtfsfi": (63 << 26 | 7 << 23 | 4 << 12 | 134 << 1, False),
    "mtfsb0": (63 << 26 | 29 << 21 | 70 << 1, False), "mtfsb1": (63 << 26 | 29 << 21 | 38 << 1, False),
    "mcrfs": (63 << 26 | 2 << 23 | 1 << 18 | 64 << 1, True), "sc": (0x44000002, True), "rfi": (0x4C000064, True),
}


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class HookCR(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        sys.argv = [sys.argv[0], "--swhd", str(SWHD)]
        import swhd_wii
        cls.w = swhd_wii
        cls.temporary = tempfile.TemporaryDirectory()
        cls.folder = Path(cls.temporary.name)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def run_hooks(self, change=lambda text: text):
        lines, rows = [], []
        for name, (word, _) in KINDS.items():
            body = self.w.instruction_hook_body(0x80004000, word)
            self.assertIsNotNone(body, name)
            lines += [self.w.instruction_hook_function("plain_" + name, body, False), change(self.w.instruction_hook_function("lazy_" + name, body, True))]
            rows.append('{"%s", plain_%s, lazy_%s}' % (name, name, name))
        (self.folder / "hooks.h").write_text("\n".join(lines) + "\nstatic const Hook hooks[] = {%s};\nstatic const int hook_count = %d;\n" % (", ".join(rows), len(rows)))
        return run_c(HERE / "c/test_hook_cr.c", self.folder / "hooks", [f'-DHOOKS="{self.folder / "hooks.h"}"'])

    def test_forms(self):
        self.assertFalse(self.w.HOOK_LAZY_CR)  # Off unless asked.
        for name, (word, crosses) in KINDS.items():
            body = self.w.instruction_hook_body(0x80004000, word)
            plain, lazy = (self.w.instruction_hook_function("hook_80004002", body, on) for on in (False, True))
            self.assertEqual(plain, "void hook_80004002(Cpu* c) { SWHD_CR_OUT(c); %s SWHD_CR_IN(c); }" % body)
            self.assertEqual(lazy == plain, crosses, name)
            self.assertEqual("SWHD_CR_OUT" in lazy, crosses or name.startswith("mtmsr"), name)

    def test_same_state_and_saved_context(self):
        r = self.run_hooks()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-2000:])
        self.assertGreater(int(re.search(r"(\d+) interrupts taken", r.stdout)[1]), 1000)

    def test_mutants(self):
        for name, old, new in (("not moved out where taken", "SWHD_CR_OUT(c); interrupts_turned_on();", "interrupts_turned_on();"),
                               ("not moved back after", "interrupts_turned_on(); SWHD_CR_IN(c);", "interrupts_turned_on();"),
                               ("taken with interrupts off", "(cpu.msr & 0x8000u) && ", ""),
                               ("never taken", "&& interrupts_due_now()", "&& 0")):
            with self.subTest(name):
                self.assertIn(old, self.w.instruction_hook_function("x", self.w.instruction_hook_body(0, KINDS["mtmsr"][0]), True))
                r = self.run_hooks(lambda text: text.replace(old, new))
                self.assertNotEqual(r.returncode, 0, r.stdout)
                self.assertIn("FAIL mtmsr", r.stdout)

    def test_mcrfs_without_a_crossing_is_caught(self):
        r = self.run_hooks(lambda text: re.sub(r"SWHD_CR_(OUT|IN)\(c\);", "", text) if "lazy_mcrfs" in text else text)
        self.assertIn("FAIL mcrfs", r.stdout)

    def test_whole_programs(self):
        """test_recomp_swhd's programs (mtmsr, sc and rfi among them) translated with the word give emit.py's results."""
        folder, generated, emit_copy, starts, r = translate_programs({"WII_SWHD_HOOK_LAZY_CR": "1"})
        try:
            self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-3000:])
            changed = re.search(r"WII_SWHD_HOOK_LAZY_CR=1: (\d+) of (\d+) instruction hooks", r.stdout)
            self.assertGreater(int(changed[1]), 0, r.stdout)
            due = self.folder / "due.c"
            due.write_text("int interrupts_due_now(void) { return 0; }\n")
            r = link_harness(self.folder, generated, emit_copy, starts, starts, extra=[str(due)])
            self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-2000:])
        finally:
            shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()

"""translate/entryhooks.py (kirbygoto): the hook line at a named function's entry, the profile text in the last glue
part, and the refusals. Synthetic generated text only."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE.parent / "recomp/translate"))
import entryhooks  # noqa: E402

BODY = """void s_%08X(Cpu* __restrict c) {
    PPC_ENTER(0x%08Xu);
    uint32_t r3 = c->r[3];
    { c->r[3] = r3; return; }
}
"""
PROFILE = "# a comment\nhook 80001000 enter_code  # trailing\nhook 80002000 start_config\nstage_table -8 0x10 2 8 0 4\n"


def tree(folder, bodies, leaves=""):
    g = Path(folder)
    (g / "swhd_code_000.c").write_text('#include "swhd_funcs.h"\n\n' + "".join(BODY % (a, a) for a in bodies))
    (g / "swhd_glue_000.c").write_text("/* glue 0 */\n")
    (g / "swhd_glue_001.c").write_text("/* glue 1 */\n")
    (g / "swhd_inline_leaves.h").write_text(leaves)
    (g / "goto.txt").write_text(PROFILE)
    return g


class EntryHooks(unittest.TestCase):
    def test_read_profile(self):
        hooks, lines = entryhooks.read_profile(PROFILE)
        self.assertEqual(hooks, [(0x80001000, "enter_code"), (0x80002000, "start_config")])
        self.assertEqual(lines, ["hook 80001000 enter_code", "hook 80002000 start_config", "stage_table -8 0x10 2 8 0 4"])
        for bad in ("hook 8000100 x\n", "hook 80001002 x\n", "hook 80001000\n", "hook 80001000 a\nhook 80001000 b\n",
                    "hook 80001000 a\nhook 80002000 a\n"):
            with self.assertRaises(SystemExit, msg=bad):
                entryhooks.read_profile(bad)

    def test_apply_puts_the_hook_first_and_the_profile_last(self):
        with tempfile.TemporaryDirectory() as folder:
            g = tree(folder, [0x80001000, 0x80002000, 0x80003000])
            entryhooks.apply(g, g / "goto.txt")
            code = (g / "swhd_code_000.c").read_text()
            for a in (0x80001000, 0x80002000):
                self.assertIn("void s_%08X(Cpu* __restrict c) {\n    PPC_ENTRY_HOOK(c, 0x%08Xu);\n    PPC_ENTER(0x%08Xu);" % (a, a, a), code)
            self.assertNotIn("PPC_ENTRY_HOOK(c, 0x80003000u)", code)
            self.assertEqual(code.count("PPC_ENTRY_HOOK"), 2)
            self.assertEqual((g / "swhd_glue_000.c").read_text(), "/* glue 0 */\n")
            last = (g / "swhd_glue_001.c").read_text()
            self.assertIn("void (*volatile wii_entry_hook)(Cpu* c, uint32_t address);", last)
            self.assertIn('"hook 80001000 enter_code\\n"\n"hook 80002000 start_config\\n"\n"stage_table -8 0x10 2 8 0 4\\n"\n;', last)

    def test_refusals(self):
        for bodies, leaves in (([0x80001000], ""),                        # one missing
                               ([0x80001000, 0x80001000, 0x80002000], ""),  # twice
                               ([0x80001000, 0x80002000], "static inline void s_80002000(Cpu* c) {}")):  # a leaf
            with tempfile.TemporaryDirectory() as folder:
                g = tree(folder, bodies, leaves)
                before = (g / "swhd_glue_001.c").read_text()
                with self.assertRaises(SystemExit):
                    entryhooks.apply(g, g / "goto.txt")
                self.assertEqual((g / "swhd_glue_001.c").read_text(), before)
        with tempfile.TemporaryDirectory() as folder:  # a register-convention body (WII_REGCC=1)
            g = tree(folder, [0x80001000, 0x80002000])
            code = g / "swhd_code_000.c"
            code.write_text(code.read_text() + "PpcRet s_80002000_rc(Cpu* __restrict c, uint32_t r3) { }\n")
            before = code.read_text()
            with self.assertRaises(SystemExit):
                entryhooks.apply(g, g / "goto.txt")
            self.assertEqual(code.read_text(), before)
        with tempfile.TemporaryDirectory() as folder:  # applied twice
            g = tree(folder, [0x80001000, 0x80002000])
            entryhooks.apply(g, g / "goto.txt")
            before = (g / "swhd_code_000.c").read_text()
            with self.assertRaises(SystemExit):
                entryhooks.apply(g, g / "goto.txt")
            self.assertEqual((g / "swhd_code_000.c").read_text(), before)
        with tempfile.TemporaryDirectory() as folder:
            g = tree(folder, [0x80001000])
            (g / "goto.txt").write_text("stage_table 0 0 1 8 0 4\n")
            with self.assertRaises(SystemExit):
                entryhooks.apply(g, g / "goto.txt")

    def test_option_and_word(self):
        self.assertEqual(entryhooks.profile_path(["x", "--entry-hooks", "p.txt"]), "p.txt")
        with self.assertRaises(SystemExit):
            entryhooks.profile_path(["x", "--entry-hooks"])
        old = os.environ.pop("WII_SWHD_ENTRY_HOOKS", None)
        try:
            self.assertIsNone(entryhooks.profile_path(["x"]))
            os.environ["WII_SWHD_ENTRY_HOOKS"] = "q.txt"
            self.assertEqual(entryhooks.profile_path(["x"]), "q.txt")
        finally:
            os.environ.pop("WII_SWHD_ENTRY_HOOKS", None)
            if old is not None:
                os.environ["WII_SWHD_ENTRY_HOOKS"] = old

    @unittest.skipUnless(shutil.which("clang"), "needs clang")
    def test_hooked_body_calls_the_hook_and_sees_its_arguments(self):
        """The macro (swhd_ppc.h's text) in stand-in functions: the hook runs first and its r3 is what the body reads."""
        ppc = (HERE.parent / "recomp/runtime/swhd/swhd_ppc.h").read_text()
        start = ppc.index("extern void (*volatile wii_entry_hook)")
        macro = ppc[start:ppc.index("} while (0)", start) + len("} while (0)")]
        with tempfile.TemporaryDirectory() as folder:
            g = tree(folder, [0x80001000, 0x80002000])
            entryhooks.apply(g, g / "goto.txt")
            body = (g / "swhd_code_000.c").read_text().replace('#include "swhd_funcs.h"', "")
            source = Path(folder) / "t.c"
            source.write_text("#include <stdint.h>\n#include <stdio.h>\ntypedef struct { uint32_t r[32]; } Cpu;\n%s\n"
                              "#define PPC_ENTER(a) ((void)0)\n%s\n"
                              "void (*volatile wii_entry_hook)(Cpu* c, uint32_t address);\n"
                              "void (*volatile wii_entry_watch)(Cpu* c, uint32_t address);\n"
                              "static uint32_t seen;\nstatic void h(Cpu* c, uint32_t a) { seen = a; c->r[3] = 7; }\n"
                              "int main(void) { Cpu c = {{0}}; c.r[3] = 5; s_80001000(&c);\n"
                              "  if (c.r[3] != 5 || seen) return 1;\n"
                              "  wii_entry_hook = h; s_80001000(&c); if (c.r[3] != 7 || seen != 0x80001000u) return 2;\n"
                              "  c.r[3] = 5; s_80002000(&c); return c.r[3] == 7 && seen == 0x80002000u ? 0 : 3; }\n" % (macro, body))
            program = Path(folder) / "p"
            subprocess.run(["clang", "-w", "-O1", str(source), "-o", str(program)], check=True, capture_output=True, text=True)
            self.assertEqual(subprocess.run([str(program)]).returncode, 0)


if __name__ == "__main__":
    unittest.main()

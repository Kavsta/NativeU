"""kirbysmooth: full game speed when over budget (runtime/smooth_logic.c, smooth.c), the `skip` entry lines
(translate/entryhooks.py) and the CPU boost's wiring. Synthetic data only."""
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
PLATFORM = HERE.parent / "platform/switch/src"
sys.path.insert(0, str(HERE.parent / "recomp/translate"))
import entryhooks  # noqa: E402

BODY = """void s_%08X(Cpu* __restrict c) {
    PPC_ENTER(0x%08Xu);
    uint32_t r3 = c->r[3];
    { c->r[3] = r3 + 100; return; }
}
"""
PROFILE = "hook 80001000 start_config\nskip 80002000 draw_pass 0\nconfig 0x10 0x14 0x18 0x20\nboost_stages 301 307\n"


def tree(folder, bodies, profile=PROFILE):
    g = Path(folder)
    (g / "swhd_code_000.c").write_text('#include "swhd_funcs.h"\n\n' + "".join(BODY % (a, a) for a in bodies))
    (g / "swhd_glue_000.c").write_text("/* glue 0 */\n")
    (g / "swhd_inline_leaves.h").write_text("")
    (g / "goto.txt").write_text(profile)
    return g


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class SmoothLogic(unittest.TestCase):
    def test_logic(self):
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "program"
            subprocess.run(["clang", "-Wall", "-Wextra", "-Werror", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                            str(HERE / "c/test_smooth_logic.c"), str(RUNTIME / "smooth_logic.c"), "-lm", "-o", str(program)],
                           check=True, capture_output=True, text=True)
            result = subprocess.run([str(program)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("smooth logic ok", result.stdout)

    def test_the_profile_in_the_repo(self):
        profile = (HERE.parent.parent.parent / "configs/wii-epic-yarn/goto.txt").read_text()
        skips = []
        hooks, lines = entryhooks.read_profile(profile, skips)
        self.assertEqual([r for _, r in hooks], ["enter_code", "start_config"])
        self.assertEqual(skips, [(0x80646850, "draw_pass")])
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "t.c"
            source.write_text('#include <stdio.h>\n#include "smooth_logic.h"\nstatic const char text[] =\n%s;\n'
                              'int main(void) { SmoothProfile p; char why[120];\n'
                              '  if (!smooth_profile_parse(text, &p, why, sizeof why)) { puts(why); return 1; }\n'
                              '  return !(p.draw_pass == 0x80646850u && p.skip_result == 0 && p.start_config == 0x8005857Cu &&\n'
                              '           p.has_config && p.cfg_number == 0x14 && p.boost_lo == 301 && p.boost_hi == 307); }\n'
                              % entryhooks.c_string(lines))
            program = Path(folder) / "program"
            subprocess.run(["clang", "-w", "-O1", f"-I{RUNTIME}", str(source), str(RUNTIME / "smooth_logic.c"), "-o", str(program)],
                           check=True, capture_output=True, text=True)
            result = subprocess.run([str(program)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout)

    def test_glue_compiles_and_is_wired(self):
        subprocess.run(["clang", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", f"-I{RUNTIME}", str(RUNTIME / "smooth.c")],
                       check=True, capture_output=True, text=True)
        glue = (RUNTIME / "smooth.c").read_text()
        # nothing is hooked before the words and the profile were accepted, and nothing at all without a word
        self.assertLess(glue.index("if (!mode_word && !boost_word) return;"), glue.index('title_symbol("wii_entry_skip")'))
        self.assertLess(glue.index("smooth_profile_parse(text, &profile"), glue.index("*skip_at = skip_hook;"))
        self.assertLess(glue.index("if (!mode && when == SMOOTH_BOOST_OFF && !log_seconds) return;"), glue.index("*skip_at = skip_hook;"))
        self.assertLess(glue.index("if (mode && work_now() < 0) {"), glue.index("*skip_at = skip_hook;"))
        self.assertIn("c->r[3] = profile.skip_result;", glue)
        # (lastround K3) the hold: its own word, "0"/"1" only, taken only by mode 1 (smooth_hold), after the mode is set,
        # every change logged, and shown on the second lines
        self.assertIn('const char *hold_word = word("SMOOTH_HOLD");', glue)
        self.assertIn('int hold = !hold_word ? 0 : !strcmp(hold_word, "1") ? 1 : !strcmp(hold_word, "0") ? 0 : -1;', glue)
        self.assertLess(glue.index("if (!smooth_init(&smooth, mode, most_n, 1.0 / 60.0)) {"), glue.index("smooth_hold(&smooth, hold)"))
        self.assertIn('"smooth: SMOOTH_HOLD=%s refused: 0 or 1, with SMOOTH=1 only\\n"', glue)
        self.assertIn('"hold: every other picture from here" : "hold ended: every picture again"', glue)
        self.assertIn('smooth.locked ? " locked" : smooth.held ? " held" : ""', glue)
        logic_h = (RUNTIME / "smooth_logic.h").read_text()
        rate = re.search(r'#define SMOOTH_HOLD_RATE ([0-9.]+)', logic_h).group(1)
        self.assertIn('#define SMOOTH_HOLD_RATE_TEXT "%d"' % float(rate), logic_h)
        # the test burn is not in a Switch build
        burn = glue.index('getenv("WII_RECOMP_SMOOTH_TEST_BURN")')
        self.assertEqual(glue.count('getenv("WII_RECOMP_SMOOTH_TEST_BURN")'), 1)
        self.assertIn("#ifndef __SWITCH__", glue[burn - 400:burn])
        self.assertNotIn("#endif", glue[glue.rindex("#ifndef __SWITCH__", 0, burn):burn])
        main = (RUNTIME / "main.c").read_text()
        self.assertLess(main.index("cpu_log_thread(CPU_LOG_GAME);"), main.index("smooth_start();"))
        self.assertLess(main.index("smooth_start();"), main.index("fill_code_slots();"))
        link = (PLATFORM / "nx_title_link.c").read_text()
        for name in ("wii_entry_watch", "wii_entry_skip", "wii_entry_hook_profile"):
            self.assertIn('if (!strcmp(name, "%s")) return (void *)&%s;' % (name, name), link)
            self.assertIn("extern const char %s __attribute__((weak));" % name, link)

    def test_cpu_boost_wiring(self):
        clocks = (PLATFORM / "nx_clocks.c").read_text()
        self.assertIn("#define CPU_BOOST_HZ 1224000000u", clocks)  # the one step the boost may ask for
        self.assertNotIn("1581000000", clocks)
        self.assertNotIn("1785000000", clocks)
        # off unless the word is a known one; the game's thread only asks, the clock thread sets
        self.assertIn('smooth_boost_when(cpu_boost_word) != SMOOTH_BOOST_OFF', clocks)
        self.assertIn("if (cpu_boost) smooth_boost_apply = cpu_boost_ask;", clocks)
        ask = clocks[clocks.index("static void cpu_boost_ask(int on)"):clocks.index("static void cpu_boost_follow")]
        self.assertNotIn("rate(", ask)
        thread = clocks[clocks.index("static void clock_thread(void *unused)"):clocks.index("void nx_clocks_put_back(void)")]
        self.assertLess(thread.index("atomic_load(&crash_asked)"), thread.index("cpu_boost_follow(pictures);"))
        follow = clocks[clocks.index("static void cpu_boost_follow"):clocks.index("static void put_back_now")]
        self.assertIn("if (asked == cpu_boost_set || boost.on) return;", follow)
        self.assertIn("uint32_t to = asked ? CPU_BOOST_HZ : cpu_base_want ? cpu_base_want : processor.saved;", follow)
        # (review) a set that failed is not taken as done, and the put-back knows of a boost that was ever set
        self.assertLess(follow.index("if (R_FAILED(rc)) {"), follow.index("cpu_boost_set = asked;"))
        self.assertIn("if ((!each[i]->want && !(each[i] == &processor && cpu_boost_ever)) || !each[i]->saved) continue;", clocks)
        self.assertIn("each[i]->saved >= CPU_BOOST_HZ", clocks)
        self.assertIn('nx_wii_log("clocks: CPU boost %s at picture %u', follow)  # every change is logged
        # a held clock at or above the boost: no boost
        self.assertIn("if (cpu_boost && cpu_mhz * 1000000u >= CPU_BOOST_HZ) {", clocks)
        # every crash path asks the clock thread to put the clocks back, before the run's own way out
        remote = (PLATFORM / "nx_remote_nx.c").read_text()
        # best-0101: the crash handler stops the pads (nxinput) between the two; each crash path still puts the clocks
        # back first and then leaves.
        self.assertEqual(len(re.findall(r"  nx_clocks_crash_put_back\(\);\n(?:  nx_pads_stop_quiet\(\);[^\n]*\n)?"
                                        r"  if \(remote\) nx_remote_leave\(NX_END_", remote)), 3)
        self.assertEqual(remote.count('say("[crash] %s, picture %u", detail, nx_census_pictures());'), 3)
        crash = clocks[clocks.index("void nx_clocks_crash_put_back(void)"):clocks.index("void nx_clocks_start(void)")]
        self.assertIn("if (!running || atomic_exchange(&crash_asked, 1)) return;", crash)
        self.assertNotIn("rate(", crash)  # never from the crashed thread itself


class SkipLines(unittest.TestCase):
    def test_read_profile(self):
        skips = []
        hooks, lines = entryhooks.read_profile(PROFILE, skips)
        self.assertEqual(hooks, [(0x80001000, "start_config")])
        self.assertEqual(skips, [(0x80002000, "draw_pass")])
        self.assertEqual(lines, ["hook 80001000 start_config", "skip 80002000 draw_pass 0", "config 0x10 0x14 0x18 0x20",
                                 "boost_stages 301 307"])
        self.assertEqual(entryhooks.read_profile("skip 80002000 draw_pass 0x1f\n")[1], ["skip 80002000 draw_pass 0x1f"])
        self.assertEqual(entryhooks.read_profile("skip 80002000 draw_pass\n")[0], [])
        for good in ("0", "9", "4294967295", "0xFFFFFFFF", "0X1f"):  # every R3 the translator lets by, the runtime reads
            entryhooks.read_profile("skip 80002000 draw_pass %s\n" % good, [])
        for bad in ("skip 8000200 x\n", "skip 80002002 x\n", "skip 80002000\n", "skip 80002000 a b\n", "skip 80002000 a 1 2\n",
                    "skip 80002000 a\nskip 80002000 b\n", "hook 80002000 a\nskip 80002000 b\n", "skip 80002000 a\nhook 80002000 b\n",
                    "hook 80001000 a\nskip 80002000 a\n", "skip 80002000 a 0xzz\n", "skip 80002000 a 09\n",
                    "skip 80002000 a 0x100000000\n", "skip 80002000 a 4294967296\n", "skip 80002000 a 00\n"):
            with self.assertRaises(SystemExit, msg=bad):
                entryhooks.read_profile(bad, [])

    def test_apply(self):
        with tempfile.TemporaryDirectory() as folder:
            g = tree(folder, [0x80001000, 0x80002000, 0x80003000])
            entryhooks.apply(g, g / "goto.txt")
            code = (g / "swhd_code_000.c").read_text()
            self.assertIn("void s_80002000(Cpu* __restrict c) {\n    if (PPC_ENTRY_SKIP(c, 0x80002000u)) return;\n    PPC_ENTER(0x80002000u);", code)
            self.assertIn("void s_80001000(Cpu* __restrict c) {\n    PPC_ENTRY_HOOK(c, 0x80001000u);\n", code)
            self.assertEqual(code.count("PPC_ENTRY_SKIP"), 1)
            self.assertEqual(code.count("PPC_ENTRY_HOOK"), 1)
            last = (g / "swhd_glue_000.c").read_text()
            self.assertIn("int (*volatile wii_entry_skip)(Cpu* c, uint32_t address);", last)
            self.assertIn("void (*volatile wii_entry_watch)(Cpu* c, uint32_t address);", last)
            self.assertIn('"skip 80002000 draw_pass 0\\n"', last)
            before = code
            with self.assertRaises(SystemExit):  # applied twice
                entryhooks.apply(g, g / "goto.txt")
            self.assertEqual((g / "swhd_code_000.c").read_text(), before)
        with tempfile.TemporaryDirectory() as folder:  # a skip alone is a profile too
            g = tree(folder, [0x80002000], "skip 80002000 draw_pass\n")
            entryhooks.apply(g, g / "goto.txt")
            self.assertIn("if (PPC_ENTRY_SKIP(c, 0x80002000u)) return;", (g / "swhd_code_000.c").read_text())
        with tempfile.TemporaryDirectory() as folder:  # the skipped function missing: refused, nothing written
            g = tree(folder, [0x80001000])
            before = (g / "swhd_code_000.c").read_text()
            with self.assertRaises(SystemExit):
                entryhooks.apply(g, g / "goto.txt")
            self.assertEqual((g / "swhd_code_000.c").read_text(), before)
            self.assertEqual((g / "swhd_glue_000.c").read_text(), "/* glue 0 */\n")

    @unittest.skipUnless(shutil.which("clang"), "needs clang")
    def test_skipped_body_returns_at_once_and_the_watcher_follows_the_hook(self):
        ppc = (RUNTIME / "swhd/swhd_ppc.h").read_text()
        start = ppc.index("extern void (*volatile wii_entry_hook)")
        macros = ppc[start:ppc.index("#define PPC_ENTRY_SKIP(c, a) ppc_entry_skip((c), (a))") + len("#define PPC_ENTRY_SKIP(c, a) ppc_entry_skip((c), (a))")]
        with tempfile.TemporaryDirectory() as folder:
            g = tree(folder, [0x80001000, 0x80002000])
            entryhooks.apply(g, g / "goto.txt")
            body = (g / "swhd_code_000.c").read_text().replace('#include "swhd_funcs.h"', "")
            source = Path(folder) / "t.c"
            source.write_text("#include <stdint.h>\ntypedef struct { uint32_t r[32]; } Cpu;\n%s\n#define PPC_ENTER(a) (entered++)\n"
                              "static int entered, order, hook_at, watch_at, asked;\n%s\n"
                              "void (*volatile wii_entry_hook)(Cpu* c, uint32_t address);\n"
                              "void (*volatile wii_entry_watch)(Cpu* c, uint32_t address);\n"
                              "int (*volatile wii_entry_skip)(Cpu* c, uint32_t address);\n"
                              "static int yes;\n"
                              "static int sk(Cpu* c, uint32_t a) { asked++; if (a != 0x80002000u || !yes) return 0; c->r[3] = 9; return 1; }\n"
                              "static void h(Cpu* c, uint32_t a) { hook_at = ++order; }\n"
                              "static void w(Cpu* c, uint32_t a) { watch_at = ++order; c->r[3] += a == 0x80001000u; }\n"
                              "int main(void) { Cpu c = {{0}};\n"
                              "  c.r[3] = 5; s_80002000(&c); if (c.r[3] != 105 || entered != 1 || asked) return 1;  /* pointer 0 */\n"
                              "  wii_entry_skip = sk;\n"
                              "  c.r[3] = 5; s_80002000(&c); if (c.r[3] != 105 || entered != 2 || asked != 1) return 2;  /* asked, no */\n"
                              "  yes = 1; c.r[3] = 5; s_80002000(&c); if (c.r[3] != 9 || entered != 2 || asked != 2) return 3;  /* left out */\n"
                              "  c.r[3] = 5; s_80001000(&c); if (c.r[3] != 105 || asked != 2) return 4;  /* a hook entry never asks */\n"
                              "  wii_entry_watch = w; c.r[3] = 5; s_80001000(&c); if (c.r[3] != 106 || watch_at != 1 || hook_at) return 5;\n"
                              "  wii_entry_hook = h; order = 0; s_80001000(&c); if (hook_at != 1 || watch_at != 2) return 6;\n"
                              "  return 0; }\n" % (macros, body))
            program = Path(folder) / "p"
            subprocess.run(["clang", "-w", "-O1", str(source), "-o", str(program)], check=True, capture_output=True, text=True)
            self.assertEqual(subprocess.run([str(program)]).returncode, 0)


if __name__ == "__main__":
    unittest.main()

"""kirby3p: a shadow player (runtime/shadow_player_logic.c, shadow_player.c), the tint of its draws (gx_tint.c), the
extra entry profiles (translate/entryhooks.py --entry-hooks-extra) and three controllers through SDL (pads.c).
Synthetic data only."""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
PLATFORM = HERE.parent / "platform/switch/src"
CONFIGS = HERE.parent.parent.parent / "configs"
sys.path.insert(0, str(HERE.parent / "recomp/translate"))
import entryhooks  # noqa: E402

BODY = """void s_%08X(Cpu* __restrict c) {
    PPC_ENTER(0x%08Xu);
    uint32_t r3 = c->r[3];
    { c->r[3] = r3 + 100; return; }
}
"""
FIRST = "hook 80001000 start_config\nskip 80002000 draw_pass 0\nconfig 0x10 0x14 0x18 0x20\n"
EXTRA = ("# players\nhook 80003000 sp_tick\nskip 80004000 sp_update\nsp let mgr = [sda-0x10]   # the manager\nsp owner mgr\n"
         "sp spawn call body = 0x80000100 mgr\nsp end vcall body 8 1\n")
ADDRESSES = (0x80001000, 0x80002000, 0x80003000, 0x80004000, 0x80005000)


def tree(folder, first=FIRST, extra=EXTRA, more=None):
    g = Path(folder)
    (g / "swhd_code_000.c").write_text('#include "swhd_funcs.h"\n\n' + "".join(BODY % (a, a) for a in ADDRESSES))
    (g / "swhd_glue_000.c").write_text("/* glue 0 */\n")
    (g / "swhd_inline_leaves.h").write_text("")
    (g / "goto.txt").write_text(first)
    (g / "players.txt").write_text(extra)
    if more is not None:
        (g / "more.txt").write_text(more)
    return g


def build(sources, program, *flags):
    subprocess.run(["clang", "-Wall", "-Wextra", "-Werror", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", f"-I{RUNTIME}",
                    *flags, *map(str, sources), "-lm", "-o", str(program)], check=True, capture_output=True, text=True)


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class ShadowPlayerLogic(unittest.TestCase):
    def test_logic(self):
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "program"
            build([HERE / "c/test_shadow_player_logic.c", RUNTIME / "shadow_player_logic.c", RUNTIME / "gx_tint.c"], program)
            result = subprocess.run([str(program)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("shadow player logic ok", result.stdout)

    def test_the_profile_in_the_repo(self):
        """Kirby's players3.txt: the translator takes its hooks, the runtime's reader takes the rest, and it shares no
        address or role with the title's first profile."""
        text = (CONFIGS / "wii-epic-yarn/players3.txt").read_text()
        skips = []
        hooks, lines = entryhooks.read_profile(text, skips)
        self.assertEqual(sorted(r for _, r in hooks), ["sp_end", "sp_frame", "sp_obj_del", "sp_obj_new", "sp_tick"])
        self.assertEqual(sorted(r for _, r in skips), ["sp_draw0", "sp_draw1", "sp_draw2", "sp_draw3", "sp_paint0", "sp_ride", "sp_update"])
        first_skips = []
        first_hooks, _ = entryhooks.read_profile((CONFIGS / "wii-epic-yarn/goto.txt").read_text(), first_skips)
        self.assertFalse({a for a, _ in hooks + skips} & {a for a, _ in first_hooks + first_skips})
        self.assertFalse({r for _, r in hooks + skips} & {r for _, r in first_hooks + first_skips})
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "t.c"
            source.write_text('#include <stdio.h>\n#include "shadow_player_logic.h"\nstatic const char text[] =\n%s;\n'
                              'int main(void) { static SpSpec s; char why[160];\n'
                              '  if (!sp_spec_parse(text, &s, why, sizeof why)) { puts(why); return 1; }\n'
                              '  return !(s.tick == 0x8001007Cu && s.end == 0x8000EAE0u && s.update == 0x8009CA74u && s.frame == 0x8063B958u &&\n'
                              '           s.draws == 5 && s.draw_any_pass[4] && s.draw[4] == 0x800217B8u && s.keep_count == 3 && s.has_leash_span &&\n'
                              '           s.alias_count == 1 && s.aliases[0].bytes == 240 && s.poke_count == 2 && s.when_count == 4 &&\n'
                              '           s.delay == 60 && s.has_tint && s.hue_to == 135 && s.tint_value < 0.7f && s.has_leash && s.pass_count == 2 &&\n'
                              '           s.has_side && s.side_settle == 20 && s.has_apart && s.side_gap > s.side_rx &&\n'
                              '           s.hide_count == 2 && s.hides[0] == 0x19dbf34c92e07fd5ull && s.hide_nth[0] == 2 &&\n'
                              '           s.hides[1] == 0x2af67e6a3c78be49ull && s.hide_nth[1] == 2 && s.hide_near[0] == 0 &&\n'
                              '           s.ride == 0x8008BCF0u && s.unride_count == 2); }\n'
                              % entryhooks.c_string(lines))
            program = Path(folder) / "program"
            build([source, RUNTIME / "shadow_player_logic.c"], program)
            result = subprocess.run([str(program)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout)

    def test_glue_compiles_and_is_wired(self):
        for name in ("shadow_player.c", "gx_tint.c"):
            subprocess.run(["clang", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", f"-I{RUNTIME}", str(RUNTIME / name)],
                           check=True, capture_output=True, text=True)
        glue = (RUNTIME / "shadow_player.c").read_text()
        start = glue[glue.index("int shadow_player_start(void)"):]
        # off unless the word is exactly 1: nothing is read from the title and no pointer is set before that
        self.assertLess(start.index('if (!on || strcmp(on, "1")) {'), start.index('title_symbol("wii_entry_watch")'))
        # the pointers are taken only once the profile and the tint were accepted, and their earlier users are kept
        self.assertLess(start.index("sp_spec_parse(text, &spec"), start.index("*watch_at = watch_hook"))
        self.assertLess(start.index("gx_tint_define(TINT_NUMBER"), start.index("*watch_at = watch_hook"))
        self.assertLess(start.index("before_watch = *watch_at, before_skip = *skip_at;"), start.index("*watch_at = watch_hook, *skip_at = skip_hook;"))
        self.assertIn("if (before_watch) before_watch(c, address);", glue)
        self.assertIn("if (before_skip && before_skip(c, address)) return 1;", glue)
        # a guest call saves and restores the register file, and only calls translated code on a real stack
        call = glue[glue.index("static int machine_call("):glue.index("static uint8_t *machine_span(")]
        self.assertLess(call.index("!translated_at(function)"), call.index("dispatch(function);"))
        self.assertLess(call.index("save(c, s);"), call.index("dispatch(function);"))
        self.assertLess(call.index("dispatch(function);"), call.index("restore(c, s);"))
        # the tint's marks are always a pair round the wrapped draw
        draw = glue[glue.index("mark(TINT_NUMBER);"):]
        self.assertLess(draw.index("run_wrapped(c, address);"), draw.index("mark(0);"))
        main = (RUNTIME / "main.c").read_text()
        self.assertLess(main.index("smooth_start();"), main.index("shadow_player_start();"))
        self.assertLess(main.index("shadow_player_start();"), main.index("fill_code_slots();"))
        link = (PLATFORM / "nx_title_link.c").read_text()
        self.assertIn('if (!strcmp(name, "wii_entry_extra_profile")) return (void *)&wii_entry_extra_profile;', link)
        self.assertIn("extern const char wii_entry_extra_profile __attribute__((weak));", link)
        # the mark is no register the parser stores: it leaves before anything is counted or kept
        fifo = (RUNTIME / "gx_fifo.c").read_text()
        bp = fifo[fifo.index("static void write_bp(uint32_t value) {"):]
        self.assertLess(bp.index("if (reg == GX_TINT_REGISTER) {"), bp.index("gx_settings_written++;"))
        # the hide window: its own register, nothing stored; opened after the shadow's draw, closed at the next entry
        # and at a new frame, so player 2's crown (after player 2's draws) is never in it
        self.assertLess(bp.index("if (reg == GX_TINT_HIDE_REGISTER) {"), bp.index("gx_settings_written++;\n  if (reg == BP_MASK) {"))
        after = glue[glue.index("    mark(0);\n    in_draw = 0;\n    if (spec.hide_count) {"):]
        self.assertIn("gx_tint_hide_mark_word(TINT_NUMBER)", after[:400])
        skip = glue[glue.index("static int skip_hook("):]
        self.assertLess(skip.index("if (window_open && !in_draw) {"), skip.index("if (in_draw || tint_all == 1) return 0;"))
        frame = glue[glue.index("} else if (address == spec.frame) {"):]
        self.assertLess(frame.index("gx_tint_hide_mark_word(0)"), frame.index("sp_frame(&state"))
        draws = (RUNTIME / "gx_draw.c").read_text()
        self.assertIn("(gx_tint_on() || gx_tint_hiding() || tint_capture_on() >= 2) && (gx_tint_hides_any() || tint_capture_on())", draws)
        # a tinted texture is a texture of its own in both caches
        self.assertIn("gx_palette_identity(image, palette) ^ gx_tint_identity())", (RUNTIME / "gx_draw.c").read_text())
        texture = (RUNTIME / "gx_texture.c").read_text()
        self.assertLess(texture.index("identity ^= gx_tint_identity();"), texture.index("if (memo && memo->key == identity) return texture;"))

    def test_off_unless_the_word_is_given_and_off_in_kirbys_play_words(self):
        """The console's default is off (no word, no hooks taken); Kirby's Mac play words name it once, set to 0 (the
        3-player mod is a setting: mac-play.env =1 or `nu run kirby-epic-yarn --players 3`), and no other title's words
        name it."""
        glue = (RUNTIME / "shadow_player.c").read_text()
        self.assertIn('const char *on = word("SHADOW_PLAYERS");\n  if (!on || strcmp(on, "1")) {', glue)
        words = (CONFIGS / "wii-epic-yarn/mac-play.env").read_text().splitlines()
        self.assertEqual([line for line in words if "SHADOW_PLAYERS" in line and not line.startswith("#")], ["WII_RECOMP_SHADOW_PLAYERS=0"])
        for other in CONFIGS.glob("*/*.env"):
            if other.parent.name != "wii-epic-yarn":
                self.assertNotIn("SHADOW_PLAYERS", other.read_text(), other)


class ExtraProfiles(unittest.TestCase):
    def test_paths(self):
        self.assertEqual(entryhooks.extra_paths(["x", "--entry-hooks-extra", "a.txt,b.txt"]), ["a.txt", "b.txt"])
        self.assertEqual(entryhooks.extra_paths(["x", "--entry-hooks-extra", "a.txt"]), ["a.txt"])
        old = os.environ.pop("WII_SWHD_ENTRY_HOOKS_EXTRA", None)
        try:
            self.assertEqual(entryhooks.extra_paths(["x"]), [])
            os.environ["WII_SWHD_ENTRY_HOOKS_EXTRA"] = "c.txt"
            self.assertEqual(entryhooks.extra_paths(["x"]), ["c.txt"])
            self.assertEqual(entryhooks.extra_paths(["x", "--entry-hooks-extra", "a.txt"]), ["a.txt"])  # the argument wins
        finally:
            os.environ.pop("WII_SWHD_ENTRY_HOOKS_EXTRA", None)
            if old is not None:
                os.environ["WII_SWHD_ENTRY_HOOKS_EXTRA"] = old
        with self.assertRaises(SystemExit):
            entryhooks.extra_paths(["x", "--entry-hooks-extra"])

    def test_apply(self):
        with tempfile.TemporaryDirectory() as folder:
            g = tree(folder)
            entryhooks.apply(g, g / "goto.txt", [g / "players.txt"])
            code = (g / "swhd_code_000.c").read_text()
            for address, line in ((0x80001000, "PPC_ENTRY_HOOK(c, 0x80001000u);"), (0x80003000, "PPC_ENTRY_HOOK(c, 0x80003000u);"),
                                  (0x80002000, "if (PPC_ENTRY_SKIP(c, 0x80002000u)) return;"), (0x80004000, "if (PPC_ENTRY_SKIP(c, 0x80004000u)) return;")):
                self.assertIn("void s_%08X(Cpu* __restrict c) {\n    %s\n    PPC_ENTER" % (address, line), code)
            self.assertEqual(code.count("PPC_ENTRY_HOOK") + code.count("PPC_ENTRY_SKIP"), 4)  # 80005000 untouched
            glue = (g / "swhd_glue_000.c").read_text()
            first = glue[glue.index("wii_entry_hook_profile[]"):glue.index("wii_entry_extra_profile[]")]
            extra = glue[glue.index("wii_entry_extra_profile[]"):]
            # each reader gets its own lines only: the first profile's readers refuse a role they don't know
            self.assertIn('"hook 80001000 start_config\\n"', first)
            self.assertNotIn("sp_", first)
            self.assertNotIn("sp ", first)
            self.assertIn('"hook 80003000 sp_tick\\n"', extra)
            self.assertIn('"sp let mgr = [sda-0x10]\\n"', extra)  # comments and extra blanks gone
            self.assertNotIn("start_config", extra)
            self.assertEqual(glue.count('__attribute__((visibility("default"))) const char wii_entry_extra_profile[]'), 1)

    def test_no_extra_profile_no_change(self):
        """Without the extra profile the generated tree is byte for byte what it was before this existed."""
        with tempfile.TemporaryDirectory() as one, tempfile.TemporaryDirectory() as two:
            a, b = tree(one), tree(two)
            entryhooks.apply(a, a / "goto.txt")
            entryhooks.apply(b, b / "goto.txt", [])
            for name in ("swhd_code_000.c", "swhd_glue_000.c"):
                self.assertEqual((a / name).read_text(), (b / name).read_text())
            # What entryhooks.py wrote for this tree before it knew of extra profiles (NativeU 6d7e1f33).
            before = {"swhd_code_000.c": "51622d052b9e2e971b0f6983be7f74e6451359f1e7966e9e496a49eab0d0aa77",
                      "swhd_glue_000.c": "1c7dcf46df30d30add27e4232ec63fd4fedd339613b15454a7cba5a3ff2690f9"}
            for name, digest in before.items():
                self.assertEqual(hashlib.sha256((a / name).read_bytes()).hexdigest(), digest)
            self.assertNotIn("wii_entry_extra_profile", (a / "swhd_glue_000.c").read_text())
            self.assertNotIn("0x80003000u", (a / "swhd_code_000.c").read_text().replace("PPC_ENTER(0x80003000u)", ""))

    def test_two_extra_profiles(self):
        with tempfile.TemporaryDirectory() as folder:
            g = tree(folder, more="hook 80005000 other_role\nother line\n")
            entryhooks.apply(g, g / "goto.txt", [g / "players.txt", g / "more.txt"])
            glue = (g / "swhd_glue_000.c").read_text()
            extra = glue[glue.index("wii_entry_extra_profile[]"):]
            self.assertLess(extra.index("sp_tick"), extra.index("other_role"))
            self.assertIn("PPC_ENTRY_HOOK(c, 0x80005000u);", (g / "swhd_code_000.c").read_text())

    def test_refused(self):
        cases = {
            "an address the first profile names": "hook 80001000 sp_tick\n",
            "an address the first profile skips": "skip 80002000 sp_update\n",
            "a role the first profile names": "hook 80003000 start_config\n",
            "a role the first profile skips": "skip 80003000 draw_pass\n",
            "no hook at all": "sp let mgr = [sda-0x10]\n",
            "a bad line": "hook 8000300 sp_tick\n",
            "not a function entry": "hook 80003002 sp_tick\n",
            "a body that isn't there": "hook 80009000 sp_tick\n",
        }
        for what, extra in cases.items():
            with tempfile.TemporaryDirectory() as folder:
                g = tree(folder, extra=extra)
                with self.assertRaises(SystemExit, msg=what):
                    entryhooks.apply(g, g / "goto.txt", [g / "players.txt"])
        with tempfile.TemporaryDirectory() as folder:  # two extra profiles naming the same address
            g = tree(folder, more="hook 80003000 other_role\n")
            with self.assertRaises(SystemExit):
                entryhooks.apply(g, g / "goto.txt", [g / "players.txt", g / "more.txt"])


@unittest.skipUnless(shutil.which("clang") and sys.platform == "darwin", "needs clang and the guest memory window")
class ShadowPlayerGlue(unittest.TestCase):
    def test_behaviour(self):
        """shadow_player.c run: the pointers it takes, its guest calls, the wrapped update and draws."""
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "program"
            sources = [HERE / "c/test_shadow_player_glue.c"] + [RUNTIME / n for n in ("shadow_player.c", "shadow_player_logic.c", "gx_tint.c")]
            # no address sanitizer: its shadow memory sits where the guest's window is reserved
            subprocess.run(["clang", "-Wall", "-Wextra", "-Werror", "-O1", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                            f"-I{RUNTIME}", *map(str, sources), "-lm", "-o", str(program)], check=True, capture_output=True, text=True)
            for case in ("off", "no_profile", "console_word", "life", "refused_calls", "bad_stack", "no_owner"):
                with self.subTest(case):
                    result = subprocess.run([str(program), case], capture_output=True, text=True, timeout=60)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertIn("ok " + case, result.stdout)


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class ThreeControllers(unittest.TestCase):
    def test_three_controllers_three_players(self):
        import build_file
        try:
            compile_flags, link_flags = build_file.sdl3_flags()
        except SystemExit:
            self.skipTest("needs SDL3")
        sources = [HERE / "c/test_pads_three.c"] + [RUNTIME / name for name in ("pads.c", "pad_map.c", "input.c", "controllers.c", "settings_file.c", "swing.c", "settings_menu.c", "gyro_prefs.c")]
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "program"
            subprocess.run(["clang", *map(str, sources), "-w", "-O1", "-fwrapv", f"-I{RUNTIME}", f"-I{HERE}", f"-I{HERE / 'c'}", "-I/usr/local/include",
                            "-I/opt/homebrew/include", "-lm", *compile_flags.split(), *link_flags.split(), "-o", str(program)], check=True)
            env = {**os.environ, "SDL_JOYSTICK_HIDAPI": "0", "SDL_JOYSTICK_MFI": "0", "SDL_JOYSTICK_IOKIT": "0"}
            result = subprocess.run([str(program)], capture_output=True, text=True, timeout=60, env=env, cwd=folder)
            traced = subprocess.run([str(program)], capture_output=True, text=True, timeout=60, env={**env, "WII_RECOMP_PAD_TRACE": "1"}, cwd=folder)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)
        self.assertNotIn("pad trace:", result.stderr)  # off unless asked
        # The trace (WII_RECOMP_PAD_TRACE=1): every connect and every change, each pad to its own player only.
        self.assertEqual(traced.returncode, 0, traced.stdout + traced.stderr)
        import re
        connects = re.findall(r"pad trace: Virtual Pro Controller \[id (\d+)\] connected: player (\d)", traced.stderr)
        self.assertEqual([p for _, p in connects], ["1", "2", "3", "3"])  # the third comes back as player 3
        owner = {}
        for pad, player in connects:
            owner[pad] = player
        changes = re.findall(r"pad trace: Virtual Pro Controller \[id (\d+)\] -> player (\d): buttons ([0-9a-f]{8})", traced.stderr)
        self.assertTrue(changes)
        for pad, player, _ in changes:
            self.assertEqual(owner[pad], player, pad)
        self.assertEqual({p for _, p, b in changes if b != "00000000"}, {"1", "2", "3"})
        for player in (1, 2, 3):
            self.assertIn("controllers: Virtual Pro Controller is player %d" % player, result.stderr)
        self.assertIn("controllers: player 3's Virtual Pro Controller disconnected", result.stderr)
        self.assertNotIn("is player 4", result.stderr)

    def sticks(self, controls, mode):
        import build_file
        try:
            compile_flags, link_flags = build_file.sdl3_flags()
        except SystemExit:
            self.skipTest("needs SDL3")
        sources = [HERE / "c/test_pads_sticks.c"] + [RUNTIME / name for name in ("pads.c", "pad_map.c", "input.c", "controllers.c", "settings_file.c", "swing.c", "settings_menu.c", "gyro_prefs.c")]
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "program"
            ini = Path(folder) / "controls.ini"
            ini.write_text(controls)
            subprocess.run(["clang", *map(str, sources), "-w", "-O1", "-fwrapv", f"-I{RUNTIME}", f"-I{HERE}", f"-I{HERE / 'c'}", "-I/usr/local/include",
                            "-I/opt/homebrew/include", "-lm", *compile_flags.split(), *link_flags.split(), "-o", str(program)], check=True)
            return subprocess.run([str(program), str(ini), mode], capture_output=True, text=True, timeout=120,
                                  env={**os.environ, "SDL_JOYSTICK_HIDAPI": "0", "SDL_JOYSTICK_MFI": "0", "SDL_JOYSTICK_IOKIT": "0"}, cwd=folder)

    def test_every_stick_moves_its_player_with_the_apps_controls(self):
        """Three controllers, stick only: each player walks both ways as player 1 does (the Mac app's file)."""
        result = self.sticks((CONFIGS / "wii-epic-yarn/mac-controls.ini").read_text(), "new")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)

    def test_the_old_file_left_players_2_and_3_without_a_stick(self):
        """The file older apps shipped (player 1's section only): the stick reached player 1 alone (the bug)."""
        old = "[player1]\nattachment = none\nsideways = yes\n\n[keys]\nup = left\ndown = right\nleft = down\nright = up\n"
        result = self.sticks(old, "old")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(result.stdout.endswith("ok\n"), result.stdout)

    def test_the_mac_controls_hold_every_player_as_player_1(self):
        text = (CONFIGS / "wii-epic-yarn/mac-controls.ini").read_text()
        sections, name = {}, None
        for line in text.splitlines():
            line = line.split("#", 1)[0].strip()
            if line.startswith("["):
                name = line
                sections[name] = []
            elif line:
                sections[name].append(line)
        for player in (2, 3, 4):
            self.assertEqual(sections["[player%d]" % player], sections["[player1]"])
        self.assertIn("sideways = yes", sections["[player1]"])
        self.assertIn("attachment = none", sections["[player1]"])

    def test_the_kirby_preset_has_player_3(self):
        """The third controller is held as the others are: [player3] is the same as [player2]."""
        text = (CONFIGS / "wii-epic-yarn/controllers.ini").read_text()
        sections = {}
        for line in text.splitlines():
            line = line.split("#", 1)[0].strip()
            if line.startswith("["):
                name = line
                sections[name] = []
            elif line:
                sections[name].append(line)
        self.assertEqual(sections["[player3]"], sections["[player2]"])
        self.assertIn("sideways = yes", sections["[player3]"])


if __name__ == "__main__":
    unittest.main()

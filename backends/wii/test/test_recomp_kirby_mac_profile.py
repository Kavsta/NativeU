#!/usr/bin/env python3
"""Kirby's Mac profile (configs/wii-epic-yarn/mac-play.env + mac-build.env, kirbymac-parity 12-31): every word is one
the Mac runtime / translator / title build reads, the Switch play line's levers are all there, and no Switch-only word is."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent.parent
CONFIG = ROOT / "configs/wii-epic-yarn"
RUNTIME = HERE.parent / "recomp/runtime"
TRANSLATE = HERE.parent / "recomp/translate"


def words(path):
    out = {}
    for line in path.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        m = re.fullmatch(r'([A-Z][A-Z0-9_]*)=("?)([^"]*)\2', line)
        assert m, "not KEY=VALUE: %r" % line
        out[m.group(1)] = m.group(3)
    return out


def runtime_text():
    return "\n".join(p.read_text(errors="replace") for p in sorted(RUNTIME.glob("*.[ch]")) + sorted(RUNTIME.glob("*.m")))


class MacPlay(unittest.TestCase):
    def setUp(self):
        self.play = words(CONFIG / "mac-play.env")

    def test_every_word_is_read_by_the_mac_runtime(self):
        text = runtime_text()
        for key in self.play:
            short = re.sub(r"^(WII_RECOMP_|NX_WII_)", "", key)
            # read whole (getenv / word_on), or by the short name through a NX_WII_/WII_RECOMP_ prefix reader (smooth.c)
            self.assertTrue('"%s"' % key in text or 'word("%s")' % short in text, key)

    def test_the_switch_play_levers_are_on(self):
        for key in ("WII_RECOMP_PIPE_LINEAR", "WII_RECOMP_PIPE_FAST", "NX_WII_ASYNC_IO", "NX_WII_TEX_FAST", "NX_WII_TEX_WORKER",
                    "WII_RECOMP_AX_FX_FAST", "WII_RECOMP_MIX_WORKER", "WII_RECOMP_SMOOTH", "WII_RECOMP_FAST_HASH",
                    "WII_RECOMP_FAST_KEYS"):
            self.assertEqual(self.play.get(key), "1", key)

    def test_no_switch_only_word(self):
        for key in self.play:
            self.assertNotRegex(key, r"CORE|MHZ|DEKO|RAM_ALIGN|REMOTE|CPU_BOOST|SHADER_PACK|DISC|WATCHDOG|SAVES_FROM|GOTO|DEV")

    def test_no_measurement_word_in_a_play_profile(self):
        for key in self.play:
            self.assertNotRegex(key, r"_LOG$|CHECK|COUNT|TEST|GX_ZONES|_OFF$")


class MacBuild(unittest.TestCase):
    def setUp(self):
        self.build = words(CONFIG / "mac-build.env")

    def test_translation_words_are_read_by_the_translator(self):
        text = "\n".join(p.read_text() for p in TRANSLATE.glob("*.py"))
        for key in self.build:
            if key != "WII_RECOMP_TITLE_FLAGS":
                self.assertIn('"%s"' % key, text, key)
        self.assertEqual(self.build["WII_CPU_MODEL"], "yoshi")

    def test_title_flags_are_switch_build_options(self):
        flags = self.build["WII_RECOMP_TITLE_FLAGS"].split()
        text = runtime_text() + "\n".join(p.read_text() for p in (RUNTIME / "swhd").glob("*.h"))
        for flag in flags:
            if flag.startswith("-D"):
                macro = flag[2:].split("=")[0]
                self.assertIn(macro, text, flag)
        self.assertIn("-DWII_RECOMP_PIPE_INLINE", flags)  # runtime-gated by PIPE_FAST: one title serves both
        icache = [f for f in flags if f.startswith("-DWII_SWHD_ICACHE=")]
        self.assertEqual(len(icache), 1)
        self.assertTrue(2 <= int(icache[0].split("=")[1]) <= 8)
        self.assertNotIn("-ffixed-x28", flags)  # BASE_REG is Switch-only (the Mac window is a constant)
        self.assertFalse(any(f.startswith("-mcpu=cortex") for f in flags))


class Launcher(unittest.TestCase):
    """configs/wii-epic-yarn/mac-launch.sh is what reads mac-play.env: run it around a stand-in console."""

    def launch(self, extra=None, seed=False, controls=None, players_file=None, runs=1):
        with tempfile.TemporaryDirectory() as folder:
            top = Path(folder) / "Game.app/Contents"
            (top / "MacOS").mkdir(parents=True)
            (top / "Resources/disc/sys").mkdir(parents=True)
            shutil.copy(CONFIG / "mac-launch.sh", top / "MacOS/Launch")
            shutil.copy(CONFIG / "mac-play.env", top / "Resources/mac-play.env")
            if seed:
                (top / "Resources/shader-seed.bin").write_bytes(b"x")
            if controls is not None:
                (top / "Resources/controls.ini").write_text(controls)
            console = top / "MacOS/wii-recomp"
            console.write_text('#!/bin/sh\nenv; echo "ARG=$1"\n')
            console.chmod(0o755)
            data = Path(folder) / "data"
            env = {"HOME": folder, "PATH": "/usr/bin:/bin", "WII_RECOMP_USER_DIR": str(data), **(extra or {})}
            if players_file is not None:
                data.mkdir()
                (data / "controllers.ini").write_text(players_file)
            for _ in range(runs):
                subprocess.run(["/bin/bash", str(top / "MacOS/Launch")], env=env, check=True, capture_output=True, timeout=20)
            self.controllers = (data / "controllers.ini").read_text() if (data / "controllers.ini").exists() else None
            got = dict(line.split("=", 1) for line in (data / "latest.log").read_text().splitlines() if "=" in line)
            self.assertTrue((data / "shader-cache").is_dir())  # The console makes only the last level.
            return got

    def test_every_play_word_is_exported(self):
        got = self.launch()
        for key, value in words(CONFIG / "mac-play.env").items():
            self.assertEqual(got.get(key), value, key)
        self.assertTrue(got["ARG"].endswith("Resources/disc/sys"), got["ARG"])
        self.assertNotIn("WII_RECOMP_SHADER_SEED", got)

    def test_the_players_word_wins_and_the_seed_is_named_when_shipped(self):
        got = self.launch({"WII_RECOMP_RENDERER": "vulkan"}, seed=True)
        self.assertEqual(got["WII_RECOMP_RENDERER"], "vulkan")
        self.assertTrue(got["WII_RECOMP_SHADER_SEED"].endswith("Resources/shader-seed.bin"))


def sections(text):
    out, name = {}, None
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if line.startswith("["):
            name = line.strip("[]").strip()
            out.setdefault(name, [])
        elif line:
            out[name].append(line)
    return out


class LauncherControls(Launcher):
    """The app's controls.ini (mac-controls.ini) reaches the player's controllers.ini: whole the first time, and later
    only the [playerN] sections that file sets nothing in (an older app copied player 1's alone: pads 2 and 3 then had
    no stick), never changing a line the player's file has."""
    APP = (CONFIG / "mac-controls.ini").read_text()
    OLD = "[player1]\nattachment = none\nsideways = yes\n\n[keys]\nup = left\ndown = right\nleft = down\nright = up\n"

    def test_first_start_copies_the_file(self):
        self.launch(controls=self.APP)
        self.assertEqual(self.controllers, self.APP)

    def test_an_old_file_gets_players_2_to_4_and_keeps_its_lines(self):
        self.launch(controls=self.APP, players_file=self.OLD)
        self.assertTrue(self.controllers.startswith(self.OLD))
        got = sections(self.controllers)
        for player in (2, 3, 4):
            self.assertEqual(got["player%d" % player], ["attachment = none", "sideways = yes"])
        self.assertEqual(got["keys"], sections(self.OLD)["keys"])

    def test_twice_adds_nothing_more(self):
        self.launch(controls=self.APP, players_file=self.OLD, runs=2)
        self.assertEqual(self.controllers.count("[player2]"), 1)
        self.assertEqual(self.controllers.count("[player4]"), 1)

    def test_a_players_own_section_wins(self):
        mine = self.OLD + "\n[player2]\nsideways = no\nattachment = nunchuk\n"
        self.launch(controls=self.APP, players_file=mine)
        got = sections(self.controllers)
        self.assertEqual(got["player2"], ["sideways = no", "attachment = nunchuk"])
        self.assertEqual(got["player3"], ["attachment = none", "sideways = yes"])
        self.assertTrue(self.controllers.startswith(mine))

    def test_a_section_with_comments_only_is_filled(self):
        mine = self.OLD + "\n[player3]\n# sideways = no\n\n"
        self.launch(controls=self.APP, players_file=mine)
        self.assertEqual(sections(self.controllers)["player3"], ["attachment = none", "sideways = yes"])

    def test_a_section_with_comments_only_gets_its_lines_once(self):
        mine = self.OLD + "\n[player3]\n# sideways = no\n\n"
        self.launch(controls=self.APP, players_file=mine, runs=2)
        self.assertEqual(self.controllers.count("sideways = yes"), 4)  # player 1's, and 2 to 4 once each

    def test_windows_line_ends_and_a_comment_after_the_header(self):
        mine = self.OLD.replace("\n", "\r\n") + "\r\n[player2] # mine\r\nsideways = no\r\n"
        self.launch(controls=self.APP, players_file=mine)
        mine = mine.replace("\r\n", "\n")  # as read back
        self.assertTrue(self.controllers.startswith(mine))
        self.assertNotIn("\n[player1]\n", self.controllers[len(mine):])
        self.assertNotIn("\n[player2]\n", self.controllers[len(mine):])
        self.assertIn("\n[player3]\n", self.controllers[len(mine):])

    def test_an_empty_file_gets_every_player(self):
        self.launch(controls=self.APP, players_file="")
        got = sections(self.controllers)
        for player in (1, 2, 3, 4):
            self.assertEqual(got["player%d" % player], ["attachment = none", "sideways = yes"])

    def test_no_app_file_leaves_the_players_file_alone(self):
        self.launch(players_file=self.OLD)
        self.assertEqual(self.controllers, self.OLD)


class Comments(unittest.TestCase):
    def test_configs_cite_no_working_notes(self):
        for path in sorted(CONFIG.iterdir()):
            self.assertNotRegex(path.read_text(), r"research/|\bUSER\b|\b1[0-2]-[0-3]\d\b|kirby(nx|mac|goto|smooth|yarn|swap)|play\d{4}|ymbyf",
                                path.name)


class NativeProfile(unittest.TestCase):
    """the repo profile = the Switch play line's (ymbyf): one profile for both builds"""
    PLAY_ON = {"gx1", "gx2", "mem1", "sdk1", "sdk2", "nw4r1", "spline1"}
    PLAY_OFF = {"gx3", "gx4", "gx5", "yarn2"}  # gx3-5: not in the play line; yarn2: waits for its HW A/B

    def test_batches_as_the_play_line(self):
        text = (CONFIG / "native.txt").read_text()
        state = dict(re.findall(r"(?m)^batch (\w+) (on|off)\b", text))
        self.assertEqual({b for b, s in state.items() if s == "on"}, self.PLAY_ON)
        self.assertEqual({b for b, s in state.items() if s == "off"}, self.PLAY_OFF)


if __name__ == "__main__":
    unittest.main()

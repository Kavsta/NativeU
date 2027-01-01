#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""The 3-player mods (Yoshi's shadow player + third panel, Kirby's shadow player) are OFF in every default profile
and env file, and turned on only by the launcher's `nu run ... --players 3` (titles/*.toml players3 words)."""
import pathlib
import re
import sys
import tomllib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
# the words that switch a 3-player mod on (any value but 0 / off / empty)
ON_WORDS = ("NWIIU_SHADOW_PLAYERS", "NWIIU_P3_SYNTH", "WII_RECOMP_SHADOW_PLAYERS", "NX_WII_SHADOW_PLAYERS",
            "NATIVEU_WII_ENGINE_SHADOW_PLAYERS", "NATIVEU_WII_SHADOW_PLAYERS")
OFF = ("", "0", "off", "no", "false")


def env_lines(path):
    for line in path.read_text().splitlines():
        line = line.strip()
        if line.startswith("export "):
            line = line[7:]
        m = re.match(r"([A-Z][A-Z0-9_]*)=(.*)$", line)
        if m:
            yield m.group(1), m.group(2).strip().strip('"').split("#")[0].strip()


def on(word, value):
    return word in ON_WORDS and str(value).strip().lower() not in OFF


class DefaultsOff(unittest.TestCase):
    def test_title_profiles(self):
        for toml in sorted((ROOT / "configs").glob("*.toml")):
            data = tomllib.loads(toml.read_text())
            for name, profile in data.get("env_profile", {}).items():
                for word, value in profile.items():
                    self.assertFalse(on(word, value), f"{toml.name} [env_profile.{name}] {word}={value}")

    def test_env_files(self):
        files = [p for p in (ROOT / "configs").rglob("*") if p.is_file() and (p.suffix in (".env", ".sh") or p.name == "env.txt")]
        self.assertTrue(any(p.name == "mac-play.env" for p in files), "the Kirby Mac play words are checked")
        for path in files:
            for word, value in env_lines(path):
                self.assertFalse(on(word, value), f"{path.relative_to(ROOT)}: {word}={value}")

    def test_the_launcher_offers_them_as_a_setting(self):
        sys.path.insert(0, str(ROOT / "tools/nulauncher"))
        from nulauncher import manifest
        titles = manifest.load_all()
        for name in ("yoshi", "kirby-epic-yarn"):
            words = dict(titles[name].targets["mac"].players3)
            self.assertTrue(words and all(on(w, v) for w, v in words.items() if w in ON_WORDS), name)
        self.assertEqual(titles["color-splash"].targets["mac"].players3, ())

    def test_checker_catches_an_on_word(self):  # the test's own mutant
        self.assertTrue(on("WII_RECOMP_SHADOW_PLAYERS", "1") and on("NWIIU_SHADOW_PLAYERS", "yes"))
        self.assertFalse(on("WII_RECOMP_SHADOW_PLAYERS", "0") or on("NWIIU_PLAYERS", "3"))


if __name__ == "__main__":
    unittest.main()

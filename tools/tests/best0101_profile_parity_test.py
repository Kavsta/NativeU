#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""best-0101 parity: each title's default profile carries the settings of its final / installed build, the warm
lists are there, and the SWHD CPU tier stays opt-in (no profile turns NWIIU_SWHD_CPU on)."""
import pathlib
import tomllib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CONFIGS = ROOT / "configs"


def profile(toml, name, seen=None):
    """The words of [env_profile.<name>] with its base chain (title profiles only; built-ins are not expanded)."""
    data = tomllib.loads((CONFIGS / toml).read_text())["env_profile"]
    seen = seen or set()
    if name in seen or name not in data:
        return {}
    seen.add(name)
    words = {}
    for base in [b.strip() for b in str(data[name].get("base", "")).split(",") if b.strip()]:
        words.update(profile(toml, base, seen))
    words.update({k: v for k, v in data[name].items() if k != "base"})
    return words


# (title config, profile the play path uses, words that must be there with these values)
FINAL = [
    ("yoshi-eu-v16.toml", "yoshi-direct", {
        "NWIIU_GS_EMU": "1", "NWIIU_GS_GPU_BATCH": "1", "NWIIU_VS_SAMPLER": "1", "NWIIU_PREWARM_FULL": "1",
        "NWIIU_INDIRECT_CHAIN": "1", "NWIIU_PATCH_COVER_CHAIN": "1", "NWIIU_SLICE_SLACK": "64",
        "NWIIU_SO_GATHER": "1", "NWIIU_SO_LAND": "1", "NWIIU_SO_CPU": "1", "NWIIU_SO_BATCH": "1",
        "NWIIU_MAP60": "1", "NWIIU_HLE_LEAF": "1", "NWIIU_REWRITES": "taskmgr_wait", "NWIIU_MSL_FRAG_INLINE": "1",
        "NWIIU_MSL_VERT_INLINE": "1", "NWIIU_PCORE": "1", "NWIIU_MTL_DRAW_DIRECT": "1", "NWIIU_BUMP_HEARTS": "off",
        "NWIIU_FPS_CAP": "60", "NWIIU_SHADER_PREWARM": "1"}),
    ("yoshi-eu-v16.toml", "yoshi-4k", {"NWIIU_UPSCALE": "metalfx", "NWIIU_UPSCALE_SCALE": "3", "NWIIU_GS_EMU": "1"}),
    ("asa-eu-v18.toml", "asa", {"NWIIU_GUEST_CORES": "3", "NWIIU_COMPANION_NATIVE": "1", "NWIIU_INTERP_CHAIN": "2",
                                "NWIIU_PAD_POINTER": "on", "NWIIU_TEX_R16": "2", "NWIIU_AUDIO_DEVICE_CLOCK": "1",
                                "NWIIU_SHADER_PREWARM": "1"}),
    ("pushmo-us-v0.toml", "pushmo", {"NWIIU_HEAP_FAST": "1", "NWIIU_HEAP_MIRROR_DELTA": "1",
                                     "NWIIU_HEAP_MIRROR_DEFER": "1", "NWIIU_DRC_TV_TOUCH": "1"}),
]
LISTS = {"yoshi-eu-v16": ("nwpl", "nwsg", "nwpr", "nwgs", "nwtr"), "asa-eu-v18": ("nwpl", "nwsg", "nwvr"),
         "pushmo-us-v0": ("nwpl", "nwsg")}


class Parity(unittest.TestCase):
    def test_final_words_are_on_by_default(self):
        for toml, name, want in FINAL:
            words = profile(toml, name)
            for key, value in want.items():
                self.assertEqual(str(words.get(key)), value, f"{toml} [{name}] {key}")

    def test_warm_lists_are_there(self):
        for title, kinds in LISTS.items():
            for kind in kinds:
                path = CONFIGS / title / f"{title}.{kind}"
                self.assertTrue(path.is_file() and path.stat().st_size > 0, path)
        self.assertGreater((CONFIGS / "yoshi-eu-v16/yoshi-eu-v16.nwpl").stat().st_size, 2_000_000)  # the 14082-row list

    def test_yoshi_hle_rows(self):
        hooks = tomllib.loads((CONFIGS / "yoshi-eu-v16.toml").read_text())["hle_hooks"]
        text = " ".join(hooks.values())
        for row in ("taskmgr_wait", "g3d_aabb_points", "g3d_sphere_frustum", "g3d_resdic_find_index",
                    "g3d_resdic_find_data", "crc16_ccitt", "BpeLoop", "ResDicFind", "ExpHeapFitLoop"):
            self.assertIn(row, text)

    # Profiles a player picks on purpose (never a title's default): the only ones allowed to turn the tier on.
    SWHD_OPT_IN = {("asa-eu-v18.toml", "asa-swhd")}

    def test_swhd_tier_stays_opt_in(self):
        seen = set()
        for toml in CONFIGS.glob("*.toml"):
            profiles = tomllib.loads(toml.read_text()).get("env_profile", {})
            for name, words in profiles.items():
                on = str(words.get("NWIIU_SWHD_CPU", "0")).lower() in ("1", "on", "yes")
                opt_in = (toml.name, name) in self.SWHD_OPT_IN
                if on:
                    self.assertTrue(opt_in, f"{toml.name} [{name}] turns the SWHD tier on")
                    seen.add((toml.name, name))
                # nothing may inherit the tier from an opt-in profile
                base = words.get("base")
                if base and (toml.name, base) in self.SWHD_OPT_IN:
                    self.assertTrue(opt_in, f"{toml.name} [{name}] inherits the tier from [{base}]")
        self.assertEqual(seen, self.SWHD_OPT_IN, "each opt-in SWHD profile exists and turns the tier on")
        asa = tomllib.loads((CONFIGS / "asa-eu-v18.toml").read_text())["env_profile"]["asa"]
        self.assertNotIn("NWIIU_SWHD_CPU", asa, "the default asa profile stays without the tier")


if __name__ == "__main__":
    unittest.main()

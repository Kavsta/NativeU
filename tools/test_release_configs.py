#!/usr/bin/env python3
"""Release-default gate for the Mac player configs (configs/*.toml): no shipped title config turns on a diagnostic
(statistics, traces, logs, dumps, profilers, flight recorder, verify modes, captures, benchmarks, HUD counters).
Settings whose names only look like one are listed in NOT_DIAG with the reason. Synthetic cases test the rule."""
import re
import sys
import tomllib
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DIAG = re.compile(r"STATS|TRACE|_LOG|LOG_|LOG$|DUMP|PROF|FLIGHTREC|VERIFY|DEBUG|CAPTURE|HITCH|CENSUS|BENCH|WATCH|"
                  r"_CHECK$|TIMING|SPY|AUDIT|BLAME|_HUD|SHOW_FPS|_FPS$")
NOT_DIAG = {
    "NWIIU_FPS_CAP": "frame-rate cap (player setting)",
    "NWIIU_COMPILE_OVERLAY": "the shader compiling card shown to the player",
    "NWIIU_COUNTRY_ID": "console region setting",
}


def leaves(x, pre=""):
    if isinstance(x, dict):
        for k, v in x.items():
            yield from leaves(v, f"{pre}{k}.")
    else:
        yield pre[:-1], x


def findings(doc):
    out = []
    for path, value in leaves(doc):
        key = path.rsplit(".", 1)[-1]
        if DIAG.search(key) and key not in NOT_DIAG and str(value) not in ("0", "", "False", "false", "off"):
            out.append(f"{path} = {value!r}")
    return out


class ReleaseConfigs(unittest.TestCase):
    def test_shipped_configs(self):
        files = sorted((ROOT / "configs").glob("*.toml"))
        self.assertTrue(files)
        bad = {f.name: findings(tomllib.loads(f.read_text())) for f in files}
        self.assertEqual({k: v for k, v in bad.items() if v}, {})

    def test_rule(self):
        self.assertEqual(findings({"env": {"NWIIU_DRAW_STATS": "1"}}), ["env.NWIIU_DRAW_STATS = '1'"])
        self.assertEqual(findings({"env": {"NWIIU_FLIGHTREC": 1, "NWIIU_IMPORT_TRACE": "0"}}), ["env.NWIIU_FLIGHTREC = 1"])
        self.assertEqual(findings({"p": {"NWIIU_FPS_CAP": "60", "NWIIU_SAMPLER_STATE": "1", "NWIIU_SO_VERIFY": "0"}}), [])


if __name__ == "__main__":
    sys.exit(unittest.main())

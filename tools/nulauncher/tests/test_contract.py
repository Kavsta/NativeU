# SPDX-License-Identifier: MPL-2.0
"""The event schema, and what nu relies on in the repository's own builder."""
import io
import json
import re
import subprocess
import sys

import pytest

from conftest import ROOT, OTHER
from nulauncher import events, game, manifest
from nulauncher.errors import STEP_IDS, step_code

BUILDER = ROOT / "tools/native_build.py"


def test_exit_codes_are_fixed():
    assert STEP_IDS == ("inspect", "source", "recompile", "runtime", "packs", "package", "verify", "sd-plan")
    assert [step_code(s) for s in ("inspect", "source", "package", "verify")] == [10, 11, 15, 16]


def test_schema_and_emitter_agree(world, monkeypatch):
    seen = {}

    def collect():
        for event in world.events:
            seen.setdefault(event["ev"], set()).update(set(event) - {"v", "ev"})

    rpx = world.rpx()
    (world.repo / "configs/alpha.toml").write_text((world.repo / "configs/alpha.toml").read_text() + "#\n")
    assert world.build("alpha", rpx) == 0
    collect()
    assert world.build("alpha", world.rpx("o", OTHER)) == 5
    collect()
    declared = {ev: set(required) | set(optional) for ev, (required, optional) in events.SCHEMA.items()}
    for reserved in ("run.start", "run.exit"):
        del declared[reserved]
    assert seen == declared


def test_run_events_are_reserved_in_the_schema():
    events.validate({"v": 1, "ev": "run.start", "title": "a", "argv": ["x"], "cwd": "/"})
    events.validate({"v": 1, "ev": "run.exit", "code": 0, "secs": 3})
    with pytest.raises(ValueError):
        events.validate({"v": 1, "ev": "run.start", "title": "a"})


@pytest.mark.parametrize("event", [
    {"v": 2, "ev": "note", "msg": ""}, {"v": 1, "ev": "other"}, {"v": 1, "ev": "note"},
    {"v": 1, "ev": "note", "msg": "", "extra": 1}, {"v": 1, "ev": "step", "id": "a", "state": "maybe"}])
def test_schema_rejects(event):
    with pytest.raises(ValueError):
        events.validate(event)


def test_emitter_rejects_an_undeclared_field():
    with pytest.raises(ValueError):
        events.Emitter(True, io.StringIO()).emit("note", msg="a", surprise=1)


def test_builder_still_has_the_options_nu_passes():
    text = subprocess.run([sys.executable, "-B", str(BUILDER), "--help"], capture_output=True, text=True,
                          check=True).stdout
    options = set(re.findall(r"--[a-z0-9-]+", text))
    used = {"--inspect", "--update", "--config", "--app", "--jobs"}
    for title in manifest.load_all(ROOT / "tools/nulauncher/titles").values():
        used.update(title.targets["mac"].flags)
    assert used <= options


def test_real_inspect_of_a_synthetic_dump(tmp_path):
    code = tmp_path / "title/code"
    code.mkdir(parents=True)
    (code / "game.rpx").write_bytes(b"\x7fELF synthetic")
    found = game.inspect(ROOT, code / "game.rpx")
    assert found.platform == "wiiu" and re.fullmatch("[0-9a-f]{64}", found.digest)


def test_real_inspect_of_a_synthetic_disc(tmp_path):
    header = bytearray(0x80)
    header[:4] = b"RVZ\x01"
    header[0x58:0x60] = b"TESTE1\x00\x02"
    header[0x70:0x74] = bytes.fromhex("5d1c9ea3")
    (tmp_path / "disc.rvz").write_bytes(header)
    found = game.inspect(ROOT, tmp_path / "disc.rvz")
    assert (found.platform, found.disc_id, found.revision) == ("wii", "TESTE1", 2)

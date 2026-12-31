# SPDX-License-Identifier: MPL-2.0
"""Synthetic fixtures only: a fake repository whose native_build.py writes a fake app, fake dumps
(a few bytes with the right magic), fake brew / cmake / ninja / codesign."""
import hashlib
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tools/nulauncher"))

from nulauncher import cli, events, manifest  # noqa: E402

FAKE_BUILDER = r'''
import hashlib, json, os, sys
from pathlib import Path
argv = sys.argv[1:]
with open(os.environ["FAKE_CALLS"], "a") as fp:
    fp.write(json.dumps(argv) + "\n")
game = Path(argv[0])
updates = [argv[i + 1] for i, a in enumerate(argv) if a == "--update"]
if updates:
    game = next((Path(updates[-1]) / "code").glob("*.rpx"))
if game.is_file() and game.read_bytes()[:4] == b"RVZ\x01":
    head = game.read_bytes()[0x58:0x60]
    print("wii builder selected for", game)
    print(f"Wii {head[:6].decode()} disc {head[6]} revision {head[7]}, console USA, saves Wii/x")
    if "--inspect" not in argv:
        print("DOL SHA-256", os.environ.get("FAKE_DOL") or hashlib.sha256(b"dol").hexdigest())
else:
    print("wiiu builder selected for", game)
    if game.suffix == ".rpx":
        print("RPX SHA-256", hashlib.sha256(game.read_bytes()).hexdigest())
    elif "--inspect" not in argv:
        print("RPX SHA-256", os.environ["FAKE_WUA_DIGEST"])
if "--inspect" in argv:
    sys.exit(0)
print("[1/2] one\n[2/2] two", flush=True)
if os.environ.get("FAKE_FAIL"):
    sys.exit(1)
app = Path(argv[argv.index("--app") + 1])
if app.exists():
    sys.exit("Choose a new .app output path")
(app / "Contents/MacOS").mkdir(parents=True)
launch = app / "Contents/MacOS/Launch"
launch.write_text("#!/bin/sh\n")
launch.chmod(0o755)
config = argv[argv.index("--config") + 1] if "--config" in argv else None
(app / "Contents/built.json").write_text(json.dumps({
    "argv": argv[:1], "config": config and Path(config).read_text(),
    "env": sorted(k for k in os.environ if k.startswith(("NWIIU_", "YEXP_", "WII_RECOMP_", "WII_SWHD_", "NATIVEU_")))}))
'''

GOOD = b"\x7fELF synthetic known executable"
UPDATE = b"\x7fELF synthetic updated executable"
OTHER = b"\x7fELF synthetic other executable"
CONFIG = '[target]\ntitle_id = "00050000AAAAAAAA"\nsha256 = "{}"\n'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def git(folder, *args):
    subprocess.run(["git", "-C", str(folder), "-c", "user.name=t", "-c", "user.email=t@invalid",
                    "-c", "core.hooksPath=/dev/null", *args], check=True, capture_output=True)


def manifest_text(name, sha, needs='["base"]', pass_config="true", flags='["--wiiu-fast"]'):
    return f'''schema = 1
name = "{name}"
platform = "wiiu"
[[known]]
label = "test"
title_id = "00050000AAAAAAAA"
sha256 = "{sha}"
needs = {needs}
[target.mac]
via = "native_build"
config = "configs/{name}.toml"
pass_config = {pass_config}
flags = {flags}
level = "builds"
'''


class World:
    def __init__(self, base, monkeypatch, capsys):
        self.base, self.capsys, self.monkeypatch = base, capsys, monkeypatch
        self.repo = base / "repo"
        self.home = base / "home"
        self.calls_file = base / "calls"
        (self.repo / "tools").mkdir(parents=True)
        (self.repo / "configs").mkdir()
        (self.repo / "tools/native_build.py").write_text(FAKE_BUILDER)
        titles = base / "titles"
        titles.mkdir()
        for name, data, needs in (("alpha", GOOD, '["base"]'), ("beta", UPDATE, '["base", "update"]')):
            (self.repo / f"configs/{name}.toml").write_text(CONFIG.format(digest(data)))
            (titles / f"{name}.toml").write_text(manifest_text(name, digest(data), needs))
        (titles / "gamma.toml").write_text(f'''schema = 1
name = "gamma"
platform = "wii"
[[known]]
label = "test"
disc_id = "TESTE1"
revision = 0
dol_sha256 = "{digest(b"dol")}"
[target.mac]
via = "native_build"
flags = ["--sideways"]
level = "builds"
''')
        git(self.repo, "init", "-q")
        git(self.repo, "add", ".")
        git(self.repo, "commit", "-qm", "fake")
        tools = base / "bin"
        tools.mkdir()
        for name in ("brew", "cmake", "ninja", "codesign"):
            (tools / name).write_text("#!/bin/sh\nexit 0\n")
            (tools / name).chmod(0o755)
        self.tools = tools
        monkeypatch.setattr(manifest, "TITLES_DIR", titles)
        monkeypatch.setenv("NU_HOME", str(self.home))
        monkeypatch.setenv("NU_REPO", str(self.repo))
        monkeypatch.setenv("FAKE_CALLS", str(self.calls_file))
        monkeypatch.setenv("PATH", f"{tools}:{Path(shutil.which('git')).parent}:/usr/bin:/bin")
        self.dumps = base / "dumps"

    def rpx(self, name="game", data=GOOD):
        path = self.dumps / name / "code/main.rpx"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def disc(self, disc_id=b"TESTE1", name="disc.rvz"):
        header = bytearray(0x80)
        header[:4] = b"RVZ\x01"
        header[0x58:0x60] = disc_id + bytes(2)
        header[0x70:0x74] = bytes.fromhex("5d1c9ea3")
        self.dumps.mkdir(exist_ok=True)
        (self.dumps / name).write_bytes(header)
        return self.dumps / name

    def calls(self):
        if not self.calls_file.exists():
            return []
        return [json.loads(line) for line in self.calls_file.read_text().splitlines()]

    def builds(self):
        return [c for c in self.calls() if "--inspect" not in c]

    def nu(self, *argv):
        self.capsys.readouterr()
        code = cli.main([str(a) for a in argv])
        out = self.capsys.readouterr()
        self.out, self.err = out.out, out.err
        return code

    def build(self, title, game, *extra):
        code = self.nu("build", title, "--target", "mac", "--game", game, "--events",
                       "--floor-gb", "0", *extra)
        self.events = [json.loads(line) for line in self.out.splitlines()]
        for event in self.events:
            events.validate(event)
        return code

    def result(self, title):
        return json.loads((self.home / "titles" / title / "mac/result.json").read_text())

    def app(self, title):
        return self.home / "titles" / title / f"mac/steps/package/{title}.app"


@pytest.fixture
def world(tmp_path, monkeypatch, capsys):
    return World(tmp_path.resolve(), monkeypatch, capsys)

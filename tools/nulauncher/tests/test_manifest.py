# SPDX-License-Identifier: MPL-2.0
"""The shipped manifests against the files they point at, and the golden commands."""
from pathlib import Path
import shutil
import sys

import pytest

from conftest import ROOT
from nulauncher import game, manifest, plan, source

TITLES = manifest.load_all(ROOT / "tools/nulauncher/titles")


def test_the_three_titles():
    assert sorted(TITLES) == ["color-splash", "kirby-epic-yarn", "yoshi"]


@pytest.mark.parametrize("name", sorted(TITLES))
def test_manifest_agrees_with_the_repository(name):
    assert manifest.disagreements(TITLES[name], ROOT) == []


@pytest.mark.parametrize("name", ["yoshi", "color-splash"])
def test_manifest_agrees_with_the_builder_variants(name):
    sys.path.insert(0, str(ROOT / "tools"))
    import wiiu_region
    variant = wiiu_region.VARIANTS[Path(TITLES[name].targets["mac"].config).name]
    entry = TITLES[name].known[0]
    assert (entry["title_id"].lower(), entry["product"], entry["version"]) == (
        variant.title_id, variant.product_code, variant.version)


def copy_config(title, tmp_path, old, new):
    config = title.targets["mac"].config
    (tmp_path / config).parent.mkdir(parents=True)
    (tmp_path / config).write_text((ROOT / config).read_text().replace(old, new))


def test_a_drifted_config_is_found(tmp_path):
    title = TITLES["yoshi"]
    copy_config(title, tmp_path, title.known[0]["sha256"], "0" * 64)
    assert manifest.disagreements(title, tmp_path) == ["yoshi: sha256 differs from configs/yoshi-eu-v16.toml"]


@pytest.mark.parametrize("sha, expected", [("0" * 64, 1), (None, 0)])
def test_builds_py_titles_are_compared(tmp_path, sha, expected):
    title = TITLES["yoshi"]
    copy_config(title, tmp_path, "x", "x")
    builds = tmp_path / "backends/switch-swhd/tools/recomp/builds.py"
    builds.parent.mkdir(parents=True)
    row = {"title_id": title.known[0]["title_id"], "rpx_sha256": sha or title.known[0]["sha256"]}
    builds.write_text(f"raise SystemExit('never run')\nTITLES = {{'blacklist': None, 'yoshi': {row!r}}}\n")
    assert len(manifest.disagreements(title, tmp_path)) == expected


def test_repository_builds_py_if_it_has_titles():
    builds = ROOT / "backends/switch-swhd/tools/recomp/builds.py"
    if not builds.is_file() or not manifest.builds_titles(builds):
        pytest.skip("this line's builds.py has no TITLES table yet (it is on nu/switch-shared)")
    assert all(manifest.disagreements(t, ROOT) == [] for t in TITLES.values())


def test_unknown_keys_fail(tmp_path):
    text = (ROOT / "tools/nulauncher/titles/yoshi.toml").read_text()
    (tmp_path / "yoshi.toml").write_text(text + 'words = "NWIIU_X=1"\n')
    with pytest.raises(manifest.ManifestError):
        manifest.load_all(tmp_path)


GOLDEN = {
    # docs: configs/yoshi-eu-v16.toml header, with the speed preset (--wiiu-fast)
    "yoshi": ["{game}", "--update", "{update}", "--config", "configs/yoshi-eu-v16.toml", "--wiiu-fast",
              "--app", "{app}"],
    # docs/games/color-splash.md and docs/dual-native-build.md
    "color-splash": ["{game}", "--app", "{app}"],
    # README.md quick start for a Wii disc
    "kirby-epic-yarn": ["{game}", "--sideways", "--app", "{app}"],
}


@pytest.mark.parametrize("name", sorted(GOLDEN))
def test_golden_plan(name, tmp_path):
    title = TITLES[name]
    dump = tmp_path / ("main.rpx" if title.platform == "wiiu" else "disc.rvz")
    dump.write_bytes(b"synthetic")
    updates = ()
    if title.needs_update():
        updates = (tmp_path / "update.rpx",)
        updates[0].write_bytes(b"synthetic")
    found = game.Game(dump, updates, title.platform)
    made = plan.make(title, "mac", found, True, ROOT, tmp_path / "home")
    src = source.source_dir(tmp_path / "home", made.tree)
    values = {"game": str(dump), "app": str(tmp_path / f"home/titles/{name}/mac/steps/package/{name}.app"),
              "update": str(updates[0]) if updates else ""}
    assert [s["id"] for s in made.steps] == ["inspect", "source", "package", "verify"]
    step = made.step("package")
    assert step["cwd"] == str(src)
    assert step["argv"] == [sys.executable, str(src / "tools/native_build.py"),
                            *[a.format(**values) for a in GOLDEN[name]]]


def test_kirby_switch_is_listed_but_not_offered():
    title = TITLES["kirby-epic-yarn"]
    assert list(title.targets) == ["mac"]
    assert title.hidden == {"switch": "pending its hardware gate"}


@pytest.mark.parametrize("table", ['disabled = ""', 'disabled = "x"\nvia = "native_build"'])
def test_a_disabled_target_holds_only_its_reason(tmp_path, table):
    text = (ROOT / "tools/nulauncher/titles/yoshi.toml").read_text()
    (tmp_path / "yoshi.toml").write_text(text + "[target.switch]\n" + table + "\n")
    with pytest.raises(manifest.ManifestError):
        manifest.load_all(tmp_path)

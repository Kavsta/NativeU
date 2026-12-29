# SPDX-License-Identifier: MPL-2.0
from pathlib import Path
import subprocess

import pytest

from conftest import git
from nulauncher import safety


@pytest.mark.parametrize("name", [
    "prod.keys", "PROD.KEYS", "title.keys", "dev.keys", "keys.txt", "my.keys", "disc.key", "keys.bin",
    "otp.bin", "seeprom.bin", "common-key.bin", "ckey.bin", "keys/anything.rpx", "a/Keys/b.wua"])
def test_key_names(name):
    assert safety.is_key_path("/x/" + name)


@pytest.mark.parametrize("name", ["game.rpx", "keyboard.iso", "monkeys/game.wua", "keys-of-light.rvz"])
def test_ordinary_names(name):
    assert not safety.is_key_path("/x/" + name)


@pytest.mark.parametrize("name", ["prod.keys", "keys/main.rpx"])
def test_key_input_is_refused_before_any_child(world, name):
    path = world.dumps / name
    path.parent.mkdir(parents=True)
    path.write_bytes(b"synthetic")
    assert world.build("alpha", path) == 6
    assert world.calls() == []


def test_link_to_a_key_file_is_refused(world):
    target = world.dumps / "otp.bin"
    target.parent.mkdir()
    target.write_bytes(b"synthetic")
    link = world.dumps / "game.rpx"
    link.symlink_to(target)
    assert world.build("alpha", link) == 6
    assert world.calls() == []


def test_key_update_and_linked_executable_are_refused(world):
    rpx = world.rpx()
    (world.dumps / "keys").mkdir()
    (world.dumps / "keys/u.rpx").write_bytes(b"synthetic")
    assert world.build("alpha", rpx, "--update", world.dumps / "keys") == 6
    rpx.unlink()
    rpx.symlink_to(world.dumps / "keys/u.rpx")
    assert world.build("alpha", rpx.parent.parent) == 6
    assert world.calls() == []


def test_wii_folder_holding_a_key_file_is_refused(world, tmp_path):
    from nulauncher import game
    folder = tmp_path / "disc"
    (folder / "files").mkdir(parents=True)
    (folder / "files/common-key.bin").write_bytes(b"synthetic")
    with pytest.raises(Exception) as info:
        game.input_hashes(game.Game(folder, platform="wii"))
    assert info.value.code == 6


def test_nu_home_in_a_git_tree_is_refused(world, monkeypatch):
    rpx = world.rpx()
    monkeypatch.setenv("NU_HOME", str(world.repo / "out"))
    assert world.build("alpha", rpx) == 6
    assert not (world.repo / "out").exists()


def test_out_in_a_git_tree_is_refused_even_under_nu_home(world):
    checkout = world.home / "checkout"
    checkout.mkdir(parents=True)
    git(checkout, "init", "-q")
    assert world.build("alpha", world.rpx(), "--out", checkout / "apps") == 6
    assert "git work tree" in world.events[-1]["message"]


def test_out_outside_nu_home_is_refused(world, tmp_path):
    assert world.build("alpha", world.rpx(), "--out", world.base / "elsewhere") == 6
    assert "outside NU_HOME" in world.events[-1]["message"]
    assert world.build("alpha", world.rpx(), "--out", world.home / "../elsewhere") == 6


def test_out_under_nu_home_is_used(world):
    assert world.build("alpha", world.rpx(), "--out", world.home / "apps") == 0
    assert (world.home / "apps/alpha.app").is_dir()


def test_nothing_is_written_into_the_repository(world):
    assert world.build("alpha", world.rpx()) == 0
    status = subprocess.run(["git", "-C", str(world.repo), "status", "--porcelain", "--ignored"],
                                          capture_output=True, text=True).stdout
    assert status == ""
    assert Path(world.builds()[0][-1]).is_relative_to(world.home)


@pytest.mark.parametrize("place", ["content/keys/prod.keys", "content/a/common-key.bin"])
def test_key_file_deep_in_a_title_folder_is_refused(world, place):
    rpx = world.rpx()
    path = rpx.parent.parent / place
    path.parent.mkdir(parents=True)
    path.write_bytes(b"synthetic")
    assert world.build("alpha", rpx) == 6
    assert world.calls() == []


@pytest.mark.parametrize("name", ["code/app.xml", "meta/meta.xml", "content/link.bin"])
def test_linked_metadata_leading_to_a_key_is_refused(world, name):
    rpx = world.rpx()
    target = world.dumps / "otp.bin"
    target.write_bytes(b"synthetic")
    link = rpx.parent.parent / name
    link.parent.mkdir(exist_ok=True)
    link.symlink_to(target)
    assert world.build("alpha", rpx) == 6
    assert world.calls() == []

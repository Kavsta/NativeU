# SPDX-License-Identifier: MPL-2.0
import fcntl
import json
import os
import signal
import threading

import pytest

from conftest import OTHER, UPDATE, digest, git
from nulauncher import events, game, manifest, plan, runner, source
from nulauncher.errors import NuError


def steps(world):
    return [(e["id"], e["state"], e.get("cache")) for e in world.events
            if e["ev"] == "step" and "n" not in e]


def test_build_runs_the_steps_in_order(world):
    assert world.build("alpha", world.rpx()) == 0
    assert world.events[0]["ev"] == "plan" and world.events[0]["steps"] == list(plan.ORDER)
    assert [(i, s) for i, s, _ in steps(world)] == [
        (i, s) for i in ("inspect", "source", "package", "verify") for s in ("run", "done")]
    assert [(e["n"], e["of"]) for e in world.events if "n" in e][-1] == (2, 2)
    result = world.events[-1]
    assert result["code"] == 0 and result["known"] is True and result["artefacts"][0]["kind"] == "app"
    assert world.result("alpha")["artefacts"] == result["artefacts"]
    argv = world.builds()[0]
    assert argv[argv.index("--config") + 1] == "configs/alpha.toml" and "--wiiu-fast" in argv
    assert json.loads((world.home / "settings.json").read_text())["alpha"]["game"].endswith("main.rpx")


def test_caller_words_do_not_reach_the_builder(world, monkeypatch):
    monkeypatch.setenv("NWIIU_NATIVE_REGIONS", "1")
    monkeypatch.setenv("YEXP_TITLE", "x")
    monkeypatch.setenv("WII_RECOMP_CACHE", "x")
    monkeypatch.setenv("NATIVEU_WII_ENGINE_NATIVELIB_BATCH", "gx1")  # = WII_RECOMP_NATIVELIB_BATCH (2cc311e5)
    monkeypatch.setenv("WII_SWHD_WB_CLEAN", "1")
    assert world.build("alpha", world.rpx()) == 0
    assert json.loads((world.app("alpha") / "Contents/built.json").read_text())["env"] == []


def test_a_finished_build_is_not_repeated(world):
    rpx = world.rpx()
    assert world.build("alpha", rpx) == 0
    assert world.build("alpha", rpx) == 0
    assert len(world.builds()) == 1
    assert ("package", "done", "hit") in steps(world) and ("source", "done", "hit") in steps(world)


@pytest.mark.parametrize("change", ["from", "step", "app", "commit"])
def test_what_makes_it_build_again(world, change):
    rpx = world.rpx()
    assert world.build("alpha", rpx) == 0
    extra = []
    if change == "from":
        extra = ["--from", "package"]
    elif change == "step":
        extra = ["--step", "package"]
    elif change == "app":
        (world.app("alpha") / "Contents/MacOS/Launch").write_text("edited")
    else:
        (world.repo / "configs/alpha.toml").write_text(
            (world.repo / "configs/alpha.toml").read_text() + "# new row\n")
        git(world.repo, "commit", "-qam", "row")
    assert world.build("alpha", rpx, *extra) == 0
    assert len(world.builds()) == 2


@pytest.mark.parametrize("what", ["words", "flags", "input"])
def test_step_key_holds(world, monkeypatch, what):
    monkeypatch.setattr(source, "identity", lambda repo: ("t" * 40, None, False))
    monkeypatch.setattr(source, "blob", lambda repo, tree, path: (repo / path).read_bytes())
    title = manifest.load_all()["alpha"]
    rpx = world.rpx()

    def key():
        return plan.make(title, "mac", game.Game(rpx, platform="wiiu"), True, world.repo,
                         world.home).step("package")["key"]

    before = key()
    assert key() == before
    if what == "words":
        config = world.repo / "configs/alpha.toml"
        config.write_text(config.read_text() + '[env_profile.a]\nNWIIU_X = "1"\n')
    elif what == "flags":
        title = manifest.Title(title.name, title.platform, title.known,
                               {"mac": manifest.Target("native_build", "builds", "configs/alpha.toml", True)},
                               title.path)
    else:
        rpx.write_bytes(OTHER)
    assert key() != before


def test_unknown_version_is_refused_then_marked(world):
    rpx = world.rpx(data=OTHER)
    assert world.build("alpha", rpx) == 5
    assert world.builds() == []
    assert world.build("alpha", rpx, "--allow-unknown") == 0
    assert world.events[-1]["known"] is False and world.result("alpha")["known"] is False
    assert "--config" not in world.builds()[0]


def test_missing_update_is_named(world):
    assert world.build("beta", world.rpx()) == 5
    assert "--update" in world.events[-1]["message"]
    update = world.rpx("update", UPDATE)
    assert world.build("beta", world.rpx(), "--update", update.parent.parent) == 0
    assert world.builds()[0][1] == "--update"


def test_title_from_the_dump(world):
    assert world.nu("build", "--target", "mac", "--game", world.rpx(), "--floor-gb", "0") == 0
    assert world.app("alpha").is_dir()
    assert world.nu("build", "--target", "mac", "--game", world.rpx("o", OTHER)) == 2


def test_wii_disc(world):
    assert world.build("gamma", world.disc()) == 0
    assert "--sideways" in world.builds()[0]
    assert world.build("gamma", world.disc(b"OTHER1", "o.rvz")) == 5
    assert world.build("alpha", world.disc()) == 4


def test_wii_folder_with_another_executable_is_not_known():
    title = manifest.load_all()["kirby-epic-yarn"]
    found = game.Game(None, platform="wii", disc_id="RK5E01", revision=0, dol_sha256=digest(b"mod"))
    assert game.match_known(title, found) is False


def test_archive_is_checked_after_the_build(world, monkeypatch):
    wua = world.dumps / "game.wua"
    world.dumps.mkdir()
    wua.write_bytes(bytes(0x80))
    monkeypatch.setenv("FAKE_WUA_DIGEST", "0" * 64)
    assert world.build("alpha", wua) == 5
    assert world.result("alpha")["code"] == 5 and world.result("alpha")["artefacts"] == []


def test_not_a_supported_form(world):
    path = world.dumps / "game.zip"
    world.dumps.mkdir()
    path.write_bytes(b"synthetic")
    assert world.build("alpha", path) == 4
    assert world.build("alpha", world.dumps / "none.rpx") == 4


def test_failed_step_code_and_record(world, monkeypatch):
    monkeypatch.setenv("FAKE_FAIL", "1")
    assert world.build("alpha", world.rpx()) == 15
    assert ("package", "failed", "miss") in steps(world)
    assert world.result("alpha")["code"] == 15
    log = world.home / "titles/alpha/mac/steps/package.log"
    assert "[2/2] two" in log.read_text()
    assert world.build("alpha", world.rpx()) == 15
    assert log.with_suffix(".prev.log").is_file()


def test_missing_tool(world, monkeypatch):
    (world.tools / "ninja").unlink()
    monkeypatch.setenv("PATH", f"{world.tools}:/usr/bin:/bin")
    assert world.build("alpha", world.rpx()) == 3
    assert "ninja" in world.events[-1]["message"]


def test_disk_floor(world):
    assert world.nu("build", "alpha", "--target", "mac", "--game", world.rpx(), "--floor-gb", "1e9") == 7
    assert world.builds() == []


def test_one_build_at_a_time(world):
    world.home.mkdir()
    with (world.home / "build.lock").open("a+") as fp:
        fcntl.flock(fp, fcntl.LOCK_EX)
        fp.write('{"owner": "someone"}')
        fp.flush()
        assert world.build("alpha", world.rpx()) == 6
        assert "someone" in world.events[-1]["message"]
        assert world.nu("clean", "alpha") == 6
    assert world.builds() == []


def test_the_lock_names_its_owner(tmp_path):
    with runner.build_lock(tmp_path, "why"):
        held = json.loads((tmp_path / "build.lock").read_text())
    assert held["reason"] == "why" and held["pid"] == os.getpid() and held["time"] and held["owner"]


def test_stop_kills_the_group(tmp_path):
    marker = tmp_path / "pid"
    timer = threading.Timer(1, os.kill, (os.getpid(), signal.SIGTERM))
    timer.start()
    with pytest.raises(NuError) as info:
        runner.run_logged(["sh", "-c", f"sleep 60 & echo $! > {marker}; wait"], tmp_path, tmp_path / "l.log")
    assert info.value.code == 130
    with pytest.raises(ProcessLookupError):
        for _ in range(100):
            os.kill(int(marker.read_text()), 0)
            threading.Event().wait(0.05)


def test_dry_run_and_plan_write_nothing(world):
    rpx = world.rpx()
    assert world.nu("build", "alpha", "--target", "mac", "--game", rpx, "--dry-run") == 0
    assert "tools/native_build.py" in world.out and "--config configs/alpha.toml" in world.out
    assert world.nu("plan", "alpha", "--target", "mac", "--game", rpx, "--json") == 0
    assert [s["id"] for s in json.loads(world.out)["steps"]] == list(plan.ORDER)
    assert world.build("alpha", rpx, "--dry-run") == 0
    assert world.builds() == [] and not world.home.exists()


def test_switch_is_not_in_this_phase(world):
    assert world.nu("build", "alpha", "--target", "switch", "--game", world.rpx()) == 2
    assert world.nu("build", "alpha", "--events") == 2
    assert json.loads(world.out)["code"] == 2


def test_titles_and_inspect(world):
    assert world.nu("titles", "--json") == 0
    assert [t["name"] for t in json.loads(world.out)] == ["alpha", "beta", "gamma"]
    assert world.nu("inspect", "--game", world.rpx(), "--json") == 0
    assert json.loads(world.out)["titles"] == ["alpha"]


def test_status(world):
    assert world.nu("status", "alpha") == 0 and "not built" in world.out
    assert world.build("alpha", world.rpx()) == 0
    assert world.nu("status", "alpha", "--json") == 0
    row = json.loads(world.out)["targets"]["mac"]
    assert row["artefacts"][0]["state"] == "ok" and row["would_redo"] == []
    (world.repo / "configs/alpha.toml").write_text((world.repo / "configs/alpha.toml").read_text() + "#\n")
    git(world.repo, "commit", "-qam", "row")
    assert world.nu("status", "alpha", "--json") == 0
    assert "package" in json.loads(world.out)["targets"]["mac"]["would_redo"]


def test_clean_lists_first_and_keeps_what_others_use(world):
    rpx = world.rpx()
    assert world.build("alpha", rpx) == 0
    update = world.rpx("update", UPDATE)
    assert world.build("beta", world.rpx(), "--update", update.parent.parent) == 0
    tree = world.result("alpha")["tree"]
    assert world.nu("clean", "alpha", "--dry-run") == 0
    assert "would remove" in world.out and world.app("alpha").is_dir()
    assert world.nu("clean", "alpha") == 0
    assert not (world.home / "titles/alpha").exists()
    assert (world.home / "work/src" / tree).is_dir()
    assert world.nu("clean", "beta") == 0
    assert not (world.home / "work/src" / tree).exists()
    assert rpx.is_file() and (world.home / "settings.json").is_file()


def test_clean_does_not_follow_a_link_out(world):
    outside = world.base / "outside"
    outside.mkdir()
    (world.home / "titles").mkdir(parents=True)
    (world.home / "titles/alpha").symlink_to(outside)
    assert world.nu("clean", "alpha") == 2
    assert outside.is_dir()


def test_dirty_tree_is_said(world):
    (world.repo / "configs/alpha.toml").write_text((world.repo / "configs/alpha.toml").read_text() + "#\n")
    assert world.build("alpha", world.rpx()) == 0
    assert any(e["ev"] == "note" for e in world.events)


def run(world):
    code = world.nu("run", "alpha", "--target", "mac", "--events")
    world.events = [json.loads(line) for line in world.out.splitlines()]
    for event in world.events:
        events.validate(event)
    return code


def test_run_prints_the_launch_command_and_starts_nothing(world):
    assert run(world) == 8
    assert world.build("alpha", world.rpx()) == 0
    launch = world.app("alpha") / "Contents/MacOS/Launch"
    marker = world.base / "launched"
    launch.write_text(f"#!/bin/sh\ntouch {marker}\n")
    assert run(world) == 8  # changed since the build
    assert world.build("alpha", world.rpx()) == 0
    assert run(world) == 0
    assert world.events[-1]["next"] == str(world.app("alpha") / "Contents/MacOS/Launch")
    assert not marker.exists() and not any(e["ev"].startswith("run.") for e in world.events)


def test_run_after_a_failed_build(world, monkeypatch):
    monkeypatch.setenv("FAKE_FAIL", "1")
    assert world.build("alpha", world.rpx()) == 15
    assert run(world) == 8


def test_run_refuses_an_app_recorded_outside_nu_home(world):
    assert world.build("alpha", world.rpx()) == 0
    record = world.home / "titles/alpha/mac/result.json"
    data = json.loads(record.read_text())
    data["artefacts"][0]["path"] = str(world.base / "elsewhere.app")
    record.write_text(json.dumps(data))
    assert run(world) == 6


@pytest.mark.parametrize("command", ["plan", "build"])
@pytest.mark.parametrize("target", ["switch", "both"])
def test_a_disabled_target_is_not_offered_and_says_why(world, command, target):
    toml = manifest.TITLES_DIR / "gamma.toml"
    toml.write_text(toml.read_text() + '[target.switch]\ndisabled = "pending its hardware gate"\n')
    assert world.nu("titles", "--json") == 0
    assert [list(t["targets"]) for t in json.loads(world.out) if t["name"] == "gamma"] == [["mac"]]
    assert world.nu(command, "gamma", "--target", target, "--game", world.disc()) == 2
    assert "pending its hardware gate" in world.err
    assert world.calls() == []


def test_modified_disc_image_is_caught_after_the_build(world, monkeypatch):
    monkeypatch.setenv("FAKE_DOL", "0" * 64)
    assert world.build("gamma", world.disc()) == 5
    assert world.result("gamma")["artefacts"] == []
    assert world.build("gamma", world.disc(), "--step", "package") == 5
    assert world.build("gamma", world.disc(), "--allow-unknown") == 0
    assert world.result("gamma")["known"] is False


@pytest.mark.parametrize("step", ["source", "package"])
def test_a_partial_run_keeps_the_last_record(world, step):
    rpx = world.rpx()
    assert world.build("alpha", rpx) == 0
    before = world.result("alpha")
    assert world.build("alpha", rpx, "--step", step) == 0
    assert world.result("alpha")["artefacts"] == before["artefacts"]


def test_verify_alone_needs_the_app_of_these_inputs(world):
    assert world.build("alpha", world.rpx(data=OTHER), "--allow-unknown") == 0
    assert world.build("alpha", world.rpx(), "--step", "verify") == 2
    assert world.result("alpha")["known"] is False


def test_making_the_sources_again_keeps_build(world):
    rpx = world.rpx()
    assert world.build("alpha", rpx) == 0
    staged = world.home / "work/src" / world.result("alpha")["tree"] / "build/dual/updates/x"
    staged.parent.mkdir(parents=True)
    staged.write_text("staged game")
    assert world.build("alpha", rpx, "--from", "source") == 0
    assert staged.read_text() == "staged game"


def test_a_missing_staged_input_rebuilds(world):
    rpx = world.rpx()
    assert world.build("alpha", rpx) == 0
    record = world.app("alpha") / "Contents/Resources/input.txt"
    record.parent.mkdir()
    record.write_text(str(world.base / "gone.rpx"))
    state = world.home / "titles/alpha/mac/steps/package.json"
    data = json.loads(state.read_text())
    data["sha256"] = runner.tree_digest(world.app("alpha"))
    state.write_text(json.dumps(data))
    assert world.build("alpha", rpx) == 0
    assert len(world.builds()) == 2


def test_content_under_an_update_is_in_the_key(world):
    update = world.rpx("update", UPDATE)
    asset = world.rpx().parent.parent / "content/a.bin"
    asset.parent.mkdir()
    asset.write_bytes(b"one")
    assert world.build("beta", world.rpx(), "--update", update.parent.parent) == 0
    asset.write_bytes(b"three")
    assert world.build("beta", world.rpx(), "--update", update.parent.parent) == 0
    assert len(world.builds()) == 2


def test_status_after_failed_verify_and_with_out(world):
    rpx = world.rpx()
    assert world.build("alpha", rpx, "--out", world.home / "apps") == 0
    assert world.nu("status", "alpha", "--json") == 0
    assert json.loads(world.out)["targets"]["mac"]["would_redo"] == []
    (world.home / "titles/alpha/mac/steps/verify.json").unlink()
    assert world.nu("status", "alpha", "--json") == 0
    assert json.loads(world.out)["targets"]["mac"]["would_redo"] == ["verify"]


def test_clean_leaves_folders_nu_did_not_make(world):
    mine = world.home / "work/src/my-project"
    mine.mkdir(parents=True)
    other = world.home / "work/src" / ("a" * 40)
    other.mkdir()
    assert world.build("alpha", world.rpx()) == 0
    assert world.nu("clean", "alpha") == 0
    assert mine.is_dir() and other.is_dir()


def test_unknown_archive_gets_no_title_config(world, monkeypatch):
    world.dumps.mkdir()
    (world.dumps / "game.wua").write_bytes(bytes(0x80))
    monkeypatch.setenv("FAKE_WUA_DIGEST", "0" * 64)
    assert world.build("alpha", world.dumps / "game.wua", "--allow-unknown") == 0
    assert "--config" not in world.builds()[0]


@pytest.mark.parametrize("error, code", [(KeyboardInterrupt, 130), (PermissionError("no"), 1)])
def test_errors_outside_a_step_still_report(world, monkeypatch, error, code):
    def boom(*args):
        raise error
    monkeypatch.setattr(game, "inspect", boom)
    assert world.build("alpha", world.rpx()) == code
    assert world.events[-1]["code"] == code


def test_run_players_3_adds_the_titles_words_and_is_off_by_default(world):
    assert world.build("alpha", world.rpx()) == 0
    launch = str(world.app("alpha") / "Contents/MacOS/Launch")
    assert run(world) == 0 and world.events[-1]["next"] == launch  # default: no 3-player words
    assert world.nu("run", "alpha", "--target", "mac", "--players", "3", "--events") == 2  # alpha has no mod
    titles = manifest.TITLES_DIR / "alpha.toml"
    titles.write_text(titles.read_text() + 'players3 = { NWIIU_SHADOW_PLAYERS = "1", NWIIU_PLAYERS = "3" }\n')
    assert run(world) == 0 and world.events[-1]["next"] == launch
    world.nu("run", "alpha", "--target", "mac", "--players", "3", "--events")
    last = [json.loads(line) for line in world.out.splitlines()][-1]
    assert last["next"] == f"env NWIIU_PLAYERS=3 NWIIU_SHADOW_PLAYERS=1 {launch}"


def test_players3_words_are_checked(tmp_path):
    bad = tmp_path / "bad.toml"
    text = (manifest.TITLES_DIR / "yoshi.toml").read_text().replace('name     = "yoshi"', 'name     = "bad"')
    bad.write_text(text.replace('NWIIU_PLAYERS = "3"', 'NWIIU_PLAYERS = 3'))
    with pytest.raises(manifest.ManifestError, match="players3"):
        manifest.parse(bad)

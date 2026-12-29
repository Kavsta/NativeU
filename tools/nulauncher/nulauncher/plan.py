# SPDX-License-Identifier: MPL-2.0
"""The plan: ordered steps, their exact commands, inputs and keys. Making one runs no build."""
import dataclasses
import hashlib
from pathlib import Path
import shutil
import sys

from . import game as games, source
from .errors import USAGE, NuError
from .runner import read_json, sha256_file, sha256_json

# native_build.py's one command covers these design steps; it cannot be resumed between them.
PACKAGE_COVERS = ["recompile", "runtime", "packs", "package"]
ORDER = ("inspect", "source", "package", "verify")


@dataclasses.dataclass
class Plan:
    title: object
    target: str
    game: games.Game
    known: bool | None
    tree: str
    commit: str | None
    dirty: bool
    app: Path
    steps: list

    def step(self, step_id):
        return next(s for s in self.steps if s["id"] == step_id)

    def as_dict(self):
        return {"title": self.title.name, "target": self.target, "known": self.known,
                "tree": self.tree, "commit": self.commit, "dirty": self.dirty,
                "app": str(self.app), "steps": self.steps}


def title_home(home, title, target):
    return home / "titles" / title.name / target


def words(repo, tree, spec):
    """The default words in effect, by reference: the config file that holds the rows, and the flags."""
    config = source.blob(repo, tree, spec.config) if spec.config else None
    return {"config": spec.config,
            "config_sha256": None if config is None else hashlib.sha256(config).hexdigest(),
            "pass_config": spec.pass_config, "flags": list(spec.flags)}


def step_key(previous, step_id, **parts):
    return sha256_json({"previous": previous, "step": step_id, **parts})


def package_argv(src, spec, game, app, known, jobs=None):
    """The command today's docs give for this title, run from the work copy."""
    argv = [sys.executable, str(src / "tools/native_build.py"), str(game.path)]
    for update in game.updates:
        argv += ["--update", str(update)]
    # A title config carries address hooks of one executable: never hand it to an unknown one.
    if spec.pass_config and known is True:
        argv += ["--config", spec.config]
    argv += list(spec.flags)
    argv += ["--app", str(app)]
    if jobs:
        argv += ["--jobs", str(jobs)]
    return argv


def make(title, target, game, known, repo, home, out=None, jobs=None):
    spec = title.targets.get(target)
    if spec is None:
        raise NuError(USAGE, f"{title.name} has no {target} target yet")
    tree, commit, dirty = source.identity(repo)
    src = source.source_dir(home, tree)
    base = title_home(home, title, target)
    app = (out or base / "steps/package") / f"{title.name}.app"
    hashes = games.input_hashes(game)
    used = words(repo, tree, spec)
    manifest = sha256_file(title.path)

    inspect_key = step_key(None, "inspect", inputs=hashes, tree=tree, manifest=manifest)
    source_key = step_key(inspect_key, "source", tree=tree)
    package_key = step_key(source_key, "package", words=used, known=known, app=str(app),
                           python=sys.version_info[:2])
    verify_key = step_key(package_key, "verify")
    steps = [
        {"id": "inspect", "key": inspect_key, "cwd": str(src), "inputs": hashes, "outputs": [],
         "argv": games.inspect_argv(src, game.path, game.updates)},
        {"id": "source", "key": source_key, "cwd": str(repo), "inputs": {"tree": tree},
         "outputs": [str(src)], "argv": ["git", "-C", str(repo), "archive", "--format=tar", tree]},
        {"id": "package", "key": package_key, "cwd": str(src), "inputs": hashes, "words": used,
         "outputs": [str(app)], "covers": PACKAGE_COVERS, "needs": ["brew", "cmake", "ninja"],
         "argv": package_argv(src, spec, game, app, known, jobs)},
        {"id": "verify", "key": verify_key, "cwd": str(src), "inputs": {}, "outputs": [],
         "argv": ["codesign", "--verify", "--deep", "--strict", str(app)]},
    ]
    record = title_home(home, title, target) / "result.json"
    previous = read_json(record) or {}
    for step in steps:
        step["estimate_s"] = previous.get("secs", {}).get(step["id"])
    return Plan(title, target, game, known, tree, commit, dirty, app, steps)


def missing_tools(needs, which=shutil.which):
    return [tool for tool in needs if not which(tool)]

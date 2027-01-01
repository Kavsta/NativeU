# SPDX-License-Identifier: MPL-2.0
"""Title manifests (titles/<name>.toml): numbers and names only.

A manifest is an index into the files that own the facts (configs/*.toml, builds.py);
tests compare them, so it never becomes a second copy that drifts.
"""
import ast
import dataclasses
from pathlib import Path
import re
import tomllib

TITLES_DIR = Path(__file__).resolve().parents[1] / "titles"

TOP = {"schema", "name", "platform", "known", "target"}
KNOWN = {"wiiu": {"label", "title_id", "product", "file", "sha256", "version", "needs"},
         "wii": {"label", "disc_id", "revision", "dol_sha256"}}
TARGET = {"via", "config", "pass_config", "flags", "level", "players3"}
# players3: the words that turn a title's 3-player mod on (off unless the player asks: nu run --players 3).
PLAYERS3_WORD = re.compile(r"[A-Z][A-Z0-9_]*")
LEVELS = ("builds", "boots", "ingame", "playable")


class ManifestError(ValueError):
    pass


@dataclasses.dataclass(frozen=True)
class Target:
    via: str
    level: str
    config: str | None = None
    pass_config: bool = False
    flags: tuple = ()
    players3: tuple = ()   # (KEY, VALUE) pairs; empty = the title has no 3-player mod


@dataclasses.dataclass(frozen=True)
class Title:
    name: str
    platform: str
    known: tuple
    targets: dict
    path: Path
    hidden: dict = dataclasses.field(default_factory=dict)   # target -> why it is not offered

    def needs_update(self):
        return any("update" in k.get("needs", ()) for k in self.known)


def _require(condition, path, message):
    if not condition:
        raise ManifestError(f"{path.name}: {message}")


def parse(path):
    data = tomllib.loads(path.read_text())
    _require(set(data) <= TOP, path, f"unknown keys {sorted(set(data) - TOP)}")
    _require(data.get("schema") == 1, path, "schema must be 1")
    name, platform = data.get("name"), data.get("platform")
    _require(name == path.stem and re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", name),
             path, "name must be the file name, lower case with hyphens")
    _require(platform in KNOWN, path, "platform must be wii or wiiu")
    known = data.get("known", [])
    _require(known, path, "at least one [[known]] version")
    for entry in known:
        _require(set(entry) <= KNOWN[platform], path, f"unknown [[known]] keys {sorted(entry)}")
        if platform == "wiiu":
            _require(re.fullmatch(r"[0-9a-f]{64}", entry.get("sha256", "")), path, "sha256")
            _require(re.fullmatch(r"[0-9A-F]{16}", entry.get("title_id", "")), path, "title_id")
        else:
            _require(re.fullmatch(r"[A-Z0-9]{6}", entry.get("disc_id", "")), path, "disc_id")
            _require(isinstance(entry.get("revision"), int), path, "revision")
            _require(re.fullmatch(r"[0-9a-f]{64}", entry.get("dol_sha256", "")), path, "dol_sha256")
    targets, hidden = {}, {}
    for target_name, table in data.get("target", {}).items():
        if target_name == "switch" and set(table) == {"disabled"}:
            _require(isinstance(table["disabled"], str) and table["disabled"], path, "disabled needs a reason")
            hidden[target_name] = table["disabled"]
            continue
        _require(target_name == "mac", path, f"target {target_name} is not supported yet")
        _require(set(table) <= TARGET, path, f"unknown target keys {sorted(set(table) - TARGET)}")
        _require(table.get("via") == "native_build", path, "via must be native_build")
        _require(table.get("level") in LEVELS, path, f"level must be one of {LEVELS}")
        _require(not table.get("pass_config") or table.get("config"), path, "pass_config needs config")
        players3 = table.get("players3", {})
        _require(isinstance(players3, dict) and all(PLAYERS3_WORD.fullmatch(k) and isinstance(v, str)
                                                    for k, v in players3.items()),
                 path, "players3 is a table of WORD = \"value\" strings")
        targets[target_name] = Target(table["via"], table["level"], table.get("config"),
                                      table.get("pass_config", False), tuple(table.get("flags", ())),
                                      tuple(sorted(players3.items())))
    _require(targets, path, "no target")
    return Title(name, platform, tuple(known), targets, path, hidden)


def load_all(folder=None):
    return {title.name: title for title in map(parse, sorted(Path(folder or TITLES_DIR).glob("*.toml")))}


def builds_titles(builds_py):
    """The literal TITLES table of a builds.py, without running it; {} if it has none."""
    tree = ast.parse(Path(builds_py).read_text())
    for node in tree.body:
        if (isinstance(node, ast.Assign) and any(
                isinstance(t, ast.Name) and t.id == "TITLES" for t in node.targets)):
            return ast.literal_eval(node.value)
    return {}


def disagreements(title, repo):
    """Where a manifest differs from the repository files it points at."""
    problems = []
    target = title.targets.get("mac")
    if target and target.config:
        config = Path(repo) / target.config
        if not config.is_file():
            return [f"{title.name}: {target.config} is missing"]
        pinned = tomllib.loads(config.read_text()).get("target", {})
        entry = title.known[0]
        for mine, theirs in (("sha256", "sha256"), ("title_id", "title_id"), ("product", "product_code")):
            if theirs in pinned and str(pinned[theirs]).lower() != str(entry.get(mine, "")).lower():
                problems.append(f"{title.name}: {mine} differs from {target.config}")
        for required in ("sha256", "title_id"):
            if required not in pinned:
                problems.append(f"{title.name}: {target.config} has no {required}")
    builds = Path(repo) / "backends/switch-swhd/tools/recomp/builds.py"
    if title.platform == "wiiu" and builds.is_file():
        for row in builds_titles(builds).values():
            if not row:
                continue
            for entry in title.known:
                if (row["title_id"].lower() == entry["title_id"].lower()
                        and row["rpx_sha256"].lower() != entry["sha256"]):
                    problems.append(f"{title.name}: sha256 differs from builds.py")
    return problems

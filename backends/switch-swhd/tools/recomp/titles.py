#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""The title profiles titles/<t>/title.toml: one reader for CMake, the recompiler (builds.py) and tools/swhdbase/build.sh.

    titles.py list                 the titles, one a line
    titles.py cmake <title> <out>  write <out> (title.cmake; rewritten only when it changes)
    titles.py shell <title>        print T_KEY=... assignments for a shell's eval

Strict: a missing or unknown key, a wrong type or a value that could break out of the quoting of CMake or the shell is
an error (exit 1), never a default. Needs Python 3.11 (tomllib)."""
import os
import re
import shlex
import sys

try:
    import tomllib
except ImportError:  # an older Python can still recompile Blacklist: builds.py reports it when a title is asked for
    tomllib = None

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TITLES_DIR = os.path.join(ROOT, "titles")

FEATURES = ("codecs", "nativelib", "frame_mode", "thread_probes", "audio_meter", "lab_recorder")
# table -> {key: (kind, required)}; "" is the top level
SCHEMA = {
    "": {"name": ("id", True), "recomp_name": ("word", True), "title_id": ("title_id", True), "rpx": ("file", True),
         "rpx_sha256": ("sha256", True), "nacp_name": ("str", True), "game_dir": ("sdmc", True), "home": ("sdmc", True),
         "words": ("id", True)},
    "features": {k: ("bool", True) for k in FEATURES},
    "switch": {"link_wrap": ("symbols", False)},
    "build": {"dir": ("rel", True), "package_prefix": ("id", True), "remote_home": ("sdmc", True),
              "strict_mul": ("strict", True), "gen": ("dirname", True), "gen_hooks": ("hooks", False),
              "cmake": ("defines", True), "pgo_cmake": ("defines", False), "zstd": ("bool", False),
              "so_aot": ("bool", True)},
}
REQUIRED_TABLES = ("features", "build")
_SAFE = r"[A-Za-z0-9 ._:/()+=,'-]+"  # no quote-breaking character: " \ $ ; ` newline
_RULES = {"id": r"[a-z][a-z0-9_]*", "word": r"[A-Z0-9_]+", "title_id": r"[0-9A-F]{16}", "sha256": r"[0-9a-f]{64}",
          "file": r"[A-Za-z0-9_.-]+", "dirname": r"[a-z0-9][a-z0-9_-]*", "strict": r"off|ps|vs|all"}
_LISTS = {"symbols": r"[A-Za-z_][A-Za-z0-9_]*", "defines": r"-D[A-Z][A-Z0-9_]*=[A-Za-z0-9_./+-]*",
          "hooks": r"tools/[A-Za-z0-9_/-]+\.py:code_[0-9]{3}\.c"}


class TitleError(ValueError):
    pass


def _check(where, kind, v):
    if kind == "bool":
        if not isinstance(v, bool):
            raise TitleError("%s: true or false" % where)
    elif kind in _LISTS:
        if not isinstance(v, list) or not all(isinstance(x, str) and re.fullmatch(_LISTS[kind], x) for x in v):
            raise TitleError("%s: a list of %s" % (where, kind))
    elif not isinstance(v, str):
        raise TitleError("%s: a string" % where)
    elif kind in _RULES:
        if not re.fullmatch(_RULES[kind], v):
            raise TitleError("%s: %r is not a %s" % (where, v, kind))
    elif not re.fullmatch(_SAFE, v):
        raise TitleError("%s: %r is empty or has a character that is not allowed" % (where, v))
    elif kind == "sdmc" and not v.startswith("sdmc:/"):
        raise TitleError("%s: must start with sdmc:/" % where)
    elif kind == "rel" and (v.startswith("/") or ".." in v.split("/") or not re.fullmatch(r"[A-Za-z0-9_./+-]+", v)):
        raise TitleError("%s: a path relative to the build host's home" % where)


def load(title, titles_dir=None):
    """The checked profile of `title`: {key: value} with the tables as sub-dicts (optional keys present, empty)."""
    d = titles_dir or TITLES_DIR
    if not re.fullmatch(_RULES["id"], title):
        raise TitleError("bad title name %r" % title)
    path = os.path.join(d, title, "title.toml")
    if tomllib is None:
        raise TitleError("%s: reading it needs Python 3.11 or newer (tomllib)" % path)
    try:
        with open(path, "rb") as f:
            raw = tomllib.load(f)
    except OSError:
        raise TitleError("no such title: %s (known: %s)" % (title, ", ".join(names(d)) or "none"))
    except (tomllib.TOMLDecodeError, UnicodeDecodeError) as e:
        raise TitleError("%s: %s" % (path, e))
    top = {k: v for k, v in raw.items() if not isinstance(v, dict)}
    tables = {k: v for k, v in raw.items() if isinstance(v, dict)}
    unknown = sorted(set(tables) - set(SCHEMA))
    if unknown:
        raise TitleError("%s: unknown table [%s]" % (path, unknown[0]))
    for t in REQUIRED_TABLES:
        if t not in tables:
            raise TitleError("%s: table [%s] is missing" % (path, t))
    out = {}
    for t, keys in SCHEMA.items():
        got = top if not t else tables.get(t, {})
        label = "%s%s" % (path, " [%s]" % t if t else "")
        for k in got:
            if k not in keys:
                raise TitleError("%s: unknown key %s" % (label, k))
        vals = {}
        for k, (kind, required) in keys.items():
            if k in got:
                _check("%s %s" % (label, k), kind, got[k])
                vals[k] = got[k]
            elif required:
                raise TitleError("%s: key %s is missing" % (label, k))
            else:
                vals[k] = [] if kind in _LISTS else False if kind == "bool" else ""
        if t:
            out[t] = vals
        else:
            out.update(vals)
    if out["name"] != title:
        raise TitleError("%s: name = %r, but the folder is %r" % (path, out["name"], title))
    for h in out["build"]["gen_hooks"]:
        if not os.path.isfile(os.path.join(d, "..", h.split(":")[0])):
            raise TitleError("%s: gen_hooks script %s is not in the tree" % (path, h.split(":")[0]))
    return out


def names(titles_dir=None):
    d = titles_dir or TITLES_DIR
    if not os.path.isdir(d):
        return []
    return sorted(n for n in os.listdir(d) if os.path.isfile(os.path.join(d, n, "title.toml")))


def cmake_text(t):
    f = t["features"]
    defines = ["YEXP_TITLE_%s=1" % t["name"].upper(), "YEXP_WORDS_TITLE=%s" % t["words"]]
    defines += ["YEXP_TITLE_%s=1" % k.upper() for k in ("frame_mode", "thread_probes", "audio_meter", "lab_recorder")
                if f[k]]
    lines = ["# generated by tools/recomp/titles.py from titles/%s/title.toml; do not edit" % t["name"],
             'set(YEXP_RPX "%s")' % t["rpx"],
             'set(YEXP_DEFAULT_GAME_DIR "%s")' % t["game_dir"],
             'set(YEXP_DEFAULT_HOME "%s")' % t["home"],
             'set(YEXP_NACP_NAME "%s")' % t["nacp_name"],
             "set(YEXP_TITLE_CODECS %s)" % ("ON" if f["codecs"] else "OFF"),
             'set(YEXP_TITLE_LINK_WRAP "%s")' % ";".join(t["switch"]["link_wrap"]),
             'set(YEXP_TITLE_DEFINES "%s")' % ";".join(defines)]
    return "\n".join(lines) + "\n"


def shell_text(t):
    b = t["build"]
    items = [("T_NAME", t["name"]), ("T_DIR", b["dir"]), ("T_PREFIX", b["package_prefix"]), ("T_HOME", t["home"]),
             ("T_REMOTE_HOME", b["remote_home"]), ("T_STRICT_MUL", b["strict_mul"]), ("T_GEN", b["gen"]),
             ("T_GEN_HOOKS", " ".join(b["gen_hooks"])), ("T_CMAKE", " ".join(b["cmake"])),
             ("T_PGO_CMAKE", " ".join(b["pgo_cmake"])), ("T_ZSTD", "1" if b["zstd"] else ""),
             ("T_CODECS", "1" if t["features"]["codecs"] else ""), ("T_SO_AOT", "1" if b["so_aot"] else ""),
             ("T_NATIVELIB", "1" if t["features"]["nativelib"] else ""),
             ("T_RPX", t["rpx"]), ("T_RPX_SHA256", t["rpx_sha256"])]
    return "".join("%s=%s\n" % (k, shlex.quote(v)) for k, v in items)


def main(argv):
    try:
        if argv == ["list"]:
            print("\n".join(names()))
        elif len(argv) == 3 and argv[0] == "cmake":
            text = cmake_text(load(argv[1]))
            try:
                with open(argv[2]) as f:
                    old = f.read()
            except OSError:
                old = None
            if text != old:
                with open(argv[2], "w") as f:
                    f.write(text)
        elif len(argv) == 2 and argv[0] == "shell":
            sys.stdout.write(shell_text(load(argv[1])))
        else:
            print(__doc__.strip(), file=sys.stderr)
            return 2
    except TitleError as e:
        print("titles.py: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

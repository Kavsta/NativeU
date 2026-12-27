#!/usr/bin/env python3
"""Prepare portable Wii U pipeline metadata from a private test journal.

Use the game's usual graphics environment for both commands. Example:
  python3 tools/wiiu_shader_recipe.py create --title-root GAME --cache PRIVATE \
      --tools BUILD/nWiiURuntime --out RECIPE
  python3 tools/wiiu_shader_recipe.py verify --title-root GAME --recipe RECIPE
Then launch with NWIIU_SHADER_LIST=1, keep NWIIU_TITLE_CONFIG set to the title
profile, and set NWIIU_SHADER_RECIPE=/absolute/RECIPE/profile.toml. The recipe
config controls shader-list resolution and scanning; the title config continues
to provide NWIIU_PROFILE settings. The first launch scans the player's game and
compiles the stages locally.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import tomllib


# These gates affect which harvested inputs identify a stage or filter a pipeline.
# The runtime independently stamps and validates its local compiled products.
GATES = ("PROFILE", "RASTER_STATE", "RT_FORMATS", "CUBE", "TEX_ARRAY",
         "SHADER_MASK", "SPI_MAP", "TEX_SAMPLE_C", "POS_INVARIANT",
         "DOT_MODIFIERS", "MUL_NONIEEE", "MUL_NONIEEE_OPS", "FETCH4",
         "EXEC_STACK_FIT", "RT_COMP_MAP", "LATTE_TRIG_TURNS", "TEX_OFFSETS")
FILES = ("profile.toml", "recipe.nwpl", "recipe.nwsg")
BUILTIN_PROFILES = {"color-splash", "color-splash-fast", "nativeu-fast", "nativeu-threaded"}
# Stage-key gate projection for built-in profiles when a title TOML profile
# inherits one. Keep unrelated profile settings out of the recipe identity.
BUILTIN_PROFILE_GATES = {
    "color-splash": {
        "RASTER_STATE": "1", "RT_FORMATS": "1", "CUBE": "1",
        "SHADER_MASK": "1", "SPI_MAP": "1", "POS_INVARIANT": "2",
        "MUL_NONIEEE": "1", "FETCH4": "1", "LATTE_TRIG_TURNS": "1",
    },
    "color-splash-fast": {
        "RASTER_STATE": "1", "RT_FORMATS": "1", "CUBE": "1",
        "SHADER_MASK": "1", "SPI_MAP": "1", "POS_INVARIANT": "2",
        "MUL_NONIEEE": "1", "FETCH4": "1", "LATTE_TRIG_TURNS": "1",
    },
    # Shared speed sets (env_profile.h): speed rows only, no stage-key gate.
    "nativeu-fast": {},
    "nativeu-threaded": {},
}


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def _title_profile_gates(environ):
    """Return selected TOML profile gate rows, including base rows."""
    name = environ.get("NWIIU_PROFILE")
    config_path = environ.get("NWIIU_TITLE_CONFIG")
    # Runtime built-ins ignore NWIIU_TITLE_CONFIG. Preserve their earlier
    # identity behavior when they are selected directly.
    if not name or not config_path or name in BUILTIN_PROFILES:
        return {}
    try:
        config = tomllib.loads(Path(config_path).read_text(encoding="utf-8"))
    except (OSError, tomllib.TOMLDecodeError):
        return {}
    profiles = config.get("env_profile", {})
    if not isinstance(profiles, dict):
        return {}

    def resolve(profile_name, depth=0, seen=frozenset()):
        if profile_name in BUILTIN_PROFILE_GATES:
            return dict(BUILTIN_PROFILE_GATES[profile_name])
        if depth > 8 or profile_name in seen:
            return None
        section = profiles.get(profile_name)
        if not isinstance(section, dict):
            return None
        values = {}
        base = section.get("base")
        if base is not None:
            if not isinstance(base, str):
                return None
            # `base = "a, b"`: bases applied in order (env_profile.h).
            for one in base.split(","):
                inherited = resolve(one.strip(), depth + 1, seen | {profile_name})
                if inherited is None:
                    return None
                values.update(inherited)
        for gate in GATES:
            if gate == "PROFILE":
                continue
            key = "NWIIU_" + gate
            if key in section:
                value = section[key]
                if not isinstance(value, str):
                    return None
                values[gate] = value
        return values

    return resolve(name) or {}


def effective_gate_values(environ=None):
    """Profile defaults plus explicit overrides for only the shader-ID gates."""
    env = os.environ if environ is None else environ
    profile_gates = _title_profile_gates(env)
    return {
        gate: env.get("NWIIU_" + gate, profile_gates.get(gate))
        for gate in GATES
    }


def scan_fingerprint(root, roots):
    """Hash the configured scanner inputs, without publishing a game's file list."""
    # Match the extensions and compression modes emitted by profile(). Do not
    # invalidate shader records for an unrelated audio or text localisation.
    profile(roots)
    files = set()
    for name in roots:
        scan = root / name
        if not scan.is_dir() or root not in scan.resolve().parents:
            raise ValueError("missing scan directory or directory outside the game")
        for path in scan.rglob("*"):
            if path.is_symlink():
                raise ValueError("linked scan input")
            if not path.is_file():
                continue
            ext = path.suffix
            base = path.with_suffix("") if ext in (".gz", ".lz") else path
            if ext in (".sarc", ".szs", ".sharcfb") or base.suffix in (".gsh", ".pack", ".ptcl"):
                files.add(path)
    h = hashlib.sha256()
    for path in sorted(files):
        h.update(os.fsencode(path.relative_to(root)) + b"\0")
        h.update(bytes.fromhex(digest(path)))
    return h.hexdigest()


def identity(root, roots):
    root = root.resolve()
    files = sorted((root / "code").glob("*.rpx"))
    if not files or not (root / "content").is_dir():
        raise ValueError("expected a Wii U title folder with code/*.rpx and content/")
    return {"rpx": {p.name: digest(p) for p in files},
            "modules": {p.name: digest(p) for p in sorted((root / "code").glob("*.rpl"))},
            "scan_sha256": scan_fingerprint(root, roots),
            "gates": effective_gate_values()}


def profile(roots):
    # Emit only scan configuration and relative metadata paths, never a harvested
    # config file, private directory, program, compiled stage or translation.
    for name in roots:
        if (not re.fullmatch(r"[a-zA-Z0-9_./ -]+", name) or Path(name).is_absolute()
                or ".." in Path(name).parts or Path(name).parts[:1] != ("content",)):
            raise ValueError("scan roots must be directories under content/")
    return ('[shader_scan]\ncontainers = ["rpx_gfd", "sarc_gfd", "sharcfb", "gfd"]\n'
            'roots = ' + json.dumps(roots) + '\n'
            'sharc_extensions = ["pack", "sarc", "szs", "sharcfb"]\n'
            # Some titles ship standalone GFD streams as gzip-wrapped .pack.gz
            # resources. Scan pack as a GFD extension as well as a SHARCFB input.
            'extensions = ["gsh", "pack", "ptcl"]\ncompression = ["none", "lz11_wrapped", "gzip"]\n'
            'key_path = "gx2_struct"\n\n[shader_list]\nlist = "recipe.nwpl"\n'
            'signatures = "recipe.nwsg"\ngates = "all"\n')


def verify(root, folder):
    if folder.name == "configs":
        raise ValueError("place the recipe in its own subdirectory, not configs itself")
    manifest = json.loads((folder / "manifest.json").read_text())
    if manifest.get("version") != 2:
        raise ValueError("recipe lacks regional input checks, recreate it from the local journal")
    if manifest.get("files") != {name: digest(folder / name) for name in FILES}:
        raise ValueError("incomplete or modified recipe")
    config = (folder / "profile.toml").read_text()
    roots = tomllib.loads(config).get("shader_scan", {}).get("roots")
    if not isinstance(roots, list) or not roots or not all(isinstance(r, str) for r in roots):
        raise ValueError("invalid recipe scan roots")
    # Older manifests omitted the texture-offset switch. They only match
    # an unset switch, never a build which enables the extra key salt.
    previous = manifest.get("identity")
    if isinstance(previous, dict) and isinstance(previous.get("gates"), dict):
        previous["gates"].setdefault("TEX_OFFSETS", None)
    if config != profile(roots) or manifest.get("identity") != identity(root, roots):
        raise ValueError("RPX revision, modules, shader assets or graphics environment differs from the recipe")
    return folder.resolve() / "profile.toml"


def create(args):
    root, folder = args.title_root.resolve(), args.out.absolute()
    if folder.exists() or folder.is_symlink() or folder.name == "configs":
        raise ValueError("choose an unused recipe directory outside the configs root")
    cache = args.cache.resolve(strict=True)
    if not any((cache / name).is_file() for name in ("pipelines.nwj", "pipelines2.nwj")):
        raise ValueError("no pipeline journal in the supplied cache")
    for base in (cache, root):
        if base in folder.resolve().parents:
            raise ValueError("keep recipe output separate from the game and cache")
    roots = args.root or ["content"]
    config = profile(roots)
    ident = identity(root, roots)
    tools = args.tools.resolve(strict=True)
    merge, scanner = tools / "nwiiu_pipeline_merge", tools / "nwiiu_shader_scan"
    folder.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder.parent) as work:
        tmp = Path(work)
        output = tmp / "recipe"
        output.mkdir()
        env = {k: v for k, v in os.environ.items() if not k.startswith("NWIIU_SCAN_DUMP")}
        env["NWIIU_SHADER_CACHE_DIR"] = str(tmp / "scratch")

        def run(*argv):
            return subprocess.run(argv, check=True, env=env, text=True, stdout=subprocess.PIPE).stdout

        cfg, pipeline, signatures = (output / name for name in FILES)
        cfg.write_text(config)
        run(merge, "merge", "--out", pipeline, "--gates", "all", cache)
        run(merge, "sigs", "--out", signatures, cache)
        result = run(scanner, "--title-root", root, "--profile", cfg, "--cache", tmp / "scratch",
                     "--threads", str(args.threads), "--signatures-file", signatures,
                     "--check-list", pipeline, "--drop-unresolved", "--check-write", "--report")
        summary = next((line for line in result.splitlines() if line.startswith("check: index")), "")
        print(summary, file=sys.stderr)
        info = dict(re.findall(r"(\w+)=(\d+)", run(merge, "info", pipeline)))
        if (not summary or int(info.get("count", 0)) == 0 or
                info["count"] != info.get("with_ids") or info["count"] != info.get("with_ps_full")):
            raise ValueError("no complete, resolvable pipeline records")
        manifest = {"version": 2, "identity": ident, "records": int(info["count"]),
                    "files": {name: digest(output / name) for name in FILES}}
        (output / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        verify(root, output)
        # Exclusive creation prevents replacing a concurrently generated recipe.
        folder.mkdir()
        for name in (*FILES, "manifest.json"):
            (output / name).rename(folder / name)
    return folder / "profile.toml"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="action", required=True)
    build = sub.add_parser("create")
    check = sub.add_parser("verify")
    for command in (build, check):
        command.add_argument("--title-root", type=Path, required=True)
    build.add_argument("--cache", required=True, type=Path)
    build.add_argument("--tools", required=True, type=Path)
    build.add_argument("--out", required=True, type=Path)
    build.add_argument("--root", action="append", help="repeatable content/ subdirectory")
    build.add_argument("--threads", type=int, default=2, choices=range(1, 17))
    check.add_argument("--recipe", type=Path, required=True)
    args = ap.parse_args()
    try:
        print(create(args) if args.action == "create" else verify(args.title_root, args.recipe))
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        ap.exit(1, f"Shader recipe failed: {e}\n")


if __name__ == "__main__":
    main()

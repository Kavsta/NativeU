#!/usr/bin/env python3
"""Build Wii and Wii U games locally on macOS (Python 3.11+)."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import tomllib
import xml.etree.ElementTree as ET
from contextlib import contextmanager
from dataclasses import asdict, replace

if __package__:
    from . import native_archive, native_icon, window_title, wiiu_region as regions
else:
    import native_archive, native_icon, window_title, wiiu_region as regions

ROOT = Path(__file__).resolve().parents[1]
WII = ROOT / "backends/wii"
BUILD = ROOT / "build/dual"
WWHD = ROOT / "configs/wwhd-eu-v0.toml"
MP10 = ROOT / "configs/mario-party-10-us.toml"
COLOR_SPLASH = ROOT / "configs/color-splash.toml"
TPHD_EU = ROOT / "configs/tphd-eu-v81.toml"
TPHD_US = ROOT / "configs/tphd-us-v81.toml"
WII_MAGIC = bytes.fromhex("5d1c9ea3")


def identify(source):
    """Recognize inputs without writing output. nodtool validates the actual disc."""
    if source.is_dir():
        if (source / "sys/main.dol").is_file():
            disc_id(source)
            return "wii", source
        choices = [p for p in (source / "code").glob("*")
                   if p.is_file() and p.suffix.lower() == ".rpx"]
        if len(choices) != 1:
            raise ValueError("Select a Wii disc or one specific Wii U .rpx")
        source = choices[0]
    with source.open("rb") as fp:
        header = fp.read(0x80)
        if source.suffix.lower() == ".wua" and len(header) == 0x80:
            fp.seek(-4, os.SEEK_END)
            if fp.read(4) == bytes.fromhex("169f52d6"):
                return "wiiu", source
    ext = source.suffix.lower()
    if ext == ".rpx" and header.startswith(b"\x7fELF"):
        return "wiiu", source
    if ((ext == ".rvz" and header[:4] == b"RVZ\x01" and header[0x70:0x74] == WII_MAGIC)
            or (ext == ".iso" and header[0x18:0x1c] == WII_MAGIC)
            or (ext == ".wbfs" and header[:4] == b"WBFS")):
        return "wii", source
    raise ValueError("Expected Wii RVZ, ISO, WBFS, extracted disc, or Wii U RPX/WUA")


def disc_id(folder):
    for name in ("sys/main.dol", "sys/boot.bin", "sys/fst.bin", "tmd.bin"):
        if not (folder / name).is_file():
            raise ValueError(f"Incomplete Wii disc, missing {name}")
    with (folder / "sys/boot.bin").open("rb") as fp:
        header = fp.read(32)
    if header[24:28] != WII_MAGIC or not re.fullmatch(b"[A-Z0-9]{6}", header[:6]):
        raise ValueError("Invalid Wii boot header")
    return header[:6].decode("ascii")


def wii_release(source):
    """Inspect readable disc headers without extracting containers during --inspect."""
    folder = source.is_dir()
    if not folder and source.suffix.lower() == ".wbfs":
        return None  # WBFS disc table is handled by the extractor.
    with ((source / "sys/boot.bin") if folder else source).open("rb") as f:
        if not folder and source.suffix.lower() == ".rvz":
            f.seek(0x58)
        header = f.read(32)
    if (header[24:28] != WII_MAGIC or not re.fullmatch(b"[A-Z0-9]{6}", header[:6])):
        return None
    code = header[:6].decode("ascii")
    # Match console_settings_make() in the Wii backend, including its PAL fallback.
    area = next((name for letters, name in (("EN", "USA"), ("JW", "JPN"), ("KQT", "KOR"))
                 if code[3] in letters), "EUR")
    release = dict(disc_id=code, disc_number=header[6], revision=header[7], console=area)
    if folder:
        release["dol_sha256"] = sha256(source / "sys/main.dol")
    return release


def report_disc(release):
    if release is None:
        print("Wii region and revision will be read from the extracted disc.")
    else:
        print(f"Wii {release['disc_id']} disc {release['disc_number']} revision {release['revision']}, "
              f"console {release['console']}, saves Wii/{release['disc_id']}")
        if "dol_sha256" in release:
            print("DOL SHA-256", release["dol_sha256"])


def sha256(path):
    with path.open("rb") as fp:
        return hashlib.file_digest(fp, "sha256").hexdigest()


def run(args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


@contextmanager
def locked(folder):
    folder.mkdir(parents=True, exist_ok=True)
    with (folder / ".build.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as exc:
            raise ValueError(f"Another build is using {folder}") from exc
        yield


def archive_tool():
    return BUILD / "wua" / "nwiiu_wua"


def rpx_identity(source, digest):
    """Parse and fingerprint exactly the same bytes for the packaged launcher."""
    metadata = rpx_metadata(source, digest, strict=True)
    if metadata is None:
        return digest[:20], None
    title, metadata_digest, _ = metadata
    return title_save_key(title), metadata_digest


def read_title_metadata(path, *, strict=False):
    """Pin the same bytes used to select the save namespace."""
    if not path.is_file():
        return None
    try:
        data = path.read_bytes()
        xml = ET.fromstring(data)
    except ET.ParseError as exc:
        if strict:
            raise ValueError(f"Malformed title metadata in {path}") from exc
        return None
    ids = xml.findall("./title_id")
    if len(ids) != 1:
        if strict:
            raise ValueError(f"Expected exactly one title_id in {path}")
        return None
    title = (ids[0].text or "").strip()
    try:
        title_save_key(title)
    except ValueError:
        if strict:
            raise
        return None
    return title, hashlib.sha256(data).hexdigest(), path.name


def rpx_metadata(source, digest=None, *, strict=False):
    """Return a valid title identity, tolerating optional metadata on unrelated inputs."""
    if source.parent.name.lower() != "code":
        return None
    if digest is None and source.is_file():
        digest = sha256(source)
    root = source.parent.parent
    meta_path = root / "meta" / "meta.xml"
    app_path = source.parent / "app.xml"
    targets = [tphd_target(p) for p in tphd_profiles() if p.is_file()]
    pinned = (any(digest == target["sha256"] for target in targets)
              or digest == splash_target()["sha256"])
    meta = read_title_metadata(meta_path, strict=strict and not pinned)
    app = read_title_metadata(app_path)
    # Update-only folders can carry a different executable revision and a
    # base-game meta.xml. Check the update ID before selecting by digest.
    known_ids = {t["title_id"] for t in targets}
    for record in (app, meta):
        if record:
            reject_tphd_update_only(source, record[0], known_ids)

    if meta and app and base_title_id(meta[0]) != base_title_id(app[0]):
        raise ValueError(f"Wii U title IDs disagree between {meta_path} and {app_path}")
    return meta or app


def title_save_key(title):
    if not re.fullmatch(r"[0-9a-fA-F]{16}", title):
        raise ValueError("Invalid Wii U title ID")
    title = title.lower()
    if title.startswith("0005000e"):
        title = "00050000" + title[8:]
    return "title-" + title


def profile_target(config):
    target = tomllib.loads(config.read_text()).get("target")
    if not isinstance(target, dict):
        raise ValueError(f"Missing [target] metadata in {config}")
    title = target.get("title_id", "")
    raw_digest = target.get("sha256", "")
    digest = raw_digest.lower() if isinstance(raw_digest, str) else ""
    if (not isinstance(title, str) or not re.fullmatch(r"[0-9a-fA-F]{16}", title)
            or not re.fullmatch(r"[0-9a-f]{64}", digest)):
        raise ValueError(f"Invalid title ID or RPX SHA-256 in {config}")
    return {"title_id": title.lower(), "sha256": digest}


def base_title_id(title):
    return title_save_key(title)[6:]


def tphd_profiles():
    return TPHD_US, TPHD_EU


def tphd_target(config):
    target = profile_target(config)
    variant = regions.VARIANTS.get(config.name)
    if not variant or variant.preset != "tphd" or target["title_id"] != variant.title_id:
        raise ValueError(f"Invalid pinned Twilight Princess HD v81 target in {config}")
    return target


def reject_tphd_update_only(source, title, known_ids):
    if title is None:
        return
    title = title.lower()
    if not re.fullmatch(r"0005000e[0-9a-fA-F]{8}", title):
        return
    base_id = base_title_id(title)
    if base_id in known_ids and not (source.parent.parent / "content/Shaders.pack.gz").is_file():
        raise ValueError(f"The selected RPX is from Twilight Princess HD's update ({title}), "
                         "but base content/Shaders.pack.gz is missing; provide the complete base "
                         "title or a merged folder")


def is_tphd_profile(config):
    return config is not None and config.resolve() in {path.resolve() for path in tphd_profiles()}


def is_splash_profile(config):
    variant = packaged_variant(config)
    return variant is not None and variant.preset == "color-splash-fast"


def splash_target():
    target = profile_target(COLOR_SPLASH)
    if target["title_id"] != regions.VARIANTS[COLOR_SPLASH.name].title_id:
        raise ValueError(f"Invalid pinned Color Splash EU target in {COLOR_SPLASH}")
    return target


def profile_paths():
    # An explicit external config with the same filename is still a custom profile.
    overrides = {p.name: p for p in (*tphd_profiles(), COLOR_SPLASH, MP10, WWHD)}
    return tuple(overrides.get(name, regions.CONFIGS / name) for name in regions.VARIANTS)


def packaged_variant(config):
    if config is None or config.resolve() not in {p.resolve() for p in profile_paths()}:
        return None
    return regions.VARIANTS[config.resolve().name]


def bundled_target(config):
    variant = packaged_variant(config)
    if not variant or not variant.preset:
        raise ValueError(f"Missing launcher preset in {config}")
    target = splash_target() if config.resolve() == COLOR_SPLASH.resolve() else profile_target(config)
    if target["title_id"] != variant.title_id:
        raise ValueError(f"Invalid bundled title ID in {config}")
    return target


def wiiu_save_key(digest, title_id=None, profile=None):
    if title_id is not None:
        return title_save_key(title_id)
    if packaged_variant(profile):
        # A metadata-free RPX needs the explicitly selected region to keep the
        # identical USA/EU executable from sharing a save directory.
        return title_save_key(profile_target(profile)["title_id"])
    return digest[:20]


def select_release(digest, metadata, config=None):
    return regions.resolve(digest, metadata, config, profiles=profile_paths())


def wiiu_profile(digest, config=None, title_id=None):
    metadata = regions.Metadata(title_id=base_title_id(title_id) if title_id else None)
    return select_release(digest, metadata, config).profile


def folder_metadata(source, *, strict):
    if source.parent.name.lower() != "code":
        return regions.Metadata()
    return regions.read_metadata(source.parent.parent, strict=strict)


CONSOLES = {"jpn": 1, "usa": 2, "eur": 4}
LANGUAGES = ("ja", "en", "fr", "de", "it", "es", "zh-Hans", "ko", "nl", "pt", "ru", "zh-Hant")


def with_console_defaults(selection, args):
    """Console overrides affect settings only, never profile or save selection."""
    region = CONSOLES[args.system_region] if args.system_region else selection.region
    language = selection.language
    if args.system_region:
        language = 0 if region == 1 else 1
    if args.language:
        language = LANGUAGES.index(args.language)
    return replace(selection, region=region, language=language,
                   country=args.country_id if args.country_id is not None else selection.country)


def describe_release(selection, metadata, digest, compatibility):
    key = wiiu_save_key(digest, selection.title_id, selection.profile)
    mask = metadata.region_mask
    print(f"Profile {selection.profile.name}, runtime {'MP10' if compatibility else 'shared'}")
    print(f"Base title {selection.title_id or 'unknown'}, product {metadata.product_code or 'unknown'}, "
          f"mask {hex(mask) if mask is not None else 'unknown'}")
    base_version = metadata.base_version
    print("Base version", base_version if base_version is not None else "unknown",
          "effective version", metadata.version if metadata.version is not None else "unknown")
    print(f"RPX SHA-256 {digest}")
    name = next(key for key, value in CONSOLES.items() if value == selection.region)
    print(f"Console defaults {name.upper()} ({selection.region}), language {LANGUAGES[selection.language]} ({selection.language}), "
          f"country {selection.country}, saves WiiU/{key}")
    print(f"Selection: {selection.reason}")
    return key


def resolve_wua(source, config, jobs, brew, functions=None):
    """Compile the small archive tool before selecting a profile by RPX digest."""
    work = BUILD / "wua"
    with locked(work):
        run(["cmake", "-S", ROOT, "-B", work, "-G", "Ninja",
             "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_PREFIX_PATH={brew}",
             f"-DOPENSSL_ROOT_DIR={brew}/opt/openssl@3", "-DNWIIU_WUA=ON"])
        run(["cmake", "--build", work, "--target", "nwiiu_wua", "-j", str(jobs)])

        layers, metadata, digest = native_archive.inspect(archive_tool(), source)
        profile = select_release(digest, metadata, config).profile
        env = native_archive.environment(layers, digest)

        def extract(command):
            line = subprocess.check_output(
                [work / "nwiiu_wua", command, source], text=True, env=env)
            result = Path(line.removesuffix("\n"))
            if not result.is_absolute() or identify(result) != ("wiiu", result) or result.suffix.lower() != ".rpx":
                raise ValueError("The archive did not yield a valid Wii U executable")
            return result

        rpx = extract("extract-rpx")
        if functions is None and profile == MP10:
            rpx = extract("extract-code")
        if sha256(rpx) != digest:
            raise ValueError("WUA executable changed during extraction")
        return rpx, layers, metadata, digest


def wiiu(source, config, jobs, brew, functions=None, *, fast=False,
         train=None, profile=None, thin=False, title_id=None, edge_sources=None, edge_profile=None):
    digest = sha256(source)
    config = wiiu_profile(digest, config, title_id)
    fingerprint = [digest, sha256(config)]
    if functions is not None:
        fingerprint.append(sha256(functions))
    elif config == MP10:
        # A byte-for-byte copy used as a custom config still uses the generic ABI.
        fingerprint.append("mp10-chain-v1")
    # Native regions change emitted source even with an identical generator.
    if fast:
        fingerprint.append("wiiu-fast-v1")
    if fast or os.environ.get("NWIIU_NATIVE_REGIONS") == "1":
        fingerprint.append("native-regions-v1")
    if os.environ.get("NWIIU_PAIR_SPANS") == "1":
        fingerprint.append("pair-spans-v1")
    if os.environ.get("NWIIU_CHAIN_LEAVES") == "1":
        fingerprint.append("chain-leaves-v1")
    if os.environ.get("NWIIU_COPY_LOOPS") == "1":
        fingerprint.append("counted-copy-v1")
    if os.environ.get("NWIIU_INTEGER_REGIONS") == "1":
        fingerprint.append("integer-regions-v1")
    if edge_profile and not edge_sources:
        raise ValueError("--edge-profile requires the original --edge-sources")
    if edge_sources:
        if not fast or (config == MP10 and functions is None) or train or profile or thin:
            raise ValueError("Use edge training with the shared --wiiu-fast ABI and without LLVM PGO/LTO")
        # Collection and use share their own object cache, separate from normal builds.
        fingerprint.extend(("native-edges-v1", sha256(edge_sources), title_id or ""))
    extra_flags = []
    if train and profile:
        raise ValueError("Choose either profile collection or profile use")
    if train or profile:
        path = (train or profile).expanduser().resolve()
        if ";" in str(path):
            raise ValueError("CMake profile paths cannot contain semicolons")
        if train:
            path.mkdir(parents=True, exist_ok=True)
            mode = "gen-ir"
        else:
            if not path.is_file() or path.stat().st_size == 0:
                raise ValueError("Supply an existing merged LLVM profile")
            # Changing the bytes at an existing path must invalidate objects.
            fingerprint.append(sha256(path))
            mode = "use-ir"
        extra_flags.extend([f"-DNWIIU_PGO={mode}", f"-DNWIIU_PGO_PROFILE={path}"])
    if thin:
        extra_flags.append("-DNWIIU_LTO=thin")
    fingerprint.extend(extra_flags)
    work = BUILD / "wiiu" / hashlib.sha256("".join(fingerprint).encode()).hexdigest()
    with locked(work):
        return compile_wiiu(work, source, config, jobs, brew, functions,
                            fast=fast, extra_flags=extra_flags, title_id=title_id,
                            edge_sources=edge_sources, edge_profile=edge_profile)


def generated_state(folder):
    return {p.name: (p.stat().st_mtime_ns, sha256(p)) for p in folder.iterdir()
            if p.is_file() and not p.is_symlink()} if folder.is_dir() else {}


def restore_unchanged(folder, previous):
    for name, (mtime, digest) in previous.items():
        p = folder / name
        if p.is_file() and not p.is_symlink() and digest == sha256(p):
            os.utime(p, ns=(p.stat().st_atime_ns, mtime))


def compile_wiiu(work, source, config, jobs, brew, functions, *, fast=False, extra_flags=(),
                 title_id=None, edge_sources=None, edge_profile=None):
    # Give each game/profile pair a separate generator and object directory.
    cfg = tomllib.loads(config.read_text())
    prefix = cfg.get("target_prefix", "")
    if not isinstance(prefix, str) or not re.fullmatch("[a-z0-9]+(?:-[a-z0-9]+)*", prefix):
        raise ValueError("Set an explicit lower-case, hyphenated target_prefix in the Wii U profile")
    flags = ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
             f"-DCMAKE_PREFIX_PATH={brew}", f"-DOPENSSL_ROOT_DIR={brew}/opt/openssl@3"]
    flags.extend(extra_flags)
    mp10 = config == MP10 and functions is None
    if mp10:
        flags.extend(["-DNWIIU_MP10_COMPAT=ON", "-DNWIIU_ENABLE_METAL=ON",
                      f"-DNWIIU_MP10_CODE_DIR={source.parent}"])
    else:
        flags.append("-DNWIIU_MP10_COMPAT=OFF")
    # Configure the same CMake tree twice so the runner reuses all runtime objects.
    tree = work / "runner"
    run(["cmake", "-S", ROOT, "-B", tree, *flags, "-DNWIIU_GENERATED_PROGRAM="])
    run(["cmake", "--build", tree, "--target", "nwiiu-recompile", "-j", str(jobs)])
    generated = work / "generated"
    generator = tree / "nWiiURecomp/nwiiu-recompile"
    # Regeneration replaces the whole source directory, forcing every shard to rebuild.
    stamp = work / "generator.sha256"
    digest = sha256(generator)
    edge_args = []
    if edge_sources:
        if __package__:
            from . import native_edges
        else:
            import native_edges
        identity = native_edges.identity(source, config, functions, generator, edge_sources,
                                         fast=fast, title_id=title_id)
        key = native_edges.token(identity)
        sidecar = work / f"edge-{key}.json"
        flags.extend([f"-DNWIIU_EDGE_TOKEN={key}",
                      "-DNWIIU_EDGE_COLLECT=" + ("OFF" if edge_profile else "ON")])
        if edge_profile:
            native_edges.verify_sidecar(sidecar, identity)
            plan = native_edges.plan(edge_profile, identity)
            selected = work / "successors.txt"
            selected.write_text(plan)
            edge_args = ["--hot-successors", selected]
            digest += ":use:" + key + ":" + sha256(selected)
        else:
            native_edges.write_sidecar(sidecar, identity)
            print(f"Training metadata {sidecar}. Set NWIIU_NATIVE_EDGES to a new absolute file at launch.")
            edge_args = ["--edge-sources", edge_sources]
            digest += ":collect:" + key
    if not (generated / "program.cmake").is_file() or not stamp.exists() or stamp.read_text() != digest:
        extra = ["--only-functions", functions] if functions else []
        options = ["--chain-blocks"] if mp10 else []
        if fast and mp10 and os.environ.get("NWIIU_CHAIN_LEAVES") == "1":
            options.append("--batch-accounting")
        if fast and not mp10:
            options = ["--chain-blocks", "--batch-accounting", "--lean-guard"]
        env = dict(os.environ, NWIIU_NATIVE_REGIONS="1") if fast else None
        previous = generated_state(generated) if edge_sources or is_splash_profile(config) else {}
        stamp.unlink(missing_ok=True)
        run([generator, *options, *edge_args, "--config", config, *extra, source, generated], env=env)
        restore_unchanged(generated, previous)
        stamp.write_text(digest)
    run(["cmake", "-S", ROOT, "-B", work / "runner", *flags,
         f"-DNWIIU_GENERATED_PROGRAM={generated}", f"-DNWIIU_GENERATED_PREFIX={prefix}"])
    run(["cmake", "--build", work / "runner", "--target", prefix + "-native", "-j", str(jobs)])
    return work / "runner" / (prefix + "-native")


LAUNCH = r'''#!/bin/bash
set -eu
umask 077
bin="$(cd "$(dirname "$0")" && pwd)"
data="${WII_RECOMP_USER_DIR:-$HOME/Library/Application Support/nWiiURecomp/Wii/@ID@}"
mkdir -p "$data"
cd "$data"
export WII_RECOMP_SAVES="$data/saves" WII_RECOMP_SHADER_CACHE="$data/shader-cache"
export WII_RECOMP_TITLE_DATA="$data/title-data" WII_RECOMP_CACHE="$data/native-cache"
export WII_RECOMP_GAPS="$data/gaps.txt" WII_RECOMP_REMOTE_SLOTS="$data/remotes.txt"
export WII_RECOMP_CONTROLLERS="$data/controllers.ini" WII_RECOMP_CERTIFICATES="$data/certificates"
export WII_RECOMP_SHOP_SERVER=off
mkdir -p "$WII_RECOMP_CACHE" "$WII_RECOMP_SHADER_CACHE"
# @WINDOW_TITLE@
export VK_ICD_FILENAMES="@BREW@/etc/vulkan/icd.d/MoltenVK_icd.json"
if [[ -f "$bin/../Resources/controls.ini" && ! -e "$WII_RECOMP_CONTROLLERS" ]]; then
    cp -n "$bin/../Resources/controls.ini" "$WII_RECOMP_CONTROLLERS"
elif [[ -f "$bin/../Resources/controls.ini" && -f "$WII_RECOMP_CONTROLLERS" ]]; then
    # A [playerN] section of the app's file that the player's file sets nothing in (an older app copied player 1's
    # only) is added at its end; every line the player's file has stays as it is.
    add="$(awk '
        FILENAME != last { last = FILENAME; file = FILENAME == ARGV[1] ? 1 : 2; s = "" }
        /^[ \t]*\[/ { s = $0; sub(/^[ \t]*\[/, "", s); sub(/\].*$/, "", s); gsub(/[ \t\r]/, "", s); next }
        file == 1 { if (s ~ /^player[0-9]+$/ && $0 !~ /^[ \t\r]*([#;]|$)/) set[s] = 1; next }
        s ~ /^player[0-9]+$/ && !(s in set) { if (!(s in out)) { out[s] = 1; order[++n] = s } text[s] = text[s] $0 "\n" }
        END { for (i = 1; i <= n; i++) printf "\n[%s]\n%s", order[i], text[order[i]] }
    ' "$WII_RECOMP_CONTROLLERS" "$bin/../Resources/controls.ini")"
    if [ -n "$add" ]; then
        { cat "$WII_RECOMP_CONTROLLERS"; printf '%s\n' "$add"; } > "$WII_RECOMP_CONTROLLERS.new"
        mv "$WII_RECOMP_CONTROLLERS.new" "$WII_RECOMP_CONTROLLERS"
    fi
fi
# Dock icon from the game's own banner (extracted at build time from the user's disc).
if [[ -f "$bin/../Resources/icon.png" ]]; then
    [[ -f "$data/icon.png" ]] || cp "$bin/../Resources/icon.png" "$data/icon.png" 2>/dev/null || true
    [[ -f "$data/icon.png" ]] && export NWII_APP_ICON="$data/icon.png"
fi
exec "$bin/wii-recomp" "$bin/../Resources/@ID@.wrd" > "$data/latest.log" 2>&1
'''


# These are shared-runtime switches. The MP10 renderer has its own defaults.
# Keep app-specific saves, inputs, mute state and any FPS override independent.
DR_LUIGI_US = regions.DR_LUIGI_US
# Select only validated generic GX2 features per executable revision. A
# changed RPX, renderer profile or pinned shader catalog keeps its own gates.
SONIC_BOOM_US_V16 = "d7dbb1bf263e3c0623a9024516650c54d9cc92d354e825e588a4df58a45393b1"
MULTIPASS_GX2 = {"CONTEXT_REGS": "1", "POS_INVARIANT": "2", "FETCH4": "1"}
GX2_LAUNCH_PRESETS = {SONIC_BOOM_US_V16: MULTIPASS_GX2}
FAST_DEFAULTS = {
    **dict.fromkeys("""
        BLOCK_CHAIN LEAN_IMPORT GMEM_FAST CORE_BUDGET SWAP_PACE PACE_VSYNC_SLEEP
        DL_PATCH_SHADERS RT_DIRECT_SAMPLE SURFACE_CACHE GPU_COPY RT_FORMATS
        SAMPLER_STATE RASTER_STATE STATE_REGS ALPHA_TEST VTX_INT SPI_MAP
        SHADER_MASK EXPORT_BURST TEX_SRGB SCAN_SRGB COMP_REPLICATE INSTANCE_FETCH
        VTX_RANGE VTX_CACHE VTX_CACHE_FAST SYNTH_FAST PREP_DRAW PREP_INDEX_HASH
        TEX_FAST_DECODE SHADER_MEMO SHADER_CONTENT_MEMO SCAN_COPY_TABLE
        SCAN_ASYNC SCAN_COPY_FAST GX2_LEAN DL_ARENA_FAST TEX_COMP_FAST
        TEX_UPLOAD_BATCH TEX_PRELOAD FS_READ_BULK MEMCPY_FAST SHADER_PREWARM
    """.split(), "1"),
    # A shadow pass can leave a smaller, masked colour attachment bound.
    # Size it from depth and respect the guest bias in its own format's units.
    "DEPTH_ONLY_PASS": "1", "POLY_OFFSET": "2",
    # HDR composition can consume a clamped dot through PV without a GPR write.
    "DOT_MODIFIERS": "1",
    "NATIVE_CHAIN": "2", "GPU_BATCH": "2", "BATCH_FLUSH": "128",
    "TEX_PRELOAD_MB": "8", "TEX_PRELOAD_THREADS": "4", "SHADER_PREWARM_THREADS": "auto",
}


# Compatibility builds have their own clocks, shader journals and CPU ABI.
# Never infer the runtime from the RPX alone. A partial build uses the shared
# runtime even when its RPX digest matches a compatibility profile.
COMPAT_FAST_DEFAULTS = {
    "FAST_DISPATCH": "1", "GX2_LEAN": "record",
    "PREPARED_SUBMIT": "1", "PREPARED_UPLOADS": "1",
    "PACE_VSYNC_SLEEP": "1", "GUEST_CLOCK": "1",
    "FS_READ_BULK": "1", "MEMCPY_FAST": "1",
}


# Optional shared renderer preset. Keep opt-in scheduling independent of
# game identity, texture correctness experiments, clock speed and FPS caps.
THREADED_FAST_DEFAULTS = {
    "HOST_THREADS": "0", "RENDER_THREAD": "1", "RENDER_THREAD_SNAP": "2",
    "RENDER_THREAD_RING": "2048", "RENDER_THREAD_SURF_ASYNC": "2",
    "RENDER_THREAD_YIELD": "1", "PREP_INDEX_VIEW": "1", "SPLIT_IDLE_SLEEP": "1",
    "METAL_PARALLEL_STAGES": "1",
    "RESIDENT_GEOMETRY": "1", "RESIDENT_SLAB": "1", "SCAN_ASYNC": "4",
}


def fast_launch_settings(digest, *, compatibility=False, profile=None):
    """Emit only trusted constants into the app. Never interpolate a path into shell code."""
    if not re.fullmatch(r"[0-9a-f]{64}", digest):
        raise ValueError("Expected an RPX SHA-256")
    if is_splash_profile(profile):
        # The generic fast defaults salt shader IDs and invalidate this catalog.
        return ""
    if compatibility:
        return "\n".join(f'export NWIIU_{key}="${{NWIIU_{key}-{value}}}"'
                         for key, value in COMPAT_FAST_DEFAULTS.items())
    if profile and profile.resolve() == WWHD:
        # WWHD supplies its own shader and performance gates via its profile.
        return ""
    variant = packaged_variant(profile)
    if variant is not None and variant.fast_preset:
        # The fast preset is a runtime profile built on the shared speed sets
        # (env_profile.h nativeu-fast / nativeu-threaded) with the title's rows
        # last. Launcher exports would shadow those title rows.
        return ""
    defaults = FAST_DEFAULTS.copy()
    lines = []
    if is_tphd_profile(profile):
        # The shared v81 list was captured without the DOT modifier key salt.
        defaults["DOT_MODIFIERS"] = "0"
    elif profile is None or profile.resolve() == (ROOT / "configs/generic.toml").resolve():
        # A render loop behind the vblank grid may never give a ready
        # lower-priority loader or save thread a turn on its guest core.
        # Metal can keep constant-index shader registers in locals. The
        # converter leaves indirect accesses and unfamiliar layouts intact.
        # Export before the regular defaults so an explicit value always wins.
        lines.append('if [[ "${NWIIU_THREADED_FAST-0}" == 1 ]]; then')
        lines.extend(f'    export NWIIU_{key}="${{NWIIU_{key}-{value}}}"'
                     for key, value in THREADED_FAST_DEFAULTS.items())
        lines.append("fi")
        # GX2 SIN/COS consume turns. Respect existing profile and list stage
        # IDs, including a caller's choice to leave the old gate unset.
        lines.extend((
            'if [[ -z "${NWIIU_PROFILE-}" && -z "${NWIIU_TITLE_CONFIG-}" &&',
            '      -z "${NWIIU_SHADER_RECIPE-}" &&',
            '      ( -z "${NWIIU_PREWARM_LIST-}" || "${NWIIU_PREWARM_LIST-}" == 0 ) &&',
            '      "${NWIIU_SHADER_LIST-0}" != 1* ]]; then',
            '    export NWIIU_LATTE_TRIG_TURNS="${NWIIU_LATTE_TRIG_TURNS-1}"',
            *(f'    export NWIIU_{key}="${{NWIIU_{key}-{value}}}"'
              for key, value in GX2_LAUNCH_PRESETS.get(digest, {}).items()),
            'fi',
        ))
        # Explicit full heap mirroring remains available for diagnostics.
        lines.extend((
            'if [[ "${NWIIU_HEAP_MIRROR_FULL-0}" != 1* ]]; then',
            '    export NWIIU_HEAP_MIRROR_DELTA="${NWIIU_HEAP_MIRROR_DELTA-1}"',
            'fi',
        ))
        defaults.update(STARVE_GUARD_MS="24", TEX_SAMPLE_C="2",
                        QUEUED_VSYNC_US="4000",
                        # The first blur after a shadow pass needs the current GPU depth.
                        DEPTH_SAMPLE_FIX="1",
                        # A missing UNORM_R16 sampler can drop a whole 3D pass.
                        TEX_R16="1", TEX_ARRAY="1", RT_MIP="1", CUBE="1",
                        TEX_SNORM="1", TEX_OFFSETS="1",
                        SCAN_RGB10_TABLE="1", MSL_SCALAR_REGS="1",
                        TEX_SIG_FAST="1")
    if digest == DR_LUIGI_US:
        defaults.update(SYSTEM_REGION="2", COUNTRY_ID="49")
    lines.extend(f'export NWIIU_{key}="${{NWIIU_{key}-{value}}}"'
                 for key, value in defaults.items())
    lines.append('export NWIIU_SHADER_CACHE_DIR="${NWIIU_SHADER_CACHE_DIR-$data/shaders/'
                 + digest + '}"')
    return "\n".join(lines)


# Adapted from SplashComp tools/run-color-splash-macos.sh (configs/color-splash/LICENSE).
SPLASH_SETTINGS = r'''# Match SplashComp's first-visit shader keys and single-host-thread pacing.
export NWIIU_GPU_BACKEND="${NWIIU_GPU_BACKEND-metal}"
if [[ "${NWIIU_SWAP_PACE:-1}" != 0 ]]; then
    export NWIIU_FPS_CAP="${NWIIU_FPS_CAP-30}"
fi
export NWIIU_AUDIO_WALL_CLOCK="${NWIIU_AUDIO_WALL_CLOCK-1}"
export NWIIU_SHADER_OPTIMIZE="${NWIIU_SHADER_OPTIMIZE-1}"
export NWIIU_TEX_SIG_FAST="${NWIIU_TEX_SIG_FAST-1}"
export NWIIU_NATIVE_MOVIE="${NWIIU_NATIVE_MOVIE-2}"
export NWIIU_NATIVE_MOVIE_MATRIX="${NWIIU_NATIVE_MOVIE_MATRIX-bt601_full}"
export NWIIU_NATIVE_MOVIE_GAMMA="${NWIIU_NATIVE_MOVIE_GAMMA-2.2}"
# The renderer checks presence, so translate a zero override into an unset flag.
if [[ "${NWIIU_DRC_PRESENT-1}" == 0 ]]; then unset NWIIU_DRC_PRESENT; else export NWIIU_DRC_PRESENT=1; fi
if [[ "${NWIIU_KEEP_DIAGNOSTICS:-0}" != 1 ]]; then
    unset NWIIU_FRAME_DUMP_INTERVAL NWIIU_PAD_SCRIPT NWIIU_PAD_SCRIPT_ONLY
    unset NWIIU_COLOR_LIVE_WARP NWIIU_COLOR_LIVE_PAD NWIIU_COLOR_STORY_RATE
fi
controller_dir="$HOME/Library/Application Support/nWiiURecomp"
if [[ -z ${NWIIU_CONTROLLER_MAPPINGS+x} && -f "$controller_dir/controllers.txt" ]]; then
    export NWIIU_CONTROLLER_MAPPINGS="$controller_dir/controllers.txt"
fi
if [[ -z ${NWIIU_DSU_SERVER+x} && -f "$controller_dir/dsu-server.txt" ]]; then
    IFS= read -r NWIIU_DSU_SERVER < "$controller_dir/dsu-server.txt" || true
    export NWIIU_DSU_SERVER
fi
font=${NWIIU_SHARED_FONT:-/Applications/Cemu.app/Contents/SharedSupport/resources/sharedFonts/CafeStd.ttf}
if [[ -f "$font" ]]; then set -- --shared-font "$font"; fi
'''


SPLASH_PREWARM = r'''export NWIIU_SHADER_CACHE="${NWIIU_SHADER_CACHE-1}"
export NWIIU_SHADER_PREWARM="${NWIIU_SHADER_PREWARM-1}"
export NWIIU_SHADER_PREWARM_HOLD="${NWIIU_SHADER_PREWARM_HOLD-1}"
'''

# This release has no verified list. Do not pick up another game's recipe
# or pipeline journal, even if launched from a development shell.
ON_DEMAND_SHADERS = r'''unset NWIIU_SHADER_CACHE_DIR NWIIU_SHADER_RECIPE NWIIU_PREWARM_SIGS
export NWIIU_SHADER_LIST=0 NWIIU_PREWARM_LIST=0 NWIIU_SHADER_CACHE=0
export NWIIU_SHADER_OPT_CACHE=0 NWIIU_SHADER_PREWARM=0 NWIIU_SHADER_PREWARM_HOLD=0
'''


WIIU_LAUNCH = r'''#!/bin/bash
set -eu
umask 077
bin="$(cd "$(dirname "$0")" && pwd)"
IFS= read -r rpx < "$bin/../Resources/input.txt"
if [[ ! -f "$rpx" ]]; then
    echo "Missing game input: $rpx"
    exit 1
fi
if [[ -f "$bin/../Resources/rpx.sha256" ]]; then
    IFS= read -r expected < "$bin/../Resources/rpx.sha256"
    if [[ "$(/usr/bin/shasum -a 256 < "$rpx" | cut -d' ' -f1)" != "$expected" ]]; then
        echo "Wii U executable changed. Rebuild the app before opening this save." >&2
        exit 1
    fi
fi
if [[ -f "$bin/../Resources/meta.sha256" ]]; then
    IFS= read -r expected < "$bin/../Resources/meta.sha256"
    meta_source="meta.xml"
    if [[ -f "$bin/../Resources/meta.source" ]]; then
        IFS= read -r meta_source < "$bin/../Resources/meta.source"
    fi
    case "$meta_source" in
        meta.xml) meta="$(dirname "$rpx")/../meta/meta.xml" ;;
        app.xml) meta="$(dirname "$rpx")/app.xml" ;;
        *) echo "Invalid Wii U metadata source: $meta_source" >&2; exit 1 ;;
    esac
    if [[ ! -f "$meta" || "$(/usr/bin/shasum -a 256 < "$meta" | cut -d' ' -f1)" != "$expected" ]]; then
        echo "Wii U metadata changed. Rebuild the app before opening this save." >&2
        exit 1
    fi
fi
for xml in app.xml meta.xml; do
    stamp="$bin/../Resources/$xml.sha256"
    if [[ -f "$stamp" ]]; then
        IFS= read -r expected < "$stamp"
        meta="$(dirname "$rpx")/$xml"
        if [[ "$xml" == meta.xml ]]; then meta="$(dirname "$rpx")/../meta/$xml"; fi
        if [[ "$expected" == absent && ! -e "$meta" ]]; then continue; fi
        if [[ ! -f "$meta" || "$(/usr/bin/shasum -a 256 < "$meta" | cut -d' ' -f1)" != "$expected" ]]; then
            echo "Wii U metadata changed. Rebuild the app before opening this save." >&2
            exit 1
        fi
    fi
done
for key in NWIIU_WUA_TITLE NWIIU_WUA_RPX NWIIU_WUA_UPDATE NWIIU_WUA_RPX_SHA256; do
    if [[ -f "$bin/../Resources/$key" ]]; then
        IFS= read -r value < "$bin/../Resources/$key"
        if [[ -n "$value" ]]; then export "$key=$value"; else unset "$key"; fi
    fi
done
# Presence alone can trigger a second translation, disk dumps or input.
if [[ "${NWIIU_KEEP_DIAGNOSTICS:-0}" != 1 ]]; then
    unset NWIIU_SHADER_TRACE NWIIU_SHADER_DUMP NWIIU_GPU_DRAW_TRACE
    unset NWIIU_AUTO_A NWIIU_AUTO_START
fi
data="${NWIIU_USER_DIR:-$HOME/Library/Application Support/nWiiURecomp/WiiU/@ID@}"
mkdir -p "$data/saves"
cd "$data"
# Dock icon: extract the title's iconTex.tga once and cache the PNG in the user dir.
if [[ ! -s "$data/icon.png" ]]; then
    if [[ -f "$bin/../Resources/native_icon.py" ]]; then
        /usr/bin/python3 "$bin/../Resources/native_icon.py" wiiu "$rpx" "$data/icon.png" 2>/dev/null || rm -f "$data/icon.png"
    fi
    if [[ ! -s "$data/icon.png" && -f "$bin/../Resources/icon.png" ]]; then
        cp "$bin/../Resources/icon.png" "$data/icon.png" 2>/dev/null || true
    fi
fi
if [[ -s "$data/icon.png" ]]; then export NWII_APP_ICON="$data/icon.png"; fi
exec > "$data/latest.log" 2>&1
set --
# @WIIU_SETTINGS@
# @WIIU_PROFILE_SETTINGS@
exec "$bin/wiiu-native" "$rpx" --save-root "$data/saves" --window --max-instructions 18446744073709551615 "$@"
'''


def package_title_config(title_config, resources, *, splash_extended=False):
    """Bundle a pinned title config and its relative pipeline-list metadata."""
    title_config = title_config.resolve()
    if not title_config.is_file():
        raise ValueError(f"Cannot package missing Wii U title config: {title_config}")
    bundled_target(title_config)
    splash = is_splash_profile(title_config)
    if splash_extended and title_config != COLOR_SPLASH.resolve():
        raise ValueError("--splash-extended requires the EU v0 Color Splash profile")
    if splash:
        shutil.copy2(title_config.parent / "color-splash/LICENSE", resources / "SplashComp-LICENSE.txt")
    packaged = resources / "configs" / title_config.name
    packaged.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(title_config, packaged)

    config = tomllib.loads(title_config.read_text())
    if packaged_variant(title_config).shaders_on_demand:
        if "shader_list" in config or "shader_scan" in config:
            raise ValueError("On-demand profiles must not package shader data")
        return packaged
    shader_list = config.get("shader_list", {})
    if not isinstance(shader_list, dict):
        raise ValueError(f"Invalid [shader_list] in {title_config}")
    source_root = title_config.parent.parent if title_config.parent.name == "configs" else title_config.parent
    for key in ("list", "signatures", "allow"):
        relative = shader_list.get(key)
        if relative is None and not splash:
            continue
        if not isinstance(relative, str) or not relative:
            raise ValueError(f"Invalid [shader_list].{key} in {title_config}")
        source = Path(relative)
        if source.is_absolute():
            raise ValueError(f"Absolute [shader_list].{key} paths cannot be bundled")
        source = source_root / source
        if splash_extended and key in ("list", "signatures"):
            source = source.parent / "extended" / source.name
        destination = resources / relative
        if not destination.resolve().is_relative_to(resources.resolve()):
            raise ValueError(f"Unsafe [shader_list].{key} path in {title_config}")
        if not source.is_file():
            raise ValueError(f"Cannot package missing shader-list metadata: {source}")
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
        if key == "list" and (not splash or splash_extended):
            # Do not mix prewarm priorities into the default first-visit catalog.
            priority = source.with_suffix(".nwpr")
            if splash_extended and not priority.is_file():
                raise ValueError(f"Missing extended shader priorities: {priority}")
            if priority.is_file():
                shutil.copy2(priority, destination.with_suffix(".nwpr"))
        if key == "list":
            # Translate-only records (shader pairs no pipeline record carries); optional.
            translate_only = source.with_suffix(".nwtr")
            if translate_only.is_file():
                shutil.copy2(translate_only, destination.with_suffix(".nwtr"))
        if key == "signatures":
            variant_rules = source.with_suffix(".nwvr")
            if splash and not variant_rules.is_file():
                raise ValueError(f"Missing Color Splash shader variants: {variant_rules}")
            if variant_rules.is_file():
                shutil.copy2(variant_rules, destination.with_suffix(".nwvr"))
    return resources / "configs" / title_config.name


def metadata_stamps(source):
    if source.parent.name.lower() != "code":
        return {}
    paths = (source.parent / "app.xml", source.parent.parent / "meta/meta.xml")
    return {path.name: sha256(path) if path.is_file() else "absent" for path in paths}


def release_record(selection, metadata, digest, source):
    return {**asdict(metadata), "title_id": selection.title_id,
            "rpx_sha256": digest, "profile": selection.profile.name,
            "system_region": selection.region, "system_language": selection.language,
            "country_id": selection.country, "reason": selection.reason,
            "xml": {} if source.suffix.lower() == ".wua" else metadata_stamps(source)}


def locale_settings(record, *, splash_extended=False):
    # Environment overrides at launch remain authoritative. Only numeric constants
    # and the verified executable digest from the release enter the shell script.
    lines = []
    for name, pattern in (("SYSTEM_REGION", "[124]"), ("SYSTEM_LANGUAGE", "([0-9]|1[01])"),
                          ("COUNTRY_ID", "([1-9]|[1-9][0-9]|1[0-9][0-9]|2[0-4][0-9]|25[0-5])")):
        default = int(record[name.lower()])
        lines.append(f'if [[ ! "${{NWIIU_{name}-}}" =~ ^{pattern}$ ]]; then '
                     f'export NWIIU_{name}={default}; fi')
    digest = record["rpx_sha256"]
    if not re.fullmatch(r"[0-9a-f]{64}", digest):
        raise ValueError("Invalid executable digest")
    revision = "unknown" if record["version"] is None else str(int(record["version"]))
    title = base_title_id(record["title_id"]) if record["title_id"] else "unknown"
    if splash_extended:
        revision += "-extended"
    lines.append(f'export NWIIU_SHADER_CACHE_DIR="${{NWIIU_SHADER_CACHE_DIR-$data/shaders/{title}/{digest}/v{revision}}}"')
    return "\n".join(lines)


# Package pipeline descriptors and vertex signatures only. The player
# supplies the shader programs at first launch.
FAST_RECIPES = {
    ("00050000101abc00", 16, "6a75a3a5d468409d68265956b0627dc0a5a5aa1d4715201c3eadaf02226b7c50"):
        "kirby-us-v16",
}


def package_fast_recipe(resources, release, digest):
    if not release or not digest or release.get("profile") != "generic.toml":
        return ""
    if digest != release.get("rpx_sha256"):
        return ""
    folder = FAST_RECIPES.get((release.get("title_id"), release.get("version"), digest))
    if not folder:
        return ""
    target = resources / "recipes" / folder
    target.mkdir(parents=True)
    for name in ("profile.toml", "recipe.nwpl", "recipe.nwsg"):
        shutil.copy2(ROOT / "configs" / folder / name, target / name)
    # Keep presentation and audio tuning separate from the shader gates.
    # This release drops to 1024x576 during gameplay. Only the TV scan is
    # upscaled, leaving GamePad touch coordinates and render targets alone.
    tuning = ""
    if folder == "kirby-us-v16":
        tuning = r'''export NWIIU_AUDIO_WALL_CLOCK="${NWIIU_AUDIO_WALL_CLOCK-1}"
export NWIIU_AUDIO_BUFFER_MS="${NWIIU_AUDIO_BUFFER_MS-64}"
export NWIIU_UPSCALE="${NWIIU_UPSCALE-metalfx}"
export NWIIU_UPSCALE_SCALE="${NWIIU_UPSCALE_SCALE-2}"
export NWIIU_UPSCALE_SHARPEN="${NWIIU_UPSCALE_SHARPEN-0.4}"
export NWIIU_UPSCALE_ZEROCOPY="${NWIIU_UPSCALE_ZEROCOPY-1}"
export NWIIU_UPSCALE_DEFER="${NWIIU_UPSCALE_DEFER-1}"
'''
    # Existing lists, user overrides and older shader-ID settings take priority.
    return tuning + r'''if [[ -z "${NWIIU_PROFILE-}" && -z "${NWIIU_TITLE_CONFIG-}" &&
      -z "${NWIIU_SHADER_RECIPE+x}" && -z "${NWIIU_PREWARM_LIST+x}" &&
      -z "${NWIIU_PREWARM_SIGS+x}" && -z "${NWIIU_SHADER_LIST+x}" &&
      "${NWIIU_LATTE_TRIG_TURNS-}" == 1 && "${NWIIU_DOT_MODIFIERS-}" == 1 &&
      "${NWIIU_SPI_MAP-}" == 1 && "${NWIIU_SHADER_PREWARM-}" == 1 &&
      "${NWIIU_TEX_OFFSETS-}" == 1 && "${NWIIU_TEX_SAMPLE_C-}" == 2 &&
      "${NWIIU_TEX_ARRAY-}" == 1 && "${NWIIU_CUBE-}" == 1 &&
      "${NWIIU_SHADER_MASK-}" == 1 && "${NWIIU_RASTER_STATE-}" == 1 &&
      "${NWIIU_RT_FORMATS-}" == 1 && -z "${NWIIU_MUL_NONIEEE-}" &&
      -z "${NWIIU_FETCH4-}" && -z "${NWIIU_EXEC_STACK_FIT-}" && -z "${NWIIU_RT_COMP_MAP-}" &&
      "${NWIIU_SHADER_SCAN-1}" == 1 && "${NWIIU_SHADER_CACHE-1}" == 1 ]]; then
    export NWIIU_SHADER_RECIPE="$bin/../Resources/recipes/@folder@/profile.toml"
    export NWIIU_SHADER_LIST=1
    export NWIIU_SHADER_SCAN_THREADS="${NWIIU_SHADER_SCAN_THREADS-2}"
fi'''.replace("@folder@", folder)


def add_icon(res, platform, icon_source):
    """Write icon.png, AppIcon.icns and the extractor into Resources from the user's own
    game files (never shipped). Returns the CFBundleIconFile name, or None."""
    if platform == "wiiu":
        shutil.copy2(Path(__file__).with_name("native_icon.py"), res / "native_icon.py")
    if icon_source is None:
        return None
    try:
        image = (native_icon.wiiu_icon_rgba if platform == "wiiu" else
                 lambda src: native_icon.wii_banner_rgba(Path(src).read_bytes()))(icon_source)
        (res / "icon.png").write_bytes(native_icon.png_encode(*image))
        (res / "AppIcon.icns").write_bytes(native_icon.icns_encode(*image))
    except (native_icon.IconError, OSError, ValueError, IndexError) as error:
        print(f"No app icon: {error}", file=sys.stderr)
        return None
    return "AppIcon"


def wiiu_window_title(config, source, fallback):
    """'NativeU - <Game>': profile display_name/project_name, else meta.xml longname, else the key."""
    name = None
    try:
        if config is not None and Path(config).is_file():
            name = window_title.profile_name(Path(config).read_text())
        if name is None and source.parent.name.lower() == "code":
            meta = source.parent.parent / "meta" / "meta.xml"
            if meta.is_file():
                name = window_title.meta_longname(meta.read_bytes())
    except (OSError, ValueError):
        pass
    return window_title.resolve(name, fallback=fallback)


def wii_window_title(source, fallback):
    """Disc header name (ISO, RVZ or WBFS) as 'NativeU - <Game>'; the disc ID if unreadable."""
    name = None
    base = {".iso": 0, ".rvz": 0x70, ".wbfs": 0x200}.get(source.suffix.lower())
    try:
        if base is not None and source.is_file():
            with source.open("rb") as fp:
                fp.seek(base)
                name = window_title.wii_disc_name(fp.read(0x60))
        elif source.is_dir() and (source / "sys/boot.bin").is_file():
            name = window_title.wii_disc_name((source / "sys/boot.bin").read_bytes()[:0x60])
    except OSError:
        pass
    return window_title.resolve(name or fallback)


WII_SCALE = re.compile(r"[1-4]|[1-9]/[1-9]")


def wii_title_profile(code, configs=None):
    """The configs/wii-*/title.toml whose disc_ids lists this disc ID, else None (the plain Wii app)."""
    found = []
    for path in sorted((configs or ROOT / "configs").glob("wii-*/title.toml")):
        try:
            cfg = tomllib.loads(path.read_text())
        except (OSError, tomllib.TOMLDecodeError) as error:
            raise ValueError(f"Invalid Wii title profile {path}: {error}") from error
        ids = cfg.get("disc_ids", [])
        if not isinstance(ids, list) or not all(isinstance(i, str) for i in ids):
            raise ValueError(f"disc_ids must be a list of disc IDs in {path}")
        if code in ids:
            found.append(path)
    if len(found) > 1:
        raise ValueError(f"Disc {code} is listed by more than one Wii title profile: {', '.join(map(str, found))}")
    return found[0] if found else None


def wii_packaging(profile):
    """A Wii title profile's Mac app packaging: (display name or None, mac-controls.ini or None, launcher defaults).

    The defaults are exported only when the player has not set them, so a player's own WII_RECOMP_SCALE still wins."""
    if profile is None:
        return None, None, {}
    text = Path(profile).read_text()
    cfg = tomllib.loads(text)
    defaults = {}
    scale = cfg.get("mac_scale")
    if scale is not None:
        scale = str(scale) if isinstance(scale, int) and not isinstance(scale, bool) else scale
        if not isinstance(scale, str) or not WII_SCALE.fullmatch(scale):
            raise ValueError(f"mac_scale must be 1 to 4 or a fraction such as 5/2 in {profile}")
        defaults["WII_RECOMP_SCALE"] = scale
    controls = Path(profile).parent / "mac-controls.ini"
    return window_title.profile_name(text), controls if controls.is_file() else None, defaults


def package(app, platform, code, runner, source, brew, sideways=False, *,
            identity=None, identity_path=None, fast_digest=None, compatibility=False,
            title_config=None, fast_profile=None, disc=None, release=None, wua_layers=None,
            splash_extended=False, icon_source=None, title=None, controls=None, launch_defaults=None):
    title = title or window_title.format_title(None)
    title_line = window_title.shell_default_export(
        "WII_RECOMP_WINDOW_TITLE" if platform == "wii" else "NWIIU_WINDOW_TITLE", title)
    for var, value in sorted((launch_defaults or {}).items()):
        title_line += "\n" + window_title.shell_default_export(var, value)
    if app.suffix != ".app" or app.exists() or app.is_symlink():
        raise ValueError("Choose a new local .app path")
    if not re.fullmatch(r"/[a-zA-Z0-9_./-]+", str(brew)):
        raise ValueError("Unsupported Homebrew prefix")
    app.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=app.parent) as tmp:
        target = Path(tmp) / app.name
        contents = target / "Contents"
        mac = contents / "MacOS"
        res = contents / "Resources"
        mac.mkdir(parents=True)
        res.mkdir()
        if platform == "wii":
            binary = mac / "wii-recomp"
            launcher = LAUNCH
            if disc:
                if disc["disc_id"] != code:
                    raise ValueError("Wii disc changed during build")
                (res / "release.json").write_text(json.dumps(disc, indent=2) + "\n")
                # Saves stay keyed by disc ID. Native code and shader caches follow the revision.
                revision = f"rev{disc['revision']}-{disc['dol_sha256']}"
                launcher = launcher.replace("$data/native-cache", "$data/native-cache/" + revision)
                launcher = launcher.replace("$data/shader-cache", "$data/shader-cache/" + revision)
            shutil.copy2(source, res)
            shutil.copy2(WII / "LICENSE", res / "Wii-Recomp-LICENSE.txt")
            shutil.copy2(WII / "CREDITS.md", res / "Wii-Recomp-CREDITS.md")
        else:
            binary = mac / "wiiu-native"
            settings = (fast_launch_settings(fast_digest, compatibility=compatibility,
                                             profile=title_config or fast_profile) if fast_digest else "")
            if release:
                if release["title_id"] and title_save_key(release["title_id"]) != code:
                    raise ValueError("Wii U release does not match save directory")
                (res / "release.json").write_text(json.dumps(release, indent=2) + "\n")
                settings = locale_settings(release, splash_extended=splash_extended) + "\n" + settings
            elif splash_extended:
                digest = splash_target()["sha256"]
                settings = (f'export NWIIU_SHADER_CACHE_DIR="${{NWIIU_SHADER_CACHE_DIR-$data/shaders/{digest}-extended}}"\n'
                            + settings)
            if title_config is None and not compatibility:
                settings += "\n" + package_fast_recipe(res, release, fast_digest)
            launcher = WIIU_LAUNCH.replace("# @WIIU_SETTINGS@", title_line + "\n" + settings)
            profile_settings = ""
            if title_config is not None:
                title_config = title_config.expanduser().resolve()
                bundled_config = package_title_config(title_config, res, splash_extended=splash_extended)
                config_name = bundled_config.name
                profile_digest = bundled_target(title_config)["sha256"]
                splash = is_splash_profile(title_config)
                variant = packaged_variant(title_config)
                preset = variant.fast_preset if fast_digest and variant.fast_preset else variant.preset
                profile_settings = f'''if [[ "${{NWIIU_PROFILE+x}}" != x ]]; then
    export NWIIU_PROFILE={preset}
fi
if [[ "${{NWIIU_TITLE_CONFIG+x}}" != x ]]; then
    export NWIIU_TITLE_CONFIG="$bin/../Resources/configs/{config_name}"
fi
export NWIIU_SHADER_CACHE_DIR="${{NWIIU_SHADER_CACHE_DIR-$data/shaders/{profile_digest}}}"'''
                if splash:
                    profile_settings += "\n" + SPLASH_SETTINGS
                    if not variant.shaders_on_demand:
                        profile_settings += "\n" + SPLASH_PREWARM
                    if not release and source.suffix.lower() != ".wua":
                        if sha256(source) != profile_digest:
                            raise ValueError("Color Splash RPX changed while building")
                        (res / "rpx.sha256").write_text(profile_digest + "\n")
                if variant.shaders_on_demand:
                    profile_settings += "\n" + ON_DEMAND_SHADERS
            launcher = launcher.replace("# @WIIU_PROFILE_SETTINGS@", profile_settings)
            if "\n" in str(source):
                raise ValueError("Newlines in Wii U input paths are unsupported")
            (res / "input.txt").write_text(str(source.resolve()) + "\n")
            if source.suffix.lower() == ".wua":
                # Pin even implicit selections. The archive reader rejects a missing
                # base layer instead of picking another title at the same path.
                if release:
                    selected, meta, digest = native_archive.inspect(archive_tool(), source)
                    if digest != release["rpx_sha256"] or any(
                            release[k] != v for k, v in asdict(meta).items()):
                        raise ValueError("WUA release changed while building")
                else:
                    selected = native_archive.layers(archive_tool(), source)
                    digest = ""
                if (selected[0] != identity or title_save_key(selected[0][:16]) != code
                        or (wua_layers and selected != wua_layers)):
                    raise ValueError("WUA title changed while building")
                for key, value in native_archive.settings(selected, digest).items():
                    if "\n" in value or "\r" in value:
                        raise ValueError(f"Invalid newline in {key}")
                    (res / key).write_text(value + "\n")
            elif not release and code.startswith("title-"):
                if identity is not None:
                    source_digest = sha256(source.resolve())
                    metadata = rpx_metadata(source.resolve(), source_digest, strict=True)
                    if metadata is None:
                        raise ValueError("Wii U title changed while building")
                    key = title_save_key(metadata[0])
                    metadata_digest = metadata[1]
                    if (key != code or metadata_digest != identity
                            or (identity_path is not None and metadata[2] != identity_path)):
                        raise ValueError("Wii U title changed while building")
                    (res / "meta.sha256").write_text(metadata_digest + "\n")
                    (res / "meta.source").write_text(metadata[2] + "\n")
                else:
                    metadata = rpx_metadata(source.resolve())
                    if metadata is not None and title_save_key(metadata[0]) != code:
                        raise ValueError("Wii U title changed while building")
                    if metadata is not None:
                        (res / "meta.sha256").write_text(metadata[1] + "\n")
                        (res / "meta.source").write_text(metadata[2] + "\n")
            if release and source.suffix.lower() != ".wua":
                if sha256(source) != release["rpx_sha256"]:
                    raise ValueError("Wii U executable changed while building")
                (res / "rpx.sha256").write_text(release["rpx_sha256"] + "\n")
                if (metadata_stamps(source) != release["xml"]
                        or (identity_path and release["xml"].get(identity_path) != identity)):
                    raise ValueError("Wii U metadata changed while building")
                # Pin both XML files, including their absence on metadata-free inputs.
                for xml, stamp in release["xml"].items():
                    (res / (xml + ".sha256")).write_text(stamp + "\n")
        shutil.copy2(runner, binary)
        icon_file = add_icon(res, platform, icon_source)
        if sideways:
            # SDL rotates the gamepad, while GLFW keyboard mappings are raw Wii buttons.
            # Every player's controller held the same way: pads 2-4 get the stick's quarter turn as well.
            (res / "controls.ini").write_text(
                "".join(f"[player{p}]\nattachment = none\nsideways = yes\n\n" for p in range(1, 5)) + "[keys]\n"
                "up = left\ndown = right\nleft = down\nright = up\n"
                "one = 1\ntwo = 2\nshake = q\n")
        elif controls is not None:
            # The title profile's Mac controls (configs/wii-*/mac-controls.ini); the launcher copies it to the
            # player's controllers.ini on first start and adds missing [playerN] sections later.
            shutil.copy2(controls, res / "controls.ini")
        (contents / "Info.plist").write_bytes(plistlib.dumps(dict(
            CFBundleExecutable="Launch", CFBundleIdentifier=f"local.nwiiurecomp.{platform}.{code}",
            CFBundleName=title, CFBundleDisplayName=title, CFBundlePackageType="APPL", CFBundleVersion="1",
            NSHighResolutionCapable=True, NSBluetoothAlwaysUsageDescription="Connect Wii Remotes.",
            **({"CFBundleIconFile": icon_file} if icon_file else {}))))
        script = mac / "Launch"
        script.write_text(launcher.replace("@ID@", code).replace("@BREW@", str(brew)).replace("# @WINDOW_TITLE@", title_line))
        script.chmod(0o755)
        run(["codesign", "--force", "-s", "-", binary])
        run(["codesign", "--force", "-s", "-", target])
        run(["codesign", "--verify", "--deep", "--strict", target])
        target.rename(app)
    return app


def disc_digest(source):
    if source.is_file():
        return sha256(source)
    # An extracted mod can change assets without changing main.dol.
    digest = hashlib.sha256()
    for path in sorted(source.rglob("*")):
        if path.is_file():
            digest.update(os.fsencode(path.relative_to(source)) + b"\0")
            digest.update(bytes.fromhex(sha256(path)))
    return digest.hexdigest()


def wii(source, args, brew):
    tools = WII / "recomp/tools"
    work = BUILD / "wii" / disc_digest(source)
    env = dict(os.environ, SDL3_PREFIX=str(brew), VULKAN_SDK=str(brew),
               WII_RECOMP_WORK_DIR=str(work), PYTHONDONTWRITEBYTECODE="1")
    with locked(work):
        # Generated C includes ../../runtime. Only the source is shared between titles.
        runtime = work / "recomp/runtime"
        runtime.parent.mkdir(exist_ok=True)
        if not runtime.is_symlink():
            runtime.symlink_to(os.path.relpath(WII / "recomp/runtime", runtime.parent.resolve()), target_is_directory=True)
        if runtime.resolve(strict=True) != (WII / "recomp/runtime").resolve():
            raise ValueError(f"Unexpected runtime link at {runtime}")
        disc = source
        if source.is_file():
            disc = work / "disc"
            if not disc.exists():
                with locked(BUILD / "wii"):
                    run([sys.executable, tools / "extract_disc.py", source, "--into", disc], env=env)
        code = disc_id(disc)
        release = wii_release(disc)
        report_disc(release)
        run([sys.executable, tools / "add_game.py", disc, "--jobs", str(args.jobs)],
            cwd=work, env=env)
        image = work / "games" / (code + ".wrd")
        runner = work / "recomp/build/wii-recomp"
        if not image.is_file() or not runner.is_file():
            raise ValueError("Wii backend did not produce both the runner and packed disc")
        if args.app:
            name, controls, defaults = wii_packaging(wii_title_profile(code))
            return package(args.app, "wii", code, runner, image, brew, args.sideways, disc=release,
                           icon_source=disc / "files/opening.bnr",
                           title=window_title.format_title(name) if name else wii_window_title(source, code),
                           controls=controls, launch_defaults=defaults)
        print(f"Wii runner: {runner}")
        return image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("--update", type=Path, action="append", metavar="FOLDER",
                        help="overlay an extracted Wii U update (repeat to select the newest)")
    parser.add_argument("--inspect", action="store_true", help="identify the builder without compiling")
    parser.add_argument("--edge-sources", type=Path, help="Collect static RPX edges at listed block PCs")
    parser.add_argument("--edge-profile", type=Path, help="Use a matching raw edge file instead of collecting")
    parser.add_argument("--wiiu-fast", action="store_true",
                        help="opt in to native regions and shared Wii U app performance settings")
    profiles = parser.add_mutually_exclusive_group()
    profiles.add_argument("--wiiu-train", type=Path, metavar="DIR",
                          help="collect Clang IR profiles in a private directory")
    profiles.add_argument("--wiiu-profile", type=Path, metavar="FILE",
                          help="use a merged Clang IR profile for this Wii U build")
    parser.add_argument("--wiiu-thinlto", action="store_true",
                        help="opt in to ThinLTO for Wii U targets")
    parser.add_argument("--only-functions", type=Path, help="Wii U partial build from a list of guest addresses")
    parser.add_argument("--splash-extended", action="store_true",
                        help="bundle the expanded EU v0 Color Splash catalog and tiered prewarm priorities")
    parser.add_argument("--config", type=Path, help="Wii U TOML profile")
    parser.add_argument("--system-region", choices=CONSOLES, help="Wii U console default (game profile stays automatic)")
    parser.add_argument("--language", choices=LANGUAGES, help="Wii U console language default")
    parser.add_argument("--country-id", type=int, help="Wii U console country default (1-255)")
    parser.add_argument("--jobs", type=int, default=5)
    parser.add_argument("--app", type=Path, help="new local macOS app to create")
    parser.add_argument("--sideways", action="store_true", help="start a new Wii app profile with a sideways remote")
    args = parser.parse_args()
    os.umask(0o077)
    try:
        platform, source = identify(args.input.expanduser().resolve(strict=True))
        if args.splash_extended and (platform != "wiiu" or not args.app or args.inspect):
            parser.error("--splash-extended requires a Wii U app build")
        if args.country_id is not None and not 1 <= args.country_id <= 255:
            parser.error("--country-id must be between 1 and 255")
        if args.system_region or args.language or args.country_id:
            if platform == "wii" or not (args.app or args.inspect):
                parser.error("Wii U console settings require a Wii U input and --app or --inspect")
        view = None
        if args.update:
            if platform != "wiiu" or source.suffix.lower() != ".rpx":
                parser.error("--update requires an extracted Wii U game")
            if __package__:
                from .wiiu_folder_update import select_update
            else:
                from wiiu_folder_update import select_update
            view = select_update(source, args.update)
            platform, source = identify(view.executable)
            print(f"Update v{view.version} over title {view.title}", flush=True)
        print(f"{platform} builder selected for {source}", flush=True)
        if args.inspect:
            if platform == "wii":
                report_disc(wii_release(source))
                return
            if source.suffix.lower() == ".wua":
                tool = Path(os.getenv("WUA_TOOL") or archive_tool())
                if not tool.is_file():
                    print("WUA footer recognized. Set WUA_TOOL to a built nwiiu_wua to inspect "
                          "release metadata without compiling.")
                    return
                layers, meta, digest = native_archive.inspect(tool, source)
                print("Archive layers", *layers)
            else:
                digest = sha256(source)
                if not view:
                    rpx_metadata(source, digest)  # Reject standalone update-only inputs.
                meta = view.metadata if view else folder_metadata(source, strict=False)
            selection = with_console_defaults(select_release(digest, meta, args.config), args)
            describe_release(selection, meta, digest,
                             selection.profile == MP10 and args.only_functions is None)
            return
        if args.jobs < 1 or (args.sideways and not args.app):
            parser.error("Use positive --jobs and supply --app with --sideways")
        if args.app and (args.app.exists() or args.app.is_symlink() or args.app.suffix != ".app"):
            parser.error("Choose a new .app output path")
        if (platform == "wii" and (args.config or args.only_functions)) or (platform == "wiiu" and args.sideways):
            parser.error("--config and --only-functions are for Wii U, --sideways is for Wii")
        if platform != "wiiu" and (args.wiiu_train or args.wiiu_profile or args.wiiu_thinlto):
            parser.error("Profile and ThinLTO options require a Wii U input")
        if (args.edge_sources or args.edge_profile) and not args.wiiu_fast:
            parser.error("Edge training requires --wiiu-fast")
        if args.wiiu_fast and (platform != "wiiu" or not args.app):
            parser.error("--wiiu-fast packages Wii U runtime settings and requires a Wii U input and --app")
        if view:
            with locked(BUILD / "updates"):
                source = view.stage(BUILD / "updates")
            print(f"Effective game input: {source}", flush=True)
        brew = Path(subprocess.check_output(["brew", "--prefix"], text=True).strip())
        if platform == "wii":
            result = wii(source, args, brew)
        else:
            layers = None
            if source.suffix.lower() == ".wua":
                executable, layers, meta, digest = resolve_wua(
                    source, args.config, args.jobs, brew, args.only_functions)
                identity, identity_path = layers[0], None
            else:
                executable = source
                digest = sha256(executable)
                before = metadata_stamps(executable)
                metadata = rpx_metadata(executable, digest, strict=bool(args.app))
                identity, identity_path = metadata[1:] if metadata else (None, None)
                meta = view.metadata if view else folder_metadata(source, strict=True)
            selection = with_console_defaults(select_release(digest, meta, args.config), args)
            selected_config, title_id = selection.profile, selection.title_id
            if args.splash_extended and selected_config != COLOR_SPLASH:
                parser.error("--splash-extended requires the EU v0 Color Splash profile")
            mp10 = args.only_functions is None and selected_config == MP10
            key = describe_release(selection, meta, digest, mp10)
            release = release_record(selection, meta, digest, source)
            if not layers and release["xml"] != before:
                raise ValueError("Wii U metadata changed during inspection")
            result = wiiu(executable, selected_config, args.jobs, brew, args.only_functions,
                          fast=args.wiiu_fast, train=args.wiiu_train,
                          profile=args.wiiu_profile, thin=args.wiiu_thinlto,
                          title_id=title_id, edge_sources=args.edge_sources,
                          edge_profile=args.edge_profile)
            if args.app:
                if key != digest[:20]:
                    print(f"Default Wii U user folder: WiiU/{key}. Existing hash-based saves "
                          "stay in place. Set NWIIU_USER_DIR to select an existing user folder.")
                variant = packaged_variant(selected_config)
                bundled = variant and variant.preset
                result = package(args.app, "wiiu", key, result, source, brew, identity=identity,
                                 identity_path=identity_path, release=release, wua_layers=layers,
                                 fast_digest=digest if args.wiiu_fast else None, compatibility=mp10,
                                 fast_profile=selected_config, splash_extended=args.splash_extended,
                                 icon_source=source,
                                 title_config=selected_config if bundled else None,
                                 title=wiiu_window_title(selected_config, source, key))
        print(f"Local output: {result}")
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"Build stopped: {exc}\n")


if __name__ == "__main__":
    main()

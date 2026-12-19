#!/usr/bin/env python3
"""Build Wii and Wii U games locally on macOS (Python 3.11+)."""
import argparse
import fcntl
import hashlib
from contextlib import contextmanager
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

ROOT = Path(__file__).resolve().parents[1]
WII = ROOT / "backends/wii"
BUILD = ROOT / "build/dual"
MP10 = ROOT / "configs/mario-party-10-us.toml"
COLOR_SPLASH = ROOT / "configs/color-splash.toml"
TPHD_EU = ROOT / "configs/tphd-eu-v81.toml"
TPHD_US = ROOT / "configs/tphd-us-v81.toml"
TPHD_TITLE_IDS = {
    "tphd-us-v81.toml": "000500001019e500",
    "tphd-eu-v81.toml": "000500001019e600",
}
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


def selected_layer(source):
    layer = subprocess.check_output(
        [BUILD / "wua" / "nwiiu_wua", "base-layer", source], text=True).strip()
    if not re.fullmatch(r"[0-9a-fA-F]{16}_[vV][0-9]+", layer):
        raise ValueError("Invalid WUA layer")
    return layer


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
    if not pinned:
        return meta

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
    expected = TPHD_TITLE_IDS.get(config.name)
    if expected is None or target["title_id"] != expected:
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
    return config is not None and config.resolve() == COLOR_SPLASH.resolve()


def splash_target():
    target = profile_target(COLOR_SPLASH)
    if target["title_id"] != "000500001f600b00":
        raise ValueError(f"Invalid pinned Color Splash EU target in {COLOR_SPLASH}")
    return target


def bundled_target(config):
    return splash_target() if is_splash_profile(config) else tphd_target(config)


def wiiu_save_key(digest, title_id=None, profile=None):
    if title_id is not None:
        return title_save_key(title_id)
    if is_tphd_profile(profile) or is_splash_profile(profile):
        # A metadata-free RPX needs the explicitly selected region to keep the
        # identical USA/EU executable from sharing a save directory.
        return title_save_key(bundled_target(profile)["title_id"])
    return digest[:20]


def wiiu_profile(digest, config=None, title_id=None):
    # Explicit title profiles must match the pinned revision and any available
    # title metadata. Other explicit configs retain their existing override behavior.
    if config is None or is_splash_profile(config):
        target = splash_target()
        if digest == target["sha256"]:
            if title_id is not None and base_title_id(title_id) != target["title_id"]:
                raise ValueError(f"Color Splash EU does not match title ID {title_id}")
            return COLOR_SPLASH
        if config is not None or (title_id is not None and base_title_id(title_id) == target["title_id"]):
            raise ValueError("Color Splash EU requires the pinned v0 RPX revision for its LZ11 hook. "
                             "Use a custom --config for other revisions.")
    if config is not None:
        resolved = config.resolve()
        if resolved == MP10.resolve():
            if digest != profile_target(MP10)["sha256"]:
                raise ValueError("The Mario Party 10 USA profile requires the matching RPX revision")
            return MP10
        for profile in tphd_profiles():
            if resolved == profile.resolve():
                target = tphd_target(profile)
                if digest != target["sha256"]:
                    raise ValueError(f"The Twilight Princess HD profile {profile.name} requires its pinned RPX revision")
                if title_id is not None and base_title_id(title_id) != target["title_id"]:
                    raise ValueError(f"The Twilight Princess HD profile {profile.name} does not match title ID {title_id}")
                return profile
        return config

    if digest == profile_target(MP10)["sha256"]:
        return MP10

    # The EU and USA v81 releases share one RPX byte-for-byte. Only the base
    # title ID (metadata or the selected WUA layer) safely identifies the region.
    matching = []
    known_ids = set()
    for profile in tphd_profiles():
        if not profile.is_file():
            continue
        target = tphd_target(profile)
        known_ids.add(target["title_id"])
        if digest == target["sha256"]:
            matching.append((profile, target))
    if matching:
        if title_id is None:
            raise ValueError("This Twilight Princess HD RPX is shared by USA and EU; supply metadata or an explicit regional --config")
        title = base_title_id(title_id)
        for profile, target in matching:
            if title == target["title_id"]:
                return profile
        if title not in known_ids:
            raise ValueError(f"Twilight Princess HD v81 has no profile for title ID {title_id}; "
                             "provide matching title metadata or use a custom --config")
    return ROOT / "configs/generic.toml"


def resolve_wua(source, config, jobs, brew, functions=None):
    """Compile the small archive tool before selecting a profile by RPX digest."""
    work = BUILD / "wua"
    with locked(work):
        run(["cmake", "-S", ROOT, "-B", work, "-G", "Ninja",
             "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_PREFIX_PATH={brew}",
             f"-DOPENSSL_ROOT_DIR={brew}/opt/openssl@3", "-DNWIIU_WUA=ON"])
        run(["cmake", "--build", work, "--target", "nwiiu_wua", "-j", str(jobs)])

        layer = selected_layer(source)
        env = dict(os.environ, NWIIU_WUA_TITLE=layer)

        def extract(command):
            line = subprocess.check_output(
                [work / "nwiiu_wua", command, source], text=True, env=env)
            result = Path(line.removesuffix("\n"))
            if not result.is_absolute() or identify(result) != ("wiiu", result) or result.suffix.lower() != ".rpx":
                raise ValueError("The archive did not yield a valid Wii U executable")
            return result

        rpx = extract("extract-rpx")
        if functions is None and wiiu_profile(sha256(rpx), config, layer[:16]) == MP10:
            rpx = extract("extract-code")
        return rpx, layer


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
export VK_ICD_FILENAMES="@BREW@/etc/vulkan/icd.d/MoltenVK_icd.json"
if [[ -f "$bin/../Resources/controls.ini" && ! -e "$WII_RECOMP_CONTROLLERS" ]]; then
    cp -n "$bin/../Resources/controls.ini" "$WII_RECOMP_CONTROLLERS"
fi
exec "$bin/wii-recomp" "$bin/../Resources/@ID@.wrd" > "$data/latest.log" 2>&1
'''


# These are shared-runtime switches. The MP10 renderer has its own defaults.
# Keep app-specific saves, inputs, mute state and any FPS override independent.
DR_LUIGI_US = "04389300db14206433572e0e06384f0b03d57706679fda49a5192449ed2d3990"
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
            'fi',
        ))
        defaults.update(STARVE_GUARD_MS="24", TEX_SAMPLE_C="2",
                        TEX_ARRAY="1", RT_MIP="1", CUBE="1", TEX_SNORM="1", TEX_OFFSETS="1",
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
export NWIIU_SHADER_CACHE="${NWIIU_SHADER_CACHE-1}"
export NWIIU_SHADER_PREWARM="${NWIIU_SHADER_PREWARM-1}"
export NWIIU_SHADER_PREWARM_HOLD="${NWIIU_SHADER_PREWARM_HOLD-1}"
export NWIIU_WINDOW_TITLE="${NWIIU_WINDOW_TITLE-Paper Mario: Color Splash}"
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
for key in NWIIU_WUA_TITLE NWIIU_WUA_RPX; do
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
exec > "$data/latest.log" 2>&1
set --
# @WIIU_SETTINGS@
# @WIIU_PROFILE_SETTINGS@
exec "$bin/wiiu-native" "$rpx" --save-root "$data/saves" --window --max-instructions 18446744073709551615 "$@"
'''


def package_title_config(title_config, resources):
    """Bundle a pinned title config and its relative pipeline-list metadata."""
    title_config = title_config.resolve()
    if not title_config.is_file():
        raise ValueError(f"Cannot package missing Wii U title config: {title_config}")
    bundled_target(title_config)
    splash = is_splash_profile(title_config)
    if splash:
        shutil.copy2(title_config.parent / "color-splash/LICENSE", resources / "SplashComp-LICENSE.txt")
    packaged = resources / "configs" / title_config.name
    packaged.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(title_config, packaged)

    config = tomllib.loads(title_config.read_text())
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
        destination = resources / relative
        if not destination.resolve().is_relative_to(resources.resolve()):
            raise ValueError(f"Unsafe [shader_list].{key} path in {title_config}")
        if not source.is_file():
            raise ValueError(f"Cannot package missing shader-list metadata: {source}")
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
        if key == "signatures":
            variant_rules = source.with_suffix(".nwvr")
            if splash and not variant_rules.is_file():
                raise ValueError(f"Missing Color Splash shader variants: {variant_rules}")
            if variant_rules.is_file():
                shutil.copy2(variant_rules, destination.with_suffix(".nwvr"))
    return resources / "configs" / title_config.name


def package(app, platform, code, runner, source, brew, sideways=False, *,
            identity=None, identity_path=None, fast_digest=None, compatibility=False,
            title_config=None, fast_profile=None):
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
            shutil.copy2(source, res)
            shutil.copy2(WII / "LICENSE", res / "Wii-Recomp-LICENSE.txt")
            shutil.copy2(WII / "CREDITS.md", res / "Wii-Recomp-CREDITS.md")
        else:
            binary = mac / "wiiu-native"
            settings = (fast_launch_settings(fast_digest, compatibility=compatibility,
                                             profile=title_config or fast_profile) if fast_digest else "")
            launcher = WIIU_LAUNCH.replace("# @WIIU_SETTINGS@", settings)
            profile_settings = ""
            if title_config is not None:
                title_config = title_config.expanduser().resolve()
                bundled_config = package_title_config(title_config, res)
                config_name = bundled_config.name
                profile_digest = bundled_target(title_config)["sha256"]
                splash = is_splash_profile(title_config)
                preset = "color-splash-fast" if splash else "tphd"
                profile_settings = f'''if [[ "${{NWIIU_PROFILE+x}}" != x ]]; then
    export NWIIU_PROFILE={preset}
fi
if [[ "${{NWIIU_TITLE_CONFIG+x}}" != x ]]; then
    export NWIIU_TITLE_CONFIG="$bin/../Resources/configs/{config_name}"
fi
export NWIIU_SHADER_CACHE_DIR="${{NWIIU_SHADER_CACHE_DIR-$data/shaders/{profile_digest}}}"'''
                if splash:
                    profile_settings += "\n" + SPLASH_SETTINGS
                    if source.suffix.lower() != ".wua":
                        if sha256(source) != profile_digest:
                            raise ValueError("Color Splash RPX changed while building")
                        (res / "rpx.sha256").write_text(profile_digest + "\n")
            launcher = launcher.replace("# @WIIU_PROFILE_SETTINGS@", profile_settings)
            if "\n" in str(source):
                raise ValueError("Newlines in Wii U input paths are unsupported")
            (res / "input.txt").write_text(str(source.resolve()) + "\n")
            if source.suffix.lower() == ".wua":
                # Pin even implicit selections. The archive reader rejects a missing
                # base layer instead of picking another title at the same path.
                layer = selected_layer(source)
                if layer != identity or title_save_key(layer[:16]) != code:
                    raise ValueError("WUA title changed while building")
                for key, value in (("NWIIU_WUA_TITLE", layer),
                                   ("NWIIU_WUA_RPX", os.getenv("NWIIU_WUA_RPX", ""))):
                    if "\n" in value or "\r" in value:
                        raise ValueError(f"Invalid newline in {key}")
                    (res / key).write_text(value + "\n")
            elif code.startswith("title-"):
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
        shutil.copy2(runner, binary)
        if sideways:
            # SDL rotates the gamepad, while GLFW keyboard mappings are raw Wii buttons.
            (res / "controls.ini").write_text(
                "[player1]\nattachment = none\nsideways = yes\n\n[keys]\n"
                "up = left\ndown = right\nleft = down\nright = up\n"
                "one = 1\ntwo = 2\nshake = q\n")
        (contents / "Info.plist").write_bytes(plistlib.dumps(dict(
            CFBundleExecutable="Launch", CFBundleIdentifier=f"local.nwiiurecomp.{platform}.{code}",
            CFBundleName=app.stem, CFBundlePackageType="APPL", CFBundleVersion="1",
            NSHighResolutionCapable=True, NSBluetoothAlwaysUsageDescription="Connect Wii Remotes.")))
        script = mac / "Launch"
        script.write_text(launcher.replace("@ID@", code).replace("@BREW@", str(brew)))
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
        run([sys.executable, tools / "add_game.py", disc, "--jobs", str(args.jobs)],
            cwd=work, env=env)
        image = work / "games" / (code + ".wrd")
        runner = work / "recomp/build/wii-recomp"
        if not image.is_file() or not runner.is_file():
            raise ValueError("Wii backend did not produce both the runner and packed disc")
        if args.app:
            return package(args.app, "wii", code, runner, image, brew, args.sideways)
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
    parser.add_argument("--config", type=Path, help="Wii U TOML profile")
    parser.add_argument("--jobs", type=int, default=5)
    parser.add_argument("--app", type=Path, help="new local macOS app to create")
    parser.add_argument("--sideways", action="store_true", help="start a new Wii app profile with a sideways remote")
    args = parser.parse_args()
    os.umask(0o077)
    try:
        platform, source = identify(args.input.expanduser().resolve(strict=True))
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
            if platform == "wiiu" and source.suffix.lower() == ".wua":
                print("WUA footer recognized. The build selects the profile from the archived RPX.")
            elif platform == "wiiu":
                digest = sha256(source)
                metadata = None if view else rpx_metadata(source, digest)
                title_id = view.title if view else (metadata[0] if metadata else None)
                profile = wiiu_profile(digest, args.config, title_id)
                compat = profile.resolve() == MP10.resolve() and args.only_functions is None
                print(f"Profile {profile.name}, runtime {'MP10' if compat else 'shared'}")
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
            if source.suffix.lower() == ".wua":
                executable, identity = resolve_wua(
                    source, args.config, args.jobs, brew, args.only_functions)
                title_id = identity[:16]
                identity_path = None
                digest = sha256(executable)
            else:
                executable = source
                digest = sha256(executable)
                metadata = rpx_metadata(executable, digest, strict=bool(args.app))
                title_id = metadata[0] if metadata else None
                identity_path = metadata[2] if metadata else None
                if args.app:
                    identity = metadata[1] if metadata else None
            selected_config = wiiu_profile(digest, args.config, title_id)
            result = wiiu(executable, selected_config, args.jobs, brew, args.only_functions,
                          fast=args.wiiu_fast, train=args.wiiu_train,
                          profile=args.wiiu_profile, thin=args.wiiu_thinlto,
                          title_id=title_id, edge_sources=args.edge_sources,
                          edge_profile=args.edge_profile)
            if args.app:
                key = wiiu_save_key(digest, title_id, selected_config)
                if key != digest[:20]:
                    print(f"Default Wii U user folder: WiiU/{key}. Existing hash-based saves "
                          "stay in place. Set NWIIU_USER_DIR to select an existing user folder.")
                mp10 = args.only_functions is None and selected_config.resolve() == MP10.resolve()
                bundled = is_tphd_profile(selected_config) or is_splash_profile(selected_config)
                result = package(args.app, "wiiu", key, result, source, brew, identity=identity,
                                 identity_path=identity_path,
                                 fast_digest=digest if args.wiiu_fast else None, compatibility=mp10,
                                 fast_profile=selected_config,
                                 title_config=selected_config if bundled else None)
        print(f"Local output: {result}")
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"Build stopped: {exc}\n")


if __name__ == "__main__":
    main()

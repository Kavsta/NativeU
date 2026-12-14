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
    path = source.parent.parent / "meta" / "meta.xml"
    if source.parent.name.lower() != "code" or not path.is_file():
        return digest[:20], None
    data = path.read_bytes()
    try:
        xml = ET.fromstring(data)
    except ET.ParseError as exc:
        raise ValueError(f"Malformed title metadata in {path}") from exc
    ids = xml.findall("./title_id")
    if len(ids) != 1:
        raise ValueError(f"Expected exactly one title_id in {path}")
    return title_save_key((ids[0].text or "").strip()), hashlib.sha256(data).hexdigest()


def title_save_key(title):
    if not re.fullmatch(r"[0-9a-fA-F]{16}", title):
        raise ValueError("Invalid Wii U title ID")
    title = title.lower()
    if title.startswith("0005000e"):
        title = "00050000" + title[8:]
    return "title-" + title


def wiiu_profile(digest, config=None):
    # An explicit generic/custom profile takes precedence over automatic routing.
    if config is not None and config.resolve() != MP10:
        return config
    if digest == tomllib.loads(MP10.read_text())["target"]["sha256"]:
        return MP10
    if config is not None:
        raise ValueError("The Mario Party 10 USA profile requires the matching RPX revision")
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
        if functions is None and wiiu_profile(sha256(rpx), config) == MP10:
            rpx = extract("extract-code")
        return rpx, layer


def wiiu(source, config, jobs, brew, functions=None, *, fast=False,
         train=None, profile=None, thin=False):
    digest = sha256(source)
    config = wiiu_profile(digest, config)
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
    if os.environ.get("NWIIU_CHAIN_LEAVES") == "1":
        fingerprint.append("chain-leaves-v1")
    if os.environ.get("NWIIU_COPY_LOOPS") == "1":
        fingerprint.append("counted-copy-v1")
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
                            fast=fast, extra_flags=extra_flags)


def compile_wiiu(work, source, config, jobs, brew, functions, *, fast=False, extra_flags=()):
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
    if not (generated / "program.cmake").is_file() or not stamp.exists() or stamp.read_text() != digest:
        extra = ["--only-functions", functions] if functions else []
        options = ["--chain-blocks"] if mp10 else []
        if fast and mp10 and os.environ.get("NWIIU_CHAIN_LEAVES") == "1":
            options.append("--batch-accounting")
        if fast and not mp10:
            options = ["--chain-blocks", "--batch-accounting", "--lean-guard"]
        env = dict(os.environ, NWIIU_NATIVE_REGIONS="1") if fast else None
        run([generator, *options, "--config", config, *extra, source, generated], env=env)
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


def fast_launch_settings(digest, *, compatibility=False):
    """Emit only trusted constants into the app. Never interpolate a path into shell code."""
    if not re.fullmatch(r"[0-9a-f]{64}", digest):
        raise ValueError("Expected an RPX SHA-256")
    if compatibility:
        return "\n".join(f'export NWIIU_{key}="${{NWIIU_{key}-{value}}}"'
                         for key, value in COMPAT_FAST_DEFAULTS.items())
    defaults = FAST_DEFAULTS.copy()
    if digest == DR_LUIGI_US:
        defaults.update(STARVE_GUARD_MS="24", SYSTEM_REGION="2", COUNTRY_ID="49")
    lines = [f'export NWIIU_{key}="${{NWIIU_{key}-{value}}}"'
             for key, value in defaults.items()]
    lines.append('export NWIIU_SHADER_CACHE_DIR="${NWIIU_SHADER_CACHE_DIR-$data/shaders/'
                 + digest + '}"')
    return "\n".join(lines)


WIIU_LAUNCH = r'''#!/bin/bash
set -eu
umask 077
bin="$(cd "$(dirname "$0")" && pwd)"
IFS= read -r rpx < "$bin/../Resources/input.txt"
if [[ ! -f "$rpx" ]]; then
    echo "Missing game input: $rpx"
    exit 1
fi
if [[ -f "$bin/../Resources/meta.sha256" ]]; then
    IFS= read -r expected < "$bin/../Resources/meta.sha256"
    meta="$(dirname "$rpx")/../meta/meta.xml"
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
# @WIIU_SETTINGS@
exec "$bin/wiiu-native" "$rpx" --save-root "$data/saves" --window --max-instructions 18446744073709551615
'''


def package(app, platform, code, runner, source, brew, sideways=False, *,
            identity=None, fast_digest=None, compatibility=False):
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
            settings = (fast_launch_settings(fast_digest, compatibility=compatibility)
                        if fast_digest else "")
            launcher = WIIU_LAUNCH.replace("# @WIIU_SETTINGS@", settings)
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
                key, metadata = rpx_identity(source.resolve(), "")
                if key != code or metadata != identity:
                    raise ValueError("Wii U title changed while building")
                (res / "meta.sha256").write_text(metadata + "\n")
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
    parser.add_argument("--inspect", action="store_true", help="identify the builder without compiling")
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
        print(f"{platform} builder selected for {source}", flush=True)
        if args.inspect:
            if platform == "wiiu" and source.suffix.lower() == ".wua":
                print("WUA footer recognized. The build selects the profile from the archived RPX.")
            elif platform == "wiiu":
                profile = wiiu_profile(sha256(source), args.config)
                compat = profile == MP10 and args.only_functions is None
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
        if args.wiiu_fast and (platform != "wiiu" or not args.app):
            parser.error("--wiiu-fast packages Wii U runtime settings and requires a Wii U input and --app")
        brew = Path(subprocess.check_output(["brew", "--prefix"], text=True).strip())
        if platform == "wii":
            result = wii(source, args, brew)
        else:
            if source.suffix.lower() == ".wua":
                executable, identity = resolve_wua(
                    source, args.config, args.jobs, brew, args.only_functions)
                key = title_save_key(identity[:16])
            else:
                executable = source
                if args.app:
                    key, identity = rpx_identity(source, sha256(source))
            result = wiiu(executable, args.config, args.jobs, brew, args.only_functions,
                          fast=args.wiiu_fast, train=args.wiiu_train,
                          profile=args.wiiu_profile, thin=args.wiiu_thinlto)
            if args.app:
                digest = sha256(executable)
                if key != digest[:20]:
                    print(f"Default Wii U user folder: WiiU/{key}. Existing hash-based saves "
                          "stay in place. Set NWIIU_USER_DIR to select an existing user folder.")
                mp10 = args.only_functions is None and wiiu_profile(digest, args.config) == MP10
                result = package(args.app, "wiiu", key, result, source, brew, identity=identity,
                                 fast_digest=digest if args.wiiu_fast else None, compatibility=mp10)
        print(f"Local output: {result}")
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"Build stopped: {exc}\n")


if __name__ == "__main__":
    main()

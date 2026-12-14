# Building the Wii U recompiler: `tools/wiiu_build.sh`

For local Wii or Wii U app builds, use the [dual-platform builder](dual-native-build.md). This guide covers the dedicated Wii U build and deployment workflow for Color Splash, Twilight Princess HD and Wind Waker HD.

For a clean local build, run `tools/fresh-build-check.sh <repository> <branch> <new-directory>`.
Set `WWHD_RPX` or `TPHD_RPX` to the absolute path to a matching EU executable to also compile the corresponding runner.
For Color Splash, set `PM_RPX` and `PM_CONFIG` to the executable and the companion project's profile.
Keep dumps and saves outside the source checkout.

## Generate a native runner locally

Build the [host tools](../README.md#build-the-host-tools) first and install SDL3.
Run these commands from the repository root for Wind Waker HD EU v0.

```sh
rpx=/path/to/code/cking.rpx
./build/nWiiURecomp/nwiiu-recompile --config configs/wwhd-eu-v0.toml \
  "$rpx" "$PWD/build/export/wwhd"
cmake -S . -B build/wwhd -DCMAKE_BUILD_TYPE=Release \
  -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" \
  -DCMAKE_PREFIX_PATH="$(brew --prefix)" \
  -DNWIIU_GENERATED_PROGRAM="$PWD/build/export/wwhd" -DNWIIU_GENERATED_PREFIX=wwhd
cmake --build build/wwhd --target wwhd-native -j4
NWIIU_PROFILE=wwhd-fast ./build/wwhd/wwhd-native "$rpx" \
  --save-root "$HOME/nwiiu-saves/wwhd" --window
```

For Twilight Princess HD EU v81, use `code/Zelda.rpx`, the config
`configs/tphd-eu-v81.toml`, the prefix `tphd`, and `NWIIU_PROFILE=tphd`.
Set `NWIIU_TITLE_CONFIG` to the matching TOML when running a standalone binary.
For USA v81, use the [dual-platform builder](dual-native-build.md#twilight-princess-hd) with the complete US folder. Its app launcher selects the matching profile automatically.

## What it does

1. Resolves a commit of this repo (`--ref`, default HEAD; the committed tree is built, not the working tree) and computes the sha256 manifest of its tree.
2. Fetches the build Mac's current source manifest and sends ONLY the added/modified files as one zstd tar overlay (a few KB to a few MB).
   Every member and the whole resulting tree are verified against the manifest on the build Mac (drift = hard failure). Untouched files keep their
   mtime, so ninja/make rebuild exactly what changed. Files deleted upstream are listed as stale and left alone (`--prune` removes them).
3. Runs, detached and under ONE flock (a second build is refused with the holder's name; a dead holder never leaves a stale lock):
   shard-identity check -> apply -> configure (first time only) -> tools build -> ctest (set below) -> native runner build -> `strip -x` in place ->
   sha256 -> `state/<title>.last` + `logs/index.tsv`.
4. `--ship` (or `ship TITLE`) streams the stripped binary b2 -> laptop -> box 3 (gzip, box 3 has no zstd) as `bin/<title>-native-<sha8>` and only
   writes `<name>.verified` after the sha256 on box 3 matches.

## Shard identity (the expensive thing)

A title's shard objects (3000-5000 TUs, 20+ minutes) depend on the export and on the runtime headers that generated shard code includes
(derived from the `#include \"runtime/...\"` strings the generator emits, plus their closure: executor.h, execution_image.h, cpu_context.h,
memory.h, patch_guard.h, ppc_semantics*.h, batch_accounting.h, block_chain.h, env_cache.h, ...). The tool hashes exactly that plus an export
fingerprint (`genid`). The fingerprint hashes the relative paths and bytes of the exported files, so a same-size edit changes the fingerprint.
When the recorded generator or analyzer source hash changes, regenerate the export for the selected commit and pass `--export-current` on the next
native build. A tools-only build leaves the recorded native identity alone. When the shard identity changes, pass `--allow-shard-rebuild`
to rebuild the existing object directory.

## Build-Mac layout (`$HOME/wiiu/wb`, override with `WB_ROOT`)

    bin/<sha8>/wiiu_build.sh, wiiu_build_helper.py   content-addressed install (never overwritten; `install` is automatic)
    src/                      shared source tree for new-style titles (fresh)       state/<title>.conf  SRC TOOLS NATIVE EXPORT of the title
    build/tools/              ONE tools+tests build (ctest runs here)               state/<title>.gen   recorded shard identity
    build/<title>/            ONE native build per title (shard objects live here)  state/<title>.last  last result (sha256, size, times)
    export/<export>/          the generated program of the title (program.cmake + shards), put there by the export step
    logs/<job>.log + .tools/.ctest/.native.log, logs/index.tsv        lock (flock file)        STOP (create it to make the next phase abort)
    in/<job>.ov.tar           the overlay of each job (a few KB to MB)

Existing trees are reused, not copied: `tools/wiiu_build.sh adopt TITLE --src DIR [--tools DIR --native DIR --export DIR]` registers an already
configured tree (CMake build dirs cannot be moved, so adopt it where it is).

## Install on a new build Mac

Needs `cmake`, `ninja`, `zstd`, `python3`, `openssl@3`, `shaderc` (Homebrew) and `git` is NOT needed there. Nothing to do by hand: set
`WB_B2="-p PORT user@host"` on the laptop and run `tools/wiiu_build.sh install` (copies the two files into `$HOME/wiiu/wb/bin/<sha8>/`).
Box 3 only needs `gzip`, `shasum` and free disk (its floor is `WB_FLOOR3_GB`, default 9).

## How to build (for agent briefs)

    export WB_B2="-p PORT user@host" WB_BOX3="-p PORT user@host"     # values are in the workspace notes, not in the repo
    tools/wiiu_build.sh status                                       # lock holder, disk, per-title tree/identity/last result
    tools/wiiu_build.sh build wwhd --ref HEAD --tests pm --ship      # overlay + incremental build + pm gates + strip + ship to box 3
    tools/wiiu_build.sh build pm --ref <commit> --tests full         # full ctest before you report green
    tools/wiiu_build.sh build tphd --tests none --no-native          # tools only
    tools/wiiu_build.sh build wwhd --detach  &&  tools/wiiu_build.sh wait <JOB>   # when your own ssh may drop

Test sets: `full` (everything), `pm` (PM gates + renderer/shader/profile suites), `quick` (profile/list/gate scripts, ~1 s), `none`, `re:REGEX`.
Quiet window: while `$HOME/wiiu/QUIET` exists on the build Mac (a perf run owns the box; put the owner and reason inside) every build job waits before touching anything (exit 13 after `WB_QUIET_WAIT` s, default 3600). Remove the file when done.
Exit codes: 0 ok, 3 STOP/refused paths, 4 lock busy, 5 disk guard, 6 shard identity changed, 7 overlay verify failed, 8 configure, 9 build, 10 tests,
11 export missing, 12 native build, 13 quiet window did not end, 14 generated export needs refresh. Never build by hand in these trees; do not make private copies of the source or build trees; to stop a
running job create `$HOME/wiiu/wb/STOP`.

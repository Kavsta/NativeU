# Building the Wii U recompiler: `tools/wiiu_build.sh`

For local Wii or Wii U app builds, use the [dual-platform builder](dual-native-build.md). This guide covers the dedicated incremental Wii U build workflow on a remote build Mac (any title with a `configs/<title>.toml` profile; Color Splash, Twilight Princess HD and Wind Waker HD keep the short names `pm`, `tphd`, `wwhd`).

For a clean local build, run `tools/fresh-build-check.sh <repository> <branch> <new-directory>`.
Set `WWHD_RPX` or `TPHD_RPX` to the absolute path to a matching EU executable to also compile the corresponding runner.
For Color Splash EU v0, set `PM_RPX` to the matching executable and `PM_CONFIG` to the absolute path of `configs/color-splash.toml`.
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
4. `--ship` (or `ship TITLE`) publishes the stripped binary on the build Mac itself (the build Mac is also the run Mac) as
   `$HOME/wiiu/bin/<title>-native-<sha8>` (APFS clone, `WB_BIN` overrides the dir) and only writes `<name>.verified` after its SHA-256 matches the build record. Running `ship` again checks both the existing binary and its marker. A mismatch stops publication. Inspect the build record and use a fresh `WB_BIN` directory if you need to preserve a previous output.
5. Titles are data: `register TITLE --config configs/X.toml --rpx /path/on/build-mac/code/X.rpx` records the profile and the RPX (game data never
   leaves the build Mac). The CMake target is `<target_prefix>-native` from the profile. With an RPX registered, a native build generates the export
   on the build Mac when it is missing (or with `--regen-export`, e.g. after generator changes) and then runs the shard-identity checks against it.
   `--genopts` / `--genenv` pass generator flags (for example `"--chain-blocks --batch-accounting --lean-guard"` + `NWIIU_NATIVE_REGIONS=1`, which is
   what `native_build.py --wiiu-fast` uses).

## Shard identity (the expensive thing)

A title's shard objects (3000-6000 TUs, 20-30 minutes) depend on the export and on the **shard ABI headers**: the 21 runtime headers
listed in `cmake/NwiiuGenerated.cmake` (`NWIIU_SHARD_ABI_HEADERS`: shard_abi.h, cpu_context.h, memory.h, ppc_semantics*.h, block_chain.h,
patch_guard.h, pinned_args.h, the access headers, ...). Generated shards include `runtime/shard_abi.h`, not `runtime/executor.h`; only the
registry (one unit) sees the executor. CMake compiles shards against build-tree copies of the listed headers (`<build>/shard_abi`,
copy-if-different), so a header that returns with the same bytes after another ref passed through the shared source tree does not rebuild
them, and an edit to any other runtime header (executor.h, machine.h, the renderer) rebuilds runtime units only. An edit of a listed header
rebuilds every shard: keep the list short (`nwiiu_shard_abi_list_test` fails when it differs from the include closure). The tool hashes the
listed headers plus an export fingerprint (`genid`); trees without the list fall back to the generator's emitted includes and their closure. The fingerprint hashes the relative paths and bytes of the exported files, so a same-size edit changes the fingerprint.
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

Needs `cmake`, `ninja`, `zstd`, `python3`, `openssl@3`, `shaderc`, `sdl3` (Homebrew); `git` is NOT needed there. Nothing to do by hand: set
`WB_HOST="-p PORT user@host"` (or an ssh alias) on the laptop and run `tools/wiiu_build.sh install` (copies the two files into `$HOME/$WB_ROOT/bin/<sha8>/`).
Several build Macs can be used side by side; each has its own trees, lock and state (`WB_HOST` picks one). The old `WB_B2` name still works.

## How to build (for agent briefs)

    export WB_HOST="-p PORT user@host"                               # values are in the workspace notes, not in the repo (WB_ROOT is forwarded)
    tools/wiiu_build.sh status                                       # lock holder, disk, per-title tree/identity/last result
    tools/wiiu_build.sh register newgame --config configs/newgame-eu-v1.toml --rpx "/Users/me/Games/newgame/code/x.rpx"
    tools/wiiu_build.sh build newgame --tests quick --ship           # export (first time) + tools + native + strip + publish wiiu/bin/newgame-native-SHA8
    tools/wiiu_build.sh build wwhd --ref HEAD --tests pm --ship      # overlay + incremental build + pm gates + strip + publish
    tools/wiiu_build.sh build pm --ref <commit> --tests full         # full ctest before you report green
    tools/wiiu_build.sh build tphd --tests none --no-native          # tools only
    tools/wiiu_build.sh build wwhd --detach  &&  tools/wiiu_build.sh wait <JOB>   # when your own ssh may drop

Test sets: `full` (everything), `pm` (PM gates + renderer/shader/profile suites), `quick` (profile/list/gate scripts, ~1 s), `none`, `re:REGEX`.
Quiet window: while `$HOME/wiiu/QUIET` exists on the build Mac (a perf run owns the box; put the owner and reason inside) every build job waits before touching anything (exit 13 after `WB_QUIET_WAIT` s, default 3600). Remove the file when done.
Exit codes: 0 ok, 3 STOP/refused paths, 4 lock busy, 5 disk guard, 6 shard identity changed, 7 overlay verify failed, 8 configure, 9 build, 10 tests,
11 export missing, 12 native build, 13 quiet window did not end, 14 generated export needs refresh. Never build by hand in these trees; do not make private copies of the source or build trees; to stop a
running job create `$HOME/wiiu/wb/STOP`.

## Checking a run

`tools/smoke_all.sh` prints a health summary for each runner log. To review a saved log separately, run `python3 tools/run_health.py /path/to/runner.log`. Compare the same revision, save and input route. Inspect warnings, live pipeline builds and missing calls before drawing conclusions from the FPS figure. A clean log alone cannot verify the picture or controls.

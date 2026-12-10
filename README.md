# WiiURecompMac

An early-stage framework for native macOS ports of Wii U games. This repository now includes the first source snapshot of the analyzer, PowerPC recompiler, runtime foundations, per-game profile support, build setup, and shader inspection tools developed in the companion Paper Mario: Color Splash project.

The framework provides command-line tools and a runtime for generated runners.
The companion [Color Splash prerelease](https://github.com/Kavsta/Paper-Mario-Color-Splash-Recomp/releases/tag/v0.1.0-rc.1)
has verified native gameplay on Apple silicon. Framework builds and per-title
gameplay each have their own verification status.

## Target Macs and game data

The intended hardware range is Apple Silicon from M1 Air through M6 Max. Every model and macOS release still needs its own measured compatibility record.

Users provide their own Wii U dump, including `code`, `content`, and `meta`, and their own `keys.txt`. The planned app should look under `~/WiiURecomp` by default and allow separate, pasteable paths for the game folder and key file. This repository contains no game dump or keys. Keep those files, extracted game assets, generated game code, and local run logs out of version control.

## What is included

- `nWiiUAnalyzer/`: RPX/RPL parsing, relocation handling, executable analysis, manifests, and profile parsing.
- `nWiiURecomp/`: PowerPC-to-C++ generation, generated-project support, command-line tools, and shader-container inspection/extraction.
- `nWiiURuntime/`: guest memory, Espresso execution, Cafe OS services, GX2/Latte support, and runtime support code.
- `configs/`: an unpinned profile template and region-specific Zelda profiles.
- First-party tests alongside the analyzer, recompiler, and runtime sources.

The snapshot was copied from `Kavsta/Paper-Mario-Color-Splash-Recomp` at commit `551aa70`. The original Color Splash repository was left intact. The copied runtime still contains WWHD-era defaults and renderer code; use an explicit game profile and treat renderer, video, and title-specific behavior as experimental until independently checked.

## Build the host tools

Install CMake, a C++20 compiler, OpenSSL, zlib, pkg-config, and shaderc. On macOS with Homebrew:

```sh
brew install cmake pkgconf openssl@3 zlib shaderc
export PKG_CONFIG_PATH="$(brew --prefix shaderc)/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" \
  -DCMAKE_PREFIX_PATH="$(brew --prefix)"
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

This builds the analyzer, recompiler, runtime library, and test executables. It does not include a game executable or game data. A generated native game runner additionally needs SDL3 and Vulkan/MoltenVK.

Start with the generic profile when analyzing or recompiling an unidentified title:

```sh
./build/nWiiUAnalyzer/nwiiu-analyze --config configs/generic.toml \
  /path/to/code/game.rpx build/game-manifest.json
./build/nWiiURecomp/nwiiu-recompile --config configs/generic.toml \
  /path/to/code/game.rpx /absolute/path/to/generated-game
```

The command-line tools can also inspect or extract supported shader containers. See their `--help` output and source tests for currently supported formats.

The shared renderer lives in `runtime/wiiu_renderer.h` and uses the GPU backend
in `runtime/wiiu_gpu.h`. If an existing generated runner still includes the old
renderer header, regenerate its source with the updated `nwiiu-recompile` before
building it again.

## Shared runtime updates

- Cafe `lzma920` dictionary imports decode LZMA and LZMA2 streams using Igor
  Pavlov's public-domain SDK 9.20. The framework preserves the dictionary
  position and reports the input consumed by each decode call.
  [Companion source commit](https://github.com/Kavsta/Paper-Mario-Color-Splash-Recomp/commit/039fd4c)
- GX2 reads integer arguments beyond the eight register arguments from the
  slots immediately after the Cafe stack linkage words. Display lists capture
  and replay the same slots. The Latte translator sizes its execution-mask
  stack for shaders with deeper nesting.
  [Companion source commit](https://github.com/Kavsta/Paper-Mario-Color-Splash-Recomp/commit/203ec86)

## Framework and Zelda profiles

`main` integrates the shared runtime and both Zelda profiles from
[computerguy526's WiiURecompMac fork](https://github.com/computerguy526/WiiURecompMac/branches).
The checked-in profiles apply to these specific game builds.

| Build | Configuration and bring-up notes |
|---|---|
| Twilight Princess HD EU v81 | [Profile](configs/tphd-eu-v81.toml) · [Bring-up notes](docs/games/tphd-bringup.md) |
| Wind Waker HD EU v0 | [Profile](configs/wwhd-eu-v0.toml) · [Bring-up notes](docs/games/wwhd-bringup.md) |

Both profiles carry smoke route inputs and pipeline lists. The lists store
hashes, vertex input layouts, and pipeline state. The runtime resolves
shaders from the player's own dump. Each profile records the source of its
metadata and the tests reported by the branch author.

The [environment reference](docs/env.md), [builder guide](docs/wiiu-build.md),
and [shader-list guide](docs/games/bringup-shader-list.md) cover the shared tools.
The native Color Splash profile and game-specific data live in
[SplashComp](https://github.com/Kavsta/SplashComp).

## Controls

Every generated native runner with a macOS game window has a **Controls** menu.
Choose **Controls → Configure…**, select an input source or SDL device, then
click a binding and press a key, controller button, or stick direction. The
same bindings are available to each game that reads the Wii U GamePad.
Games that require a separate Wii Remote channel still need support for that
channel in the runtime.

The shared defaults are **A = Enter or Space**, **B = Escape**, **X = T**,
**Y = Y**, and **Plus = P**. **WASD** controls the left stick, **IJKL** the
right stick, and the arrow keys the D-pad. The mouse or trackpad can touch
the GamePad display.

**Controls → Edit Bindings File…** opens
`~/Library/Application Support/nWiiURecomp/controls.ini`. After saving, choose
**Reload Bindings** to apply changes while the game is running. For a separate
bindings file per game, set `NWIIU_INPUT_CONFIG` to the desired path in the
game launcher. `NWIIU_CONTROLLER_MAPPINGS` still accepts SDL device definitions.

## Display and audio

The TV picture stays 16:9 in fullscreen and adds black bars where needed.

On macOS, choose **Audio → Mute** in a generated windowed runner’s menu bar.
The checkmark shows whether the game’s audio is muted.

## Historical compatibility baseline

These results predate the shared runtime updates. Record each item separately
for each framework build, game and Mac model:

| Check | Wind Waker HD EU v0 | Paper Mario: Color Splash |
|---|---|---|
| Profile / executable analysis | Validated baseline profile | Profile exists; native project builds |
| Native launch / title screen | Cemu-derived port is the established playable baseline | Coherent title-screen art recorded |
| First controllable gameplay | Record a reproducible checkpoint before claiming full support | Not verified; last recorded run stalled after title input |
| Main rendering | Baseline for WWHD; broader GX2 coverage needs feature-level evidence | Blocked after title transition by unbound pixel uniform block in GX2/PM4 path |
| Video | Needs a dedicated pass record | 607 frames decoded; visible playback not verified |
| Audio / input / save and reload | Needs dedicated pass records | Audio and save/reload not verified; reliable gameplay input not verified |
| Mac and macOS coverage | Record exact hardware and OS | Development Mac only; wider coverage unestablished |

Collaborator reports of shader caching, hardware video decoding, renderer optimizations, direct Metal, and a Wind Waker title-screen boot remain unverified here until committed, reviewed, and reproduced.

## Next stages

1. Reproduce a post-title gameplay checkpoint on a generated framework runner.
2. Review reusable fixes from later Color Splash releases using [the framework handoff](COLOR_SPLASH_FRAMEWORK_HANDOFF.md).
3. Separate per-game identity, addresses, hooks, and quirks into profiles.
4. Build the macOS setup flow around user-selected game and key paths.
5. Validate multiple games and Apple Silicon configurations before making compatibility claims.

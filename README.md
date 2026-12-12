# WiiURecompMac

An experimental PowerPC recompiler for **Wii and Wii U on Apple silicon**. One command selects the backend, builds a native macOS runner and packages a local app from your own game files. Both backends ship in this repository.

[Build guide](docs/dual-native-build.md) · [Compatibility checks](docs/dual-native-build.md#verification) · [Controls](#controls) · [Wii backend credits](backends/wii/CREDITS.md)

## Build either platform

Install Xcode Command Line Tools, Homebrew and Python 3.11 or later. From the repository root, install the [build dependencies](docs/dual-native-build.md#setup), then run the command for your game. Choose an unused app name.

```sh
# Wii game played with a sideways Wii Remote
python3 tools/native_build.py "/path/to/game.rvz" --app "$HOME/Applications/My Wii Game.app" --sideways

# Wii U game with an extracted code/ directory
python3 tools/native_build.py "/path/to/Wii U dump" --app "$HOME/Applications/My Wii U Game.app"
```

| Platform | Input | What the app needs at launch |
|---|---|---|
| Wii | RVZ, ISO, WBFS or extracted disc | The app contains the packed disc. |
| Wii U | Extracted game folder, RPX or [decrypted WUA](docs/dual-native-build.md#wii-u-archives) | Keep the original folder or archive at the same path. |

Both apps use local Homebrew libraries. Add `--inspect` to check the input type without building. Keep dumps, keys, generated code, saves and app bundles private.

## Compatibility

The Wii build reached the World 1-1 map in **New Super Mario Bros. Wii** (USA revision 2, RVZ) with corrected terrain lighting. ISO and WBFS have format checks only.

The Wii U build ran a fully translated test program. The matching US **Mario Party 10** executable automatically selects an experimental Metal profile. It reached Mushroom Park and accepted Wii Remote input. Rendering and speed still need work. See the [verification notes](docs/dual-native-build.md#verification) for the exact scope and the [Wii U profiles](#framework-and-zelda-profiles) for revision-specific work.

## What is included

- `tools/native_build.py` routes builds, isolates their output and packages local macOS apps.
- [`backends/wii/`](backends/wii/INTEGRATION.md) contains the Wii runtime, translator and disc tools from Zontex/wii-recomp, with its GPL-3.0-or-later licence and credits.
- `nWiiUAnalyzer/`: RPX/RPL parsing, relocation handling, executable analysis, manifests, and profile parsing.
- `nWiiURecomp/`: PowerPC-to-C++ generation, generated-project support, command-line tools, and shader-container inspection/extraction.
- `nWiiURuntime/`: guest memory, Espresso execution, Cafe OS services, GX2/Latte support, and runtime support code.
- `configs/`: an unpinned profile template and region-specific Zelda profiles.
- First-party tests alongside the analyzer, recompiler, and runtime sources.

The Wii backend comes from [Zontex/wii-recomp](https://github.com/Zontex/wii-recomp). Its [licence](backends/wii/LICENSE), [credits](backends/wii/CREDITS.md) and [local modifications](backends/wii/INTEGRATION.md) are included. The Wii U framework started from [SplashComp at 551aa70](https://github.com/Kavsta/SplashComp/commit/551aa70).

## Build the host tools

To develop the Wii U analyzer and recompiler directly, use a C++20 compiler and the following Homebrew dependencies.

```sh
brew install cmake pkgconf openssl@3 zlib shaderc sdl3
export PKG_CONFIG_PATH="$(brew --prefix shaderc)/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" \
  -DCMAKE_PREFIX_PATH="$(brew --prefix)"
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

This builds the analyzer, recompiler, runtime library, and test executables. It does not include a game executable or game data. A generated native game runner additionally needs SDL3 and Vulkan/MoltenVK.

The generic profile is a starting point for analyzing or recompiling an unidentified Wii U title.

```sh
./build/nWiiUAnalyzer/nwiiu-analyze --config configs/generic.toml \
  /path/to/code/game.rpx build/game-manifest.json
./build/nWiiURecomp/nwiiu-recompile --config configs/generic.toml \
  /path/to/code/game.rpx /absolute/path/to/generated-game
```

The command-line tools can also inspect or extract supported shader containers. See their `--help` output and source tests for currently supported formats.

The [Wii U renderer](nWiiURuntime/include/runtime/wiiu_renderer.h) uses the
[Wii U GPU backend](nWiiURuntime/include/runtime/wiiu_gpu.h). If an existing generated runner still includes the old
renderer header, regenerate its source with the updated `nwiiu-recompile` before
building it again.

## Wii U runtime updates

- The MEM2 heap now starts after the last occupied RPX page when a large data section extends past the default heap address.

- Cafe `lzma920` dictionary imports decode LZMA and LZMA2 streams using Igor
  Pavlov's public-domain SDK 9.20. The framework preserves the dictionary
  position and reports the input consumed by each decode call.
  [Companion source commit](https://github.com/Kavsta/SplashComp/commit/039fd4c)
- GX2 reads integer arguments beyond the eight register arguments from the
  slots immediately after the Cafe stack linkage words. Display lists capture
  and replay the same slots. The Latte translator sizes its execution-mask
  stack for shaders with deeper nesting.
  [Companion source commit](https://github.com/Kavsta/SplashComp/commit/203ec86)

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

Wii apps use the Wii backend’s controller settings in `controllers.ini`. See [Wii controls and sideways mode](docs/dual-native-build.md#wii).

Generated Wii U runners with a macOS game window have a **Controls** menu.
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

## Wii U display and audio

The TV picture stays 16:9 in fullscreen and adds black bars where needed.

On macOS, choose **Audio → Mute** in a generated windowed runner’s menu bar.
The checkmark shows whether the game’s audio is muted.

## Earlier Wii U work

The [historical compatibility baseline](docs/games/historical-baseline.md) records the original framework tests. The [framework handoff](COLOR_SPLASH_FRAMEWORK_HANDOFF.md) tracks work shared with SplashComp.

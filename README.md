# NativeU

> **January Switch and Mac integration** · See the six title profiles and build steps in [docs/best-0101.md](docs/best-0101.md). This integration has no binaries, packs or game data.

![NativeU — Wii U Recompilation](.github/branding/banner.png)

> **Switch 1** · [Backend source](backends/switch-swhd/) · [Woolly World](backends/switch-swhd/#yoshis-woolly-world) · [Color Splash EU](backends/switch-pmcs/) · [Hardware results](backends/switch-pmcs/docs/FOUNTAIN-RETEST.md#shared-backend-hardware-comparison)
>
> **Switch settings** · New [Color Splash profiles](backends/switch-pmcs/docs/PLAYER.md) use `NATIVEU_FPS=1` for the overlay and `NATIVEU_FPS=0` to disable it. Older binaries still need `WWHD_FPS`. [Wii on Switch](backends/wii/docs/switch.md#the-card) uses the separate `NATIVEU_WII_` prefix. Updated loaders accept existing profiles. Keep only one spelling per setting.

> Color Splash EU played its opening movie with sound on Switch 1. The [native 720p fountain comparison](backends/switch-pmcs/docs/CPU-SUBMISSION.md) measured **25.69 FPS at stock clocks** with the optional upload worker, versus **23.91 FPS** without it. At **1,581 MHz CPU / 384 MHz GPU**, two 63-second fountain samples each averaged **29.97 FPS** (p95 36.29–36.37 ms). This covers a warm-cache fixed scene, not whole-game 30 FPS. The [player and dynamic fallback](backends/switch-pmcs/docs/PLAYER.md#optional-fountain-clock-profile) passed separate Ryujinx boot checks; complete hardware progression remains unverified.

Build native macOS apps from your own **Wii and Wii U games** on Apple silicon. One command identifies the platform, recompiles PowerPC code and packages a local app. Both backends are included.

[Build guide](docs/dual-native-build.md) · [Game compatibility](docs/compatibility.md) · [Controls](#controls) · [Saves](docs/dual-native-build.md#build-output-and-saves) · [Performance](docs/wiiu-performance.md) · [Developer profiling](docs/wiiu-frame-timing.md)

## New in NativeU

- **[December integration](docs/handoff/december-integration.md)** covers all 15 contributor PRs, including the shared Switch backend, [Wi-Fi diagnostics](docs/handoff/nx-wifi-debug-tools.md) and [Metal developer tools](docs/handoff/macos-tools.md).
- **Wii on Mac** now offers [native Metal rendering](docs/dual-native-build.md#wii-metal), a persistent shader cache and a frame pacing log. Vulkan remains the default when available.
- **[Sonic and the Black Knight USA](docs/games/sonic-black-knight.md)** reached Misty Lake and cleared its first mission on native macOS. The general Wii runtime now binds translated MEM2 modules and exports diagnostic timelines off the graphics thread. The published build completed the opening naturally and a focused movement/jump route averaged 30 FPS; a local shared viewport/scissor correction removes the confirmed water streaking. Local EFB sampling/coverage fixes reduce redundant readbacks, while residual display/copy hitches and other graphical limitations remain documented.
- **[Yoshi’s Woolly World EU v16](docs/games/yoshi.md)** reached World 1-1 in contributor testing. The profile includes stick input and 2,995 pipeline records.
- **[Switch 1 development](docs/switch.md)** covers two separate backends. The [independent backend](backends/switch-swhd/) includes the Woolly World and Color Splash sources. The Color Splash EU opening route has been measured on hardware. The [shared runtime](docs/switch-color-splash.md) retains its own controller, save, movie and Wi-Fi diagnostics. Its hardware gameplay performance is still unverified.

## Compatibility

**[See the full game compatibility list →](docs/compatibility.md)**

[Kirby and the Rainbow Curse USA v16](docs/wiiu-performance.md#kirby-and-the-rainbow-curse-usa-v16) reached Green Valley 1-1. Scripted GamePad taps and drags moved Kirby and drew rainbow ropes. The fast build prepares known pipelines from your game on first launch.

Local tests reached World 1-1 in **New Super Mario Bros. Wii**, Operation L in **Dr. Luigi**, and a Mushroom Park board turn in **Mario Party 10**. In **Nintendo Land**, scripted GamePad input cleared the first two gates of Yoshi’s Fruit Cart. A [later graphics check](docs/nintendo-land.md#graphics-and-pipeline-verification) confirmed the Mii faces and entrance sign and measured **59.65 FPS** during part of Gate 1. The plaza ran more slowly.

[Wind Waker HD EU v0](docs/games/wwhd-bringup.md) reached Outset Island and the Great Sea. [Twilight Princess HD EU v81](docs/games/tphd-bringup.md#european-v81-bring-up-notes) reached Ordon and loaded later saves. The contributor measured 30 FPS on those routes.
[Twilight Princess HD USA v81](docs/games/tphd-bringup.md) is playable through the opening route to Ordon Spring. The game targets 30 FPS. The list covers tested revisions, known issues and games that still stop at startup. Full playthroughs remain unverified.

[Splatoon USA v288](docs/wiiu-performance.md#splatoon-usa-v288) cleared the offline tutorial and Inkopolis News with experimental Metal settings. A separate launch restored control in Inkopolis Plaza from a save. In the [latest focused comparison](docs/splatoon-firing.md#moving-fire-and-guest-cpu-time), the heavier moving-fire sequence ran at **48.70–49.43 FPS**. An earlier Plaza run averaged **29.97 FPS**. Visual defects, frame drops and loading hitches remain.

[Paper Mario: Color Splash](docs/games/color-splash.md) uses the shared Wii U runtime. EU v0 includes the first-visit shader catalog from [SplashComp](https://github.com/Kavsta/SplashComp). For additional coverage, EU v0 builds can [opt into 1,729 pipelines and tiered prewarming](docs/games/color-splash.md#extended-eu-catalog). USA v16 compiles shaders on demand each session.

## Build either platform

**Build time.** For a Wii U game the size of Color Splash, allow roughly **20–35 minutes** for the first build on an M4 Mac after setup. Times vary by game and Mac. [Build timing and reuse](docs/dual-native-build.md#build-time) explains what takes time and what you can keep.

Install Xcode Command Line Tools, Homebrew and Python 3.11 or later. Follow [setup](docs/dual-native-build.md#setup) to install the dependencies. From the repository root, run the command for your game with an unused app name.

```sh
# Wii game played with a sideways Wii Remote
python3 tools/native_build.py "/path/to/game.rvz" --app "$HOME/Applications/My Wii Game.app" --sideways

# Wii U game with an extracted code/ directory
python3 tools/native_build.py "/path/to/Wii U dump" --app "$HOME/Applications/My Wii U Game.app"
```

- **Wii** accepts RVZ, ISO, WBFS or an extracted disc. The app includes a packed copy of the disc.
- **Wii U** accepts an extracted game folder, RPX or [decrypted WUA](docs/dual-native-build.md#wii-u-archives). Keep the original files at the same path. Check the [game list](docs/compatibility.md#wii-u) for any extra dependencies or profile settings.

Use `--inspect` in place of `--app` and its path to check the [detected region, revision and save folder](docs/dual-native-build.md#regional-releases) without compiling. Both platforms use local Homebrew libraries. Keep your game files, keys, generated code, saves and app bundles private.

The optional [`nu` front end](tools/nulauncher/README.md) wraps the same builder for the titles it has manifests for. It checks the dump, keeps every output under `~/Library/Application Support/nulauncher` and can print the plan without building. See [Build with nu](docs/dual-native-build.md#build-with-nu).

```sh
tools/nulauncher/nu titles
tools/nulauncher/nu build yoshi --target mac --game "/path/to/Wii U dump"
```

**Switch 1.** The Switch builds are a separate devkitPro cross-build. Prepare a verified source tree with `backends/switch-pmcs/prepare.py`, generate code from your own game, and build the NRO with the devkitA64 toolchain. Follow the [Woolly World](backends/switch-swhd/docs/BUILDING-switch-yoshi.md) or [Color Splash EU](backends/switch-pmcs/docs/BUILDING-switch-pmcs.md) guide. Wii games use the Wii backend's own Switch target: see [Wii games on Switch 1](backends/wii/docs/switch.md).

**Shaders.** No shaders are distributed. Repository lists contain only hashes, keys and pipeline state. Every shader cache, shader pack and translated shader (MSL, SPIR-V, DKSH) is built on your own machine from your own copy of the game. Keep them private.

## Controls

Wii apps use the Wii backend’s controller settings in `controllers.ini`. See [Wii controls and sideways mode](docs/dual-native-build.md#wii).

Wii U apps using the shared macOS renderer have a **Controls** menu.
Choose **Controls → Configure…**, select an input source or SDL device, then
click a binding and press a key, controller button, or stick direction. The
same bindings are available to each game that reads the Wii U GamePad.
The [Mario Party 10 profile](docs/dual-native-build.md#mario-party-10-usa) uses its own virtual Wii Remote bindings.

The shared defaults are **A = Enter or Space**, **B = Escape**, **X = T**,
**Y = Y**, and **Plus = P**. **WASD** controls the left stick, **IJKL** the
right stick, and the arrow keys the D-pad. The mouse or trackpad can touch
the GamePad display.

**Color Splash** uses **Space for A** and **Return for B**, with its own `splash-controls.ini` beside the shared bindings file.

**Controls → Edit Bindings File…** opens
`~/Library/Application Support/nWiiURecomp/controls.ini`. After saving, choose
**Reload Bindings** to apply changes while the game is running. For a separate
bindings file per game, set `NWIIU_INPUT_CONFIG` to the desired path in the
game launcher. `NWIIU_CONTROLLER_MAPPINGS` still accepts SDL device definitions.

## Wii U display and audio

The TV picture stays 16:9 in fullscreen and adds black bars where needed.

On macOS, choose **Audio → Mute** in a generated windowed runner’s menu bar.
The checkmark shows whether the game’s audio is muted.

## What is included

- `tools/native_build.py` routes builds, isolates their output and packages local macOS apps.
- [`backends/wii/`](backends/wii/INTEGRATION.md) contains the Wii runtime, translator and disc tools from Zontex/wii-recomp, with its GPL-3.0-or-later licence and credits.
- `nWiiUAnalyzer/`: RPX/RPL parsing, relocation handling, executable analysis, manifests, and profile parsing.
- `nWiiURecomp/`: PowerPC-to-C++ generation, generated-project support, command-line tools, and shader-container inspection/extraction.
- `nWiiURuntime/`: guest memory, Espresso execution, Cafe OS services, GX2/Latte support, and runtime support code.
- `configs/`: the generic Wii U template and revision-specific profiles for Mario Party 10, Color Splash and Zelda.
- [`profiles/mp10/`](profiles/mp10/README.md) contains the US Mario Party 10 runtime and Metal renderer.
- First-party tests alongside the analyzer, recompiler, and runtime sources.

The Wii backend comes from [Zontex/wii-recomp](https://github.com/Zontex/wii-recomp). Its [licence](backends/wii/LICENSE), [credits](backends/wii/CREDITS.md) and [local modifications](backends/wii/INTEGRATION.md) are included. The Wii U framework started from [SplashComp at 551aa70](https://github.com/Kavsta/SplashComp/commit/551aa70).

The [Color Splash profile and CafeLibs support](docs/games/color-splash.md) incorporate work from SplashComp. Credit to Volodymyr Vovchok / BlackLine Interactive, computerguy526, Kavsta and contributors. See the [upstream license](configs/color-splash/LICENSE).

## Framework and Zelda profiles

The Wind Waker HD and Twilight Princess HD European profiles come from
[computerguy526’s NativeU work](https://github.com/computerguy526/NativeU/pull/1).
The [Color Splash contribution](https://github.com/computerguy526/NativeU/pull/2) adds the expanded EU catalog and a private save-copy tool.
The USA v81 Twilight Princess profile shares the verified European pipeline list and uses a separate save directory.
See [Choosing a Wii U build](docs/compatibility.md#choosing-a-wii-u-build) for
matching revisions, configuration files and launch settings. The bundled pipeline
lists contain hashes, vertex layouts and pipeline state. The runtime reads the
shaders from your own game files.

[Environment variables](docs/env.md) · [Wii U builder](docs/wiiu-build.md) · [Shader lists](docs/games/bringup-shader-list.md)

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

This builds the analyzer, recompiler, runtime library, and test executables. It does not include a game executable or game data. See the [app build guide](docs/dual-native-build.md#setup) for graphics and controller dependencies.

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

<details>
<summary>Earlier Wii U runtime changes</summary>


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

The [historical compatibility baseline](docs/games/historical-baseline.md) records the original framework tests. The [framework handoff](COLOR_SPLASH_FRAMEWORK_HANDOFF.md) tracks work shared with SplashComp.

</details>

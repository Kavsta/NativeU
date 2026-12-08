# WiiURecompMac

An early-stage framework for native macOS ports of Wii U games. This repository now includes the first source snapshot of the analyzer, PowerPC recompiler, runtime foundations, per-game profile support, build setup, and shader inspection tools developed in the companion Paper Mario: Color Splash project.

This is a starting codebase, not a finished general-purpose porting app. The only independently validated title in the source project's notes is The Legend of Zelda: The Wind Waker HD EU v0. Paper Mario: Color Splash has reached a coherent title screen in a recorded run, but the post-title graphics path remains blocked by an unbound GX2 pixel uniform block. No broad multi-title compatibility claim is made here.

## Target Macs and game data

The intended hardware range is Apple Silicon from M1 Air through M6 Max. Every model and macOS release still needs its own measured compatibility record.

Users provide their own Wii U dump, including `code`, `content`, and `meta`, and their own `keys.txt`. The planned app should look under `~/WiiURecomp` by default and allow separate, pasteable paths for the game folder and key file. This repository contains no game dump or keys. Keep those files, extracted game assets, generated game code, and local run logs out of version control.

## What is included

- `nWiiUAnalyzer/`: RPX/RPL parsing, relocation handling, executable analysis, manifests, and profile parsing.
- `nWiiURecomp/`: PowerPC-to-C++ generation, generated-project support, command-line tools, and shader-container inspection/extraction.
- `nWiiURuntime/`: guest memory, Espresso execution, Cafe OS services, GX2/Latte support, and runtime support code.
- `configs/generic.toml`: an unpinned profile template. Put title-specific identities and verified HLE hooks in separate profiles.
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

## Display and audio

The TV picture stays 16:9 in fullscreen and adds black bars where needed.

On macOS, choose **Audio → Mute** in a generated windowed runner’s menu bar.
The checkmark shows whether the game’s audio is muted.

## Compatibility checklist

Record each item separately for every title and tested Mac model:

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

1. Resolve the Color Splash post-title rendering blocker and record a reproducible gameplay milestone.
2. Review new Color Splash work and move only reusable, evidenced changes into this repository. Follow [the framework handoff](COLOR_SPLASH_FRAMEWORK_HANDOFF.md).
3. Separate per-game identity, addresses, hooks, and quirks into profiles.
4. Build the macOS setup flow around user-selected game and key paths.
5. Validate multiple games and Apple Silicon configurations before making compatibility claims.

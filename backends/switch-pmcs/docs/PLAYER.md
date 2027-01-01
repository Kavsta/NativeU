# Color Splash EU single-screen player

Use this experimental Switch 1 build for manual play with your own EU v0 game. It has a dedicated save folder, physical GamePad input and a separate log. The lab still handles automated performance tests.

**Earlier player validation** — The previous player completed the opening film, the Port Prisma arrival and a separate saved route to the fountain in Ryujinx. It followed both title-screen display changes. Physical testing used the instrumented lab with GamePad mode already selected. Touch controls in the first battle, dock transitions and long-term save progression still need a player test on hardware. [Fountain measurements](FOUNTAIN.md) explain the current slowdown.

## Build the player

The command below includes `--fountain` for the verified vertex packet fix, guarded frame pacing and the targeted paint mask workaround. See [source pins and tests](FOUNTAIN-RETEST.md).

Use the [standard dependencies and EU inputs](BUILDING-switch-pmcs.md#inputs). Start at the NativeU root. Choose a new source directory outside the repo. Keep the default lab in its own build directory.

~~~sh
set -eu
export NATIVEU_ROOT="$PWD"
export PMCS_SOURCE="$HOME/nativeu-pmcs-player"
python3 backends/switch-pmcs/prepare.py "$PMCS_SOURCE" --variant player --fountain
cd "$PMCS_SOURCE"
python3 tools/recomp/recomp.py --title pmcs "$EU_ROOT/code/main.rpx" build/gen
python3 tools/swhdbase/pmcs_lz_hooks.py build/gen/code_028.c
python3 tools/swhdbase/pmcs_movie_hooks.py build/gen/code_009.c
python3 tools/swhdbase/pmcs_movie_drain.py build/gen/code_036.c
cmake -S . -B build/switch -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DYEXP_TITLE=pmcs \
  -DYEXP_BASE_REG=ON -DYEXP_SWITCH_HIDDEN=ON \
  -DPMCS_PLAYER=ON -DYEXP_DEV_TOOLS=OFF -DYEXP_HOME=sdmc:/switch/pmcs-eu \
  -DPMCS_CODECS="$PMCS_CODECS"
cmake --build build/switch --target scbl_nro --parallel 5
~~~

The prepared player tree with fixes is `106cfc50c3277f8e5cadc0a5423e42bf94c1fa37`. Omitting `--fountain` gives the separate control tree `8fb88f0611eb02bf062559515deebb535bab9e70`. The variant supplies the player sources. The CMake option enables the player in this build. Keep both settings. You can supply your own 256×256 JPEG through `SCBL_ICON`.

## Use a private installation

1. Back up an existing player, its settings and its entire save directory before changing anything. Preserve any existing launcher path. An existing HOME shortcut can target the same NRO after an update. Copying an NRO alone does not register a HOME icon.
2. For a new setup, place your own `build/switch/scbl.nro` at `sdmc:/switch/pmcs-eu/pmcs-eu.nro`. Use [player.env.example](../variants/player/player.env.example) as `env.txt` alongside it. Leave all scripted input, timeouts and remote commands out of this file. Keep the lab launcher separate.
3. Point `NATIVEU_GAME_DIR` at the extracted EU root containing `code/main.rpx`. Follow the [host tool steps](BUILDING-switch-pmcs.md#host-shaders-and-test-settings) and [private camera pack instructions](PMCS-HANDHELD.md#optional-lighting-and-camera-packs). Point `NATIVEU_DKSH_PACK` at your own matching pack. The reference configuration uses fixed 720p, the 1,836-entry camera pack and uniform cache mode 1.
4. Keep `NATIVEU_SAVE_DIR` at `sdmc:/switch/pmcs-eu/save`. The player uses `logs/player.log` and rotates the preceding session into `logs/previous.log`. Archive both before repeated launches. Launcher arguments and old lab argument files are ignored.

## Frame counter and settings

For shared engine options, replace the `WWHD_` prefix with `NATIVEU_` and keep the suffix, including for diagnostics. For example, `WWHD_DK_GPU_PASSES` becomes `NATIVEU_DK_GPU_PASSES`. Three suffixes already configure the title loader. Keep using `NATIVEU_GAME_DIR`, `NATIVEU_SAVE_DIR` and `NATIVEU_STRICT_MUL` in player profiles. Only when translating the separate low-level WWHD options for these three names, use `NATIVEU_ENGINE_GAME_DIR`, `NATIVEU_ENGINE_SAVE_DIR` or `NATIVEU_ENGINE_STRICT_MUL`. The mapping applies to Switch profile files and launch overrides. It does not change host build variables or add features that are absent from a build.

The player reads `sdmc:/switch/pmcs-eu/env.txt` at launch. Set `NATIVEU_FPS=1` for FPS and average frame time in the upper left, `2` for extra load details or `0` to hide it. The rate updates every half second.

New builds accept the NativeU names in the supplied examples and the original keys. The last assignment wins. Developer launch overrides use the same names and take precedence over the file. When using an older executable, keep its existing settings and change `WWHD_FPS` to enable its counter. The [key mapping](../../switch-swhd/runtime/src/yexp/nativeu_settings.h) lists equivalent names.

### Additional runtime settings

Use `NATIVEU_GPU_MHZ=307.2` or `NATIVEU_GPU_MHZ=384` for the paired handheld comparison. Omit the key to leave clock selection to the system. The runtime checks for a supported step, holds it while running and requests the original rate on exit. Verify readback in the lab log. An external clock manager can override the request. Keep `NATIVEU_NO_PCV` unset on hardware. The presence of this key disables the clock service even if the value is zero.

The short names include `NATIVEU_HUD_LOAD`, `NATIVEU_PAD_POPUP`, `NATIVEU_PAD_POINTER`, `NATIVEU_VPAD_TOUCH` and `NATIVEU_EXPORT_SHADERS`. Export still requires a developer build. For options without a short name, use the appropriate prefix below and retain the suffix. Existing settings continue to work.

| NativeU prefix | Original runtime prefix | Example |
|---|---|---|
| `NATIVEU_ENGINE_` | `WWHD_` | `NATIVEU_ENGINE_FPS` |
| `NATIVEU_RUNTIME_` | `YEXP_` | `NATIVEU_RUNTIME_CORE3` |
| `NATIVEU_PLATFORM_` | `SCBL_` | `NATIVEU_PLATFORM_STATS` |
| `NATIVEU_TITLE_` | `PMCS_` | `NATIVEU_TITLE_TV` |

## Which screen should I see?

When the game uses a companion screen, the GamePad receives a small 854×480 menu and the TV holds the scene. In single-screen mode the game routes its full 1280×720 picture to the GamePad. The Switch can be physically handheld in either case. Selecting the wrong feed can show a prompt or an apparently broken screen.

On first boot in the dedicated save directory, the player creates a missing EU display preference with exclusive creation. It preserves an existing `user/cf.bin`. The renderer follows changes in the GamePad picture's role when it receives a fresh frame, regardless of the Switch dock state.

| Action | Control |
|---|---|
| Change the game's own display mode | Wait for the Press A title to settle, then tap **Minus**. |
| Manually switch the picture shown on the Switch | Hold **ZL + ZR**, tap **Minus**, then release all three. Your manual selection lasts until the game changes screen roles. |
| Send touch input | Touch the visible GamePad picture in handheld mode. The TV picture does not receive touch. |
| Show or hide the companion panel over the TV picture | Hold the right stick click for two seconds. The default is `NATIVEU_PAD_POPUP=StickR:2000`. |
| Use the panel when docked | Move the cursor with the right stick or D-pad. Hold A to drag, release A to lift and press B to dismiss. The default is `NATIVEU_PAD_POINTER=auto`. |
| Request exit | Once saving finishes, hold **Plus and Minus** together for two seconds. |

For troubleshooting, `NATIVEU_SINGLE_SCREEN=0` disables first-boot preference creation. `NATIVEU_FOLLOW_SCREEN=0` disables automatic display selection. `NATIVEU_TV=1` selects the initial view before fresh display information arrives. None of these switches deletes a saved preference.

## Check the controls

From the NativeU root, with `PMCS_SOURCE` pointing to the prepared player tree, run the host checks with assertions enabled.

~~~sh
mkdir -p "$PMCS_SOURCE/build/host-checks"
clang++ -std=c++17 -DPMCS_PLAYER=1 -O2 -I"$PMCS_SOURCE/runtime/src" \
  backends/switch-pmcs/tests/check_player.cpp -o "$PMCS_SOURCE/build/host-checks/player"
"$PMCS_SOURCE/build/host-checks/player"
~~~

This tests preference creation and preservation, screen roles, manual overrides, chord release, invalid contacts and all 921,600 panel coordinates against the calibration used by the runtime. The manual build above omits scripted input. For the [title replay](../tests/title-switch.route), configure a separate emulator build with `-DYEXP_DEV_TOOLS=ON` and use a blank, isolated save. Its two Minus taps move from GamePad to TV and back. The verified run displayed the GamePad at frame 7, TV at 752 and GamePad at 932. All 2,500 movie frames decoded with zero errors, followed by visible 3D and dialogue. For a manual hardware check, verify selecting, painting and flicking a card in the first battle, then save and reload. The fountain checkpoint starts after that battle.

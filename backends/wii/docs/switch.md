# Wii games on Switch 1 (experimental)

The Wii backend also builds as a Switch homebrew program (`platform/switch`, devkitA64, libnx and deko3d). The game's translated code is compiled into one NRO with the runtime, and the console needs only the NRO, its settings file, the disc and a shader pack built from your own play. There are separate profiles for [Kirby’s Epic Yarn](../../../configs/wii-epic-yarn/) and [New Super Mario Bros. Wii](../../../configs/wii-smne01/).

Everything game-derived stays with you: the disc, the generated C, the NRO, the shader pack, recipes, saves, logs and pictures. NativeU ships only the tools. Shaders are built on your own computer from your own game and are never distributed.

## What you need

- devkitPro with devkitA64, libnx, deko3d and its `uam` shader compiler (`dkp-pacman -S switch-dev`), with `DEVKITPRO` set.
- Python 3.11+, CMake 3.20+, Ninja and a host C compiler.
- The game translated for the Mac first (see the main [README](../README.md)): `add_game.py` leaves the generated C in `recomp/build-<game ID>/generated`, which the Switch build compiles.
- SwitchWakerHD's recompiler (`tools/recomp` of a swhd-base checkout, MPL-2.0), used as it is for the faster code shape.

## Build

From `backends/wii`, with `GEN` a copy of the title's `generated` folder, `DOL` the extracted disc's `sys/main.dol`, `SWHD` the swhd-base `tools/recomp` folder and `ROOT` the NativeU checkout:

```sh
# The game's code in SwitchWakerHD's form, with the title's native rows.
NATIVEU_WII_SWHD_WB_CLEAN=1 NATIVEU_WII_SWHD_MFCR_BIT=1 \
  python3 recomp/translate/swhd_wii.py "$DOL" "$GEN" --swhd "$SWHD" --native-profile "$ROOT/configs/wii-epic-yarn/native.txt"

# The disc as one pack for the card (no thousands of small files).
python3 recomp/tools/pack_disc.py pack <extracted disc folder> <out folder>

cmake -S platform/switch -B build-nx -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  -DNATIVEU_WII_GENERATED="$GEN" -DNATIVEU_WII_NAME=kirby_nx \
  -DNATIVEU_WII_CONTROLLERS_PRESET="$ROOT/configs/wii-epic-yarn/controllers.ini" \
  -DNATIVEU_WII_ENV_PRESET="$ROOT/configs/wii-epic-yarn/env.txt" \
  -DNATIVEU_WII_OPT="-O3;-mcpu=cortex-a57" -DNATIVEU_WII_PIPE_INLINE=ON \
  -DNATIVEU_WII_BASE_REG=ON -DNATIVEU_WII_HIDDEN=ON -DNATIVEU_WII_SWHD_MEM_INLINE=ON -DNATIVEU_WII_SWHD_WB_SAVED=ON \
  -DNATIVEU_WII_SWHD_FIND_CACHE=ON -DNATIVEU_WII_SWHD_FIND_PAIRS=ON -DNATIVEU_WII_SWHD_ICACHE=4
ninja -C build-nx
```

The translation words (`NATIVEU_WII_SWHD_WB_CLEAN`, `NATIVEU_WII_SWHD_MFCR_BIT`) and the speed options are the ones the hardware tests used; each is off by default and each build without them is the plain one. Leave `NATIVEU_WII_DEV` off: a player build never reads the dev-only words (`platform/switch/src/nx_dev.h`), and its log's boot line says `switch: debug=off`. The host tests check this gate:

```sh
python3 -m unittest discover test -p 'test_recomp_switch_platform.py'
```

## New Super Mario Bros. Wii (USA revision 2)

The SMNE01 revision 2 translation linked as a Switch NRO with the generic Wii runtime. The uncompressed disc pack verified all 1,189 files. The [SMNE01 profile](../../../configs/wii-smne01/) includes controller bindings and card settings for the Wii target. The performance target is 60 presented frames per second (16.67 ms per frame). Measure gameplay separately from menus and record missing shaders and skipped draws.

Use a separate `NATIVEU_WII_ROOT` such as `sdmc:/nativeu-smne01` and set `NATIVEU_WII_DISC_PACK=sdmc:/nativeu-smne01/disc.cpak` in that folder. Copy the index and all its parts together. Start with a sideways Wii Remote without an attachment. Omit the Kirby entry hooks, stage list and title-specific optimisations. Collect fresh recipes for this disc revision before assessing rendering.

### Emulator checks

A private dev build in Ryujinx loaded a save, entered World 1-1 and responded to a scripted jump. Two consecutive five-second sampling windows near the start of 1-1 averaged 16.89 and 16.84 ms per picture (about 59 FPS). This short sample does not cover a complete level or physical Switch performance.

A 540-entry shader pack left the World 1 terrain pale and substituted 16 fragment shaders. The first level also skipped draws. Capturing the missing texts and rebuilding at the same scale produced 566 entries on this route, restored the green terrain and brought the missing-stage and skipped-draw counts to zero through the start of 1-1. Pack size depends on the route. Neither the shader harvest nor the opening sequence alone establishes coverage for later levels.

The world map remains slow in Ryujinx. At one point the backend submitted about 11,600 draws per picture and spent 134 ms per picture on graphics work. Keep that scene separate from 1-1 and investigate submission overhead before drawing conclusions about the physical GPU. The opening sequence also slowed down. Sound output, other levels, multiplayer and physical Switch performance still need verification.

## The card

Use `NATIVEU_WII_` for Switch Wii runtime settings. Use `NATIVEU_WII_ENGINE_` for shared engine options. Older builds require `NX_WII_` and `WII_RECOMP_` respectively. Updated loaders accept both spellings. The first value wins across both spellings, with card settings taking priority over title presets. CMake accepts `-DNATIVEU_WII_...` as an alias for the corresponding `-DNX_WII_...` option. Use only one spelling per option. Set `NATIVEU_WII_DISPLAY_NAME` to change the Homebrew Menu label independently of the filename.

The NRO reads its folder `sdmc:/wii_recomp/` (CMake `NATIVEU_WII_ROOT`): `env.txt`, the disc (`NATIVEU_WII_DISC_PACK=<card path>/disc.cpak`, or an extracted `disc/sys` folder), `shaders.dkp`, and the saves and title data it makes itself. `env.txt` holds one `KEY=VALUE` a line. These settings are the ones the hardware play tests used:

```ini
NATIVEU_WII_DISC_PACK=sdmc:/wii_recomp/disc.cpak
NATIVEU_WII_GX_THREAD=1
NATIVEU_WII_GX_CORE=2
NATIVEU_WII_AUDIO_CORE=0
NATIVEU_WII_LOG_CORE=0
NATIVEU_WII_LINEAR_PIPE=1
NATIVEU_WII_ASYNC_IO=1
NATIVEU_WII_TEX_FAST=1
NATIVEU_WII_TEX_WORKER=1
NATIVEU_WII_RAM_ALIGN_2M=1
NATIVEU_WII_SHADER_FALLBACK=1
NATIVEU_WII_ENGINE_FAST_HASH=1
NATIVEU_WII_ENGINE_FAST_KEYS=1
NATIVEU_WII_ENGINE_COPIES_ON_CARD=1
NATIVEU_WII_ENGINE_HASH_PLACES=128
```

To leave, hold **Plus and D-pad Up** for 2 seconds (or L, R, Plus and Minus for 1 second); `NATIVEU_WII_EXIT_CHORD=0` turns the chord off.

### Title defaults

A title's profile can carry default settings (`configs/<title>/env.txt`, built in with `NATIVEU_WII_ENV_PRESET`). They are read after the card's `env.txt`, so a line there wins. For Kirby's Epic Yarn the preset turns on:

| Setting | Effect | Off |
| --- | --- | --- |
| `NATIVEU_WII_MIX_WORKER=1` | The AX sound mix runs on a worker thread (core `NATIVEU_WII_MIX_CORE`, default 0) beside the game | `NATIVEU_WII_MIX_WORKER=0` |
| `NATIVEU_WII_AX_FX_FAST=1` | The AX reverb's samples in single precision | `NATIVEU_WII_AX_FX_FAST=0` |

### Smoother boss stages

Two settings that the hardware tests ran with, off unless `env.txt` sets them. Both need the game's code translated with the title's entry hooks: add `--entry-hooks "$ROOT/configs/wii-epic-yarn/goto.txt"` to the `swhd_wii.py` line (without them the runtime logs a refusal and plays as before).

| Setting | Effect |
| --- | --- |
| `NATIVEU_WII_SMOOTH=1` | When a step of the game's fixed-step loop runs late, the next draw pass is left out (at most a few in a row), so the game keeps full speed instead of slowing down; `NATIVEU_WII_SMOOTH_MAX_SKIP=1`..`3` sets how many in a row (default 1) |
| `NATIVEU_WII_CPU_BOOST=stage` | The CPU runs at 1224 MHz in the stages the title profile lists as `boost_stages` (for Kirby's Epic Yarn the boss stages, `configs/wii-epic-yarn/goto.txt`) and at the clock it had otherwise (stock 1020 MHz, or `NATIVEU_WII_CPU_MHZ`); the clocks are put back when the program leaves or crashes |

The native-function profile (`configs/wii-epic-yarn/native.txt`) also turns on `batch spline1`: the yarn's spline point as native code.

## Controls and motion

The title's controller preset plays the Wii Remote held sideways on any controller: the D-pad and left stick turn a quarter, Y and A are the remote's 1 and 2. `controllers.ini` on the card is read after the preset (see the main README for its format).

Tilting the controller tilts the remote. The six-axis sensor (handheld, Pro Controller, the right Joy-Con of a pair, or a single Joy-Con) feeds the remote's accelerometer and gyro.

- On by default. `NATIVEU_WII_MOTION=0` turns it off, and the remote then reads flat and still. If the sensor stops, the remote also reads flat.
- Held sideways, the remote's front points to the **left**, as the sideways D-pad layout has it. `NATIVEU_WII_TILT_INVERT=1` puts the front at the right.
- A single Joy-Con is held flat.

## Your shader pack

A Wii game has no shaders on its disc: the runtime builds each one from graphics state the game sets while it runs. The console has no shader compiler, so its shaders come from a pack built on your computer, from recipes your own play recorded:

1. Play on the console (or in the Mac build). The runtime records every new shader recipe in its title data, `title-data/.../shaders.bin` under the card folder. A draw whose shader the pack lacks is drawn with a close stand-in where one exists (`NATIVEU_WII_SHADER_FALLBACK=1`), and its shader text is written to `glsl/` on the card.
2. Copy `shaders.bin` (and `glsl/`, if it has files) to your computer. Merge the files of several sessions or machines with `platform/switch/tools/wii_recipe_harvest.py <out shaders.bin> --base <first shaders.bin> --base <second shaders.bin>`; each recipe is kept once, and a file from another title is refused.
3. Build the pack with the NRO: add `-DNATIVEU_WII_RECIPES=<shaders.bin>` (and `-DNATIVEU_WII_SHADER_TEXTS=<glsl folder>`) to the CMake line. The build runs `wii_recipe_texts` and `uam` and writes `build-nx/shaders.dkp`. Copy it to the card folder.

Each round of play and rebuild covers more of the game. Keep the pack private like the rest of your build.

## Dev builds

`-DNATIVEU_WII_DEV=ON` is for your own testing builds only. It reads the dev words listed in `nx_dev.h` (lifting the 60 fps cap, profiling lines, missing-shader reports, a picture chord, forced crash and hang checks, and `NATIVEU_WII_GOTO_*`: starting a chosen level directly for recipe harvests, with a translation built with `swhd_wii.py --entry-hooks configs/wii-epic-yarn/goto.txt`) and the launch words of an unattended test agent: its run folders, end records, fresh way home, pristine-home copy and the per-run recipe files (`recipes-harvest-NN.txt`, merged with `wii_recipe_harvest.py`). None of these is read in a player build. A few test settings (timed exits, a watchdog, scripted input, sampling, per-frame pictures) are read in every build but do nothing unless set; leave them out of a player's `env.txt` (the list is in `nx_dev.h`).

## Sonic and the Black Knight USA revision 0

`RENE8P` has a [draft controller profile](../../../configs/wii-rene8p/) and [separate Mac/physical results](../../../docs/games/sonic-black-knight.md). The shared MEM2 module fix reached Misty Lake without interpreter destinations. Matched stock hardware samples were approximately 9.8–10.0 FPS, with a magenta sky defect not seen in the corresponding Ryujinx scene. The original target is 30 FPS; this is not a finished player release. A general optional mesh decoder did not demonstrate a full-frame gain and remains off. Switch development is paused, and newer Mac timeline-export changes are not yet Switch-qualified.

## Licence

The Switch platform files (`platform/switch`) and the SwitchWakerHD-route files marked `SPDX-License-Identifier: MPL-2.0` are under the Mozilla Public License 2.0. The rest of the Wii backend stays under its [GPL-3.0 licence](../LICENSE).

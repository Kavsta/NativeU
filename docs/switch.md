# NativeU on Switch 1

[Build guide](dual-native-build.md) · [Compatibility](compatibility.md) · [Source](../platform/switch)

This experimental target runs Wii U code on Horizon with devkitA64, libnx and deko3d. The regular macOS builder continues to produce Mac apps. This target requires a separate cross-build, a matching game profile and shaders prepared on the host. Keep your dump, generated code, game icon, shaders, logs, saves and built applications private. Shader packs and translated shaders are always built on your own computer from your own game. NativeU distributes only the tools and key lists.

The two independent-backend guides give the full commands: [Woolly World](../backends/switch-swhd/docs/BUILDING-switch-yoshi.md) and [Color Splash EU](../backends/switch-pmcs/docs/BUILDING-switch-pmcs.md). Both start from `backends/switch-pmcs/prepare.py`, which assembles and verifies one shared source tree. Player builds leave `YEXP_DEV_TOOLS` off, and `tools/swhdbase/test_release_defaults.py --elf` checks the result.

## Build the independent backend

Install devkitPro with devkitA64, libnx, deko3d and Switch zlib (for example `dkp-pacman -S switch-dev switch-zlib`), plus Python 3.11+, CMake and Ninja on the host. Set `DEVKITPRO` and put the devkitA64 tools on your path. From the NativeU root, with `SRC` a new directory and `GAME` your own extracted game:

```sh
set -eu
python3 backends/switch-pmcs/prepare.py --title yoshi "$SRC"   # prints the verified tree id
cd "$SRC"
python3 tools/recomp/recomp.py --title yoshi "$GAME/code/"*.rpx build/gen
cmake -S . -B build/switch -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DYEXP_TITLE=yoshi \
  -DYEXP_BASE_REG=ON -DYEXP_SWITCH_HIDDEN=ON -DYEXP_HOME=sdmc:/switch/<your folder>
cmake --build build/switch --target scbl_nro --parallel 5
python3 tools/swhdbase/test_release_defaults.py --elf build/switch/scbl.elf --nm aarch64-none-elf-nm
```

The NRO is `build/switch/scbl.nro`. To avoid live shader compiles, build the shader pack with `tools/swhdbase/yexp_pack.py` and, optionally, translation records with `tools/swhdbase/yexp_transpack.py`, both from your own game and runs. Then copy the NRO, the pack and an env file into the home folder on your own SD card. For Color Splash EU, use `--title pmcs` and the extra hooks and codecs from its [build guide](../backends/switch-pmcs/docs/BUILDING-switch-pmcs.md).

The pack holds every stage the runs asked for, including geometry shaders: a GX2 geometry-shader draw is translated into an ES vertex stage plus a geometry stage (the copy shader inlined), and both go into the pack like the vertex and pixel shaders. `tools/swhdbase/check_live.py <yexp.log>` reports any shader a run still compiled live (`vs`, `ps` or `gs`); add that run's log to the pack inputs and rebuild the pack until it reports none. `tools/swhdbase/check_gaps.py <yexp.log>` is the wider gate: it also reports skipped draws, stand-ins, unimplemented calls and GX2 stubs a run hit. The pack builder translates every geometry-shader state offline (`dksh_cache --gs`), so the pack holds geometry shaders a run has not reached yet.

### Built-in word defaults (Woolly World)

A player build starts with its measured best words, so an empty env file is the fast configuration. Each word still turns off with `<WORD>=0` in the env file. Besides the earlier defaults, the build now enables:

| word | effect |
|---|---|
| `YEXP_GS=1` | geometry shaders are drawn on deko3d (before: GS draws were skipped) |
| `YEXP_HEAPIDX=1`, `YEXP_HEAPIDX_ALLOC=1` | the game's heap free list is indexed (needs the generated code's native rows: `tools/recomp/recomp.py` reports them) |
| `YEXP_MUTEX_FAST=1` | an uncontended guest mutex locks and unlocks on one atomic word |
| `YEXP_RECT=1` | the game's clear-helper rects are drawn (quads, or clears for the depth-clear state); Woolly World only |

The boot log lists every default it applied (`[env] default K=V`) and the marker `word defaults p8 s2 f1 b1`.

## Choose the backend

| Goal | Starting point | Evidence |
|---|---|---|
| Build the EU single-screen player | [Player and controls](../backends/switch-pmcs/docs/PLAYER.md) | Title changes, movie and saved route in Ryujinx. Touch battles await hardware testing. |
| Profile the Red District | [Fountain benchmark](../backends/switch-pmcs/docs/FOUNTAIN.md) | Three stock handheld runs at fixed 720p, 17.50–17.60 FPS at the fountain |
| Reproduce the Color Splash EU handheld run | [Independent Switch backend](../backends/switch-pmcs/) | Full opening movie, Port Prisma dialogue and movement on Switch 1 |
| Prepare Woolly World from the imported source | [Independent Switch source](../backends/switch-swhd/) | Both title source trees verified. No new Woolly World gameplay test. |
| Develop the shared Wii U runtime or Yoshi profile | [Shared Switch target](../platform/switch/) | Title-specific results below |

For the independent build, use the [preparation script and build guide](../backends/switch-pmcs/docs/BUILDING-switch-pmcs.md). Its [frames and GPU results](../backends/switch-pmcs/docs/PMCS-HANDHELD.md#physical-results) use a separate code generator and shader package. Keep the two builds, test settings and saves isolated.

## What has been checked

The following results and build instructions apply to the shared runtime.

- **Yoshi’s Woolly World EU v16** is the initial live runner configuration. The contributor compared frames in Ryujinx at the same phase with four draw settings enabled and disabled. They reported 20–40% fewer uniform bytes per draw, 30% fewer binds per draw and 3–9% fewer deko3d commands per draw. These are workload counts. They do not establish performance on a Switch. [Mac results and limitations](games/yoshi.md) are tracked separately.
- **Color Splash EU v0** now links and boots through the shared runtime. In Ryujinx the scripted Stage 66 run reached Port Prisma dialogue and movement. The rear sign appeared painted on the first visit, water differed and dark shapes remained. Hardware progression is still unverified.
- [Stage 67 and the EU build recipe](switch-color-splash.md) cover the new scheduler, display-list and uniform optimisations. Switch audio via audout is opt-in with `NWIIU_NX_AUDIO=1`. The EU baseline is muted. The audio-enabled run produced stereo samples with underruns. Missing offline shaders can skip draws when pipeline retry is enabled. Check the picture as well as the exit status.

## Current validation

The [integration review](handoff/december-integration.md) lists the merged backend and profile changes. On Switch 1, the earlier WiFi-EU-02 build showed the logo, Press A screen and automatic 3D title animation. See the [physical measurements](switch-color-splash.md#physical-title-screen-measurements) for the cost of each screen. The three-draw Stage 66 run below is a historical baseline.

For optional LAN measurements, read the [Wi-Fi client guide](handoff/nx-wifi-debug-tools.md) before enabling the server. A single configured host is required.

## Stage 66 baseline and hardware limits

The EU build used 394,365 recompiled blocks in 3,081 source files. All 1,067 offline shader stages compiled, including potential variants. That count measures conversion coverage. It cannot establish that every scene has a working pipeline.

| Check | Result |
| --- | --- |
| Ryujinx | 7,540 scripted presentations through the opening sequence, dialogue and movement |
| Switch 1 handheld | 7,550 presentations over 255.05 s, averaging 29.60 presentations/s. Median interval 33.37 ms, p95 34.92 ms, worst 101.76 ms |
| Hardware workload | All 118 windows averaged only three draws per frame. Three pipelines appeared. No returned images confirmed the movie or Port Prisma |
| Hardware diagnostics | Clean exit, no reported missing imports, shader misses, pipeline failures or queue errors. Two shader stalls totalled 115 ms |

**Gameplay FPS on hardware is unknown.** The controller connected, but the logs do not establish that the guest consumed the first input. The large guest memory window was unavailable and the heap ended with 10 MiB free. Neither observation establishes the cause.

For the next hardware comparison, use the same NRO, shader set, save state and input timing in both environments. Capture the title before and after the first A input (swap 477 in the EU script). Check the first guest-consumed sample, startup prompts and file reads. Confirm movie frames and changing geometry at the dock before measuring gameplay. If the scene stays static, investigate the first divergent transition. Keep the earlier Stage 65 bounded replay separate from these measurements.

## Toolchain and build

Use the devkitPro Switch toolchain, CMake, Ninja, Switch builds of zlib and zstd, and SDL3 headers. For the SDL GPU shim use matching deko3d headers and library with `dkImageFormatGetFlags` and `DkImageFormatFlags_IsInt`. The older packaged headers tested here omit both. The [blend patch](../platform/switch/third_party/deko3d-blend-dst-alpha.patch) applies to [deko3d 373bfd4](https://github.com/devkitPro/deko3d/tree/373bfd43d8b2d805fa2eb7d406dbb823032df958). Apply it in a separate checkout and rebuild deko3d to preserve separate destination alpha factors.

Generate the title on the host with the RPX and profile for the same revision. The generated directory must contain `main.cpp`, `registry.cpp` and the compiled title's `block_*.cpp` sources. The generated profile needs a nonzero 16-digit title ID. Keep one build directory per title. From the repository root, set `PROFILE` and `RPX` to the matching profile and executable, and `GENERATED` to a fresh absolute directory outside the checkout. For EU v0 use `configs/color-splash.toml` and the dump's `code/main.rpx`. For a different title use its own profile, RPX, save directory and shader inputs.

```sh
cmake -S . -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Release -DNWIIU_BUILD_STUDIO=OFF
cmake --build build/host --target nwiiu-recompile nx_dksh_build
build/host/nWiiURecomp/nwiiu-recompile --config "$PROFILE" \
  --chain-blocks --batch-accounting --lean-guard "$RPX" "$GENERATED"
```

Then configure the separate Switch build. Replace the dependency paths with your installed Switch libraries and headers.

```sh
cmake -S platform/switch -B build/nx-title -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  -DNWIIU_NX_DEKO3D_ROOT="/path/to/built/deko3d" \
  -DNWIIU_NX_ZSTD_ROOT="/path/to/switch-zstd" \
  -DNWIIU_NX_SDL3_INCLUDE="/path/to/include" \
  -DCMAKE_BUILD_TYPE=Release \
  -DNWIIU_NX_GENERATED="$GENERATED"
cmake --build build/nx-title
```

Omit `NWIIU_NX_GENERATED` to build only the libraries and platform self-test. A successful self-test exercises the platform, without loading a game. The optional `NWIIU_NX_ICON` takes a local 256×256 JPEG. The [icon helper](../tools/title_icon.py) reads the icon from your own dump.

Use the compiled `nativeu_<title ID>.nro` (or `yoshi_nx.nro`) for measurements. The `_interp` binary is a diagnostic runner. The following optional CMake settings reproduce individual parts of the EU setup.

| Setting | When to use it |
| --- | --- |
| `-DNWIIU_NX_FFMPEG_ROOT=/path/to/switch-ffmpeg` | Titles using Cafe H264DEC. Supply Switch headers in `include/` with `AV_CODEC_FLAG_COPY_OPAQUE` and matching static archives `libavcodec.a`, `libswresample.a`, `libavutil.a` and `libdav1d.a` in `lib/`. Use Switch zlib. Desktop libraries cannot link into this NRO. |
| `-DNWIIU_NX_COMPACT_SHARDS=ON` | Use precompiled headers and `-O1` on generated code only. The EU test also used `-DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG"` and `-DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG"` for the rest of the build. |
| `-DNWIIU_NX_HEAP_MB=2304` | EU test heap in MiB. The default is 1,024. Check the memory budget for your title in application mode. |
| `-DNWIIU_NX_VERSION=S66-EU-05` | Example Homebrew Menu label. Pick a distinct label for each build and record its checksum. |

## Files on the SD card

| Generated title | Directory | Default executable within that directory |
| --- | --- | --- |
| Yoshi EU v16 | `/switch/nxport-yoshi` | `content/code/pj023.rpx` |
| Color Splash EU v0 | `/switch/nxport-000500001f600b00` | `content/code/main.rpx` |
| Other profiles | `/switch/nxport-<lowercase title ID>` | `content/code/main.rpx` |

The outer `content/` holds the merged dump with `code/`, `content/` and `meta/` beneath it. If the file name differs, set the full path in the title’s `env.txt`, for example `NWIIU_NX_RPX=/switch/nxport-<id>/content/code/other.rpx`. This override does not change the compiled profile or save namespace. The early environment loader, `save/`, `spv/`, `dksh/` and `logs/` use the same title directory. Use application mode and an isolated save for experiments. The runner writes boot and runtime logs to `/nxport/<slug>_boot.txt` and `/nxport/<slug>_log.txt`. Look under the title’s `logs/` for benchmark tables, frame traces and requested captures. An `env.txt` beside the NRO overrides the title settings, so check both locations when comparing builds.

## Offline shader preparation

Build the host target `nx_dksh_build` and use a matching translator revision and the devkitPro `uam` compiler. Set `CACHE` to your own matching translation cache, `KIT` to a private staging directory and `UAM` to the host compiler executable. Use absolute paths. For Color Splash EU use first-visit inputs only. Keep other regions and completed saves separate.

```sh
build/host/nWiiURuntime/nx_dksh_build --variants --hash "$CACHE" "$KIT/dksh" "$UAM"
build/host/nWiiURuntime/nx_dksh_build --variants --glsl "$KIT/logs/glsl" "$KIT/spv" "$KIT/dksh" "$UAM"
build/host/nWiiURuntime/nx_dksh_build --variants --spv "$KIT/logs/spv" "$KIT/dksh" "$UAM"
```

Run only the modes for which you have inputs. Place `--variants` before the mode to expand alpha-test and depth-write variants offline. Omit it for baseline conversion. Horizon has no runtime shader compiler. The first command reads plain or zstd-compressed stage and translation records, including their dictionaries, and names DKSH files by SPIR-V hash. The other modes process missing shaders captured locally. Review `report.tsv` after each command. Empty inputs, unreadable records and compilation failures produce a nonzero exit. Verify the full output before replacing an existing kit.

## First run and measurement

In the title directory, write one assignment per line in `env.txt`. Start with a short observation run. Adjust capture points to the title and check that files actually appeared.

```ini
NWIIU_BENCH=first-boot
NWIIU_BENCH_EVERY=64
NWIIU_NX_PRESENT_TRACE=1
NWIIU_NX_FRAME_DUMP=0
NWIIU_NX_CAPTURE=60,450,510,900
```

Hold **Plus and Minus** together to exit cleanly. For bounded runs `NWIIU_EXIT_SWAP` is checked between execution batches and can overshoot. Archive `logs/` after each run. The trace writes up to 8,192 samples to `logs/presents.csv` on exit. Compute interval milliseconds as `1000 * (end_tick[i] - end_tick[i-1]) / hz`. The difference between begin and end within one row measures the present call alone. Difference cumulative counters between samples.

- The Switch defaults disable desktop decoder prewarming and the dedicated pad thread. HID samples are shared across polls within 4 ms.
- `NWIIU_SPARSE_FAST=1` enables checked resident-page access when the large memory window is unavailable. Compare with the same route and tracing off.
- `NWIIU_SCAN_DIRECT_R11=1` additionally enables eligible packed R11G11B10 scan surfaces on the direct presentation path. Compare output against the normal conversion before timing it.
- After the scene is verified, `NWIIU_NX_DRAW_AB=600:120` starts eight 120-presentation windows after 600 presentations. The order is `C B C U U C B C`. C disables both optimisations, B skips redundant binds and U skips duplicate uniform uploads. Changes apply to newly acquired command buffers. Outside these windows the configured settings resume. Keep other flags fixed, check the trace's trial column and exclude transition frames.

Use `NWIIU_BENCH` to label rows in `logs/bench.csv`. Compare the same scene in both run orders. Verify the fingerprint, pictures, skipped pipelines and timing separately. Arrival categories infer branch type from PC, LR and CTR. Counts represent guest operations. Thread ID zero denotes anonymous work and `ffffffff` groups overflow.

Keep `NWIIU_NX_BIND_SHADOW`, `NWIIU_NX_UNIFORM_SKIP`, `NWIIU_NX_UNIFORM_TRIM`, `NWIIU_NX_NOLOCK` and `NWIIU_UNIFORM_RANGE` opt-in. Trimming assumes out-of-range constant buffer reads return zero. Lock elision depends on single-owner submission. Both need hardware checks. GPU presentation requires both `NWIIU_NX_GPU_PRESENT=1` and `NWIIU_SCAN_DIRECT=1`. Verify the rendered image and a clean exit before comparing frame times.

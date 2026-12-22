# NativeU on Switch 1

[Build guide](dual-native-build.md) · [Compatibility](compatibility.md) · [Source](../platform/switch)

This experimental target runs Wii U code on Horizon with devkitA64, libnx and deko3d. The regular macOS builder continues to produce Mac apps. This target requires a separate cross-build, a matching game profile and shaders prepared on the host. Keep your dump, generated code, game icon, shaders, logs, saves and built applications private.

## What has been checked

- **Yoshi’s Woolly World EU v16** is the initial live runner configuration. The contributor compared frames in Ryujinx at the same phase with four draw settings enabled and disabled. They reported 20–40% fewer uniform bytes per draw, 30% fewer binds per draw and 3–9% fewer deko3d commands per draw. These are workload counts. They do not establish performance on a Switch. [Mac results and limitations](games/yoshi.md) are tracked separately.
- **Color Splash EU v0** has a separate private, bounded Port Prisma replay. It uses a sparse executor and a two-pass renderer. Its hardware measurements apply only to that replay. The shared target can derive an isolated SD root from the EU profile. A live game boot, controller-driven progression and a sustained 30 FPS on the shared target remain unverified.
- The SDL audio shim currently discards output. Some graphics paths require offline shaders, and a missing pipeline can skip a draw when retry is enabled. A clean exit alone cannot verify the picture.

## Integration checks on 23 December 2026

The host test suite passed all 252 registered checks across the main run and an opt-in GPU run. The deko3d format map also passed against the pinned headers. With the generated Color Splash EU profile, devkitA64 compiled the platform layer, offline shader adapter, three SDL shim sources and title entry point to object files. The host converter translated 561 distinct local shader stages and all 561 compiled with `uam`. Linking and playing the full shared title runner remain separate milestones.

The private EU replay integrated the HID mapping and dispatch counters. In handheld-mode Ryujinx, 14 trials completed with 1,134 frames and both captured dialogue screens matching the previous replay. This comparison covers two images and a fixed route. Hardware input and performance require a separate run.

## Toolchain and build

Use the devkitPro Switch toolchain, CMake, Ninja, Switch builds of zlib and zstd, and SDL3 headers. For the SDL GPU shim use matching deko3d headers and library with `dkImageFormatGetFlags` and `DkImageFormatFlags_IsInt`. The older packaged headers tested here omit both. The [blend patch](../platform/switch/third_party/deko3d-blend-dst-alpha.patch) applies to [deko3d 373bfd4](https://github.com/devkitPro/deko3d/tree/373bfd43d8b2d805fa2eb7d406dbb823032df958). Apply it in a separate checkout and rebuild deko3d to preserve separate destination alpha factors.

Generate the title on the host with the RPX and profile for the same revision. The generated directory must contain `main.cpp`, `registry.cpp` and the compiled title's `block_*.cpp` sources. The generated profile needs a nonzero 16-digit title ID. Keep one build directory per title. A typical cross-build uses the following command.

```sh
cmake -S platform/switch -B build/nx-title -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  -DNWIIU_NX_DEKO3D_ROOT="/path/to/built/deko3d" \
  -DNWIIU_NX_ZSTD_ROOT="/path/to/switch-zstd" \
  -DNWIIU_NX_SDL3_INCLUDE="/path/to/include" \
  -DNWIIU_NX_GENERATED="/path/to/generated"
cmake --build build/nx-title
```

Omit `NWIIU_NX_GENERATED` to build only the libraries and platform self-test. A successful self-test exercises the platform, without loading a game. The optional `NWIIU_NX_ICON` takes a local 256×256 JPEG. The [icon helper](../tools/title_icon.py) reads the icon from your own dump.

## Files on the SD card

| Generated title | Directory | Default executable within that directory |
| --- | --- | --- |
| Yoshi EU v16 | `/switch/nxport-yoshi` | `content/code/pj023.rpx` |
| Color Splash EU v0 | `/switch/nxport-000500001f600b00` | `content/code/main.rpx` |
| Other profiles | `/switch/nxport-<lowercase title ID>` | `content/code/main.rpx` |

The outer `content/` holds the merged dump with `code/`, `content/` and `meta/` beneath it. Set `NWIIU_NX_RPX` in the title’s `env.txt` if the file name differs. This override does not change the compiled profile or save namespace. The early environment loader, `save/`, `spv/`, `dksh/` and `logs/` use the same title directory. Use application mode and an isolated save for experiments. The standalone self-test writes logs to `/nxport/`.

## Offline shader preparation

Build the host target `nx_dksh_build` and use a matching translator revision and the devkitPro `uam` compiler. Run the host converter from its build directory.

```sh
./nx_dksh_build --hash "$CACHE" "$KIT/dksh" "$UAM"
./nx_dksh_build --glsl "$KIT/logs/glsl" "$KIT/spv" "$KIT/dksh" "$UAM"
./nx_dksh_build --spv "$KIT/logs/spv" "$KIT/dksh" "$UAM"
```

Run only the modes for which you have inputs. The first command reads plain or zstd-compressed stage and translation records, including their dictionaries, and names DKSH files by SPIR-V hash. The other modes process missing shaders captured locally. Review `report.tsv` after each command. Empty inputs, unreadable records and compilation failures produce a nonzero exit. Verify the full output before replacing an existing kit.

## Measurement

Use `NWIIU_BENCH` to label rows in `logs/bench.csv`. Compare the same scene in both run orders. Verify the fingerprint, pictures, skipped pipelines and timing separately. Arrival categories infer branch type from PC, LR and CTR. Counts represent guest operations. Thread ID zero denotes anonymous work and `ffffffff` groups overflow.

Keep `NWIIU_NX_BIND_SHADOW`, `NWIIU_NX_UNIFORM_SKIP`, `NWIIU_NX_UNIFORM_TRIM`, `NWIIU_NX_NOLOCK` and `NWIIU_UNIFORM_RANGE` opt-in. Trimming assumes out-of-range constant buffer reads return zero. Lock elision depends on single-owner submission. Both need hardware checks. GPU presentation requires both `NWIIU_NX_GPU_PRESENT=1` and `NWIIU_SCAN_DIRECT=1`. Verify the rendered image and a clean exit before comparing frame times.

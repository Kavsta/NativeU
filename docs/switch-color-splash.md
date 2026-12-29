# Color Splash EU on Switch 1

[Switch setup and dependencies](switch.md) · [EU profile](../configs/color-splash.toml) · [Mac results](games/color-splash.md)

> **For the independent handheld build**, use the [Switch backend guide](../backends/switch-pmcs/). The [Port Prisma benchmark](../backends/switch-pmcs/docs/PMCS-HANDHELD.md#physical-results) includes 1,800 movement intervals and 620 dialogue intervals. Those results belong to the independent backend. The WiFi-EU-02 and Stage 66 results below belong to the shared runtime.

> For manual play, follow the [single-screen player guide](../backends/switch-pmcs/docs/PLAYER.md). The [Red District benchmark](../backends/switch-pmcs/docs/FOUNTAIN.md) measures the later fountain slowdown on Switch 1 with the independent lab.

This is an experimental, local build of the EU v0 executable. It runs the generated game code with your own disc files. A full executable can still have missing shaders, input problems or broken scenes. The target is 30 FPS. The [Stage 66 measurements](switch.md#stage-66-baseline-and-hardware-limits) only established presentation speed on a three-draw workload.

## Physical title screen measurements

WiFi-EU-02 ran with audio enabled on a handheld Switch 1 on 27 December 2026. CPU, GPU and memory clocks were 1,020, 307 and 1,331 MHz. The table uses complete elapsed time for each continuous sample, including windows without a presentation. The p95 column uses individual presentation intervals.

| Screen | Presents | Seconds | FPS | p95 ms |
| --- | ---: | ---: | ---: | ---: |
| Animated logo | 194 | 18.527 | 10.47 | 243.27 |
| Press A | 230 | 32.538 | 7.07 | 467.04 |
| Automatic 3D title animation | 131 | 34.610 | 3.79 | 486.72 |
| Press A after restoring the audio policy | 211 | 30.542 | 6.91 | 534.32 |

These are title screens on the earlier diagnostic build. Neither playable gameplay nor 30 FPS was established on hardware. Two launches stopped presenting for 10.49 and 10.39 seconds before AAC decoding started. During the 3D animation, separate profiling windows averaged 225.5 ms on the main CPU thread and 58.7 ms on the render thread. These intervals overlap. The AAC probes measured inclusive time and cannot isolate the decoder cost.

The audio comparison changed workload in six measured windows. A separate menu trial stalled for 3.21 seconds and missed its acknowledgement deadline. The budget policy was restored and confirmed. Neither comparison supports a policy speed claim. See the [debugging guide](handoff/nx-wifi-debug-tools.md) for the revised rejection checks.

## What changed

This integration combines [computerguy526’s PM branch](https://github.com/computerguy526/NativeU/commit/ab9db9d5881ec0701c3c5b24664aee3385451b0b) with [the best15 runtime](https://github.com/computerguy526/NativeU/commit/edcfd4c4eab1c226d0fdc374625c11eeca69c617). NativeU retains the Mac renderer, existing per-core callbacks, EU first-visit shader inputs and earlier Switch diagnostics.

- The EU profile identifies three LZ11 loops, two resource and string helpers, a worker wait and wake pair, an audio EQ leaf and three guarded graphics and dictionary rewrites. The offsets are tied to this executable. Other titles need their own verified profile.
- The Switch renderer can reuse display-list entries, track writes to guest buffers, stage uniform data in place, skip redundant binds and present floating-point TV buffers directly.
- The shared runtime adds opt-in scheduling and graphics queue experiments, checkpoint support, profiling and shader packaging. Available switches vary by backend. The Yoshi speed measurements do not predict Color Splash performance.
- The tested build used diagnostic checkpoint format v5. See [shared runtime compatibility](wiiu-performance.md#diagnostic-checkpoint-compatibility) for newer builds. The reader supports [v4 graphics flags](https://github.com/computerguy526/NativeU/commit/19794e7c5743203b265c5f703eb83709de03ea51), the original v3 schema and earlier compatible layouts. Older callback records restore without a core assignment. The new format preserves callback affinity, AX volumes and GX2 timestamps. This is separate from the game's normal save directory. Keep a copy of older checkpoints when migrating.

The [integration review](handoff/december-integration.md) covers the later shared backend. It retains the EU first-visit shader set. The WiFi-EU-02 measurements predate the full merge. Recheck any enabled profile hooks against the exact executable.

## Build from a private dump

Follow the [toolchain setup](switch.md#toolchain-and-build) first. Use the EU executable with title ID `000500001F600B00` and the SHA-256 in the profile. Start with an empty generated directory and a new build directory. The host and Switch stages need the same source revision.

```sh
build/host/nWiiURecomp/nwiiu-recompile --config configs/color-splash.toml \
  --chain-blocks --batch-accounting --lean-guard --fast-guard \
  --indirect-chain --lean-pc2 --psq-gqr0 "$RPX" "$GENERATED"

cmake -S platform/switch -B build/nx-pmcs67 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  -DNWIIU_NX_DEKO3D_ROOT="$DEKO" -DNWIIU_NX_ZSTD_ROOT="$ZSTD" \
  -DNWIIU_NX_SDL3_INCLUDE="$SDL_INCLUDE" -DNWIIU_NX_FFMPEG_ROOT="$FFMPEG" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
  -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" -DNWIIU_NX_GENERATED="$GENERATED" \
  -DNWIIU_NX_COMPACT_SHARDS=ON -DNWIIU_NX_HOT_O2=ON -DNWIIU_NX_HEAP_MB=2560 \
  -DNWIIU_NX_CODEGEN_TAG=leanpc2-safe -DNWIIU_NX_TITLE=pmcs67 -DNWIIU_NX_RPX=main.rpx \
  -DNWIIU_NX_APP_TITLE="Color Splash EU - Play" -DNWIIU_NX_VERSION=S67-EU-04
cmake --build build/nx-pmcs67 --target pmcs67_nx_nro
```

The EU generation check produced 394,365 blocks in 3,081 source files. Use the compiled `pmcs67_nx.nro`. Avoid fault-based access, pinned arguments and experimental guest-window mappings for this configuration. The contributor observed allocation failures and memory faults in those experiments. Keep stock clock settings.

## Card layout and controls

1. Put the NRO at `/switch/ColorSplash-EU-67/ColorSplash-EU-67.nro`. Keep this directory free of launcher overrides.
2. Create `/switch/nxport-pmcs67/` with empty `save/` and `logs/` directories. Copy the EU profile there as `title.toml`. Place the private dump under `content/` with `code/main.rpx`, `content/` and `meta/` inside. To reuse the earlier EU dump, leave it in place and add `NWIIU_NX_RPX=/switch/nxport-000500001f600b00/content/code/main.rpx` to the new title’s `env.txt`. Saves still go to `nxport-pmcs67/save/`.
3. Prepare `cache/`, `dksh/` and `spv/` with [matching first-visit shaders](switch.md#offline-shader-preparation). Check the translator stamp at startup. Rebuild incompatible shaders instead of relabelling them. Keep the completed-save set out. New scenes may need more offline conversion.
4. Start in full application mode. Press **A** at the title and use the left stick during movement. Hold **Plus and Minus together** for a clean exit. For manual play, omit `NWIIU_PAD_SCRIPT` and `NWIIU_EXIT_SWAP` from both environment files. A scripted replay alone cannot verify physical input, touch or saving.

## Initial profile

Put these lines in `/switch/nxport-pmcs67/env.txt`. These are baseline settings for a muted test. Keep a copy so you can disable additional options in groups if a scene breaks.

```ini
NWIIU_TITLE_CONFIG=/switch/nxport-pmcs67/title.toml
NWIIU_PROFILE=color-splash-nx
NWIIU_NX_RENDER=gpu
NWIIU_NX_WINDOW=eager
NWIIU_NX_GUEST_WINDOW=0
NWIIU_SPARSE_FAST=1
NWIIU_SHADER_CACHE_DIR=/switch/nxport-pmcs67/cache
NWIIU_SHADER_PREWARM=0
NWIIU_SHADER_ASYNC=0
NWIIU_NX_GPU_PRESENT=1
NWIIU_SCAN_DIRECT=1
NWIIU_SCAN_DIRECT_FLOAT=1
NWIIU_RENDER_THREAD=1
NWIIU_HOST_THREADS=0
NWIIU_NX_AUDIO=0
NWIIU_NATIVE_MOVIE=0
NWIIU_FPS_CAP=30
NWIIU_NX_PRESENT_TRACE=1
NWIIU_MEMBUDGET=census
NWIIU_BENCH=play67
NWIIU_BENCH_EVERY=120
```

To hear the game, set both `NWIIU_NX_AUDIO=1` and `NWIIU_AUDIO=1`. Check the `audout` counters for nonzero PCM, underruns and concealed time. The emulator opened a 48 kHz stereo stream, but long frames can still interrupt audio.

The optional FFmpeg libraries provide the opening movie on Switch. The Mac movie backend is disabled. Check that the picture actually advances after pressing A. At the dock inspect both signs, the water, the characters and the dialogue. The rear sign should start unpainted. Verify movement separately from cutscene animation and test a normal save and relaunch before relying on it. The Switch input shim maps A to the east button and B to the south button. GamePad touch input is still missing, which can block progression.

Read `/nxport/pmcs67_log.txt` and `/switch/nxport-pmcs67/logs/`. Compare guest input samples, scene transitions, draw counts, shader misses and frame intervals in the same scene. A 33.33 ms presentation interval alone cannot prove gameplay speed. Keep game files, generated code, private shader data, captures, logs, saves and NROs out of Git.

## Validation and memory limits

The first test failed after 4,800 presentations in Ryujinx. The stack reached deko3d memory allocation from a transfer-buffer cycle during a depth copy. The 2,304 MiB heap still had 409 MiB of aggregate headroom on the last sample, but its arena had grown to 2,270 MiB. The memory governor had discarded idle transfer buffers 143 times (2,336.6 MiB cumulatively) and the renderer had allocated 152 replacements or initial spares. Aggregate free bytes do not guarantee a contiguous allocation.

Revision 02 requests a 2,560 MiB heap and runs the memory budget in measurement-only mode. Homebrew Menu can override the requested heap size. Read the actual capacity from the run log. Both settings changed together, so this comparison cannot attribute the result to either one alone.

In Ryujinx the second revision reached the requested stop after 7,540 presentations. It reported 2,869 MiB used out of a 3,285 MiB guest process budget. The lowest recorded headroom inside the heap was 429 MiB. These counters cover different levels of allocation. The memory shown for the whole emulator on the host includes emulator overhead. Check both guest counters again on hardware and in later scenes.

## Checking the first visit

Both the Stage 66 live run and the first Stage 67 builds showed retained paint and dark silhouettes in Port Prisma. The older two-frame playtest used a separate renderer. Passing those two comparisons did not validate the shared live pipeline.

Revision 03 resets the Switch stencil reference at the start of each render pass. The shared command stream assumes a fresh reference of zero, so a pass starting with zero may never issue a setter. Retaining the previous pass’s reference could prevent the lighting mask from being cleared. A diagnostic readback between draws also reset the state and could hide the bug.

For regression checks use the normal batched renderer with no per-draw readbacks. Wait for the first dialogue, advance until all three characters are present, then walk left. Check the white sign beyond the water, orange letters on the near sign, blue water below the dock, and clear visibility across the boat, stairs and crates as the camera moves. The revision 03 emulator run passed these checks. Small dark speckles remained. No physical result is implied.

### Boat trim and depth precision

In the EU harbour scene the game writes depth before drawing the visible materials. The two passes can round the depth of the same surface differently. Thin dark lines and pinholes on the cabin and characters were visible before the paint lighting pass. On Switch, try `NWIIU_NX_PREPASS_UNITS=8` with this profile. The optional adjustment moves the depth of the first pass slightly farther away. It leaves the visible pass and its depth comparison intact.

This switch defaults to off. It accepts integer values from 1 to 32. It applies only to LEQUAL draws with depth testing, depth writes and stencil testing enabled, at least one colour target, all colour components masked and no explicit guest bias. Avoid enabling it globally. Check thin overlapping objects and occlusion, especially where a later draw requires exact equality. To compare, remove the setting and replay the same camera movement.

Revision 04 was checked in Ryujinx at four dock views. The rear sign stayed white and the large dark overlay and diagonal stripes across the boat were absent. On the 1280×720 output, count a dark outlier when each of its four direct neighbours is more than 38 luma units brighter, weighting R, G and B by 0.25, 0.625 and 0.125. Across the interiors of the boat crops (x 827–1249 and y 325–678) at presentations 3786, 4450, 5200 and 5950, the total fell from 470 to 52. This measure also includes real texture details. Animation timing and audio pacing also differed between runs.

For slow scenes, the tested audio configuration adds `NWIIU_AUDIO_DEVICE_CLOCK=1` and `NWIIU_AUDIO_DEVICE_ADAPT=1` to the two audio switches. It uses the device queue and measured intervals between frames to schedule audio work. This can reduce gaps but adds buffering and runs more guest audio callbacks. Verify timing on hardware.

## Tuning groups for the EU test

Use one group at a time when comparing against the baseline. These switches are experimental. Recheck images and gameplay progression before keeping a faster result. Explicit settings in the environment take priority over profile defaults.

| Group | Settings to test | What to check |
| --- | --- | --- |
| EU helpers | `NWIIU_HLE_LZ11=1`, `NWIIU_HLE_LEAF=1`, `NWIIU_REWRITES=taskmgr_wait` | Loading, worker wakeups and scene changes. Use only the matching EU profile. |
| Uniform staging | `NWIIU_GPU_BATCH=2`, `NWIIU_UNIFORM_DIRECT=1`, `NWIIU_NX_UNIFORM_INPLACE=1`, `NWIIU_NX_UNIFORM_ZERO_RING=1`, `NWIIU_NX_UNIFORM_SKIP=1`, `NWIIU_NX_BIND_SHADOW=1` | Text, characters and lighting across consecutive draws. |
| Display lists | `NWIIU_NX_GEN=1`, `NWIIU_NX_GEN_KINDS=all,shader`, `NWIIU_NX_GEN_INVAL=narrow`, `NWIIU_NX_DL_MEMO=1`, `NWIIU_DL_FRONT_INDEX=1`, `NWIIU_SHADER_SPANS=1`, `NWIIU_DL_RERECORD_ORPHAN=1` | Texture changes and draw order after revisiting a scene. |
| Queue overlap | `NWIIU_RENDER_THREAD_SNAP=2`, `NWIIU_RENDER_THREAD_SURF_ASYNC=2`, `NWIIU_NX_ASYNC_SUBMIT=2` | Flicker, dropped draws and stale data. Test the more aggressive `NWIIU_DD_FAST=3`, `NWIIU_DD_PIPE=1` and `NWIIU_DD_SURFACE_TRUST=8` separately. These can change when a draw or surface copy becomes visible to the guest. |
| Memory | `NWIIU_MEMBUDGET=census` for measurement. Avoid automatic trimming on this route until spare-buffer churn is addressed | Track the minimum headroom and any allocation failures during loading and long play. |

When comparing against the earlier EU kit, check that the cache and build both use translator stamp `1f1c364a6951a591-edf67fbd5a38dec1`. The local build reused this stamp after checking the translator changes. Use the default source-derived stamp with a fresh translation cache.

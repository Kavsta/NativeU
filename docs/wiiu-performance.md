# Profiling Wii U performance on Apple silicon

Use the [build guide](dual-native-build.md) for dependencies. This experimental preset targets Wii U apps. It makes no changes to the Wii backend or to installed apps. Use separate app names for comparisons.

```sh
python3 tools/native_build.py "/path/to/your/game" --wiiu-fast --app "$HOME/Applications/Wii U Trial.app"
```

The builder isolates the fast build from the standard one. Shared-runtime builds opt into native PowerPC regions, guarded block chaining, batched accounting and the launcher defaults in [native_build.py](../tools/native_build.py). These include frame pacing, faster guest memory, vertex reuse, asynchronous display copies, texture preload and shader prewarm. Explicit runtime values take priority. The exact US Dr. Luigi RPX also gets its tested region and thread starvation guard. Other revisions keep their own settings.

The full US Mario Party 10 profile retains its own renderer and runtime settings. With the flag it requests native regions at generation time. Its launcher enables fast dispatch, borrowed register snapshots during GX2 recording and [ordered texture uploads](#ordered-uploads-with-prepared-draw-submission) on the prepared draw thread. Explicit environment settings take precedence. Both renderers use the same bounded RGBA8 tile decoder. For MP10, using `--only-functions` selects the shared development runtime and bypasses the full profile and its RPL build. Keep those runs separate.

## Threaded rendering with the generic fast launcher

A shared-runtime app built with `--wiiu-fast` and the generic Wii U profile uses Metal locals for statically indexed shader registers and reads sampled texture signatures in place when supported. Indirect register access keeps the original shader representation. To compare with the previous settings, set `NWIIU_MSL_SCALAR_REGS=0` and `NWIIU_TEX_SIG_FAST=0`.

The generic fast launcher sets `NWIIU_LATTE_TRIG_TURNS=1` so shader SIN and COS interpret one full rotation as one turn. This keeps directional effects aligned with their motion. Set it to `0` to compare the previous radians path. The launcher preserves the original setting when you supply a runtime profile, title configuration, shader recipe or prewarm list, or enable `NWIIU_SHADER_LIST=1`. Other profiles and the standalone runner retain their existing defaults.

For a separate trial, opt into threaded rendering on the same build. Use a private test directory and the same starting save as the control.

```sh
NWIIU_USER_DIR="$(mktemp -d)" NWIIU_MUTE=1 NWIIU_THREADED_FAST=1 \
  "$HOME/Applications/Wii U Trial.app/Contents/MacOS/Launch"
```

The launcher queues draw inputs by value, lets the guest scheduler resume between queued commands, reuses resident geometry buffers and delays the paired display copy by one swap. Explicit settings still take priority. Omit `NWIIU_THREADED_FAST` for the synchronous control. The preset does not force a frame rate, change the guest clock, enable timing grace or enable experimental array targets. Compatibility runtimes and custom profiles retain their own settings.

Check the actual scene and draw counts before comparing frame times. A stalled loading screen can still present at full speed. In a separate diagnostic run set `NWIIU_RENDER_THREAD_VERIFY=1`. In `RT-STATS`, check actual read mismatches and coverage misses, then `copies`, `changed` and `outside`. The latter two count changed snapshots and ranges without a reference. Compare `live_diffs` to the final whole-binding differences by class. A whole binding can change in live memory while the draw uses its saved subrange correctly. The check covers captured guest ranges and excludes untracked data such as texture payloads. Verification changes frame timing.

### Splatoon USA v288

On 17 December 2026, the USA v16 game with the extracted v288 update completed the offline tutorial on Apple silicon. Scripted GamePad input produced visible ink, squid swimming, a dash jump, a grate crossing, crate destruction and wall climbs. After the final Super Jump, ZL + ZR at the title reached the first Inkopolis News dialogue. After the SDL presentation fix, the same route advanced through News and the Plaza introduction. The level 1 Inkling walked forward and turned right across the crossing. The private save changed after the introduction. A separate process loaded a copy, skipped the tutorial and News after title confirmation, and accepted movement again. Y recentered the initially downward camera. These checks used scripted input and dummy audio. Physical motion controls, audio playback, battles and online play remain unverified.

#### Focused Splatoon benchmarks

The [19 December CPU comparison](splatoon-firing.md#moving-fire-and-guest-cpu-time) measured **48.70–49.43 FPS** on the heavier moving-fire route. Two replays with the same input reached 56.56 and 59.93 FPS on a lighter route. Matching draw counts matters when comparing runs. The PowerPC comparison change has no demonstrated game-wide speedup.

For developer measurements, see [native execution and profile-guided builds](wiiu-cpu-architecture.md) and [guest, renderer and GPU timing](wiiu-frame-timing.md). Keep profiling disabled during final FPS runs.

The [five-run follow-up](splatoon-firing.md) documents the moving-fire regression, refresh timing and remaining work. The following table preserves the original comparison.

In the earlier 18 December 2026 comparison, the shared runtime averaged **57.76 FPS** during the balloon lesson’s firing sequence and **29.92 FPS** in the stationary Plaza view. These short offline tests used experimental settings. Sustained 60 FPS gameplay remains unverified.

| Scene and swaps | Earlier FPS | Updated FPS | Earlier p95 (ms) | Updated p95 (ms) | Updated p99 (ms) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Aim 2800–3139 | 53.74 | 57.88 | 32.53 | 18.35 | 33.03 |
| Firing 3200–3799 | 50.94 | 57.76 | 31.36 | 19.80 | 31.97 |
| Movement 3830–4100 | 51.41 | 58.01 | 33.32 | 19.23 | 31.20 |
| Moving and firing 3980–4097 | 47.78 | 58.94 | 33.95 | 18.50 | 29.47 |
| Plaza crossing 1550–1649 | 28.14 | 29.98 | 45.51 | 34.91 | 38.29 |
| Plaza stationary 1850–2849 | 28.95 | 29.92 | 49.31 | 34.40 | 36.04 |

Both builds used matching scripted input, a focused window, muted audio and a guest clock ratio of 1.000. Each prepared the same 5,629 pipelines. No shader compilation occurred within the measured windows. The 118 frames of moving and firing are a subset of the movement sample. The two runs submitted about 1,126 render commands per frame in that interval. Plaza crowds varied.

The comparison includes several runtime changes. Queued diagnostic output, absolute wait deadlines and the optional split sleep ran together with the array clear fix. Matching the selected GPU layer removed two waits per frame totaling about 2.5 ms in three sampled Plaza intervals. During firing, 18 of 600 frames still exceeded 25 ms. Enabling snapshot descriptor sharing separately increased capture time in a trial, so it stays opt-in.

**Loading can still hitch.** The first Plaza run built four additional pipelines before the crossing and recorded a 1,638 ms frame. A repeat prepared all 5,633 previous entries but encountered eleven more pipelines and a 972 ms frame while loading. That repeat averaged 29.98 FPS crossing and 29.87 FPS stationary. The longest frame in the tutorial run was 401 ms before the measured scenes, with zero live shader builds throughout that run.

To compare the same configuration, combine the [renderer settings](#reproducing-the-renderer-configuration) with the [projectile settings](#projectile-direction). Use `NWIIU_SPLIT_IDLE_SLEEP=1`, `NWIIU_FRAME_LOG_ASYNC=1` and `NWIIU_FRAME_TIMES=2`. These tests enabled scan timing only in the Plaza on both builds. Keep separate copies of the same save and shader cache and compare matching focused intervals.

#### Follow-up on firing and first-use shaders

The optional generic threaded fast preset now enables `NWIIU_METAL_PARALLEL_STAGES=1`. On a live Metal miss it can create the two shader stages concurrently and waits for both before pipeline creation. Set it to `0` for a serial comparison. Background compilation and pipeline journal replay keep their own scheduling. The shader translator retains compiler state after the first stage miss. Across four Plaza pairs translated three times each, the median fell from 96.23 to 8.96 ms. All 12 pairs matched both reference SPIR-V stages.

In a separate test of four expensive Plaza records, fresh Metal pipelines averaged 247 ms in parallel and 275 ms serial after startup. Repeating the identical warm inputs took 1.6–6.3 ms each. The focused Plaza follow-up averaged 29.97 FPS in both windows. New shaders still caused a 1,280 ms loading frame before the crossing.

For the 600-frame firing window, the same binary recorded 56.29, 59.45, 56.37 and 54.31 FPS with `NWIIU_BATCH_FLUSH` set to 128, 192, 192 and 128 respectively. The larger batch size reduced render submission work, but the moving-fire result changed direction across matched pairs. The default stays at 128. Compare command counts as well as swap IDs. The same inputs produced roughly 1,126 or 1,300 commands per frame during moving fire. No firing trial compiled a shader during play.

#### Reproducing the renderer configuration

The test used the threaded fast profile with these overrides and rendering options. Render-target readback was off. The run used a private save, dummy audio and scripted input. The settings were tested together. These overrides describe the first successful Plaza run. The shadow border and pixel reuse trials below are optional.

```sh
export NWIIU_GPU_BATCH=2 NWIIU_BATCH_FLUSH=128 NWIIU_SPI_MAP=2
export NWIIU_TEX_ARRAY=1 NWIIU_RT_COLOR_ARRAY=1 NWIIU_DEPTH_ARRAY=1
export NWIIU_RASTER_STATE=1 NWIIU_DEPTH_COPY=1 NWIIU_OCCLUSION_QUERY=1
export NWIIU_SCAN_DIRECT=1 NWIIU_SCAN_DIRECT_RGB10=1
export NWIIU_INSTANCE_FETCH=1 NWIIU_VTX_RANGE=1 NWIIU_INSTANCING=1
export NWIIU_POS_INVARIANT=2 NWIIU_RT_COMP_MAP=1 NWIIU_MUL_NONIEEE=1
```

The existing shader cache separates duplicate pixel input semantics in SPI mode 2. CPU-polled visibility queries can report sample counts on the Metal batch path. Display lists capture the depth and destination descriptors when recorded and read pixels at execution.

The shared runtime now retains destination mip and slice separately and handles level-zero depth array views across layers. A two-layer 2048×2048 D16 copy reproduced the earlier failure. The renderer also checks attachment dimensions when an address is reused. At title confirmation it bound two 1640×1640 layers at an address previously used for 2048×2048. The regression suite passed 23 checks across 20 targets using incremental build artifacts, including GX2 lean modes `0`, `1`, `record` and `replay`.

#### Presentation, graphics and cache validation

SDL 3.4.20 could queue a viewport larger than its previous GPU backbuffer during a window resize. A targeted Retina resize test reproduced the assertion. The shared GPU presenter now synchronizes a changed pixel size before queuing geometry and uses the default viewport. The test passed after the change, and News advanced past the previous abort. The original trace did not record a resize, so the precise trigger in that run remains unknown.

Depth arrays now read dimensions and layer counts from the bound descriptor snapshot. The vertex cache rechecks zero-stride inputs within a swap when draws reuse a buffer address. With optional `NWIIU_TEX_SAMPLE_C=3`, filtered depth comparison supports fixed black and white borders. The comparison passed an offscreen Metal test. The Plaza crossing looked similar in modes 2 and 3.

The original title-to-News frame at swap 38,808 lasted 2,652.59 ms. In an offline cache test, withholding the exact 47 shader pairs and enabling `NWIIU_PS_STAGE_REUSE=1` reproduced 45 complete translations from other cached stages with identical SPIR-V and bindings. The other two needed a new vertex or pixel translation. The option checks the texture types actually used by the pixel shader and preserves the full pair and pipeline keys. This measures eligibility only. It cannot predict elapsed driver time.

The cache also recognizes two exact internal RGBA8 conversion pipelines. The combined test with shadow mode 3 and stage reuse enabled prepared 5,622 of 5,622 journal entries in 48.1 seconds after changing translator settings. Three live translations still occurred before the title selection.

#### Diagnostic timings

| Scene | Frames | FPS | p95 / p99 (ms) | Worst (ms) |
| --- | ---: | ---: | ---: | ---: |
| Earlier tutorial movement and firing | 381 | 50.90 | 33.26 / 43.91 | 57.90 |
| Earlier wall climb | 566 | 58.70 | 18.20 / 38.88 | 44.96 |
| News after presentation fix, background | 384 | 29.17 | 40.31 / 51.50 | 53.59 |
| Combined build, saved Plaza crossing | 100 | 28.45 | 49.55 / 51.64 | 66.47 |
| Combined build, stationary after crossing | 1,500 | 27.70 | 51.32 / 53.60 | 237.55 |

These samples include periodic frame captures. The guest clock ratio was 1.000. All except News were focused. The rows cover different scenes and cache histories. None establish sustained 60 FPS gameplay or 30 FPS Plaza performance. The first tour still had multi-second stalls during pipeline creation.

A separate focused test started two processes in sequence from copies of the same Plaza save and cache. Enabling `NWIIU_BATCH_PASS_ALIGN=1` changed the crossing from 28.66 to 27.88 FPS over 100 frames and the stationary view from 27.58 to 28.42 FPS over 1,000 frames. Both timed windows excluded screenshots and logged zero live shader work. NPC positions differed. The mixed result does not justify a default change.

On a short firing diagnostic with 5,629 pipelines prepared, the 250 frames before consecutive captures averaged 51.43 FPS with a 21.51 ms p95. The same run logged zero live translations or pipeline builds. Diagnostic tracing disabled prepared-draw reuse, so this is not a release benchmark.

#### Display conversion measurements

In an earlier test, the optional `NWIIU_SCAN_DIRECT=1` and `NWIIU_SCAN_DIRECT_RGB10=1` combination converts eligible RGB10A2 output on the GPU for the TV and GamePad. The following focused, warm-cache samples used the same starting cache with frame dumps disabled. Both windows precede free movement. Each configuration ran once.

| Scene and swaps | Path | FPS | p95 / p99 (ms) | Mean copy (ms) | Frames over 33.33 ms |
| --- | --- | ---: | ---: | ---: | ---: |
| Opening 1850–2200 | Control | 45.54 | 33.75 / 34.73 | 1.972 | 34 / 351 |
| Opening 1850–2200 | Direct | 55.96 | 28.95 / 34.93 | 0.547 | 6 / 351 |
| Tilt 2430–2720 | Control | 57.45 | 19.74 / 33.44 | 1.704 | 3 / 291 |
| Tilt 2430–2720 | Direct | 56.75 | 30.33 / 34.53 | 0.315 | 7 / 291 |

The direct path reduced copy time in both scenes. The tilt sample had worse tail latency. All four windows had a guest clock ratio of 1.000 and no live compilation time. Keep the option off by default while validating more scenes. Use a saved Plaza start to avoid repeating the tutorial for hub tests.

The previous block artifacts on the graffiti wall disappeared at the matched camera angle with vertex invariance, render-target component mapping and non-IEEE multiplication enabled together. Their individual effects remain unmeasured. The separate dark square in the opening also disappeared in a later view, though the camera angle differed. The crate mesh has dark recessed backing. The circular mechanism has an animated light mask with a 300-frame cycle. Check for additional flicker or broken edges during movement. Transparency, corner artifacts and Plaza shadows still need verification.

#### Projectile direction

On the short balloon lesson, `NWIIU_LATTE_TRIG_TURNS=1` restored the orange trail from muzzle to target. Consecutive frames show the trail moving forward, ink hitting the balloon and the balloon bursting. The vertex shader converts radians to turns before SIN and COS. Treating those inputs as radians again misdirected the trail by about 69 degrees. In a Metal replay of three shots on the same captured inputs, the dot product of the normalised trail axis and velocity improved from 0.35–0.36 to at least 0.997. The pixel shader stayed identical.

For this follow-up, start with the configuration above and set `NWIIU_LATTE_TRIG_TURNS=1`, `NWIIU_TEX_SAMPLE_C=3` and `NWIIU_PS_STAGE_REUSE=1`. Warm a private cache under these settings. Leave `NWIIU_DEPTH_FEEDBACK` unset for ordinary use. Enabling it prevented mismatched depth attachments in a diagnostic run but brightened the wall and paving substantially. The intended lighting remains unverified.

#### Guest wake timing and array clears

The optional generic threaded fast preset enables `NWIIU_SPLIT_IDLE_SLEEP=1` on the shared runtime. On macOS the clock can wake once before a frame-length idle deadline and sleep again for the remainder. This adds at most one extra sleep per idle wait. Both sleeps block. Explicit overrides win, and the timing change does not require a new shader cache. Use `NWIIU_SPLIT_IDLE_SLEEP=0` on the same build to measure single-sleep behavior.

With color-array rendering enabled, the GPU ownership check for a materialized array clear uses the selected layer and mip. A valid sibling or base image cannot authorize skipping the guest memory fill. Keep the synchronous fallback when the selected layer is missing or guest memory is newer.

#### Interpreting verbose traces

With per-frame timing or scan diagnostics enabled, a single writer drains queued lines to stderr in batches. Frame times, focus changes and live shader reports share the same queue so the frame reader sees them in order. Other diagnostics can appear earlier in the file. Match records by swap number. The two 1 MiB buffers bound queued data. A blocked sink can lose complete records, which invalidates the run. Check for loss markers, contiguous swap IDs and the final shader counts. Shutdown drains queued data, including the explicit exit-swap path. Compare synchronous output with `NWIIU_FRAME_LOG_ASYNC=0`.

Use the guest clock and actual swap interval when investigating a missed refresh. A paced guest thread now wakes against the selected deadline even if it was preempted while parking. A gap between event polls includes all intervening work. An expensive swap callback can appear in the following frame's renderer and fence counters, so adding those counters to wall time double-counts work.

## How to reproduce a measurement

1. Give each run a private `NWIIU_USER_DIR`. Use the same initial save state, input, renderer, resolution, focus and hardware. Keep console content and generated files local. Use one game at a time.
2. Start from an empty test cache. A new title can compile pipelines on demand. The default fast cache lives in `shaders/<RPX SHA-256>` under the title user directory. Repeat with that same cache and a fresh copy of the test save. Keep separate measurements for loading and gameplay.
3. Run the app executable directly for diagnostics. On a shared-runtime build, the example below writes logs under the private test directory. Change the exit swap to suit the scene. An exit swap is a diagnostic stop and may bypass normal save handling.

```sh
trial="$(mktemp -d)"
NWIIU_USER_DIR="$trial" NWIIU_MUTE=1 SDL_AUDIO_DRIVER=dummy \
NWIIU_FRAME_TIMES=2 NWIIU_SWAP_PACE_STATS=1 NWIIU_EXIT_SWAP=3400 \
"$HOME/Applications/Wii U Trial.app/Contents/MacOS/Launch"
grep -E '^(FT |FRAME-SPIKE|PACE-STATS|SHADER-PREWARM|SHADER-LIVE-COUNT)' "$trial/latest.log"
```

4. Report frame count, mean FPS (1000 divided by mean frame time in ms), p95, p99, maximum and counts over 20 and 33.33 ms. Check the actual scene, especially after a loading transition. Record any captures, focus changes and menu or game-over frames. Use a separate diagnostic pass with `NWIIU_FRAME_COST=1` and `NWIIU_FRAME_TRACE=1-3400` for per-frame costs. Nested costs overlap.
5. For a clean control, build without the flag. To isolate runtime options use the same binary and toggle one option at a time. The launcher clears inherited `NWIIU_SHADER_TRACE`, `NWIIU_SHADER_DUMP`, `NWIIU_GPU_DRAW_TRACE`, `NWIIU_AUTO_A` and `NWIIU_AUTO_START`. Use `NWIIU_KEEP_DIAGNOSTICS=1` for intentional tracing. Setting a presence-based variable to zero can still enable it.

## Measuring TV and GamePad presentation

On games that copy both screens every swap, compare `NWIIU_SCAN_ASYNC=1` with experimental mode `4` using the same executable, input, graphics settings and cache state. Mode 4 lets the CPU start the next frame before both GPU readbacks finish. It presents a complete TV and GamePad pair one swap late, adding about 16.7 ms at 60 Hz. A single display, extra copies or synchronous writes force a drain. Keep the default for latency-sensitive games until you have checked touch response.

1. Set `NWIIU_FRAME_TIMES=2`. Compare matching scenes and record focus changes, p95 and p99 frame times, and frames over 20 and 33.33 ms. Measure throughput unpaced and repeat with normal pacing. `NWIIU_SWAP_PACE_STATS=1` reports the guest interval and clock rate.
2. Test output separately. Set `NWIIU_DRC_PRESENT=1` and `NWIIU_PRESENT_DUMP` to an empty directory. Use `NWIIU_FRAME_DUMP_FROM`, `NWIIU_FRAME_DUMP_TO` and `NWIIU_FRAME_DUMP_INTERVAL=1` to capture a short moving sequence. Compare both areas against the previous swap in a synchronous run.
3. Leave `NWIIU_FRAME_DUMP` unset during this check. It drains the queue and captures the current swap, which hides the presentation delay. Exclude picture capture and heavy render traces from timing runs.

## Testing presentation and pacing changes

Keep the same game revision, graphics settings, save snapshot, refresh interval and input route. Separate focused, visible background and covered windows. A covered window can skip the final present. Report spikes and the number of missed refreshes alongside mean FPS. At interval 1, subtract the change in `flips` from the change in `vblank` between two `NWIIU_SWAP_PACE_STATS=1` samples. Report `grace_shift_ns` separately because an accepted late wait can move the clock origin.

* Compare strict pacing, `NWIIU_VSYNC_GRACE_US=4000`, and that same allowance with `NWIIU_VSYNC_PHASE=1`. The latter keeps the original grid after a qualifying blocked swap. It does not change the game's nominal refresh rate.
* Compare `NWIIU_SCAN_QUADS=1` with the scalar guest scan copy using `NWIIU_SCAN_COPY_FAST=1` and `NWIIU_SCAN_COPY_TABLE=1`. This changes how the guest buffer is populated. The host display path is independent.
* For unscaled RGBA8 output, compare paired `NWIIU_SCAN_ASYNC=4` against `NWIIU_SCAN_DIRECT=control` and `NWIIU_SCAN_DIRECT=1` with SDL 3.4 or newer. Confirm the shared device in the startup log. On that device synchronous copies replace the readback queue for incompatible scans. A renderer override or unavailable shared renderer retains the ordinary path.
* Leave `NWIIU_SCAN_TIMING` off in timed comparisons. Use a separate diagnostic run to inspect copying. The synchronous report itself took 673 ms of a 705 ms frame in one instrumented run. Its time falls outside `swap_ms`. In threaded rendering the swap command completes after the frame counter samples it, so check the next frame's render and guest wait totals too.
* With `NWIIU_SCAN_TIMING=1`, each `PAIR` row records swap, TV source, GamePad source, window presentability and outstanding reads. A screen that did not receive a new copy may legitimately retain its previous source. Check both screens during motion with `NWIIU_PRESENT_DUMP` and exclude captures from performance windows. Raw TV and GamePad dumps change the transfer path. Use `SCAN-TIME` to distinguish texture retirement, fence waits and presentation. Only async waits appear in the fence timer.

### Kirby and the Rainbow Curse USA v16

An earlier focused, muted Green Valley 1-1 comparison used the same private save, warm cache and scripted taps at swaps 1990, 2080 and 2190. The movement sample covered 969 intervals at swaps 1991–2959 with no new pipeline stalls. The generic fast settings reduced intervals over 28 ms from 20 to 3. Guest throughput went from 58.68 to 59.76 FPS and p99 fell from 32.03 to 19.74 ms. Metal presentation times still varied. These figures describe guest swaps in one room.

The generic fast launcher keeps the existing scan mode. A paired readback test with mode 4 and a 2 ms window reached 59.82 FPS but displayed both screens one swap late. To compare the earlier settings, set `NWIIU_HEAP_MIRROR_DELTA=0` and `NWIIU_QUEUED_VSYNC_US=0`. Time loading separately. At swap 1624 the transition fell from 11.36 s to 0.67 s with incremental header updates.

The final focused test used CoreAudio, MetalFX and the same warm-cache movement sequence. It measured **59.45 guest FPS** with a 20.30 ms p99, a 38.40 ms maximum and eight intervals above 28 ms. No live pipelines compiled during that run. The idle window at swaps 1750–1969 averaged 57.35 FPS. Performance varies with load and focus.

**Image and touch.** Stage selection renders at 1280×720 and Green Valley gameplay switches to 1024×576. The verified fast app uses 2× spatial MetalFX with 0.4 sharpening and a shared surface where available. It presents the previous TV frame to avoid waiting for the GPU. This adds one frame of TV delay. GamePad coordinates and the guest render resolution stay unchanged. Set `NWIIU_UPSCALE_DEFER=0` for immediate presentation or choose native output in the Upscaler menu. The distant scenery on stage selection is deliberately soft.

**Audio.** The fast app uses elapsed host time and primes 64 ms of audio. In a separate CoreAudio test, focus moved away at swap 2014, returned at 2469 and left again at 2543. The SDL input queue never emptied during swaps 1750–2959 and retained at least 18 ms during the two background intervals. The queue did drain during the long load at swap 1624. These measurements cover short focus changes and do not establish uninterrupted playback during loading or system sleep.

**First launch.** The [USA v16 recipe](../configs/kirby-us-v16/profile.toml) matches the title, revision and executable digest. The bundled metadata describes pipelines and vertex signatures. NativeU reads shader programs from the player's files, including compressed models and the resident archive. A cold run prepared all 163 known pipelines in 2.27 seconds, then reached swap 3100 with no new pipeline stalls. This covers the tested opening route and rainbow ropes in 1-1. New areas can still compile shaders. Overrides for custom lists, profiles and incompatible shader settings take precedence.

## Preparing a local shader recipe

Keep `NWIIU_PROFILE` and `NWIIU_TITLE_CONFIG` set to the same values used by the game. The separate `NWIIU_SHADER_RECIPE` selects the scan and pipeline list without replacing the title’s controller, timing or rendering settings. For a title with a verified bundled list, keep that list when testing new records. A prewarmed journal alone can lack source data for every existing entry.

Use an extracted game folder for `tools/wiiu_shader_recipe.py`. The standalone scanner and the first-launch runtime also support [WUA content](games/bringup-shader-list.md#scanning-a-wua). Set the same `NWIIU_SPI_MAP` mode for scanning, merging and gameplay.

Start with a private pipeline journal from the target game. Retain its matching shader source files (`.nwsrc`) and cube-mask metadata (`.nwcm`) in the cache’s `src/` directory. Missing metadata can prevent the merge tool from establishing the exact pixel shader identity. Compare the final record count with the original journal even when the scan reports no unresolved stages. Build `nwiiu_pipeline_merge` and `nwiiu_shader_scan` from the same revision as the runtime. Run the following with the same graphics environment used for gameplay. Use an unused output directory outside the game and its cache.

```sh
python3 tools/wiiu_shader_recipe.py create --title-root "$GAME" --cache "$HARVEST" \
  --tools "$BUILD/nWiiURuntime" --out "$RECIPE"
NWIIU_SHADER_RECIPE="$(python3 tools/wiiu_shader_recipe.py verify \
  --title-root "$GAME" --recipe "$RECIPE")" || exit 1
export NWIIU_SHADER_RECIPE NWIIU_SHADER_LIST=1 NWIIU_SHADER_SCAN=1
export NWIIU_SHADER_CACHE=1 NWIIU_SHADER_PREWARM=1 NWIIU_SHADER_SCAN_THREADS=2
export NWIIU_SHADER_CACHE_DIR="$PRIVATE_TEST_CACHE"
unset NWIIU_PREWARM_LIST NWIIU_PREWARM_SIGS
```

The recipe contains a scan profile, pipeline metadata, signatures and a manifest. Version 2 verification checks the RPX and RPL hashes, selected graphics settings, output file digests and a combined fingerprint of shader inputs under the scan roots. The same executable can ship with different shader assets in another region or content update. A change to unrelated text or music leaves the recipe valid. Recreate version 1 recipes from their local journal before verification. Bundled title catalogs use a separate mechanism and remain unchanged. The scanner reads embedded shader archives in Wii U BFRES v3 external file dictionaries and checks GFD containers at any byte offset in packed data. Use repeated `--root content/path` options to narrow the search. Unresolved records are omitted and can still compile during play.

Regenerate older recipes from the original journal if verification reports a graphics settings mismatch. The manifest now also records `NWIIU_DOT_MODIFIERS`, `NWIIU_MUL_NONIEEE`, `NWIIU_MUL_NONIEEE_OPS`, `NWIIU_FETCH4`, `NWIIU_EXEC_STACK_FIT`, `NWIIU_RT_COMP_MAP` and `NWIIU_LATTE_TRIG_TURNS`. Run both commands with the effective launcher settings exported, including `NWIIU_DOT_MODIFIERS=1` for the shared fast defaults. Twilight Princess HD keeps that setting at `0` for its v81 pipeline list, including in the fast preset. For a recipe harvested with the new generic fast settings, explicitly export `NWIIU_LATTE_TRIG_TURNS=1` during creation, verification and launch. Keep the variable unset for older recipes recorded without it. A change in these settings can change stage IDs even when the guest program bytes are identical.

Launch once with a new empty application cache, then repeat with that cache intact. Check the list selection, scanned and built entries, `SHADER-PREPARE` startup time, and `SHADER-LIVE-COUNT` at exit. A warm driver cache may survive both runs. Keep the original journal, game content and compiled products private.

## Select a smaller development build

An interpreted run with `NWIIU_EXEC_PROFILE=/absolute/path/pcs.txt` periodically writes hex PCs and decimal dispatch counts. Native block entry counts have different semantics. Keep the RPX, manifest and histogram together. An optional earlier snapshot from the same process gives the final scene a lower selection threshold. Profiles contain no identity field, so the selector can verify the executable against the manifest only.

```sh
./build/nWiiUAnalyzer/nwiiu-analyze --config configs/generic.toml \
  "/path/to/code/game.rpx" build/game-manifest.json
python3 tools/wiiu_hot_functions.py "/path/to/code/game.rpx" \
  build/game-manifest.json /absolute/path/pcs.txt build/selected.pcs
python3 tools/native_build.py "/path/to/code/game.rpx" --wiiu-fast \
  --only-functions build/selected.pcs --app "$HOME/Applications/Wii U Partial.app"
```

Add `--before /path/to/earlier-snapshot.txt` to the selector for a scene-specific pass. The output must be a new file. The default selects functions averaging over ten hits per static instruction, or over one hit since the earlier snapshot. Lower `--minimum` for more coverage. Unselected paths retain interpreter fallback. Use a full build for release validation.

When profiling a partial build, pass `--keep build/selected.pcs` to the selector and write to a new output file. This retains previously compiled functions even when their bodies no longer appear in the interpreter histogram. The output counts cover only the current profile. Use selections from the same RPX revision. The tool checks function starts against the manifest, but the selection file itself has no game identity.

### Profile the remaining interpreter work

For a partial build, use a separate diagnostic run with the cooperative guest scheduler. A render thread is fine. Choose an absolute, writable output path and start with a private user directory. The optional window uses the most recently presented swap at slice entry, with an inclusive start and exclusive end.

```sh
NWIIU_USER_DIR="$(mktemp -d)" NWIIU_MUTE=1 NWIIU_HOST_THREADS=0 \
  NWIIU_FALLBACK_PROFILE="$PWD/build/fallback.pcs" NWIIU_FALLBACK_WINDOW=500-650 \
  "/path/to/Partial.app/Contents/MacOS/Launch"
```

The file records interpreter attempts, including short slice tails. Native dispatches and imports are excluded. Counts are written after the window or on normal process exit. Omit the window to cover the whole run. Reuse the selector above with `--keep` or give the recompiler an explicit additional block budget.

```sh
./build/nWiiURecomp/nwiiu-recompile --config configs/generic.toml \
  --chain-blocks --batch-accounting --lean-guard \
  --only-functions build/selected.pcs --extend-profile build/fallback.pcs 10000 \
  "/path/to/code/game.rpx" build/expanded
```

The recompiler preserves the base selection. It ranks remaining functions by the sum of interpreted hits divided by basic block count raised to 0.65, a heuristic balancing frequency and compilation cost. Whole functions are added while they fit. Addresses outside the analysed image are ignored. Use the same executable revision for every input. This produces a combined source selection. Object reuse is a separate build step. Measure a fresh run with profiling disabled and compare matching scenes, focus, controls and shader cache state.

## Companion module blocks

Some titles run most of their game code from modules beside the RPX rather than from the RPX itself. A Unity title is the usual case: the engine is the RPX and the game's scripts are Mono AOT assemblies (`*_dll.rpl`), mounted with `NWIIU_CAFE_LIBS`. The recompiler translates the RPX only, so that code runs on the interpreter (about 30 ns per instruction against about 1 ns for recompiled code). `nwiiu-companion` recompiles the hot part of those modules from a profile. The same idea as the Mario Party 10 board blocks, for the generic line.

The modules are linked before the guest starts, sorted by name into a fixed layout, so the tool can link the same files the same way at build time (`link_cafe_libs`) and emit blocks at their final addresses.

```sh
# 1. profile: cooperative scheduler, a route through the scene to speed up
NWIIU_GUEST_CORES=1 NWIIU_FALLBACK_PROFILE="$PWD/fallback.pcs" NWIIU_FALLBACK_WINDOW=6300-7100 <launch the title>
# 2. block list: module digests + text offsets + instruction counts, no code
./build/nWiiUCompanion/nwiiu-companion plan "/path/to/code/game.rpx" fallback.pcs game.blocks --min-hits 8
# 3. blocks: a local translation unit, picked up by the native build
./build/nWiiUCompanion/nwiiu-companion generate "/path/to/code/game.rpx" game.blocks "$EXPORT.companion.cpp"
cmake -S . -B build/game -DNWIIU_GENERATED_PROGRAM="$EXPORT" ...   # or -DNWIIU_COMPANION_SOURCE=<file>
# 4. run with the word
NWIIU_COMPANION_NATIVE=1 <launch the title>      # boot line: COMPANION-NATIVE offered= installed= changed= blocked=
```

A block is a straight-line range of at most 64 instructions. Planning starts one wherever the profile shows execution entering a run and ends it at a branch, before the next start or before code the profile did not see. Code outside the list keeps running on the interpreter, so a list from one scene is safe everywhere and only faster where it was profiled; profile more scenes and merge to widen it. The list is tied to each module file by SHA-256: a different module version generates nothing. At start the runtime installs a block only when guest memory at its address holds exactly the bytes it was generated from, in executable, non-writable memory, with no import address, loader-routed branch site (other than the block's own last instruction) or host patch inside. `NWIIU_COMPANION_VERIFY=1` re-checks the bytes on every entry; `NWIIU_COMPANION_VERIFY=2` with `NWIIU_GUEST_CORES=1` is the lockstep check: each block entry is also interpreted and compared register by register and stored byte by stored byte (exit line `COMPANION-LOCKSTEP blocks= mismatches=`). Run the lockstep once over the profiled route for every new block list before turning the word on. Keep the generated unit and the profile private; the block list holds no code.

## Dr. Luigi US findings, 14 December 2026

The test reached Operation L, one player, Classic with a private save, muted audio and Metal at 1280×720. The ARM64 build selected 1,841 of 19,224 functions. Results apply to this route and warm local cache. They do not establish cold-start performance on another Mac, sound, save reload or complete game compatibility.

| Measurement | Observed |
| --- | --- |
| Before texture changes, board transition | 54.15 ms including 33.4 ms in textures and 27.8 ms within that in decode |
| Early batch of 20 texture decodes, separate diagnostic passes | 17.8 ms before, 0.8 ms after |
| Packaged build with per-frame cost tracing | 31.49 ms maximum across the route |
| Final packaged replay, 3,398 intervals | 27.15 ms maximum at the screenshot, 25.30 ms maximum elsewhere |
| Swaps 2510–2799, 290 intervals | 59.94 FPS, p95 17.27 ms, p99 17.83 ms |
| Shader preparation | 16 pipelines prewarmed, zero live translations or pipeline builds |

The final replay reached Game Over by the capture at swap 3000. Its TV and GamePad images matched. The measurements include loading, input and capture costs. Several changes were enabled together, so the end-to-end gain cannot be attributed to a single flag.

## Carrying the findings to MP10 and other titles

- Check for diagnostic shader translation first. The trace path can retranslate a shader outside the cache counters. A clean pipeline log alone cannot rule it out.
- Compare texture decode and upload against guest thread time. The shared helper copies complete 8×8 RGBA8 microtiles using two contiguous 16-byte runs per row. It requires a bounded snapshot and supported layout. Partial tiles, BGRA, legacy tiling and unsupported layouts keep the previous path. Check against the scalar decoder with `NWIIU_TEX_FAST_DECODE_VERIFY=1` in a separate shared-runtime pass.
- When texture cost falls and a loader still dominates, sample its PC range and check how often it yields. The Dr. Luigi loader spent time in a circular byte-copy loop. This is a profiling lead for other games. Never transfer its PCs or substitute its code by address.
- Use the title's own swap interval. Dr. Luigi requested one 59.94 Hz vblank per flip. Adding another 60 FPS limiter gave about 58.7 FPS. Retain a game's interval and check guest clock speed before concluding that a frame-rate change is a gain.
- For MP10, compare the same focused Mushroom Park approach, board title and Welcome windows. Check text, cutouts, TV and GamePad output before accepting a speedup. Use `NWIIU_MP10_TEXTURE_FAST=0` for the scalar control and `1` for the accelerated path. This changes all MP10 texture fast paths together. No MP10 gameplay FPS gain has been measured in this change.
- For Nintendo Land, measure startup callbacks and input readiness before selecting a gameplay window. Keep each title's region, controller requirements, saves and cache independent.

## Ordered uploads with prepared draw submission

A caller that has finished decoding a fresh static texture can hand off its
owned byte vector to the encoder. Use `PreparedSubmission::upload` only when
the destination survives until the consumer retires the work. The queue
publishes the preceding partial draw batch and its upload together. A later
draw sees the upload first. This removes one producer wait per eligible
texture. It does not change the sampler, shader cache or color conversion.

The MP10 profile opts in with `NWIIU_PREPARED_SUBMIT=1` and
`NWIIU_PREPARED_UPLOADS=1`. The option defaults to off outside the fast preset. Serial submission
and allocations over 4 MiB wait for the encoder. A 16-slot queue holds at
most 64 MiB of pending pixel allocations. Updates to existing textures,
borrowed buffers and render targets use the existing synchronous path.
Texture destruction still drains the queue. Host retirement and GPU
completion are separate events.

In two reversed-order comparisons on the US Mushroom Park replay, the first
board frame took 181.8 and 181.9 ms with synchronous uploads and 144.0 and
142.6 ms with queued uploads. This was a warm pipeline cache. All four
matched 521 reference draw counts and had zero live compiles. A separate
capture matched all 22 reference frames byte for byte. The Welcome window
remained around 51 FPS. Measure the first resource-heavy frame separately
from steady gameplay when evaluating another title. Shared-runtime games
already have a different staging path under `NWIIU_TEX_UPLOAD_BATCH`.

## Short guest calls and compiler profiling

Set `NWIIU_CHAIN_LEAVES=1` **when generating** a project with
`--chain-blocks` to try a direct native return through a single PowerPC
block ending in a plain `blr`. The generator requires a direct linked
branch, an eligible callee and an eligible return site. It rechecks the
returned PC, chain permission, instruction budget and patches before
tail-jumping into the continuation. No recursive guest stack is built.
Unresolved edges fall back to dispatch. Regenerate with the variable unset
to compare. The native builder uses separate work directories.

For MP10 compatibility builds the combination of this flag and
`--wiiu-fast` also selects `--batch-accounting`. A block that reads the
time base retains per-instruction counting. Faults reconstruct the count
through the faulting instruction. Dynamic modules retain their own guards
and accounting. The shared fast builder already requests batched accounting.

Clang IR profiling can be tested independently of guest chaining. Use separate
CMake build directories and keep identical generated sources, architecture,
compiler version and optimisation level. Add the options below to the usual
runner configure commands. Supply absolute paths in a private work directory.

1. Create an empty raw profile directory. Configure training with
   `-DNWIIU_PGO=gen-ir -DNWIIU_PGO_PROFILE=/absolute/path/raw`.
2. Build and run representative scenes. Allow the program to exit cleanly.
   Retain only the runner profiles. Building other targets in this tree can
   also produce profiles. Exclude all training runs from timings.
3. Merge those files with `xcrun llvm-profdata merge -o /absolute/path/play.profdata /absolute/path/raw/*.profraw`.
4. Configure the comparison with
   `-DNWIIU_PGO=use-ir -DNWIIU_PGO_PROFILE=/absolute/path/play.profdata`.
   To measure cross-file optimisation, compare a second build adding
   `-DNWIIU_LTO=thin`. The older `gen` and `use` modes form a separate pair.
   Keep raw and merged profiles local and retrain after source changes.

The same compiler settings are available through the native builder. Use
`--wiiu-train DIR` for instrumentation and `--wiiu-profile FILE` for profile
use. `--wiiu-thinlto` enables ThinLTO independently. These options are
Wii U only. Changing the profile contents invalidates cached objects.
A full build can require substantial disk space and link memory. For a
small test, pass the same `--only-functions` list to both builds.

```sh
umask 077
work=$(mktemp -d)
game="/absolute/path/to/your/game.rpx"
export NWIIU_CHAIN_LEAVES=1
python3 tools/native_build.py "$game" --wiiu-fast --wiiu-train "$work/build-profiles" --app "$work/Training.app"
mkdir "$work/run-profiles"
# Use a private save root and a separate profile filename for the game.
NWIIU_MUTE=1 NWIIU_USER_DIR="$work/training-data" LLVM_PROFILE_FILE="$work/run-profiles/play-%p.profraw" "$work/Training.app/Contents/MacOS/Launch"
xcrun llvm-profdata merge -o "$work/play.profdata" "$work/run-profiles/"*.profraw
python3 tools/native_build.py "$game" --wiiu-fast --wiiu-profile "$work/play.profdata" --wiiu-thinlto --app "$work/Optimised.app"
unset NWIIU_CHAIN_LEAVES
```

A local experiment profiled selected hot guest blocks and runtime units while
reusing existing compiled shards. The expanded profile covered 19,257 blocks
and one loaded module. Across two warm, focused runs it averaged 55.56 FPS
in Welcome, rising to 58.11 with ThinLTO. Approach and title averaged 60.00
and 59.99 with ThinLTO. These figures describe a partial rebuild and a short
fixed route. A clean fast build does not include this training data. Repeat
the same camera windows, verify the draw trace and check images separately.

The compatibility runtime now keeps the same single patch-presence flag as
the shared runtime. A nonempty patch list or an active diagnostic range still
requires the original checks. Replacing or clearing the list recomputes the
flag. In the matched pair with this change, Welcome moved from 57.75 to
58.33 FPS and p95 fell from 18.33 to 17.93 ms. This is a small effect relative
to the variation between sessions.

## Cooperative loading during presentation waits

The fast compatibility launcher pairs `NWIIU_GUEST_CLOCK=1` with
`NWIIU_PACE_VSYNC_SLEEP=1`. After the first display swap, the cooperative
scheduler uses elapsed time for the guest clock. A synchronous single-interval
flip requested early sleeps the requesting guest thread until it can retry.
Other runnable guest work uses the remaining interval. The renderer still
enforces its display cap. No extra interval is charged to a late request.
Host-thread and asynchronous render paths bypass the new flip wait.

Repeated voluntary yields during a pending flip can keep an entire host core
busy. After 32 short yields, the scheduler checks each runnable peer, pending
callbacks, timers and the sleeping presenter. The idle wait is bounded by
400 microseconds and leaves 100 microseconds before the earliest known
deadline. Set `NWIIU_FLIP_BACKOFF=0` to compare CPU time. The setting has no
effect on a guest thread doing sustained work.

Fast builds also use `NWIIU_FS_READ_BULK` and `NWIIU_MEMCPY_FAST` for suitable
file reads and memory operations. Set both to zero together with both clock
options to compare against the previous loading behavior. Keep the same
recording and shader seed, realign by board draws and inspect the fade
separately. A swap that starts drawing the board may still have an opaque
loading overlay.

Local focused Mushroom Park measurements on a partial profiled build found
the clear board about 2.8 seconds after character confirmation, previously
about 42.5 seconds. Park and Title averaged 59.99 FPS. Welcome averaged
56.10 across two 81-frame samples, with p95 of 19.27 ms. The first board
frame, its successor and a later burst of guest work still miss the frame
budget. Tighter loading can also concentrate work in individual loading
frames. These are warm measurements on one Mac. They do not establish
stable 60 FPS or speedups for other titles.

## Counted byte copies

The Wii U generators can combine the remaining iterations of a PowerPC
`lbzu`, `stbu`, `bdnz` loop with unit strides and three distinct registers.
The first iteration runs normally. The existing chain guard checks the
self-edge before the shortcut. It can copy only whole iterations inside
the current instruction budget, preserving the final loaded byte, both
pointers, CTR and the resume PC.

With native chaining active, set `NWIIU_COPY_LOOPS=1` during both generation
and launch to opt in. The native builder uses a separate build directory for
this experiment so the standard generated code stays unchanged.
The default is off, including in fast builds. Set it to `0` for a same-binary
comparison. Unsupported mappings, memory tracing, address wrap, host guest
threads, forward overlap that reads its own writes, and validation failure
use the original loop. Regenerate older shards before testing this setting.
It does not change vertical blank timing or the speed of the guest clock.

### Experimental parallel guest and live renderer

For local testing with a compatible shared Wii U runtime, compare identical scene inputs with a cloned cache and a separate save directory for each run. Start with the cooperative threaded preset. Then add these settings together to the same invocation.

```sh
NWIIU_HOST_THREADS=3 NWIIU_PARALLEL_RENDER=1 NWIIU_RENDER_THREAD=1 NWIIU_RENDER_THREAD_SNAP=2
```

The first option runs three Cafe cores on separate workers. The scheduler lock also serialises HLE calls, so only one worker may own the graphics command producer at a time. SDL and the ring consumer stay on the main thread. Workers respect pinned contexts, affinity, borrowed callbacks and the configured `NWIIU_STARVE_GUARD_MS`. The guard remains disabled when unset. Apple workers request the same QoS as the existing cooperative live renderer.

For this legacy `NWIIU_HOST_THREADS` comparison, leave `NWIIU_GUEST_CORES` unset. A valid `NWIIU_GUEST_CORES` setting takes precedence and retains its existing live renderer policy. The legacy path requires an explicit parallel opt-in and level 2 draw snapshots with multiple workers. Without these settings, the renderer retains its existing synchronous fallback for threaded guest execution. Leave `NWIIU_ASYNC_RENDER` off for this comparison. Return to `NWIIU_HOST_THREADS=0` for cooperative execution. Check the startup log for both HOSTTHREADS and RENDER-THREAD and compare actual motion, pacing, callback delivery and save reloads. A ticket fence orders submissions but cannot guarantee that independent guest code never mutates resources outside a snapshot. Use `NWIIU_RENDER_THREAD_VERIFY=1` only in separate diagnostics. This experimental combination is off by default.

### Local renderer and worker checks

For shadowed multipass scenes, verify the context restored after movie playback before changing textures. Missing register restoration can leave a valid blend equation disabled. Inspect the alpha channel used in lighting separately from the final TV RGB. The generic fast launcher uses a revision-bound preset for Sonic Boom USA v16, enabling `NWIIU_CONTEXT_REGS=1`, `NWIIU_POS_INVARIANT=2` and `NWIIU_FETCH4=1`. It preserves explicit overrides and leaves custom profiles and pinned catalogues alone. A writable pipeline journal rewrite now copies shader inputs and cube metadata when moving records to a new key. A warm pipeline still needs these inputs for later changes of shader settings.

For local parallel performance tests, keep the render worker and input route fixed. Compare `NWIIU_HEAP_FAST=1` with `NWIIU_HEAP_FREE_FAST=1` against the normal expanded heap. The separate `NWIIU_AX_WORKER=1` switch runs frame callbacks on guest worker storage on the registered core. Test audio and save behaviour independently before promoting experimental options.

Use `NWIIU_GPU_TIME=2` for a separate Metal diagnostic. Compare GPU busy time to full frame time, including CPU wait intervals. Avoid host sampling during timed comparisons. Match scene landmarks after cinematics since cutscene skips can become pause requests if load timing changes. Inspect motion, text, transparency and focus in addition to average FPS.


### Diagnostic checkpoint compatibility

The shared Wii U runtime writes v6 checkpoints to preserve controller calibration and repeat settings, thread deallocators and audio registration state. It still reads compatible older checkpoints, including v5. Older runtimes cannot load v6, so keep a copy before resaving. This format is independent of normal in-game saves.

# Profiling Wii U performance on Apple silicon

Use the [build guide](dual-native-build.md) for dependencies. This experimental preset targets Wii U apps. It makes no changes to the Wii backend or to installed apps. Use separate app names for comparisons.

```sh
python3 tools/native_build.py "/path/to/your/game" --wiiu-fast --app "$HOME/Applications/Wii U Trial.app"
```

The builder isolates the fast build from the standard one. Shared-runtime builds opt into native PowerPC regions, guarded block chaining, batched accounting and the launcher defaults in [native_build.py](../tools/native_build.py). These include frame pacing, faster guest memory, vertex reuse, asynchronous display copies, texture preload and shader prewarm. Explicit runtime values take priority. The exact US Dr. Luigi RPX also gets its tested region and thread starvation guard. Other revisions keep their own settings.

The full US Mario Party 10 profile retains its own renderer and runtime settings. With the flag it also requests native regions at generation time. Both renderers use the same bounded RGBA8 tile decoder. For MP10, using `--only-functions` selects the shared development runtime and bypasses the full profile and its RPL build. Keep those runs separate.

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

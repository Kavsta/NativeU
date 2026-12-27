# Bringing up a Wii U title

## Start from the bringup-fast template

A new title starts from the built-in `bringup-fast` profile instead of the empty correctness set, so every
bring-up run is measured at speed. Measuring without the speed sets understated Yoshi's cutscene about 3x
(7.5-9.5 fps -> 29.4-29.8 fps, the game's own 30 fps target).

1. Copy the template config and fill in the placeholders (name, title id, executable sha256):

   ```
   cp configs/_template-bringup.toml configs/<title>.toml
   ```

   The copy already names the chained generator flavour (`[generator] chain_blocks / batch_accounting /
   lean_guard`) and has one profile section, `[env_profile.template]` with `base = "bringup-fast"`. Rename the
   section to `<title>` (and add `[env_profile.<title>-fast]` only if you want a plain, no-speed profile too).
2. Run with `NWIIU_PROFILE=<title> NWIIU_TITLE_CONFIG=configs/<title>.toml`.
3. When a row misbehaves, drop it: set it in the title section (`NWIIU_X = "0"`; a title row wins over the base, and
   an `NWIIU_X=0` in the environment wins over both) and write one comment line saying what broke and in which run.
   Rows that only this game needs go in the same section, below the `base` line.
4. Keep diagnostics out of the profile: unpaced harvest runs, frame dumps, flight recorder, FPS-in-title, stats and
   traces are per-run command-line switches. A unit test (`env_profile_test`) fails if a shipped profile contains
   `NWIIU_HARVEST_UNPACED`, `NWIIU_SWAP_PACE=0`, or any harvest, dump, stats, trace or frame-times row.
5. Shader list: harvest it per `docs/games/bringup-shader-list.md`, then uncomment `[shader_list]`. The list is
   keyed with the template's correctness rows, so re-harvest after adding or removing a row that changes the
   pipeline key (instancing, raster state, formats).
6. Pad: the stick-emulation hold bits and the lock-free pad thread are runtime defaults (pad PR
   computerguy526/NativeU#4), not profile rows.

### What the template contains

`bringup-fast` = `nativeu-fast` (the launcher's speed set + SHADER_OPTIMIZE, SHADER_LIST / SHADER_OPT_CACHE
prewarm plumbing, chained dispatch, GPU batching) + `nativeu-threaded` (render thread, resident geometry) + the
rows below. A correctness row is in the template only if it is on in at least two validated titles or is generic by
design (matches Cemu and is a no-op for a title that never uses it). The unit test checks every claim below against
the checked-in WWHD, TPHD and Yoshi profiles and the built-in Color Splash profile.

| Row | Value | Evidence |
|---|---|---|
| `NWIIU_SWAP_PACE` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_FPS_CAP` | 60 | generic by design, Yoshi |
| `NWIIU_PACE_VSYNC_SLEEP` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_IDLE_SKIP` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_SWKBD` | 1 | WWHD, TPHD, Yoshi |
| `NWIIU_POS_INVARIANT` | 1 | WWHD, TPHD, Yoshi |
| `NWIIU_SHADER_MASK` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_CUBE` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_FETCH4` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_COMP_REPLICATE` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_SPI_MAP` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_VTX_INT` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_MUL_NONIEEE` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_DOT_MODIFIERS` | 1 | WWHD, Yoshi |
| `NWIIU_EXEC_STACK_FIT` | 1 | WWHD, Yoshi |
| `NWIIU_EABI_STACK_ARGS` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_TEX_SAMPLE_C` | 1 | WWHD, TPHD, Yoshi |
| `NWIIU_DL_PATCH_SHADERS` | 1 | Color Splash, Yoshi |
| `NWIIU_DL_SAMPLER_VALUE` | 1 | WWHD, Yoshi |
| `NWIIU_DL_DEPTH_VIEW` | 1 | WWHD, Yoshi |
| `NWIIU_STATE_REGS` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_RASTER_STATE` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_ALPHA_TEST` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_SAMPLER_STATE` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_BLEND_CONSTANT` | 1 | WWHD, Yoshi |
| `NWIIU_POLY_OFFSET` | 1 | WWHD, TPHD, Yoshi |
| `NWIIU_MRT_ACTIVE` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_RT_FORMATS` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_RT_MIP` | 1 | WWHD, TPHD, Yoshi |
| `NWIIU_RT_COMP_MAP` | 1 | WWHD, Yoshi |
| `NWIIU_RT_DIRECT_SAMPLE` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_SURFACE_CACHE` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_GPU_COPY` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_DEPTH_SAMPLE_FIX` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_DEPTH_COPY` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_DEPTH_ARRAY` | 1 | WWHD, Yoshi |
| `NWIIU_DEPTH_ONLY_PASS` | 1 | WWHD, Yoshi |
| `NWIIU_EXPORT_BURST` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_TEX_SRGB` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_SCAN_SRGB` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_TEX_SNORM` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_TEX_MIPS` | 1 | WWHD, TPHD, Color Splash, Yoshi |
| `NWIIU_TEX_R16` | 1 | WWHD, TPHD, Yoshi |
| `NWIIU_TEX_ARRAY` | 1 | WWHD, Yoshi |
| `NWIIU_SHADER_ASYNC` | 1 | WWHD, Yoshi |
| `NWIIU_PIPELINE_RETRY` | 1 | WWHD, TPHD |
| `NWIIU_INSTANCE_FETCH` | 1 | TPHD, Yoshi, Color Splash |
| `NWIIU_INSTANCING` | 1 | TPHD, Yoshi |
| `NWIIU_DL_COPY_REPLAY` | 1 | generic by design, Yoshi |
| `NWIIU_CONTEXT_REGS` | 2 | generic by design, TPHD, Yoshi |

Swap pacing is on (`SWAP_PACE=1`, `FPS_CAP=60`): levels that set swap interval 1 run at 60 fps and hubs that set 2 at
30, on the 59.94 Hz grid, independent of the display refresh. Async shader builds run at QoS utility by default.

Deviations (a validated title that does not set a template row is documented, not an error): TPHD sets
`NWIIU_CONTEXT_REGS=1` and `NWIIU_POLY_OFFSET=2` (the template value includes the render-target restore); WWHD and
TPHD do not set the Yoshi-found `DL_COPY_REPLAY`; Color Splash keeps its own MetalFX / presentation rows and
`POS_INVARIANT=2`. `env_profile_test` prints the per-title count of template rows each title does not set.

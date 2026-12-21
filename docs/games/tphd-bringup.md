# Twilight Princess HD on the shared Wii U runtime

## USA v81 · Playable through Ordon Spring

The [native builder](../dual-native-build.md#twilight-princess-hd) supports two v81 profiles. Both releases use the same executable. Their title IDs select different console settings and save directories.

| Release | Product | Base title ID | Profile |
| --- | --- | --- | --- |
| USA | WUP-P-AZAE | `000500001019E500` | [US v81](../../configs/tphd-us-v81.toml) |
| Europe | WUP-P-AZAP | `000500001019E600` | [EU v81](../../configs/tphd-eu-v81.toml) |

Supply your own complete dump. Keep the game folder in place when moving the app. The app sets `NWIIU_PROFILE=tphd` and points `NWIIU_TITLE_CONFIG` at its bundled regional TOML. A standalone runner needs both variables. Set `NWIIU_SHADER_CACHE_DIR` to a writable per-title directory for local shader preparation.

### US test on Apple M4, 14 December 2026

The packaged runner reached controller selection, Link and Epona name entry, the waterfall opening and the item screen. A private test runner using the same shared runtime and scripted Pro Controller input verified movement, camera rotation, conversation, the forest path transition and the approach to Epona at Ordon Spring. No warp, imported save or scheduler override was used.

The game requests one frame every two refreshes, targeting **30 FPS**. With the fragment optimiser off, Metal waits left the controller selection screen running slowly. The lower-priority save thread stayed ready at the same instruction in two samples. Asynchronous display copies alone did not restore progression. With `NWIIU_SHADER_OPTIMIZE=1` and synchronous display copies, the game advanced normally. The US profile enables the optimiser and caches its results. If controller selection stalls, check for SPIRV-Tools and SPIRV-Headers at configure time. A warm cache can legitimately report zero optimiser runs.

| Background-visible sample | Mean FPS | Median frame | p95 | Worst |
| --- | ---: | ---: | ---: | ---: |
| Waterfall opening | 29.97 | 33.35 ms | 34.46 ms | 53.79 ms |
| First movement and camera | 30.06 | 33.39 ms | 34.56 ms | 59.84 ms |
| Forest path | 30.17 | 33.30 ms | 35.00 ms | 60.19 ms |
| Spring approach | 29.59 | 33.32 ms | 38.59 ms | 75.86 ms |

These are short diagnostic windows with captures and adjacent frames excluded. Guest clock ratio was 1.000. Sampling and pacing jitter can put a short window just above 30 FPS. Longer stalls occurred during startup. No full-game performance claim is implied.

The US shader pack and RPX resolved all **1,830 pipeline records** and **1,217 vertex signatures** in the existing v81 list. The first empty-cache run took 60.55 seconds to prepare with optimisation off. The optimised gameplay run used a populated cache and logged zero live translations, new pipelines or shader stalls through swap 8,635. These timings used different settings. Keep `NWIIU_DOT_MODIFIERS` off for this list. Turning it on changed the vertex keys and left all 1,830 entries unresolved. The fast app preset now preserves that default for both v81 profiles.

The private run produced nonzero 48 kHz stereo samples through a dummy audio device. Audible quality, physical controllers, GamePad mode, saving and reloading, Ordon Village entry and later play remain unverified. The European tall-grass issue below remains open. The US run also reported an unresolved `coreinit::OSSwitchFiberEx` import on exit.

## European v81 bring-up notes

[NativeU PR 1](https://github.com/computerguy526/NativeU/pull/1) reports control in Ordon from a New Game and short sessions from 23 community saves. With 1,831 pipeline records, the contributor reported zero live compiles and a steady 30 FPS on an M6 Mac with Metal. Some grass and light shafts are missing. Long sessions remain unverified. The [load sequence](../../tools/tphd-pad-load1.txt) is an input script and requires your own compatible save.

Both v81 profiles enable pipeline retries. The shared list adds one record to the 1,830 used in the earlier US test. The US results above refer to that earlier list.

The following observations and timings come from the earlier European profile work.

## Gates (`NWIIU_PROFILE=tphd`)

The Wind Waker HD rendering gates as the starting point, plus three gates the
boot needs:

- `NWIIU_PACE_VSYNC_SLEEP=1`: the render thread (priority 16) shares core 1
  with the loader threads (priority 17). Without guest-blocking vsync/flip
  waits it never leaves the run queue and the boot loading screen never
  finishes.
- `NWIIU_ALARM_FIRE=1`: the boot spins in `OSYieldThread` until its periodic
  OSAlarm callback has run; alarms used to be stored but never fired.
- `NWIIU_EABI_STACK_ARGS=1`: import arguments 9 and later are read at
  `r1+8` (stencil ops, polygon-offset enables).

Plus the 18 correctness gates validated on Color Splash and Wind Waker HD
(`RT_DIRECT_SAMPLE`, `SURFACE_CACHE`, `GPU_COPY`, `STATE_REGS`, `RASTER_STATE`,
`ALPHA_TEST`, `SAMPLER_STATE`, `RT_FORMATS`, `TEX_SNORM`, `TEX_MIPS`,
`MRT_ACTIVE`, `DEPTH_SAMPLE_FIX`, `DEPTH_COPY`, `EXPORT_BURST`, `SPI_MAP`,
`VTX_INT`, `TEX_R16`, `TEX_SAMPLE_C`). Without them the title attract scene
drew its terrain and cliffs flat white / magenta, the title logo as a pale
quad, and render targets went through CPU readback (loading screen 11 fps,
attract 13 fps); with them the attract scene, logo and title screen render
like the console (25 / 20 fps).

Plus `NWIIU_MUL_NONIEEE=1` (legacy Latte MUL / MULADD: 0 times anything,
including inf, is 0). The map shaders run the GX light loop over all eight
lights and normalise the unused ones (colour 0, attenuation 0): with IEEE
products `0 * inf` is NaN, the lit vertex colour turns into 0, and only the
fog term was left: the Ordon forest, cliffs and spring water came out black
(white speckles = the specular on top) and the attract light shafts were
missing. With it the opening cutscene matches Cemu (swap 3240: mean colour
within 0.4/255, MAD 0.97/255; before 10.7). Earlier A/Bs that found "no
difference" ran stale shaders: the stage cache key did not include the gate.

And `NWIIU_SI_MODEL=1`: the game links the SDK GameCube PAD library, which
polls the legacy serial interface through `__OSReadRegister32Ex` interface 6.
Without a model every register read 0, all four GameCube ports looked
connected, and since the game runs with its development flag set it drew the
JSystem JUTProcBar CPU/GPU meter (shown while PAD port 3, the debug pad, is
connected) along the bottom of the loading screen, the attract scene and the
title. The model reports "no controller" on every polled port, like Cemu.

## Speed gates (also in `NWIIU_PROFILE=tphd`, tphd-perf 2026-12-08)

All exact (same frames / bytes), measured on box 3 with the frame-cost census
(render thread ms/frame at the title attract scene, one binary, gates off -> on):

- `NWIIU_SURFACE_COPY_TABLE=1`: GX2ConvertDepthBufferToTextureSurface is a
  guest-RAM copy (the game then peeks the texture through the tiling aperture);
  per-pixel tiling math 15-17 -> 0.56 ms.
- `NWIIU_SCAN_COPY_TABLE=1` + `NWIIU_SCAN_COPY_FAST=1`: guest scan-buffer copy.
- `NWIIU_GMEM_FAST=1`: guest memory arena (DCZeroRange 0.5 -> 0.1 ms).
- `NWIIU_RT_SNAPSHOT_GPU=1`: a draw sampling a live RGBA8 render target takes a
  GPU copy instead of download + wait + upload; draw bucket 23-27 -> 3-4 ms.
- `NWIIU_APERTURE_FAST=1`: the per-frame depth peek through
  GX2AllocateTilingApertureEx reuses the de-tiled window when the surface bytes
  are unchanged; 9-10 -> 0.6 ms.

Chained runner (`configs/tphd-eu-v81.toml` `[generator]`: chain_blocks, batch_accounting,
lean_guard; the profile sets `NWIIU_NATIVE_CHAIN=2` + `NWIIU_BLOCK_CHAIN=1`): render
thread 32 -> 21 ms/frame at the title attract, 19.6 -> 13.7 ms on the loading
screen. Regenerate (`nwiiu-recompile --config configs/tphd-eu-v81.toml ...`) and
rebuild to get it; a box without room for the 1.3 GB export can stream it with
`--tar - | zstd | ssh <build box> 'zstd -dc | tar -x'`.

Optional, +1 frame of present latency (not in the profile): `NWIIU_SCAN_ASYNC=2`
+ `NWIIU_SCAN_SKIP_DRC=1` take the TV readback off the render thread
(GX2CopyColorBufferToScanBuffer 10.3 -> 2.6 ms, 30.0 fps steady at the title).

Render thread 104 -> 38 ms/frame at the title; the boot loading screen runs at
the 30 fps vsync cap. The boot is frame-paced (the 3D attract scene starts at
swap ~1830 at 10, 18 and 30 fps alike), so title time is bounded by 30 fps.
These numbers were measured before the correctness gates above joined the
profile (render targets then went through CPU readback, which `RT_SNAPSHOT_GPU`
targets); with `RT_DIRECT_SAMPLE` on, `RT_SNAPSHOT_GPU` mostly has nothing to do.

## What the bring-up added to the shared runtime

All generic, with unit tests; Color Splash and WWHD behave as before (new
behaviour is either unreachable for them or behind a default-off gate):

- per-thread GQRs (`psq_l`/`psq_st` with any GQR, `mtspr`/`mfspr` (U)GQR,
  `ps_res`); the game reprograms UGQR1/6/7;
- `_iob` data import in a section that ends mid-entry;
- OSAlarm dispatch (`NWIIU_ALARM_FIRE`);
- the missing coreinit / zlib125 / nn_* / padscore / vpad / gx2 imports
  (semaphores, condition variables, thread suspend/priority, FS async results
  through the message queue, inflate on host zlib, amiibo "no tag", tiling
  apertures, ...);
- analyzer: indirect tail calls (`bctr`) classified (828 unresolved -> 0);
- GX2: empty uniform blocks / attribute buffers unbind instead of faulting;
  triangle fans and quad strips expand; line lists / strips / loops draw
  with a line-list pipeline (`NWIIU_PRIM_LINES`, in the profile: the map
  widget's outlines on the GamePad map and the TV minimap); point draws are
  skipped (logged once as `PRIM-SKIP`);
- `NWIIU_STUB_MISSING_HLE=1` bring-up aid (missing imports return 0 and log).

## Interpreter-only preview runner and slow hosts

`nwiiu-recompile --interpreter-only` builds a renderer runner without any
recompiled block in a minute (see the build guide). It runs the menus at about
10 fps, and there the render loop (priority 16, core 1) never waits for the
next retrace, so the priority-17 save thread on the same core never runs: after
the Controller Selection the game waits for its save data forever. Cafe OS is
strictly priority-preemptive, so this is not a runtime bug; for slow runs set
`NWIIU_STARVE_GUARD_MS=20` (default off, not in the profile), which hands a
thread starved for 20 ms of guest time one scheduler quantum. The native runner
at the 30 fps cap does not need it.

## State

The native runner (chained flavour, `NWIIU_PROFILE=tphd`) boots, plays the
attract scene, reaches the title, the Controller Selection (GamePad
detected, A confirms), the name entry and the opening cutscene in game. The in-game
environment (forest, cliffs, spring water) and the attract light shafts render
like Cemu since `NWIIU_MUL_NONIEEE` joined the profile.

## Character shadows and the Pro Controller (tphdgfx 2026-12-08)

- Real-time shadows: the game draws its shadow casters into one texture with CB
  ROP3 0xEE (logical OR, one colour channel per caster group) and re-draws the
  ground under each shadow with GX2 polygon offset. Metal has no logic ops, so
  the casters overwrote each other (shadows missing or cut), and without the
  offset the receivers z-fought with the ground (blocks and stripes in every
  shadow). `NWIIU_ROP_BLEND` (OR as MAX blend, exact for these 0/1 masks) and
  `NWIIU_POLY_OFFSET=2` (constant in the D24S8 buffer's own units; `=1` would
  treat it as D16, 256 times too much bias) are in the profile; the result matches Wii U hardware
  captures (complete solid silhouettes). The box-3 Cemu reference (MoltenVK, no
  logic ops) shows the copy look and is not a reference for shadows.
- Controller: `NWIIU_KPAD_PRO=1` in the profile puts a Wii U Pro Controller on
  KPAD channel 0 (TV-only play: items, Collection and menus on the TV). The
  game's connect callback (channel, reason) probes it (type 31) and registers
  it at boot and reads KPAD from then on (the GamePad goes idle once the first
  Pro sample is read); the Controller Selection preselects the Pro Controller
  (A confirms; the existing pad scripts work unchanged, PLUS now opens the item
  screen instead of the GamePad pause). `NWIIU_KPAD_PRO=0` brings back the
  GamePad.
- Known open item: the tall grass tufts (one indexed draw per frame in Cemu and
  on hardware) are never issued by the game in our runner (not a renderer drop:
  no gap in the draw sequence, all files open); next step is the game side.

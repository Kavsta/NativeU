# Yoshi's Woolly World (EU v16) on NativeU

The EU v16 profile is part of NativeU. See the [experimental Switch target](../switch.md) for separate console checks. The contributor measured these results on an Apple silicon Mac
(Metal, 2026-12-20); nothing here is a release claim. No game data, saves or frames are in the repository.

## Status

- Boots through the controller screen, title, file and mode select, the intro cutscene and Craft Island, then into
  World 1-1 (level card, START) with the scripted pad route `tools/yoshi-pad-11.txt`.
- Cutscene 3D renders correctly. Root causes fixed (checked draw by draw against Cemu): copied display lists
  (`NWIIU_DL_COPY_REPLAY=1`), MRT slot restore on context switch (`NWIIU_CONTEXT_REGS=2`), multi-block uniform
  fetches, and stream-out execution.
- Particle shards fixed (2026-12-20/21): the effect sprites (Kamek's spell and sack, the zap, Kamek disappearing at
  the end of the intro, yarn-ball hits) are instanced quad-list draws with per-instance fetches. With
  `NWIIU_INSTANCE_FETCH=1`, `NWIIU_INSTANCING=1`, `NWIIU_VTX_RANGE=1` they de-instance on the CPU and show as glow
  puffs and confetti like the reference video, instead of screen-wide shards. A real yarn-ball throw is not verified yet.
- Level transition artefacts (level background missing during the page reveal) are a cold-shader effect, not a renderer
  bug: draws skipped by `NWIIU_SHADER_ASYNC` until their pipelines are built. The cure is list coverage of every level.
- Shader async build workers run at QoS utility (`NWIIU_SHADER_ASYNC_QOS`, default 1) so first-visit builds do not take
  cores from the game threads; an in-game A/B of the level dips is still owed.
- Analog stick: Yoshi reads the stick through the VPAD cross-stick emulation hold bits. The stick now drives Yoshi (map
  cursor and in-level movement) through NativeU's VPAD stick emulation (pad PR computerguy526/NativeU#4, merged into this
  branch); the control run passed. A real-controller test and the PM smoke run are still pending.
- Vsync grace at swap interval 1: a 4 ms grace in the yoshi profile (1-1 p95 24.5 -> 20.7 ms, world map stays 30 fps).
- New switches from the pacing/audio work: `NWIIU_HARVEST_UNPACED=1` (harvest runs only; no shipped profile sets it) and
  the audio underrun meter / jitter cushion (`NWIIU_AUDIO_STATS`, `NWIIU_AUDIO_CUSHION_MS`, both off by default).
- Frame dumps are written as RGB. The game's final composite has alpha near 0 over the 3D area, which made raw dumps
  look blank in viewers that honour alpha (`NWIIU_FRAME_DUMP_ALPHA=1` keeps raw alpha).

## Measured

| Item | Result |
|---|---|
| Intro cutscene, profile `yoshi` alone | 7.5-9.5 fps, about 650-865 Metal command buffers per frame |
| Intro cutscene, `yoshi-fast` (`nativeu-fast` + `nativeu-threaded`) | 29.4-29.8 fps (the game's own 30 fps target), 18 command buffers per frame, about 8 ms guest main thread, about 9 ms GPU per frame |
| Shader list | 2747 pipeline records (keyed with the INSTANCE_FETCH/INSTANCING/VTX_RANGE rows, yoshi-fast; intro, 1-1 to 1-8 partly, x-1, x-2 and a wander route in a later course of worlds 2-5, 6-1; wp16 added trace-confirmed W2-1/2-2/2-4/2-6/2-7/2-S, W3-1/3-5/3-7/3-S, W4-1/4-2/4-7), 353 vertex signatures, 1 prewarm tier (246 records) |
| Fresh empty cache, route to 1-1 with the list | live compiles: translate 0, pipeline 0, stalls 0; 26 async background builds (about 1,300-1,700 without the list) |
| ctest on the earlier base | 216/216 passed |

## Open issues

- A one- to two-pixel seam can appear along the centre of the world map during camera movement.
- The contributor measured CPU bursts of about 110 ms during respawn and section resets. Work on those bursts, save states and newer yarn kernels remains outside this version.

- Levels run at swap interval 1 (60 fps target). Level speed has not been measured on the speed set; the first
  seconds after a level load ran about 20 fps while shaders were still compiling (before the list existed).
- The harvested list covers boot, intro, hub and the 1-1 start card only. Other worlds are not harvested.
- The PM/WWHD/TPHD regression gates were run for the HLE changes on Color Splash only (title, movie, route 0 live,
  speed identical). WWHD and TPHD gates have not been run on this branch, so it is not ready for main.
- The chained generator flavour for `yoshi-fast` has been built and run (cutscene 30.0 fps; level 1-1 mean 55 fps on a seeded 100 % save).
- Wonder-wool counter in a synthetic save stays 0 (pattern block meaning unverified).
- Indexed, instanced and texture-sampling stream-out draws are skipped (logged).

## Tools

Use a copy of your save and a fresh output directory. The profiling script targets its own launched process. The bulk driver is a contributor harness that also requires external local scripts and seeds. It is outside the normal Mac build.


- `tools/yoshi_save.py`: reads and edits `savedata.dat` (clear-all, collectibles, `--at W6-3` resume point). Round
  trips are covered by `tools/tests/yoshi_save_test.py` on synthetic data.
- `tools/yoshi_carry.sh`: carries live-compiled shaders into the next run's cache.

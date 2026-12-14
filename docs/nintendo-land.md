# Nintendo Land on WiiURecompMac

[Compatibility](compatibility.md) · [Runtime settings](env.md)

**USA v32 · Gameplay · 14 December 2026**

A private Apple silicon test reached the narrated tour of attraction gates. Touch input started the game, opened both boxes and selected Central Tower. The guide accepted three motion targets, movement, camera control, zoom and jumping. The TV and GamePad both rendered the tour. The shared motion parser and final texture staging change reproduced all 214 pairs of TV and GamePad captures through swap 21,240 byte for byte.

The run continued into **Yoshi’s Fruit Cart**. A scripted stylus route collected fruit, reached the exit and scored 70 points on Gate 1. A second route brought the total to 150 points. The test reached Gate 3 and returned to the plaza through the pause menu. No SDL assertion or missing-import stop was observed on the route.

All seven Mii faces appeared black in the picker. The selected portrait and an entrance sign showed scrambled tiles. The drawing tip appeared on the GamePad but the full trail was hard to see. Other attractions, physical motion controls, persistent saves, audio output and sustained 60 FPS remain unverified.

## Changes to the shared runtime

| Symptom | Evidence and change |
| --- | --- |
| SDL rejected a viewport and scissor at the title | A 640×360 output had five inactive 32×32 attachments. The renderer selects active colour outputs using bound slots, shader exports and write masks. It preserves slot positions and the guest viewport. |
| Missing plaza geometry | The game recorded commands into temporary display lists and copied them. Guest memory alone lacked the host commands. Exact whole-list copies preserve an independent recording. Overwrites invalidate stale recordings. All 34,292 display-list calls in a 100-swap check replayed. |
| Magenta scene, saturated bloom and blue cast | Matching linear and sRGB views now track the latest GPU write. Cube faces and mip levels retain separate contents. The test used captured sampler state and blend constants. GPU-written volume slices form a 3D colour lookup texture at mip zero. |
| Unbound texture slots and float lookup data | The renderer supplies transparent samples for unbound inputs and supports bounded RGBA32F decoding. |
| Dark speckles on the boxes, tower and plaza arches | The shared fast launcher sizes depth-only passes from the depth surface and enables format-aware polygon offset. On the same runner with depth-pass sizing already enabled, switching on the guest bias removed the speckles while preserving cast shadows. Jagged floor shadows remain. |
| Reproducing motion prompts | The shared pad script accepts absolute `ROT:pitch:yaw:roll` in script-only mode. See [runtime settings](env.md). A private harness fed additional commands to the same shared parser during play. |

## Test scope

The diagnostic runner used 411 native boot functions with interpreter fallback, a private save, muted dummy audio and user-supplied system data. It ran uncapped with alarm delivery disabled. It used the shared fast settings plus diagnostic options including cube maps, layered textures, depth passes, sampler snapshots and blend constants. This result does not establish what a default build can reach.

The muted replay used script-only input with a private command queue. It exited cleanly at swap 44,664. The launcher suite passed all 19 tests, including checks for explicit overrides and separate compatibility builds.

## Open findings

- A dark disc is visible in the sky. Two early draws reported invalid vertex input buffers. Formats `0x122` and `0x11F` used RGBA8 fallback. Their connection to the disc is unknown.
- The initial tour recorded 69 shader stalls totalling 13.19 seconds across the run, including 4.35 seconds around the tower ascent. A host sample showed synchronous Metal compilation. The cause of a separate 3.83-second interval remains open. A warm replay reported no shader stalls over 44,664 swaps, although frame-time spikes remained.
- Startup listed 17 missing imports. Prioritise functions reached by execution. The test used no missing-import stubs.

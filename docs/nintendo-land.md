# Nintendo Land on WiiURecompMac

[Compatibility](compatibility.md) · [Runtime settings](env.md) · [Wii U performance](wiiu-performance.md)

**USA v32 · Gameplay · 14 December 2026**

## Gameplay replay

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

## Gameplay test setup

The earlier gameplay runner used 411 native boot functions with interpreter fallback, a private save, muted dummy audio and user-supplied system data. It ran uncapped with alarm delivery disabled. It used the shared fast settings plus diagnostic options including cube maps, layered textures, depth passes, sampler snapshots and blend constants. This result does not establish what a default build can reach.

The muted replay used script-only input with a private command queue. It exited cleanly at swap 44,664. The launcher suite passed all 19 tests, including checks for explicit overrides and separate compatibility builds.

## Performance replay

A separate Apple silicon build retained the original 411 functions and expanded the native selection to 1,624 using [the selector’s `--keep` option](wiiu-performance.md#select-a-smaller-development-build). It used Metal, a 1280×720 TV surface, an 854×480 GamePad inset, private saves, muted dummy audio and scripted input. The final replay stopped by request at swap 16,859 during the Central Tower introduction. It did not repeat Yoshi’s Fruit Cart.

The target was 59.94 Hz. These warm results use the same input sequence as the cold replay. The window was unfocused. The table separates visible samples from covered ones because a covered window may skip the final presentation. Capture frames and their immediate neighbours are excluded. The combined row includes the searches and movement.

| Warm section | Window | Samples | Mean FPS | p95 ms | p99 ms | Worst ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Opening, swaps 250–2,050 | Visible | 1,630 | 59.94 | 19.19 | 19.99 | 21.89 |
| Motion searches, 5,401–9,000 | Visible | 2,375 | 57.89 | 19.32 | 25.95 | 250.61 |
| Movement, camera and zoom, 9,001–13,800 | Visible | 4,752 | 59.61 | 18.31 | 20.89 | 50.15 |
| Combined tutorial, 3,001–13,800 | Visible | 7,127 | 59.02 | 18.61 | 22.20 | 250.61 |
| Combined tutorial, 3,001–13,800 | Covered | 3,565 | 58.00 | 19.34 | 26.90 | 430.32 |

This development build used ordinary shadow comparison (`NWIIU_TEX_SAMPLE_C=1`), swap pacing, guest vsync sleep, 4 ms grace, phase recovery, equal-width scan copies and the shared GPU display path. See [how to compare the opt-in settings](wiiu-performance.md#testing-presentation-and-pacing-changes). These measurements do not establish sustained 60 FPS across the game or describe default launcher performance.

### What changed

- **Timing.** In a separate alternating test, preserving the refresh grid after qualifying waits reduced missed refreshes from 125 to 108 over 3,240 observations per setting compared with sliding grace. The p99 frame time rose from 26.11 to 26.68 ms. Host load varied. The policy remains optional.
- **Display.** Grouping four pixels reduced average CPU scan conversion from 0.495 to 0.372 ms per TV and GamePad pair. Separate runs measured 3.64 ms for synchronous upload and 0.35 ms for a direct GPU copy on SDL 3.4.20. The runs had different window visibility. A same-frame check matched 16 TV and 16 inset images pixel for pixel. All 16,859 warm swaps used matching current-swap source IDs. This measures texture alignment, not physical input latency.
- **Shaders.** A [locally generated recipe](wiiu-performance.md#preparing-a-local-shader-recipe) resolved 812 of 821 eligible pipelines. Nine entries depended on four unresolved vertex programs. Preparing the empty application cache took 8.92 seconds. Preparing the warm cache took 214 ms. No game-specific recipe or cache is distributed here.
- **Runtime stalls.** The earlier 59 ms fragment translation did not recur. Through swap 13,805 the cold replay still recorded six live translations and eight stalls totalling 574 ms. Over the shared tutorial through swap 13,800 the warm run recorded no live translations or shader stalls. Two later translations added 95 ms beyond the cold replay’s endpoint.
- **Rendering.** The shared runtime restores shader bindings across context changes and can sample matching GPU-written BC1 and BC3 block surfaces. Isolated checks confirmed colour and alpha preservation on the tested path. The updated runner still needs a visual check at the Mii picker, entrance signs and portrait screens.

## Open findings

- Visibility transitions can still hitch. One cold frame spent 1.077 seconds inside SDL presentation as the window became covered. Other long frames occurred outside the measured copy and presentation work.
- A dark disc is visible in the sky. Two early draws reported invalid vertex input buffers. Formats `0x122` and `0x11F` used RGBA8 fallback. Their connection to the disc is unknown.
- The earlier gameplay tour recorded 69 shader stalls totalling 13.19 seconds across the run, including 4.35 seconds around the tower ascent. A host sample showed synchronous Metal compilation. The cause of a separate 3.83-second interval remains open. A warm replay reported no shader stalls over 44,664 swaps, although frame-time spikes remained.
- Startup listed 17 missing imports. Prioritise functions reached by execution. The test used no missing-import stubs.

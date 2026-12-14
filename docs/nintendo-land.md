# Nintendo Land on WiiURecompMac

[Compatibility](compatibility.md) · [Runtime settings](env.md)

**USA v32 · Opening · 14 December 2026**

A private Apple silicon test reached the narrated tour of attraction gates. Touch input started the game, opened both boxes and selected Central Tower. The guide accepted three motion targets, movement, camera control, zoom and jumping. The TV and GamePad both rendered the tour. The run stopped by request at swap 21,272 during the narration. There was no SDL assertion or observed missing-import stop.

The next milestone is entering a solo attraction and demonstrating that player input affects play. Physical motion controls, persistent game saves, audio output and sustained gameplay speed remain unverified.

## Changes to the shared runtime

| Symptom | Evidence and change |
| --- | --- |
| SDL rejected a viewport and scissor at the title | A 640×360 output had five inactive 32×32 attachments. The renderer selects active colour outputs using bound slots, shader exports and write masks. It preserves slot positions and the guest viewport. |
| Missing plaza geometry | The game recorded commands into temporary display lists and copied them. Guest memory alone lacked the host commands. Exact whole-list copies preserve an independent recording. Overwrites invalidate stale recordings. All 34,292 display-list calls in a 100-swap check replayed. |
| Magenta scene, saturated bloom and blue cast | Matching linear and sRGB views now track the latest GPU write. Cube faces and mip levels retain separate contents. The test used captured sampler state and blend constants. GPU-written volume slices form a 3D colour lookup texture at mip zero. |
| Unbound texture slots and float lookup data | The renderer supplies transparent samples for unbound inputs and supports bounded RGBA32F decoding. |
| Reproducing motion prompts | The shared pad script accepts absolute `ROT:pitch:yaw:roll` in script-only mode. See [runtime settings](env.md). The in-game trial used a private live input harness. The shared implementation passed separate input tests. |

## Test scope

The diagnostic runner used 411 native boot functions with interpreter fallback, a private save, muted dummy audio and user-supplied system data. It ran uncapped with alarm delivery disabled. It used the shared fast settings plus diagnostic options including cube maps, layered textures, depth passes, sampler snapshots and blend constants. This result does not establish what a default build can reach.

The latest local build passed 22 focused renderer and input tests. The in-game runner predates the final single-slice staging change and shared motion parser. Replay the route on that build before promoting the configuration.

## Open findings

- A dark disc is visible in the sky. Two early draws reported invalid vertex input buffers. Formats `0x122` and `0x11F` used RGBA8 fallback. Their connection to the disc is unknown.
- The shader counters recorded 69 stalls totalling 13.19 seconds across the run, including 4.35 seconds around the tower ascent. A host sample showed synchronous Metal compilation. The cause of a separate 3.83-second interval remains open. Compare cold and warm runs of the same route before drawing performance conclusions.
- Startup listed 17 missing imports. Prioritise functions reached by execution. The test used no missing-import stubs.

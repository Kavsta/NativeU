# Sonic Boom: Rise of Lyric on NativeU

**USA v16 · Gameplay verified in the opening · 26 December 2026**

The opening menus, chase and first fight run on the macOS Metal backend. Scripted controls reached the pond and opened the first chest in Lyric’s Tomb. Story completion, restored checkpoint progress, physical controller behaviour and audible output remain unverified.

## Tested configuration

Use the [native build guide](../dual-native-build.md) with a local USA base (0005000010175B00) and matching USA v16 update (0005000E10175B00). The separate add-on was outside this test. The tested WiiULauncher.rpx digest is `d7dbb1bf263e3c0623a9024516650c54d9cc92d354e825e588a4df58a45393b1`. The guest sets a 30 FPS target, or 33.33 ms per frame.

The test used 1280×720 Metal, private state, scripted input, dummy audio and a locally profiled partial native build with interpreter fallback. The [parallel worker settings](../wiiu-performance.md#local-renderer-and-worker-checks) are experimental. The figures below apply to this setup. They do not predict results for all builds or Macs.

## What changed

- Shared PowerPC handling covers indexed paired-single memory operations. The runtime supports additional thread, heap, synchronisation, audio and GX2R operations.
- Vertex and pixel shader lookup can use a validated embedded GX2R buffer when a direct program pointer is absent. This restored the moving 3D scene and missing interface elements after video playback.
- Restoring the guest blend state removed black rectangles around the logo and menu labels. Invariant vertex positions reduced gaps between depth and colour passes. Four-sample texture lookups removed a grid across the forest. The fast launcher selects these three settings for the tested executable and respects manual overrides.
- Writable cache migration retains shader sources and cube metadata under the new key. Cold shader variants can still interrupt gameplay.

## Focused results

These measurements come from the local macOS gameplay build before integration with the newer shared runtime. The integrated revision passed runtime and launcher tests. Gameplay timings have yet to be repeated on that revision.

| Scene | Frames | Average FPS | Mean frame time | 95th percentile |
| --- | ---: | ---: | ---: | ---: |
| Opening run | 140 | 28.40 | 35.21 ms | 45.38 ms |
| Collectibles | 131 | 30.01 | 33.32 ms | 35.64 ms |
| Bridge after the chase movie | 220 | 23.30 | 42.92 ms | 56.18 ms |
| First fight | 491 | 29.35 | 34.07 ms | 38.17 ms |

The bridge had 214 frames over budget and no live shader compilation. A separate Metal diagnostic averaged 9.06 ms of GPU busy time in the central bridge segment. Check CPU scheduling and draw preparation alongside GPU cost. The first fight included a 688 ms frame with a previously unseen shader. Loading transitions also have long pauses. A sharp triangular lighting boundary remains on the bridge.

Compare the first 220 gameplay swaps after the chase movie returns to 3D. Confirm the camera, focus, draw workload and shader cache state. A scripted pause can open Collectibles if movie timing changes. Exclude those samples and separate heavy traces from timed runs.

[Compatibility list](../compatibility.md) · [Performance notes](../wiiu-performance.md)

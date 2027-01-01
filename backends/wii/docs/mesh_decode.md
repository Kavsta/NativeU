# Optional regular mesh decoding

`WII_RECOMP_VERTEX_MESH_WIDE=1` selects a format-based direct reader for regular mesh layouts. Switch exposes the same word as `NATIVEU_WII_ENGINE_VERTEX_MESH_WIDE=1`. It is experimental and off by default.

The plan recognises direct, 8-bit-indexed or 16-bit-indexed three-component float/short positions; optional byte/short/float three-component normals; an optional RGBA8 color; and an optional float/short two-component texture coordinate. Per-vertex position and coordinate matrix selectors remain supported. Other layouts use the existing planned/general decoder. No game identity or address is involved.

This avoids a separate indirect component-reader call for each attribute of each vertex. It preserves the existing array mapping checks, dequantisation factors, null-position compaction, template defaults and last-normal caching, including skipped vertices. When enabled, sparse counters report fast-path coverage and the descriptors of formats still using the existing path.

The differential test exercises 200,000 synthetic draws with the option off and again with it on, comparing the complete output buffer, retained count and cached normals against the general decoder. It includes MEM1/MEM2, unmapped arrays, direct/indexed attributes, matrix selectors, null indices and unusual formats.

```sh
cd backends/wii/test
python3 -m unittest test_recomp_runtime.Runtime.test_planned_vertex_decoding_matches_the_general
```

The local UndefinedBehaviorSanitizer run also passed. AddressSanitizer could not reserve this host's fixed guest-memory window, so it did not exercise the decoder; do not report an ASan pass.

Black Knight's initial physical profile motivated this work: around 35 ms per frame was attributed to vertex decoding. This is the old path's measured cost, not a claimed saving. Qualification and matched hardware comparisons are required before enabling the option for players. Preserve shader packs, render scale, saves and routes across comparisons.

Matched physical off/on/off Black Knight measurements were 9.896, 9.822 and 9.857 FPS, respectively, with virtually identical draw counts. This experiment did not improve full-frame performance; leave it disabled. Further CPU attribution is required before extending it. Correctness checks do not establish a performance win.

A follow-up native profile left about 34 ms per picture in decoding versus roughly 35 ms before; most attribute-reader self samples moved into the inlined decoder. This does not justify enabling the option, and it is not an exact matched saving estimate.

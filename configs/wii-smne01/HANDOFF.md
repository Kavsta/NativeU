# New Super Mario Bros. Wii · Switch 1 developer handoff

**USA revision 2 (SMNE01), stock handheld.** The title, World 1 map and 1-1 run on hardware. The map has intermittent colour errors and misses 60 FPS. Start with the [build and controller profile](README.md) and [Switch backend guide](../../backends/wii/docs/switch.md). Use a private disc dump, separate save and a matching scale-2 shader pack. This is a source handoff. Build your own NRO.

## Reproduce the hardware issue first

Enter World 1, wait for the camera to settle, walk to 1-1, enter it and return to the same map. Watch the castle door and locked nodes on both visits. Record a sequence, since a single still can miss a flash. Ryujinx looked correct on the same route. On Switch the door can appear black or neon green and several nodes turn blue or purple.

- The door draw supplied RGB (127, 83, 45) on all 43 traced samples, including two green frames (1320 and 1370 in run d08636ae). This checks the CPU value only. Both affected fragment paths use TEV R1.rgb from reg[1]. First-visit fragment keys were 28f7ca8bb57f15a7 for the door and b395e925c10e74b2 for a node. Re-identify the draws on return.
- Disabling the graphics worker and fast FIFO paths still produced green. Disabling texture and hash shortcuts and forcing readbacks also failed. Avoid repeating these expensive configurations.
- The final private diagnostic (7df9b132) cycled uniform rebinding, cache barriers and pushed constants. Only two of 32 captures matched the settled map. One still showed bad nodes. This cannot establish which mode helped the door. The cycling diagnostic is excluded from the runtime.
- **Next experiment** — Trigger captures on stable map geometry and draw count, with one mode per replay. Compare the fragment uniform bytes at upload and at consumption, binding slot, offsets, command ordering and buffer reuse. Route reg[1] to an isolated diagnostic output and compare with a known constant through the same shader. If the input is correct, inspect TEV arithmetic, generated shader instructions, texture bindings and later blending. Avoid hard-coded colour overrides. Require clean moving footage across multiple returns on hardware.
- The 566-entry pack missed eight draws later in 1-1. A 568-entry pack passed a Ryujinx route without skips. Verify that pack separately on hardware. The door error predates these misses.

## Performance evidence

Median of five-second windows, stock handheld, scale 2. Times in ms per picture. GX and GPU overlap. Diagnostic rows use different combinations of changes and captures, so they cannot isolate individual gains.

| Run | Map FPS | Map GPU | Map GX | 1-1 FPS |
|---|---:|---:|---:|---:|
| Original threaded control d3012079 | 20.0 | 29.91 | 35.56 | 47.4 |
| Strip batching and larger ring be098464 | 26.6 | 11.41 | 30.18 | 48.4 |
| Final diagnostic 7df9b132 | 27.3 | 11.78 | 28.63 | 52.6 |

The last run had three map windows (26.2–29.7 FPS), five 1-1 windows (50.4–53.6) and four lighter windows (median 55.9). Another instrumented variant reached 29.7 on the map but dropped to about 38 FPS in 1-1. Do not combine peaks into a player claim.

## Graphics thread work after correctness

1. Leave the shipped profile unchanged for the control. Compare NATIVEU_WII_BATCH_STRIPS=1 (also raises the vertex ring to at least 16 MiB) and then add NATIVEU_WII_STAGE_INDICES=1 separately. Keep NATIVEU_WII_DEKO_ONE_STAGE fixed. Isolate ring size from batching in a follow-up. Check primitive restart, state boundaries and slot reuse.
2. A detailed map trace measured 12.6–13.2 ms vertex decode, 6.3–6.6 ms backend submission and 3.2–3.5 ms parsing. Use NATIVEU_WII_ENGINE_GX_ZONES=2 for attribution only. Detailed profiling distorts throughput. The indexed mesh path improved a synthetic host test by about 36%. Measure its actual Switch contribution separately. Keep the XF matrix refresh fix active in both arms.
3. At 60 FPS the budget is 16.67 ms. The final map GX measurement exceeds that by about 12 ms. Profile indexed vertex reuse and repeated submission state before reducing resolution. Validate any reuse against array writes, matrix changes and skipped indices.
4. Run both orders with fixed clocks, save, pack, scale and capture settings. Match 10,900–11,700 draws on the map and 2,200–2,300 in 1-1. Separate the return visit. Report skips, fallbacks, GX and GPU time, frame median and p95 from individual frame timestamps. The existing window summaries cannot provide p95.

## Host regression checks

Run from backends/wii with Python 3 and Clang.

```sh
PYTHONPATH="$PWD/test" python3 -m unittest test_recomp_runtime test_recomp_switch_platform test_recomp_switch_ram_align test_recomp_switch_strips test_recomp_wii_nativelib
```

Requalify the exact NRO in Ryujinx before a Switch run. Keep disc data, shaders, generated game code, player saves, capture logs and launcher credentials private.

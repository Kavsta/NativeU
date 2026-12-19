# Splatoon USA v288 firing performance

18–19 December 2026 · Wii U · Apple silicon · Offline tutorial and Inkopolis Plaza

**Moving and firing remains the slowest part of the measured route.** The latest comparison reached 49.43 FPS during heavy moving fire. An earlier Plaza replay averaged 29.97 FPS during both the crossing and stationary windows. These short offline tests leave sustained 60 FPS, battle performance and online compatibility unverified.

## Moving fire and guest CPU time

On 19 December, a trial changed how generated PowerPC code sets integer condition fields. It covered 48 of 6,187 generated files, selected from CPU profiles. The remaining files and host runtime were reused. The trial covered about 26% of sampled cycles in generated blocks. A short integer loop ran 2.4–5.3% faster in isolation. The game results were mixed.

| Focused scene | Swaps | Earlier control | Trial | Repeat control |
|---|---|---:|---:|---:|
| Stationary firing | 3200–3799 | 51.98 FPS | 57.36 FPS | 59.35 FPS |
| Walking | 3820–3912 | 59.78 FPS | 58.66 FPS | 59.92 FPS |
| Camera turn | 3950–3979 | 57.83 FPS | 57.97 FPS | 59.71 FPS |
| Moving and firing | 3980–4097 | 49.43 FPS | 49.43 FPS | 48.70 FPS |
| Recovery | 4098–4187 | 56.87 FPS | 56.31 FPS | 54.62 FPS |
| Moving-fire p95 / p99 | 3980–4097 | 32.06 / 33.73 ms | 32.99 / 33.47 ms | 33.13 / 33.68 ms |
| Missed refreshes | 3980–4097 | 25 | 26 | 28 |

All three runs used identical scripted input, private saves, muted dummy audio, 1.000 guest speed, 128-operation batches, split idle sleep and shader spans. Each prepared 5,629 pipelines and recorded zero live shader compilations. The earlier control regained focus at swap 1256, before the first scored window. The other two runs stayed focused throughout. In the three complete 30-frame draw-count samples within the moving-fire window, the trial submitted 112,716 draws and the repeat control submitted 112,653. Two other controls reached 56.56 and 59.93 FPS with fewer than 97,000 draws each. They are excluded from the table. The trial did not establish a consistent FPS improvement.

A separate [frame timing capture](wiiu-frame-timing.md) covered all 118 heavy frames. Guest thread CPU time averaged **17.26 ms** per flip interval against a 16.68 ms budget. GPU work averaged **10.88 ms** and overlapped CPU execution. On 19 of 20 late frames the guest reached the swap already late. The fence wait averaged 0.16 ms. Across three profiles, normally scheduled late frames took 1.05–1.55 ms more guest CPU time from dispatch to swap issue than timely frames. This includes generated code and system handlers. Profiling runs are excluded from FPS comparisons.

Two snapshot experiments were discarded. Reusing byte-checked geometry avoided about 6.4 MiB of writes per frame but raised capture time from 1.684 to 2.015 ms. Planning directly in command storage raised it from 1.680 to 1.747 ms. Both measurements include planning and index scans across swaps 3901–4200. Neither experiment is available in the runtime.

## Earlier five-run comparison

Across these five runs, 16.1% of moving-fire frames and 5.1% of sustained-fire frames exceeded 25 ms.

The runs used scripted input, a focused window, isolated saves, muted dummy audio, a guest clock ratio of 1.000 and private copies of the same cache. Each prepared 5,629 pipelines. The firing runs recorded no live translations or pipeline builds. The [renderer settings and earlier benchmarks](wiiu-performance.md#focused-splatoon-benchmarks) give the baseline. These follow-up runs used parallel Metal shader stages and disabled batch pass alignment.

| Run | Operations per batch | Firing FPS | Firing p95 / p99 (ms) | Firing frames >25 ms | Moving fire FPS | Moving fire commands/frame |
|---|---:|---:|---:|---:|---:|---:|
| Earlier benchmark, outside the five runs | 128 | 57.76 | 19.80 / 31.97 | 18 | 58.94 | 1,126 |
| Queue changes | 128 | 56.56 | 27.66 / 32.43 | 32 | 48.65 | 1,297 |
| Updated runtime A | 128 | 56.29 | 27.00 / 32.26 | 35 | 49.42 | 1,306 |
| Updated runtime B | 192 | 59.45 | 17.81 / 23.64 | 5 | 50.84 | 1,298 |
| Updated runtime C | 192 | 56.37 | 26.28 / 32.92 | 33 | 49.80 | 1,127 |
| Updated runtime D | 128 | 54.31 | 31.27 / 33.82 | 47 | 53.66 | 1,127 |

Sustained fire covers swaps 3200–3799 (600 frames). Moving fire covers 3980–4097 (118 frames). FPS is 1,000 divided by the mean frame interval in milliseconds. Percentiles use nearest rank. The same input script produced two moving-fire workloads. Compare A with B and C with D. Both pairs used the same executable. The earlier benchmark used a different executable.

Increasing `NWIIU_BATCH_FLUSH` from 128 to 192 cut batch submissions by about 29% in both comparisons. Mean render-thread work during firing fell from 13.03 to 12.28 ms in A/B and from 13.54 to 13.10 ms in D/C. Moving-fire FPS improved in A/B but fell in D/C. Keep the shared default at 128. The later runs near 1,127 commands still trail the earlier 1,126-command result. The cause of that regression remains open.

## Refresh timing

The private timing probe sampled after the swap pacer selected a refresh. It also recorded the guest's requested wait and how late the guest resumed. These pooled observations describe the five runs above, excluding the earlier benchmark. They cannot isolate the effect of any single code change.

| Observation | Sustained fire | Moving fire |
|---|---:|---:|
| Frames over 25 ms | 152 / 3,000 | 95 / 590 |
| Slow frames with more than 25 ms between submission markers | 151 | 95 |
| Slow frames preceded by a requested wait over 9 ms | 142 | 94 |
| Median requested wait in that subset | 15.58 ms | 15.75 ms |
| Median additional wake delay in that subset | 0.286 ms | 0.289 ms |
| Slow frame or predecessor above 16.68 ms of render-thread work | 12 | 2 |
| Slow frame or predecessor above 1 ms of guest fence waits | 18 | 1 |

The [swap pacer](../nWiiURuntime/include/runtime/swap_pacer.h) uses a 16.68335 ms refresh period. In run C at swap 3993 the selected refresh advanced from 4195 to 4197. The submission sample fell about 0.30 ms after refresh 4196. The guest requested 16.05 ms of waiting and resumed another 0.30 ms after its deadline. Swap 3994 took 32.03 ms with 13.80 ms of render-thread work. Host render work overlaps guest execution and does not measure GPU completion.

Of the 247 slow frames, 201 already had over 9 ms until the chosen refresh at the previous submission sample. Looking back to the latest gap in the selected refresh numbers found 194 single missed refreshes and seven larger gaps. In 136 of the 194 single misses, the submission marker fell within 1 ms past the missed boundary. In 172 it fell within 2 ms. The marker follows the scheduling decision. These offsets cannot predict how many frames a 1 ms optimisation would recover.

Another 35 frames had 0.02–0.61 ms left at the previous submission marker before a long wait request. Inspect the work between swap selection and the wait call. The remaining 11 frames had no recorded preceding request over 9 ms.

## Runtime and shader changes

The runtime reuses recorded display-list lookups, reads complete uniform spans from immutable captures and falls back to scalar reads for partial captures and verification. It transfers snapshot statistics on swap tickets and sends the periodic preload report through the frame logger. An earlier 1,112 ms Plaza frame spent 1,082 ms in the preload block. The stall did not recur in the next run. Its specific cause remains unconfirmed.

Retaining compiler state reduced median translation from 96.23 to 8.96 ms across four shader pairs translated three times. Both SPIR-V stages matched in every comparison. The [optional threaded fast preset](env.md) overlaps independent Metal stage creation on eligible live misses. It joins both stages before creating the pipeline. Set `NWIIU_METAL_PARALLEL_STAGES=0` to compare serial operation.

The four expensive Plaza records averaged 246.56 ms parallel versus 275.39 ms serial after startup in an isolated test. Repeating the same warm inputs took 1.64–6.30 ms. During loading the latest Plaza run encountered four new translations and ten live pipelines, with a 1,279.57 ms frame at swap 311. The timed Plaza windows contained no live builds. First-use loading hitches need separate investigation.

## Next experiments

1. Count simulation updates, generated block visits and draw submissions per frame. Compare work counts and cost per call on timely and late frames with matching wake deadlines.
2. Separate descriptor planning, index scanning and payload copying. Verify snapshot reads and ticket lifetimes before comparing performance.
3. Repeat both workload groups in alternating order with the same warm cache and comparable host conditions. Check ink, projectiles, TV and GamePad output, then retest the Plaza crossing and stationary views.

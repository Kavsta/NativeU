# Splatoon USA v288 firing performance

18 December 2026 · Wii U · Apple silicon · Offline tutorial and Inkopolis Plaza

**Moving and firing remains the largest gameplay problem in the measured route.** Across five focused runs, 16.1% of moving-fire frames exceeded 25 ms, compared with 5.1% during sustained fire. The last Plaza replay averaged 29.97 FPS during both the crossing and the stationary view. These measurements cover short sections of the offline game. They do not establish sustained 60 FPS, battle performance or online compatibility.

## Results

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

1. Reproduce the earlier moving-fire result under matched focus, thermal conditions, cache and command counts. Isolate the regression before changing shared defaults.
2. Keep at least eight swaps of in-memory history. Separate guest thread CPU time from elapsed time at wake, display-list replay, swap selection, queue publication and the wait request. Measure diagnostic overhead and flush data after capture.
3. Rank native PowerPC regions, GX2 imports and snapshot work by measured cost. Investigate contention or descheduling when wall time diverges from CPU time. Preserve immutable snapshots, resource lifetimes and display-list barriers.
4. Check the 35 cases near the wait boundary for avoidable reporting or housekeeping. Preserve the guest clock, swap interval, grace settings, draw order and input timing.
5. Test pass-boundary batching independently if rendering still limits the frame. Repeat both workload groups and check ink, projectiles, TV and GamePad output, and the Plaza crossing and stationary views.

# Color Splash CPU submission and clock ownership

Investigation based on NativeU main `d67686a9`. The tables distinguish hardware lab measurements from the later standalone player boot checks.

## Why 384 MHz changed FPS so little

The preceding four hardware trials changed only GPU frequency at 1,020 MHz CPU and 1,331.2 MHz memory. At the native 720p fountain, GPU busy time fell from about 37.0 to 30.8 ms, while main CPU time remained about 21 ms, render CPU time about 22–23 ms and two DrawDone waits about 19.5–20.2 ms. Those times overlap. Presentation stayed near 42–43 ms and 23–24 FPS. Raw elapsed time and runtime presentation summaries agree.

The later manual report used higher CPU and GPU clocks. With the same current NRO, the automated route at measured 1,785 MHz CPU, 460.8 MHz GPU and 1,331.2 MHz memory held near 30 FPS when app-level clock requests were removed. This does not invalidate the earlier CPU-limited measurements or certify all scenes.

## Clock conflict

The test NRO reapplied requested rates periodically. sys-clk also reapplied its profile. Health samples showed the higher external rates, but temporary app writes could lower them between samples. Removing the app requests improved the fountain from 29.56 FPS, p95 39.97 ms and worst 48.67 ms to 29.97 FPS, p95 35.62 ms and worst 36.70 ms in the first comparison. A paired diagnostic run without clock requests reached 29.98 FPS with p95 35.94 ms. These results support conflicting clock writes as a source of jitter, with no meaningful profiling penalty demonstrated in this matched overclocked pair.

The local runtime now treats a successfully set and read-back rate as owned by the app. If a later read detects another rate outside a known load-boost transition, the app releases ownership. It also checks ownership before exit restoration. `NATIVEU_CLOCK_EXCLUSIVE=1` retains enforcement for controlled experiments. This option deliberately competes with external clock control and must remain unset for normal sys-clk use. Do not infer achieved clocks from configuration alone.

The clock lease tests cover 30,000 steady ticks, external overrides, failed reads and writes, immediate takeover, known boost epochs, exclusive mode and exit restoration. They run under AddressSanitizer and UndefinedBehaviorSanitizer. The source preparation checks include the new header and profile, and lab and player source hashes are refreshed.

## CPU sampling

Receipt `943bdb14` sampled the main and render threads for five seconds at the fountain with the exact NRO and matching ELF. It collected 9,794 records, with no failed samples and an average pause of 8 microseconds per sample. About 40% of main-thread wall samples were inside GX2DrawDone/render_sync. Render self samples included memmove at 13.33%, draw processing at 6.45% and register application at 5.90%. Upload copying therefore accounts for about 4.4 ms of a 33.3 ms frame in this sample. Sampling perturbs execution, so validate gains with unsampled controls.

## Optional upload overlap

The renderer remains on core 2. Moving the renderer itself to core 3 regressed the overclocked fountain to 27.60 FPS with p95 48.13 ms. That setting was rejected.

The first copy-worker request was clamped to core 2 because the separate runtime permission was unset, even though the process allowed core 3. Enabling the permission placed the worker on core 3. At the same overclock, renderer CPU time fell from 16.56 to 13.75 ms and DrawDone waits fell from 13.82 to 10.85 ms in the fixed 150-frame window. Presentation remained capped at about 30 FPS. The worker consumed additional CPU time, so this is a transfer of work and overlap rather than a claim of lower total CPU use.

This uses existing general runtime controls. The optional profile leaves GPU waits, upload fences, invalidation rules and the verified vertex-packet reservation intact. Private inputs and NROs remain outside the repository. Battle controls and a complete movie are outside this route.

## Matched overclocked comparisons

All rows below used the same fixed scene windows at native 1280 × 720, the same 1,836-entry camera pack and an independent copy of the Blue District save. Health samples read 1,785 MHz CPU, 460.8 MHz GPU and 1,331.2 MHz memory. Clocks are periodic observations, so changes between samples remain possible when two clock managers are writing. No new movie or battle test is included.

| Run | Receipt | Fountain FPS | Median ms | p95 ms | Worst ms | Main CPU ms | Render CPU ms | DrawDone wait ms |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| slim27 | `7023a7bb` | 29.56 | 33.35 | 39.97 | 48.67 | 15.44 | 16.86 | 14.21 |
| heavy29 | `d5c18976` | 29.49 | 33.43 | 41.55 | 45.42 | 15.90 | 16.65 | 13.87 |
| clean31 | `99f32203` | 29.97 | 33.39 | 35.62 | 36.70 | 15.26 | 16.56 | 13.82 |
| detailed32 | `4ae9e113` | 29.98 | 33.26 | 35.94 | 37.08 | 15.22 | 16.66 | 13.80 |
| old34 | `0e1c0640` | 29.98 | 33.28 | 35.99 | 36.55 | 16.09 | 16.09 | 13.12 |
| copy35 | `bb5c0839` | 29.97 | 33.18 | 36.08 | 37.29 | 15.00 | 15.94 | 14.32 |
| copy37 | `62ed95d4` | 29.96 | 33.38 | 35.63 | 36.51 | 15.61 | 13.74 | 10.85 |
| copy37b | `c2f0480f` | 29.97 | 33.28 | 35.68 | 37.50 | 15.19 | 13.15 | 10.65 |
| clean31b | `ade9eb43` | 29.96 | 33.36 | 35.79 | 36.74 | 15.24 | 16.43 | 13.70 |
| clock36 | `eb81bf8f` | 29.97 | 33.37 | 35.50 | 36.75 | 15.27 | 16.34 | 13.42 |
| stock38 | `f8f13955` | 29.51 | 33.47 | 40.54 | 45.15 | 15.95 | 17.07 | 14.43 |

The previous lab NRO reached 29.98 FPS at the fountain, while the current control reached 29.96–29.97 FPS with matching clock ownership and settings. This route does not reproduce a broad regression. It also does not explain a manual 27.2 FPS observation in an unidentified scene. Preserve that observation for a matched route or captured player log.

The copy-worker A-B-B-A comparison retained the 30 FPS cap in all four runs. Main-thread CPU time stayed near 15.2–15.6 ms. Render CPU time changed from 16.56/16.43 ms in the controls to 13.75/13.15 ms with the worker. DrawDone waits changed from 13.82/13.70 ms to 10.85/10.65 ms. The additional worker used about 5 ms of CPU per frame, including idle spinning. This is a latency and overlap improvement, with an additional CPU and power cost. Retain the opt-in profile until more workloads are measured.

The plain core-3 renderer trial lost performance and is excluded from the profile. The first async-copy request was clamped to core 2. The later core-3 worker trials explicitly enabled access while keeping guest-core expansion disabled. All four completed without reported queue faults or occlusion timeouts. Shader and render coverage checks passed.

## Rejected stock-clock comparison

Receipt `f8f13955` requested 1,020 MHz CPU and 307.2 MHz GPU with exclusive app enforcement, but every periodic health reading still showed 1,785/460.8/1,331.2 MHz under sys-clk. The run returned cleanly and its original rig slot was restored, but it failed clock qualification. It provides no stock-clock performance evidence. Disable the external title override before a future stock comparison. No sys-clk configuration was changed by this investigation.

## Final combined candidate

NRO SHA-256 `87e47c62a869b01fe67b07db7df5472fe08895662d79ccdd96e9f66486677e7b` combines the final clock lease handling with the opt-in core-3 copy profile. The exact binary completed the fixed route in muted Ryujinx with 2,363 presentations and five captures. The emulator rejects unavailable core 3, so its prior fallback-path qualification and the host core-permission checks accompany the physical worker-placement check.

Receipt `d8cb2b0a` completed on hardware with five captures, zero reported queue faults or occlusion timeouts, zero unimplemented imports, all 134 requested shaders from cache and passing render coverage. The runtime detected both external clock replacements and released both requests. No clock was restored over sys-clk's ownership on exit. The original rig slot and binary inventory were restored.

| Scene | FPS | Median ms | p95 ms | Worst ms |
|---|---:|---:|---:|---:|
| Blue | 30.00 | 33.34 | 33.38 | 33.39 |
| Entry | 29.97 | 33.19 | 36.27 | 37.62 |
| Walking | 29.95 | 33.29 | 35.58 | 36.32 |
| Fountain | 29.97 | 33.33 | 35.45 | 37.02 |

In swaps 2101–2251 the final candidate used 13.23 ms of render CPU and 10.28 ms in DrawDone waits, versus 16.43 ms and 13.70 ms for the reverse-order control. It held 29.97 FPS at the fountain with p95 35.45 ms for the full fixed window. These gains were measured under the external overclock. That comparison alone establishes no stock-clock gain; the later verified stock pair is recorded below. The work remains an isolated local candidate. The manual NRO and installed HOME player were not replaced.

The follow-up below supplies the stock-clock comparison with external overrides disabled. Remaining optimisation targets include command generation, register application and the five-target GPU pass. The main thread still uses about 15.3 ms at 1,785 MHz and waits about 10.3 ms in DrawDone. Preserve the upload and readback fences. A smaller measured wait does not by itself establish that removing a wait is safe.

## Stock-clock and minimum-clock verification

The follow-up disables the external sys-clk override and verifies the achieved CPU, GPU and memory clock tuple from every available health sample. The FPS overlay is enabled in all candidates. The NRO, route, private save, shader pack and native 720p output remain fixed. A requested rate without matching readback invalidates the comparison. The same executable serves the worker control and each clock step.

The stock candidate at 1,020/307.2/1,331.2 MHz completed with the core-3 copy worker and measured 25.69 FPS at the fountain, median 38.92 ms and p95 41.50 ms. Blue District held 30.00 FPS, Red entry measured 27.10 and walking 25.86. Receipt `a639bb6a` had no queue faults or occlusion timeouts and passed both shader and render coverage. The matched worker-disabled control measured 23.91 FPS, median 41.90 ms and p95 44.47 ms at the same achieved clocks. The first pair therefore saves about 3 ms at the median and adds 1.78 FPS. Subsequent clock steps are recorded below after qualification.

Any selected clock profile is an optional per-launch CPU/GPU request, restored at exit while still owned by the app. It does not modify sys-clk. Stock remains available. Do not call a short route result a whole-game guarantee. The sustained follow-up measures a stationary fountain dwell after the walk and all five screenshots, with rolling five-second rates and p95 frame times.

### First qualified clock steps

FPS is calculated from consecutive presentation timestamps in the same 276-interval fountain window. The on-screen counter is also enabled. Screenshots occur outside that timing window. Readback matched each requested CPU/GPU setting in every available health sample.

| CPU MHz | GPU MHz | Copy worker | Fountain FPS | Median ms | p95 ms |
|---:|---:|---|---:|---:|---:|
| 1020 | 307.2 | on | 25.69 | 38.92 | 41.50 |
| 1020 | 307.2 | off | 23.91 | 41.90 | 44.47 |
| 1020 | 384 | on | 25.56 | 39.12 | 41.54 |
| 1224 | 384 | on | 27.93 | 34.66 | 47.09 |
| 1581 | 384 | on | 29.98 | 33.44 | 36.38 |
| 1224 | 460.8 | on | 27.74 | 35.24 | 46.34 |

Raising only the GPU from 307.2 to 384 MHz at 1,020 MHz CPU did not improve the copy-worker run. CPU/submission scheduling remains on the critical path at those settings.

At stock clocks, the fixed 150-frame fountain sample used 19.35 ms of renderer CPU with the worker, versus 22.48 ms without it. DrawDone waits fell from 19.08 to 16.78 ms. This confirms that the work reduction also occurs without a CPU overclock.

The 1,224 MHz CPU trials still missed presentation deadlines with either GPU step. Raising the GPU to 460.8 MHz did not recover the missing CPU time. The first combination to reach the cap on the short route was 1,581 MHz CPU with 384 MHz GPU, while retaining 1,331.2 MHz memory. This is the lowest passing combination tested in this ladder; intermediate CPU steps were not tested, and no minimum-power claim is made.


### Sustained fountain verification

The first longer run (`ba48e467`) measured 1,901 consecutive native-720p presentation intervals after the final route screenshot, over 63.43 seconds at verified 1,581/384/1,331.2 MHz. It averaged 29.968 FPS, median 33.41 ms, p95 36.29 ms, p99 36.93 ms and worst 38.02 ms, with no interval above 40 ms. Non-overlapping 150-interval samples ranged from 29.952 to 29.981 FPS. The hardware FPS overlay agreed with approximately 30 FPS.

This measures a stationary, warm-cache fountain dwell after the matched walk. It does not establish whole-game or docked performance, nor a perfect 33.33 ms frame-time lock. The exact NRO passed the longer route in Ryujinx before physical testing. All 134 shaders requested on hardware came from cache; shader and render coverage checks passed, with no reported queue faults or occlusion timeouts. The original rig slot was restored, and the runtime logged CPU and GPU restoration to 1,020/307.2 MHz on exit.


The repeat (`33035b12`) again averaged 29.968 FPS over 1,901 intervals / 63.43 seconds. Its median was 33.34 ms, p95 36.37 ms, p99 36.93 ms and worst 39.19 ms, with no interval above 40 ms. Its non-overlapping five-second samples ranged from 29.951 to 29.985 FPS. Both sustained runs passed the same shader and render checks, returned cleanly and restored clocks and the original rig slot. Across the two measured fountain dwells, 3,802 intervals cover 126.87 seconds. The measured rate is effectively the game's 30 FPS cap, with small frame-pacing variation remaining.

The optional per-launch settings are documented in [the player clock profile](PLAYER.md#optional-fountain-clock-profile). They are not a new default or a sys-clk modification. The hardware measurements preceded the player transfer documented below. The separate manual FPS test build was preserved.

## Standalone player delivery

The player was built with `PMCS_PLAYER=ON`, `YEXP_DEV_TOOLS=OFF`, `YEXP_BASE_REG=ON` and `YEXP_SWITCH_HIDDEN=ON`, using the verified player/fountain source tree. It includes the clock-ownership handling and optional copy worker. The link resolved all 12 movie imports and had no undefined symbols. No generated game code or built NRO is included in NativeU.

Player NRO SHA-256: `dfe4a0490d46c046a0c37d5a5e8cd6ff28191fb39b92b1bfde489913589590e2`.

The exact executable reached the visible title in isolated, muted Ryujinx with both the [fixed 720p profile](../profiles/native720-fountain.env.example) and [sharpened dynamic fallback](../profiles/dynamic-fountain.env.example). Each loaded all 1,836 DKSH entries with no pack failures, used the player save/log paths, ignored stale launcher arguments and preserved the emulator rig sentinel. Audio initialisation succeeded. The emulator-only clock-service bypass was excluded from the transferred configurations. These checks do not add a new complete-movie, battle, docked or physical-player gameplay result.

The stable player NRO and active settings were copied to the existing HOME launch path and read back by SHA-256. Native 720p with 1,581 MHz CPU / 384 MHz GPU is active in that private installation, with FPS disabled at the user's request. The two alternative configurations and switching instructions were also transferred. Existing saves, the shader pack, other player files and the wireless launcher were preserved. The SD card was safely ejected. The clocked examples are opt-in; the ordinary player template retains its existing clock defaults.

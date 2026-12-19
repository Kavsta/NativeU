# Wii U frame timing and graphics experiments

## Measuring the critical path

Set `NWIIU_FRAME_TIMELINE=1` for one diagnostic process in a fresh working directory. The runtime writes `frame-timeline.csv` on normal exit or at the configured exit swap. An existing file is never overwritten. Allow roughly 32 MiB for 524,288 fixed slots. The trace records monotonic timestamps in memory. It never waits for outstanding GPU work to collect data. A forced termination can leave no output. Do not include shutdown or the final in-flight frames in the measurement.

Set `NWIIU_TIMELINE_FROM` to a swap before the first interval of interest to limit the capture. Unassigned work, including fences with ticket identity alone, remains visible. On Apple builds the diagnostic enables the process-wide Metal command buffer hooks, including the standard `presentDrawable:` path when available. Run only in a dedicated benchmark process. Omit the switch entirely for final performance comparisons.

From the checkout, select a range of consecutive swaps. Include the previous swap in the trace. Use the CPU column only with one guest host thread throughout.

```sh
python3 tools/frame_timeline.py /path/to/frame-timeline.csv 1001 1200 --single-host
python3 -B -m unittest tools.test_frame_timeline
```

The summary shows the number of usable intervals per metric. A missing GPU or presentation measurement is unknown. Counts can differ for every metric. Late completions, other command queues, unowned work, failed presentations and multiple windows require separate inspection. When the renderer runs without the live command ring, the ticket-based GPU attribution can be unavailable. Compare timing with a second run without the diagnostic to catch probe effects.

| Records | Interpretation |
|---|---|
| issue, retired, retry | Guest arrival at the swap fence, return from waiting for the necessary host commands and any sleep before retry. A completed ticket establishes host retirement only. |
| flip, return | Virtual flip decision and return from queuing the swap. The flip row gives virtual index, target time and thread CPU nanoseconds. A flip period count must be interpreted against the application's actual cadence. |
| wait, dispatch | Guest owner, sample and target times at a wait, then owner, target and thread CPU time at redispatch. Use the owner and absolute deadline together. Multiple waits per swap are preserved. |
| produce, consume, complete | Every 128th command sampled around publication, service and completion. A producer stamp can follow the start of service. The queue metric uses only nonnegative matched samples. Surface-only commands can lack a producer stamp. |
| fence, publish, presentReturn | Individual blocking ticket waits with reason and start time, swap publication and the end of host swap processing. |
| commit, gpu | Join by frame, ticket and buffer serial. Commit includes an uptime clock sample. GPU supplies start and end in uptime nanoseconds. Busy time is the union of intervals inside each ownership group. Overlap can also occur across frames. |
| drawable, display | Drawable request and presentation callback share a serial. The display row contains the drawable's presentation time. The summary requires one matched, valid display on both adjacent frames. |
| pm4 | Diagnostic counts of eligible packet checks and cache hits for the submitting host thread since its last paced swap. |
| end | Published and dropped record counts. The analysis rejects a missing footer or lost records. |

A frame-zero tag means that a record has no logical swap assignment. A guest CPU delta includes translated execution and system handlers on that host thread. Use a profiler to attribute it to functions. Never add it to GPU busy or renderer wall time. Check both the host's virtual periods and the drawable cadence. Presentation can be irregular even when guest time runs at the requested rate.

## Reversible experiments

These controls default off. They change CPU work in shared runtime paths. They require neither title IDs nor game-specific shader lists.

* `NWIIU_DL_PM4_REUSE=1` enables a two-way, 512-set cache per issuing thread for lean copydl packets up to 512 bytes. A checked memory read and exact packet comparison precede reuse. The plan contains decoded registers and shader templates. Code behind shader pointers and bound resources is still resolved at issue. Rewrites, evictions and uncached lengths must preserve normal execution.
* `NWIIU_SNAP_KEY_VERSION=1` enables per-key publication for the level-two live capture planner. Identical read layouts can share a plan while retaining the actual content identity. Conflicting layouts force conservative full capture for future uses until withdrawal. This cannot repair data already overwritten before an unseen variant was recognised. Use independent read auditing to check coverage. The shutdown line reports equivalent and conflicting publications.
* `NWIIU_TEX_LIVE_MEMO=1` with `NWIIU_TEX_SIG_FAST=1` compares all words and tail bytes sampled by the existing signature for contiguous non-movie inputs of at least 512 bytes. It keeps up to 128 sample sets with at most 8 MiB of sample payload. It retains the existing sampling policy. A write outside sampled words has the same limitations as before. Check the shutdown line for contiguous and strided hits and evictions.
* `NWIIU_GX2_COMPACT_UNIFORMS=1` copies the written prefix of each 1,024-word GX2 register bank on state assignment. A shorter source clears the stale tail in the destination. Sparse writes retain their holes. Empty writes still mark the bank valid. Guest reads and fault checks run on each write, including same-address rewrites. This leaves uniform blocks and shader-visible bank lengths unchanged.
* `NWIIU_SNAP_RAW_TICKS=1` on Apple systems uses absolute uptime ticks for the time spent copying live snapshots, converting the accumulated ticks to nanoseconds once per swap. This affects the `copy_ms` diagnostic only. The portable path uses the steady clock. Sleep time may differ between the two clocks, so discard captures spanning system sleep.

### Long sleeps and command lookup

On Apple hosts, `NWIIU_SPLIT_IDLE_SLEEP=1` splits guest idle sleeps of 1–20 ms into two sleeps at absolute targets. Experimental mode `2` also sleeps until 450 microseconds before the deadline when more than 1 ms remains after the first wake. The last sleep uses the original deadline in both modes. This affects idle time only. It never skips a guest wait, spins, changes the refresh rate or advances the guest clock early. Measure dispatch lag separately from time spent executing after dispatch.

`NWIIU_DL_FRONT_INDEX=1` enables an 8,192-entry direct-mapped index of recorded GX2 lists per runtime. It costs 128 KiB on a 64-bit host. Each hit checks the full address and points to the current ordered-map entry, so a re-recorded list retains its new data and barrier. Erasures invalidate matching entries. Misses still consult the ordered map and unrecorded lists still take the normal patch path. This option is independent of decoded PM4 packet reuse.

## Display-list replay safety

The lean and regular recording paths retain the ticket of the last submitted draw when reusing a recorded list's replay allocation. The first replay waits if that ticket is still in flight. Recording alone does not wait. Compare the `rerecord` fence count and time when changing submission. Run `gx2_render_live_lean_test` to check the barrier and `gx2_compact_uniform_replay_test` for sparse writes, ring-slot reuse, faults and replay parity.

The paced guest vsync handler selects its absolute deadline before guest clock bookkeeping. If the host is preempted during that bookkeeping, the original deadline still applies. An independent wait still selects the next blank. The clock, frame queue depth, swap interval and grace policy remain unchanged.

## Comparing changes

Use private saves and identical inputs, warm cache, guest speed, presentation mode and focus. Verify the actual scene through independent evidence such as draw totals and route markers. Exclude any route divergence, compile event or focus loss. Alternate control and candidate order, retain individual frame-time tails and check a second workload before changing defaults. Frame labels and optimisations must remain independent of any single game's timings.

## Shader reads and snapshot experiments

Three independent switches default off. Keep timing runs separate from verification and instrumented captures.

* `NWIIU_SHADER_SPANS=1` lets shader hashing read a complete, fast-readable guest arena span when it is disjoint from the current command's captured ranges. Partial overlaps, missing permissions and verification retain the existing access path. This does not reuse a hash across guest writes.
* `NWIIU_SNAP_BATCH_RANGES=1` sizes the snapshot range vector once per capture flush. Successful reads retain their original ordering and faults leave no entries. Descriptor slots and vertex ranges added after the index scan retain their offsets.
* `NWIIU_SNAP_SKIP_TIMER=1` suppresses the per-command snapshot timer. The statistics line reports `copy_ms=disabled`. The byte, range, overflow and fence counters remain available. This takes precedence over raw ticks and leaves the guest clock and refresh scheduling unchanged.

For render-thread comparisons use matching application frames. `rt_busy` is elapsed command service time and can include preemption and driver waits. It is sampled inside the swap before the current swap has finished. The `presentReturn` running total includes the finished swap and resets after every 300 swaps. Compare with the guest's arrival at `issue`, the end of its wait at `retired` and the GPU interval union. Avoid adding overlapping times.

## Running the GPU checks

The renderer tests use synthetic input. They need a graphical session, SDL3 and a working GPU. The shader optimisation test also requires SPIRV-Tools at configure time. After building the test targets, run the following command from the checkout with the path to your CMake build directory.

```sh
NWIIU_GPU_RENDER_TEST=1 SDL_AUDIO_DRIVER=dummy ctest --test-dir "$BUILD_DIR" \
  --output-on-failure -R '^(shader_optimizer_render|rt_snapshot_render|resident_geometry_render|generic_prepared_serial|generic_prepared_on)_test$'
```

Check the skipped count in the output. The default CTest run can succeed while all five graphics checks are skipped. These tests exercise rendering and snapshot consistency. For an example of a separate in-game performance comparison, see [Splatoon moving fire](splatoon-firing.md#moving-fire-and-guest-cpu-time).

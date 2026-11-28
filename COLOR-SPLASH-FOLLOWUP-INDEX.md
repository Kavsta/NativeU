# Color Splash follow-up index

Updated 2026-11-28. This index records the locally available Color Splash
follow-up history after the general checkout's comparison point, `f202a32`.
The Color Splash branch was at `b63dd38` when reviewed. This was a local
history comparison; no remote was checked during that comparison.

## Commit index

| Commit | Work | Reuse in the general runtime |
| --- | --- | --- |
| `ce0f81d` | Cleaned stale test expectations, adjusted a load-sensitive performance gate, and clarified clone/test steps. | The test fixes are only relevant if the corresponding tests exist here. The setup notes can be consulted when rebuilding. |
| `89a0a77` | Added Wind Waker HD macOS build steps and corrected the runner invocation. | Documentation already belongs to the general tool workflow. |
| `45f7900` | Cancels queued AX frame callbacks when callbacks are unregistered, avoiding a stale callback firing later. | Potentially shared Cafe runtime behavior, but callback lifecycle changes need runtime validation before porting. |
| `c3cfc13` | Changed movie callback handling and added H.264, filesystem, and playback-stall diagnostics. | Movie-specific and deferred with the current gameplay focus. |
| `5589bb8` | Added Plaza/gameplay diagnostics, including guest message-queue and scheduler tracing, and made Plaza fixes. | The queue-provenance tracing is a useful general diagnostic idea; address-based probes and behavior changes remain title-specific. |
| `b63dd38` | Added paced guest-clock handling, faster repeated fills, an indexed display-list replay allocator, smaller render-snapshot blocks and borrowed spans, a surface-copy geometry table, and an opt-in HLE-unlock pacing probe. | The guest-clock, repeated-fill, and replay-allocator changes are portable and are now in this checkout. Snapshot and surface-copy optimizations still need a Wind Waker HD comparison. The HLE-unlock probe stays out until measured. |

## Gameplay evidence and limits

- Plaza performance was still below target: the latest reported median was
  16.4 FPS, with a 9.5–20.4 FPS range. Stable 30 FPS was not reached.
- With the small snapshot blocks and surface-copy table enabled, measured
  snapshot traffic fell from roughly 1.2–1.8 GB/s to 0.31–0.47 GB/s. The
  profile still placed most samples in display-list replay, including time in
  snapshot finalization and `memmove`; this does not establish that the same
  settings help Wind Waker HD.
- The paced guest clock held a reported guest-time ratio of 1.000 over runs
  spanning 7–23 FPS. The user later confirmed gameplay speed remained stable
  during a 15-swap/s run. That is a timing-correctness result, not a 30-FPS
  performance result.

## Changes brought into this checkout

- While swap pacing is active, `Machine::current_time_ticks()` now reads the
  tied wall-clock guest time. Timed sleepers use that same clock, and idle
  advancement waits for its wall deadline instead of adding instruction-based
  ticks. This prevents busy host guest cores from making guest time race ahead.
- `GuestMemory::fill()` now seeds a repeated pattern once and expands it with
  block copies, avoiding a modulo operation for every filled byte. Aliased
  patterns retain sequential-copy behavior.
- Display-list replay blocks are indexed by capacity for best-fit reuse. The
  allocator splits spare capacity, releases unused tails when lists shrink,
  and coalesces neighboring blocks during eviction. Opt-in
  `NWIIU_DL_ARENA_STATS=1` reports arena usage every 300 swaps.

The game dump, keys, build outputs, and raw traces remain outside the repository.
The full Release build completed successfully in this checkout. Tests were not
run, and the changes have not been validated in gameplay.

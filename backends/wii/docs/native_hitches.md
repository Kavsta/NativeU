# Native Mac timing and diagnostic exports

[Black Knight results](../../../docs/games/sonic-black-knight.md) · [MEM2 module binding](native_mem2_modules.md)

## Timeline export must not block the frame thread

The graphics stream calls `timeline_frame_shown()` after presenting a picture. It previously formatted and wrote the entire JSON trace there. A roughly 24 MB trace therefore stopped graphics processing for about 400 ms, and that time appeared inside presentation accounting even though the trace's final Metal present span was about 0.1 ms. Fresh original-runtime captures also produced about 136 ms stalls.

`timeline.c` now closes an atomic recording gate and hands the frozen buffer to a writer thread. The writer waits for any producers that had already entered, exports the trace, and only then permits another capture to reuse the buffer. Setup and allocation occur at startup or on the control thread. Graphics processing does not wait for file I/O. Normal exit waits for a write in progress, but not for an unstarted capture; forced process termination still need not finish a capture. Requests while busy are ignored, rather than corrupting the buffer. Trace timestamps use the earliest captured mark so a preempted producer cannot create unsigned negative relative times.

The focused regression harness blocks the writer opening a FIFO and verifies that frame advancement continues. It exercises concurrent producers, output recovery, capture reuse, saved call chains and valid JSON. UBSan and a separate host ThreadSanitizer run passed. Existing MEM2, video timing and graphics-zone checks also passed. The exact current Mac runtime was incrementally linked without retranslating a title. No new Switch qualification is claimed.

## A late sleep is not necessarily a late timer

`WII_RECOMP_SLEEP_LOG=1` reports the requested sleep, total elapsed time, helper wake time and whether its signal arrived. If the helper woke on time but the caller resumed late, investigate scheduling and application focus rather than assuming the timer expired late.

In the retained Black Knight evidence, the old 51.7 ms event coincided with the live CPU sampler's launch at process second 231.959. A later sample started at second 235.420 and coincided with a roughly 102 ms pause affecting the helper as well as the game thread. This is strong evidence of sampler interference. Do not present profiler-affected intervals as uninstrumented performance. The existing helper remains unchanged; a direct-deadline-wait experiment did not demonstrate improvement and was reverted.

## Reproducible measurements

Use an isolated app, private saves, an unchanged shader-cache seed and the same input route. Record the exact runtime hash. Confirm actual foreground focus, an unlocked/on display, unrestricted thermal speed and no competing compiler. A foreground request alone is not proof that macOS activated the app. `recomp/tools/machine_state.py` can record those conditions.

Useful existing options:

```text
WII_RECOMP_FRAME_LOG=1
WII_RECOMP_PACE_LOG=1
WII_RECOMP_SLEEP_LOG=1
WII_RECOMP_ACTIVITY=1
WII_RECOMP_FPS_LOG=1
WII_RECOMP_CPU_LOG=1
```

`CPU_LOG` is emitted by the FPS-log path, so enable `FPS_LOG` as well. `pace g` records completed guest pictures, `pace p` Metal submission, and `pace m` actual drawable presented intervals. Keep them separate. Metal display callbacks are distinct from the older `shown` submission log.

A control-pipe request such as `timeline 300 /private/path/capture.json` captures a bounded sequence. Writing is now asynchronous, but sampling itself still has overhead. Keep live sampler windows, focus loss, loading boundaries and screenshot/readback requests labelled. Report median, p95, worst and long-frame counts alongside average FPS. A 30 FPS average with 25/41.67 ms display intervals is not perfectly even presentation.

The latest retained partial movie interior averaged 30.00 FPS with 41.67 ms display p95 and 50 ms worst, excluding the sampler and later focus loss. No intrinsic 50 ms timer fault has been established. Full current-build opening completion, a fresh Misty Lake regression and the remaining isolated title/asset-boundary gap remain open; do not call every rare hitch eliminated.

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

An unprofiled follow-up on the published build completed the full opening naturally and entered Misty Lake. Its 245-second movie window averaged 30.003 FPS on actual Metal display timestamps, with 33.33 ms p95 and two display-only gaps of 79.17/75 ms. Runtime picture p95 was 33.62 ms, worst 49.75 ms. No late sleeps, interpreter fallback or new shader compilation appeared in that window. Screen captures are labelled; capture causation for a nearby display gap is not established. Startup/loading boundaries and copied-texture graphics waits remain separate issues, not evidence of an intrinsic 50 ms timer fault. Do not call every rare hitch eliminated.

A separate focused 35-second movement/jump window averaged 30.009 FPS on display timestamps, with 41.67 ms p95/58.33 ms worst; runtime p95 was 34.66 ms/worst 66.16 ms. Two long runtime frames included 22–32 ms waiting for copied-texture work on the graphics thread. No late sleep, shader compilation or interpreter fallback occurred there. Diagnose copy/readback ordering and workload before removing required synchronisation. A later focus-invalid traced interval is kept separate and must not replace the unprofiled performance result.


## Viewport origin and water distortion

The shared GX viewport must subtract the programmed BP scissor offset, in two-pixel units, from the XF centre. A fixed 342 works only at the usual `(171,171)` offset. Black Knight moved this offset for its water-distortion pass while clipping moved independently: most of a 256×256 texture was left blank. Viewport and frozen-depth reconstruction now use the programmed origin. Headless replay and live Misty Lake confirm removal of the captured vertical reflection streaks while retaining indirect distortion. The regression harness covers default, shifted, fractional and negative origins and frozen-depth coordinates.

A corrected-water lake route still contains a 66.2 ms runtime hitch despite averaging 30 FPS. Separate temporary instrumentation found slow 32×32 EFB reads whose completion wall time substantially exceeded their command buffers' GPU execution, while copied-texture encoding generally stayed below a 2 ms logging threshold. These are different operations; a long graphics handoff is not automatically expensive CPU pixel encoding. The readback ticket ring did not recycle any observed ticket. Do not expand it or disable required synchronisation without evidence.


Temporary Metal timestamp instrumentation subsequently separated slow EFB reads into median 0.006 ms submission, 4.034 ms before GPU execution, 0.738 ms GPU execution and 0.170 ms completion wakeup (110 logged 32×32 reads above 2 ms). Pre-GPU time includes prior queued work and driver scheduling. An intrusive Metal trace also showed roughly a frame of command assembly before submission, followed by about 6 ms of GPU execution span. Neither is a settled-FPS benchmark. Completion-signal waits, frame-end-only prefetch and earlier copy-boundary submission did not establish full-frame gains; forced long-pass splitting changed pixels beyond unchanged-control variability. All were removed. The original Metal submission/synchronisation and host-sleep paths remain unchanged. Diagnose the last writer and predecessor command buffers before attempting a correctness-preserving within-frame EFB-read path.


## EFB coverage and deterministic readback sampling (local follow-up)

A temporary Black Knight diagnostic recorded 116 pairs of depth peeks: a 32×32 request followed by a whole-EFB request with the same depth-write version. The shared EFB cache now learns the bounding rectangle of the preceding query group. After invalidation it fetches fresh pixels covering that region; an unexpected query still falls back to the full EFB. Only coverage is retained, never previous-generation pixel validity. Colour and depth histories are independent. Backends must explicitly advertise `read_picture_exact` before coverage learning is enabled; Vulkan and OpenGL keep their existing policy pending their own sampling qualification. `WII_RECOMP_NO_PEEK_REGION` disables learning for comparison.

Metal's old interpolated nearest-sampling UVs could choose a different physical texel when the requested rectangle changed size. The new peek-only shaders use absolute integer texel locations, selecting the physical pixel nearest each guest pixel's centre. Synthetic per-texel colour/depth patterns match both the CPU reference and whole/partial-region reads at 1×, 1.5×, 2× and 3×. Ordinary texture copies, filtering, water effects and rendering resolution are unchanged. The previous sampler produced 32,997 partial/full differences per plane in the 2× diagnostic; the new checks produce zero.

On the same private runtime, completed focused coverage on/off routes averaged approximately 30 FPS. Readback-triggered flush counts fell from 214 to 114, but mean peek-frame handoff wait remained roughly 5.5–5.6 ms. This reduces redundant synchronisation without demonstrating elimination of the dominant wait or a broad FPS increase. Short-route display p95 was 41.67 ms in both modes. Residual hitches remain.

A separate Metal unchanged-state strip-draw path is **disabled by default**. `WII_RECOMP_METAL_DRAW_REUSE=1` opts in; `WII_RECOMP_NO_METAL_DRAW_REUSE` overrides it. It preserves individual draws, primitive type and order while skipping redundant pipeline/map/sampler lookup. State updates, clears, uploads and encoder boundaries invalidate reuse. Real-Metal synthetic ordering/state checks pass, but the final live control lost focus and stopped early, so no matched full-frame improvement is established. Indexed batching and extra pass/submission experiments remain excluded.

The replay tool now subtracts memory-restoration thread CPU time from thread CPU time, and wall time from wall time. Its old mixed-clock subtraction could report negative working time. Exploratory repeats that overlapped compilation or live gameplay are not clean CPU performance evidence. Complete an idle paired replay and focused on/off live comparison before promoting the optional draw path. The exact final combined source has not yet completed a natural full opening/movie qualification.

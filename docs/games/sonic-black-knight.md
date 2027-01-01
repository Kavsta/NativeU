# Sonic and the Black Knight

[Compatibility](../compatibility.md#wii) · [Controller profile](../../configs/wii-rene8p/) · [Shared MEM2 runtime fix](../../backends/wii/docs/native_mem2_modules.md) · [Mac hitch investigation](../../backends/wii/docs/native_hitches.md)

USA revision 0, disc ID `RENE8P`. Target **30 FPS**, with no 60 FPS patch. These are local development results, not a full-game certification.

## Native macOS

The Metal build booted, created a profile, completed the opening story movie and cleared the first Misty Lake mission in earlier testing. A saved profile reloaded in a fresh process; completed-mission persistence remains unverified. A short 120-frame gameplay sample measured 30.00 FPS, 33.33 ms median and 33.94 ms p95. Do not generalise that four-second sample to the whole game.

The already translated movie/UI module loaded in MEM2 but was not bound by the shared runtime. General MEM2 dispatch and validated cross-bank import support now binds 1,890 functions and eliminates the 838 fallback destinations seen in the original startup. One matched runtime-picture window improved from 48.25 ms p95 to 33.61 ms p95. A separate native Metal display sample averaged 30.03 FPS with 33.33 ms p95 and 50 ms worst.

The later diagnostic investigation identified a synchronous timeline JSON export on the graphics thread. That capture completion, not the final Metal present itself, accounted for the recorded roughly 400 ms presentation-attributed stall. Trace output now runs on a worker with a frozen capture. Blocked-output, concurrent-producer and recovery tests passed, including UBSan and a separate ThreadSanitizer execution.

The published exporter build subsequently completed the opening story movie **to its natural ending**, advanced into the illustrated sequence and reached controllable Misty Lake using private save copies. A 245-second movie window contained 7,350 actual Metal display intervals: 30.003 FPS average, 33.33 ms median/p95 and 79.17 ms worst, with two intervals over 50 ms and none over 100 ms. Runtime pictures averaged 30.000 FPS, with 33.62 ms p95, 49.75 ms worst and none over 50 ms. No live CPU sampler or timeline capture was active during that movie; sampled focus and machine conditions were valid. Sparse window captures are labelled. Residual display-only unevenness remains, and the complete movie was observed even though the numerical window omits a few initial transition seconds.

A focused 36-second entrance/bridge route subsequently exercised movement and jumps; its conservative 35-second window measured 30.009 FPS on actual display timestamps (41.67 ms p95, 58.33 ms worst) and 30.001 FPS in runtime pictures (34.66 ms p95, 66.16 ms worst). Three runtime intervals exceeded 50 ms, none 100 ms. Two spikes included 22–32 ms of graphics waits after copied-texture touches, without late sleeps or shader compilation. First-load Misty Lake transitions still reached 116.67 ms on display. This is short-route verification, not whole-game or perfectly steady-frame certification. Tests were muted, and no new sword-target or completed-mission save claim is made.

The old 51.7 ms sleep coincided with a live CPU sampler starting about 232 seconds after launch. A new sampling pass coincided with a 102 ms pause affecting the helper as well. This strongly implicates profiler interference; it does not prove an intrinsic timer fault. Focus loss also produced late resumption after an on-time helper signal. The existing timer helper is retained; a direct-wait experiment was rejected and reverted. Keep profiler and focus-invalid windows separate from ordinary playback measurements.

A subsequent local shared GX fix aligns the XF viewport with the programmed BP scissor offset, including frozen-depth reconstruction. This corrected the captured water/reflection streaking in headless replay and live Misty Lake without disabling distortion. The focused regression (including UBSan), copy-encoding and Metal translation checks pass. A short corrected-water lake route averaged 30.002 FPS on actual display timestamps (41.67 ms p95, 66.67 ms worst) and runtime pictures (34.91 ms p95, 66.20 ms worst), with one interval over 50 ms in each stream. The starting viewpoint differs from the previous entrance route; no comparative speed gain is claimed.

The local readback follow-up corrects Metal EFB peek sampling so partial and full reads select identical physical texels. A backend-qualified coverage predictor fetches fresh pixels for repeated query groups; one completed focused on/off pair reduced readback-triggered flushes from 214 to 114 while both averaged 30 FPS. It did not establish a reduction in the dominant GPU wait or eliminate occasional hitches. A further unchanged-state Metal draw optimisation remains opt-in pending a complete focused comparison. A separate enabled sample averaged 30.003 FPS display, with 33.33 ms p95 and 50.00 ms worst; runtime worst was 50.63 ms. Its focus-invalid, interrupted control cannot support a comparative improvement claim. The final combined source still needs full-opening regression; the natural-ending verification above belongs to the published exporter build.

Known limitations: some menu-background artefacts, occasional loading/display/copy gaps, unreliable default single-axis sword shake and incomplete save/combat coverage. Other water views and possible stone-texture issues still need broader visual coverage. Earlier Mac audio playback was audible, but the latest performance tests were muted and do not requalify sound quality.

## Controls

Use the [draft controller profile](../../configs/wii-rene8p/). A Nunchuk is required. Keyboard movement is WASD, Wii A is Z, Wii B is X, guard is Left Shift, Nunchuk C is C, sword shake is Q and Plus is Enter. Hold Z and X together at the title. The default shake did not reliably hit targets; explicit multi-axis accelerometer pulses did. Directional sword techniques need further validation before release.

## Separate Switch 1 target

The shared MEM2 improvements also reached active Misty Lake in Ryujinx and on stock hardware, but the Mac rating is not a Switch performance claim. Matched physical controls measured approximately **9.8–10.0 FPS**, with a magenta sky defect absent from the corresponding Ryujinx scene. The general optional mesh decoder passed correctness checks but did not improve full-frame performance in an off/on/off comparison (9.896 / 9.822 / 9.857 FPS). It remains disabled by default. A diagnostic profile still attributed about 34 ms per picture to decoding.

Switch development is paused. The borrowed wireless slot was restored and verified after its last successful diagnostic. The newer native Mac timeline-export work has not been rebuilt or qualified on Switch. The standalone card NRO remains an earlier bounded lab build, not a finished player release.

Bring your own dump. Generated game code, extracted assets, saves, screenshots, shader caches and device credentials are private and are not part of this source change.

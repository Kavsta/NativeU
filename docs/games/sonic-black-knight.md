# Sonic and the Black Knight

[Compatibility](../compatibility.md#wii) · [Controller profile](../../configs/wii-rene8p/) · [Shared MEM2 runtime fix](../../backends/wii/docs/native_mem2_modules.md) · [Mac hitch investigation](../../backends/wii/docs/native_hitches.md)

USA revision 0, disc ID `RENE8P`. Target **30 FPS**, with no 60 FPS patch. These are local development results, not a full-game certification.

## Native macOS

The Metal build booted, created a profile, completed the opening story movie and cleared the first Misty Lake mission in earlier testing. A saved profile reloaded in a fresh process; completed-mission persistence remains unverified. A short 120-frame gameplay sample measured 30.00 FPS, 33.33 ms median and 33.94 ms p95. Do not generalise that four-second sample to the whole game.

The already translated movie/UI module loaded in MEM2 but was not bound by the shared runtime. General MEM2 dispatch and validated cross-bank import support now binds 1,890 functions and eliminates the 838 fallback destinations seen in the original startup. One matched runtime-picture window improved from 48.25 ms p95 to 33.61 ms p95. A separate native Metal display sample averaged 30.03 FPS with 33.33 ms p95 and 50 ms worst.

The later diagnostic investigation identified a synchronous timeline JSON export on the graphics thread. That capture completion, not the final Metal present itself, accounted for the recorded roughly 400 ms presentation-attributed stall. Trace output now runs on a worker with a frozen capture. Blocked-output, concurrent-producer and recovery tests passed, including UBSan and a separate ThreadSanitizer execution.

The latest partial opening-story interior covers 5,130 actual Metal display intervals: 30.00 FPS average, 33.33 ms median, 41.67 ms p95, 50 ms worst and no interval over 50 ms. Guest-picture p95 was 33.74 ms, with one 50.74 ms interval. The sample excludes the live CPU sampler window and ends before later focus loss. It is **partial movie evidence**: testing was stopped before completing this latest movie run and reaching Misty Lake. The current exporter build still needs that full regression.

The old 51.7 ms sleep coincided with a live CPU sampler starting about 232 seconds after launch. A new sampling pass coincided with a 102 ms pause affecting the helper as well. This strongly implicates profiler interference; it does not prove an intrinsic timer fault. Focus loss also produced late resumption after an on-time helper signal. The existing timer helper is retained; a direct-wait experiment was rejected and reverted. Keep profiler and focus-invalid windows separate from ordinary playback measurements.

Known limitations: stretched water reflections, some menu-background artefacts, occasional loading/display gaps, unreliable default single-axis sword shake and incomplete save/combat coverage. Earlier Mac audio playback was audible, but the latest performance tests were muted and do not requalify sound quality.

## Controls

Use the [draft controller profile](../../configs/wii-rene8p/). A Nunchuk is required. Keyboard movement is WASD, Wii A is Z, Wii B is X, guard is Left Shift, Nunchuk C is C, sword shake is Q and Plus is Enter. Hold Z and X together at the title. The default shake did not reliably hit targets; explicit multi-axis accelerometer pulses did. Directional sword techniques need further validation before release.

## Separate Switch 1 target

The shared MEM2 improvements also reached active Misty Lake in Ryujinx and on stock hardware, but the Mac rating is not a Switch performance claim. Matched physical controls measured approximately **9.8–10.0 FPS**, with a magenta sky defect absent from the corresponding Ryujinx scene. The general optional mesh decoder passed correctness checks but did not improve full-frame performance in an off/on/off comparison (9.896 / 9.822 / 9.857 FPS). It remains disabled by default. A diagnostic profile still attributed about 34 ms per picture to decoding.

Switch development is paused. The borrowed wireless slot was restored and verified after its last successful diagnostic. The newer native Mac timeline-export work has not been rebuilt or qualified on Switch. The standalone card NRO remains an earlier bounded lab build, not a finished player release.

Bring your own dump. Generated game code, extracted assets, saves, screenshots, shader caches and device credentials are private and are not part of this source change.

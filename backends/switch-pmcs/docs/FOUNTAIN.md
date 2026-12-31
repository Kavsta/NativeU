# Red District fountain on Switch 1

See the [latest fixed 720p comparison and testing procedure](FOUNTAIN-RETEST.md#shared-backend-hardware-comparison) for the shared backend and the verified pacing fixes. This page records the earlier timestamp and submission tests.

**The fountain averaged 17.50–17.60 FPS at fixed 1280×720.** The [opening route](PMCS-HANDHELD.md#physical-results) reached 30 FPS during a different minute of movement. The new measurements cover a later scene at the drained fountain, after the first battle. The [manual player](PLAYER.md) and the lab have different input and logging paths.

## Matched hardware results

The diagnostic runs used EU v0, a private copy of a Mac checkpoint, GamePad presentation, 1,836 shaders, uniform cache mode 1 and fixed 720p. Each launch reported 1020 MHz CPU, 307 MHz GPU and 1331 MHz memory. All three reached the fountain, reported zero unimplemented imports and exited cleanly.

| Setting | Blue District FPS | Red entry FPS | Walk FPS | Fountain FPS | Fountain median | Fountain p95 | GPU busy median |
|---|---:|---:|---:|---:|---:|---:|---:|
| Reference | 29.94 | 18.19 | 17.64 | 17.50 | 57.45 ms | 58.78 ms | 36.83 ms |
| Completion timestamp | 30.00 | 18.13 | 17.46 | 17.60 | 57.05 ms | 58.38 ms | 36.78 ms |
| Timestamp and 256-draw submission | 29.98 | 18.00 | 17.43 | 17.55 | 57.31 ms | 58.29 ms | 37.08 ms |

Each setting has one run. All 276 measured fountain intervals in each run exceeded 40 ms. The final views averaged about 1,323 draws per frame. The two follow-ups extended a late rightward input in Blue District to make the exit more reliable. The entry position varied slightly, so use the settled fountain for comparison. Neither experiment demonstrated a meaningful improvement. Both remain outside the player.

## What to investigate next

- The reference main thread used about 21.6 ms of CPU time per frame. Two draw completion waits totalled about 17.9 ms and a recurring sleep took 16.684 ms. Separate the callers of GX2WaitForVsync and OSSleepTicks, then correlate queue drains, writeback, submission and display retirement on one timeline. The timestamp correction never triggered in the slow steady windows.
- A group of roughly 500 draws to five colour targets occupied about 20.5 ms of the 36.83 ms GPU busy median. The label B54FC106 identifies the first program of that group. Measure individual shader groups, coverage and depth rejection before attributing its cost. Verify consumers of colour and scan copies before changing any barriers.
- Smaller batches raised submissions from about 4.6 to 12.4 per frame. GPU start idle fell, but total elapsed time barely moved. CPU and GPU waits overlap. At the reference median, the elapsed frame needs about 24.1 ms less work or waiting to fit 33.33 ms. GPU busy time alone exceeds that budget by about 3.5 ms. Keep the dynamic fallback, full depth, effects, audio and correct screen selection.

## Reproduce the measurement

1. Prepare the [default lab](../README.md#prepare-a-local-source-tree) and follow the [build guide](BUILDING-switch-pmcs.md). For the timestamp trial prepare a different directory with `--variant clock-test`. Its reviewed tree is `0c7ec028ad192009b02addaaa8f53c712755b784`. Configure it with `-DYEXP_DEV_TOOLS=ON` and leave the player option off.
2. Supply your own EU save at the Blue District block after the first battle. Use a separate copy per run. Select single-screen GamePad mode at the title and verify that the game has saved the preference. Check for the full 1280×720 GamePad image. A forced view alone cannot switch the game to this mode.
3. Start with [native720.env.example](../../switch-swhd/tools/swhdbase/pmcs-handheld/native720.env.example), the matching private camera pack and the [fountain route](../tests/fountain.route). Set the four private paths from the [lab guide](PMCS-HANDHELD.md#build-and-isolate-the-test), then replace the corresponding values with `NATIVEU_TV=0`, `NATIVEU_EXIT_AFTER_S=235`, `NATIVEU_PORT_SWAPS=1030` and `NATIVEU_GPU_CENSUS=30`. Keep screenshots, stats and shader coverage enabled. The route's port marker is the Red District script. To match the original reference exactly, change the endpoint `blue+874` to `blue+856` on a private copy.
4. Use the default submission threshold of 1,024 draws for the first two runs. Enable `NATIVEU_READY_CLOCK=1` only in the two clock-test runs. Set `NATIVEU_DK_SUBMIT_DRAWS=256` only in the third run. Qualify each configuration offline before hardware use. Keep saves, captures, raw logs and binaries private.
5. From the NativeU root, run `python3 -B backends/switch-pmcs/tests/fountain.py "$RUN_DIR"` on each folder containing `yexp.log` and `pmcs-frames.csv`. Review the matching screenshots separately. The reader rejects missing markers, duplicate swaps, invalid timestamps and reduced-scale samples.

FPS uses successive presentation timestamps. The four windows are Blue +360…435, Red +230…350, Red +470…541 and Red +625…900. They exclude the four capture readbacks. GPU time uses the pass census every 30 frames and excludes idle time. Each settled window contained nine GPU samples.

Run `python3 -B -m unittest discover -s backends/switch-pmcs/tests` for synthetic reader tests. For the completion history test, compile [check_clock.cpp](../tests/check_clock.cpp) with C++17, threads, assertions and the prepared clock-test tree's `runtime/src/gx2` include directory.

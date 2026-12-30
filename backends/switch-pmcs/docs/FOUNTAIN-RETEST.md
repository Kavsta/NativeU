# Switch 1 • Color Splash EU • Port Prisma and Ruddy Road

This is a source handoff against NativeU `5d00685`. Use the **lab** variant to reproduce the measurements. Keep a separate player build for manual play. This change leaves the original lab, player, clock experiment and Woolly World source trees available.

## Assemble the sources

From the NativeU root, use three new sibling directories outside the checkout. Each command accepts `--cache /path/to/local/scbl-nx` for offline use.

```sh
work=$(mktemp -d)
pmcs=backends/switch-pmcs
python3 "$pmcs/prepare.py" "$work/original"
python3 "$pmcs/prepare.py" "$work/lab" --fountain
python3 "$pmcs/prepare.py" "$work/player" --variant player --fountain
```

| Source | Verified Git tree before private inputs |
|---|---|
| Original lab | `6a657a661cd8ada7e8619fefd92034a5c482bfba` |
| Lab with fixes | `3b1fa7dcd33b4b68248c993b704c93c5ee810f1a` |
| Player with fixes | `ab0a14a1013f4a97f9a9888d58efdab5aa91668c` |

Continue with the [build instructions](BUILDING-switch-pmcs.md) or [player instructions](PLAYER.md) using the directory already prepared. Use your own EU inputs, shader pack and a disposable copy of your save. Keep the wireless launcher, test saves and HOME saves separate. The patches contain no game data, shaders, save files, device configuration or binaries.

## Changes and limits

- **Ruddy Road** — deko3d reserved five words for a pair of vertex address packets that require six. At a chunk boundary the next allocation could overwrite part of a packet. The reservation now uses both command sizes. The old writer reproduced the observed B197 method `0x1f28` with data `0x200205f2` in 12 of 48,195 synthetic layouts. It overran in 2,040 cases. Both corrected writers had zero overruns and zero signature matches.
- **Frame pacing** — the presenting guest thread can consume one flip retired during its own swap. A fresh receipt requires adjacent swaps, matching ownership, one retirement and the native interval. It expires after 1 ms and cannot satisfy a second wait. Explicit late-flip mode takes priority. Leave `YEXP_LATE_FLIP_NOWAIT` unset for this comparison. Set `YEXP_SERVICE_FLIP=1` or `0` explicitly so the same executable serves both runs.
- **Paint mask** — a narrowly matched BC4 coverage texture paired with a small BC1 input uses a limited mip blend. This mitigated excess shine on distant faces in the earlier field run. The guest sampler cache and other textures retain their settings. Use `YEXP_MASK_DETAIL=0` for a visual control. A brief title highlight and intermittent layered or uncoloured Toad still need independent checks. The material switching experiments are excluded.
- **Lab only** — check queue state even when a semaphore signals, bound retries and stream writes, record the first driver fault and guard the return to the launcher. A failed remote run must exit without an automatic restart. The guard logic passed host checks. No deliberate GPU fault was injected on hardware.

## Matched handheld runs

The instrumented lab NRO had SHA-256 `ce886fab3eb3bad7c909f64daa2e3628a419a617c9f25be07cd7391cd483b7ff`. Both runs used the same executable and [route](../tests/fountain_fixed.route), stock clocks, 1280 × 720, `WWHD_DYNAMIC_RES=0`, `WWHD_RES_SCALE=1.0` and the same EU shader pack. Start from the same Blue District save copy each time. The route marks Blue and Red script loads and captures five views. Keep audio, GamePad display, shader pack, save state and graphics settings identical across the pair.

The enabled run `swhdfnt11-69b64d40` came first with 2,431 presentations. The disabled run `swhdfnt12-0e4971ca` had 2,430. Both returned cleanly without reported queue faults or query timeouts. One pair establishes a useful control. Repeat in reverse order to measure run-to-run variation.

| Scene | Mark and inclusive offsets | Intervals | Off FPS | On FPS | Off median ms | On median ms | On p95 ms | On worst ms |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Blue | blue +360…435 | 76 | 29.94 | 29.97 | 33.45 | 33.46 | 36.71 | 38.35 |
| Red entry | port +230…350 | 121 | 17.96 | 24.91 | 55.91 | 39.79 | 42.94 | 43.89 |
| Walking | port +470…541 | 72 | 17.36 | 23.78 | 58.00 | 41.95 | 45.75 | 46.24 |
| Fountain | port +625…900 | 276 | 17.49 | 23.82 | 57.55 | 41.78 | 44.87 | 48.59 |

At the fountain the change saves **15.77 ms** at the median against the disabled control. The earlier enabled build averaged 24.14 FPS. This integration recovers most of that performance and still misses the 33.33 ms target. The median GPU busy time was 36.75 ms across nine samples. GPU work overlaps CPU work, so do not add those times together.

Three local Ryujinx runs recorded 2,363, 2,361 and 3,553 full-size presentations. The field route still reported some occlusion query timeouts in emulation. The earlier corrected physical Ruddy Road run reached 25.33 FPS on the map, 30.04 settled and 28.94 moving. This latest physical pair covered Port Prisma only. The source snapshots above omit the extra profiling instrumentation used for the measurements. They were checked for source identity after extraction. No new standalone HOME binary was qualified from this handoff.

## Check locally

The writer test expects the uncorrected control first, then the corrected trees. It uses Clang with address and undefined behaviour sanitizers. The receipt simulation covered 500,000 intervals with 102,024 eligible events and no double use.

```sh
tests="$pmcs/tests"
python3 "$tests/vbo-regression.py" "$work/original" "$work/lab" "$work/player"
for check in check-swap check-replay check-safety; do
  clang++ -std=c++20 -O2 -I"$work/lab/runtime/src" -I"$work/lab/runtime/src/gx2" \
    "$tests/$check.cpp" -o "$work/$check" && "$work/$check" || exit 1
done
```

For existing run directories containing `yexp.log` and `pmcs-frames.csv`, run `python3 "$tests/fountain_intervals.py" /path/to/on /path/to/off`. The script calculates FPS from elapsed presentation time, includes the preceding timestamp and rejects incomplete, scaled or non-monotonic windows.

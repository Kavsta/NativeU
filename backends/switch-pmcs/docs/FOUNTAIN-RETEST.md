# Switch 1 • Color Splash EU • Port Prisma and Ruddy Road

Use the **lab** variant to reproduce the measurements. Prepare a separate player tree for manual play. The current source combines the collaborator’s shared backend at `a309c21` with the optional Color Splash fixes from `c3d00c1`.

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
| Current shared lab | `6e2220db0a542c79c8249060a78d7e049eea38e6` |
| Lab with fixes | `6c4198a2e6320ae7b8fe6b1be347f85d82b0c13b` |
| Player with fixes | `2731aa1e2d4654ea7b485149fd1c293ee2973c7a` |

Continue with the [build instructions](BUILDING-switch-pmcs.md) or [player instructions](PLAYER.md) using the directory already prepared. Use your own EU inputs, shader pack and a disposable copy of your save. Keep the wireless launcher, test saves and HOME saves separate. The patches contain no game data, shaders, save files, device configuration or binaries.

## Changes and limits

- **Ruddy Road** — deko3d reserved five words for a pair of vertex address packets that require six. At a chunk boundary the next allocation could overwrite part of a packet. The reservation now uses both command sizes. The old writer reproduced the observed B197 method `0x1f28` with data `0x200205f2` in 12 of 48,195 synthetic layouts. It overran in 2,040 cases. Both corrected writers had zero overruns and zero signature matches.
- **Frame pacing** — the presenting guest thread can consume one flip retired during its own swap. A fresh receipt requires adjacent swaps, matching ownership, one retirement and the native interval. It expires after 1 ms and cannot satisfy a second wait. Explicit late-flip mode takes priority. Leave `YEXP_LATE_FLIP_NOWAIT` unset for this comparison. Set `YEXP_SERVICE_FLIP=1` or `0` explicitly so the same executable serves both runs.
- **Paint mask** — a narrowly matched BC4 coverage texture paired with a small BC1 input uses a limited mip blend. This mitigated excess shine on distant faces in the earlier field run. The guest sampler cache and other textures retain their settings. Use `YEXP_MASK_DETAIL=0` for a visual control. A brief title highlight and intermittent layered or uncoloured Toad still need independent checks. The material switching experiments are excluded.
- **Lab only** — check queue state even when a semaphore signals, bound retries and stream writes, record the first driver fault and guard the return to the launcher. A failed remote run must exit without an automatic restart. The guard logic passed host checks. No deliberate GPU fault was injected on hardware.

## Earlier hardware pacing comparison

The instrumented lab NRO had SHA-256 `ce886fab3eb3bad7c909f64daa2e3628a419a617c9f25be07cd7391cd483b7ff`. Both runs used the same executable and [route](../tests/fountain_fixed.route), stock clocks, 1280 × 720, `WWHD_DYNAMIC_RES=0`, `WWHD_RES_SCALE=1.0` and the same EU shader pack. Start from the same Blue District save copy each time. The route marks Blue and Red script loads and captures five views. Keep audio, GamePad display, shader pack, save state and graphics settings identical across the pair.

The enabled run `swhdfnt11-69b64d40` came first with 2,431 presentations. The disabled run `swhdfnt12-0e4971ca` had 2,430. Both returned cleanly without reported queue faults or query timeouts. One pair establishes a useful control. Repeat in reverse order to measure run-to-run variation.

| Scene | Mark and inclusive offsets | Intervals | Off FPS | On FPS | Off median ms | On median ms | On p95 ms | On worst ms |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Blue | blue +360…435 | 76 | 29.94 | 29.97 | 33.45 | 33.46 | 36.71 | 38.35 |
| Red entry | port +230…350 | 121 | 17.96 | 24.91 | 55.91 | 39.79 | 42.94 | 43.89 |
| Walking | port +470…541 | 72 | 17.36 | 23.78 | 58.00 | 41.95 | 45.75 | 46.24 |
| Fountain | port +625…900 | 276 | 17.49 | 23.82 | 57.55 | 41.78 | 44.87 | 48.59 |

At the fountain the change saves **15.77 ms** at the median against the disabled control. The earlier enabled build averaged 24.14 FPS. This integration recovers most of that performance and still misses the 33.33 ms target. The median GPU busy time was 36.75 ms across nine samples. GPU work overlaps CPU work, so do not add those times together.

Three local Ryujinx runs recorded 2,363, 2,361 and 3,553 full-size presentations. The field route still reported some occlusion query timeouts in emulation. The earlier corrected physical Ruddy Road run reached 25.33 FPS on the map, 30.04 settled and 28.94 moving. This latest physical pair covered Port Prisma only. The earlier comparison used an instrumented lab build. The current combined player tree passed source assembly and synthetic checks. It still needs its own full hardware playthrough.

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

## Shared backend hardware comparison

Three new runs covered the same Blue District, Red District and fountain windows at 1280 × 720, with dynamic resolution disabled, `YEXP_SERVICE_FLIP=1`, the same save contents, and stock clocks of 1,020 MHz CPU, 307.2 MHz GPU and 1,331.2 MHz memory. The older baseline was followed by the combined backend and a repeat of the older build. A separate run toggled rectangle handling on the combined backend. The older control also carried a path trace. The shared build SHA-256 was `17ad98d2afca3230d793afaef7e82db367e5b6aaa0d4fdaef065ffcb1f924283`.

| Scene | Earlier control | Combined backend | Fresh control | Combined with rectangle handling |
|---|---:|---:|---:|---:|
| Blue District | 29.97 FPS | 29.97 FPS | 29.93 FPS | 29.97 FPS |
| Red entry | 24.91 FPS | 24.28 FPS | 25.08 FPS | 24.64 FPS |
| Red walking | 23.78 FPS | 23.27 FPS | 24.01 FPS | 23.59 FPS |
| Fountain | 23.82 FPS | 23.15 FPS | 23.67 FPS | 23.62 FPS |
| Fountain median frame | 41.78 ms | 43.22 ms | 42.23 ms | 42.23 ms |
| Fountain p95 frame | 44.87 ms | 45.81 ms | 44.91 ms | 45.37 ms |
| Fountain median GPU busy | 36.75 ms | 36.77 ms | 36.75 ms | 37.03 ms |

The new receipts are `1eaca3c2` (combined), `e259c03b` (control), and `924b62c9` (rectangle handling). Each run produced five screen captures, returned normally and reported zero queue faults or occlusion timeouts. Across the new runs, the launcher restored the previous test files and reported a fresh process on return.

The combined backend gives no measured FPS gain over the controls. Its rectangle handler restores about one skipped draw per frame and passed both coverage checks in the last run. This was tested with `YEXP_RECT=2` for limited diagnostic output. It remains optional for Color Splash. All 134 hardware shader requests came from cache in both combined runs. The backend also classifies empty PM4 register writes as no-ops rather than reporting them as unhandled packets.

The combined lab completed the title, world map and Ruddy Road route in Ryujinx. Both old and combined runs compiled 22 shaders on that longer route with clean local caches. They reported at least 12 occlusion timeouts each and no queue faults. Keep long-route coverage and Switch hardware qualification separate from the fountain result.

## Run a repeatable lab comparison

1. Prepare the lab with `--fountain` and build with `YEXP_DEV_TOOLS=ON`. Fix the output at 1280 × 720 with `NATIVEU_DYNAMIC_RES=0` and `NATIVEU_RES_SCALE=1.0`. Use the [fixed fountain route](../tests/fountain_fixed.route), preserve audio and GamePad display settings, and start each run from a fresh copy of the same save. Use the same shader pack and cache policy. Compare one candidate setting or build change at a time.
2. Use the same scene marks and screenshot offsets. Keep screenshots outside timing windows. Qualify the exact executable in Ryujinx first. For the fountain route use the existing `NATIVEU_PORT_SWAPS` stop. For new routes, developer builds can stop once all `NATIVEU_EXIT_WHEN` clauses are true or any `NATIVEU_EXIT_FAIL_WHEN` clause is true. A `level` mark enables the `level_swaps` counter. For a route that writes five captures, `NATIVEU_EXIT_WHEN=level_swaps>=1030,shots>=5` waits for both. Keep a time cap for a route that misses its mark.
3. Repeat on stock Switch hardware, ideally in both run orders. Record the build, route and input hashes privately. Require the expected scene marks, clean receipt, matching capture count and verified restoration of the test slot. Recheck the actual clocks from the log. Run the coverage and timing readers on every result.

```sh
tools="$PMCS_SOURCE/tools/swhdbase"
python3 "$tools/check_live.py" "$RUN_DIR/yexp.log"
python3 "$tools/check_gaps.py" --table "$RUN_DIR/yexp.log"
python3 backends/switch-pmcs/tests/fountain_intervals.py "$RUN_DIR"
```

The shader check requires actual shader requests in the log. The coverage check reports skipped draws, unsupported packets and similar gaps separately from frame time. Review the images even when the checks pass. Current lab route images use `route-*.png`, while older logs use `window-*.png`.

On the earlier detailed fountain sample, material program `06CD7627B54FC106` accounted for 17.75 ms across 462 draws targeting five colour buffers. The earlier world-map trace had 38.77 ms median GPU busy and 0.01 ms median submit gaps. The map program `2AA4325166EFDAF4` took 11.75 ms across 21 draws in a detailed sample. Prioritise fragment work, coverage and attachment traffic. Compare GPU busy time and full frame time separately.

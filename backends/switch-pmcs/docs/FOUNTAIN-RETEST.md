# Switch 1 • Color Splash EU • Port Prisma and Ruddy Road

Use the **lab** variant with `--fountain` to reproduce the measurements. Prepare a separate player tree for manual play. The current source combines the collaborator’s shared backend from `best-0101` at `3578c0c3` with the optional Color Splash fixes from `c3d00c1`.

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
| Current shared lab | `0c078decf9c2ab3952854f1657c456dfb049e36e` |
| Lab with fixes | `a2dbc1577c1ba8d82d7b10382d59cd506bb66574` |
| Player with fixes | `7d3df371eb93587b6b851344c051cce217d6ebc2` |

Continue with the [build instructions](BUILDING-switch-pmcs.md) or [player instructions](PLAYER.md) using the directory already prepared. Use your own EU inputs, shader pack and a disposable copy of your save. Keep the wireless launcher, test saves and HOME saves separate. The patches contain no game data, shaders, save files, device configuration or binaries.

## Changes and limits

- **Ruddy Road** — deko3d reserved five words for a pair of vertex address packets that require six. At a chunk boundary the next allocation could overwrite part of a packet. The reservation now uses both command sizes. The old writer reproduced the observed B197 method `0x1f28` with data `0x200205f2` in 12 of 48,195 synthetic layouts. It overran in 2,040 cases. Both corrected writers had zero overruns and zero signature matches.
- **Frame pacing** — the presenting guest thread can consume one flip retired during its own swap. A fresh receipt requires adjacent swaps, matching ownership, one retirement and the native interval. It expires after 1 ms and cannot satisfy a second wait. Explicit late-flip mode takes priority. Leave `NATIVEU_LATE_FLIP_NOWAIT` unset for this comparison. Set `NATIVEU_SERVICE_FLIP=1` or `0` explicitly so the same executable serves both runs.
- **Paint mask** — a narrowly matched BC4 coverage texture paired with a small BC1 input uses a limited mip blend. This mitigated excess shine on distant faces in the earlier field run. The guest sampler cache and other textures retain their settings. Use `NATIVEU_MASK_DETAIL=0` for a visual control. A brief title highlight and intermittent layered or uncoloured Toad still need independent checks. The material switching experiments are excluded.
- **Lab only** — check queue state even when a semaphore signals, bound retries and stream writes, record the first driver fault and guard the return to the launcher. A failed remote run must exit without an automatic restart. The guard logic passed host checks. No deliberate GPU fault was injected on hardware.

## Earlier hardware pacing comparison

The instrumented lab NRO had SHA-256 `ce886fab3eb3bad7c909f64daa2e3628a419a617c9f25be07cd7391cd483b7ff`. Both runs used the same executable and [route](../tests/fountain_fixed.route), stock clocks, 1280 × 720, `NATIVEU_DYNAMIC_RES=0`, `NATIVEU_RES_SCALE=1.0` and the same EU shader pack. Start from the same Blue District save copy each time. The route marks Blue and Red script loads and captures five views. Keep audio, GamePad display, shader pack, save state and graphics settings identical across the pair.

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

Three new runs covered the same Blue District, Red District and fountain windows at 1280 × 720, with dynamic resolution disabled, `NATIVEU_SERVICE_FLIP=1`, the same save contents, and stock clocks of 1,020 MHz CPU, 307.2 MHz GPU and 1,331.2 MHz memory. The older baseline was followed by the combined backend and a repeat of the older build. A separate run toggled rectangle handling on the combined backend. The older control also carried a path trace. The shared build SHA-256 was `17ad98d2afca3230d793afaef7e82db367e5b6aaa0d4fdaef065ffcb1f924283`.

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

The combined backend gives no measured FPS gain over the controls. Its rectangle handler restores about one skipped draw per frame and passed both coverage checks in the last run. This was tested with `NATIVEU_RECT=2` for limited diagnostic output. It remains optional for Color Splash. All 134 hardware shader requests came from cache in both combined runs. The backend also classifies empty PM4 register writes as no-ops rather than reporting them as unhandled packets.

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

## January 2, 2027 • best-0101 handheld clock comparison

The merged EU lab ran at fixed 1280 × 720 on Switch 1. The NRO SHA-256 was `fb8114cf0d0ac9d3653d93da7a02b5965c9b34e3a1407b1b9c0568052ce8d1f9`. The recompiler’s new floating-point and epilogue output changed the hashes of three generated units. The loader, asset and audio hook functions still matched the earlier EU version. NativeU accepts both reviewed generator outputs and still rejects unknown inputs. The cross-build used the title metadata generated on the Mac before configuring in the isolated devkitA64 VM.

The exact NRO passed the [fixed route](../tests/fountain_fixed.route) in muted Ryujinx first. It recorded 2,368 presentations and five full-size captures. All 145 requested shaders came from cache and both coverage checks passed. The emulator used `NATIVEU_NO_PCV=1`. Remove that key on hardware.

Each wireless run used the same private Blue District checkpoint and 1,836-entry camera pack, with the GamePad feed, audio processing, depth compression and fixed scale enabled. No optional shader-specialisation table was installed. Use `NATIVEU_TV=0`, `NATIVEU_SERVICE_FLIP=1`, `NATIVEU_RECT=2`, `NATIVEU_GPU_CENSUS=30`, `NATIVEU_GPU_DETAIL=1`, `NATIVEU_STATS=150` and `NATIVEU_PORT_SWAPS=1030`. Change only `NATIVEU_GPU_MHZ` between conditions. CPU and memory stayed at 1,020 and 1,331.2 MHz. Each exit restored the GPU to 307.2 MHz and the launcher’s original test slot was verified after each run.

### Frame rate by run order

| Receipt | GPU MHz | Clock samples | Presents | Blue FPS | Entry FPS | Walking FPS | Fountain FPS |
|---|---:|---:|---:|---:|---:|---:|---:|
| `fc8cf1e2` | 307.2 | 10 | 2,433 | 30.00 | 24.43 | 23.50 | 23.25 |
| `7b308815` | 384 | 10 | 2,435 | 29.99 | 24.51 | 23.58 | 23.42 |
| `46fecfd0` | 384 | 10 | 2,436 | 29.94 | 24.62 | 23.66 | 23.59 |
| `9e51240f` | 307.2 | 10 | 2,435 | 29.95 | 24.43 | 23.27 | 23.27 |

### Fountain timing in the same order

Each row covers 276 consecutive presentation intervals at port +625 through +900. GPU figures are medians of periodic samples. The last three columns are means for the 150-frame window between swaps 2101 and 2251. Thread, wait and GPU activity overlap.

| GPU MHz | Median ms | p95 ms | Worst ms | GPU busy ms | Five-target pass ms | Main CPU ms | Render CPU ms | DrawDone wait ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 307.2 | 42.94 | 45.65 | 46.55 | 37.06 | 19.27 | 20.90 | 22.84 | 20.20 |
| 384 | 42.58 | 45.39 | 46.41 | 30.77 | 15.72 | 21.23 | 22.51 | 19.48 |
| 384 | 42.21 | 45.27 | 46.00 | 30.78 | 15.73 | 21.09 | 22.28 | 19.52 |
| 307.2 | 42.89 | 45.76 | 46.76 | 37.01 | 19.21 | 20.86 | 22.90 | 19.51 |

### Interpretation and scope

Both orders produced the same result. GPU busy time at the fountain fell by about 6.3 ms at 384 MHz. The five-target pass fell from about 19.2 to 15.7 ms. Presentation remained near 42–43 ms and 23–24 FPS. GPU frequency alone did not reach 30 FPS. In these windows the renderer used about 22–23 ms of CPU per frame, the main thread used about 21 ms and its two DrawDone waits totalled about 19.5–20.2 ms. These are overlapping measurements. They identify graphics submission and CPU/GPU synchronisation as remaining work.

The [follow-up clock ladder and copy-worker comparison](CPU-SUBMISSION.md#stock-clock-and-minimum-clock-verification) verifies actual clocks after disabling the external override. The local candidate measured 25.69 FPS at stock clocks and approximately 30 FPS with 1,581 MHz CPU / 384 MHz GPU. These are separate candidate results, not replacements for the four-run baseline above.

All four hardware receipts completed cleanly, with five captures each, zero logged queue faults or occlusion timeouts, no unimplemented imports, zero live shader compilations and passing render coverage. The same 134 shaders were requested on each physical route. The captured views showed the expected scene and no obvious new defect. Small pixel differences were present across repeat runs. Still images cannot rule out intermittent flashes.

This route starts from an existing field save. The new companion-panel controls, a full opening movie, docked input, world-map performance and a complete game playthrough were not retested in this comparison. Earlier results for those paths remain separate. The installed HOME player and its save were not replaced. Private game data, saves, shader packs, tokens and device addresses are excluded from Git.

The merged source includes the contributor's default fused-single and epilogue changes. Thirty-one host recompiler tests passed, including 16.8 million floating-point slot comparisons. NativeU also passed its nine targeted Wii runtime checks, eight applicable FIFO checks, 39 app-builder checks, 21 Switch source checks, five settings checks, GamePad and touch checks, 7,505 movie-slot checks, and the vertex reservation and pacing regressions. The FIFO recording test was skipped because no private recording was supplied. These checks do not establish compatibility for every title in the merged branch.

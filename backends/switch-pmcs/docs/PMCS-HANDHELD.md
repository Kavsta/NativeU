# Color Splash EU on Switch 1

This source review follows the independent SwitchWakerHD / scbl-nx branch at
`df201c01e87e22d2756cd57dc0d0482aa97fe9c5`. The scope is the EU opening movie and the
first Port Prisma route in handheld mode. Full story, docked output, save progression
and other regions have not been qualified. See [provenance and licensing](../NOTICE.md).

**Keep the sharpened dynamic profile for normal handheld testing.** Fixed 720p held
30 FPS during the measured minute of movement. The dialogue and incoming camera
shot still exceed the 33.33 ms budget. Both profiles are opt-in test configurations.

## Build and isolate the test

1. Follow [the Switch build guide](BUILDING-switch-pmcs.md) with the EU dump
   `WUP-P-CNFP` and a separate build directory. The PMCS target needs
   `-DPMCS_CODECS=<target-prefix>` with Switch FFmpeg headers under `include/`
   and static avcodec, swresample, avutil and dav1d under `lib/`, plus target zlib.
   No libraries, generated units or game files are included.
2. For the measured fast paths run these scripts once on fresh, private generated
   units before compiling. They edit only the named unit and reject different hashes.
   If a unit differs, keep the original path and review the ABI before using a hook.

   ```sh
   python3 tools/swhdbase/pmcs_lz_hooks.py build/gen/code_028.c
   python3 tools/swhdbase/pmcs_movie_hooks.py build/gen/code_009.c
   ```

3. Choose a [profile](../tools/swhdbase/pmcs-handheld/), copy it to a separate
   `env.txt` and supply your own `YEXP_GAME_DIR`, empty private `YEXP_SAVE_DIR`,
   `YEXP_DKSH_PACK` and `YEXP_ROUTE` pointing to the provided `route.txt`.
   These examples automate input, capture frames and exit after the measurement.
   Keep them separate from normal play and from any existing save or shader cache.
   For emulator checks use `YEXP_NO_PCV=1` and verify that a real 3D scene follows the movie.

## What changed

- H.264 decoding, callback buffer ownership, DSP audio and backpressure handling
  support the full opening movie. `YEXP_AX_ELASTIC` adjusts feedback under severe
  overfill. `YEXP_MOVIE_QOS` and `YEXP_MOVIE_ASSETS` address contention while the
  film plays. The latter uses the existing guest asset worker and yields ownership
  to the guest when requested.
- `YEXP_PMCS_LZ` accelerates recognised LZ11 members, with the original guest loop
  available on rejection. `YEXP_EXP_INDEX` accelerates aligned heap searches while
  retaining the allocator's address order.
- `YEXP_SINGLE_CHANNEL_REPLICATE` addresses the water colour error.
  `handheld.env.example` sets the phase filter at detail 90. The heavy samples
  rendered at 960 × 540 and output at 1280 × 720.
- `native720.env.example` locks the scale to 1.0 and bypasses reconstruction.
  `YEXP_Z24` uses the native depth/stencil layout for guest D24S8.
  `YEXP_FEEDBACK_REUSE` reuses a compatible same-frame snapshot only when the
  source and destination versions, dimensions, format and bindings permit it.
  `YEXP_GPU_DETAIL` labels groups of draws. The first shader in a label does
  not account for every draw in that group.

## Private shader conversion

Use [the host tools](../tools/swhdbase/pmcs-handheld/) with trusted local inputs.
`mac_to_dksh.py` reads NativeU WSSC source records and uses the Switch compiler.
Metal binaries cannot serve as DKSH. `first_visit_pack.py` also resolves the NativeU
EU recipe list against the extracted game. The checked set covers 1,337 recipes,
337 vertex IDs and 245 pixel IDs. A recipe count differs from a compiled variant count.

```sh
T=tools/swhdbase/pmcs-handheld
python3 "$T/first_visit_pack.py" --nativeu "$NATIVEU_ROOT" --game "$EU_ROOT" \
  --src "$WSSC_DIR" --profile "$WSM1" --compiler "$DKSH_CACHE" --nro "$NRO" \
  --out "$NEW_PRIVATE_DIR"
```

Use a matching host `dksh_cache`, the target NRO and strict multiply mode `off`.
The host extractor requires clang++ with C++20, zlib and NativeU's runtime sources,
shader-list tools and EU .nwsg/.nwpl files. Keep the base pack intact.

The measured P profile also needs an **independent lighting pack**. For the
matching 1,836-record corpus, use the original WGS1 from the backend's
`dksh_cache translate` step, with the same compiler and settings. The generic
converter discards its intermediate WGS1. Retain the matching private translation
separately if reproducing P.

```sh
python3 "$T/port_lighting.py" --compiler "$DKSH_CACHE" --wgs "$WGS1" \
  --pack "$NEW_PRIVATE_DIR/shadercache_dksh.bin" --out "$NEW_PRIVATE_PACK"
```

The tool verifies three source digests, checks 32 predicate combinations per
program, reconstructs the branch scopes, reuses the cubemap direction and simplifies
finite depth comparisons. It checks the unmodified compiler records against the
reference and preserves bindings, keys and the pack trailer. Only the three
validated records may change. All other 1,833 records stay identical. Do not use
Python's optimised mode or relax the checks for another corpus. Keep this pack
separate because it intentionally shares the baseline lookup keys.

## Physical results

Switch 1 handheld at 1020 MHz CPU, 307.2 MHz GPU and 1331.2 MHz memory. The route
includes the opening movie with sound. FPS uses presentation timestamp differences
from `pmcs-frames.csv` aligned to the movie drain marker. Dialogue starts at +1640
for 620 intervals and movement at +4090 for 1,800 intervals. Screenshots fall outside
these windows. One full pass per configuration, with a short diagnostic repeat of P.

| Configuration | Arrival FPS | Dialogue FPS | Movement FPS | Dialogue p95 | Movement p95 |
|---|---:|---:|---:|---:|---:|
| M dynamic, phase 90 | 29.86 | 29.92 | 30.00 | 35.04 ms | 33.44 ms |
| M fixed 720p | 22.18 | 21.99 | 22.75 | 50.18 ms | 45.75 ms |
| N fixed, depth and feedback | 23.21 | 23.02 | 23.89 | 48.43 ms | 43.59 ms |
| O fixed, N plus branch lowering | 27.96 | 27.49 | 28.83 | 41.24 ms | 36.22 ms |
| P fixed, N plus all three lighting transforms | 29.21 | 28.53 | 30.00 | 40.45 ms | 33.45 ms |

The M dynamic timing came from the earlier M executable. The profile file alone
does not certify those timings on another build. N, O and P share the same NRO.
The native runtime alone measured 23.89 FPS during movement. P's slowest rolling
30-interval movement block reached 29.97 FPS.

From the earlier I baseline to M dynamic the worst movie presentation gap fell
from 127.95 to 40.37 ms. The corresponding 265-draw interval after movie drain
fell from 301.37 to 41.27 ms. The maximum across the first 220 post-drain intervals
was still 60.71 ms. Both M runs decoded 2,500 pictures without reported decoder
errors. Presentation counts alone cannot establish that each picture was unique.

## Outstanding issues and checks

| Window relative to the draw-count jump | P | Q diagnostic repeat |
|---|---:|---:|
| Incoming shot, −35 to −1 | 40.58 ms | 40.62 ms |
| Camera change, 0 to +13 | 38.08 ms | 37.99 ms |
| Settled, +70 to +239 | 34.67 ms | 34.73 ms |
| Entire dialogue window | 35.05 ms | 35.10 ms |

Q sampled GPU groups every 30 frames instead of 120. Its incoming shot was
24.62 FPS. At −20 the GPU was busy for 41.03 ms with 0.02 ms of idle gaps.
The main lighting group used 18.50 ms, a separate five-target group 4.75 ms
and a depth-effects group 2.27 ms. The introduction overlay coincides with the
slowdown. The data do not establish that it is safe to skip work underneath it.
Keep full depth, shadows and GamePad output when checking any future change.

Ryujinx can stall on a black three-draw screen after decoding all 2,500 pictures.
Require visible 3D and normal return in addition to the decoder count. A subsequent
seven-shader trial stopped before 3D and is excluded. Its cause is unresolved.

Run `python3 -B -m unittest test_mac_to_dksh` from the handheld tools folder.
Host C++ checks cover DSP, movie callbacks, texture components, depth and feedback,
worker ownership and LZ11. Use C++20 with assertions enabled and include the
runtime deko and title_pmcs headers. The component and LZ checks also use NativeU
runtime headers, the latter with its lz.cpp. The movie check needs host FFmpeg.
Keep all generated data, binaries, logs and captures private.

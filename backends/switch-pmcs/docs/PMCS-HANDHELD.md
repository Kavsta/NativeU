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
   python3 tools/swhdbase/pmcs_movie_drain.py build/gen/code_036.c
   ```

3. Choose a [profile](../../switch-swhd/tools/swhdbase/pmcs-handheld/), copy it to a separate
   `env.txt` and supply your own `NATIVEU_GAME_DIR`, empty private `NATIVEU_SAVE_DIR`,
   `NATIVEU_DKSH_PACK` and `NATIVEU_ROUTE` pointing to the provided `route.txt`.
   These examples automate input, capture frames and exit after the measurement.
   Keep them separate from normal play and from any existing save or shader cache.
   For emulator checks use `NATIVEU_NO_PCV=1` and verify that a real 3D scene follows the movie.

## What changed

- H.264 decoding, callback buffer ownership, DSP audio and backpressure handling
  support the full opening movie. `NATIVEU_AX_ELASTIC` adjusts feedback under severe
  overfill. `NATIVEU_MOVIE_QOS` and `NATIVEU_MOVIE_ASSETS` address contention while the
  film plays. The latter uses the existing guest asset worker and yields ownership
  to the guest when requested.
- `NATIVEU_LZ` accelerates recognised LZ11 members, with the original guest loop
  available on rejection. `NATIVEU_EXP_INDEX` accelerates aligned heap searches while
  retaining the allocator's address order.
- `NATIVEU_SINGLE_CHANNEL_REPLICATE` addresses the water colour error.
  `handheld.env.example` sets the phase filter at detail 90. The heavy samples
  rendered at 960 × 540 and output at 1280 × 720.
- `native720.env.example` locks the scale to 1.0 and bypasses reconstruction.
  `NATIVEU_DK_UF_CACHE=1` keeps the existing uniform cache and allocates a fresh
  slice when a shader’s values change. This keeps earlier draws’ values intact.
  Existing native 720p installations can add this line to their own `env.txt`
  and restart. Check for `ufBlock mode 1` in the log. The shader pack and
  executable can stay in place. The dynamic preset is unchanged.
  `NATIVEU_Z24` uses the native depth/stencil layout for guest D24S8.
  `NATIVEU_FEEDBACK_REUSE` reuses a compatible same-frame snapshot only when the
  source and destination versions, dimensions, format and bindings permit it.
  `NATIVEU_GPU_DETAIL` labels groups of draws. The first shader in a label does
  not account for every draw in that group.

## Private shader conversion

Use [the host tools](../../switch-swhd/tools/swhdbase/pmcs-handheld/) with trusted local inputs.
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

### Optional lighting and camera packs

For the earlier three-program lighting comparison, add `--variant lighting` to
the first-visit command. For the latest seven-program camera test use
`--variant camera` instead. Each command expects a new private directory.
Point `NATIVEU_DKSH_PACK` at the resulting `lighting.bin` or `camera.bin`. Keep
`shadercache_dksh.bin` alongside it as the unmodified control. All three
packs share lookup keys. Keep each test's writable cache separate.

The tool consumes translated sources in a temporary directory. It verifies source
digests, recompiles the originals and checks their records against the baseline.
It preserves the original binding layout and package trailer. The camera variant
checks the branch structure of four world programs and three additional pixel
programs, then rewrites the shadow filter and selected material calculations.
The test corpus included 32,930 predicate combinations. A CPU comparison of
350,000 shadow cases matched sample positions, selection and results bit for bit.

Both variants require the matching 1,836-record EU corpus. The camera tool also
requires the exact tested output hash. A different set of recorded states,
compiler, program order or build stamp can trigger a rejection. In that case,
omit the variant and use the baseline. Keep Python assertions enabled.

If a matching WGS1 translation is already available, the standalone alternative is

```sh
python3 "$T/port_lighting.py" --profile camera --compiler "$DKSH_CACHE" --wgs "$WGS1" \
  --pack "$NEW_PRIVATE_DIR/shadercache_dksh.bin" --out "$NEW_PRIVATE_PACK"
```

## Check dialogue and character rendering

Use the native profile above for this check. Keep the same private EU pack,
movie, input and resolution when comparing uniform modes. On a separate test
route add one `shot port+N` per line for N = 835–837, 1421–1423, 1425–1427,
2180, 2240 and 2360. Keep the existing +2300 shot. Match each saved image to
its presentation in `pmcs-frames.csv` and the movie drain marker in the log.
For this run, each image arrived one presentation after the requested swap.
Exclude the additional capture run from timing comparisons.

- Check that the scenery behind the paper panel stays steady when Peach appears
  and as the text progresses. A replay with the seven-program test pack and
  draw tracing showed seven bright images in 28 with in-place updates. The same
  post-processing draw sequence with mode 1 showed none. On a longer replay,
  two single-frame flashes in 225 consecutive triplets fell to zero.
- In the fixed camera after the cut, inspect Mario's cap, face and overalls for
  vertical white streaks. At +2301 the affected hardware image had only one
  red pixel and 2,310 near-white pixels inside x = 572–614 and y = 351–450.
  The first mode 1 hardware check had 932 red and 383 near-white pixels.
  The count uses R > 150, G < 100, B < 110 and all channels > 225 respectively.
  Use this only on the matching pose. A clean mode 2 control also exists, so
  the cause of the intermittent character defect remains unconfirmed.

## Physical results

Switch 1 handheld at 1020 MHz CPU, 307.2 MHz GPU and 1331.2 MHz memory. The route
includes the opening movie with sound. FPS uses presentation timestamp differences
from `pmcs-frames.csv` aligned to the movie drain marker. Dialogue starts at +1640
for 620 intervals and movement at +4090 for 1,800 intervals. Screenshots fall outside
these windows. One full pass per configuration, with a short diagnostic repeat of P.
The timing table predates the native preset's change to uniform mode 1.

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

### Camera pack and uniform fix

The camera pack raised the average from 24.62 to 28.19 FPS in the 35 intervals
before the camera change on the short comparison route. Reversing the run order
gave 24.63 and 28.23 FPS. An earlier full route with this pack reached 29.84 FPS
during dialogue and 30.00 FPS during movement.

With the new uniform setting, the matched short route averaged 29.82 FPS in
dialogue, 28.21 FPS before the cut and 27.92 FPS over the next 14 intervals.
The worst dialogue frame took 43.14 ms. This run omitted the extra diagnostic
captures and ended before the movement test. The short route used 2,410
post-movie swaps and sampled GPU groups every 30 frames.

Both new hardware runs showed normal character colours, including the same
pose where white streaks previously appeared. The diagnostic triplets showed
no whole-scene flash. Each run decoded 2,500 movie frames with no reported
errors. The movie progress counter paused once per run for 167 and 133 ms,
respectively, even though presentation continued at 30 FPS on average.

## Outstanding issues and checks

The following measurements use the earlier three-program lighting pack.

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

An earlier run stalled on a black three-draw screen after decoding all 2,500
pictures. The final audio flush could reuse an occupied PCM slot. The guarded
movie-drain hook now waits on the guest's normal path. Require visible 3D and
normal return in addition to the decoder count.

Run `python3 -B -m unittest test_mac_to_dksh test_profiles` from the handheld tools folder.
Host C++ checks cover DSP, movie callbacks, texture components, depth and feedback,
worker ownership and LZ11. Use C++20 with assertions enabled and include the
runtime deko and hle headers. The component and LZ checks also use NativeU
runtime headers, the latter with its lz.cpp. The movie check needs host FFmpeg.
Keep all generated data, binaries, logs and captures private.

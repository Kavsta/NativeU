# Mario Party 10 compatibility profile

The dual builder selects this profile for the US executable in
[the title config](../../configs/mario-party-10-us.toml). Use the
[build guide](../../docs/dual-native-build.md#mario-party-10-usa) with the complete
merged game directory. SPIRV-Cross and SDL3 are required for the Mac runner.

## Scope

The source is derived from the local `codex/mario-party-10-bringup` development
checkout at `8c01b08` including its in-progress changes. That checkout and its
objects are unnecessary for a fresh build. The profile contains no game data.

The development runtime changed CPU state, scheduler behavior, block chaining,
RPL loading, controller emulation and Metal rendering together. The compiler
and the runner must agree on the block ABI. With `NWIIU_MP10_COMPAT=ON`,
CMake uses a profile file when present and the common source otherwise.
The builder uses separate output directories for the full and partial paths.
The generic runtime also handles offline Friends initialization and finalization.
It does not implement online Friends services.

Changes to common headers or shared sources should be tested against both builds.
Port changes out of this directory as their dependencies and tests are reconciled.
The MP10 profile uses its own virtual Wii Remote keyboard and mouse bindings.
It does not inherit every feature of the shared renderer.

## Testing

Run the following from the repository root on a Mac with the build prerequisites.

```sh
cmake -S . -B build/test-mp10 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$(brew --prefix)" -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" \
  -DNWIIU_MP10_COMPAT=ON -DNWIIU_ENABLE_METAL=ON
cmake --build build/test-mp10 -j4
ctest --test-dir build/test-mp10 --output-on-failure
```

For a controlled local test, set `NWIIU_USER_DIR` to a new directory and
`SDL_AUDIO_DRIVER=dummy` before invoking the packaged launcher. The optional
`NWIIU_REMOTE_REPLAY` text file supplies decimal triples of first swap, duration
in swaps and WPAD button mask. For instance, `522 10 2` holds Right for ten
swaps and `602 10 2048` holds A. The replay replaces live remote input until
the app exits. Use a separate timeout or instruction budget when automating.
Normal launches use live input and have no scripted buttons or forced mute.

## Native blocks for dynamically loaded modules

A full US build looks for `bd001.rpl` beside the RPX. When its SHA-256
matches [bd001.hot](bd001.hot), the builder compiles 576 profiled
Mushroom Park blocks with the same PowerPC emitter as the main program.
Both use the [shared Wii U paired-load selection](../../nWiiURecomp/include/nwiiu/recomp/paired_codegen.h).
Run `ctest --test-dir <build> -R '^ppc_pairs_test$'` after building the test
in either configuration to compare load results and guest faults.
When `tenst.rpx`, `boot.rpl` and `menu.rpl` are also available, it runs
the runtime linker in the observed load order and generates another
[651 blocks](bd001.linked.hot) using the predicted linked addresses.
This gives 1,227 independently callable entries for the verified board module.
If the layout differs in play, the usual byte checks reject mismatches.
A missing dependency leaves the original 576 blocks available.
The profile contains a module digest followed by pairs of hexadecimal
byte offsets from the start of the executable section and decimal
instruction counts. It contains no instruction bytes. Keep generated
sources, object files and the resulting game app local.

The ranges come from local Mushroom Park traces. The base list stops before
relocated words. The generator can join consecutive profiled ranges within
64 instructions, stopping at branches and retaining every original start.
A jump into the middle still enters at the corresponding registered PC.
For the verified module 196 starting addresses execute longer sequences.
The [range planner](../../tools/rpl_profile.py) finds gaps from local step
counts. The [general tool notes](../../docs/dual-native-build.md#profiling-wii-u-modules)
describe its inputs. A profile is a performance hint. The loader checks the module
name, digest, read-only text, post-link bytes, branch overrides, import
slots and host patches. A mismatch leaves the affected code interpreted.
The dispatcher checks the remaining quantum and the compiled entry
checks the live bytes before running. A late patch retires that entry.
Unprofiled modules continue through the regular loader.

Set `NWIIU_MP10_RPL=0` at launch to compare the interpreter in the same
binary. Direct CMake users can pass `-DNWIIU_MP10_CODE_DIR=/path/to/code`
with the full generated game target. In that build, `rpl_blocks_test`
also runs every compiled block against the interpreter at a different
base address with two deterministic sequences of 32 and 256 inputs.
Both compare registers, memory, fault details, PC history and budgets.
Generated module code keeps paired multiplication separate so a later
operation cannot change which NaN sign reaches a guest store.
Without local title data, the test still checks synthetic
blocks, late patches, imports and partial instruction budgets.

## Frame pacing

The interactive player limits the TV and GamePad together to 60 swaps per
second. It waits only for the remaining time in each 16.67 ms frame. A
slow frame resets the deadline, so slow scenes can run below 60 FPS.
The limit also applies during replays. With `NWIIU_SWAP_TIMINGS=1`,
`MP10-PACE` gives the swap, work time and actual time spent waiting
for the limiter in nanoseconds. `MP10-EVENT` reports the next swap and elapsed time
when draining window events takes at least 2 ms.

## Guest dispatch and display copies

The standalone US runner uses [2,709 sampled RPX offsets](nWiiURecomp/src/mp10_dispatch.inc)
to enter existing compiled functions directly. The generator checks the
profile digest and only selects entries present in this translation. Offsets
are relative to the first translated block. The executor retains the original
instruction budget checks. When chaining is disabled or a patch overlaps,
the entry returns to the original shard dispatcher. The external module
still performs its original live word checks.

The renderer reuses staging buffers for vertex streams, textures and
uniforms. It reads unaligned big-endian uniform words from validated guest
memory and retains scalar reads for noncontiguous memory. Metal submits
batches of up to 96 operations by default. Set `NWIIU_BATCH_FLUSH=24`
to compare the previous batch size.

The index cache verifies every guest byte before reusing a decoded vector.
A guest write creates a new vector. The renderer retains the old one for
the lifetime of its GPU buffer. Expanded primitives and other temporary
indices still require a full byte comparison on a cache hit.

The guest scan copy groups four contiguous pixels at a time for unscaled
widths and handles the remaining pixels individually. It writes directly
into validated, separate guest arena buffers. Aliased buffers use staging.
On Apple silicon the asynchronous display path can apply the same 8-bit
sRGB table while copying a mapped GPU image into staging, preserving alpha.
At 262,144 pixels or more, the fast path divides guest copies and display
color conversion into four independent bands on macOS. Each guest copy
finishes before publishing the write. The renderer finishes color conversion
before releasing the mapped readback. These changes leave guest clock rates,
draw calls and resolution unchanged.

## Metal shader warmup

On the first visit to a scene, the renderer records the generated vertex and
fragment shader source locally. On subsequent launches one background thread
prepares those stages while the game starts. A draw uses a prepared stage
only when its compiled program, shader type, sampler count and depth variant
match. A missing stage compiles on demand. A new pipeline can still cause a
pause, particularly on first visits or after a driver update.

The background queue keeps known cutout variants close to their original
shader. The MP10 hints pair journal headers (flags, length and CRC32) with
an alpha comparison. A missing source or a different translated layout
falls back to normal discovery. These hints schedule work only. The actual
draw still requires a complete SPIR-V and stage configuration match.
Only the variants requested by the game are recorded in the journal.

With `NWIIU_SWAP_TIMINGS=1`, `MP10-CUTOUT` reports additional queued stages,
`MP10-LIVE` measures foreground SPIR-V to Metal conversion and shader creation,
and `MP10-PIPELINE` reports graphics pipeline creation taking at least 2 ms.
An empty application journal does not clear macOS driver caches.

The default journal is
`~/Library/Caches/WiiURecompMac/mp10-metal-v1/stages.bin`.
With `NWIIU_USER_DIR` set, the journal is under
`$NWIIU_USER_DIR/mp10-metal-v1/` instead. Keep this machine-generated data
local. The journal holds up to 512 records or 16 MiB. If another process
has locked it, the renderer continues with an in-memory cache. To reset a
damaged cache, close the app and move just the journal aside. No save data
is stored in it.

For comparisons use a separate empty user directory per run. Copy only
`mp10-metal-v1` into the warm test directory. Use the same input replay,
window state and machine load, and retain the original timing logs.
`MP10-WARM` reports the stages built by the background thread.
`MP10-STAGES` at clean shutdown counts memory hits and newly compiled stages.
These counts exclude the creation of pipelines from already compiled stages.

## Rendering checks

The Mushroom Park welcome dialogue is a useful check for the shader
translator. Look for a blue-and-white cap, dark eyes and brown shoes on
the lower-left announcer. The player Toad on the right has red spots.
Latte texture samples apply the texture component map first, then the
instruction’s channel selectors. A masked register channel retains its
previous value. The test `latte_sample_test` covers this ordering.

Check that the grass, flowers and tree canopies show the scenery through
their transparent edges. The fragment shader applies the GX2 alpha test
to color output zero before writing color or depth. The comparison mode
selects a shader variant. Its reference value can change between draws
without compiling another shader. For older journals, the player can prepare 15 known Mushroom Park variants
from the already recorded fragment sources. An empty journal still needs
a first visit to discover the shaders.

The profile uses the sRGB flag on supported color textures (RGBA8, BC1 and
BC3), then applies the requested transfer function when the TV or GamePad
scan buffer differs from the source. TV screenshots ignore the guest alpha
channel, as the actual display does. Intermediate render targets retain alpha.

The TV-only presenter skips the hidden GamePad readback. Both guest scan
buffers still receive every copy. The Metal presenter stages the converted
image for captures and writes it to an SDL streaming texture. Other renderer
profiles can use the same upload path. A visible GamePad or a GamePad dump
continues to request a readback.

For cached, indexed triangle lists, the renderer checks the span of records
between the smallest and largest indices on every draw. It includes the
base vertex and allows for fetches crossing the last record. Other draw
types, instance inputs and unusual offsets keep full comparisons. A change
inside the checked span refreshes the entire buffer. The cache checks a
different span again before using it, including within the same swap.

Metal can keep several immutable vertex streams in one GPU buffer. Each
draw binds the buffer and byte offset for its own stream. In a merged pass
the renderer compares these bindings and sampler pairs with the previous
draw and sends the changed range. A pipeline change, a new pass or a
resource eviction forces fresh bindings. Uniforms still update every draw.

The guest can return control to SDL several times in a frame. If the event
queue is empty and the previous poll began less than 2 ms ago, the renderer
can skip a redundant native poll. The first poll after a swap and queued
events bypass this check. This does not bound time spent inside AppKit.
With swap timings enabled, `MP10-EVENT` records the upcoming swap, elapsed
nanoseconds, event count and first and last SDL event types for polls of
at least 2 ms. A count of zero means the poll returned no events.

The renderer captures the GX2 pixel sampler when it is bound. It uses the
requested U/V wrap modes and minification and magnification filters on each
color texture. Border sampling uses clamp-to-edge, and mirror-once uses
mirrored repeat. The current texture path exposes a single mip level.
Linear R8 text masks are checked against their guest bytes on first use each
frame. This prevents stale letters when a menu reuses its font storage.

The CPU dispatcher caches resolved imports and an interval containing no
imports for one execution slice. Adding bindings while loading a module
invalidates the lookup cache. Diagnostic tracing and instruction budgets
still apply.

On macOS the interactive player holds a user-initiated activity until it
closes, including when another app has focus. The activity permits idle
system sleep. The OS still controls scheduling under load.

The following environment overrides are useful for local comparisons.

| Setting | Effect |
|---|---|
| `NWIIU_MP10_HEAP_DELTA=0` | Rebuild all guest heap links after each change for comparison. |
| `NWIIU_MP10_BINDINGS=0` | Disable the per-run import binding cache across scheduler slices. |
| `NWIIU_MP10_INDICES=0` | Bypass the index cache during draw submission. |
| `NWIIU_MP10_TEXTURE_FAST=0` | Use the reference texture decode path. |
| `NWIIU_MP10_ACTIVITY=0` | Disable the macOS activity request for a background comparison. |
| `NWIIU_MP10_PREWARM=0` | Disable shader journal reads and writes and background preparation. |
| `NWIIU_GPU_MERGE_PASSES=0` | End the Metal render pass after each draw. |
| `NWIIU_TEX_SRGB=0` and `NWIIU_SCAN_SRGB=0` | Disable both color conversions for comparison with the older output. |
| `NWIIU_CORE_BUDGET=0` | Disable the profile default that carries the remaining cooperative turn budget per guest core. |
| `NWIIU_GUEST_CLOCK=1` | Fast compatibility builds tie guest time to the monotonic display clock from the first swap in cooperative mode. Set to `0` for the instruction clock. |
| `NWIIU_PACE_VSYNC_SLEEP=1` | The fast compatibility launcher enables a cooperative wait before single-interval flips. Other runnable threads can progress while the presenter waits. This leaves the 60 Hz wall-clock cap in place. Disabled with host threads or async rendering. Set both this and `NWIIU_GUEST_CLOCK` to `0` to compare the legacy loading path. |
| `NWIIU_FLIP_BACKOFF=0` | Disable bounded idle waits during a pending clocked flip. The scheduler checks for 32 short voluntary yields, unsampled ready peers, callbacks, alarms and sleeping threads before waiting up to 400 microseconds. |
| `NWIIU_FS_READ_BULK=1` | Fast builds copy file reads in validated chunks of up to 1 MiB. Set to `0` for byte copies. |
| `NWIIU_MEMCPY_FAST=1` | Fast builds use bulk block moves, fills and zeroing on supported guest memory. Set to `0` for comparison. Traced and unsupported memory retains individual access checks. |
| `NWIIU_NATIVE_REGIONS=1` | Opt in during generation to combine repeated floating-point memory checks. Use `0` at launch for a same-binary comparison. See [runtime settings](../../docs/env.md). |
| `NWIIU_PREPARED_SUBMIT=1` | Opt into the Metal submission thread. Use `serial` to wait after each draw or `0` for the default synchronous path. `NWIIU_ASYNC_RENDER=1` takes precedence. |
| `NWIIU_PREPARED_UPLOADS=1` | Enabled by the experimental `--wiiu-fast` launcher. Queue owned static texture uploads with prepared draw submission. Requires `NWIIU_PREPARED_SUBMIT=1`. See [performance notes](../../docs/wiiu-performance.md#ordered-uploads-with-prepared-draw-submission). |
| `NWIIU_MP10_DIRECT=0` | Keep the original RPX shard dispatcher for all blocks. |
| `NWIIU_MP10_SCAN_BANDS=0` | Use one CPU thread for guest copies and display color conversion. |
| `NWIIU_MP10_SCAN_FAST=0` | Compare the original staged guest copy and scalar display conversion. |
| `NWIIU_GPU_REUSE_BINDINGS=0` | Rebind all vertex, index and sampler slots for each draw. |
| `NWIIU_RESIDENT_SLAB=0` | Use dedicated Metal buffers for resident vertex streams. |
| `NWIIU_EVENT_COALESCE=0` | Poll SDL after every CPU budget. |
| `NWIIU_SCAN_STREAMING=0` | Use static SDL textures and the original TV upload. |
| `NWIIU_SCAN_SKIP_DRC=0` | Read back the hidden GamePad image as well as the TV. |
| `NWIIU_VTX_INTERN=0` | Keep separate allocations for byte-identical decoded streams. |
| `NWIIU_SCAN_LAYOUT=0` | Use the scalar guest scan copy. |
| `NWIIU_SCHED_INDEX=verify` | Cross-check ready and sleeping threads and scan for missed waiters. |
| `NWIIU_SWAP_TIMINGS=1` | Log swap number, timestamp, draw count, keyboard focus and RPL registrations. On macOS, `MP10-THREAD` gives cumulative calling-thread CPU time in ns. |

For performance tests, subtract adjacent timestamps and draw counts. Match
the camera and draw sequence before comparing runs. A swap measures the
application's frame interval, which includes CPU work and any blocking waits.
It does not measure GPU execution time in isolation.

To include the offscreen Metal test, run
`NWIIU_GPU_RENDER_TEST=1 ctest --test-dir build/test-mp10 --output-on-failure`.
It checks buffer replacement and eviction against uncached rendering, then
verifies address modes on a shared image, linear and sRGB texture sampling, scan output conversion, warm
relaunch and recovery from a truncated stage journal.

The optional submission thread exchanges prepared vertex streams and uniforms
with the producer. It owns command encoding and submission. Flush and readback
order work with the producer, and DrawDone also waits for GPU completion.
These switches do not change the frame cap. A 60 FPS target allows about
16.67 ms per frame.

Regenerate the runner to pick up direct block registration. Keep the original
shard fallback available for patches. For a fixed replay with swap timing
enabled, run `python3 tools/swap_profile.py latest.log --window scene=101-175`
from the repository root, replacing the example range with the matched swaps.

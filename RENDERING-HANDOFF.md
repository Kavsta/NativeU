# Rendering investigation handoff

Updated 2026-11-28. This note records the current general-runtime follow-up and
the earlier Color Splash movie and rendering findings.

## General-runtime follow-up port (2026-11-28)

- Compared the local Color Splash branch with this checkout's baseline
  `f202a32`, then ported three reusable runtime changes: swap-paced guest clock
  reads and sleeping, block-copy expansion for repeated memory fills, and a
  capacity-indexed display-list replay allocator with opt-in arena statistics.
  The commit inventory and Color Splash measurements are in
  [`COLOR-SPLASH-FOLLOWUP-INDEX.md`](COLOR-SPLASH-FOLLOWUP-INDEX.md).
- The full Release build completed successfully with
  `cmake --build build -j8`. This compiled the runtime and the project targets;
  it is compile evidence only. Tests were not run, and neither game was
  launched, so gameplay correctness and FPS impact are unverified.
- CMake initially found an x86_64 OpenSSL library from `/usr/local` on this
  Apple Silicon host. Reconfiguring with Homebrew's ARM OpenSSL path fixed the
  local build; no project source change was needed for that setup issue.
- The prior `fork` remote URL for `Kavsta/NewURecompSplash` no longer resolves.
  The user's connected account lists the private general-tool repository as
  `Kavsta/WiiURecompMac`; this work is kept on the separate
  `codex/runtime-followup-2026-11-28` branch so the existing `main` stays
  unchanged.
- The branch is published at `23dc948`, and the local worktree is clean.
  GitHub reports no common commit ancestor between this workline and the
  repository's current `main`, so it cannot create a normal compare or pull
  request for this branch. Keep it separate until the histories are reconciled;
  do not merge it into `main` as-is.

## Movie playback investigation (2026-11-27)

### What the logs show

- The friend's baseline is local commit `f202a32`. Its handoff describes a
  coherent title screen, but says the movie shader still falls back to the
  software renderer with an `unbound GX2 uniform block` error. That note does
  not establish that this exact baseline was verified through the movie or
  gameplay. The earlier report of a semi-smooth movie came from a different
  build/run, so this was not a controlled before-and-after comparison.
- A controlled run of the local follow-up commit `a33bece` produced 2,500
  1280x720 decoded movie frames through timestamp 83.416 seconds. H264 setup,
  execution, and end calls succeeded, and the log reported no missing HLE
  imports. Output was around 30 frames per second, but frame timestamps were
  not in display order: 833 of 2,499 adjacent timestamps moved backwards. The
  first observed reversal was from 1367 ms to 1334 ms at frame 39. This can
  make motion look jerky even when the decoder is producing frames steadily.
- Apple documents that VideoToolbox decompression output callbacks may arrive
  in an order different from display order. That makes missing presentation
  timestamp reordering a strong lead for the choppy movie image, but the logs
  alone do not prove it is the only cause. The next video check should record
  decode order, presentation timestamps, and the order in which frames are
  submitted to the renderer, then verify a timestamp-ordered queue.
- The sampled AX audio-mix trace contained 1,103 mix windows, 291 with active
  voices, no clipped samples in that raw mix, and a peak of 20,379/32,767. This
  rules out clipping at that sampled mix stage for that run; it does not rule
  out clipping or timing errors later in resampling, device output, or movie
  audio synchronization. Audio quality was therefore not confirmed fixed.
- The pending callback queue peaked at 5,458 in one run and 6,868 in another.
  Repeated producers included the app-frame callback and TV/DRC final-mix
  callbacks. This is evidence of callback backlog, but does not by itself
  identify which callback or scheduling behavior causes the audible errors.

### First-button audio improvement in the local build

- The user reported that audio on the first button press sounded much better
  in the local build before the source was reverted. The direct audio-timing
  change in local commit `a33bece` was in
  `CafeRuntime::service_audio_frame()`: it changed the phase advance from a
  fixed 800 samples per rendered frame to `800 * clamp(swap_interval, 1, 4)`.
  Color Splash uses swap interval 2, so the runtime advances 1,600 samples per
  30 Hz frame. This was intended to keep AX callbacks aligned with the audio
  sample rate while the game renders at 30 Hz. It is the strongest code-level
  explanation for the reported improvement, though there was no isolated
  audio A/B test to prove it caused the change by itself.
- Restoring the source to friend baseline `f202a32` removed this cadence
  adjustment; the checked-out source is back to the fixed `audio_sample_phase_
  += 800` behavior. The improved first-button sound should therefore be
  treated as a result from the earlier local build, not the restored source.
- The same local build did not produce a comparable improvement in the movie
  scene. In the latest retained candidate run, all 2,500 decoded frames
  arrived, but 833 of 2,499 adjacent timestamps still moved backwards. The
  callback queue peaked at 7,164 pending callbacks. The user reported that the
  movie still looked and sounded much the same; decoder throughput alone did
  not make playback smooth.
- The plaza transition remained blocked. The prior controlled attempt to enter
  it completed `H264DECEnd` and `H264DECClose`, then guest-faulted with
  `invalid mutex` in `OSLockMutex` at PC `0xC0004708`, LR `0x024353B4`, address
  0, width 44. The user also reported that the latest play-test appeared to
  crash as the scene ended while trying to enter Plaza. Its saved log instead
  ends at the instruction budget at PC `0x025E2104` after decoder shutdown; it
  does not record the mutex fault, and the app process was still present when
  checked. No run confirmed playable plaza gameplay. Keep the earlier mutex
  fault separate from the later budget stop and the user's visual report.

### Audio scheduling and the guest mutex fault

- An earlier controlled log completed `H264DECEnd` and `H264DECClose`, then
  stopped on `invalid mutex` in `OSLockMutex`: PC `0xC0004708`, LR
  `0x024353B4`, address 0, width 44. This places that failure after movie
  decoding had completed in that run; it is a separate issue from a frame
  timestamp arriving out of order.
- Cemu's AX implementation keeps nested `AXUserBegin`/`AXUserEnd` protection
  per guest thread and temporarily raises that thread's instruction quantum by
  10,000. Its source comments specifically warn that Color Splash can block if
  it is rescheduled while inside that protected section. The local HLE path
  uses one shared `audio_protect_depth_` and does not apply that quantum boost.
  This difference is a concrete lead for callback scheduling and the mutex
  failure, but it has not yet been proven as the sole cause.
- The attempted scripted post-movie A press was not a valid gameplay test:
  one run delivered A before `H264DECEnd`; other bounded runs reached their
  artificial instruction limit without proving a successful transition. Do
  not describe gameplay as verified.

### Why the build appears to have gone backwards

The previous semi-smooth movie and the later local run were not the same
revision under a controlled comparison. The local commit `a33bece` added
changes across 17 files, including H264 callback/timestamp handling, callback
arguments, audio phase handling, filesystem behavior, and diagnostics. The
available logs show movie frames were decoded, but also show timestamp
reversals, callback backlog, and the separate post-movie mutex fault. They do
not establish which individual change caused the perceived regression, or
whether the apparent difference came from build, configuration, or run-to-run
conditions.

The source checkout has since been restored to `f202a32`; no build was run
after that restoration. Any existing executable may still contain the earlier
locally built code and should not be treated as a build of the restored source.
No files have been uploaded or published.

### Source references

- Cemu AX protection and scheduling behavior:
  [`ax_voice.cpp`](https://github.com/cemu-project/Cemu/blob/2f49c079da1d50b85cea0ed99aedda58846b3523/src/Cafe/OS/libs/snd_core/ax_voice.cpp)
- VideoToolbox callback ordering:
  [Apple VideoToolbox decompression output callback](https://developer.apple.com/documentation/videotoolbox/vtdecompressionoutputcallback?changes=_4)
- Relevant local logs, when still present:
  `/private/tmp/colorsplash-stop-context-fullrun.log`,
  `/private/tmp/colorsplash-postmovie-a.log`, and
  `/private/tmp/colorsplash-gameplay-fallback-controlled.log`.

## Earlier title-renderer diagnosis (2026-11-24)

The game reaches its title screen and renders coherent title art. After input,
the movie/transition rendering path still falls back to the software renderer
with an `unbound GX2 uniform block` error. That earlier diagnostic run ended
at its configured 10-billion-instruction budget without a guest memory fault.
The observed draw range is around draw 53,501.

## Evidence collected

- Pixel shader `0x6001EA20` is a 232-byte synthetic object generated for a raw
  PM4 shader display list. Its mode field is zero, its uniform-block count is
  zero, and its uniform-block metadata pointer is null. The actual shader
  program is carried separately in the display-list context registers.
- The shader translation reaches pixel uniform bank 0, vector 0 (`b[0].x`).
  The current renderer indexes `pixel_uniform_blocks` directly by that bank,
  but the diagnostic has no valid slot-0 binding at the failing draw.
- `GX2SetPixelUniformBlock` traces show regular writes to slots 7, 8, and 9,
  but none to slot 0 in the captured run.
- `GX2SetShaderModeEx` records the guest setting mode 1, followed by the
  synthesized fake shader object's mode 0 when the PM4 shader list rebinds it.
  This may be wrong state for the raw-PM4 path; verify how mode is meant to
  persist before changing it.
- `apply_patched_shader_list` in `nWiiURuntime/src/gx2_runtime.cpp` parses
  type-3 `IT_SET_CONTEXT_REG` packets to reconstruct shader objects. It does
  not currently decode type-3 `IT_SET_RESOURCE` packets or carry their
  resource descriptors into GX2 state.
- Cemu's official implementation of `GX2SetPixelUniformBlock` emits an
  `IT_SET_RESOURCE` packet at `registerBase + index * 7`, with the physical
  address, size-minus-one, and resource flags. This makes PM4 resource-state
  loss a strong lead, not yet a proven root cause: the captured trace has not
  established whether the failing list actually contains the needed slot-0
  descriptor.

## Next diagnostic, before a fix

1. Add a narrow PM4 trace for `IT_SET_RESOURCE` in patched display lists.
   Decode the register base and each 7-register resource descriptor using
   Cemu's register definitions; print only pixel uniform-block registers and
   their address/size words.
2. Determine whether the target list contains a descriptor for slot 0 and
   whether its address maps to the expected guest memory. Compare it with
   neighboring slot 7/8/9 descriptors and the `GX2SetPixelUniformBlock` HLE
   calls.
3. Trace the active uniform mode at the exact draw, not only at shader-bind
   calls. Establish whether the synthetic object's mode 0 is incorrectly
   overwriting a guest-set mode 1.
4. Only after those checks, implement the smallest state update needed for the
   demonstrated descriptor/mode mismatch; rebuild and do one targeted log
   run. Screenshots are not the priority for this diagnostic.

## Relevant source and docs

- Cemu GX2 implementation: [`GX2_shader_legacy.cpp`](https://github.com/cemu-project/Cemu/blob/main/src/Cafe/OS/libs/gx2/GX2_shader_legacy.cpp), especially `_GX2SubmitUniformBlock` and `GX2SetPixelUniformBlock`.
- The same source shows shader program state is submitted as PM4 context-register packets, separate from uniform resources.
- Local parser and synthetic shader construction: `nWiiURuntime/src/gx2_runtime.cpp`, `apply_patched_shader_list`.
- Uniform-bank decode and GLSL constant access: `nWiiURuntime/src/latte_shader.cpp`.
- Renderer uniform block lookup and fallback detail: `nWiiURuntime/include/runtime/wwhd_renderer.h`.
- Diagnostic log: `/tmp/colorsplash-uniform-block-diagnostic.log`.
- Captured synthetic shader object: `/tmp/colorsplash-uniform-shaders/ps_object_6001EA20.bin`.

## Important caveats

Do not conclude yet that the guest block was corrupted or that increasing
memory fixes this rendering issue. The log points to missing GPU resource
state or incorrect mode propagation. Also do not assume that every PM4 shader
display list owns its uniform bindings; GX2 HLE API calls and display-list
state may both contribute. Preserve the existing broad diagnostics and limit
the next game run to the first failing draw window.

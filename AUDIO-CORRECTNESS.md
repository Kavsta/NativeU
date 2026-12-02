# Shared runtime audio correctness

Local work for Kavsta/WiiURecompMac, 2026-12-02. Branch
`codex/general-audio-correctness`, based on `4381dc6`. No remote synchronization
or publication was performed. See this branch's Git log for commit identity.
The working tree is
`/Users/kavi/WiiURecompMac-audio-correctness`; the original checkout/main stays
unchanged. This document describes runtime correctness, not a measured FPS gain.

## Runtime changes

- A queued loop allocation no longer replaces the current sample buffer before
  playback reaches its end. Current, loop and end sample addresses are kept
  independently; Ex getters/setters translate relative to their supplied base,
  and ordinary offsets use the public reference base. Changing the reference
  base updates guest-visible mirrors while preserving playback addresses.
- PCM16 offsets count samples, PCM8 offsets count bytes, and ADPCM offsets count
  nibbles. Switching buffers preserves the established ADPCM history behavior.
- Voice device mixing retains all main/Aux A/B/C sends and per-sample gain
  deltas, separately for TV and both DRC instances. Auxiliary returns apply their
  registered gains before final mixing.
- Each queued quantum owns an ordered begin/mix, auxiliary callback and final
  callback sequence. Guest auxiliary callbacks receive channel pointers in r3,
  user data in r4 and a `{u32 channels, u32 samples}` pointer in r5. Preparation
  waits for its execution boundary so later queued frames do not overwrite
  buffers still being processed. Capture observes writes from final callbacks.
- Audio generation changes reject work queued before AX reset/quit. Callback
  validity checks skip removed or replaced registrations, while returning to
  the borrowed guest thread with its registers restored.
- AXInit defaults to the 32 kHz renderer. AXInitWithParams selects 96 or 144
  samples per 3 ms for 32/48 kHz; upsampling occurs before or after the final
  callback according to the device's configured stage. Host stereo stays 48 kHz.

The known host-clock experiment, live comparison/profiling controls, bulk-buffer
experiment, PCM dump code and mute UI were not ported. Existing audio supply
cadence and ring capacity are retained. Existing MIX/AXFX helper stubs are not
complete effect implementations; guest-provided auxiliary callbacks can now
process their buffers. DRC data is processed but host output still captures TV
stereo, matching the existing host-output contract.

## Synthetic coverage

`cafe_runtime_test` covers PCM16/PCM8/ADPCM streaming through forward and backward
allocations, a handoff within a frame, independent end/reference addresses,
ordinary and Ex offsets, guest-visible mirrors, actual loop counts and stopping
at the non-looping end. It also retains the original PCM16 and final-capture
checks. Samples and guest instruction fixtures are generated in memory.

`machine_test` adds 24 auxiliary pipeline scenarios: bus A/B/C, main plus Aux,
return gain zero/half/full, per-sample fading with saturated gains, TV left/right and a non-host surround channel,
DRC0/DRC1 isolation, positive/negative clipping, callback ordering and arguments,
32/48 kHz and default AXInit renderer, upsample stages, missing final callback,
reset/quit and stale auxiliary/final registrations. It checks frame boundaries,
voice consumption, output capture and borrowed-register restoration, through
both snd_core and sndcore2 imports.

Before the port, the stream regression failed on the supplied current-offset
base. After the streaming fix alone it passed. The auxiliary test then failed
because final mixing ran without an auxiliary callback. Both pass after the
corresponding runtime fixes. These are actual before/after failures, not merely
tests added after an implementation.

## Local runner and CI

```sh
# Release, without SDL discovery or any generated game project:
tools/test-audio.sh

# Independent Debug build:
CMAKE_BUILD_TYPE=Debug tools/test-audio.sh build/audio-debug
```

The script builds the existing CafeRuntime and Machine tests and runs CTest's
`audio` label, failing if no tests match. It disables Studio/network configure
and SDL discovery, opens no UI, and does not require a game dump, save, key,
audio device, GPU window, Cemu checkout or generated binaries.

`.github/workflows/audio.yml` prepares the same headless check on macOS in Debug
and Release. It uses read-only repository permissions and no persisted checkout
credentials, does not initialize submodules, and has a bounded timeout. Workflow
YAML, matrix and script syntax are checked locally. The GitHub-hosted workflow
has not been run or published; dependency installation and the first hosted
runner result still require validation after authorized publication.

## Validation and limits

Final local checks pass:

- Release audio runner: 2/2 CTests, including 24 routing scenarios and the
  three-format streaming regression with non-looping termination.
- Debug audio runner: 2/2 CTests.
- AddressSanitizer + UndefinedBehaviorSanitizer Debug audio build: 2/2 CTests,
  with UBSan configured to halt on the first error; no diagnostic reported.
- Complete nongame toolchain build succeeds. Broader suite: **92/92 selected
  CTests pass**. The real-GPU MetalFX test and game-content corpus gate were
  deliberately excluded. This does not represent real-game compatibility.
- Workflow YAML/matrix/environment types, Bash syntax and `git diff --check`
  pass. The hosted Actions job itself is still unexecuted.

No app, generated runner, game build or gameplay test was launched in this task. Cross-game playback, subjective quality, hardware audio
output and gameplay performance still need separate acceptance testing. No
claim of stable 30 FPS or whole-game compatibility follows from unit tests.

The active Color Splash safety checkout, all its dirty files and the preserved
Music Stream Fix executable were read only. The selected runtime/test source
hashes, preserved executable hash and initial Git status match the saved starting manifest at completion. The original
general-tool main checkout remains clean. Evidence/builds remain outside
Git at `/private/tmp/nwiiu-general-audio-20261202/`, with a persistent local copy
under `~/Library/Application Support/nWiiURecomp/playtests/general-audio-2026-12-02/`.

Runtime-dependent generated runners must be rebuilt before using the changed
class layouts. This work does not replace any existing app or game binary. The
Color Splash FPS checkpoint and its repaired app remain available separately.

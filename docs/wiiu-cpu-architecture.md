# Wii U native execution experiments

Edge training, memory regions and paired transfers are opt-in. Ordinary builds retain the existing dispatch, memory helpers, cooperative scheduler and filesystem completion semantics.

The shared PowerPC helpers now select one integer comparison result (less, greater or equal) and copy the XER summary-overflow bit into the selected condition field. Floating-point unordered comparisons keep their original handling. Recompile generated code to pick up this change. The [Splatoon trial](splatoon-firing.md#moving-fire-and-guest-cpu-time) measured a smaller integer loop and mixed in-game results.
No game-specific PC, title, save, trace or profiling data ships with the tool.

## How execution works

The loader discovers blocks and imports. The recompiler emits C++ entry
points in shards. Clang builds those for the host architecture. Direct
chaining can bypass the dispatch histogram, so profiles taken solely at the
executor underestimate internal edges. The collector records transitions
inside selected generated bodies, including branch direction and chain exits.
The original entries stay callable by the executor and by other blocks.

A trained entry attempts up to three adjacent steps in execution order, capped
at 16 guest instructions and 10 distinct live-in or dirty register fields.
These limits control code growth. The emitter models integer inputs, writes,
CR fields, XER summary overflow input and conditional CTR updates. It copies
only the required inputs to local state. Clang decides which values stay in
registers. On a side exit the emitter restores dirty state, the precise PC and
the instruction count of the executed prefix. Whole-path budget and patch
checks precede execution. On failure it runs the original body. No guest
memory access, import, indirect call, link update, floating-point operation,
relocation or known hook is fused. Existing scheduling and slow paths remain
available. This is static RPX training only. Dynamic RPLs are excluded.

## Paired-single memory transfers

Set `NWIIU_PAIR_SPANS=1` during code generation to experiment with a fast path for blocks containing at least four eligible two-lane transfers. The generator skips existing fused regions, updating forms, single-element instructions, nonzero quantisation register indices and loads already handled by the dense-load path. Changing this setting changes build and training identities.

For each selected load or store the generated helper checks the live quantisation mode and requests one permitted, resident, same-page eight-byte span. It transfers both lanes in guest byte order. A failed probe or changed mode falls back to the original instructions, including their access and fault checks. No pointers persist between instructions. Set `NWIIU_PAIR_SPANS=0` when running a build generated with the option to compare the scalar fallback without recompiling. The runtime switch alone cannot enable it in ordinary builds.

## Local training workflow

Use the shared fast Wii U ABI and a representative route. Start with a normal
build and keep it for rollback. Use a separate output app for each phase.
The first training build creates an independent CMake cache and may require
a full compile. Keep free space for both caches. Collection and profile use
share the training cache. The generator can still regenerate the entire
source tree. Identical generated files get their old modification times back
after a byte comparison by SHA-256. Ninja can then reuse their objects if the
toolchain, flags and header dependencies also match.

1. Select a small set of hot static block entry PCs from local execution
   samples and the generated registry. Write exactly one unique eight-digit
   hexadecimal PC per line in `scope.txt`. Use the effective updated RPX.
2. Build a collector with the same config, update and function selection as
   the baseline. Run its launcher with an absolute path to a **new** capture
   and a private user directory. An existing output is never overwritten.
3. Close normally and check stderr. Use the JSON metadata path printed by
   the builder. Examine the summary and exclude instrumented runs from FPS
   comparisons. An interrupted or lossy file is unsuitable for training.
4. Reuse the same selection and build options with the raw capture. Launch
   the new app without the collector variable. Compare against the normal
   app on an identical route and a separate holdout.

```sh
python3 tools/native_build.py "$GAME" --wiiu-fast --app "$WORK/Collect.app" --edge-sources "$WORK/scope.txt"
# Run the executable named by CFBundleExecutable inside Collect.app/Contents/MacOS.
# Set NWIIU_NATIVE_EDGES="$WORK/route.edges" and NWIIU_USER_DIR to a private directory for this process.
python3 tools/native_edges.py "$METADATA" "$WORK/route.edges" --report "$WORK/report.json" > "$WORK/plan.txt"
python3 tools/native_build.py "$GAME" --wiiu-fast --app "$WORK/Trial.app" --edge-sources "$WORK/scope.txt" --edge-profile "$WORK/route.edges"
```

The builder validates module and executable SHA-256, applicable metadata,
title identity, profile config, function selection, scope, generator binary,
ABI, platform and codegen options. Keep raw profiles private. Collection uses
up to 16 thread tables of 16,384 slots each and eight probes per entry. Exit
writes are deferred. Forced renderer exit can see slightly different final
instants across entries. The planner checks the footer and rejects drops,
invalid ranges and stale identities. It normally selects at most 512
successful direct edges with at least 100 hits and 90% share. Unsupported
and failed transitions stay in the denominator. Some selected edges remain
unfusible. The lower-level recompiler flags are mutually exclusive
`--edge-sources` and `--hot-successors`. Use the builder for identity validation.
Keep compiler PGO, ThinLTO and the separate MP10 ABI out of this workflow.

## Other independent switches

* `NWIIU_INTEGER_REGIONS=1` at generation time enables short straight-line
  integer transfer groups using up to two stable bases. Each complete span
  must pass the existing memory and permission checks before **any** transfer.
  Access order is preserved for aliases. Page edges, traced memory, active
  reservations and host workers fall back. Set the variable to 0 at runtime
  for scalar fallback in an instrumented build. Omit it at generation to
  remove these paths entirely.
* `NWIIU_SNAP_UNIQUE_TEXTURES=1` limits duplicate texture and sampler copies
  within one narrowed draw plan when the shared descriptor cache is off.
  A hash collision may add work. Exact kind, address and length must match to
  remove a copy. No pointer or descriptor survives into the next plan.
* The experimental `NWIIU_HOST_THREADS` scheduler now excludes in-flight
  contexts from selection, checks due alarms when enabled and can wake a
  sleeper to receive queued callbacks. Guest core affinity still applies.
  Leave this mode off for ordinary use. It needs broader concurrency testing.
* On macOS `NWIIU_FS_READ_AHEAD=1` requests up to 256 KiB of kernel read-ahead
  after large complete sequential reads of loose, read-only content. WUA,
  decoded aliases, saves, short reads and positional calls retain the old
  path. This is a speculative cache hint. The normal VFS supplies all guest
  bytes and the FS async wrappers still post immediate completions.

## Measuring time across the runtime

The [frame timing guide](wiiu-frame-timing.md) covers guest execution, render ticket retirement, asynchronous Metal completion and drawable presentation. It includes reversible trials for packet decoding, snapshot plans and texture signature checks. Measure those separately from compiler changes.

## Validation and rollback

Use the CTest targets for edge profiles, trace, integer regions, chain and
patch guards, host scheduler, alarms, render thread, bulk reads and FS HLE.
Check CPU context, memory and exception parity before measuring speed.
Measure warmed AB and BA pairs with identical inputs and work counts. Separate
guest work from GPU time, queue stalls and pacing. A faster route with
different work is inconclusive. To roll back, use the retained ordinary
build and omit the experimental flags. A fresh untrained build does not
consume a previous capture automatically.

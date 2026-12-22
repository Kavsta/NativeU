# Comparing guest execution and display work

These standalone C++20 helpers isolate reusable parts of the Switch 1 experiments. They are opt-in building blocks for the [synthetic probe](../probe/README.md) or a separate host harness. The packaged Mac runtime and default game generator are unchanged.

## Run the host checks

From this directory, run the following commands with assertions enabled.

```sh
c++ -std=c++20 -Wall -Wextra -Werror -O2 -pthread test.cpp -o /tmp/nativeu-replay-test
/tmp/nativeu-replay-test
```

For a second pass, use Clang with `-O1 -fsanitize=address,undefined -fno-sanitize-recover=all`. The fixture covers 10,000 signed and unsigned comparisons and register round trips, including unaligned buffers, short spans, wraparound, deferred references, stale snapshot invalidation and exceptions. It uses synthetic data and a worker thread in place of a GPU. It cannot certify a target GPU fence or cache policy.

## Reuse in another title

* [PowerPC operations](powerpc.hpp) consume a CPU state with 32-bit pc, ctr, xer and gpr, plus eight CR fields. Decode only the supported no-link BO forms. Pass the current LR on a return. Keep the original instruction budget, fault PC, patches and scheduler exits. Before grouping a register transfer, check the entire live range using the [span planner contract](../../../docs/checked-span-groups.md). Fall back at the original instruction on any doubt.
* [Memory observation](dependencies.hpp) takes ordered byte ranges from two logical roles. Use one instance per trace, serialize calls and reset at the same boundary in both builds. Each line counts once per conflicting access type per call. Masks track any earlier access in the window. Overwrites can overstate dependencies and omitted helpers can hide them. Never use this observer as a concurrency permission check.
* [Surface ownership](surfaces.hpp) gives the producer two reusable pages. Fill every word, submit the GPU copy, then call submit with the deferred flag. Release all mutable spans on submission. Check the pending page after its fence and before the next submission, then call verified. For a synchronous submission finish and compare before submit(false). Call complete at shutdown. The caller must serialize state changes. Use while_in_flight only after flushing commands and only for independent CPU inputs. It attempts the finish callback even if CPU work fails. A failed fence invalidates the run.
* [Immutable snapshots](snapshot_cache.hpp) keeps a bounded, two-way cache of byte copies keyed by source address and extent. The caller provides the mapping/watch check, content comparison and copy operation. The copy callback must be synchronous and must not retain a mutable alias to its destination. A changed entry is retired and causes a miss; collisions, limits and failed checks also use the caller's fallback. Entries are shared as const bytes. Serialize access and synchronize mapping changes with the complete check/copy call. Never treat a cache hit as a memory permission check.

## Paired timing analysis

[`tools/paired_runs.py`](../../../tools/paired_runs.py) extracts matched deltas from a CSV with `pair,condition,sample,value` columns. It rejects duplicate or incomplete samples and nonfinite values, then reports each pair's mean and median candidate-minus-control delta and a pair-level win/tie/loss count. It averages pair means equally. The tool reports arithmetic summaries only; it does not estimate significance or make a performance claim.

For example, with a CSV named `paired.csv` containing the required columns:

```sh
python3 tools/paired_runs.py paired.csv --control baseline --candidate change
```

Run its synthetic tests with:

```sh
python3 -m unittest tools/test_paired_runs.py
```

The pair and sample keys are supplied by the caller. Use the same sample boundaries for both conditions and define pairs before inspecting the result. If the order matters, make each order a separate pair and report both.

## Source audit

The exact source scope and exclusions are recorded in the [Switch replay provenance review](../../../docs/switch-replay-provenance.md). The runtime stays opt-in: the new cache is not wired into the default generated code, and neither it nor the timing tool claims a speedup.

## Handheld findings through Stage 64

A private EU replay restored the same scene for each of 14 trials in mirrored order. All 1,134 scenes, 1,292,214 probes and 28 endpoint pages passed, with 1,106 deferred checks and no fence-only drains. Timings below measure the submission interval excluding requested holds. They do not establish live gameplay speed. The public helpers have different interfaces from the private build and were checked separately on the host.

| Matched F run | Mean ms | p95 ms | Maximum ms | Intervals meeting 33.33 ms |
|---|---:|---:|---:|---:|
| Early | 59.316 | 66.625 | 128.272 | 1 of 80 |
| Late | 59.426 | 66.526 | 127.660 | 1 of 80 |

The F mean went from 59.58 ms at Stage 62 to 59.03 ms at Stage 63 and 59.37 ms at Stage 64. The last change saved 8.56 and 8.11 ms at the mirror check, once per pass. The first post-restore interval and the return to dialogue remained expensive. Final flush times varied. Keep the full-window comparison alongside individual spikes.

| Boundary | Early ms | Late ms |
|---|---:|---:|
| First interval | 128.272 | 127.660 |
| Return to dialogue | 91.985 | 91.827 |
| Mirror proof | 75.508 | 75.327 |
| Final display | 101.611 | 106.378 |

Event work averaged 30.80 ms and main work about 19.17 ms. Perfect overlap of those two roles alone would still leave the early mean around 40.25 ms. An expanded host trace observed cross-role memory conflicts throughout the replay. Keep guest writes ordered and audit aliases, synchronization and omitted paths before moving work onto another thread.

Earlier graphics discrepancies at a mirror check and a restore were retained as regression cases. Later checks passed. An incomplete loop experiment was stopped before paired confirmation and is excluded from these results. No game inputs, generated functions, saves, private logs, SDK files or game binaries are needed to use this directory.

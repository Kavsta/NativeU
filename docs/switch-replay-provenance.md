# Switch replay source provenance review

## Scope

This review covers the portable Switch replay helpers and the source added in this change. It is based on the local Stage 62–64 reports and source trees. It does not include generated guest code, workload inputs, physical captures or result files.

## Exact source allowlist in this change

| File | Role | Provenance and evidence |
|---|---|---|
| `backends/switch/replay/snapshot_cache.hpp` | Bounded immutable byte-range snapshot cache | Adapted from the staged immutable range-cache pattern. Fixed guest watch types and capacities were removed; mapping validation, content comparison and copying are caller-supplied. Synthetic host tests cover hit, stale invalidation, capacity, incomplete copy and immutable retained references. |
| `backends/switch/replay/test.cpp` | Synthetic fixtures for replay helpers | Adds synthetic cache cases alongside existing CPU, dependency, surface and fence fixtures. No target or captured data is used. |
| `tools/paired_runs.py` | Generic paired measurement summarizer | Reimplements the matched sample and contrast calculation used by local `arch65/matched.py` and `arch66/matched.py`, with caller-supplied keys and values. It consumes no local reports or logs. |
| `tools/test_paired_runs.py` | Synthetic analysis tests | Tests matching, equal pair weighting, duplicate and incomplete rows, and nonfinite input. |
| `backends/switch/replay/README.md`, `README.md`, this file | Usage and scope documentation | Describes interfaces, checks and exclusions without private observations. |

The exact diff is the allowlist for this change. The helpers are not connected to the default runtime or generator. Stage 64's tested two-page reuse and exception-safe in-flight rule are already represented by the existing generic `surfaces.hpp`; no stage-indexed surface source was added.

## Audited exclusions

| Local area | Disposition |
|---|---|
| Late generated-code transforms and analyses | Excluded where they rewrite generated guest bodies, require local symbol/label maps, parse custom raw traces, or refer to private result trees. The paired measurement calculation was independently expressed with a generic CSV interface and synthetic tests. |
| Outlined scalar fallback and bounded-region experiments | Excluded as runtime source. They depend on local CPU, memory, patch and dispatch types. The generic checked-span planner already documents safe guards and scalar fallback, but does not import this fixed implementation. |
| Ledger and dispatch experiments | Excluded. Their counters and guard paths are coupled to generated sources and profiling formats. |
| PC-forwarding candidate | Excluded. The Stage 64 report rejects it for deployment after paired checks; no performance claim or code is carried over. |
| Trial-specific page pool and fixture | Excluded verbatim because they encode one private frame sequence, dimensions and lifecycle. Their audited generic ownership rule is already expressed by `surfaces.hpp` and tested independently. |
| Staged immutable range cache | Not copied verbatim. The generic snapshot idea was adapted into `SnapshotCache`; guest-specific watch types, address limits, byte thresholds and fixed table size were removed in favor of callback checks and constructor limits. |
| Packet capture and reuse routines | Excluded. They depend on local command schemas, captured values, guest memory and renderer state. The added cache only supplies a generic immutable byte snapshot primitive. |
| Generated probes, graphics queues, renderer and target fixtures | Excluded. They contain generated bodies and target-specific allocation, queue, formats, dimensions and capture checks. The existing `surfaces.hpp` keeps only the generic ordered two-page ownership contract. |
| Other generated or staged trees | Excluded. These contain generated guest/runtime bodies, title-bound probes, assets, guest addresses, capture metadata or custom artifacts. No implementation files from those trees are copied into this change except the abstract snapshot-cache pattern, which has been rewritten behind generic callbacks and synthetic inputs. |
| Raw logs, timing tables, binaries, images, archives, SDK files, profiles and title configuration | Excluded. |

## Distribution status

The NativeU checkout has no project-root license. This review records source lineage and test coverage; it does not assign a license or claim that the additions are explicitly redistributable. A repository maintainer still needs to confirm authorship and applicable terms before merging or publishing a source-bearing change.

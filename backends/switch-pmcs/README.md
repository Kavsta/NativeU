# Color Splash EU on Switch 1

[Build instructions](docs/BUILDING-switch-pmcs.md) · [Hardware measurements](docs/PMCS-HANDHELD.md#physical-results) · [Profiles and route](tools/swhdbase/pmcs-handheld/) · [Credits](NOTICE.md)

This independent backend runs the opening film with audio and reaches Port Prisma on a physical Switch 1. The original [shared NativeU runtime](../../platform/switch/) remains available. Each backend has its own recompiler output, configuration and shader format.

**Use the sharpened dynamic profile for the most consistent handheld experience.** Fixed 720p is useful for image comparisons and GPU profiling. Both are experimental. The scripted route covers the opening and early movement. Later areas, docked play and long-term save progression remain unverified.

| Stock handheld profile | Arrival | Dialogue | Movement |
|---|---:|---:|---:|
| Sharpened dynamic, 720p output | 29.86 FPS | 29.92 FPS | 30.00 FPS |
| Fixed 720p, runtime changes only | 23.21 FPS | 23.02 FPS | 23.89 FPS |
| Fixed 720p, runtime and lighting pack | 29.21 FPS | 28.53 FPS | 30.00 FPS |

The camera shot immediately before the dialogue change averaged **24.64 FPS**, then 24.62 FPS in a shorter diagnostic repeat. The 30 FPS movement measurement covers 1,800 intervals. The benchmark used handheld clocks with no overclock.

A separate experimental renderer run in Ryujinx showed brief flashes in the world behind the Port Prisma dialogue. The affected frames were outside the physical capture windows. The cause and hardware impact remain open. Experimental shader packs and tracing changes are excluded from this source import.

## Prepare a local source tree

From the NativeU repository root, use Python 3.11 or later and Git. Choose a new directory outside this checkout with an existing parent.

```sh
export NATIVEU_ROOT="$PWD"
export PMCS_SOURCE="$HOME/nativeu-pmcs-source"
python3 backends/switch-pmcs/prepare.py "$PMCS_SOURCE"
```

The script fetches the pinned scbl-nx base and assembles the reviewed tree using [the Switch sources included in NativeU](../switch-swhd/). For offline preparation use `--cache /path/to/local/scbl-nx`. The default title is `pmcs`. Use a fresh destination and `--title yoshi` for Woolly World. It refuses an existing destination. It makes no changes to your console or to the existing NativeU runtime. Build inside the new directory after the script prints the tree ID below.

```text
e861fab5895d75fdb4792baaa23f646a62fc5810
```

The [33 source additions](overlay.txt) are directly readable under `runtime/`, `tools/` and `docs/`. [runtime.patch](runtime.patch) contains the 23 edits to existing code and tests. The setup script also updates the upstream build guide. All 57 paths participate in the tree check. The checkout intentionally shows the changes against the detached scbl-nx base. Keep private build outputs outside version control.

## Review and reproduce

- Follow [the build steps](docs/BUILDING-switch-pmcs.md) for your local EU v0 dump and codec libraries. Run backend tools from the assembled directory.
- See [movie and graphics changes](docs/PMCS-HANDHELD.md#what-changed) for the asset worker, heap, audio feedback, texture handling, depth and feedback-copy paths.
- Follow [private shader conversion](docs/PMCS-HANDHELD.md#private-shader-conversion) to use the EU first-visit records. The fixed 720p lighting result requires the separate pack. Leave the original intact.
- For the [next investigation](docs/PMCS-HANDHELD.md#outstanding-issues-and-checks), isolate the GPU cost of the introduction overlay and the post-movie stall. A successful decoder count alone cannot confirm that play resumed.

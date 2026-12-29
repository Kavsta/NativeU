# Color Splash EU on Switch 1

[Build instructions](docs/BUILDING-switch-pmcs.md) · [Hardware measurements](docs/PMCS-HANDHELD.md#physical-results) · [Profiles and route](../switch-swhd/tools/swhdbase/pmcs-handheld/) · [Credits](NOTICE.md)

This independent backend runs the opening film with audio and reaches Port Prisma on a physical Switch 1. The original [shared NativeU runtime](../../platform/switch/) remains available. Each backend has its own recompiler output, configuration and shader format.

**Use the sharpened dynamic profile for the most consistent handheld experience.** Fixed 720p is useful for image comparisons and GPU profiling. Both are experimental. The scripted route covers the opening and early movement. Later areas, docked play and long-term save progression remain unverified.

| Stock handheld profile | Arrival | Dialogue | Movement |
|---|---:|---:|---:|
| Sharpened dynamic, 720p output | 29.86 FPS | 29.92 FPS | 30.00 FPS |
| Fixed 720p, runtime changes only | 23.21 FPS | 23.02 FPS | 23.89 FPS |
| Fixed 720p, runtime and lighting pack | 29.21 FPS | 28.53 FPS | 30.00 FPS |
| Fixed 720p, camera pack and uniform fix | — | 29.82 FPS | — |

The latest stock handheld test covered the opening and dialogue. The incoming camera shot averaged **28.21 FPS**, up from 24.62 FPS with the earlier lighting pack on the comparison route. The first 14 frames after the cut averaged 27.92 FPS. A previous full route with the camera pack held 30.00 FPS for 1,800 movement intervals. Movement has not been remeasured with the new uniform setting.

The native preset now keeps changed shader values in separate memory. The [dialogue regression check](docs/PMCS-HANDHELD.md#check-dialogue-and-character-rendering) found no more flashes in the sampled frames. Both hardware repeats showed normal character colours. The earlier white streaks were intermittent, so keep checking them. The source tools reproduce the private packs locally from matching inputs.

## Prepare a local source tree

From the NativeU repository root, use Python 3.11 or later and Git. Choose a new directory outside this checkout with an existing parent.

```sh
export NATIVEU_ROOT="$PWD"
export PMCS_SOURCE="$HOME/nativeu-pmcs-source"
python3 backends/switch-pmcs/prepare.py "$PMCS_SOURCE"
```

The script fetches the pinned scbl-nx base and assembles the shared Switch tree from [the Switch sources included in NativeU](../switch-swhd/). Woolly World and Color Splash EU build from the same tree; the title is chosen at configure time (`-DYEXP_TITLE=pmcs`). For offline preparation use `--cache /path/to/local/scbl-nx`. The default title is `pmcs`. Use a fresh destination and `--title yoshi` for Woolly World. It refuses an existing destination. It makes no changes to your console or to the existing NativeU runtime. Build inside the new directory after the script prints the tree ID below.

```text
58a9afe83e7ba9fb3b9762e755900c2edda6e9e2
```

The Color Splash movie, audio and renderer units that this backend first shipped as 36 additions and a 23-file patch are now part of [the shared Switch sources](../switch-swhd/source-paths.txt), behind title hooks so a Woolly World build leaves them out. `tools/test_switch_swhd_sync.py` checks that every one of those paths is still carried. The checkout intentionally shows the changes against the detached scbl-nx base. Keep private build outputs outside version control.

## Review and reproduce

- Follow [the build steps](docs/BUILDING-switch-pmcs.md) for your local EU v0 dump and codec libraries. Run backend tools from the assembled directory.
- See [movie and graphics changes](docs/PMCS-HANDHELD.md#what-changed) for the asset worker, heap, audio feedback, texture handling, depth and feedback-copy paths.
- Follow [private shader conversion](docs/PMCS-HANDHELD.md#private-shader-conversion) to use the EU first-visit records. The fixed 720p lighting result requires the separate pack. Leave the original intact.
- For the [next investigation](docs/PMCS-HANDHELD.md#outstanding-issues-and-checks), isolate the GPU cost of the introduction overlay and check occasional movie progress stalls. A successful decoder count alone cannot confirm that play resumed.

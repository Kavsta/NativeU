# Color Splash EU on Switch 1

[Single-screen player](docs/PLAYER.md) · [Fountain results and lab testing](docs/FOUNTAIN-RETEST.md) · [Build instructions](docs/BUILDING-switch-pmcs.md) · [Hardware measurements](docs/PMCS-HANDHELD.md#physical-results) · [Profiles and route](../switch-swhd/tools/swhdbase/pmcs-handheld/) · [Credits](NOTICE.md)

This independent backend runs the opening film with audio and reaches Port Prisma on a physical Switch 1. The original [shared NativeU runtime](../../platform/switch/) remains available. Each backend has its own recompiler output, configuration and shader format.

**Use the sharpened dynamic profile for the most consistent handheld experience.** Fixed 720p is useful for image comparisons and GPU profiling. Both are experimental. The early movement result covers the opening route. A separate stock handheld test at the Red District fountain averaged **17.50–17.60 FPS** at fixed 720p across three lab configurations. The revised standalone player completed both screen changes and a saved fountain route in Ryujinx. Battle touch input, docked play and long-term save progression remain unverified on hardware.

| Stock handheld profile | Arrival | Dialogue | Movement |
|---|---:|---:|---:|
| Sharpened dynamic, 720p output | 29.86 FPS | 29.92 FPS | 30.00 FPS |
| Fixed 720p, runtime changes only | 23.21 FPS | 23.02 FPS | 23.89 FPS |
| Fixed 720p, runtime and lighting pack | 29.21 FPS | 28.53 FPS | 30.00 FPS |
| Fixed 720p, camera pack and uniform fix | — | 29.82 FPS | — |

The camera and uniform test covered the opening and dialogue. The incoming camera shot averaged **28.21 FPS**, up from 24.62 FPS with the earlier lighting pack on the comparison route. The first 14 frames after the cut averaged 27.92 FPS. A previous full route with the camera pack held 30.00 FPS for 1,800 movement intervals. The original minute of movement has not been repeated with the new uniform setting.

The native preset now keeps changed shader values in separate memory. The [dialogue regression check](docs/PMCS-HANDHELD.md#check-dialogue-and-character-rendering) found no more flashes in the sampled frames. Both hardware repeats showed normal character colours. The earlier white streaks were intermittent, so keep checking them. The source tools reproduce the private packs locally from matching inputs.

## Reproduce the Switch 1 fountain comparison

Add `--fountain` to the lab or player preparation command for the [Ruddy Road and frame pacing fixes](docs/FOUNTAIN-RETEST.md). The fixed 720p lab comparison averaged **23.82 FPS** at the fountain with the pacing change enabled and **17.49 FPS** with it disabled. The updated shared backend averaged **23.15 FPS** at the fountain and **23.62 FPS** with rectangle handling enabled. See the [hardware comparison and test steps](docs/FOUNTAIN-RETEST.md#shared-backend-hardware-comparison).

The [January four-run hardware comparison](docs/FOUNTAIN-RETEST.md#january-2-2027--best-0101-handheld-clock-comparison) held Blue District near 30 FPS. The native 720p fountain measured 23.25–23.27 FPS at 307.2 MHz and 23.42–23.59 FPS at 384 MHz. Both speeds passed shader and render coverage. The fountain still misses the target.

## Prepare a local source tree

From the NativeU repository root, use Python 3.11 or later and Git. Choose a new directory outside this checkout with an existing parent.

```sh
export NATIVEU_ROOT="$PWD"
export PMCS_SOURCE="$HOME/nativeu-pmcs-source"
python3 backends/switch-pmcs/prepare.py "$PMCS_SOURCE"
```

The script fetches the pinned scbl-nx base and assembles the shared Switch tree from [the Switch sources included in NativeU](../switch-swhd/). Woolly World and Color Splash EU build from the same tree; the title is chosen at configure time (`-DYEXP_TITLE=pmcs`). For offline preparation use `--cache /path/to/local/scbl-nx`. The default title is `pmcs`. Use a fresh destination and `--title yoshi` for Woolly World. It refuses an existing destination. It makes no changes to your console or to the existing NativeU runtime. Build inside the new directory after the script prints the tree ID below.

```text
fc6086796ed3da118ad3d8549405707962ee63a1
```

This ID is for the default lab. Choose [`--variant player`](docs/PLAYER.md) for manual play or [`--variant clock-test`](docs/FOUNTAIN.md) to reproduce the timing experiment. Each variant layer (`variants/<name>/`) applies on the verified shared tree and has its own tree check (player `8fb88f0611eb02bf062559515deebb535bab9e70`, clock-test `5bad776614522d6a50e63d13d23fe4cd83f8dbb3`). The player excludes the experimental clock. Woolly World uses the unchanged default path.

**Earlier hardware check (stock 307.2 MHz GPU, automated opening route, A-B-A):** the earlier Color Splash build held 30.0 FPS (median frame 33.31 ms, render thread 13.16 ms, main thread 10.26 ms), the same as both runs of the previous Color Splash tree (30.0 FPS, 33.31–33.34 ms, 13.33–13.37 ms, 10.25–10.27 ms). No shaders compiled during play. The unhandled command-buffer packets that the previous tree logged during the movie and preload are gone. Rectangle handling stays off by default for Color Splash. A separate fountain run confirmed that enabling it handled the skipped rectangle draws.

The Color Splash movie, audio and renderer units that this backend first shipped as 36 additions and a 23-file patch are now part of [the shared Switch sources](../switch-swhd/source-paths.txt), behind title hooks so a Woolly World build leaves them out. `tools/test_switch_swhd_sync.py` checks that every one of those paths is still carried. The checkout intentionally shows the changes against the detached scbl-nx base. Keep private build outputs outside version control.

## Review and reproduce

- Follow [the build steps](docs/BUILDING-switch-pmcs.md) for your local EU v0 dump and codec libraries. Run backend tools from the assembled directory.
- See [movie and graphics changes](docs/PMCS-HANDHELD.md#what-changed) for the asset worker, heap, audio feedback, texture handling, depth and feedback-copy paths.
- Follow [private shader conversion](docs/PMCS-HANDHELD.md#private-shader-conversion) to use the EU first-visit records. The fixed 720p lighting result requires the separate pack. Leave the original intact.
- For the next performance investigation, [separate the two render waits from the recurring sleep](docs/FOUNTAIN.md#what-to-investigate-next) and measure the five-target pass. Keep checking the [opening overlay and movie transition](docs/PMCS-HANDHELD.md#outstanding-issues-and-checks).

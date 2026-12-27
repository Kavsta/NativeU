# NativeU integration review

28 December 2026 · [Contributor PRs](https://github.com/computerguy526/NativeU/pulls) · [Switch setup](../switch.md) · [Wi-Fi tools](nx-wifi-debug-tools.md)

This review covers all 15 open contributor PRs at the time of integration. The receiving branch was `Kavsta/NativeU:main` at `6fc0da59`. PR numbers in this report belong to `computerguy526/NativeU`. They target several different branches in that repository. Their open or closed state is independent of this integration.

## What landed

The six mainline PRs form a stack. #12 supplies the runtime for #13 and #14 as well as the tools and documentation in #15–17. #4 and #8 also have their own merge parents. We carried over the two patches in #5 separately to avoid importing the unrelated draft history under its base. #6 and #7 cover earlier versions of the same work. The four draft heads remain separate.

| PR and reviewed head | Decision | Review notes |
| --- | --- | --- |
| [#3](https://github.com/computerguy526/NativeU/pull/3) `0ba7030` | Draft, held | The author marked this Yoshi bring-up branch as unsuitable for merging. #14 supplies the current profile and lists. |
| [#4](https://github.com/computerguy526/NativeU/pull/4) `65824f5` | Merged | Stick emulation, optional d-pad mapping and independent controller polling. Kept the later press counter and ensured rebinding suppresses pad input. |
| [#5](https://github.com/computerguy526/NativeU/pull/5) `045d45a` | Both changes integrated | The [starter profile](../bringup.md) is an explicit template. The save tool rejects unknown courses and out-of-bounds IDs before modifying a buffer. A starter frame cap needs revision-specific validation. |
| [#6](https://github.com/computerguy526/NativeU/pull/6) `f74d087` | Superseded by #12 | The later backend covers content packs, workers, memory budgeting, audio, presentation pacing and bind reuse. Retained the later latch ordering, pressure checks and per-title isolation. |
| [#7](https://github.com/computerguy526/NativeU/pull/7) `4ce93ec` | Superseded by #12–13 | The current path handles per-title SD folders, WUA input, worker hooks and movie handling. Movie skipping changes the workload and cannot validate playback. |
| [#8](https://github.com/computerguy526/NativeU/pull/8) `295095f` | Merged | Wii and Wii U window and bundle titles use game metadata. Preserved shell quoting, Dock icons, existing title overrides and diagnostic save-state text. |
| [#9](https://github.com/computerguy526/NativeU/pull/9) `a3065c4` | Draft, held | Older Stage 66 picks overlap work on the receiving branch. Kept current log paths, title IDs, movie support and shader conversion checks. |
| [#10](https://github.com/computerguy526/NativeU/pull/10) `feffdd0` | Draft, held | The consolidated backend supports hot section ordering. An order file needs a matching export and hardware profile. |
| [#11](https://github.com/computerguy526/NativeU/pull/11) `e1815c6` | Draft, held | Pinned arguments change the interface between the dispatcher and generated code. Kept the matching generator and runtime from the current line. Regenerate affected code together. |
| [#12](https://github.com/computerguy526/NativeU/pull/12) `b667ea4` | Merged | Shared recompiler, scheduling, HLE, graphics, Switch backend and diagnostics. Reconciled GX2R source registration, import fallback state, audio priming, checkpoints, title paths and shader compiler arguments. [Core notes](nu-core.md) |
| [#13](https://github.com/computerguy526/NativeU/pull/13) `481403f` | Merged | EU-only guarded graphics and dictionary rewrites plus a biquad audio hook. Kept first-visit records and the US profile unchanged. [Color Splash notes](game-color-splash.md) |
| [#14](https://github.com/computerguy526/NativeU/pull/14) `087212d` | Merged | Yoshi EU v16 profiles, title tools, 2,995 pipeline keys, 366 signatures and 246 intro priorities. Kept local process handling scoped to the requested run. [Yoshi notes](game-yoshi.md) |
| [#15](https://github.com/computerguy526/NativeU/pull/15) `9c32033` | Merged and extended | Wi-Fi client, screenshots, diagnostics and paired measurements. Added the WiFi-EU-02 safeguards and measurements below. |
| [#16](https://github.com/computerguy526/NativeU/pull/16) `19c5e3b` | Merged | [Metal capture, replay and draw benchmark](macos-tools.md) plus the Wii icon hook. Fixed the replay command to link the shared MSL source. |
| [#17](https://github.com/computerguy526/NativeU/pull/17) `b731cd3` | Merged | Reconciled the [environment reference](../env.md), [build instructions](../wiiu-build.md) and [pipeline list notes](../games/bringup-shader-list.md). Kept interpreter fallback diagnostics. |

## WiFi-EU-02 additions

The debug server stays off by default. An enabled server requires a configured LAN peer and the existing preflight. The host tools can alternate ABBA and BAAB order, preserve zero-presentation windows and report elapsed throughput. The dedicated logo trial checks identity, workload and owner acknowledgement and attempts to restore the starting budget policy even after an error. The original physical test exposed mixed draw counts. These invalidate the affected comparisons.

The opt-in AX experiment records requested and completed callbacks, queue levels, overflows and policy changes. The budget mode accounts for samples in transit and caps catch-up at the guest cadence plus one group. AAC marker counters require a separately instrumented EU export. Their inclusive spans overlap other work. The [handheld results](../switch-color-splash.md#physical-title-screen-measurements) came from the earlier diagnostic build. No policy has been promoted to an always-on speed fix.

## Verification scope

- All **679 registered CTest cases** passed across the initial run and targeted reruns. The macOS Release build used Ninja and Apple silicon. Host checks covered the shared runtime, recompilation, state compatibility, launchers, profiles, input, graphics and Switch tooling. The optional GPU render checks ran with `NWIIU_GPU_RENDER_TEST=1`.
- The fake GPU checks changed behaviour when run with inherited capture and automatic input settings. A clean run passed. On CMake 3.22 and later those tests clear the conflicting settings only in their own environment.
- The 37 Wi-Fi client tests used a mock server and synthetic data. Both synthetic Metal draws matched the control byte for byte. Both changed under the negative control.
- devkitA64 built and linked the platform self-test and a synthetic title runner with the full shared runtime, SDL shim and deko3d. The title runner used an empty guest registry. Both standard and compact shard configurations linked.
- No game, save, capture, console address or generated executable is distributed here. A live game run on this merged revision is still needed to assess graphics, audio and frame rates. Keep each title's test files separate from installed games and saves.

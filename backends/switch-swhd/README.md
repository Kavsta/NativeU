# Switch backend for Woolly World and Color Splash

NativeU includes computerguy526's Switch source for **Yoshi’s Woolly World** and **Paper Mario: Color Splash**. This independent backend uses devkitA64, libnx and deko3d. NativeU's [shared Switch runtime](../../platform/switch/) and macOS build path remain separate.

## Prepare a title

Run one of these commands from the NativeU root with Python 3.11 or newer and Git. Choose a fresh destination outside this repository. The first step downloads the unchanged [scbl-nx base](https://github.com/itouchdennis/scbl-nx/tree/08baf3c77ec441b3740a7c54371a8f999af1d28f) and uses the sources in NativeU to assemble the selected title. If you have a local Git repository with that base, add `--cache /absolute/path/to/repository` to work offline.

### Yoshi’s Woolly World

```sh
python3 backends/switch-pmcs/prepare.py --title yoshi "$HOME/nativeu-yoshi-source"
```

Follow the [Woolly World build guide](docs/BUILDING-switch-yoshi.md) in the assembled directory. Use `--title yoshi` for recompilation and `-DYEXP_TITLE=yoshi` for CMake. The expected Git tree is `fc6086796ed3da118ad3d8549405707962ee63a1` (one tree for both titles). Source identity is verified. NativeU has no new gameplay or performance measurements for this title on this backend.

### Paper Mario: Color Splash EU

```sh
python3 backends/switch-pmcs/prepare.py --title pmcs "$HOME/nativeu-pmcs-source"
```

Follow the [EU build guide](../switch-pmcs/docs/BUILDING-switch-pmcs.md), including the private movie dependencies. Build the same tree with `-DYEXP_TITLE=pmcs`; the expected Git tree is again `fc6086796ed3da118ad3d8549405707962ee63a1`. See the [handheld measurements and limitations](../switch-pmcs/docs/PMCS-HANDHELD.md#physical-results).

Player builds leave `YEXP_DEV_TOOLS` OFF (the default): profilers, samplers, scripted routes, shader export and the remote-test agent are not compiled, and the boot log prints `[yexp] build=release debug=off` (and the file log keeps error lines only) unless a diagnostic word is set (`tools/swhdbase/test_release_defaults.py` checks a build). Developers add their own build-host tools with `prepare.py --local-overlay <folder outside NativeU>` (a `local-paths.txt` of `mode path` rows; it can only add files) and configure with `-DYEXP_DEV_TOOLS=ON`.

Use different directories for each title's generated code, CMake output, shaders, saves and SD files. Keep dumps, credentials, converted content and built NROs private. The source directories in NativeU contain the changes relative to the base. Build from the assembled directory.

## What is included

| Area | Source |
|---|---|
| Title selection, recompilation and imports | [Recompiler](tools/recomp/) and [runtime](runtime/src/) |
| CPU stream-out, load handling, profiling and clean exit | [Switch support](runtime/src/yexp/) |
| Renderer, shader compilation and persistent buffers | [deko3d](runtime/src/gfx/deko/) and [compiler changes](runtime/third_party/) |
| Packaging, validation and deployment tools | [swhdbase](tools/swhdbase/) and [host tools](runtime/tools/) |
| Color Splash movie, audio and handheld additions (title hooks; left out of Woolly World builds) | [Color Splash profile](titles/pmcs/src/), [handheld tools](tools/swhdbase/pmcs-handheld/) and [guides](../switch-pmcs/) |

The [current manifest](source-paths.txt) covers 465 paths. NativeU extends the contributor source with [runtime setting aliases](../switch-pmcs/docs/PLAYER.md#additional-runtime-settings) and EU hook checks for both generator versions. The source commit in `SOURCE.txt` identifies the upstream baseline. The tree hashes above identify the local integration.

All 216 changed files from [the Woolly World commit](https://github.com/computerguy526/swhd-switch-share/commit/f7071d0c8ce1603d0c28e14a4b72b9994616d2da) are stored here as complete files, including 65 modified upstream paths. The [second commit](https://github.com/computerguy526/swhd-switch-share/commit/df201c01e87e22d2756cd57dc0d0482aa97fe9c5) revises the notice and changes the title guide. Those [two files](../switch-pmcs/upstream/) were selected for Color Splash in the first NativeU import. The combined contributor diff against scbl-nx adds 25,112 lines and removes 174. The unchanged portions of the 65 modified files count as additional lines in the NativeU import. Since the import, the folder follows the contributor's Switch line commit by commit through [tools/switch_swhd_sync.py](../../tools/switch_swhd_sync.py): each synced commit keeps its author and names its source in a `Switch-Source-Commit:` trailer, [SOURCE.txt](SOURCE.txt) names the last synced source commit, and `switch_swhd_sync.py check` proves the folder equals that commit against the pinned base. The first sync carries Woolly World packages 5 to 8; the second carries the shared line (Color Splash movie/audio/renderer units, which earlier lived as a patch in `../switch-pmcs`, title defaults, audio drain, shader census, translation records), so both titles build from one tree (314 paths).

The preparation script checks every intermediate tree, including file modes. It never fetches the contributor's share repository. A missing or changed file can cause a tree mismatch. Start from clean sources and make local development edits in the assembled checkout after verification.

## Attribution

The contributor authorised inclusion of these files in NativeU. Original headers, [notice](NOTICE.md), [MPL 2.0](LICENSE) and [third-party terms](THIRD_PARTY.md) are retained. The contributor's additions, previously marked `LicenseRef-TBD-by-USER`, are licensed under the MPL-2.0 since 2026-12-29 and carry `SPDX-License-Identifier: MPL-2.0`. See [provenance](../switch-pmcs/NOTICE.md).

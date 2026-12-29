# Switch backend for Woolly World and Color Splash

NativeU includes computerguy526's Switch source for **Yoshi’s Woolly World** and **Paper Mario: Color Splash**. This independent backend uses devkitA64, libnx and deko3d. NativeU's [shared Switch runtime](../../platform/switch/) and macOS build path remain separate.

## Prepare a title

Run one of these commands from the NativeU root with Python 3.11 or newer and Git. Choose a fresh destination outside this repository. The first step downloads the unchanged [scbl-nx base](https://github.com/itouchdennis/scbl-nx/tree/08baf3c77ec441b3740a7c54371a8f999af1d28f) and uses the sources in NativeU to assemble the selected title. If you have a local Git repository with that base, add `--cache /absolute/path/to/repository` to work offline.

### Yoshi’s Woolly World

```sh
python3 backends/switch-pmcs/prepare.py --title yoshi "$HOME/nativeu-yoshi-source"
```

Follow the [Woolly World build guide](docs/BUILDING-switch-yoshi.md) in the assembled directory. Use `--title yoshi` for recompilation and `-DYEXP_TITLE=yoshi` for CMake. The expected Git tree is `9745393280d6cb476d3717cc1a9b708fce9ac857`. Source identity is verified. NativeU has no new gameplay or performance measurements for this title on this backend.

### Paper Mario: Color Splash EU

```sh
python3 backends/switch-pmcs/prepare.py --title pmcs "$HOME/nativeu-pmcs-source"
```

Follow the [EU build guide](../switch-pmcs/docs/BUILDING-switch-pmcs.md), including the private movie dependencies. The expected Git tree is `9dd5e29945534a0aafa8e8a1f4f6ecd70c2be1dc`. See the [handheld measurements and limitations](../switch-pmcs/docs/PMCS-HANDHELD.md#physical-results).

Use different directories for each title's generated code, CMake output, shaders, saves and SD files. Keep dumps, credentials, converted content and built NROs private. The source directories in NativeU contain the changes relative to the base. Build from the assembled directory.

## What is included

| Area | Source |
|---|---|
| Title selection, recompilation and imports | [Recompiler](tools/recomp/) and [runtime](runtime/src/) |
| CPU stream-out, load handling, profiling and clean exit | [Switch support](runtime/src/yexp/) |
| Renderer, shader compilation and persistent buffers | [deko3d](runtime/src/gfx/deko/) and [compiler changes](runtime/third_party/) |
| Packaging, validation and deployment tools | [swhdbase](tools/swhdbase/) and [host tools](runtime/tools/) |
| Color Splash movie, audio and handheld additions | [NativeU integration](../switch-pmcs/) |

All [216 changed files](source-paths.txt) from [the Woolly World commit](https://github.com/computerguy526/swhd-switch-share/commit/f7071d0c8ce1603d0c28e14a4b72b9994616d2da) are stored here as complete files, including 65 modified upstream paths. The [second commit](https://github.com/computerguy526/swhd-switch-share/commit/df201c01e87e22d2756cd57dc0d0482aa97fe9c5) revises the notice and changes the title guide. Those [two files](../switch-pmcs/upstream/) are selected for Color Splash before applying NativeU's existing changes. The combined contributor diff against scbl-nx adds 25,112 lines and removes 174. The unchanged portions of the 65 modified files count as additional lines in the NativeU import. Since the import, the folder follows the contributor's Switch line commit by commit through [tools/switch_swhd_sync.py](../../tools/switch_swhd_sync.py): each synced commit keeps its author and names its source in a `Switch-Source-Commit:` trailer, [SOURCE.txt](SOURCE.txt) names the last synced source commit, and `switch_swhd_sync.py check` proves the folder equals that commit against the pinned base. The first sync carries Woolly World packages 5 to 8 (247 paths).

The preparation script checks every intermediate tree, including file modes. It never fetches the contributor's share repository. A missing or changed file can cause a tree mismatch. Start from clean sources and make local development edits in the assembled checkout after verification.

## Attribution

The contributor authorised inclusion of these files in NativeU. Original headers, [notice](NOTICE.md), [MPL 2.0](LICENSE) and [third-party terms](THIRD_PARTY.md) are retained. Files marked `LicenseRef-TBD-by-USER` still have no general licence selected. See [provenance](../switch-pmcs/NOTICE.md).

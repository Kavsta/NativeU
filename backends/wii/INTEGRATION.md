# Wii backend source

This directory contains the tracked sources, credits, licence, documentation and tests from [Zontex/wii-recomp at f4b48b4](https://github.com/Zontex/wii-recomp/tree/f4b48b4aa23ef4cdae42d653eec4744139a2b4b4). Upstream assistant instructions, Git metadata, downloaded programs and local outputs are excluded. The Wii code retains its [GPL-3.0-or-later licence](LICENSE). See [CREDITS.md](CREDITS.md) and [font licences](recomp/runtime/data/font-licenses.txt).

Use the [NativeU build command](../../docs/dual-native-build.md) from the repository root. Upstream instructions in this directory describe the standalone layout. No second checkout or patch application is needed.

NativeU modifications on 12 December 2026

- `recomp/runtime/gx_vertex.c` reads default texture matrix indexes from XF, keeping the CP position index, explicit per-vertex overrides and matching display-list cache keys. This fixes World 1 terrain lighting in SMNE01.
- `recomp/tools/add_game.py` accepts an isolated output root via `WII_RECOMP_WORK_DIR`. Its build files expect a sibling `recomp/runtime` link to this source directory.
- `recomp/translate/build_file.py` handles spaces in the Python and embed script paths and checks the Apple silicon Homebrew location for SDL3.

When updating, compare against the recorded revision, keep the licence and credits, and reapply these changes if still needed. Check disc extraction and packing tests, then build a local RVZ and compare the World 1 terrain and level entrance.

## Metal on Apple silicon

The [Metal option](../../docs/dual-native-build.md#wii-metal) shares the GX front end and keeps a persistent MSL cache. Vulkan remains the default when available. Build the replay player with `make -C recomp/tools/replay METAL=1`. Run the replay tests from `test/` with `WII_RECOMP_RENDERER=metal` in the environment.

The vertical filter regression verifies that the guest reads half brightness after a half-strength filter. This passes on both backends. Three synthetic projection checks remain open in `test_recomp_replay_features.Coordinates` on both backends on Apple silicon. They cover a zero third coordinate, the input form that sets Z to one, and per-pixel division.

<!-- SPDX-License-Identifier: LicenseRef-TBD-by-USER -->
# Building the Switch NRO: `YEXP_TITLE=pmcs`

For the EU opening movie, required codec libraries, optional generated-unit hooks, private shader conversion,
handheld presets and actual Switch timings, see [Color Splash EU handheld testing](PMCS-HANDHELD.md).
No game data, generated game code, shader packs or translated shaders are in this repository. Bring your own dump.

## Inputs you provide
- Your own extracted copy of the game (`code/*.rpx`, `content/`, `meta/`).
- Generated game code: `tools/recomp/recomp.py --title pmcs <game>/code/<rpx> build/gen` (CMake stops with a
  message if `build/gen` is missing).
- Optional: a shader corpus (your own console/rig exports) for the precompiled shader pack.

## Build
- Toolchain: devkitA64 (GCC), CMake + Ninja, `cmake/ScblSwitch.cmake`.
- Configure: `-DYEXP_TITLE=pmcs -DYEXP_HOME=sdmc:/switch/<your folder>` (default home `sdmc:/switch/yexp`; use a separate folder per title).
- Release build (`-O3` from the top-level CMakeLists). Optional switches: `YEXP_SWITCH_HIDDEN`, `YEXP_BASE_REG`,
  `SCBL_PGO` (GEN/USE), `YEXP_HOT_ORDER`, `YEXP_HOT_ALIGN`, `YEXP_DEV_TOOLS` (developer tools, below).
- Player builds leave `YEXP_DEV_TOOLS` OFF (the default): profilers, samplers, the route player, shader export,
  diagnosis and the remote-test agent are not compiled, and the boot log says `[yexp] build=release debug=off` (the file log then keeps error lines only; `YEXP_LOG=1` = all) unless a diagnostic
  word is set. `tools/swhdbase/test_release_defaults.py [--elf build/.../scbl.elf --nm aarch64-none-elf-nm]` checks it.

## Shader pack (zero live compiles)
- `tools/swhdbase/yexp_pack.py` builds `yexp-dkshcache.nxpak` + `manifest.json` from a Cemu shader/pipeline list
  and/or console manifests (`yexp-manifest.txt`, written by the NRO). Strict mode of the pack and the run env must
  match (`YEXP_STRICT_MUL`, default `vs`).
- `tools/swhdbase/check_live.py <yexp.log>` fails on any live compile.

## Runtime words worth knowing (all read from the env file next to the NRO)
- Stream-out on the CPU: `YEXP_SO_CPU=1 YEXP_SO_FAST=1` (+ `YEXP_SO_AOT=1 YEXP_SO_REUSE=1`).
- `YEXP_STRICT_MUL=vs`, `YEXP_LOADSCREEN` (boot picture), `YEXP_HUD_LOAD=1` (CPU/GPU load under the fps),
  `YEXP_DYNRES_STEADY=1` (dynamic resolution), `WWHD_RES_SCALE` + `SCBL_FSR`, `WWHD_DK_ASYNC_COPY=1`.
- Clocks: official steps only (`YEXP_GPU_MHZ`, `YEXP_LOAD_BOOST`).
- `YEXP_NO_PCV=1`: emulators without the clock services (clock hold and load counters skipped).

## Tests
`tools/swhdbase/test_*.sh|py|cpp` (host) and the matching `mutate_*.py`; run them before every change.

## Title notes (pmcs)
- File reads go through a bounce buffer (`YEXP_IO_BOUNCE`, `YEXP_GUARD_UPLOAD`): direct reads into guest memory
  crashed on hardware because the kernel unmaps IPC buffers during the read.
- The pack is built per strict mode; `off` is the default env for this title, `vs` is optional (pictures matched on
  the rig in both modes).

## Licence
Files that come from upstream (SwitchWakerHD / scbl-nx and their sources) stay under the MPL-2.0 (`LICENSE`).
Files added on this line carry `SPDX-License-Identifier: LicenseRef-TBD-by-USER`: their licence is still to be
decided by the author. See `NOTICE.md`.

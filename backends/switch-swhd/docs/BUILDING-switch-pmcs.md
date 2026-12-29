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
  `SCBL_PGO` (GEN/USE), `YEXP_HOT_ORDER`, `YEXP_HOT_ALIGN` (see `tools/swhdbase/b1_full_build.sh`).
- The helper scripts `tools/swhdbase/build_b1.sh` / `build_full_b1.sh` drive a remote build host; they find the
  workspace through `NPS5_ROOT` (or the first parent with `tools-host/sshb1.sh`). Adapt them to your own host.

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

## Tests
`tools/swhdbase/test_*.sh|py|cpp` (host) and the matching `mutate_*.py`; run them before every change.

## Title notes (pmcs)
- File reads go through a bounce buffer (`YEXP_IO_BOUNCE`, `YEXP_GUARD_UPLOAD`): direct reads into guest memory
  crashed on hardware because the kernel unmaps IPC buffers during the read.
- The pack is built per strict mode; `off` is the default env for this title, `vs` is optional (pictures matched on
  the rig in both modes).

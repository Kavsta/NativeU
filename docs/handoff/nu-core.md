# Handoff: `pr/nu-core` (mainline recompiler + runtime, Switch backend)

## What and why
Brings the Dec 20-27 development line onto `main` as two review commits:
1. **Mainline**: generic recompiler options and runtime work used by every title (Mac and Switch).
2. **Switch backend**: `platform/switch` (libnx + deko3d) plus Switch host tools.

They are one PR because the top-level CMake registers the Switch host tests (`platform/switch/tests`,
`tools/tests/nx_*`), so only the pair configures. Review the commits separately.

## Architecture map
- `nWiiURecomp/`: static PPC -> C++ recompiler. New opt-in options: pinned registers, lean PC, leaf blocks,
  fault access, bswap elision, direct imports, multiword pairs, psq GQR0, stream-out static codegen, shard ABI
  header for split builds. Options come from a title's `[generator]` table or the command line.
- `nWiiURuntime/`: Cafe OS HLE (`src/cafe_*.cpp`), GX2 + Latte GPU (`gx2_runtime.cpp`, `latte_*`), renderer
  (`wiiu_renderer.*`, SDL_GPU; Metal draw-direct path `mtl_draw_direct_*`), scheduler + host threads
  (`machine*.cpp`), leaf/rewrite HLE library (`leaf_hooks.*`, `rewrites.*`, rows come from title configs), pacing
  (`swap_pacer.h`), save states (`savestate.*`, `state_archive.h`), shader cache/list/pack tools (`tools/`).
- `nWiiURuntime/include/runtime/env_profile*.h`: `NWIIU_PROFILE` presets and `[env_profile.*]` title tables.
- `platform/switch/`: `src/nx_main.cpp` (entry, words list), `src/sdl_nx/` (SDL_GPU shim on deko3d, present,
  input, audio), `src/nx_absrv.cpp` + `include/nx/netdbg.h` (LAN debug server), `include/nx/*` (Switch-only
  helpers), `tools/` (pack, profile symboliser, USB log, layout), `tests/` (host-side tests of Switch logic).
- `cmake/NwiiuNxRuntimeOpt.cmake`: Switch runtime optimisation presets.

Key words (all default off unless a profile sets them): `NWIIU_BOOT_IMAGE` (boot picture as first frame and behind
the compile card), `NWIIU_MTL_DRAW_DIRECT`, `NWIIU_HLE_LEAF` / `NWIIU_HLE_LEAF_OFF`, `NWIIU_REWRITES`,
`NWIIU_VSYNC_GRACE_US`, `NWIIU_NX_NETDBG`, `NWIIU_NX_ABSRV`, `NWIIU_NX_PRESENT_IV`, `NWIIU_NX_STENCIL_RESET`.
`docs/env.md` (docs PR) lists them all.

## Build and test
Host (macOS, Homebrew deps as in README "Build the host tools"):
```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" -DCMAKE_PREFIX_PATH="$(brew --prefix)"
cmake --build build -j8
ctest --test-dir build -j6 --output-on-failure
```
Expected: all 669 tests pass on a checkout without title data (title checks print `SKIP`).
Switch (devkitPro with devkitA64, libnx, deko3d):
```sh
cmake -S platform/switch -B build-nx -G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
cmake --build build-nx
```
Without `-DNWIIU_NX_GENERATED=<recompiler export dir>` this builds the libraries and the platform self-test NRO;
with it, the title NRO links the generated shards.

## Validate
- Host: the ctest suite above. Save-state schema is pinned (`savestate_test`): a layout change needs a format bump
  plus a migration test, or a wire form that keeps the old layout (see ProcUI registrations).
- Emulator (a Switch emulator such as Ryujinx): the NRO boots, renders, does not hang. Correctness only.
- Hardware: frame times / fps on the target console vs the last hardware-proven build, same spot, official clocks.

## Known issues / open items
- Timing-sensitive host tests (`ax_ungated_order_test`, `rdv_direct_order_test`, `cb_ungated_direct_test`,
  `rec_arena_handover_test`, `round_skip_preempt_test`) can fail on a heavily loaded machine; they pass serially.
- `content_pack_test` (threaded cpak decode) hung once under heavy parallel load; passes alone. Worth a look.
- GX2 submitted/retired timestamps are not part of save states; a load restarts them at 0.
- Upstream `main` of the original project moved on (its own Switch integration); a reconciliation PR is pending.

## Next steps (ranked)
1. Reconcile with the upstream project's newer `main` (expect many conflicts in `platform/switch`).
2. Land the follow-up core streams (reservation fix, by-reference reads, display-list stage) once validated.
3. Investigate the `content_pack_test` hang under load.
4. Promote hardware-proven words into the title profiles; keep generic defaults off.

## Gotchas
- Switch-only words compile out off Switch; keep new Switch code under `platform/switch` or `#ifdef __SWITCH__`.
- `tools/tests/nx_sources_check.py` checks that every runtime source used by the Switch build is listed in
  `platform/switch/CMakeLists.txt`; add new runtime `.cpp` files there too.
- Rules: see [README.md](README.md).

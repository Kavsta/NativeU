# Handoff: `pr/game-color-splash` (Color Splash profile data)

## What and why
Title profile rows for Paper Mario: Color Splash (EU), in `configs/color-splash.toml`:
- `[hle_hooks]`: LZ11 loader loop rows (single-file `.lz` loader, two inlined copies), task-manager worker
  wait/signal rewrite rows, NW4F leaf + rewrite rows (shared NW4F library code), sound EQ biquad leaf row.
- `[env_profile.color-splash-nx]`: the Switch play profile (shared speed sets + Color Splash rows, minus
  Metal-only rows).
The runtime code for every row is in `pr/nu-core`. This PR also updates the tests that pin these rows
(`nWiiUAnalyzer/tests/game_config_test.cpp`, `nWiiURuntime/tests/env_profile_test.cpp`).

## How rows work
Each row names a guest code address and a pattern; the runtime installs it only when the guest words match
(else it logs `NOT installed`). Gates: `NWIIU_HLE_LZ11`, `NWIIU_HLE_LEAF` (`=verify` compares registers at the
exit), `NWIIU_REWRITES=taskmgr_wait`, opt-out `NWIIU_HLE_LEAF_OFF=<RowName>`.

## Build and test
Same host build as `pr/nu-core`; run `ctest --test-dir build -R 'game_config_test|env_profile_test'`.

## Validate
- Host tests above pass.
- Mac: run with `NWIIU_PROFILE=color-splash-fast`; with `NWIIU_HLE_LEAF=verify` no `VERIFY-FAIL` lines.
- Switch: prepare the offline shader set with `NWIIU_PROFILE=color-splash-nx` and this file as
  `NWIIU_TITLE_CONFIG` (shader keys follow the row set), then boot on an emulator, then hardware.

## Known issues / next steps
1. USA revision has its own config (`color-splash-us-v16.toml`); the new rows are EU only.
2. More NW4F strlen-style loops exist; profile before adding rows.

## Gotchas
Addresses are for the pinned executable hash in the config; never add game data. Rules: [README.md](README.md).

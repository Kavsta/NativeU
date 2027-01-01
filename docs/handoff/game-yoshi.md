# Handoff: `pr/game-yoshi` (Yoshi's Woolly World EU v16 title data)

## What and why
Everything title-specific for this title, kept out of the core PR:
- `configs/yoshi-eu-v16.toml`: target (hash-pinned), generator options, HLE/rewrite rows, env profiles
  (`yoshi`, `yoshi-fast`, `yoshi-direct`, `yoshi-4k` (MetalFX 3x deferred present, opt-in), `yoshi-mac-card`, `yoshi-nx` with frame-mode rows).
- `configs/yoshi-eu-v16/*.nwpl|.nwsg|.nwpr`: shipped pipeline list union, signatures and prewarm priorities.
  Hash/key lists only, no shader code.
- `tools/yoshi_*.py|.sh`, `tools/yoshi-pad-*.txt`: route/save/profile helpers and pad scripts, with tests
  in `tools/tests/yoshi_*`.
- `docs/games/yoshi.md`: title page.
- `nWiiURuntime/tests/shader_list_test.cpp` S7: pins the shipped list counts.

## Build and test
Same host build as `pr/nu-core`. Title tests register when these files are present:
`ctest --test-dir build -R 'yoshi_|shader_list_test|env_profile_test'`.

## Validate
- Host tests pass (S7 counts match the lists).
- `tools/yoshi_carry.sh [CACHE_DIR...]` folds a run's shader-cache journals into the shipped list; update
  the S7 counts in the same commit.
- Switch: `NWIIU_PROFILE=yoshi-nx`; check boot (not black), title, a level; frame times on hardware.

## Known issues / next steps
1. Some levels still show slow frames on the Switch; continue the per-thread profiling.
2. A grey-screen issue reproduces on hardware only, not in the emulator; keep hardware in the loop for it.

## Gotchas
Never commit the executable, assets, captures or shader binaries. Rules: [README.md](README.md).

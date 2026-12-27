# Handoff: `pr/macos-tools` (shcap, drawbench, Wii dock icon)

## What and why
Standalone Objective-C++ developer tools (not in the CMake build) for the Metal paths of the runtime:
- `tools/shcap/`: capture one draw's inputs, replay MSL variants (`msl_variants.h`), compare outputs; `shcap_selftest.mm`.
- `tools/drawbench/drawbench.mm`: SDL_GPU vs direct Metal draw submission cost on synthetic draws.
- `backends/wii/recomp/runtime/dock_icon.h` + `window.c`: Dock icon from `NWII_APP_ICON` (Wii backend app bundles).

## Build and test
Build each tool with clang++ and the Metal/Foundation frameworks (see the header comment of each `.mm` for the exact
command). Run `shcap_selftest` first; it uses synthetic data only.

## Validate
- Self test passes; drawbench prints per-draw costs for both paths.
- Captures stay local: they contain game-derived data and must never be committed.

## Next steps
1. Use drawbench numbers to decide which draws go through `NWIIU_MTL_DRAW_DIRECT`.

## Gotchas
Rules: [README.md](README.md).

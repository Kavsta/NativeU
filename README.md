# WiiURecompMac

**A work-in-progress framework for native macOS ports of Wii U games.**

The goal is to build a reusable toolchain that analyzes Wii U executables, recompiles PowerPC code into native C++, provides the Cafe OS services games expect, and translates GX2 graphics for macOS. The long-term target is a repeatable workflow that can be configured per game and produces clear compatibility reports.

> **Status: planning and early development.** This repository currently contains the project overview and roadmap, not a finished porting application or a complete, general-purpose source tree. The shared toolchain is being developed alongside a Paper Mario: Color Splash port in a separate repository.

## Current foundation

The companion project already contains:

- RPX/RPL analysis, relocation handling, and control-flow manifests.
- A PowerPC-to-C++ static recompiler and generated native project support.
- Guest memory, an Espresso interpreter, and Cafe OS high-level emulation.
- GX2/Latte graphics translation and an SDL3/Vulkan host using MoltenVK on macOS.
- Per-game profiles and tools for inspecting Wii U shader containers.
- An Apple VideoToolbox H.264 decoder prototype.

These are foundations to evaluate and extract into the general framework. They do not make every Wii U title compatible automatically.

## Current validation target

[Paper Mario: Color Splash Recomp](https://github.com/Kavsta/Paper-Mario-Color-Splash-Recomp) is the active game project. Its native runner has reached and rendered the title screen, and a run decoded H.264 frames. After input, rendering still falls back because a pixel uniform block is unbound in the GX2/PM4 path. Visible movie playback, gameplay, and a complete playthrough are not verified.

The game project’s [rendering handoff](https://github.com/Kavsta/Paper-Mario-Color-Splash-Recomp/blob/main/RENDERING-HANDOFF.md) and [backlog](https://github.com/Kavsta/Paper-Mario-Color-Splash-Recomp/blob/main/TODO.md) track that work.

## Roadmap

1. **Finish the current game milestone:** resolve the post-title rendering failure, verify video and audio, establish reliable input, and reach gameplay.
2. **Extract the reusable core:** separate generic runtime behavior from title-specific fixes, make profile-driven setup consistent, and expose missing HLE imports as a clear report.
3. **Improve macOS onboarding:** provide reproducible dependency checks, build commands, game-data and save locations, controller configuration, logs, and app packaging.
4. **Validate across games:** use the same framework with multiple independent game profiles and publish a compatibility matrix based on observed tests.

## Guiding principles

- A successful compile or window launch is not proof that a game works.
- Keep per-game identity and configuration in profiles; avoid hidden title-specific behavior in shared code.
- Diagnose missing imports and rendering failures with logs that identify the guest routine, state, and draw call.
- Users provide their own game files. Do not include game dumps, title keys, copyrighted assets, or generated game content.

## Development status

This repository is private while the scope, code organization, and licensing are being worked out. No redistribution license has been selected for this framework yet. Upstream attribution and licensing must be confirmed before a public release.

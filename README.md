# WiiURecompMac

**An early-stage framework for native macOS ports of Wii U games.**

The goal is a reusable toolchain that analyzes Wii U executables, recompiles PowerPC code into native C++, supplies the Cafe OS services games use, and translates GX2 graphics for macOS. It should work from a per-game profile and report clearly what is supported, missing, or still being investigated.

> **Status: planning and early development.** This repository currently contains the framework overview and roadmap. It is not yet a finished porting app or a general-purpose source tree. The shared toolchain is being developed alongside Paper Mario: Color Splash in the companion game repository.

## Target Macs and game data

- **Hardware target:** Apple Silicon Macs from M1 Air through M6 Max. Wii U workloads are expected to fit within this range, but support must still be measured across chip generations, memory configurations, and macOS releases. Do not treat every model as validated until it has been tested.
- **Game files:** users provide their own dump, including its code, content, and meta directories, plus their own keys.txt file. Game files and keys do not belong in either repository.
- **Default location:** the app can look under ~/WiiURecomp for a game folder and keys.txt, then let the user choose another location.
- **Custom locations:** provide separate game-folder and keys-file path fields. Users should be able to paste a copied pathname; do not require a fixed install location. Never copy keys into generated source, logs, or commits.

## Existing foundation

The companion project currently contains:

- RPX/RPL analysis, relocation handling, and control-flow manifests.
- A PowerPC-to-C++ static recompiler and generated native project support.
- Guest memory, an Espresso interpreter, and Cafe OS high-level emulation.
- GX2/Latte graphics support and an SDL3 host using Vulkan/MoltenVK on macOS.
- Per-game profiles and tools for inspecting Wii U shader containers.
- An Apple VideoToolbox H.264 decoder prototype.

These are foundations to evaluate and extract into this framework. They do not make every Wii U title compatible automatically.

## Compatibility checklist

This is the last recorded local validation state. A title-screen boot is a milestone, not a gameplay pass. Keep **verified**, **partial**, **blocked**, **not verified**, and **reported, not yet checked in** separate.

| Check | The Legend of Zelda: The Wind Waker HD EU v0 | Paper Mario: Color Splash |
| --- | --- | --- |
| Game profile / executable analysis | Verified baseline profile; this is the only independently validated title in the shared toolchain notes. | Color Splash profile exists; native project builds. |
| Native start / title screen | The Cemu-derived port is the established playable baseline. Record the exact build and host when reproducing. | Native runner starts and has rendered coherent title-screen art. |
| First controllable gameplay | Game plays through the Cemu-derived host; record a reproducible gameplay checkpoint before claiming full-playthrough support. | Not verified. The last recorded run stopped progressing after title input. |
| Main rendering path | Baseline for WWHD; capture feature-level renderer evidence before claiming broader GX2 coverage. | Blocked after the title transition by an unbound pixel uniform block in the GX2/PM4 path. |
| Video playback | Not separately recorded in the current compatibility notes. | H.264 decoder produced 607 frames in a run; visible playback is not verified. |
| Audio | Needs a dedicated, reproducible pass record. | Not verified. |
| Controller input | Needs a dedicated, reproducible pass record. | Scripted title input was observed; reliable gameplay control is not verified. |
| Save / reload | Needs a dedicated, reproducible pass record. | Not verified. |
| Mac model and macOS version | Record the exact tested hardware and OS with each run. | Development Mac only; exact compatibility coverage is not established. |

**Pending reports:** a collaborator reports shader caching, hardware video decoding, renderer optimizations, a direct Metal backend, and a Wind Waker title-screen boot in a separate build. These are not counted as verified here until the changes are committed, reviewed, and reproduced. Update the table from logs and builds after that handoff.

## Roadmap

1. Finish a reliable Color Splash milestone: resolve post-title rendering, verify video and audio, establish controller input, and reach gameplay.
2. After that progress is checked in, classify each change as shared framework, macOS backend, or game-specific, then move only reviewed and reproducible shared improvements here. See [COLOR_SPLASH_FRAMEWORK_HANDOFF.md](COLOR_SPLASH_FRAMEWORK_HANDOFF.md).
3. Make title setup profile-driven: accept a user-selected game folder and keys-file path, generate an import/HLE report, and explain blockers before launch.
4. Improve macOS onboarding with dependency checks, stable save/log locations, controller configuration, and application packaging.
5. Validate the same framework with multiple independent game profiles and publish compatibility results based on observed tests.

## Guiding principles

- A successful compile, title screen, or window launch is not proof that a game works.
- Keep title identity and settings in profiles; avoid hidden title-specific behavior in shared runtime code.
- Diagnose missing imports and rendering failures with logs that name the guest routine, state, and draw call.
- Never put game dumps, keys, copyrighted assets, or generated game content in the repositories.

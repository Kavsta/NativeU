# Handoff notes

Start with the [integration review](december-integration.md) for the disposition of PRs #3–17, the local WiFi-EU-02 additions and the limits of the tests.

One file per pull request of the Dec 27 series, written for an engineer or AI coding agent picking the work up
without prior context. Each file: what the change does and why, where the code lives, how to build and test it,
how to validate it, known issues, ranked next steps and the rules that apply.

| File | PR branch | Base |
|---|---|---|
| [nu-core.md](nu-core.md) | `pr/nu-core` | `main` |
| [game-color-splash.md](game-color-splash.md) | `pr/game-color-splash` | `pr/nu-core` |
| [game-yoshi.md](game-yoshi.md) | `pr/game-yoshi` | `pr/game-color-splash` |
| [nx-wifi-debug-tools.md](nx-wifi-debug-tools.md) | `pr/nx-wifi-debug-tools` | `pr/nu-core` |
| [macos-tools.md](macos-tools.md) | `pr/macos-tools` | `pr/nu-core` |
| [docs.md](docs.md) | `pr/docs-1227` | `pr/nu-core` |

Rules for every PR (apply them to any follow-up work):
- No game content in the repository: no executables, assets, shader code (DKSH, MSL, SPIR-V, metallib), captures,
  screenshots, boot pictures, saves or keys. Shipped `.nwpl` / `.nwsg` / `.nwpr` files are hash/key lists only.
- Console keys are never read, copied or committed by any tool here.
- New runtime behaviour goes behind a `NWIIU_*` word that defaults off, then gets promoted per title profile once
  validated.
- Every change ships focused unit tests on synthetic data.
- Speed claims need a measurement on the target (hardware for Switch); an emulator run proves correctness only.

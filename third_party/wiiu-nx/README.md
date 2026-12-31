<img src="docs/images/Logo.png" width="90" align="right" alt="WiiU-nx logo">

# WiiU-nx

Experimental fork of [Olmectron/3ds-nx](https://github.com/Olmectron/3ds-nx) exploring whether parts of its builder,
packaging, and Nintendo Switch homebrew workflow can be adapted toward static recompilation experiments for
**your own** Wii U games: translating Espresso (PowerPC, big-endian) code toward Switch machine code and
reimplementing Latte GPU, audio, and Cafe OS services. It is **not** an emulator and **not** a working commercial
recompiler yet.

> [!WARNING]
> **Experimental / WIP — Use at your own risk.** WiiU-nx is unofficial software provided "as is", with no warranty
> of any kind. The authors and contributors are not responsible for any damage, data loss, lost saves, bricked
> consoles, bans, or other consequences of using it. **Back up your SD card and saves before you start**, and only
> use dumps of games you own. See [Disclaimer](#disclaimer).

![The WiiU-nx window](docs/images/en-home.png)

## Current status

- **Phase 0 / research fork:** inherited from `3ds-nx` (which itself builds on `3dsrecomp` and `3Dii U`, a 3DS-to-Wii U port).
- **What exists right now:** the `3ds-nx` desktop builder (`builder/`), Switch packaging/transfer flow, and documentation scaffolding.
- **What is missing:** PowerPC/Espresso static lifting, `.rpx`/`.rpl` relocation handling, Latte GPU/shader translation, and Cafe OS runtime stubs.

## Planned capabilities (target design)

- **One window for everything** (Windows and Linux; macOS experimental): requirement checks, dump/update/DLC/mod inspection, build orchestration, and console transfer.
- **Switch and Switch 2 targets:** Switch (`deko3d` and OpenGL) and Switch 2 (`drako3d`, OpenGL over Vulkan, or CPU) as upstream `WiiU-nx` defines them.
- **Mods, textures, and layouts:** planned support for texture packs, custom screen layouts, code patches, and shader caching once a Wii U runtime exists.
- **Sending to the console:** SD card in PC, FTP, or local folder.
- **On the console (aspirational):** start screen, per-game settings, save slots, motion controls, and Mii/amiibo integration where applicable.

## Requirements

WiiU-nx **includes no games, keys, or Nintendo files**. Target requirements (inherited from `3ds-nx`, pending Wii U lifter integration):

| What | For |
|---|---|
| Your own Wii U dumps (`.wud`/`.wux`/extracted `.rpx` + `code`/`content`/`meta`), plus updates and DLC if you have them | Future game builds (unimplemented) |
| Wii U system/title keys or dump metadata (handled locally by you) | Decrypting/extracting your own dumps |
| Cafe OS / system font & Mii assets from your own console | Future runtime parity (unimplemented) |
| `prod.keys` from your Switch | Only for NSP forwarders (a HOME menu icon) |

On the PC: Windows 10 or later, Linux, or macOS (experimental), with Python 3.10+, a C++ compiler, and devkitPro (see [devkitPro's guide](https://devkitpro.org/wiki/devkitPro_pacman)). The builder (`builder/`) is Windows-oriented in the upstream layout.
On the console: a Switch or Switch 2 that runs homebrew.

## Quick start (fork scaffolding)

1. **Back up** your SD card and your saves.
2. Work on a feature branch (e.g., `git checkout -b wiiu-proto`) rather than assuming `main` builds Wii U games.
3. Run **`3ds-nx.bat`** (Windows), **`./3ds-nx.sh`** (Linux), or **`3ds-nx.command`** (macOS) only to inspect the inherited builder UI and requirement checks.
4. Inspect `ARCHITECTURE.md`, `phase0/`, `tools/`, and `port/switch/` before changing build pipelines.
5. For actual Wii U binary work, start with `.rpx` ELF big-endian header/section parsing and isolated PowerPC lifting tests.

## How it works, and the Wii U catch

Static recompilation translates guest functions ahead of time, with fallback/logging for unresolved indirect
targets (`missing_functions.txt` in `3ds-nx`). For Wii U, the catch is much larger than occasional missing
functions:

- **CPU & endianness:** Espresso (PowerPC, big-endian) vs. Switch ARM64 (little-endian).
- **GPU & shaders:** Latte GPU command/shader model vs. `deko3d` / OpenGL / `drako3d`.
- **OS & memory:** Cafe OS threading, IPC, RPL dynamic linking, and Switch RAM budgets.

## Documentation

- [Using the tool](docs/tool-guide.md): inherited builder UI reference
- [Mods and texture packs](docs/mods-and-textures.md): inherited asset/patch notes
- [Screen layouts](docs/layouts.md): inherited layout system
- [On the console](docs/on-the-console.md): inherited console behavior notes
- [When something goes wrong](docs/troubleshooting.md): diagnostics and reporting
- [Sending to the console](docs/sending.md): SD card, FTP, local folder
- [Sharing shaders](docs/shaders.md): inherited shader cache notes
- [Switch port reference](port/switch/README.md) (Spanish): `switch.txt`, CLI, forwarder, `deko3d`, Switch 2
- [Architecture](ARCHITECTURE.md) and [the Wii U port](docs/wiiu.md): upstream architecture notes

## Built on

- **[3ds-nx](https://github.com/Olmectron/3ds-nx)** by Olmectron (EUPL-1.2): upstream fork base.
- **[3dsrecomp](https://github.com/nathsou/3dsrecomp)** by Nathan Soufflet (EUPL-1.2): upstream 3DS recompiler and runtime.
- **[3Dii U](https://github.com/J-Glitch2502/3dii-u)**: upstream Wii U port referenced by `3ds-nx` (converts 3DS games to Wii U, not a Wii U-to-Switch recompiler).
- **[devkitPro](https://devkitpro.org/)**, libnx, switch-mesa, **[deko3d](https://github.com/devkitPro/deko3d)**, and **[UAM](https://github.com/devkitPro/uam)**.
- **[drako3d](https://github.com/ouncebrew/drako3d)** by PalindromicBreadLoaf (Zlib): `deko3d`-compatible API for Switch 2.

Full notices are in [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

> Sincere appreciation to **Olmectron** for their remarkable work on `3ds-nx`. If any code from your repository has been incorporated without proper attribution, please notify me and I will rectify it promptly.

## Disclaimer

- **No warranty.** The software is provided "as is", without warranty of any kind. You use it at your own risk. The authors and contributors are not liable for hardware damage, data loss, lost saves, corrupted SD cards, console bans, or other harm.
- **Your own backups.** Back up your SD card, saves, and NAND before running homebrew.
- **Your own games only.** Use only dumps from games and consoles you own; do not share or distribute copyrighted binaries, keys, or system files.
- **Not affiliated with Nintendo.** WiiU-nx is an independent experimental fork, not affiliated with, endorsed by, or sponsored by Nintendo.
- **Third-party content.** Mods, texture packs, and upstream tools belong to their respective authors.
- **Network transfers** (FTP) are unauthenticated; use them only on trusted local networks.

## License

[EUPL-1.2](LICENSE).

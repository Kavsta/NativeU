# Build Wii and Wii U games on macOS

Run the same command from the WiiURecompMac root for either platform. The tool reads the input header and selects the in-tree Wii or Wii U compiler. Each backend supplies its own PowerPC translation, graphics, input and operating system code. There is no second repository to clone.

## Setup

Install Xcode command line tools and Homebrew. Use Python 3.11 or later.

```sh
brew install python cmake ninja pkgconf openssl@3 zlib shaderc sdl3 glfw molten-vk vulkan-loader
python3 tools/native_build.py --help
```

## Build an app

Use your own local game data. Choose a new output path for each app.

```sh
python3 tools/native_build.py "/path/to/Wii game.rvz" --app "$HOME/Applications/My Wii Game.app" --sideways
python3 tools/native_build.py "/path/to/Wii U dump" --app "$HOME/Applications/My Wii U Game.app"
```

- `--inspect` checks the input type without extracting or compiling. It does not establish compatibility.
- `--jobs 4` limits parallel compilation. The default is five.
- With no `--app`, the tool prints the paths of the Wii runtime and packed disc, or the Wii U native executable.
- App bundles are signed locally and depend on installed Homebrew libraries. Keep all bundles, disc images, generated code and logs private.

### Wii

Supply a Wii RVZ, ISO or WBFS file, or an extracted disc with `sys/main.dol`, `sys/boot.bin`, `sys/fst.bin` and `tmd.bin`. The first disc extraction uses nodtool from PATH or downloads a pinned, checksum-verified copy. The Wii bundle includes the packed game. Use `--sideways` when the game uses a sideways remote. It seeds `controllers.ini` only for a new profile. For New Super Mario Bros. Wii, use the arrows to move, 2 to start or jump, 1 to run and Q to shake.

The [Wii backend](../backends/wii/INTEGRATION.md) includes the World 1 texture matrix fix. It retains upstream's [licence](../backends/wii/LICENSE) and [credits](../backends/wii/CREDITS.md).

### Wii U

Supply an extracted game folder with one RPX in `code/`, or explicitly select that RPX. Keep the original game directory in place. The app reads it from the recorded absolute path on launch. If you move the dump, repackage with the new path. The generic profile is the default. Select a matching profile with `--config configs/tphd-eu-v81.toml` for example. Profiles can require an exact title and revision. The [existing Wii U tools](wiiu-build.md) remain available.

A normal build translates all selected program blocks. For development only, `--only-functions pcs.txt` limits native translation to functions containing listed hex guest addresses, one per line. Other code uses the interpreter. A partial build has its own cache and cannot replace the full build.

## Build output and saves

Builds go under `build/dual/wii/` or `build/dual/wiiu/`. The Wii cache key includes all disc bytes, including modified assets. The Wii U cache key covers the RPX, profile and any function list. The tool refuses concurrent writers for the same output tree. Keep the input separate from the output. Both platforms use fresh per-game profiles under `~/Library/Application Support/nWiiURecomp/`, with `Wii/<disc-id>/` and `WiiU/<RPX-hash-prefix>/` respectively. App names do not select saves. See `latest.log` there if the app exits.

To test with a separate save directory, launch the appropriate bundle directly.

```sh
WII_RECOMP_USER_DIR="$(mktemp -d)" WII_RECOMP_MUTE=1 "$HOME/Applications/My Wii Game.app/Contents/MacOS/Launch"
NWIIU_USER_DIR="$(mktemp -d)" SDL_AUDIODRIVER=dummy "$HOME/Applications/My Wii U Game.app/Contents/MacOS/Launch"
```

## Verification

Run offline checks from the repository root.

```sh
python3 -I -B tools/test_native_build.py
(cd backends/wii/test && python3 -B -m unittest test_recomp_add_game test_recomp_extract_disc test_recomp_disc test_recomp_decode test_recomp_translate test_recomp_modules)
```

Successful compilation alone does not establish playability. The local checks on 12 December 2026 covered the following cases.

| Input | Result |
|---|---|
| New Super Mario Bros. Wii, SMNE01 USA revision 2 RVZ | Built a local app and reached the World 1-1 map with the terrain lighting fix. |
| Small Wii U test RPX | Full translation and 25,000 instructions on the bounded loop fixture. |
| Mario Party 10, partial translation | The entry function was translated with `--only-functions`. Startup passed the MEM2 heap overlap and stopped after 326,755 guest instructions at `nn_fp:Initialize__Q2_2nn2fpFv`. The separate title development branch has additional runtime changes. |
| ISO and WBFS | Synthetic format checks only. |

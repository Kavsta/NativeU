# Build Wii and Wii U games on macOS

Run the same command from the NativeU root for either platform. The tool reads the input header and selects the in-tree Wii or Wii U compiler. Each backend supplies its own PowerPC translation, graphics, input and operating system code. There is no second repository to clone.

## Build time

Allow about **20–35 minutes** for a first Color Splash build on an M4 Mac with 16 GB of memory. From starting the builder to producing the app, EU v0 took **21 minutes 37 seconds** and USA v16 took **26 minutes 44 seconds**. The USA build used seven parallel jobs. This estimate excludes installing dependencies and preparing shaders at first launch. Wii titles use a different compiler, and other games can take more or less time.

The longest step is usually compiling thousands of generated C++ files. The `[completed/total]` counter restarts for each build stage, and files take different amounts of time. Keep `build/dual/` for faster rebuilds. Small changes can reuse existing objects, while a new game revision or different compiler settings can require a full build. To play again, open the existing app.

## Setup

Install Xcode command line tools and Homebrew. Use Python 3.11 or later.

```sh
brew install python cmake ninja pkgconf openssl@3 zlib zstd shaderc sdl3 glfw molten-vk vulkan-loader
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

### Build with nu

`tools/nulauncher/nu` is an optional front end (macOS, Python 3.11+, standard library only). It runs `native_build.py` as a child process for titles with a manifest under `tools/nulauncher/titles/`, and links nothing from it.

```sh
tools/nulauncher/nu titles                                   # titles, platforms and Mac status
tools/nulauncher/nu inspect --game "/path/to/dump"           # what the dump is; nothing is built
tools/nulauncher/nu plan  yoshi --target mac --game "/path/to/dump"
tools/nulauncher/nu build yoshi --target mac --game "/path/to/dump" [--update "/path/to/update"] [--events]
tools/nulauncher/nu status yoshi
tools/nulauncher/nu clean  yoshi --dry-run
```

- Outputs, logs and the packaged app go under `$NU_HOME` (default `~/Library/Application Support/nulauncher`), never inside a Git work tree.
- `nu` builds a copy of the committed `HEAD`. Uncommitted changes are not built, and the result says so.
- Key files and `keys` folders are refused. A dump that still needs decrypting is not a supported input.
- `--events` writes one JSON object per line for a UI. Exit codes are listed in the [nu README](../tools/nulauncher/README.md#exit-codes).
- `nu run` prints the launch command. It does not launch the app yet.

Run its tests with `python3 -m pytest -q tools/nulauncher/tests`.

### Wii

Supply a Wii RVZ, ISO or WBFS file, or an extracted disc with `sys/main.dol`, `sys/boot.bin`, `sys/fst.bin` and `tmd.bin`. The first disc extraction uses nodtool from PATH or downloads a pinned, checksum-verified copy. The Wii bundle includes the packed game. Use `--sideways` when the game uses a sideways remote. It seeds `controllers.ini` only for a new profile. For New Super Mario Bros. Wii, use the arrows to move, 2 to start or jump, 1 to run and Q to shake.

The [Wii backend](../backends/wii/INTEGRATION.md) includes the World 1 texture matrix fix. It retains upstream's [licence](../backends/wii/LICENSE) and [credits](../backends/wii/CREDITS.md).

### Wii Metal

Install `shaderc` and `spirv-cross` with Homebrew before building. Launch the generated executable with `WII_RECOMP_RENDERER=metal` to opt in. Vulkan remains the default where available. A new app creates its cache directories on first launch and keeps translated shaders in `metal-msl.bin`. Set `WII_RECOMP_PACE_LOG=1` to compare guest, queued and displayed frames. The [Wii runtime guide](../backends/wii/recomp/README.md) covers window placement and replay testing.

For the separate Horizon cross-build, see [Switch 1](switch.md).

### Wii U

Supply an extracted game folder with one RPX in `code/`, or explicitly select that RPX. Keep the original game directory in place. The app reads it from the recorded absolute path on launch. If you move the dump, repackage with the new path. The builder recognises the listed Mario Party 10, Paper Mario: Color Splash, Wind Waker HD and Twilight Princess HD revisions automatically. Other games use the generic profile unless you specify `--config`. Profiles can require an exact title and revision. The [existing Wii U tools](wiiu-build.md) remain available.

For a separate extracted update, point the input at the base RPX and pass the update folder with `--update`. Repeat `--update` to offer multiple versions; the builder selects the newest matching version and rejects unrelated IDs, duplicate update versions and versions older than the base. It checks `code/app.xml` title identity and hexadecimal `title_version` against the metadata title ID and decimal version. The original folders stay untouched. The effective view is staged under `build/dual/wiiu/updates/` using APFS `clonefile` when available and ordinary file copies as a fallback. Keep the build tree with the app, since the staged RPX and assets are its input. `--inspect` validates the selection without staging the view.

```sh
python3 tools/native_build.py "/path/to/base/code/game.rpx" --update "/path/to/update" --inspect
python3 tools/native_build.py "/path/to/base/code/game.rpx" --update "/path/to/update-v144" --update "/path/to/update-v288" --app "$HOME/Applications/My Wii U Game.app"
```

A normal build translates all selected program blocks. For development only, `--only-functions pcs.txt` limits native translation to functions containing listed hex guest addresses, one per line. Other code uses the interpreter. A partial build has its own cache and cannot replace the full build.

On Apple silicon, the Wii U generator can read two adjacent floats together in blocks with at least 16 paired multiplies or multiply-adds. This applies to full and partial builds, including the Mario Party 10 profile. Eligibility depends on the PowerPC instructions in each block. The [shared load helper](../nWiiURuntime/include/runtime/ppc_pairs.h) checks the current GQR0 load format and uses the normal guest memory checks. Single-lane, quantized, updating and callback-backed reads retain the original path. Stores and arithmetic keep their existing semantics. Rebuild the native program to use the change. Existing apps and saves are unaffected.

Use `--wiiu-fast` with `--app` to try the [Wii U performance preset and measurement guide](wiiu-performance.md). It uses a separate build directory. Rebuild the app to pick up launcher or renderer changes. The shared fast launcher honours guest DOT4 scaling and clamping by default, except for the two Twilight Princess HD v81 profiles. If you use a [local shader recipe](wiiu-performance.md#preparing-a-local-shader-recipe), verify it with the updated settings before launch. Packaged Wii U launchers clear inherited shader tracing, shader dumps, GPU draw tracing and automatic A/Start presses. Set `NWIIU_KEEP_DIAGNOSTICS=1` when intentionally running with those flags.

#### Paper Mario: Color Splash

The builder selects `color-splash.toml` for EU v0 and `color-splash-us-v16.toml` for USA v16. Both use `color-splash-fast`. Keep the original game folders in place and choose different app names if you build both. EU v0 prepares the bundled first-visit pipelines. USA v16 compiles shaders on demand each session with disk caching disabled. See [controls, saves and shader checks](games/color-splash.md).

```sh
python3 tools/native_build.py "/path/to/Color Splash" --inspect
python3 tools/native_build.py "/path/to/Color Splash" --app "$HOME/Applications/Color Splash.app"
```

For EU v0 only, add `--splash-extended` to the app command to bundle the larger catalog and its matching prewarm priorities. Use a new app path. The [two catalog options](games/color-splash.md#extended-eu-catalog) share the EU save directory and have separate default shader cache directories.

#### Twilight Princess HD

Use the complete v81 game folder. The US opening test used the standard native build with the optional SPIRV-Tools optimiser available at configure time.

```sh
brew install spirv-tools spirv-headers
GAME="/path/to/complete/Twilight Princess HD"
python3 tools/native_build.py "$GAME" --inspect
python3 tools/native_build.py "$GAME" --app "$HOME/Applications/Twilight Princess HD.app"
```

Check for `tphd-us-v81.toml` or `tphd-eu-v81.toml` in the inspection output. The US and EU executables share a SHA-256. Their title IDs distinguish the regions and keep saves separate. The builder checks `meta/meta.xml` and `code/app.xml` for conflicting IDs. A metadata-free RPX requires an explicit regional config such as `--config configs/tphd-us-v81.toml`. The game still needs its content directory, including `Shaders.pack.gz`.

The app includes the profile and pipeline metadata. First launch compiles shaders locally and can take about a minute. See the [test results and troubleshooting notes](games/tphd-bringup.md).

### Regional releases

Run the inspector on the complete game directory before building. When using an update, pass the same update arguments to both commands.

```sh
python3 tools/native_build.py "$GAME" --update "$UPDATE" --inspect
python3 tools/native_build.py "$GAME" --update "$UPDATE" --app "$HOME/Applications/My Game.app"
```

The inspector reports the base title ID, product code, region mask, versions, effective RPX hash, selected runtime and profile, console defaults and save key. `Contents/Resources/release.json` in a new app records the release used to build it. A successful inspection confirms the input and selection only. See [compatibility](compatibility.md) for gameplay testing.

| Release | Selection |
| --- | --- |
| Twilight Princess HD USA and Europe v81 | The executables are identical. The title ID chooses the profile and save folder. |
| Color Splash USA v16 | The US executable has its own decompression hook and uses on-demand shaders. |
| Color Splash Europe v0 and Wind Waker HD Europe v0 | The matching executable enables the title's address-specific decompressor and packaged shader data. Different executable revisions of those IDs require a compatible config. |
| Mario Party 10 USA | A matching executable can use the compatibility runtime. Conflicting title metadata prevents this selection. |
| Dr. Luigi USA v0 | The generic runtime uses the known US settings. |
| Other releases | A generic profile is available when no required hook is known. Regional detection alone does not verify a game's compatibility. |

The builder checks the identifiers in `meta/meta.xml` and `code/app.xml`, including the decimal menu version and hexadecimal app version. The [variant registry](../tools/wiiu_region.py) supplies verified release constraints. When a generic game allows several retail regions, the builder prefers Europe, then the US, then Japan. With no mask it checks known title IDs and product-code hints before falling back to Europe. Unsupported masks without a recognised retail bit stop the build. A product-code hint never enables a hook. A new regional edition needs a separate profile only when special code or settings are necessary. Verify executable and module revisions, localised assets, mods, save reload and cold and warm pipeline counts before reporting compatibility. Never transfer hard-coded addresses solely because two releases have similar names.

**Console settings.** Japan defaults to Japanese. Other supported regions default to English. The country ID keeps its independent default of 49. To select a language the game contains, set a package default or override it for a single launch.

```sh
python3 tools/native_build.py "$GAME" --language fr --app "$HOME/Applications/Game FR.app"
NWIIU_SYSTEM_LANGUAGE=1 "$HOME/Applications/Game FR.app/Contents/MacOS/Launch"
```

| Builder option | Launch override | Choices |
| --- | --- | --- |
| `--system-region` | `NWIIU_SYSTEM_REGION` | `jpn` (1), `usa` (2), `eur` (4) |
| `--language` | `NWIIU_SYSTEM_LANGUAGE` | `ja` (0), `en` (1), `fr` (2), `de` (3), `it` (4), `es` (5), `zh-Hans` (6), `ko` (7), `nl` (8), `pt` (9), `ru` (10), `zh-Hant` (11) |
| `--country-id` | `NWIIU_COUNTRY_ID` | Decimal 1–255 |

Valid launch overrides take precedence over the packaged defaults. A console override cannot supply missing assets, change the executable profile, convert mods or redirect saves. Stick to settings supported by the game. The same rules apply to the shared and Mario Party 10 app launchers. Direct runner launches read console settings from the environment and mounted metadata.

**Wii discs.** For an extracted Wii disc, inspection reports its six-character disc ID, disc number, revision, console area and DOL hash. ISO and RVZ headers can identify the release before extraction. WBFS identification completes when the disc is extracted. Wii saves remain keyed by disc ID, with separate native and shader caches for different revisions and DOLs.

### Wii U archives

For a decrypted ZArchive file, install `zstd` with Homebrew and keep the archive in place after building.

```sh
python3 tools/native_build.py "/path/to/game.wua" --inspect
python3 tools/native_build.py "/path/to/game.wua" --app "$HOME/Applications/My Wii U Game.app"
build/dual/wua/nwiiu_wua info "/path/to/game.wua"
build/dual/wua/nwiiu_wua verify "/path/to/game.wua"
```

The normal build compiles the archive helper automatically. With the helper installed under `build/dual/wua/` or specified by `WUA_TOOL`, `--inspect` reads both layers and hashes the selected RPX without extracting it. Without the helper the inspector reports only the archive footer. To enable inspection before the first game build, run the following commands.

```sh
cmake -S . -B build/dual/wua -G Ninja -DNWIIU_WUA=ON -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix)" -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)"
cmake --build build/dual/wua --target nwiiu_wua
```

The selected title and executable determine the profile. Matching base title IDs in a folder and an archive share the default user directory. Use a separate `NWIIU_USER_DIR` for experiments.

The reader overlays the matching update on the base game. DLC can appear in the archive listing but is not mounted as base content. Archives containing different base titles require `NWIIU_WUA_TITLE` to identify the base directory, for example `000500001f600b00_v0`. Use `NWIIU_WUA_RPX` to select a specific executable when needed. The reader rejects duplicate versions, orphan updates and updates older than the selected base. The launcher records the selected base, update (including its absence) and executable hash. Rebuild after changing those inputs.

Content streams from the archive. The helper's `extract-rpx` command caches the executable under `~/Library/Caches/nwiiu-wua` by default on macOS. Set `NWIIU_WUA_CACHE` to an absolute path to override it. The full MP10 profile also uses `extract-code` to cache matching RPL modules and metadata.

When a profile has a shader list and scanning is enabled, the runtime scans the selected WUA in place on first launch. It reads matching update files before base files. The standalone `nwiiu_shader_scan` tool also accepts a WUA path as `--title-root`. See [shader preparation](games/bringup-shader-list.md#scanning-a-wua).

To create a WUA from your own decrypted folders, use a separate ZArchive CLI and the built helper. The packer verifies the archive and compares each member with the source using SHA-256 before publishing the output.

```sh
tools/wiiu_pack_wua.sh --zarchive /path/to/zarchive --wua-tool build/dual/wua/nwiiu_wua \
  "/path/to/new.wua" "/path/to/base" "/path/to/update"
```

The packer uses `code/app.xml` to identify an update layer whose `meta/meta.xml` still carries the base title ID. It validates matching base/update IDs and the hexadecimal app version against the decimal metadata version, then writes the update under the `0005000E` title prefix so the runtime can overlay it. Existing meta-only WUA folders remain supported.

The [vendored ZArchive reader](../nWiiURuntime/third_party/zarchive/README-nwiiu.txt) includes local validation fixes. It uses the MIT-0 license and a public-domain SHA-256 implementation. Tests use synthetic archives. Retail WUA gameplay remains unverified.

### Mario Party 10 (USA)

Install the additional Metal dependency with `brew install spirv-cross`. Use a complete extracted title with its update applied or a decrypted WUA with the same base and update, including the RPLs and content. The builder checks the RPX against [the pinned US revision](../configs/mario-party-10-us.toml). An explicit custom config overrides automatic selection.

```sh
python3 tools/native_build.py "/path/to/merged title" --inspect
python3 tools/native_build.py "/path/to/merged title" --app "$HOME/Applications/Mario Party 10.app"
```

The full build uses the [MP10 profile](../profiles/mp10/README.md). Partial builds use the shared runtime. The profile maps arrows to the Wii Remote D-pad, Space or Return to A, Escape to B, P to Plus and 1/2 to the numbered buttons. Try Right on the title screen, then use A to confirm. Move the mouse over the game window to point.

### Profiling Wii U modules

Both Wii U executors share the aligned native entry lookup. The fast memory
backend can fetch an aligned instruction from a resident page that has execute
permission throughout. Partial pages, traced memory and callback memory keep
the checked path. Patches remain visible on the next fetch.

For development, [rpl_profile.py](../tools/rpl_profile.py) proposes additional
module ranges from two private inputs captured from the same loaded image.
The first has one hexadecimal address and big-endian instruction word per
line. Mark relocations and imports with `rel ADDRESS` or `imp ADDRESS`.
The second contains `STEP WINDOW HEX_PC HITS` lines from an instrumented
interpreter. Ordinary swap timing logs do not contain these records.

```sh
python3 tools/rpl_profile.py --base "$TEXT_BASE" --size "$TEXT_SIZE" \
  --words "$LOCAL_WORDS" --trace "$LOCAL_TRACE" --existing "$BASE_PROFILE" \
  > "$PRIVATE_DIR/additions.hot"
```

Use byte addresses and sizes in decimal or with a `0x` prefix. Repeat
`--existing` for each earlier range list. Output rows contain a hexadecimal
offset relative to the text segment and a decimal instruction count.
Keep the observations and generated code private. Verify additions with
the native generator, interpreter parity tests and a matched scene replay.
The module loader and profile selection remain title-specific. The MP10
profile uses the shared straight-line range helper and verifies the module
digest, live code and execution budget before running the new entries.

## Build output and saves

New Wii U packages use the base title ID from the game metadata, the selected WUA layer or a matching known release. Matching updates share the base title’s user folder. An unidentified standalone RPX uses a hash-based folder. Different regional title IDs have independent saves. The default Wii U shader cache separates title ID, executable hash and effective version. Existing apps and user folders stay in place. To continue a previous save, set `NWIIU_USER_DIR` to the existing per-game directory containing `saves/`. Check the game and territory first. The builder never moves or merges saves. Folder launchers check the RPX and both metadata files, including their absence, before accessing saves. Rebuild after changing any of them.

Builds go under `build/dual/wii/` or `build/dual/wiiu/`. The Wii cache key includes all disc bytes, including modified assets. The Wii U cache key covers the RPX, profile and any function list. The tool refuses concurrent writers for the same output tree. Keep the input separate from the output. Both platforms use fresh per-game profiles under `~/Library/Application Support/nWiiURecomp/`, with `Wii/<disc-id>/` and `WiiU/title-<base-title-id>/` respectively. App names do not select saves. See `latest.log` there if the app exits.

To test with a separate save directory, launch the appropriate bundle directly.

```sh
WII_RECOMP_USER_DIR="$(mktemp -d)" WII_RECOMP_MUTE=1 "$HOME/Applications/My Wii Game.app/Contents/MacOS/Launch"
NWIIU_USER_DIR="$(mktemp -d)" SDL_AUDIODRIVER=dummy "$HOME/Applications/My Wii U Game.app/Contents/MacOS/Launch"
```

### Local Wii U diagnostics

Use these options only on isolated test runs. A new user directory keeps tests separate from existing play data.

- `NWIIU_COUNTRY_ID` accepts a decimal console country ID from 1 through 255. The default is 49 (US). `NWIIU_SYSTEM_REGION` separately selects the system region for retail system titles. Use 1 for Japan, 2 for North America or 4 for Europe. Changing these settings does not install system data or connect a network account.
- `NWIIU_SAVE_JOURNAL=1` enables experimental account save transactions. Always give this mode a dedicated, private save root. On first open the runtime seeds a workspace from any existing slot there. A successful quota flush publishes a generation under `.nwiiu-save-journal`. Rollback discards changes since that flush. After a publication error, close the process and reopen the journal before trying again. Keep the entire directory including hidden files. The original slot does not receive the journaled changes. Do not alternate modes in the same directory. The default direct-write mode does not support transactional rollback.
- `NWIIU_SYSTEM_TITLES` selects an optional absolute path to a private, read-only copy of your own Wii U system title tree. Point it at the directory containing `<high-id>/<low-id>/content/`. Each ID is eight hexadecimal digits. The runtime only reads regular files. It never installs or downloads system resources.
- `NWIIU_PRIVATE_SHARED_DATA=1` lets a guest open files inside precreated `.nwiiu-private-shared/<high-id>/<low-id>/user/common/` subdirectories of its private save root. Provision only the empty subdirectories needed for the test. This experimental mount is per game. It bypasses the account journal and does not support shared quota flush. Never point it at a live console or emulator save directory. Use private host-owned trees for both options and keep them unchanged while the game is running. Links and traversal are rejected at lookup time.
- `NWIIU_TEXTURE_VALUE=1` is an experimental option for the generic synchronous renderer. It preserves the GX2 texture descriptor for each shader stage and slot when a game reuses temporary memory before drawing. Image data stays in guest memory. Leave this option off for asynchronous capture or threaded rendering. Use `NWIIU_TEXTURE_BIND_TRACE=1` only for short diagnostics because it logs each non-null bind.
- `NWIIU_FAST_DISPATCH=1` enables an experimental native dispatch loop in the MP10 profile. Leave it unset for the reference path. Compare identical scenes with matching focus and shader cache state. Diagnostic profiles and frame dumps can change timing.

## Verification

See the [game compatibility list](compatibility.md) for current results by title, region and revision.

Run offline checks from the repository root.

```sh
python3 -I -B tools/test_native_build.py
(cd backends/wii/test && python3 -B -m unittest test_recomp_add_game test_recomp_extract_disc test_recomp_disc test_recomp_decode test_recomp_translate test_recomp_modules)
```

The following checks describe the 12 December 2026 builds. Later performance trials are recorded in the [Wii U performance guide](wiiu-performance.md).

| Input | Result |
|---|---|
| New Super Mario Bros. Wii, SMNE01 USA revision 2 RVZ | Built a local app and reached the World 1 map with the terrain lighting fix. A separate level test recorded movement, jumps and coin pickups in 1-1. |
| Small Wii U test RPX | Built the loop fixture from a synthetic WUA. Archive and extracted RPX runs stopped at 25,000 instructions with identical logs and zero native fallbacks. |
| Mario Party 10, shared runtime | The entry-only build passed the former Friends stop at 326,755 guest instructions and reached the 500,000-instruction test limit. Offline initialization and shutdown only. |
| Mario Party 10, US full profile | The local app reached Mushroom Park using virtual Wii Remote input. A second bounded run skipped early GPU rendering through swap 3599 and verified Mario’s dice roll, train movement, Mini Star pickup and handoff to Luigi’s CPU turn by swap 7,200. The generator reproduced all 4,565 source shards and the registry. This verification reused matching compiled guest objects and rebuilt the host, launcher and runtime. The Mushroom Park welcome frame now shows the announcer with a blue-and-white cap. Board rendering still falls short of 60 FPS and the first use of new shaders can stall. Full matches, online play and all minigames remain unverified. |
| ISO and WBFS | Synthetic format checks only. |

# Paper Mario: Color Splash on Apple silicon

Use the [shared app builder](../dual-native-build.md#paper-mario-color-splash) with your own extracted EU v0 or USA v16 game or [decrypted WUA](../dual-native-build.md#wii-u-archives). Keep the game folder at its original location. If macOS signing reports Finder metadata in a synced directory, choose a new app path under a local folder such as `~/Applications`. The resulting app contains the recompiled runner, configuration and, for EU v0, shader metadata. Game assets stay in the original folder.

For Switch 1, see the [independent EU handheld build](../../backends/switch-pmcs/) or the [shared Switch runtime](../switch.md). The independent build can use the EU first-visit metadata with [local shader conversion](../../backends/switch-pmcs/docs/PMCS-HANDHELD.md#private-shader-conversion). The [single-screen player](../../backends/switch-pmcs/docs/PLAYER.md) and [Red District measurements](../../backends/switch-pmcs/docs/FOUNTAIN.md) cover the independent Switch backend. The Mac results below apply only to Apple silicon.

## Revision and defaults

- [EU v0](../../configs/color-splash.toml) uses title ID `000500001F600B00`. [USA v16](../../configs/color-splash-us-v16.toml) uses `000500001F600A00`. Both profiles pin the SHA-256 of `code/main.rpx`. The same LZ11 loop starts at `0x0233C76C` in EU and `0x0233C690` in USA. The app checks the extracted RPX again on launch.
- The default build enables block chaining, batch accounting and the lean guard. The app selects `color-splash-fast`, Metal, 30 FPS pacing, wall-clock audio and native movie playback. Normal use requires no extra flags. Even with `--wiiu-fast`, the launcher keeps this title’s shader settings to preserve pipeline identities.
- The launcher opens the GamePad in the corner. Use **GamePad** to change layouts and a mouse or trackpad for touch. Tap Tab (keyboard) or hold the right stick click for 2 s (controller) to pop the GamePad up to 80 % over the TV picture for battle cards and Cutout tracing; the same again puts it back. **Controls → Configure…** rebinds keys or a controller. **Audio → Mute** controls sound during play. Default keys are Space for A, Return for B, T for X, Y for Y, WASD for the left stick, IJKL for the right stick and arrows for the D-pad.
- Existing SplashComp bindings come from `~/Library/Application Support/nWiiURecomp/splash-controls.ini`. The launcher also checks for `controllers.txt` and `dsu-server.txt` in that directory. Explicit `NWIIU_INPUT_CONFIG`, `NWIIU_CONTROLLER_MAPPINGS` and `NWIIU_DSU_SERVER` settings take precedence.

## Saves and first launch

Each edition writes `latest.log` and `saves/` under `~/Library/Application Support/nWiiURecomp/WiiU/` in its own directory.

- USA v16 uses `title-000500001f600a00/`. It ships without a pipeline catalog and disables prewarming and the runtime's disk shader cache. New effects can hitch on first use each session.
- EU v0 uses `title-000500001f600b00/` and keeps its executable-specific cache in `shaders/`.

The standalone SplashComp save stays in its original location. To test privately, set `NWIIU_USER_DIR` to a new absolute directory and `NWIIU_INPUT_CONFIG` to a private file before invoking `Contents/MacOS/Launch`. To continue an existing playthrough, quit both apps and copy the desired save’s `slot-1` into an empty `saves/` folder.

The default EU [catalog](../../configs/color-splash) comes from [SplashComp 21dc817](https://github.com/Kavsta/SplashComp/tree/21dc817/configs/color-splash). It preserves the first-visit release introduced in [53da7ab](https://github.com/Kavsta/SplashComp/commit/53da7ab). It contains 1,337 pipeline records, 337 shader signatures and 10 register variants. The earlier mixed-save list and priority file are excluded. First launch scans the local game files and compiles for the local GPU. Paint progress lives in the save. Unseen effects and routes may still compile additional pipelines.

## Extended EU catalog

For EU v0, you can opt into [computerguy526’s expanded catalog](https://github.com/computerguy526/NativeU/pull/2). It adds 392 records from earlier captures to the 1,337 first-visit records. This combined set has 355 signatures and 11 register variants. The accompanying `.nwpr` file prioritises a subset when a matching save is present. A New Game prepares the full list, so the first launch can take longer.

```sh
python3 tools/native_build.py "/path/to/Color Splash.wua" --splash-extended \
  --app "$HOME/Applications/Color Splash Extended.app"
```

Omit `--splash-extended` for the first-visit build. The builder rejects the flag for other titles and revisions. The EU apps share saves. Their default shader caches are separate, with an `-extended` suffix for the larger catalog. An explicit `NWIIU_SHADER_CACHE_DIR` overrides this separation. Neither catalog changes paint progress.

### Testing a private save copy

With the game closed, work from a private copy of `data00.bin`. Run the checks below and replace `ROOM_FROM_LIST` with a room printed by `list`. Choose a new output path outside the live save folder.

```sh
python3 tools/pm_save_warp.py check /path/to/copy/data00.bin
python3 tools/pm_save_warp.py list /path/to/copy/data00.bin
python3 tools/pm_save_warp.py warp /path/to/copy/data00.bin --map ROOM_FROM_LIST --out /path/to/new/data00.bin
```

The editor verifies the checksum, checks the room table and refuses to overwrite existing files. A room entry alone cannot guarantee a valid entrance or matching story state.

## Verification

The builder tests check the revision, metadata hashes, packaged resources and environment overrides. The runtime tests check canonical pipeline identities, signatures, variants, controller presets and optional module loading. For a recorded EU v0 run use the empty allowlist with both gates. The zero-live-compile gates do not apply to USA v16.

```sh
python3 -B tools/test_native_build.py
bash tools/pm_shadergate.sh prepare color-splash "/path/to/private/latest.log"
bash tools/pm_shadergate.sh game color-splash "/path/to/private/latest.log"
```

Use `NWIIU_KEEP_DIAGNOSTICS=1` only for deliberate scripted app tests. The repository's [Port Prisma smoke specification](../../configs/color-splash/smoke.tsv) requires a local checkpoint and local reference frames. No save, frame dump or compiled Metal cache is included.

### Local checks on 19 December 2026

The Apple silicon app used an extracted EU v0 dump, private saves and dummy audio. The final cold and warm runs used identical scripted input through swap 1,960. Both showed the map, the Blue District save block and unpainted areas on the gate, steps and paving. Both shader gates passed with the empty allowlist.

| Early-save replay | Preparation | Built / listed | Live translations / pipelines / async |
| --- | ---: | ---: | ---: |
| Empty application cache | 9.58 s | 1,337 / 1,337 | 0 / 0 / 0 |
| Reused application cache | 0.31 s | 1,337 / 1,337 | 0 / 0 / 0 |

With captures disabled, a repeat from an empty app cache averaged 29.52 FPS over swaps 720–1,960 and 29.92 FPS in the settled Blue District section (1,650–1,960). A roughly 630 ms loading pause near swap 700 remained across runs. A 663 ms outlier at swap 1,200 in a capture run did not repeat with captures off. Shader counts alone do not measure frame pacing.

The shared renderer uses RGBA8 placeholders for inactive color attachments. Older captures kept the original bound formats. Prewarm now matches the live formats and ignores stale blend state only on explicitly masked slots. The journal retains the source record identity to prevent duplicates on the next launch. Active slots and packed depth bias retain their values.

An earlier integration build also completed a New Game preview through swap 1,880 without live compiles. A separate, completed-save Ruddy Road fixture verified selection, brown hammer card paint, flick and attack. That diagnostic run added six live translations and 24 pipelines and exposed duplicate warm records before the journal fix. Its cache and save were isolated and excluded from the catalog. The final build has not been verified through that entire battle, a full playthrough, a WUA launch, physical controller input or audible playback.

### Regional settings check

The EU v0 release opened the English title assets for a New Game preview through swap 1,880. The same app launched with `NWIIU_SYSTEM_LANGUAGE=2` opened the French assets and loaded a private Blue District checkpoint through swap 1,960. Both runs prepared all 1,337 first-visit pipelines with zero unresolved records and zero live compiles. The French run reused the English cache. Both runs were muted. These checks establish language switching within EU v0.

The USA v16 app rendered the English title screen with `BootBg.USA_en`, accepted the scripted input and opened the intro movie and Port Prisma assets. The muted private run reached the same swap 1,880 endpoint as the EU New Game check. It compiled 67 pipelines on demand and logged 52 shader stalls totalling 10.27 seconds. The runtime wrote no shader cache. This check covers the opening only. US gameplay and save reload remain unverified.

The Japanese edition remains unverified. See [regional settings](../dual-native-build.md#regional-releases).

## Optional modules and attribution

`NWIIU_CAFE_LIBS` points to a local directory of compatible Wii U RPL modules. They are linked in filename order. The game or a compatible bootstrap must acquire each module by name. Code patches and content packs must match the selected region and executable revision. Leave the variable unset for normal play.

The profile, shader metadata, launcher settings, input behavior, smoke route and CafeLibs work draw on [SplashComp](https://github.com/Kavsta/SplashComp). Credit to Volodymyr Vovchok / BlackLine Interactive, computerguy526, Kavsta and contributors. The [upstream license](../../configs/color-splash/LICENSE) is included in the app as `Contents/Resources/SplashComp-LICENSE.txt`.

### Extended catalog checks reported by the contributor on 20 December 2026 (Mac mini M6)

An EU v0 `.wua` (RPX SHA-256 matched the profile) ran the 1,729-record list with the tiered-prewarm sidecar. The New Game start matched the earlier line frame for frame (title screen, intro movie, rain scene, fireplace, Mario and Peach), and the title screen matched the reference title-loop video. The Port Prisma pad route from a private save reached the map through swap 1,960 with the same pictures as the previous line. Differences were animation phase only.

| Run | Prepare | Pipelines built / listed | Live (translate / pipeline / async) |
| --- | ---: | ---: | ---: |
| New Game, empty cache (no save: tiering off) | 19.1 s | 1,729 / 1,729 | 0 / 0 / 0 |
| Route, empty cache (tiered: 142 first-tier pipelines ready after 0.9 s) | 1.6 s hold, 5.8 s total | 1,729 / 1,729 | 0 / 0 / 0 |
| Route, warm cache | 0.06 s | 1,729 / 1,729 | 0 / 0 / 0 |

Speed (route, swaps 600-1,960, warm, A-B-A against the previous line, same cache and save): previous line 34.61 and 34.63 ms mean frame time, 5.8 ms render thread busy, 132 live pipelines (66 stalls, 3.3 s); this line 33.86 ms mean, 3.3 ms render thread busy, 0 live. All three runs held the 30 FPS cap with p95 33.4 ms; the worst frame was the known 0.5 s load pause near swap 700. The previous line could not prepare a `.wua` (its first-launch scan needs a folder), so its live count is a property of that path, not of the list. Audio captured through the dummy output carried the same voice sources and comparable levels in both builds. Not covered here: a full playthrough, audible playback, a physical controller.

# Paper Mario: Color Splash on Apple silicon

Use the [shared app builder](../dual-native-build.md#paper-mario-color-splash) with your own extracted EU v0 game. Keep the game folder at its original location. If macOS signing reports Finder metadata in a synced directory, choose a new app path under a local folder such as `~/Applications`. The resulting app contains the recompiled runner, configuration and shader metadata. Game assets stay in the original folder.

## Revision and defaults

- EU title ID `000500001F600B00`, version 0. The [profile](../../configs/color-splash.toml) pins the SHA-256 of `code/main.rpx` because its LZ11 hook uses fixed instruction addresses. A different revision needs separate validation. The app checks the extracted RPX again on launch.
- The default build enables block chaining, batch accounting and the lean guard. The app selects `color-splash-fast`, Metal, 30 FPS pacing, wall-clock audio, native movie playback and shader prewarming. Normal use requires no extra flags. Even with `--wiiu-fast`, the launcher keeps this title’s shader settings to preserve pipeline identities.
- The launcher opens the GamePad in the corner. Use **GamePad** to change layouts and a mouse or trackpad for touch. **Controls → Configure…** rebinds keys or a controller. **Audio → Mute** controls sound during play. Default keys are Space for A, Return for B, T for X, Y for Y, WASD for the left stick, IJKL for the right stick and arrows for the D-pad.
- Existing SplashComp bindings come from `~/Library/Application Support/nWiiURecomp/splash-controls.ini`. The launcher also checks for `controllers.txt` and `dsu-server.txt` in that directory. Explicit `NWIIU_INPUT_CONFIG`, `NWIIU_CONTROLLER_MAPPINGS` and `NWIIU_DSU_SERVER` settings take precedence.

## Saves and first launch

The app uses `~/Library/Application Support/nWiiURecomp/WiiU/title-000500001f600b00/`. It writes `latest.log`, the `saves/` directory and the executable-specific `shaders/` cache there. The standalone SplashComp save stays in its original location. To test privately, set `NWIIU_USER_DIR` to a new absolute directory and `NWIIU_INPUT_CONFIG` to a private file before invoking `Contents/MacOS/Launch`. To continue an existing playthrough, quit both apps and copy the desired save’s `slot-1` into an empty `saves/` folder.

The [catalog](../../configs/color-splash) comes from [SplashComp 21dc817](https://github.com/Kavsta/SplashComp/tree/21dc817/configs/color-splash). It preserves the first-visit release introduced in [53da7ab](https://github.com/Kavsta/SplashComp/commit/53da7ab). It contains 1,337 pipeline records, 337 shader signatures and 10 register variants. The earlier mixed-save list and priority file are excluded. First launch scans the local game files and compiles for the local GPU. Paint progress lives in the save. Unseen effects and routes may still compile additional pipelines.

## Verification

The builder tests check the revision, metadata hashes, packaged resources and environment overrides. The runtime tests check canonical pipeline identities, signatures, variants, controller presets and optional module loading. For a recorded run use the empty allowlist with both gates.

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

The EU v0 release opened the English title assets for a New Game preview through swap 1,880. The same app launched with `NWIIU_SYSTEM_LANGUAGE=2` opened the French assets and loaded a private Blue District checkpoint through swap 1,960. Both runs prepared all 1,337 first-visit pipelines with zero unresolved records and zero live compiles. The French run reused the English cache. Both runs were muted. These checks establish language switching within EU v0. US and Japanese editions still need independent verification. See [regional settings](../dual-native-build.md#regional-releases).

## Optional modules and attribution

`NWIIU_CAFE_LIBS` points to a local directory of compatible Wii U RPL modules. They are linked in filename order. The game or a compatible bootstrap must acquire each module by name. Module loading alone does not convert US code patches or content packs for this EU executable. Leave the variable unset for normal play.

The profile, shader metadata, launcher settings, input behavior, smoke route and CafeLibs work draw on [SplashComp](https://github.com/Kavsta/SplashComp). Credit to Volodymyr Vovchok / BlackLine Interactive, computerguy526, Kavsta and contributors. The [upstream license](../../configs/color-splash/LICENSE) is included in the app as `Contents/Resources/SplashComp-LICENSE.txt`.

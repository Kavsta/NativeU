# Game compatibility

[WiiURecompMac](../README.md) · [Build guide](dual-native-build.md) · [Wii U performance](wiiu-performance.md)

**Updated 15 December 2026** · [Wii](#wii) · [Wii U](#wii-u) · [Related projects](#related-projects) · [Report a result](#report-a-result)

Each entry records the furthest point demonstrated for that version. **Playable** and **Gameplay** mean controls worked during play. **Opening** means the game reached its intro or initial controls. **Startup only** means there is still a blocker before play. No entry certifies a complete playthrough. Unlisted games have no documented result here.

## Wii

| Game and edition | Status | What worked and what remains |
| --- | --- | --- |
| **New Super Mario Bros. Wii** · USA rev. 2 · `SMNE01` | Gameplay | The RVZ build reached the World 1 map and entered 1-1. Mario moved, jumped onto blocks and collected coins. Level completion, multiplayer and later worlds are unverified. |

Build with [`--sideways`](dual-native-build.md#wii) for this game. Use the arrows to move, **2** to jump, **1** to run and **Q** to shake. The bundled Wii backend includes a [terrain lighting fix](../backends/wii/INTEGRATION.md) for World 1.

The builder also accepts ISO, WBFS and extracted discs. ISO and WBFS have passed synthetic format checks. The gameplay result above is specific to RVZ.

## Wii U

| Game and edition | Status | What worked and what remains |
| --- | --- | --- |
| **Dr. Luigi** · USA v0 | Gameplay | Operation L, one player, Classic reached Game Over. TV and GamePad images matched. A warm 720p sample averaged **59.94 FPS** over 290 frame intervals. Audio, save reload and other modes remain unverified. |
| **Mario Party 10** · USA · `WUP-P-ABAE` | Gameplay | Virtual Wii Remote input worked in Mushroom Park. A replay verified the dice roll, train movement, Mini Star pickup and handoff to the CPU. Loading hitches and dips below 60 FPS remain. Full matches and the complete minigame roster remain unverified. |
| **Nintendo Land** · USA v32 | Gameplay | Scripted touch input cleared two gates in Yoshi’s Fruit Cart. [Follow-up tests](nintendo-land.md#graphics-and-pipeline-verification) verified the Mii faces and measured **59.65 FPS** in a Gate 1 sample. The plaza and picker ran more slowly. Hitches and jagged shadows remain. Other attractions are unverified. |
| **[Paper Mario: Color Splash](https://github.com/Kavsta/SplashComp)** · EU v0 | Gameplay · separate build | [SplashComp](https://github.com/Kavsta/SplashComp) reached the world map, Port Prisma and a Ruddy Road card battle. A full playthrough remains unverified. |
| **Splatoon** · USA v288 | Tutorial | USA v16 with the [v288 folder update](dual-native-build.md) reached the skate park in the offline tutorial. Scripted motion, aiming, both sticks and squid transformation worked. The Metal register optimisation in the [generic fast launcher](wiiu-performance.md#threaded-rendering-with-the-generic-fast-launcher) resolved black patches in character selection and the skin-tone preview on the tested Mac. In a [manual test](wiiu-performance.md#splatoon-usa-v288), no ink appeared on the ground or wall. Squid movement was slow and the wall climb blocked progress. Frame drops persist. Plaza and checkpoint reload remain unverified. |
| **The Legend of Zelda: The Wind Waker HD** · EU v0 | Opening | The profile author reached the Outset opening, HUD and initial control. Some text shows placeholder glyphs. Leaving the house remains unverified. |
| **The Legend of Zelda: Twilight Princess HD** · EU v81 | Opening | The profile author reached controller selection, name entry and the opening cutscene. Some tall grass is missing. |
| **The Legend of Zelda: Twilight Princess HD** · USA v81 | **Playable** | [Opening through Ordon Spring](games/tphd-bringup.md). Scripted Pro Controller input moved Link, rotated the camera, opened items and started dialogue. Sampled gameplay ran near the native 30 FPS target on M4. Ordon Village entry, save reload and later progression remain unverified. |

### Choosing a Wii U build

- **Dr. Luigi** uses the shared runtime. Try [`--wiiu-fast`](wiiu-performance.md) with `--app` for the tested US executable. The [measurements](wiiu-performance.md#dr-luigi-us-findings-14-december-2026) used a private save and muted audio.
- **Mario Party 10** requires `spirv-cross` and the [matching US executable](../configs/mario-party-10-us.toml). The full builder selects the [Metal profile](../profiles/mp10/README.md) automatically. Follow the [setup and virtual Wii Remote instructions](dual-native-build.md#mario-party-10-usa). The [board replay](dual-native-build.md#verification) skipped early rendering for part of the test. [Performance trials](wiiu-performance.md) measured short scenes on development builds.
- **Nintendo Land** was tested on an Apple silicon development build with private system data, scripted touch and motion, and interpreter fallback. See the [test setup and known issues](nintendo-land.md) before comparing a default build.
- **Paper Mario: Color Splash** uses a separate build. Follow the [SplashComp macOS build guide](https://github.com/Kavsta/SplashComp/blob/main/docs/building/macos.md). WiiURecompMac does not yet include its game profile or first-visit shader catalog.
- **The Wind Waker HD** uses [`--config configs/wwhd-eu-v0.toml`](../configs/wwhd-eu-v0.toml) and `NWIIU_PROFILE=wwhd-fast` at launch. See the [profile notes](games/wwhd-bringup.md).
- **Twilight Princess HD** v81 uses [USA](../configs/tphd-us-v81.toml) or [EU](../configs/tphd-eu-v81.toml) settings. The [builder](dual-native-build.md#twilight-princess-hd) checks the title ID as well as the shared executable hash. Install SPIRV-Tools before building the US version.

The Zelda profiles check the executable revision. Match the region and update before building. For [decrypted WUA archives](dual-native-build.md#wii-u-archives), synthetic archive and execution tests passed. Retail WUA gameplay remains unverified.

## Related projects

The [bundled Wii backend](../backends/wii/INTEGRATION.md) also documents these **upstream** tests. They have not been reproduced with this project's Apple silicon app builder.

- **Wii Fit Plus** — [first-time setup and Body Test](../backends/wii/recomp/tools/autoplay/games/RFPE01/setup.py), with a benchmark on an Intel Mac.
- **Mario Kart Wii** — menus and return to the Wii Menu, plus a [Luigi Circuit test script](../backends/wii/recomp/tools/autoplay/games/RMCE01/race.py). The [upstream roadmap](../backends/wii/ROADMAP.md) still lists race performance as open.
- **The Last Story** — used for [upstream regression checks](../backends/wii/docs/native_ios.md). The available notes give no gameplay milestone.

## Report a result

[Open an issue](https://github.com/Kavsta/WiiURecompMac/issues/new) with the game, region, update version, input format, Git commit, Mac model, macOS version and build flags. Describe the last working scene and the first failure. For FPS reports, include the scene, resolution and whether the shader cache was warm. Share only short, redacted logs. Keep dumps, keys, generated game code and save files private.

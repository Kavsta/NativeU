# Game compatibility

[NativeU](../README.md) · [Build guide](dual-native-build.md) · [Wii U performance](wiiu-performance.md)

**Updated 29 December 2026** · [Wii](#wii) · [Wii U](#wii-u) · [Related projects](#related-projects) · [Report a result](#report-a-result)

These results cover macOS. [Switch 1 development](switch.md) has separate validation requirements. Each entry records the furthest point demonstrated for that version. **Playable** and **Gameplay** mean controls worked during play. **Opening** means the game reached its intro or initial controls. **Startup only** means there is still a blocker before play. No entry certifies a complete playthrough. Unlisted games have no documented result here.

The [December integration](handoff/december-integration.md) updates Yoshi’s pipeline list and adds Switch diagnostics. [Color Splash EU handheld measurements](switch-color-splash.md#physical-title-screen-measurements) cover the title sequence. The [imported Switch sources](../backends/switch-swhd/) include a separate Woolly World build option. Its hardware gameplay is unverified here. The [independent Switch 1 backend](../backends/switch-pmcs/) also reached Port Prisma dialogue and movement on hardware with the EU v0 dump. [Handheld results and open issues](../backends/switch-pmcs/docs/PMCS-HANDHELD.md#physical-results) cover the opening route only. The macOS milestones below remain unchanged.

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
| **Kirby and the Rainbow Curse** · USA v16 | Gameplay | A private save reloaded in Green Valley. Scripted GamePad taps moved Kirby and continuous drags drew rainbow ropes in 1-1. The [fast build](wiiu-performance.md#kirby-and-the-rainbow-curse-usa-v16) prepares 163 known pipelines locally and uses MetalFX for the TV image. Loading can pause audio. Later levels and post-level saves remain unverified. |
| **Mario Party 10** · USA · `WUP-P-ABAE` | Gameplay | Virtual Wii Remote input worked in Mushroom Park. A replay verified the dice roll, train movement, Mini Star pickup and handoff to the CPU. Loading hitches and dips below 60 FPS remain. Full matches and the complete minigame roster remain unverified. |
| **Nintendo Land** · USA v32 | Gameplay | Scripted touch input cleared two gates in Yoshi’s Fruit Cart. [Follow-up tests](nintendo-land.md#graphics-and-pipeline-verification) verified the Mii faces and measured **59.65 FPS** in a Gate 1 sample. The plaza and picker ran more slowly. Hitches and jagged shadows remain. Other attractions are unverified. |
| **[Paper Mario: Color Splash](games/color-splash.md)** · EU v0 | Gameplay | The shared app reached Port Prisma and the Blue District. Cold and warm early-save runs prepared 1,337 pipelines with zero live compiles. A separate Ruddy Road replay verified a GamePad card attack. With the [optional expanded list](games/color-splash.md#extended-eu-catalog) (1,729 pipelines, tiered prewarm), the contributor’s EU `.wua` test showed the title screen, the New Game intro movie, and the Port Prisma map route with 0 live compiles cold and warm (average 29.5 FPS under the 30 FPS cap). Full playthrough unverified. |
| **[Paper Mario: Color Splash](games/color-splash.md)** · USA v16 | Opening | The shared app rendered the English title screen and started the New Game intro. Shaders compile on demand each session. Gameplay and save reload remain unverified. |
| **[Sonic Boom: Rise of Lyric](games/sonic-boom.md)** · USA v16 | Gameplay | Scripted controls reached the first chest in Lyric’s Tomb. The bridge averaged 23.3 FPS against a 30 FPS target. Lighting, stalls, audio and save reload checks remain open. |
| **Splatoon** · USA v288 | Offline Plaza control verified | USA v16 with the [v288 update](dual-native-build.md) and [experimental Metal settings](wiiu-performance.md#splatoon-usa-v288). Ink, swimming, wall climbs, crates, the final Super Jump, News and saved Plaza movement worked. Y recentered the camera after reload. [Matched heavy runs](splatoon-firing.md#moving-fire-and-guest-cpu-time) measured **48.70–49.43 FPS** moving and firing. An earlier Plaza run averaged **29.97 FPS**. Visual defects, frame drops and loading hitches remain. Physical motion controls, audio playback, battles and online play are unverified. |
| **The Legend of Zelda: The Wind Waker HD** · EU v0 | Gameplay | The [contributor’s route](games/wwhd-bringup.md#eu-gameplay-checks) went from New Game, name entry and the storybook through the Outset cutscenes to Link under control on the lookout. A chapter-3 save sailed the Great Sea. Both ran with **zero live shader compiles** using the 12,875-pipeline list. The route averaged **30.0 FPS** and the sea held the 30 FPS cap (Apple M6, Metal, `wwhd-fast` profile). Missing cast shadows, a more saturated sky and some placeholder glyphs remain. Later islands and dungeons are unverified. |
| **The Legend of Zelda: Twilight Princess HD** · EU v81 | Gameplay | The [EU profile author](games/tphd-bringup.md#european-v81-bring-up-notes) reached first control in Ordon. In addition, 23 community saves loaded and played about two minutes each. Every run had **zero live shader compiles** with the 1,831-pipeline list and held the 30 FPS cap (Apple M6, Metal). Some tall grass and light shafts are missing. Long play sessions are unverified. |
| **The Legend of Zelda: Twilight Princess HD** · USA v81 | **Playable** | [Opening through Ordon Spring](games/tphd-bringup.md). Scripted Pro Controller input moved Link, rotated the camera, opened items and started dialogue. Sampled gameplay ran near the native 30 FPS target on M4. Ordon Village entry, save reload and later progression remain unverified. |
| **[Yoshi’s Woolly World](games/yoshi.md)** · EU v16 | Gameplay | Contributor tests reached Craft Island and World 1-1 with stick movement. Map seams and respawn stalls remain. Physical controller and full progression checks are pending. |

### Choosing a Wii U build

- **Dr. Luigi** uses the shared runtime. Try [`--wiiu-fast`](wiiu-performance.md) with `--app` for the tested US executable. The [measurements](wiiu-performance.md#dr-luigi-us-findings-14-december-2026) used a private save and muted audio.
- **Mario Party 10** requires `spirv-cross` and the [matching US executable](../configs/mario-party-10-us.toml). The full builder selects the [Metal profile](../profiles/mp10/README.md) automatically. Follow the [setup and virtual Wii Remote instructions](dual-native-build.md#mario-party-10-usa). The [board replay](dual-native-build.md#verification) skipped early rendering for part of the test. [Performance trials](wiiu-performance.md) measured short scenes on development builds.
- **Nintendo Land** was tested on an Apple silicon development build with private system data, scripted touch and motion, and interpreter fallback. See the [test setup and known issues](nintendo-land.md) before comparing a default build.
- **Paper Mario: Color Splash** auto-selects the [EU v0 or USA v16 profile](games/color-splash.md) from the executable. Use the standard app builder with the complete game folder.
- **The Wind Waker HD** uses [`--config configs/wwhd-eu-v0.toml`](../configs/wwhd-eu-v0.toml) and `NWIIU_PROFILE=wwhd-fast` at launch. See the [profile notes](games/wwhd-bringup.md).
- **Twilight Princess HD** v81 uses [USA](../configs/tphd-us-v81.toml) or [EU](../configs/tphd-eu-v81.toml) settings. The [builder](dual-native-build.md#twilight-princess-hd) checks the title ID as well as the shared executable hash. Install SPIRV-Tools before building the US version.

The Zelda profiles check the executable revision. Match the region and update before building. For [decrypted WUA archives](dual-native-build.md#wii-u-archives), synthetic archive and execution tests passed. The EU Color Splash route above also ran from a retail WUA. Coverage varies by game and revision.

## Related projects

The [bundled Wii backend](../backends/wii/INTEGRATION.md) also documents these **upstream** tests. They have not been reproduced with this project's Apple silicon app builder.

- **Wii Fit Plus** — [first-time setup and Body Test](../backends/wii/recomp/tools/autoplay/games/RFPE01/setup.py), with a benchmark on an Intel Mac.
- **Mario Kart Wii** — menus and return to the Wii Menu, plus a [Luigi Circuit test script](../backends/wii/recomp/tools/autoplay/games/RMCE01/race.py). The [upstream roadmap](../backends/wii/ROADMAP.md) still lists race performance as open.
- **The Last Story** — used for [upstream regression checks](../backends/wii/docs/native_ios.md). The available notes give no gameplay milestone.

## Report a result

[Open an issue](https://github.com/Kavsta/NativeU/issues/new) with the game, region, update version, input format, Git commit, Mac model, macOS version and build flags. Describe the last working scene and the first failure. For FPS reports, include the scene, resolution and whether the shader cache was warm. Share only short, redacted logs. Keep dumps, keys, generated game code and save files private.

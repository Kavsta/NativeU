# Game compatibility

[NativeU](../README.md) · [Build guide](dual-native-build.md) · [Wii U performance](wiiu-performance.md)

**Updated 1 January 2027** · [Wii](#wii) · [Wii U](#wii-u) · [Related projects](#related-projects) · [Report a result](#report-a-result)

These results cover macOS. [Switch 1 development](switch.md) has separate validation requirements. Each entry records the furthest point demonstrated for that version. **Playable** and **Gameplay** mean controls worked during play. **Opening** means the game reached its intro or initial controls. **Startup only** means there is still a blocker before play. No entry certifies a complete playthrough. Unlisted games have no documented result here.

The [December integration](handoff/december-integration.md) updates Yoshi’s pipeline list and adds Switch diagnostics. The [shared Switch runtime](switch-color-splash.md#physical-title-screen-measurements) and [independent Switch backend](../backends/switch-pmcs/) have separate results. On Switch 1, the EU opening reached Port Prisma with sound. Fixed 720p reached 30 FPS during early movement. The [January hardware comparison](../backends/switch-pmcs/docs/FOUNTAIN-RETEST.md#january-2-2027--best-0101-handheld-clock-comparison) measured 23.25–23.27 FPS at the Red District fountain with a 307.2 MHz GPU and 23.42–23.59 FPS at 384 MHz. The [single-screen player](../backends/switch-pmcs/docs/PLAYER.md) retains separate physical battle-testing requirements. Woolly World hardware gameplay remains unverified here.

## Wii

| Game and edition | Status | What worked and what remains |
| --- | --- | --- |
| **New Super Mario Bros. Wii** · USA rev. 2 · `SMNE01` | Gameplay | The RVZ build reached the World 1 map and entered 1-1. Mario moved, jumped onto blocks and collected coins. Level completion, multiplayer and later worlds are unverified. |
| **[Sonic and the Black Knight](games/sonic-black-knight.md)** · USA rev. 0 · `RENE8P` | Gameplay | Native Metal cleared the first Misty Lake mission and reloaded a player profile. The published runtime completed the full opening naturally and a focused movement/jump route averaged 30 FPS. General MEM2 dispatch fixed interpreted movie code; asynchronous trace export removed a diagnostic stall. A local viewport/scissor-origin correction removes the captured water streaking with distortion preserved. Local Metal EFB sampling/coverage fixes reduce redundant readback flushes; no full-frame speedup is established. Residual copy/readback hitches, uneven display timing, menu defects, sword gestures and completed-mission saves remain open. Switch hardware is separate and remains around 10 FPS. |

Build with [`--sideways`](dual-native-build.md#wii) for this game. Use the arrows to move, **2** to jump, **1** to run and **Q** to shake. The bundled Wii backend includes a [terrain lighting fix](../backends/wii/INTEGRATION.md) for World 1.

For the separate Switch target, see the [SMNE01 setup](../configs/wii-smne01/) and [Ryujinx results](../backends/wii/docs/switch.md#new-super-mario-bros-wii-usa-revision-2). The macOS rating above does not establish Switch hardware performance.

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

## Switch 1 cross-builds

These results use the separate Switch backend and do not change the macOS compatibility entries above.

| Game and backend | Verified scope | Performance and limits |
|---|---|---|
| **[Color Splash EU v0](../backends/switch-pmcs/)** · independent Switch backend | Opening movie with audio and fixed Port Prisma lab route on hardware; standalone player title boot in Ryujinx with native and dynamic profiles | Native 720p fountain: 25.69 FPS at verified stock clocks with the optional copy worker, versus 23.91 FPS without it. Two 63-second samples at 1,581 MHz CPU / 384 MHz GPU each averaged 29.97 FPS, p95 36.29–36.37 ms. [Measurements and clock ownership](../backends/switch-pmcs/docs/CPU-SUBMISSION.md). The 30 FPS result is clock-dependent and scene-specific. Full-game progression, docked performance and the updated physical player remain unverified. |

## Related projects

The [bundled Wii backend](../backends/wii/INTEGRATION.md) also documents these **upstream** tests. They have not been reproduced with this project's Apple silicon app builder.

- **Wii Fit Plus** — [first-time setup and Body Test](../backends/wii/recomp/tools/autoplay/games/RFPE01/setup.py), with a benchmark on an Intel Mac.
- **Mario Kart Wii** — menus and return to the Wii Menu, plus a [Luigi Circuit test script](../backends/wii/recomp/tools/autoplay/games/RMCE01/race.py). The [upstream roadmap](../backends/wii/ROADMAP.md) still lists race performance as open.
- **The Last Story** — used for [upstream regression checks](../backends/wii/docs/native_ios.md). The available notes give no gameplay milestone.

## Report a result

[Open an issue](https://github.com/Kavsta/NativeU/issues/new) with the game, region, update version, input format, Git commit, Mac model, macOS version and build flags. Describe the last working scene and the first failure. For FPS reports, include the scene, resolution and whether the shader cache was warm. Share only short, redacted logs. Keep dumps, keys, generated game code and save files private.

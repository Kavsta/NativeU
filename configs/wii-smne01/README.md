# New Super Mario Bros. Wii on Switch 1

Experimental profile for a privately extracted USA revision 2 disc (SMNE01). See the [Wii build and shader guide](../../backends/wii/docs/switch.md). The profile contains no game content.

From the Wii backend directory, with the variables from that guide and an empty private output directory for this title, translate without another game's hooks.

```sh
python3 recomp/translate/emit.py "$DOL" "$GEN" --all-code --virtual-bluetooth
python3 recomp/translate/swhd_wii.py "$DOL" "$GEN" --swhd "$SWHD"
cmake -S platform/switch -B build-smne01 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  -DNATIVEU_WII_GENERATED="$GEN" -DNATIVEU_WII_NAME=smne01 -DNATIVEU_WII_DISPLAY_NAME="NativeU - New Super Mario Bros. Wii" \
  -DNATIVEU_WII_ROOT=sdmc:/nativeu-smne01 -DNATIVEU_WII_BASE_REG=ON -DNATIVEU_WII_HIDDEN=ON
ninja -C build-smne01
```

Keep the NRO under `switch/smne01/`. Place the two profile files in `nativeu-smne01/` at the SD root alongside your own `disc.cpak`, all numbered parts and `shaders.dkp`. Keep the runtime's saves and title data in that private directory. To upgrade, back up that directory first. Do not copy an emulator save over an existing player save.

The controller is a sideways Wii Remote. Use the D-pad or left stick to move, A or B for Wii 2 (start, confirm, jump), Y or X for Wii 1 (run), and R or ZR to shake. Plus pauses. The profile leaves frame skipping and clock changes off. It contains no timed exit or scripted input.

For diagnostics use a separate root and a dev build. Compare the title, World 1 map and 1-1 separately. Collect missing shader texts and recipes even when a fallback makes the screen visible. Rebuild the shader pack for the same scale, check both skipped draws and fallback counts, then verify terrain, HUD and character colours. A shader collection run without draws cannot establish gameplay speed.

### Switch 1 observations, World 1

At stock handheld clocks, a 165-second scripted route with a private save showed the following medians of five-second sampling windows. Match by scene and draw count because a timed route can move through the level differently at different speeds. These figures are indicative, not per-frame percentiles.

| Workload | Default FPS | Experimental FPS | GPU ms, default → experiment | GX busy ms, default → experiment |
|---|---:|---:|---:|---:|
| Map, 10,900–11,700 draws | 20.0 | 26.6 | 29.91 → 11.41 | 35.56 → 30.18 |
| 1-1, 2,200–2,300 draws | 47.4 | 48.4 | 10.92 → 10.91 | 11.66 → 11.71 |

The opt-in `NATIVEU_WII_BATCH_STRIPS=1` groups compatible strips with primitive restart and increases vertex ring capacity. Both changes were enabled together. GPU and CPU work overlap. The graphics thread alone still exceeds the 16.67 ms map budget. A return visit fell to 20 FPS. The level samples overlap substantially and do not establish an improvement.

Leave this option off in the player. Hardware captures showed incorrect blue nodes on a return visit with the original renderer. The castle door changed between black and green even with accelerated hashing, fast decoding, the texture worker and GPU-only copies disabled together. This diagnostic forced heavy readbacks and is unsuitable for play. Purple nodes were also reported. Check repeated visits and moving footage on hardware, even if the emulator looks correct.

A later 1-1 run exposed eight skipped draws with the initial 566-entry pack. Adding the captured recipe and its stand-in yielded 568 entries locally. The expanded pack completed a Ryujinx route without skips, but has not been checked on Switch. The door defect appeared before the skipped draws.

See the [developer handoff](HANDOFF.md) for the latest hardware results, unresolved colour defects and next experiments.

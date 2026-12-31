# New Super Mario Bros. Wii on Switch 1

Experimental profile for a privately extracted USA revision 2 disc (SMNE01). See the [Wii build and shader guide](../../backends/wii/docs/switch.md). The profile contains no game content.

From the Wii backend directory, with the variables from that guide and an empty private output directory for this title, translate without another game's hooks.

```sh
python3 recomp/translate/emit.py "$DOL" "$GEN" --all-code --virtual-bluetooth
python3 recomp/translate/swhd_wii.py "$DOL" "$GEN" --swhd "$SWHD"
cmake -S platform/switch -B build-smne01 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  -DNX_WII_GENERATED="$GEN" -DNX_WII_NAME=smne01 \
  -DNX_WII_ROOT=sdmc:/nativeu-smne01 -DNX_WII_BASE_REG=ON -DNX_WII_HIDDEN=ON
ninja -C build-smne01
```

Keep the NRO under `switch/smne01/`. Place the two profile files in `nativeu-smne01/` at the SD root alongside your own `disc.cpak`, all numbered parts and `shaders.dkp`. Keep the runtime's saves and title data in that private directory. To upgrade, back up that directory first. Do not copy an emulator save over an existing player save.

The controller is a sideways Wii Remote. Use the D-pad or left stick to move, A or B for Wii 2 (start, confirm, jump), Y or X for Wii 1 (run), and R or ZR to shake. Plus pauses. The profile leaves frame skipping and clock changes off. It contains no timed exit or scripted input.

For diagnostics use a separate root and a dev build. Compare the title, World 1 map and 1-1 separately. Collect missing shader texts and recipes even when a fallback makes the screen visible. Rebuild the shader pack for the same scale, check both skipped draws and fallback counts, then verify terrain, HUD and character colours. A shader collection run without draws cannot establish gameplay speed.

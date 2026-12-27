# Using the tool

Open it with **`WiiU-nx.bat`**. The sections are on the left; the bottom bar always shows what is running, with
**Cancel** and **Show log**. During a build it shows the step (**Step 3 of 5**, say), the time so far and, when the step
can tell, the time left in it, and whether this is the game's **first build** (the longest: several
minutes, most of them its shaders') or one **again** (only what changed: much quicker). The log, with every detail, opens by itself only if something
fails. The language (English or Spanish) is in **Settings**.

## 1. Home: requirements

![Home](images/en-home.png)

The list shows what is ready and what is missing: Python, devkitPro (devkitA64), libnx and switch-tools, switch-mesa
(OpenGL), deko3d and uam (they come with WiiU-nx as sources), a C++ compiler for this PC (g++, which the *Fast* build method needs and which makes the deko3d
shaders; **Install the Switch packages** adds it to devkitPro's shell), and the optional items (hacBrewPack and `prod.keys` for the NSP forwarder, your WiiU keys for encrypted
dumps). Each row says **Required**, **Recommended** or **Optional**, by what **Game** has chosen. A build goes on without a
recommended item, but a game can lose something: switch-ffmpeg gives a port its AAC sound (some games' voices are
silent without it), and the WiiU system files are what a game that uses the shared font or Miis needs to build and start. Of the rest: ounce-devkit is required only for a
Switch 2 port, deko3d and uam only for a Switch port with deko3d, and the PC's g++ for the *Fast* method or deko3d. uam2 is
always optional: without it a Switch 2 console compiles the game's shaders while you play. Optional items are only needed for what their row says. Use the button on a row to fix it, then
**Check again**.

### WiiU system files

Some games read files from the WiiU itself, not from their dump: the **shared font**, the **Mii data** and the
**bad-word list** (title folders `0004009b` and `000400db` of the console's internal memory). No game dump has them,
so they come from **your own WiiU**, once:

- **The GodMode9 script** (easiest, on a WiiU with custom firmware):
  1. Put the WiiU's SD card in the PC and press **GodMode9 script to a WiiU SD card…** on the **WiiU system files** row;
     choose the card. It saves `WiiU-nx system files.gm9` in its `gm9/scripts` folder (it's also in `tools/switch/`, in
     English and Spanish, to copy by hand).
  2. On the WiiU, hold **START** while it turns on (GodMode9), press **HOME**, choose **Scripts...** and the script.
     It only reads: it copies the `0004009b` and `000400db` folders and your `boot9.bin` to `gm9/out/WiiU-nx`.
  3. Back on the PC, press **Import from folder…** and choose that `WiiU-nx` folder.
- **GodMode9 by hand**: open `[1:] SYSNAND CTRNAND` → `title`, copy the `0004009b` and `000400db` folders to the
  SD card (Copy, not Move), and put your `boot9.bin` next to them (`[M:] MEMORY VIRTUAL`; they are encrypted and the
  tool opens them with it).
- **Azahar**: *File > Set Up System Files* with the Artic Setup Tool on your WiiU; then choose Azahar's user folder.

Then press **Import from folder…** on the **WiiU system files** row, if you haven't yet. The tool keeps them in `games/system_archives`
and copies them into every game it builds (`WiiU-nx/games/<name>/system_archives/` on the card).

Without them:

- A game whose code names one that's missing (the Mii data, the bad-word list) **doesn't build**: the tool stops at
  the start and says which folder of your WiiU has it.
- A game that seems to ask for the shared font gets a **WARNING** line at the start and again at the end of the build.
- On the console, a game that stops for lack of one says so: *"This game asked for … from your WiiU (system archive …),
  which its build doesn't have"*. Import the files and build it again.

## 2. Game: build a port

![Game](images/en-game.png)

1. **Choose dump…** (`.WiiU`, `.cci`, `.cia`), or an already extracted folder. Name, publisher, icon and title ID come
   from the dump.
2. **Short name:** used for the NRO and its folders (lowercase letters, digits, `_`).
3. **Update, DLC and mods:** found automatically when they sit next to the dump; otherwise **Choose…**. See
   [Mods and texture packs](mods-and-textures.md).
4. **Console:** Switch or Switch 2. **Renderer** (Switch): *Both* (recommended: one NRO; it starts with deko3d, the
   fastest, and OpenGL is there for a game that has problems with it), *deko3d* or *OpenGL*.
   **Start screen:** what the screen before the game shows, its *3D banner* or its *icon*. Both go to the card, and the
   game's own menu changes it later.
5. **Build.** The steps and the percentage show at the bottom.

The result is a folder ready for the card, with `switch/` and `WiiU-nx/`. A second build of the same game, or of another
game, is much faster: everything already compiled is reused.

Build time depends mostly on the CPU: more cores, faster builds (all cores are used by default).

**Build method:** *Fast*, the default, makes the game's code in seconds. The two earlier ones, *Direct AArch64* (`--a64` without the
window) and *gcc* (`--gcc`), stay as options and are much slower: minutes the first time for a small game, an hour or more for the
largest ones with *gcc*. Choose one only if a game crashes or does not build with *Fast*.

**Crashed on the console?** If a game closes by itself while you play, it may have reached code the translation did not
find. The game notes that address on the SD card. This button reads the note through the connection chosen in **Console**
and adds it to the game; then **Build** (a few minutes: only what changed is compiled) and **Send port** again. With the
SD card in the PC, **Build** reads it by itself. See [When something goes wrong](troubleshooting.md).

**Add to queue** instead of **Build** lines up several games: each keeps the options it had when added. **At the same
time** builds more than one at once: faster on a strong PC, but on a modest one it can slow everything down or run out of
memory.

## 3. Console: send the port

![Console](images/en-console.png)

Choose the connection (see [Sending to the console](sending.md)), **Test connection**, then **Send port**. The
game appears in the Homebrew Menu. Open it in application mode (hold R while opening a game) for all the memory.

The **NSP forwarder** puts the game in the HOME menu with the name and icon of the port you built, your own title and picture
included (**Advanced** in Game). After changing them, build the game again and then make the NSP.

**Saves on the console:** each game has 9 save slots, chosen in the console's start screen options. Here you can back a slot up to
this PC, restore a backup, copy one slot into another, or delete one. Replacing or deleting backs the slot up first.
Close the game on the console before you do: a running game writes its save again.

## SD games

![SD games](images/en-card.png)

The games on a console's card, or on the card in this PC: the ones built here and the ones Toronja Loader plays straight from their
`.WiiU` or `.cia`. **Find games** lists them with what each has. On each one: add cheats, mods, texture packs or a `layouts.txt`
(**Add file…**, **Add folder…**), send your layouts, turn the included 16:9 on or off, and turn a mod on or off. A Toronja Loader
game also has **Shaders**, which compiles on this PC the shaders its files show. Nothing is built. See
[Mods and texture packs](mods-and-textures.md).

## 4. Layouts: your own screen layouts

![Layouts](images/en-layouts.png)

Every game has eight layouts, among them Stacked (the top above the bottom) and two for the console held upright. Here you draw more: add top and bottom screens (a screen can be there more than once), drag
them, drag a corner to change the size, or use **In a row**, **In a column**, **In a grid** and the centre buttons. The
ticked layouts go with every game you build; **Send layouts** puts them into the games already on the console, with no
build. More in [Screen layouts](layouts.md), also on the **16:9** switch and the patches it is for.

## 5. Textures: texture packs

![Textures](images/en-textures.png)

Send texture packs to the console and turn them on or off per game, without rebuilding. Details in
[Mods and texture packs](mods-and-textures.md#texture-packs-no-rebuild).

## 6. Shaders: share them between your consoles

![Shaders](images/en-shaders.png)

Export a game's shaders from a console, and import them into your other console of the same kind; or compile here the
ones a game asked for and didn't have yet. Details in [Sharing shaders](shaders.md).

## 7. Settings

![Settings](images/en-settings.png)

Paths (devkitPro, games, work folder, your WiiU keys, `prod.keys`, hacBrewPack), language, theme, and the defaults
(console, renderer). Keys stay where they are: they are only read locally and are never copied or uploaded.

## Without the window

Everything the window does can be done with `tools/switch/build_switch.py`; see the
[Switch port reference](../port/switch/README.md) (Spanish).

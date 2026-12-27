# Mods and texture packs

A port is the game's code already translated and compiled. That decides where each kind of mod goes:

| Kind of mod | Files | Where it goes | Rebuild? |
|---|---|---|---|
| **Texture pack** | `tex1_*.png`, `pack.json` (Citra/Azahar format) | The card, from the **Textures** section | No |
| **RomFS mod** (models, text, sounds, textures inside the game's files) | a `romfs/` folder | Built in from the **Game** section, or the card's `WiiU-nx/mods/<title ID>/romfs/` | Not needed on the card |
| **RomFS patch** | `romfs_ext/<path>.ips` or `.bps` (Citra/Azahar format) | Built in from the **Game** section, or the card's `WiiU-nx/mods/<title ID>/romfs_ext/` | Not needed on the card |
| **Data patch** | a `code.ips` or `code.bps` that changes only the game's data, or the numbers with decimals its code loads | The card's `WiiU-nx/mods/<title ID>/exefs/`, or built in | Not needed on the card |
| **Code mod** | `code.bin`, `code.ips`, `code.bps`, `exheader.bin` | Built in from the **Game** section | **Yes** |
| Luma plugin | `.3gx` | Not supported: it changes the game in memory while it runs | — |
| **Cheats** | Gateway / Action Replay codes, a `.txt` | The card's `WiiU-nx/cheats/<title ID>.txt` | No |

> [!IMPORTANT]
> **Anything that changes the game's instructions must be added when the port is built.** The code on the console is
> already recompiled, so a patch to the original instructions has nothing to apply to. Add the mod in the **Game** section
> and build again. A code patch on the card that changes them is left out, and the log says so.

## The easy way: the games on the card (no rebuild)

![The games on the card](images/en-card.png)

**SD games** lists every game on a console's card, or on the card in this PC, whoever put it there: the ones built here, and the
ones **Toronja Loader** (the homebrew that opens any game with no PC) plays straight from their `.WiiU` or `.cia` (in `WiiU-nx/roms`,
`roms/WiiU`, `roms/nWiiU`, `WiiU`, `cias`, or a folder of yours in `WiiU-nx/folders.txt`). Both keep their things in the same folders of
the card, so what the tool sends works for either.

1. Choose the connection and press **Find games**. Each game shows what it already has.
2. On the game, **Add file…** or **Add folder…**: cheats (`.txt`), a `layouts.txt`, or a mod or texture pack (`.zip`, `.7z`, `.rar`,
   or its folder). The tool sees what it is and puts it where the game looks for it. One made for another game is refused.
3. **My layouts** sends the ones ticked in **Layouts**.
4. **16:9** turns the included patch on or off, in the games that have one, with its two layouts.
5. **Shaders**, on a Toronja Loader game: every shader its files show is compiled on this PC and added to the game's pack on the
   card, as a port built here carries them ([Sharing shaders](shaders.md#a-toronja-loader-games-shaders)).

| | Built here | Toronja Loader's |
|---|---|---|
| Cheats, textures, layouts | Yes | Yes |
| Mods of the game's files | Yes | Yes |
| Mods that change the game's code | Only data and numbers; the rest is built in from **Game** | Yes: the console translates the game again |
| 16:9 | If the patch only changes numbers; else in **Game** | Yes: Toronja Loader puts the patch in itself, and it is on unless you turn it off |
| Shaders compiled on the PC | From its build | **Shaders**, whenever you like |
| Turning a mod off | Take it out of `WiiU-nx/mods/<title ID>/` | Click its name |

The same from a command line: `python tools/switch/card_games.py <card, ftp://host:port or ttx://host:port>` (with no more words it
lists the games; `--help` says the rest).

## Texture packs (no rebuild)

![Textures section](images/en-textures.png)

1. Open **Textures** and choose the connection to the console (SD card, FTP, Toronja Transfer or local folder).
2. **File…** (`.zip`, `.7z`, `.rar`) or **Folder…** to choose the pack.
3. The tool reads it:
   - If the pack names its game (a folder named with the 16-digit title ID), it says which game it is for.
   - If it doesn't, it asks you to **choose the game** (or type its title ID).
   - If the mod also contains code, exheader or RomFS parts, a red box explains that those parts must be built in,
     with an **Add to the build** button.
4. Give the pack a name and **Send to the console**. With **Turn it on when done** checked, it is enabled right away.

In **On the console**, **Read the console** lists every game's packs:

- **Turn on** moves a stored pack into the game's folder. The pack that was on goes back to storage.
- **Turn off** moves the active pack back to storage.
- **Delete** removes a stored pack from the card.

Close the game before changing packs. Texture packs need the OpenGL (GPU) renderer.

### Folders on the card

```
sdmc:/WiiU-nx-mods/<TITLE ID>/<pack name>/   packs sent from the PC, waiting
sdmc:/WiiU-nx/textures/<TITLE ID>/           the pack that is on (the folder the game reads)
sdmc:/WiiU-nx/textures/<TITLE ID>/.WiiUnx-pack  the active pack's name, so it can go back to storage
```

One pack is on per game, as in Citra. A pack you copied by hand into `WiiU-nx/textures/<TITLE ID>/` shows as
"set by hand"; turning it off stores it as `pack-anterior`.

Over the SD card, a local folder and FTP, turning a pack on or off is an instant move. Over Toronja Transfer it is
instant with version 1.2.0 or later; older versions copy the pack through the PC.

## Mods built into the port

![Mods in the Game section](images/en-game.png)

In **Game → Update, DLC and mods**, add mods with **File…** or **Folder…**. Accepted layouts:

- Luma's: `luma/titles/<TITLE ID>/` with `romfs/`, `code.ips` / `code.bps` / `code.bin`, `exheader.bin`.
- The same files without the `luma/titles/<TITLE ID>/` folders.
- Several versions side by side (one folder per game version): the tool picks the one made for your dump.

Each mod shows what is built in and what is copied to the card. Mods apply in list order, each over the previous one.
A mod for another region or edition of the game is refused with the title ID it was made for.

Code patches that grow the game's data segment and put new code there are supported: the tool finds that code and
recompiles it with the game.

## Mods on the card (no rebuild)

**Textures → Cheats and mods without a build** sends them, or copy them by hand:

```
sdmc:/WiiU-nx/mods/<TITLE ID>/romfs/<path>          replaces that file of the game (or of its update)
sdmc:/WiiU-nx/mods/<TITLE ID>/romfs_ext/<path>.ips  a patch to that file (or .bps)
sdmc:/WiiU-nx/mods/<TITLE ID>/exefs/code.ips        a patch to the game's data (or code.bps)
sdmc:/WiiU-nx/mods/<TITLE ID>/layouts.txt           screen layouts the mod brings, and wide = 1 if it makes the top screen 16:9 (see [Screen layouts](layouts.md))
```

- Only files the game already has.
- A patched file is made the first time the game reads it and kept in `mods/<TITLE ID>/patched/`, so that first load takes
  longer. With the same file in `romfs/` too, the patch goes over that one.
- A `code.ips` or `code.bps` works from the card when it changes the game's data (tables, text) or the numbers with decimals
  its code loads, such as a camera's angle or its proportions. One that changes instructions has to be built in.
- IPS, IPS32 and BPS patches. A BPS made for another version of the file is left out.
- The log (`sdmc:/WiiU-nx/saves/.../log.txt`, lines with `[mods]`) says what was applied and why something wasn't.

Turn them off with `mods = 0` in `sdmc:/WiiU-nx/switch.txt`.

## Cheats

Add them from **SD games** (a game already on a card), or among the mods of **Game** (they go with the build). By hand: put
the game's codes in `sdmc:/WiiU-nx/cheats/<TITLE ID>.txt`, as Gateway, Citra and Luma's plugins write them:

```
[Infinite lives]
00400010 00000063

[Faster while L is held]
DD000000 00000200
00400100 40000000
D0000000 00000000
```

In the game, **+ and −** opens the menu: **Cheats** lists them, each off until you turn it on. What is on is remembered. A
code that writes to the game's instructions can't work and says so; every other type of code does.

**Search** there finds your own: choose the type of number, search for its value, change it in the game, and keep only the
places that now fit (equal to a number, changed, the same, more, less) until few are left. Change one to see what it does,
hold it at a value, or keep it as a cheat: it goes into the same file.

## Settings in `sdmc:/WiiU-nx/switch.txt`

| Key | Default | Meaning |
|---|---|---|
| `textures` | 1 | Load texture packs |
| `texture_mb` | 256 | Memory for decoded texture pictures |
| `mods` | 1 | Load mods and patches from `WiiU-nx/mods` |

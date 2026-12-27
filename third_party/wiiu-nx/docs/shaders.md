# Sharing shaders between your consoles

> [!IMPORTANT]
> This is for the **deko3d** renderer (Switch) and **drako3d** (Switch 2). Each console's shaders are compiled for its own
> GPU: a file exported from a Switch is for another Switch, and one from a Switch 2 for another Switch 2. The OpenGL
> renderers keep their own shader cache in another format, which this does not share.

## Why

When you build a port, the PC compiles every shader it can find in the game's files and puts them in the port. While
you play, the console still meets a few shaders the files didn't show. It compiles each of those once (one general
shader draws in its place for that moment) and keeps it on the card, on a Switch and on a Switch 2 alike.

A Switch 2 port made before its console could compile (WiiU-nx 0.8.5-rc1 and earlier) can't: it keeps drawing them with the
general shader and leaves them on the card for the PC to compile (below). Until then that part of the game can run
slower, and an effect may look different or be missing (a sky, the lighting of a character). Build the port again, or
compile the new ones after the first time you play a game and again after reaching new areas.

A shader pack (`.WiiUnx-shaders` file) carries those shaders to your other console, so it doesn't have to compile them
again and doesn't stutter in the same places.

## How

In the tool's **Shaders** section:

1. **Export from the console where you played.** Choose the connection to that console, pick the game (or
   **Look on the console** to list the games that have shaders there, with how many each has), then **Export…** and
   save the `.WiiUnx-shaders` file.
2. **Import into your other console.** Choose the connection to the other console, choose the `.WiiUnx-shaders` file:
   the tool shows which game it is for and how many shaders it has, and picks that game under **Add them to** (you can
   pick another region of the same game there). **Import** copies them into that game's
   `sdmc:/WiiU-nx/cache/<TITLE ID>/` folder, adding them to what the console already had (nothing is lost). Close the
   game first: it reads its shaders when it starts.

The file holds only compiled shaders for one game, identified by its title ID. Share it only between your own
consoles: vertex shaders are translations of the game's own code.

## Compile the new ones on the PC

**Compile the new ones** (SD card or FTP connection): the shaders the game asked for on the console and didn't have yet
are fetched, compiled on the PC and sent back, so they are ready the next time you open the game. It does both consoles'
folders if the card has them (`WiiU-nx/dksh` and `WiiU-nx/dksh2`); the Switch 2's need uam2 on the PC. From a terminal:
`python tools/switch/dk_shaders.py sync --sd I:` or `sync --ftp 192.168.0.100:5000`.

Close the game on the console first. Over FTP the compiled shaders are added to the end of the console's own pack
(`WiiU-nx/dksh2/pack.bin`, or `WiiU-nx/dksh/pack.bin`) and the loose files they came from are removed from the card: on a
card with large clusters a thousand small files take hundreds of MB. Nothing already in the pack is touched.

## A Toronja Loader game's shaders

A game that Toronja Loader plays straight from its `.WiiU` or `.cia` starts with no compiled shaders: nothing was built
on a PC for it. The tool can do for it what a build does for a port. In **SD games**, find the card's games and press
**Shaders** on the game: the tool reads the game's file from the card, finds every shader its files show (and the ones
its runs on the console have met), compiles them on this PC and adds them to the game's pack on the card
(`WiiU-nx/cache/<TITLE ID>/shaders.bin`, or `shaders2.bin` for a Switch 2). What the pack already had stays.

- It takes minutes: a game has thousands. Only new ones are compiled the next time.
- With the card in this PC nothing is copied. Over FTP or Toronja Transfer the game's file is copied here first, so a
  large game is quicker with the card in the PC.
- An encrypted game needs your WiiU's keys on this PC (`boot9.bin`, `seeddb.bin`), as building it would.
- It compiles for the kinds of console the card has been in. The Switch 2's need uam2 on the PC.

From a terminal: `python tools/switch/card_games.py I: shaders <TITLE ID>` (add `switch` or `switch2` to say which).

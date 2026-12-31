# On the console

## Start screen

Before the game, a screen shows it as a WiiU's HOME Menu does: the game's **3D banner**, moving, with its jingle. The
banner turns a little as you move the console or the controller. A bar of buttons runs along the bottom; each takes a
touch, or the controller's button shown in its corner:

- **Start (A):** starts the game.
- **Settings (Y):** opens the options below. Y there goes back to the banner.
- **The arrow (B):** back to the Homebrew Menu.

The console's GPU draws this screen, at sixty frames a second. If the GPU cannot be used for it, the screen is drawn
without it and the banner moves a little less smoothly; everything else is the same.

The options are laid out as the console's own settings are: the sections on the left, the chosen section's options on the
right, and a few lines about the chosen option under them. Up and Down choose, A or Right goes into a section, Left and
Right change an option, B goes back, and + starts the game from anywhere. By touch: a section, an option (the left or
right half of its value for the one before or after), **Start the game**, and **Back** at the bottom left.

| Section | Option | What it does |
|---|---|---|
| **General** | **Save slot** | 1 to 9: each slot is a separate save for this game. |
| | **Game language** | The game's language, from the ones its region has. |
| | **Show FPS** | In a corner. Off unless you turn it on; kept per game. |
| | **Cheats** | On by default: the game's [cheat codes](mods-and-textures.md#cheats) that you turned on work. Off stops them all, and each keeps its own choice. |
| **Graphics** | **Renderer** | Switch: **deko3d**, the fastest and the best choice for every game, or **OpenGL**, slower, for a game that has problems or won't start with deko3d; both are in the same NRO. Switch 2: **drako3d**, the fastest and the one it starts with, **OpenGL** (over Vulkan) for a game that has problems with it, or **CPU**. |
| | **Resolution (handheld / docked)** | 1x to 5x the WiiU resolution. A game's first start has 2x handheld and 3x docked on a Switch, 3x and 4x on a Switch 2. |
| | **Screen layout** | Screens side by side, large top, large bottom, top only, bottom only, or [one of your own](layouts.md). |
| | **FSR 1 upscaling** | **Off** by default. The GPU enlarges the game's picture to the screen's with AMD's filter: cleaner edges than the plain one. **Light** looks close to the full one for a good part less of the GPU's time: try it first on a Switch 1. **Full** is the whole filter, and **Full, sharper** also sharpens more. It does something only where the picture is enlarged, so mostly at 1x and 2x. |
| | **Frames in between** | Frames made between the game's own, up to 30, 60 or 120 a second: see [Frames in between](#frames-in-between). They can show graphical glitches. Off by default. |
| **Controls** | **New WiiU mode** | Off by default. On, the game is told the console is a New WiiU. **Turn it on only for a game that needs the second stick or ZL and ZR and does not take them without it** (one that never took the Circle Pad Pro). A game may also turn its other New WiiU extras on, which can change how it looks or runs. |
| **Start screen** | **This screen shows** | **The 3D banner**, or **the game's icon** on a plate of glass. The jingle plays with either. The tool sets which one a port starts with; a game without a banner shows its icon. |
| | **Show this screen** | Turn it off to go straight into the game. |

If you hid the screen, **hold B while opening the game** to see it again. Choices are kept per game in
`sdmc:/WiiU-nx/launch/<name>.txt`. If deko3d has trouble with a game, choose OpenGL here: no rebuild needed.

## Controls

| Switch | WiiU |
|---|---|
| A B X Y, D-pad, L R | Same |
| + / − | Start / Select |
| Left / right stick | Circle Pad / C-stick |
| Touch screen | Bottom screen |
| **L3** | Toggles a **pointer** for the bottom screen: the right stick moves it, **ZR** touches |
| **+ and − together** | **Menu**: resolution, FPS, layout, language, advanced options, close the game |
| **R3** | Next screen layout (the menu's **Layouts on R3** chooses which ones take part) |
| Hold + and − for 6 s | Close the game cleanly |
| Joy-Con 2 in mouse mode (Switch 2) | Moves the pointer |

The in-game menu's **Controls** changes what L3 and R3 do, and which stick moves the pointer.

## Saves

Saves are in `sdmc:/WiiU-nx/saves/`, per title ID. Each game has 9 save slots, chosen in the start screen's options (slot 1 is
the one every save made before slots is in; slots 2 to 9 are `slot2/` to `slot9/` there). The tool's **Console** section
backs them up, restores, copies and deletes them. Two ports of the same game (for example with and without a code mod)
share the same saves.

## In-game menu (+ and −)

It looks and works as the start screen's options do: the sections on the left, the chosen one's options on the right and what
the chosen option does under them, with the controller or by touch. **General**, **Graphics**, **Screens**, **Controls**,
**Cheats**, **Multiplayer** and **Advanced options**, then **Back to the game** and **Close the game** (press A twice).

The menu never changes the console's clocks. While it is open, a line at the top left (Switch 1) says the clocks recommended
for that game, from what was measured while you played it, or that no change is recommended: set them with a clock tool such
as sys-clk. The official maximums are CPU 1785, GPU 460 handheld and 768 docked, memory 1600 MHz.

Every option is kept per game. **Restore default options** (press A twice) puts them all back.

For its first seconds a game shows which buttons open this menu, at the bottom of the screen; pressing them takes the note
away. Switching layouts with R3 shows the new layout's name in a corner for a moment.

**General** has, beside the frame rate:

- **Show resolution**: the resolution the game is drawn at, under the frame rate.
- **Show clocks and load**: three short lines under the frame rate, the CPU, GPU and memory clocks in MHz and how busy
  each is (the GPU's load is Switch 1 only).
**Controls** has what a click of each stick does while playing (**Left stick click** and **Right stick click**:
the pointer for the bottom screen, the next screen layout, this menu, or nothing) and **Pointer moved with**: the right
stick, which leaves the Circle Pad to the game, or the left one.

**Cheats** lists the game's codes to turn on and off, and searches the game's memory to make your own: see
[Cheats](mods-and-textures.md#cheats).

### Frames in between

**Frames in between** shows frames the console makes between the game's own, its models moved part of the way:

- **30 fps, drops filled**: for a game that runs at 30 and slows down at times: the frames it misses are made from the two
  around them, up to 30 and no more.
- **30 fps, forced**: 30 pictures a second whatever the game makes, with up to three made frames for each of its own (so from
  about 8 a second). It goes on even where the console is at its limit, which can slow the game more.
- **60 fps, from 30**: for a game that runs at 30: a frame halfway between each two of its own. It works only while the game
  holds a steady 30.
- **60 fps, drops filled**: also for a game that runs at 60 and slows down at times: the frames it misses are made too.
- **Up to 120 fps** (Switch 2): made frames up to 120 a second, only where the screen runs at 120 Hz. Elsewhere it works as
  the one before.

**Made frames can show graphical glitches**: flicker, or parts out of place. If a game shows them, turn the option off.

It helps when the game's own work is what takes too long. When the GPU is what can't keep up, making more frames would slow it
further, so (but for **30 fps, forced**) none are made: lower the resolution instead. The game's own speed doesn't change. The
picture comes one or two frames later, and the GPU draws the top screen again for each made frame.

With the option on, the frame rate in the corner counts the pictures shown; the game's menu shows the game's own beside it, as
**60 FPS (game 30)**.

### Advanced options

**Advanced options** holds what only helps a game that looks or runs wrong:

- **Log**:
  - **Normal** (the default): start-up, problems, and the game's speed every 10 s.
  - **Detailed**: everything. Use it when reporting a problem.
  - **Crashes only**: start-up, plus the last lines before a crash or a freeze.
- **Local play**: see [Local play](#local-play) below.
- **Loads**: how long the game's loads take: as on a WiiU (the default), 2x, 4x or the fastest. A game that loads while it
  plays may misbehave with the faster ones.
- **One eye (3D games)**: on by default. A game that draws the top screen once for each eye, though the 3D is off,
  draws it once: the picture is the same and the game runs faster. It turns itself off in a game where the two
  passes are not alike. Turn it off if a game's top screen looks wrong.
- **Second core**: on by default. The game's work for the WiiU's second core is done alongside the rest, as on a WiiU,
  instead of waiting its turn: without it, objects can vanish for a moment when the area changes. Turn it off if a game
  runs worse or stops with it. Here it applies at once. If the game doesn't get that far, it is also on the start
  screen: **Settings (Y)** > **General** > **Second core**.
- **Start screen shows**: the 3D banner or the game's icon, as on the start screen's options.
- **New WiiU (C-stick)**: the start screen's **New WiiU mode**, changed from here for the game's next start.

## Local play

Games with local wireless multiplayer, Download Play rooms included, can play between consoles that each run their own
port of the same game. **Advanced options > Local play**:

- **Local wireless** (the default): the consoles find each other by themselves, with no router.
- **Same network**: consoles on the same Wi-Fi or LAN.
- **Off**.

With local wireless, both consoles must open the game as the same title: the same forwarder (the NSP the tool makes)
installed on both, or the Homebrew Menu opened over the same game on both. With **Same network** any title will do.

![Local play between two consoles](images/local-play.png)

It takes effect the next time the game starts. It works between consoles running WiiU-nx ports, not with a real WiiU.

## Miis

Games that ask for the console's Miis get the ones made in **the Switch's own Mii editor** (System Settings > Mii): the
first one is the player's. A console with no Mii of its own lends its stock ones.

## amiibo

When the game looks for an amiibo, the NFC reader opens by itself: hold the figure to the right Joy-Con's stick or the
center of the Pro Controller. Without a reader the game simply sees no figure.

![amiibo](images/amiibo.png)

A figure that has never been given an owner and a nickname: when the game asks for that, the console's own amiibo settings
open. Set it up there, then hold the figure to the reader again in the game.

While the screens are shared with Toronja Link, the figure can also be held to the other console's reader: it is read there,
and what the game saves to it is written there (hold it to the reader again when that console asks).

## Shaders

The PC leaves a pack with the game's shaders in `sdmc:/WiiU-nx/cache/<title ID>/`. Shaders the console meets while
playing are compiled once (a short stutter that one time) and kept. To take them to another of your consoles, see
[Sharing shaders](shaders.md).

## Texture packs and mods

See [Mods and texture packs](mods-and-textures.md).

## Screen sharing

With Toronja Link, another console can show the game's screens, touch the bottom one and play with its own controller,
motion controls and amiibo reader included. Turn it on from the menu (+ and −): **Share screens**.

The two consoles find each other on the same network, or by local wireless with no router: for that one, open Toronja
Link from the Album's Homebrew Menu, or as the same title as the game (the Homebrew Menu over the same game on both
consoles).

![Screen sharing with Toronja Link](images/toronja-link.png)

## If something goes wrong

- The game closes by itself while you play: it may have reached code the translation did not find. The tool fixes it:
  see [When something goes wrong](troubleshooting.md#the-game-closes-by-itself-in-the-middle-of-playing).
- The game freezes or looks wrong: try the other renderer in the start screen's options (Y) first.
- The game's log is `sdmc:/WiiU-nx/saves/<TITLE ID>/log.txt` (the previous run's is `log.txt.prev`). It is what to
  attach when reporting a problem. Set **Advanced options > Log** to **Detailed** and do it again first, and check the
  log before sharing it.
- Every case, step by step: [When something goes wrong](troubleshooting.md). More in the
  [Switch port reference](../port/switch/README.md) (Spanish).

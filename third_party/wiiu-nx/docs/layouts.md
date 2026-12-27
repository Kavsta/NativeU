# Screen layouts

A WiiU has two screens; the console has one. A layout says where each of the two goes in the console's picture.

## The eight every game has

| Layout | What you see |
|---|---|
| **Side by side** | Top screen on the left, bottom on the right |
| **Large top** | Top screen large, bottom small beside it |
| **Large bottom** | Bottom screen large, top small beside it |
| **Top only** | The top screen alone, as large as fits |
| **Bottom only** | The bottom screen alone, as large as fits |
| **Stacked** | The top screen above the bottom, as on the WiiU |
| **Upright (right up)** | The console held upright like a book, its right side up: both screens turned, side by side |
| **Upright (left up)** | The same with its left side up |

Choose one in the start screen's options or in the menu (+ and −). **R3** goes to the next one while you play; the menu's
**Layouts on R3** chooses which ones take part.

## Your own

![The Layouts section](images/en-layouts.png)

In the window's **Layouts** section:

1. **New layout**, and give it a name (it is what the game's menu shows).
2. Place the screens. The dark rectangle is the console's picture (1280×720, the same on a Switch and a Switch 2); the
   top screen is blue, the bottom one orange.
   - **Drag** a screen to move it. Edges catch on the picture's edges and middle, and on the other screens.
   - **Drag its corner** to change the size. **Keep proportion** holds the screen's own shape; turn it off to stretch.
   - **In a row**, **In a column**, **In a grid**: all the screens placed for you, as large as they fit.
   - **Centre across**, **Centre down**, **As large as fits**: for the screen you clicked.
   - **Add top screen** / **Add bottom screen**: a screen can be there more than once (8 in a layout at most). Touch
     works on every bottom screen shown.
   - The X, Y, width and height boxes take exact numbers.
   - **Opacity** (10 to 100%) for the screen you clicked: below 100%, the screens drawn before it show through. Use
     **Bring to front** to put it over another.
   - **Turn 90°** turns the screen you clicked a quarter clockwise, for playing with the console held upright (on its
     side, like a book). Turn both screens, then place them; touch follows the turn.
3. Tick the layouts that should go with your games (12 at most).

Then:

- **New builds** take the ticked layouts by themselves. The **Game** section shows them too, to tick or untick before a
  build.
- **Games already on the console:** in **Layouts**, choose the connection and press **Send layouts**. Nothing is built;
  the layouts are there the next time the game starts.

Your layouts come after the eight in the game's menu and on R3.

## 16:9 for the top screen

The top screen is 5:3, so alone on the console it leaves a thin band at each side. A patch can make the game's own camera
wider: the picture then fills 16:9 and shows more at the sides. In **Game → 16:9 for the top screen**:

| Choice | What it does |
|---|---|
| **Off** | The game as it is |
| **Included patch** | The one WiiU-nx has for this game, if it has one; the card says so |
| **Your own patch** | A code `.ips` or `.bps`, or the mod (folder or archive) that has one |
| **The game already does it** | No patch: for a game, or a mod of it, with 16:9 in its own options |

A game WiiU-nx has a patch for starts with **Included patch** on, and a switch at the top of the card turns it off: the
patch only adds the two 16:9 layouts and leaves the others as they were. That holds for the *Fast* build method and a patch
that can follow the layout; otherwise it starts off. It is built in, so build the game again after changing it. On the command line it is `--wide off|included|layouts|<patch>`.

In a game with the included patch on:

- there are two layouts over the whole picture: **16:9 top only**, the top screen alone, and **16:9 with touch screen**,
  with the bottom one small in a corner, see-through;
- the picture is wider only in those two and in the layouts of yours that have a 16:9 top screen. Every other layout, **Top
  only** too, shows the game as it was made: a wider picture can show glitches, so it is there only where you chose it. The
  game follows as you change layout while you play.

With **Your own patch** and **The game already does it** the game draws wide all the time, so the top screen is 16:9 in
**every** layout, the eight and yours, fitted into the place it had, and the same two layouts are added. So it is with an
included patch that can't be turned on and off while the game runs, and in a game built with `--a64` or `--gcc`.

In your own layouts, the **16:9** switch beside a top screen's numbers gives it that shape while you draw, and makes that
layout one of those the included patch is on in. In a game without the patch that screen keeps its own 5:3 inside the same
space, so one layout serves all your games.

> A wider picture can show graphical glitches, mostly at the sides, where the game never expected to be seen: things that
> appear late or are missing. The window and the game's menus say so in amber. Menus and 2D scenes drawn for 5:3 are stretched
> a little.

> Three screens or more cost nothing with a GPU renderer. The software renderer draws each one on the CPU, so a game that
> is already slow there may lose a little speed.

## The file

The layouts travel as `WiiU-nx/games/<name>/layouts.txt` on the card, which you can also write by hand:

```
layout = Stacked
top = 240 0 800 480
bottom = 480 480 320 240
```

Each `top` or `bottom` line is `x y width height` in the 1280×720 picture, and may end with a fifth number: the screen's
opacity in per cent (10 to 100; 100 without it), as in `bottom = 960 480 320 240 60`. Names are plain letters, 24 at most.
Screens are drawn in the order written, so a later one covers an earlier one (or shows it through, with less than 100%).
A sixth number turns the screen clockwise: 90, 180 or 270 degrees, as in `top = 0 0 432 720 100 90`. Width and height are
then those of the turned screen (a top screen turned a quarter is 240 by 400 in proportion), and touch on a turned bottom
screen is turned back for the game.
After the turn, the word `wide` marks a top screen drawn at 16:9, as in `top = 0 0 1280 720 100 0 wide`. The line
`wide = 1`, on its own, says the game's picture is 16:9 all the time; `wide = 2`, that it is only in the layouts with such
a top screen (the included patch). The window writes the line, with the two layouts that go with it, between two `# 16:9`
lines, and takes it out when you turn the patch off.
A mod may bring its own in `WiiU-nx/mods/<TITLE ID>/layouts.txt`: they come after yours.
Delete the file to go back to the eight. Ports built before these options read the line and ignore the extra numbers (an
older port shows a turned screen unturned, squeezed into its box).

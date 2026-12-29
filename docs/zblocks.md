---
title: "zblocks"
description: "zblocks, a falling-block puzzle on the Mac screen with its own rules, 1-bit patterns per piece, hold, ghost and an autopilot demo."
---

# zblocks: a falling-block puzzle

`zblocks` is a falling-block puzzle on the Mac screen. Pieces fall into a
10x20 well. You move and rotate them, full rows go away, and the game gets
faster as you clear rows. In demo mode the computer plays.

**Status:** <span class="status-hw">real Mac</span> it runs on the
Macintosh Classic. <span class="status-emu">emulator</span> the tests and
all figures on this page are from [Snow](glossary.md#snow); the frame rates
on the real Mac are not measured (see [Limits](#limits)).

<div class="grid" markdown>

![Game screen with the title 'ZBLOCKS falling blocks for Zephyr', a panel with SCORE 34, LINES 0, LEVEL 1, BEST 0 and PIECES 4, a dotted well with a falling piece at the top, its dotted ghost above a small stack, the NEXT and HOLD (C) boxes and the key help](screenshots/blocks-1.png)
/// caption
Playing: the stack, the dotted ghost that shows where the piece lands, and
the hold slot. Each kind of piece has its own 1-bit pattern.
///

![Game screen with SCORE 4601, LINES 8, LEVEL 2, BEST 713 and PIECES 52, a piece falling at the top of the well, a ghost above a stack of mixed patterns and the highlighted line 'DEMO - the Mac plays'](screenshots/blocks-demo.png)
/// caption
Demo mode: the autopilot plays, and the move keys are ignored.
///

</div>

## Use

You need the Zephyr shell on the Mac screen (see
[First boot](first-boot.md)) and an [ADB](glossary.md#adb) keyboard. The
command works only in the shell on the Mac screen; in any other shell it
prints `zblocks runs on the Mac screen shell only`.

1. At the `mac:~$` prompt, type `zblocks` and press ++"Return"++. The first
   piece falls at once.
2. Move, rotate and drop the pieces with the keys in [Keys](#keys).
3. After a game over, press ++space++ for a new game.
4. Press ++q++ to return to the Zephyr shell.

You should see the well in the middle of the screen, the score panel on the
left, and the NEXT box, the HOLD box and the key help on the right. After
++q++ the screen is clean again and the shell prints two lines: the score
with lines, level and best score, and the frame rate.

All arguments: [zblocks](shell-commands.md#zblocks).

## Keys

The game uses these keys:

| Key | Action |
|---|---|
| ++left++ or ++a++ | Move left; held: repeats after 7 frames (233 ms), then 15 columns/s |
| ++right++ or ++d++ | Move right, with the same repeat |
| ++up++, ++w++ or ++x++ | Rotate clockwise |
| ++z++ | Rotate counter-clockwise |
| ++down++ or ++s++ | Soft drop: one row per frame while held, 1 point per row |
| ++space++ | Hard drop: the piece lands and locks at once, 2 points per row; after game over: new game |
| ++c++ | Hold: swap the falling piece with the hold slot (once per piece) |
| ++p++ | Pause or resume (the well is hidden while paused) |
| ++q++, ++esc++, ++cmd+q++ or ++cmd+period++ | Back to the Zephyr shell |

A tap shorter than a frame still moves the piece.

## Configuration

The Kconfig options of the game are:

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_MAC_BLOCKS` | `n` | The `zblocks` shell command with the drawing code and the frame loop. Depends on `CONFIG_SHELL_BACKEND_MAC` and selects `CONFIG_MAC_BLOCKS_CORE`. |
| `CONFIG_MAC_BLOCKS_CORE` | `n` | The portable game logic (`blocks_core.c`) without OS calls; the unit tests build only this. |
| `CONFIG_MAC_BLOCKS_FPS` | `30` | Frames per second (10 to 60). The game timing is in frames and tuned for 30. Use a divisor of the 120 Hz system tick. |

`app/zephyr-mac/boards/mac_classic.conf` and
`app/zephyr-mac/boards/mac_se.conf` set `CONFIG_MAC_BLOCKS=y`. Overview of
all features: [Configuration](configuration.md#features).

## Rules

The rules are specific to this game; they are not a copy of an existing
game:

* **Pieces:** there are seven four-cell shapes. Each one has its own 1-bit
  pattern: solid with a white ring, checkerboard, horizontal lines, two
  diagonal stripe directions, vertical lines, and a hollow cell with a solid
  core.
* **Well:** the empty well has a faint dot grid. A dotted outline (the
  "ghost") shows where the piece will land.
* **Bag:** pieces come from a shuffled bag of all seven (`sys_rand32_get()`,
  Fisher-Yates), so every kind shows up once in every seven pieces.
* **Rotation:** a rotation turns the shape inside its 4x4 box. If it does
  not fit, the game tries these offsets in order: one column left, one
  column right, one row up, two columns left, two columns right.
* **Lock delay:** a piece that rests on the stack locks after 15 frames
  (0.5 s). Up to 10 moves or rotations on the floor restart that timer.
* **Row clear:** full rows flash for 9 frames, then they go away.
* **Points:** 30, 80, 150 or 300 times the level for 1, 2, 3 or 4 rows
  cleared at once, plus the drop points.
* **Level:** the level is 1 + rows / 8, up to 15. Gravity in frames per row
  (at 30 fps) for the levels 1 to 15 is 27, 23, 19, 16, 13, 11, 9, 7, 6, 5,
  4, 3, 3, 2, 1.
* **Game over:** the game is over when a new piece does not fit, or when a
  piece locks with a cell above the well.
* **Best score:** the session keeps the best score in RAM.

<div class="grid" markdown>

![Game screen with SCORE 351, LINES 2 and the counter 2x1, the two bottom rows of the well completely filled with striped and solid cells and one row of four solid cells above them](screenshots/blocks-clear.png)
/// caption
Two full rows flash before they go. The test prepares the rows and steers a
straight four-cell piece into the gap.
///

![Game screen with SCORE 713, BEST 713 and PIECES 51, the message '** GAME OVER - NEW BEST **' with 'Space to play again, Q to quit', and a grey stack that reaches the top of the well](screenshots/blocks-over.png)
/// caption
Game over: the stack turns grey and ++space++ starts a new game.
///

</div>

## How it works

`zblocks` takes over the screen and the ADB keyboard with
`shell_mac_suspend(true)`, the same way `opencode` and `zpong` do, and gives
them back with a clean screen when it ends. See
[Adding a full-screen program](development.md#adding-a-full-screen-program).

The game reads the press and release events of the ADB keyboard driver
(`INPUT_EV_KEY`), not character repeat. It does its own key repeat (a delay,
then a fixed rate), so the feel is the same on every machine.

The code is in these files:

| File | Content |
|---|---|
| `modules/mac-classic/include/mac/blocks.h` | Game logic API, timing constants, state |
| `modules/mac-classic/subsys/games/blocks/blocks_core.c` | Logic without OS calls: bag, key repeat, rotation with kicks, gravity, lock delay, row clears, scoring, levels, autopilot |
| `modules/mac-classic/subsys/games/blocks/blocks_draw.c` | Frame buffer drawing: cell patterns, well frame, preview boxes, title |
| `modules/mac-classic/subsys/games/blocks/blocks_shell.c` | `zblocks` command, keyboard state, 30 fps frame loop, dirty redraw, panels, statistics |
| `tests/games/blocks` | ztest unit tests of the logic |
| `tests/e2e/snow_blocks.sh`, `tests/e2e/snow_blocks.py` | End-to-end test in snow-headless |

### Drawing

The 68000 runs at 7.83 MHz, so the game draws only what changed:

* A well cell is 16x16 pixels at an even byte offset (the well starts at
  x = 176), so drawing a cell is 16 aligned 16-bit stores.
* The shell command keeps what each cell shows (`shown[20][10]`, the pattern
  number). Each frame it works out what each cell should show (stack, ghost,
  falling piece, flashing rows, grey stack after game over, empty while
  paused) and draws only the cells that differ.
* If only the piece moved, it compares only the rows of the piece and its
  ghost before and after the move. It does nothing on frames where the game
  state did not change (`version` counter).
* Text goes through mactext. A glyph costs about 1 ms on the 68000, so the
  panels draw only the characters that changed, and the numbers are made
  with a small integer formatter instead of `snprintf()`.
* The demo autopilot scores every rotation and column (completed rows,
  height, holes, bumpiness) on row bitmasks. The search is spread over the
  first 8 frames of each piece: each frame does one half of the columns for
  one rotation.
* `blocks_draw.c`, `blocks_core.c` and `blocks_shell.c` are built with `-O2`
  (the application is built with `-Os`).
* RAM (static): game state 266 bytes (the well is 200 of that), on-screen
  cell copy 200 bytes, patterns 352 bytes, statistics 40 bytes. There is no
  heap.

### Performance

When the game ends, the serial console (SCC A) gets one line with the
statistics:

```text
zblocks: 1040 frames in 34806 ms = 29.8 fps, 5 late, 19069 us/frame avg, 88544 max, 24 cells max, ai 24115 us max, score 2772 lines 19 level 3
```

The screen gets a short version in two lines:

```text
zblocks: score 2772, 19 lines, level 3, best 2772
zblocks: 29.8 fps (1040 frames), 57% of the frame time busy
```

`us/frame avg` is the time from the timer wake-up to the end of drawing. It
includes interrupts and higher-priority threads that run in that window.

All figures are measured in Snow (emulated Mac SE, 7.8336 MHz, emulated
time) by `tests/e2e/snow_blocks.sh`. The interrupt handlers of the ADB,
entropy and VIA drivers have a large share in them: at an idle prompt they
took about 60% of the CPU (the ADB step timer re-armed with 64-bit
arithmetic on every byte, entropy hashing, 64-bit timeouts), and about 17%
after the interrupt-overhead reduction in these drivers, as profiled with
`tools/snow_irqprof.py`. The same test measures:

| Measurement | Before the reduction | With the reduction |
|---|---|---|
| Playing: busy per frame | 4.9 ms | 2.5 ms |
| Playing: late periods | 15 | 1 |
| Demo: busy per frame | 18.9 ms | 10.1 ms |
| Demo: late periods | 4 | 0 |

The example statistics line above and the following detailed figures are
from a run before the reduction:

* Playing (moves, rotations, drops, a 2-row clear, pause, game over,
  restart): 29.5 fps, 10 late periods in 645 frames, 4.8 ms busy per frame
  on average (14.5% of 33.3 ms), at most 49 cells in a frame.
* Demo: 29.8 fps, 5 late periods in 1040 frames, 19 ms busy per frame on
  average. The slowest autopilot step was 24 ms.
* The slowest frames (50 to 170 ms) were the game-over and new-game frames
  (about 45 glyphs of text and a full redraw of the well).
* Some frames that drew only 4 to 8 cells took 35 to 70 ms. That time was
  spent outside the game, in the timer, ADB and entropy interrupts.

## Tests

The tests need the [development environment](development.md#environment)
(`. tools/env.sh`); all tests are listed in [Testing](testing.md).

```shell
west twister -T tests/games/blocks -p native_sim -p native_sim/native/64 -p qemu_m68k/qemu_virt_m68k_m68000
tests/e2e/snow_blocks.sh
BLOCKS_BOARD=mac_classic tests/e2e/snow_blocks.sh --no-shots
```

The `west twister` command runs the unit tests with
[twister](glossary.md#twister) on [native_sim](glossary.md#native-simulator)
(32 and 64 bit) and on the QEMU 68000 board. `tests/e2e/snow_blocks.sh`
builds the `mac_se` emulator image (`emu.conf`), runs the end-to-end test in
Snow and writes the screenshots `docs/screenshots/blocks-*.png`. With
`BLOCKS_BOARD=mac_classic` it builds the `mac_classic` image and runs that
in Snow; `--no-shots` keeps the screenshots as they are. For a build from a
git worktree see
[Builds from a git worktree](development.md#builds-from-a-git-worktree).

The 22 unit tests cover:

* the shapes and the walls for every kind and rotation
* key repeat timing
* rotation and wall kicks (left wall, right wall, floor), blocked rotation
  and collision with the stack
* gravity for every level, soft drop and hard drop
* lock delay and its reset limit
* single, four-row and split row clears, the scoring table and level-up
* game over (no room for a new piece, or a lock above the well)
* hold and pause
* bag fairness (7000 bags: every kind exactly once per bag; the first piece
  of a bag is uniform within 15%)
* the redraw version counter
* the autopilot (300 pieces without a game over, 115 rows cleared)

The Snow test plays on the emulated ADB keyboard (keydown and keyup). It
reads the game state (`zblocks_game`), the patterns (`zblocks_pat`) and the
frame buffer from emulator memory. With the guest stopped, it checks every
well cell against the pattern the game state asks for, plus the well frame
and the NEXT and HOLD boxes. For the row clear it writes two nearly full
rows into the board with `poke` and steers a straight four-cell piece into the gap
with the keys. With the `mac_se` emulator image all 39 checks pass.

## Limits

* All figures on this page are from Snow; the frame rates of `zblocks` on the
  real Mac are not measured.
* The end-to-end test result on this page (39 of 39 checks) is from the
  `mac_se` emulator image (`emu.conf`). `tests/e2e/snow_blocks.sh` can also
  build the `mac_classic` image and run it in Snow
  (`BLOCKS_BOARD=mac_classic`); that image builds, but no result of such a
  run is recorded.

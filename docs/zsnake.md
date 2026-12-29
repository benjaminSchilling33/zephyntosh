---
title: "zsnake"
description: "zsnake, a snake game on the Mac screen with kites to eat, a bonus star, wrap mode and an autopilot demo."
---

# zsnake: snake with kites to eat

`zsnake` is a snake game on the Mac screen. The snake moves on a grid, eats
kites, grows, and dies when it hits a wall or itself. The game also has a
bonus star, a wrap mode with open walls and a demo mode in which the
computer steers.

**Status:** <span class="status-hw">real Mac</span> it runs on the
Macintosh Classic. <span class="status-emu">emulator</span> the tests and
all figures on this page are from [Snow](glossary.md#snow); the step rates
on the real Mac are not measured.

<div class="grid" markdown>

![Snake field inside a solid border with the status line 'zsnake Score 30 Length 6 Speed 1 Best 30', the key help 'Arrows/WASD steer, Space start/pause, P pause, Q/Esc quit', a short vertical snake and a small kite at the lower right](screenshots/snake-play.png)
/// caption
Playing, after three kites. The status line shows score, length, speed and
the best score of the session.
///

![Snake field with the status line 'zsnake Score 220 Length 18 Speed 4 Best 220' and the tag 'demo', a snake of 18 cells along the bottom border turning up, and a kite at the upper right](screenshots/snake-demo.png)
/// caption
Demo mode: the autopilot after a dozen kites, at speed 4.
///

</div>

## Use

You need the Zephyr shell on the Mac screen (see
[First boot](first-boot.md)) and an [ADB](glossary.md#adb) keyboard. The
command works only in the shell on the Mac screen; in any other shell it
prints `zsnake runs on the Mac screen shell only`.

1. At the `mac:~$` prompt, type `zsnake` and press ++"Return"++.
2. Press ++space++ or an arrow key to start.
3. Steer the snake to the kites with the keys in [Keys](#keys).
4. Press ++q++ to return to the Zephyr shell.

You should see the field with its border, a status line at the top (score,
length, speed, best score) and a snake of 4 cells. After ++q++ the screen is
clean again and the shell prints one line with the score, the length, the
best score and the step rate.

All arguments: [zsnake](shell-commands.md#zsnake).

## Keys

The game uses these keys:

| Key | Action |
|---|---|
| ++up++, ++down++, ++left++, ++right++ | Steer; on the title screen an arrow key also starts the game |
| ++w++, ++a++, ++s++, ++d++ | Steer (up, left, down, right) |
| ++space++ | Start; during play: pause or resume; after the game: play again |
| ++p++ | Pause or resume |
| ++q++, ++esc++, ++cmd+q++ or ++cmd+period++ | Back to the Zephyr shell |

## Configuration

The Kconfig options of the game are:

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_MAC_SNAKE` | `n` | The `zsnake` shell command with the drawing code and the tick loop. Depends on `CONFIG_SHELL_BACKEND_MAC` and selects `CONFIG_MAC_SNAKE_CORE`. |
| `CONFIG_MAC_SNAKE_CORE` | `n` | The portable game logic (`snake_core.c`) without OS calls and without heap; the unit tests build only this. |

`app/zephyr-mac/boards/mac_classic.conf` and
`app/zephyr-mac/boards/mac_se.conf` set `CONFIG_MAC_SNAKE=y`. Overview of
all features: [Configuration](configuration.md#features).

## Rules

The rules are specific to this game:

* **Board:** the field is 62 x 39 cells. The snake starts with 4 cells.
* **Kites:** each kite gives 10 points and one cell of length.
* **Speed:** the snake starts at 10 steps/s and gets one tick faster every
  4 kites, up to 30 steps/s (speed 1 to 9 in the status line). The step
  period is 12 - kites/4 ticks of the 120 Hz system tick, at least 4.
* **Turn queue:** two keys pressed within one step (for example ++up++ then
  ++left++ for a quick U-turn) are both used, on two consecutive steps. A
  third key in the same step is dropped.
* **No reversal:** a turn back into the neck (180 degrees, checked against
  the last queued turn) is ignored, so a fast double tap cannot kill the
  snake.
* **Bonus star:** after every 5th kite a star appears for 60 steps; it
  blinks during its last 20. Eating it gives 50 points and one cell. It may
  vanish before the snake gets there.
* **Wrap mode** (`zsnake wrap`): the border is drawn dashed and the walls
  are open: the snake leaves on one side and comes back on the other. Only
  the snake's own body kills.
* **Demo mode** (`zsnake demo`): the computer steers; an arrow key takes
  over for a step.
* **Food placement:** food is placed with `sys_rand32_get()` (the board's
  timing-jitter entropy pool) on a random free cell, never on the snake or
  the star.
* **Win:** the game is won when the snake fills the whole board
  (62 x 39 = 2418 cells).
* **Best score:** the best score is kept in RAM for the session (until
  reboot), also over several `zsnake` runs.

<div class="grid" markdown>

![Snake field with the messages 'Game over - score 30, length 7, best 30' and 'Space to play again, Q to quit', the snake lying against the left border and a kite at the lower right](screenshots/snake-over.png)
/// caption
Game over after a crash into the left wall.
///

![Snake field with a dashed border, the status line 'zsnake Score 0 Length 4 Speed 1 Best 340' and the tag 'wrap', a snake of 4 cells at the left edge and a kite at the top left](screenshots/snake-wrap.png)
/// caption
Wrap mode: the border is dashed, and the snake has come back on the left
after leaving through the right wall.
///

</div>

The art is original 8x8 1-bit pixel art: a round head with eyes and an open
mouth, in four directions (crosses for eyes after a crash), body tiles with a
woven pattern, a small kite as food (a nod to the Zephyr logo) and a star as
bonus.

## How it works

`zsnake` takes over the screen and the ADB keyboard with
`shell_mac_suspend(true)`, the same way `opencode` and `zpong` do, and hands
them back with `shell_mac_suspend(false)`: the screen is cleared and
`printk` output goes to the screen again. See
[Adding a full-screen program](development.md#adding-a-full-screen-program).

The code is in these files:

| File | Content |
|---|---|
| `modules/mac-classic/include/mac/snake.h` | Game logic API, board, speeds, `struct snake` |
| `modules/mac-classic/subsys/games/snake/snake_core.c` | Logic without OS calls: ring-buffer body, occupancy bitmap, turn queue, collisions, wrap, food and star placement, speed curve, the states READY, PLAY, PAUSED, OVER and WON, autopilot |
| `modules/mac-classic/subsys/games/snake/snake_draw.c` | Frame buffer drawing: 8x8 cells (byte aligned), sprites from ASCII art, border |
| `modules/mac-classic/subsys/games/snake/snake_shell.c` | `zsnake` command, keyboard, 120 Hz tick loop, status line, messages, statistics |
| `tests/games/snake` | ztest unit tests of the logic |
| `tests/e2e/snow_snake.sh`, `tests/e2e/snow_snake.py` | End-to-end test in snow-headless |

### Drawing and data structures

The machine is a 7.83 MHz 68000 with 4 MB of RAM, which shapes the drawing
and the data structures:

* The field is 62 x 39 cells of 8x8 pixels at x 8 to 503, y 24 to 335 (frame
  buffer bytes 1 to 62), inside a 2-pixel border. The status line uses
  mactext rows 0 and 1. Every cell is one byte on 8 scanlines, so a cell is
  8 byte writes.
* A step draws only the cells that changed: the freed tail cell, the old head
  (which becomes body), the new head, and the food or star when they change.
  The status numbers are redrawn (through mactext) only when they change,
  that is after eating. The full field is drawn once per game.
* Messages ("Paused", "Game over - score 30, length 7, best 30 / Space to
  play again, Q to quit") are mactext glyphs over the field. When a message
  goes away, the 5 cell rows under it are drawn again from the game state.
* The body is a ring buffer of 2418 cell indices (`uint16_t`, bounded by the
  board size) plus an occupancy bitmap (303 bytes), so the self-collision
  test is one bit test and moving is O(1). Food placement picks the k-th free
  cell, skipping whole bitmap bytes by popcount. There is no heap.
* The 68000 has no 32-bit divide: gcc would call `__divsi3` and `__modsi3`
  for `cell % w` and `cell / w`. `snake_xy()` uses one `divu.w` for both.
* The autopilot (demo mode) goes greedily towards the star or the food and
  checks with a bounded flood fill (at most 32 cells, usually one fill per
  step) that the chosen cell does not lead into a pocket smaller than the
  snake.
* `snake_core.c` and `snake_draw.c` are built with `-O2` (the application is
  built with `-Os`).

### Timing and memory

* Timing comes from a periodic `k_timer` at the 120 Hz system tick;
  `snake_tick()` makes a step every step period (12 to 4 ticks).
* A late wake-up catches up (up to 8 ticks, every step drawn), so the speed
  stays the same.
* RAM: `struct snake` 5188 bytes (ring 4836 + bitmap 303 + 49), statistics
  44 bytes, sprites 96 bytes, flood-fill bitmap 303 bytes: about 5.8 KB in
  all.
* Code: about 10.9 KB (logic 4.1 KB, drawing 1.4 KB, shell command, texts
  and loop 5.3 KB).

### Performance

When the game ends, the serial console (SCC A) gets one line with the
statistics:

```text
zsnake: 599 steps in 50770 ms = 11.7 steps/s, 6092 ticks, 173 late, 7926 us/step avg (logic 5249, cells 599), 77387 max, 13% busy, score 340 length 26 best 340 games 1
```

The screen gets a short version:

```text
zsnake: score 340, length 26, best 340; 599 steps, 11.7 steps/s, 7926 us/step
```

The fields of the serial line mean:

* `us/step avg`: the time of a tick wake-up that made a step, from the timer
  wake-up to the end of drawing. It includes interrupts and higher-priority
  threads (ADB, network) that run in that window, and the status line after
  eating.
* `logic`: the time in `snake_tick()` (step, food placement, autopilot).
* `cells`: the time spent drawing the cells.
* `max`: the slowest wake-up with a step, in microseconds. It is a wake-up
  that draws a message (about 50 glyphs through mactext).
* `busy`: the share of the whole session spent in the game loop (all 120 Hz
  wake-ups).

Measured in Snow (emulated Mac SE, 7.8336 MHz, emulated time) by
`tests/e2e/snow_snake.sh`:

| Run | Steps/s | Logic per step | Cells per step | Busy | Late ticks |
|---|---|---|---|---|---|
| Played (speed 1, 10 steps/s; with pause, crash and messages) | 8.0 | 0.7 ms | 0.5 to 1.4 ms | 13% | 146 of 2458 (message frames) |
| Demo (autopilot, up to speed 4, 13.3 steps/s) | 11.7 | 5.2 ms | 0.6 ms | 13% | 173 of 6092 |

The `mac_classic` image (without `emu.conf`) gives the same in Snow: 34 of
34 checks pass, the demo runs at 11.7 steps/s with 6.4 ms of logic and
0.5 ms of cells per step, and a played step takes 0.6 ms of logic and 0.5 ms
of cells.

At the top speed (30 steps/s, 33 ms per step) a played step costs about
1 to 2 ms, an autopilot step about 6 ms.

## Tests

The tests need the [development environment](development.md#environment)
(`. tools/env.sh`); all tests are listed in [Testing](testing.md).

```shell
west twister -T tests/games/snake -p native_sim -p native_sim/native/64 -p qemu_m68k/qemu_virt_m68k_m68000
tests/e2e/snow_snake.sh
SNAKE_BOARD=mac_classic SNAKE_EMU=0 tests/e2e/snow_snake.sh --shots <dir>
```

The first command runs the unit tests with [twister](glossary.md#twister)
on [native_sim](glossary.md#native-simulator) (32 and 64 bit) and on the QEMU
68000 board. The second command builds the `mac_se` emulator image
(`emu.conf`), runs the end-to-end test in Snow and writes the screenshots
`docs/screenshots/snake-*.png`. The third command does the same with the
`mac_classic` image; `<dir>` is a directory for its screenshots, so that the
ones in `docs/screenshots` stay as they are. For a build from a git worktree
see [Builds from a git worktree](development.md#builds-from-a-git-worktree);
`snow_snake.sh` handles that case on its own.

The 15 unit tests cover:

* movement and the ring buffer wrapping around
* the turn queue (double tap, full queue) and the reversal rule (also on the
  title screen)
* growth (the eating step still moves the tail)
* the four walls, self collision (following the own tail is allowed, but not
  while growing) and wrap mode
* food never on the snake or the star (every free cell reachable, the last
  free cell, none)
* the bonus star (appears, expires, eaten)
* the win on a full board, the speed curve and ticks, and the states
* the autopilot on three board sizes
* the RAM size

The Snow test has three parts, all played on the emulated ADB keyboard:

* `zsnake seed 42`: ++up++ starts, the test steers to three kites, a double
  tap (two arrow keys in one step) makes a U-turn in two consecutive steps,
  a reversal is ignored, ++p++ pauses and ++space++ resumes, the snake
  crashes into a wall, ++space++ plays again with the best score kept, and
  ++q++ quits.
* `zsnake demo`: the autopilot eats 12 kites, then ++esc++ quits.
* `zsnake wrap`: the snake goes through the right wall, then ++cmd+q++
  quits.

The test reads the game state (`zsnake_game`, `zsnake_stats`) and the frame
buffer from emulator memory. With the guest stopped, it compares the whole
field with what the game state says: the border (solid or dashed), every
cell (head sprite in its direction, crashed head, body, food, star with its
blinking), and nothing else.

A control-port command costs about 0.1 s of emulated time (one step). For
steering to the food the test therefore stops the guest at each step
(breakpoint on the step function) and queues the turn in the game state. The
keyboard path is covered by the start, double tap and reversal checks.

## Limits

* All figures on this page are from Snow; the step rates of `zsnake` on the
  real Mac are not measured.
* The best score is kept only until reboot.

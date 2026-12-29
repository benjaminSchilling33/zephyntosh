---
title: "zpong"
description: "zpong, a two-player Pong game with a kite as the ball, drawn straight into the 1-bit frame buffer of the Mac at 30 fps."
---

# zpong: two-player Pong with a Zephyr kite

`zpong` is a two-player Pong game on the Mac screen. The ball is a small
Zephyr kite. Two players share the [ADB](glossary.md#adb) keyboard, and in
demo mode the computer plays every side whose keys are not held.

**Status:** <span class="status-hw">real Mac</span> it runs on the
Macintosh Classic. <span class="status-emu">emulator</span> the tests and
all figures on this page are from [Snow](glossary.md#snow); the frame rates
on the real Mac are not measured.

<div class="grid" markdown>

![Pong field with a dashed net, the score 0 0, the labels 'P1 W/S', 'Space serve/pause', 'Up/Down (O/L) P2' and 'Q/Esc quit', the left paddle high, the right paddle low and a small kite left of the net](screenshots/pong-1.png)
/// caption
After the serve: both paddles move at the same time, because the game reads
held keys.
///

![Pong field with the score 0 0, both paddles near the middle of their sides and the kite between the left paddle and the net](screenshots/pong-2.png)
/// caption
A rally in demo mode: the computer moves both paddles.
///

</div>

## Use

You need the Zephyr shell on the Mac screen (see
[First boot](first-boot.md)) and an ADB keyboard. The command works only in
the shell on the Mac screen; in any other shell it prints
`zpong runs on the Mac screen shell only`.

1. At the `mac:~$` prompt, type `zpong` and press ++"Return"++.
2. Press ++space++ to serve the kite.
3. Move the paddles with the keys in [Keys](#keys).
4. Press ++q++ to return to the Zephyr shell.

You should see the playing field with the net, both paddles and the score.
After ++q++ the screen is clean again and the shell prints one line with the
score and the frame rate:

![Text screen with the line 'zpong: score 0:1, 29.8 fps (556 frames), 6% of the frame time busy' and the prompt 'mac:~$' with a block cursor](screenshots/pong-quit.png)
/// caption
Back in the Zephyr shell after ++q++; the screenshot is from
`tests/e2e/snow_pong.sh`.
///

All arguments: [zpong](shell-commands.md#zpong).

## Keys

The game uses these keys:

| Key | Action |
|---|---|
| ++w++ | Left player (P1) up |
| ++s++ | Left player (P1) down |
| ++up++ or ++o++ | Right player (P2) up |
| ++down++ or ++l++ | Right player (P2) down |
| ++space++ | Serve; during play: pause or resume; after a match: new match |
| ++p++ | Pause or resume |
| ++q++, ++esc++, ++cmd+q++ or ++cmd+period++ | Back to the Zephyr shell |

Paddles move while a key is held, and both players can hold keys at the same
time.

## Configuration

The Kconfig options of the game are:

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_MAC_PONG` | `n` | The `zpong` shell command with the drawing code and the frame loop. Depends on `CONFIG_SHELL_BACKEND_MAC` and selects `CONFIG_MAC_PONG_CORE`. |
| `CONFIG_MAC_PONG_CORE` | `n` | The portable game logic (`pong_core.c`) without OS calls; the unit tests build only this. |
| `CONFIG_MAC_PONG_FPS` | `30` | Frames per second (10 to 60). The game speed is per frame, so this also scales the speed. Use a divisor of the 120 Hz system tick. |

`app/zephyr-mac/boards/mac_classic.conf` and
`app/zephyr-mac/boards/mac_se.conf` set `CONFIG_MAC_PONG=y`. Overview of all
features: [Configuration](configuration.md#features).

## Rules

* The first player to reach 11 points wins the match. ++space++ then starts
  a new match.
* After a point the kite waits next to the net until ++space++ serves it.
  The player who lost the point receives the next serve.
* A paddle hit sends the kite back at an angle set by where it hit the
  paddle: a centre hit goes straight, an edge hit leaves at up to 3/4 of the
  horizontal speed.
* Each paddle hit adds 1/4 pixel per frame of speed. The speed starts at
  5 pixels per frame and stops rising at 13 pixels per frame.
* In demo mode the computer plays every side whose keys are not held. It
  serves on its own after one second, and starts a new match four seconds
  after a match ends.

![Pong field with the score 0 1, the messages 'Point for player 2' and 'Space serves the kite' above the centre and the kite waiting right of the net](screenshots/pong-point.png)
/// caption
After a point: the kite waits next to the net, on the side away from the
receiver.
///

## How it works

`zpong` takes over the screen and the ADB keyboard with
`shell_mac_suspend(true)`, the same way `opencode` does, and hands them back
with `shell_mac_suspend(false)`: the screen is cleared and `printk` output
goes to the screen again. See
[Adding a full-screen program](development.md#adding-a-full-screen-program).

The game reads the press and release events of the ADB keyboard driver
(`INPUT_EV_KEY`, value 1 or 0), not character repeat. That is why both
players can hold keys at the same time.

The code is in these files:

| File | Content |
|---|---|
| `modules/mac-classic/include/mac/pong.h` | Game logic API, geometry, fixed point |
| `modules/mac-classic/subsys/games/pong/pong_core.c` | Logic without OS calls: paddles, kite physics (24.8 fixed point), walls, swept paddle test (no tunnelling at any speed), scoring, the states READY, PLAY, PAUSED and OVER, autopilot |
| `modules/mac-classic/subsys/games/pong/pong_draw.c` | Frame buffer drawing: kite sprite (XOR), paddles, score digits, net |
| `modules/mac-classic/subsys/games/pong/pong_shell.c` | `zpong` command, keyboard state, 30 fps frame loop, statistics |
| `tests/games/pong` | ztest unit tests of the logic |
| `tests/e2e/snow_pong.sh`, `tests/e2e/snow_pong.py` | End-to-end test in snow-headless |

### Drawing

The 68000 runs at 7.83 MHz, so the game draws as little as possible:

* The game draws straight into the 512x342 1-bit frame buffer (0x3FA700,
  64 bytes per row). The full screen is drawn only once, at the start (walls,
  net, labels).
* Each frame changes only the paddle rows that moved (paddles are one byte
  wide and byte aligned), redraws a score only when it changed, and moves
  the kite.
* The kite is XORed, so erasing it is exact where it crosses the net.
  `pd_kite_move()` erases the old kite and draws the new one in a single
  pass per scanline (a 6-byte delta per row, one write per byte). The beam
  never shows two kites or none, so there is no flicker.
* When a paddle or a message could touch the box of the kite, the kite is
  taken off first and drawn again afterwards.
* The kite is a 16x16 1-bit sprite: two tail phases, mirrored when it flies
  left. Each row is drawn as 3 bytes, shifted by `x & 7`, clipped at the
  screen edges. The art is ASCII in `pong_draw.c`, turned into bits at start.
* Score digits are a 3x5 font scaled to 8x6 pixels per dot, so every write is
  a whole byte.
* Messages ("Point for player 1", "Paused", "Player 2 wins 11:7 - Space to
  play again, Q/Esc to quit") use the mactext font through `mt_put_str`.
  Only the cells of the old and new text are drawn, then the net is
  repaired.
* `pong_draw.c` is built with `-O2` (the application is built with `-Os`).
  This cut the drawing time per frame by more than half.

### Timing and memory

* The logic is integer and fixed point only, without floats.
* Frame timing comes from a periodic `k_timer` (4 ticks of the 120 Hz system
  tick give 30 fps). The VIA driver does not expose the 60 Hz VBL interrupt.
* If a frame is late, the game steps catch up (up to 4 per frame), so the
  speed stays the same.
* RAM: game state 40 bytes, statistics 28 bytes, sprite frames 128 bytes.

### Performance

When the game ends, the serial console (SCC A) gets one line with the
statistics:

```text
zpong: 1001 frames in 33333 ms = 30.0 fps, 0 late, 2374 us/frame avg, 55748 max, score 0:1
```

The screen gets a short version:

```text
zpong: score 0:1, 30.0 fps (1001 frames), 7% of the frame time busy
```

`us/frame avg` is the time from the timer wake-up to the end of drawing. It
includes interrupts and higher-priority threads (ADB, network) that run in
that window. The maximum is a frame that draws a message (about 50 glyphs
through mactext). Messages appear only while the kite stands still, or on
the first frame after a serve or resume. If such a frame is late, the next
frame catches up the steps.

Measured in Snow (emulated Mac SE, 7.8336 MHz, emulated time) by
`tests/e2e/snow_pong.sh`:

* Demo play: 30.0 fps with 0 late frames and about 2.4 ms busy per frame
  (7% of the 33.3 ms budget).
* Two-player play: 29.8 fps over the whole session; the 2 late periods are
  the message frames.

## Tests

The tests need the [development environment](development.md#environment)
(`. tools/env.sh`); all tests are listed in [Testing](testing.md).

```shell
west twister -T tests/games/pong -p native_sim -p qemu_m68k/qemu_virt_m68k_m68000
tests/e2e/snow_pong.sh
```

The first command runs the 12 unit tests of the logic with
[twister](glossary.md#twister) on [native_sim](glossary.md#native-simulator) and
on the QEMU 68000 board (`tests/games/pong/testcase.yaml` also allows
`native_sim/native/64`). They cover the start state, the serve, paddle
movement, wall bounces, paddle hits and the bounce angle, a miss without
tunnelling, the speed limit, points and the serve direction, the end of a
match, pause and the autopilot.

The second command builds the `mac_se` emulator image (`emu.conf`) and runs
the end-to-end test in Snow. It writes the screenshots
`docs/screenshots/pong-*.png` unless `--shots <dir>` names another
directory. For a build from a git worktree see
[Builds from a git worktree](development.md#builds-from-a-git-worktree).

The Snow test plays on the emulated ADB keyboard (keydown and keyup). It
reads the game state (`zpong_game`, `zpong_stats`) and the frame buffer from
emulator memory. With the guest stopped, it checks the walls, the net and the
paddles at their game-state positions, the kite, and that nothing else is
on the screen (no XOR trails). It also plays a demo rally, quits with
++esc++ and ++cmd+q++, and requires at least 29 fps (`--min-fps`).

## Limits

* All figures on this page are from Snow; the frame rates of `zpong` on the
  real Mac are not measured.
* The 60 Hz VBL interrupt is not used, so frames are timed by the 120 Hz
  system tick and are not synchronised to the beam.

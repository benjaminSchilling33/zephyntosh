---
title: "40C3 demo (zdemo)"
description: "zdemo, a demoscene-style demo for the 40th Chaos Communication Congress on a 68000 Mac: seven parts in 2:40, 512x342, 1 bit."
---

# zdemo: a 40C3 demo for the compact Mac

`zdemo` is a demoscene-style demo for the 40th Chaos Communication Congress
(40C3). It runs on Zephyr on the Mac Classic and the Mac SE (68000, 512x342,
1 bit) and shows seven parts in 2 minutes and 40 seconds, without sound.

**Status:** <span class="status-hw">real Mac</span> it runs on the
Macintosh Classic. <span class="status-emu">emulator</span> the tests and
all figures on this page are from [Snow](glossary.md#snow); the frame rates
on the real Mac are not measured.

## Use

You need the Zephyr shell on the Mac screen (see
[First boot](first-boot.md)) and an [ADB](glossary.md#adb) keyboard. The
demo works only in the shell on the Mac screen; in any other shell it prints
`zdemo runs on the Mac screen shell only`.

1. At the `mac:~$` prompt, type `zdemo` and press ++"Return"++.
2. Wait while the screen shows `precalc...` and a progress bar (5 to 10 s
   in Snow). Later runs in the same session skip most of this step.
3. Watch the demo. ++space++ skips to the next part.
4. Press ++q++ to return to the Zephyr shell before the end.

You should see the seven parts of [Parts](#parts) in order. After the
credits the demo returns to the Zephyr shell on its own. The shell then
prints one line per part with its frame count, its frame rate and the share
of the time that the CPU spent drawing, and a line with the total.

All arguments: [zdemo](shell-commands.md#zdemo).

## Keys

The demo uses these keys:

| Key | Action |
|---|---|
| ++space++ | Skip to the next part (in loop mode: after the credits, back to part 1) |
| ++q++, ++esc++, ++cmd+q++ or ++cmd+period++ | Back to the Zephyr shell |

## Configuration

The Kconfig options of the demo are:

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_MAC_DEMO` | `n` | The `zdemo` shell command with the effects and the timeline loop. Depends on `CONFIG_SHELL_BACKEND_MAC` and selects `CONFIG_MAC_DEMO_CORE`. Needs about 485 KB of static RAM. |
| `CONFIG_MAC_DEMO_CORE` | `n` | The portable math (`demo_core.c`) without OS calls; the unit tests build only this. |
| `CONFIG_MAC_DEMO_MAX_FPS` | `60` | Frame rate cap (10 to 60). Frames are drawn as fast as the effect allows, up to this rate. The default is the refresh rate of the screen. Use a divisor of 120, the rate of the system tick. |

`app/zephyr-mac/boards/mac_classic.conf` and
`app/zephyr-mac/boards/mac_se.conf` set `CONFIG_MAC_DEMO=y`. Overview of all
features: [Configuration](configuration.md#features).

## Parts

The timeline is in `demo_parts[]` (`demo_core.c`). The seven parts are:

| Number | Part | Length | Content |
|---|---|---|---|
| 1 | intro | 14 s | The "40C3" logo assembles from flying blocks (original lettering, 5x7 cells). Then it swings on a sine wave while a light sweep runs over it and stars fly past |
| 2 | vectors | 28 s | Flat-shaded 3D cube and a Zephyr kite, backface culling, 17-level dither, over stars |
| 3 | rings | 16 s | Two sets of concentric rings moving across each other on the whole screen (XOR interference) |
| 4 | rotozoom | 18 s | A rotating, zooming 1-bit texture (a checker with thin lines) in 4x4 cells |
| 5 | twister | 18 s | A twisting square bar, shaded per face, over dithered gradient bars |
| 6 | scroller | 46 s | 4x scaled text with a drop shadow on a double sine wave, between two dither bars |
| 7 | credits | 20 s | Credit lines and two small turning kites |

Only the scroller and the credits show text. The other parts have no title
and no caption line.

<div class="grid" markdown>

![Black screen with stars and the large block letters '40C3', built from square cells. The columns of the letters are shifted up and down along a wave; the '4' is dithered dark grey, the '0' lighter, the 'C' and the '3' are white](screenshots/demo-intro.png)
/// caption
Part 1, intro: the assembled logo swings, with the light sweep and the stars
///

![Starfield with a flat-shaded dithered cube seen from one corner](screenshots/demo-vectors.png)
/// caption
Part 2, vectors: the faces of the cube are shaded with ordered dither.
///

![Black and white interference pattern of two overlapping sets of concentric rings that fills the screen](screenshots/demo-rings.png)
/// caption
Part 3, rings: two ring bitmaps XORed into the frame buffer.
///

![Rotated black and white checker texture drawn in coarse cells in a window in the middle of the black screen](screenshots/demo-rotozoom.png)
/// caption
Part 4, rotozoom: the texture is drawn in 4x4-pixel cells.
///

![Twisted square bar in several dithered grey shades running from the top centre to the lower left over horizontal gradient bars](screenshots/demo-twister.png)
/// caption
Part 5, twister: each face of the bar has its own dither level.
///

![The large scroll text '42 PIXELS, 1 BIT, NO' on a sine wave between a dithered bar at the top and one at the bottom of the screen](screenshots/demo-scroller.png)
/// caption
Part 6, scroller: 4x scaled text with a drop shadow on a double sine wave.
///

![Logo '40C3' above the lines 'made with Zephyr RTOS on a Macintosh Classic', smaller credit lines such as 'code, pixels and words: the Zephyntosh project' and 'greetings to everyone at 40C3 - see you at 41C3!', and a dithered kite at the left and right edge](screenshots/demo-credits.png)
/// caption
Part 7, credits: the last line is still typing in.
///

</div>

All content is original: the effects, the "40C3" lettering, the texts, and
the generic greetings (no real handles). The only third-party asset is the
6x10 font of the text console (X11 misc-fixed, public domain). The demo has
no sound.

## Video

`tools/demo_video.sh` records a run of the demo in Snow as a video.

You need the [development environment](development.md#environment) with
Snow (see
[To run the emulator and the tests](requirements.md#to-run-the-emulator-and-the-tests))
and the Python packages numpy, OpenCV and Pillow, which
`tools/requirements.txt` lists.

1. Record the demo. The script first builds the `mac_se` emulator image
   (`emu.conf`) in `build/demo_mac_se`:

    ```shell
    tools/demo_video.sh
    ```

2. To record again without a new build, for example at three times the
   screen size, set `DEMO_NO_BUILD`:

    ```shell
    DEMO_NO_BUILD=1 tools/demo_video.sh --scale 3
    ```

You should see these files after about 4.5 minutes of recording:

| File | Content |
|---|---|
| `dist/zdemo-40c3.mp4` | The whole run (2:40), 1024x684 (2x nearest neighbour), 30 fps, about 260 MB |
| `dist/zdemo-40c3.gif` | A preview of 3 s per part at 2x, 15 fps, about 3 MB |
| `docs/screenshots/demo-*.png` | One keyframe per part (1 bit, 512x342) |

`--scale 3` gives 1536x1026 at about 2.5 times the size.

## How it works

`zdemo` takes over the screen and the ADB keyboard with
`shell_mac_suspend(true)`, like `zpong` and `zblocks`, and gives both back
with a clean screen when it ends. See
[Adding a full-screen program](development.md#adding-a-full-screen-program).

Each part fades in and out. Animation is a function of the demo clock (the
cycle counter), not of the frame count, so a slow frame does not slow the
demo down: it only drops frames. Before the first frame, a precalc step
builds the tables, textures and pre-shifted bitmaps.

The code is in these files:

| File | Content |
|---|---|
| `modules/mac-classic/include/mac/demo.h` | Portable API: tables, 3D, dither, easing, timeline, effect parameters |
| `modules/mac-classic/subsys/demo/demo_core.c` | The math, without OS calls (unit-tested) |
| `modules/mac-classic/subsys/demo/demo_draw.c`, `modules/mac-classic/subsys/demo/demo_draw.h` | 1-bit primitives: spans, polygons, lines, text, dither rectangles, dirty boxes, fades |
| `modules/mac-classic/subsys/demo/demo_fx.c` | The effects: per-part enter and frame functions, sliced precalc |
| `modules/mac-classic/subsys/demo/demo_shell.c` | `zdemo` command, keys, timeline loop, frame cap, statistics, `zdemo bench` |
| `tests/demo/core` | ztest unit tests of the math |
| `tests/e2e/snow_demo.sh`, `tests/e2e/snow_demo.py` | End-to-end test in snow-headless |
| `tools/demo_video.sh`, `tools/demo_video.py` | Video, GIF and keyframes |

Size in the `mac_se` emulator image (`emu.conf`): 30 KB of code and about
485 KB of static RAM. Most of the RAM holds the tables: twister rows 96 KB
and masks 24 KB, ring bitmaps 100 KB, rotozoom texture 2 x 64 KB, scroller
strips 3 x 18 KB, logo columns of the intro 35 KB, back buffer 21 KB. There
is no heap. The 4 MB Mac has
room; a 1 MB Mac would not.

### Drawing

`zdemo bench` measures how many of the nominal 7.83 MHz the frame loop
gets. In Snow, before the interrupt-overhead reduction described in
[Performance](#performance), that was about 3.2 MHz. The rest goes to the
timer, ADB and entropy interrupts and to RAM shared with the video. At that
rate a full screen of long stores costs about 28 ms, and a full-screen copy
about 50 ms. The effects are built around that:

* No part clears or copies the whole screen in a frame. The intro, vectors
  and credits draw into a back buffer and copy only dirty boxes (the union
  of the box of the last and of the current frame when they overlap). Stars
  and flying blocks are XORed. Static text is drawn once.
* Intro, second half: all blocks of a logo column move together, so a
  column is one strip of 16 pixels. Each column has four pre-drawn strips,
  one per grey level, with black rows above and below. A frame copies the
  columns that moved or changed their level straight to the screen, two
  bytes per row, without an erase and without the back buffer. The stars
  are XORed into the screen around them.
* Rings: four pre-shifted bitmaps (4-pixel steps, rows doubled, built with
  mirror symmetry). A frame XORs two of them into the frame buffer.
* Rotozoom: 4x4-pixel cells in a 320x224 window. A per-frame offset table
  turns a texel fetch into an add and an indexed load. The texture is
  stored twice, pre-masked for the left and right nibble.
* Twister: one table row per angle, position and dither row, drawn once at
  shift 0 and then bit-shifted. Rows go in pairs. The background bar is
  rewritten only where it changed.
* Scroller: a 1024-pixel ring strip in four copies, shifted by 2 pixels,
  and pre-masked per nibble. Glyphs go into the strip just before they
  scroll in. A 4-pixel column writes only the rows it covers and the rows
  it left.
* Hot paths avoid 32-bit `*` and `/` (library calls of hundreds of cycles
  on the 68000). They use 16x16 multiplies (`MUL16`), a sine table, a 1/z
  table and an easing reciprocal. `demo_core.c`, `demo_draw.c` and
  `demo_fx.c` are built with `-O2`.

### Performance

When the demo ends, the serial console (SCC A) gets one line per part and a
total line. The screen gets a short version.

```text
zdemo: part 3 rings: 428 frames in 16015 ms = 26.7 fps, draw 35497 us/frame avg (28.1 fps possible), 46687 max, cpu 94%
zdemo: 2632 frames in 160023 ms, precalc 5204 ms, 0 skips, 0 loops
```

"draw" is the time `fx_frame()` takes, interrupts included. "cpu" is the
share of the part's time that went into drawing; the rest is the wait for
the frame timer.

The demo uses the whole CPU. The frame cap is 60 frames per second, the
refresh rate of the screen, and no part reaches it: every part draws its
next frame as soon as the frame timer allows, and the drawing takes 89 to
97 % of the time. A faster effect therefore shows as a higher frame rate,
not as idle time.

The frame rates depend on the CPU share that the interrupt handlers leave.
The following table has two measurements, both in Snow (emulated Mac SE,
7.8336 MHz, emulated time) with `tests/e2e/snow_demo.sh`: before and with
the interrupt-overhead reduction in the ADB, entropy and VIA drivers.

| Measurement | Before the reduction | With the reduction | CPU drawing |
|---|---|---|---|
| intro | 14.9 fps (draw 52 ms per frame) | 24.3 fps (draw 37 ms per frame) | 89 % |
| vectors | 5.8 fps (draw 166 ms per frame) | 10.9 fps (draw 89 ms per frame) | 97 % |
| rings | 15.3 fps (draw 61 ms per frame) | 26.7 fps (draw 35 ms per frame) | 94 % |
| rotozoom | 9.1 fps (draw 105 ms per frame) | 16.8 fps (draw 57 ms per frame) | 96 % |
| twister | 7.0 fps (draw 139 ms per frame) | 13.1 fps (draw 74 ms per frame) | 97 % |
| scroller | 7.0 fps (draw 138 ms per frame) | 17.2 fps (draw 56 ms per frame) | 96 % |
| credits | 6.0 fps (draw 160 ms per frame) | 11.2 fps (draw 87 ms per frame) | 97 % |
| Precalc | 9.5 s | 5.2 s | |
| Frame loop in `zdemo bench`, of the nominal 7.83 MHz | about 3.2 MHz | about 4.6 MHz |

The reduction is part of the current drivers. The two right columns and
the example lines above are from a run of the current demo. The left column
is from an earlier version of the demo, which had titles and captions, a
longer intro with a logo that stood still, and rings on 322 instead of 342
rows. Within the intro the frame rate differs: 14 to 18 frames per second
while the blocks fly in, and about 22 while the logo swings.

### Video recording

`tools/demo_video.py` runs snow-headless from a generated command script
(no network card). The script waits for the Zephyr shell, types `zdemo`,
and then repeats three commands: `screenshot`, `info` (the cycle count) and
`waitms 33`. Every 15th sample it also reads `zdemo_state` to get the part
and to find where the demo starts and ends.

Screenshots and `info` take no emulated time, and a script runs at full
emulator speed, so recording takes about 4.5 minutes. The samples (about 24
per emulated second) are then resampled to 30 fps on the emulated clock.
The video therefore shows the speed of the emulated Mac, including tearing
(the demo does not wait for the vertical blank).

The only MP4 encoder in the OpenCV of the project's Python environment is
MPEG-4 Part 2 (`mp4v`), and dithered 1-bit frames compress poorly with it.

## Tests

The tests need the [development environment](development.md#environment)
(`. tools/env.sh`); all tests are listed in [Testing](testing.md).

```shell
west twister -T tests/demo -p native_sim -p native_sim/native/64 -p qemu_m68k/qemu_virt_m68k_m68000
tests/e2e/snow_demo.sh
DEMO_BOARD=mac_classic tests/e2e/snow_demo.sh
```

The first command runs the unit tests with the Zephyr test runner
([twister](glossary.md#twister)) on [native_sim](glossary.md#native-simulator)
(32 and 64 bit) and on the QEMU 68000 board. The second command builds the
`mac_se` emulator image (`emu.conf`) and runs the end-to-end test in Snow.
The third command does the same with the `mac_classic` image. For a build
from a git worktree see
[Builds from a git worktree](development.md#builds-from-a-git-worktree);
`snow_demo.sh` handles that case on its own.

The 20 unit tests cover:

* the sine table (exact points, symmetry, sin^2 + cos^2), reciprocals, the
  integer square root and the PRNG
* rotation axes and length, projection, backface culling of the cube (one
  face straight on, 1 to 3 from any side), shading
* dither levels (white pixel counts, ordered)
* easing (including the division-free variant), the timeline, fades
* the logo cells, the starfield
* ring spans against a brute-force pixel test
* rotozoom steps, twister faces, and the scroller layout and wave

The Snow test checks the following:

* It boots, then runs `zdemo` to the end.
* In every part, with the guest stopped, it reads `zdemo_state` and the
  frame buffer three times. The part must be the expected one, the screen
  must change between the samples, and it must be neither empty nor full.
  All parts must hash differently.
* The demo clock follows emulated time, the demo returns to the Zephyr
  shell after the credits, and each part prints its serial statistics line
  with at least `--min-fps` (default 4).
* In `zdemo loop 6`, ++space++ goes to part 7, ++space++ again wraps to
  part 1 (loops = 1), ++q++ quits, and the keyboard is back at the shell.
* `zdemo 3` ends with ++esc++ and `zdemo 5` with ++cmd+q++.

## Limits

* All figures on this page are from Snow; the frame rates of `zdemo` on the
  real Mac are not measured. The real Mac has the same video contention,
  but its interrupt load may differ.
* The goal is 15 to 25 fps. With the interrupt-overhead reduction the
  intro, rings, rotozoom and the scroller reach 17 to 27 fps; vectors,
  twister and credits stay at 10 to 13 fps. The limit is the CPU share left
  by the interrupt handlers (see `zdemo bench`).
* The demo does not wait for the vertical blank, and it draws a frame
  directly into the frame buffer over several screen refreshes. Frames
  therefore tear. The scroller shows it most: a letter at the place the
  drawing has reached can look split for one refresh.
* The demo has no sound.

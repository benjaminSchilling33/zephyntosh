---
title: "Testing"
description: "How to run the tests of Zephyntosh: unit and driver tests with twister, end-to-end tests in Snow, tests of the PC programs and the documentation checks."
---

# Testing

Zephyntosh has three layers of tests: unit and driver tests under
[twister](glossary.md#twister) on [native_sim](glossary.md#native-simulator) and
QEMU, end-to-end tests that boot the image in
[Snow](glossary.md#snow), and tests of the programs on the PC. This page
shows how to run them. You need the build environment of
[Development environment](development.md#environment); the end-to-end tests
also need the emulator ([Emulator](emulator.md#setup)).

!!! info "What the emulator cannot show"

    Snow is not the real Mac. What has been verified on the Macintosh
    Classic, and what only the real Mac shows, is in
    [Status on the real Mac](hardware.md#status-on-the-real-mac).

## Unit and driver tests

To run all suites on the three test platforms:

```shell
. tools/env.sh
west twister -T tests -p native_sim -p native_sim/native/64 -p qemu_m68k/qemu_virt_m68k_m68000
```

You should see twister report every suite as passed or filtered. The
following table lists the suites.

| Suite | Covers |
|---|---|
| `tests/maccon/core` | the protocol, scrollback, line editor, key decoder and user interface of the terminal ([opencode terminal](maccon.md#tests)) |
| `tests/drivers/scsi_ncr5380`, `tests/drivers/eth_daynaport` | the 5380 and DaynaPORT drivers against a software model of the 5380 as wired in the Mac and of a BlueSCSI DaynaPORT ([SCSI and DaynaPORT](scsi-net.md#tests)) |
| `tests/net/daynaport_e2e` | Zephyr's IPv4 stack over that model: DHCP, ping, UDP |
| `tests/drivers/adb` | the ADB driver ([ADB](adb.md#tests)) |
| `tests/drivers/mactext` | the text renderer against a pixel reference |
| `tests/games/pong`, `tests/games/snake`, `tests/games/blocks` | the logic of the games |
| `tests/demo/core`, `tests/web/core`, `tests/lib/floppy` | the portable logic of the demo, of `zweb` and of the floppy codec |

The regression for the [Zephyr patches](patches.md#tests) runs on the QEMU
68000 and 68010:

```shell
tools/arch-twister.sh <outdir>
```

`<outdir>` is the directory for the twister output.

From a git worktree, pass the module list to twister
([Builds from a git worktree](development.md#builds-from-a-git-worktree)).

## End-to-end tests in Snow

Each script builds `app/zephyr-mac`, boots it in `snow-headless`, types on
the emulated ADB keyboard and checks the screen (the state of the program
and the frame buffer, read from emulator memory), the serial console and
the network. The following table lists the scripts.

| Command | Covers |
|---|---|
| `tests/boot/test_boot.sh [--no-build] [<scenario>...]` | ZBoot, the console, the fatal error dump, reboot, a key that boots another disk ([Boot and ZBoot](boot.md#tests)) |
| `samples/adb_echo/snow_echo.sh` | the ADB keyboard and mouse ([ADB](adb.md#tests)) |
| `tests/e2e/snow_maccon_e2e.sh [--prompts 0\|1\|2]` | boot, shell, `opencode` with macterm, back to the shell, `macos`. With `--prompts 1` it sends one real prompt ([opencode terminal](maccon.md#tests)). |
| `tests/e2e/snow_ota.sh` | an MCUmgr upload, test boot, revert, confirm, a corrupt and an interrupted upload ([OTA updates](ota.md#tests)) |
| `tests/e2e/snow_web.sh [--no-external]` | `zweb` with a local zwebproxy ([Web browser](zweb.md#tests)) |
| `tests/e2e/snow_pong.sh`, `tests/e2e/snow_snake.sh`, `tests/e2e/snow_blocks.sh` | the games ([zpong](zpong.md#tests), [zsnake](zsnake.md#tests), [zblocks](zblocks.md#tests)) |
| `tests/e2e/snow_demo.sh` | `zdemo` ([40C3 demo](zdemo.md#tests)) |
| `tests/e2e/snow_floppy.sh` | the floppy driver ([Floppy disks](floppy.md#tests)) |

Most scripts accept the following options and variables.

| Option or variable | Meaning |
|---|---|
| `--control <port>` | control port of the emulator; use distinct ports to run several tests at once |
| `--shots <dir>` | directory for the screenshots; without it they go to `docs/screenshots/` |
| `BLOCKS_BOARD=mac_classic`, `DEMO_BOARD=mac_classic`, `FLOPPY_BOARD=mac_classic` | run the `mac_classic` image in Snow instead of the `mac_se` emulator image |
| `SNAKE_BOARD=mac_classic SNAKE_EMU=0`, `WEB_HW=1` | the same for `snow_snake.sh` and `snow_web.sh` |

### Timing in the test scripts

Two properties of Snow matter when you write or change a test script:

* **Control commands take emulated time.** At `speed video` the emulated
  Mac keeps running between control commands, so each command (a memory
  read, `keyup`) can cost tens to hundreds of milliseconds of emulated time
  on a busy host: a hold of `waitms 80` was seen to last 270 ms. Do not let
  a check depend on how many frames pass between two commands. Stop at a
  breakpoint (for example the step function of the game) when the exact
  moment matters, and keep timed game logic (lock delays, flashes) out of
  the window between commands. An apparent double key press in the
  hard-drop check of zblocks was this: one press and one release on ADB,
  and the piece locked by itself before ++space++ arrived.
* **A stopped CPU ignores the keyboard.** Snow ignores keyboard events
  while the CPU is stopped ("Ignoring keyboard input while stopped" in the
  log of Snow), and `key` and `waitms` wait for emulated time. Press keys
  before you set a breakpoint, and remove a breakpoint while the CPU is
  stopped, then `run`. With `run` first, the emulated Mac can hit the
  breakpoint again and stay stopped. The game tests connect with a timeout
  of 120 s, so that an emulated Mac left stopped fails the test instead of
  hanging it.

## Host-side tests

The tests of zwebproxy run offline:

```shell
python3 tools/webproxy/test_zwebproxy.py
```

The terminal test runs the native_sim build of the application against a
macterm of its own:

```shell
west build -b native_sim app/zephyr-mac -d build/native
python3 -I tests/e2e/maccon_native_e2e.py --exe build/native/zephyr/zephyr.exe --port 2424 \
    --prompts 0 --macterm "python3 host/macterm/macterm.py --host 127.0.0.1 --port 2424 \
    --dir /tmp/macterm-test-dir --width 84 --rows 30"
```

!!! warning "Never point a test macterm at port 2323"

    That is the port of the macterm in use. Pick another port for tests,
    such as 2424 above.

## Documentation

```shell
python3 -I tools/check_docs.py
python3 -I tools/check_docs.py --orphans
zensical build --clean
```

The first command checks the relative links, images and anchors in all
Markdown files. The second also lists screenshots that no page mentions.
The third builds the site and stops on a broken link or anchor. How to set
up Zensical is in [Documentation](development.md#documentation).

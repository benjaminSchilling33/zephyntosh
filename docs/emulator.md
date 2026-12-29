---
title: "Emulator"
description: "The Snow emulator setup of Zephyntosh: installation, ROM, running an image, the options of snow-headless, the control commands, networking, MAME and the limits."
---

# Emulator

Zephyntosh is developed and tested in [Snow](glossary.md#snow), which
emulates a Macintosh SE FDHD with a 68000 and 4 MB of RAM. `snow-headless`
is this project's scriptable runner on top of the Snow core: it boots raw
SCSI disk images, attaches a DaynaPORT on SCSI ID 4 behind a NAT that needs
no root rights, and takes commands from scripts or a TCP port. The tooling
is in
[`emu/`](https://github.com/benjaminSchilling33/zephyntosh/tree/main/emu).
This page is the reference for it. The end-to-end tests that use it are in
[Testing](testing.md#end-to-end-tests-in-snow).

The following table lists the versions this page was tested with.

| Component | Version |
|---|---|
| Snow core | commit `ff87e57` (master of 2026-12-27, after v1.6.0), pinned in `emu/setup-snow.sh` |
| Rust toolchain | 1.95.0, pinned in `emu/snow-headless/rust-toolchain.toml` |
| ROM | Macintosh SE FDHD, built from [mac_rom](https://github.com/jonathanschilling/mac_rom) |
| Host | Linux x86_64 (Debian 13 under WSL2) |

Why the SE stands in for the Classic is explained in
[Design](design.md#the-se-in-the-emulator-the-classic-as-the-target).

## Setup

You need git, [rustup](https://rustup.rs) and network access for the clone
and the crates ([Requirements](requirements.md#to-run-the-emulator-and-the-tests)).

1. Build the runner:

    ```shell
    emu/setup-snow.sh
    ```

2. Put a ROM into `emu/roms/` ([ROM](#rom)).

You should see `built <path>/emu/bin/snow-headless` at the end. The script
clones Snow into `emu/src/snow/`, checks out the pinned commit and runs
`cargo build --release` in `emu/snow-headless/`. A clean build takes about
14 minutes.

The following table shows what is in the repository and what is created
locally. Nothing in the second group is committed.

| Path | Content | In the repository |
|---|---|---|
| `emu/snow-headless/` | source of the runner (MIT) | yes |
| `emu/setup-snow.sh`, `emu/run-snow.sh`, `emu/run-snow-gui.sh`, `emu/run-mame.sh` | setup and start scripts | yes |
| `emu/scripts/snowctl.py` | client and Python library for the control port | yes |
| `emu/scripts/prepare-mame-roms.py` | converts the ROMs to MAME's layout | yes |
| `emu/src/snow/` | Snow checkout | no |
| `emu/bin/snow-headless` | the built runner | no |
| `emu/roms/` | your ROMs | no |
| `emu/disks/` | other disk images | no |
| `emu/opt/` | optional: the Snow GUI release and MAME | no |
| `emu/logs/` | serial logs, when `tools/env.sh` is not sourced | no |
| `emu/screenshots/` | pictures written by the scripts in `emu/tests/` and by MAME | no |

## ROM

!!! warning "Bring your own ROM"

    Snow needs a ROM image that you supply yourself. Build one from
    [mac_rom](https://github.com/jonathanschilling/mac_rom).

Put the ROM into `emu/roms/` (or the directory in `ZOM_ROM_DIR`). Snow
recognises a ROM by its SHA-256. The following table lists the file names
that `emu/run-snow.sh` looks for, in this order.

| File | Model in Snow |
|---|---|
| `rom-mac_se_fdhd.bin` | `SeFdhd` |
| `rom-mac_se.bin` | `SE` |
| `rom-mac_plus_v3.bin` | `Plus` |

To use another file, set `ROM`:

```shell
ROM=<rom-file> emu/run-snow.sh <disk.hda>
```

`<rom-file>` is the path of the ROM, `<disk.hda>` the disk image. Snow also
detects a Macintosh Classic ROM. Zephyntosh needs the SE FDHD or the SE
ROM; the Macintosh Plus has no ADB.

## Running

You need a built `emu/bin/snow-headless`, a ROM and an image for the
emulator ([Development environment](development.md#building)).

1. Boot the image from a throw-away copy, in real time:

    ```shell
    HD_ID=1 HD_COPY=1 emu/run-snow.sh build/se/zephyr/zephyr-mac.hda
    ```

2. In a second terminal, type on the emulated keyboard and take a
   screenshot through the control port:

    ```shell
    emu/scripts/snowctl.py "wait 20" "type help\n" "wait 2" "screenshot /tmp/s.png"
    ```

You should see the Zephyr boot banner and the output of `help` in the
picture. The serial console of the image is written to
`$ZOM_LOGS/serial.log` (`emu/logs/serial.log` without `tools/env.sh`).

!!! warning "Use `HD_COPY=1`"

    Without it, writes of the emulated Mac go straight into the image
    file.

To run a script as fast as possible and exit:

```shell
HD_ID=1 HD_COPY=1 CONTROL= SPEED=fast emu/run-snow.sh build/se/zephyr/zephyr-mac.hda \
    --script <script.snow> --exit-after-script
```

`<script.snow>` is a text file with one [control command](#control-commands)
per line.

For `opencode` in Snow, run macterm on the PC at the port that the image
uses ([opencode terminal](maccon.md#use)); for `zweb`, run zwebproxy
([Web browser](zweb.md#use)).

### Variables of run-snow.sh

`emu/run-snow.sh [<disk.hda>] [<options>]` passes everything after the disk
image to `snow-headless`. The following table lists the environment
variables it reads.

| Variable | Default | Meaning |
|---|---|---|
| `ROM` | first file found in `ZOM_ROM_DIR` | ROM image |
| `ZOM_ROM_DIR` | `emu/roms` | directory of the ROMs |
| `SNOW_HEADLESS` | `emu/bin/snow-headless` | the runner |
| `RAM_MB` | 4 | RAM size |
| `HD_ID` | 0 | SCSI ID of the disk image |
| `HD_COPY` | 0 | 1 = boot from a throw-away copy in `$TMPDIR` |
| `DAYNA_ID` | 4 | SCSI ID of the DaynaPORT; empty = none |
| `NET` | `nat` | link of the DaynaPORT |
| `CONTROL` | 5555 | TCP port for control commands; empty = none |
| `SPEED` | `video` | `video` = real time, `fast` = as fast as possible |
| `SERIAL_LOG` | `$ZOM_LOGS/serial.log` | file for the captured serial output |

### Options of snow-headless

The following table lists the options; `snow-headless --help` prints them
too.

| Option | Meaning |
|---|---|
| `--rom <file>` | ROM image (required) |
| `--model <name>` | Mac model; default: detected from the ROM |
| `--ram-mb <n>` | RAM in MB (default 4) |
| `--hd [<id>=]<file>` | raw SCSI disk image; repeatable; the ID defaults to 0 |
| `--hd-copy` | run the disks from throw-away copies |
| `--floppy <file>` | floppy image to insert at start; repeatable (slots 1, 2, 3) |
| `--drive <slot>=400k\|800k\|superdrive` | another drive type in a slot |
| `--daynaport <id>` | attach a DaynaPORT at this SCSI ID |
| `--net nat\|down\|tap:<interface>` | link of the DaynaPORT (default `nat`) |
| `--mac <address>` | MAC address of the DaynaPORT (default: random `00:80:19:xx:xx:xx`) |
| `--nat-net <address>/<prefix>` | gateway of the NAT (default `10.0.0.1/8`) |
| `--no-host-at-gateway` | do not forward traffic for the gateway to the host |
| `--pcap <file>` | capture the DaynaPORT traffic from the start |
| `--serial-a tcp:<port>\|pty`, `--serial-b tcp:<port>\|pty` | bridge an SCC channel; without a bridge the output is captured |
| `--serial-log <file>`, `--serial-echo` | write captured serial output to a file, or echo it to standard error |
| `--script <file>` | command script; repeatable |
| `--stdin` | read commands from standard input |
| `--control <port>` | listen for commands on `127.0.0.1:<port>` |
| `--exit-after-script` | quit when the last script has finished |
| `--timeout <seconds>` | quit with exit code 3 after this many emulated seconds |
| `--speed video\|fast\|accurate` | emulation speed (default `video`) |
| `--break <hex-address>` | breakpoint set at start; repeatable |
| `--start-stopped` | start with the CPU stopped at the reset vector |
| `--screenshot-on-exit <file>` | write a screenshot when exiting |
| `--mouse relative\|absolute\|off` | mouse mode (default `relative`) |
| `--pram <file>` | file that keeps the parameter RAM |

!!! warning "Do not use `--mouse absolute` with Zephyr"

    In that mode Snow patches low-memory globals of Mac OS, which is
    Zephyr's memory.

Without a DaynaPORT, `fast` runs at about 8 times real time (60 s of
emulated boot take about 8 s); with the DaynaPORT at about 1.4 times.
Times in commands are emulated seconds at 7.8336 MHz.

## Control commands

Scripts (`--script`), standard input and the control port accept the same
line commands. Commands run one at a time, and a waiting command blocks the
ones after it. On the control port every reply ends with a line that
contains only `.`. In a script a failed command logs a warning and sets the
exit code 1. `emu/scripts/snowctl.py` is a client and a Python library
(`from snowctl import Snow`).

The following table lists the commands.

| Command | Purpose |
|---|---|
| `wait <seconds>`, `waitms <milliseconds>` | let emulated time pass |
| `screenshot <file.png>` | PNG of the 512 × 342 screen |
| `screen-hash` | hash of the frame, for comparisons |
| `key <name>[+<name>...] [<hold-seconds>]` | press and release a chord, for example `key return` or `key cmd+opt+esc`. Names: `cmd`, `opt`, `ctrl`, `shift`, `capslock`, `esc`, `tab`, `return`, `delete`, `space`, `up`, `down`, `left`, `right`, or a single character. |
| `keydown <name>`, `keyup <name>`, `release-all` | raw key events |
| `type <text>` | type text with the US layout; escapes `\n`, `\t`, `\\` |
| `mouse <dx> <dy>` | move the mouse by `<dx>` and `<dy>` counts (signed, up to 32767). The button stays as it is: a move after `mousedown` is a drag. |
| `mousedown`, `mouseup` | press and hold the mouse button, release it; no movement. The button stays down until `mouseup`, `click`, `release-all` or `reset`; `key` and `type` leave it down. |
| `click` | press the mouse button and release it after 0.1 s |
| `mouse abs <x> <y>` | a position on the screen, for `--mouse absolute` |
| `serial a\|b <text>` | inject bytes into an SCC receiver; escapes `\r`, `\n`, `\xNN` |
| `wait-serial a\|b <timeout-seconds> <text>` | wait for text in the captured serial output; fails on timeout |
| `serial-read a\|b`, `serial-clear a\|b` | print or skip the captured output since the last match |
| `stop`, `run`, `reset`, `step [<n>]`, `stepover`, `stepout` | run control; `stop` and `step` reply with the registers |
| `regs` | D0 to D7, A0 to A7, PC, SR, USP, SSP |
| `break <hex>`, `unbreak <hex>`, `breakpoints` | execution breakpoints |
| `break-exc <n>`, `unbreak-exc <n>` | break on exception vector number `<n>` (2 = bus error, 3 = address error, 4 = illegal instruction) |
| `break-irq <level>` | break on an interrupt level |
| `wait-stop [<timeout-seconds>]` | wait until a breakpoint stops the CPU (wall-clock timeout) |
| `mem <hex> [<length>]` | hex dump of memory |
| `dis [<hex>] [<n>]` | disassembly |
| `dump <hex> <length> <file>` | write memory to a file |
| `poke <hex> <bytes>...`, `setpc <hex>` | write memory, set the program counter |
| `history on\|off\|dump [<file>]` | instruction trace: the last 10 000 instructions and exceptions, disassembled |
| `pcap start <file>`, `pcap stop` | capture of the DaynaPORT traffic |
| `link nat\|down` | link of the DaynaPORT |
| `floppy [<slot>] <file>`, `eject [<slot>]` | insert or eject a floppy image. Slot 1 (default) is the internal drive selected with VIA PA4 low, 2 the external drive, 3 (SE) the internal drive with PA4 high. |
| `speed video\|fast\|accurate` | emulation speed |
| `prog-key` | the programmer's interrupt switch |
| `info`, `echo <text>`, `quit [<code>]` | state, a text reply, exit |

The mouse commands arrive in the order in which they were given, also
without a `wait` between them:

```text
mousedown
mouse 200 100
mouseup
```

Snow's ADB mouse puts at most 31 counts per axis into one report and keeps
the rest for the next reports, while a button change goes into the next
report at once. The runner therefore sends a larger move in parts of at
most 31 counts along the straight line, and leaves 20 ms of emulated time
between two mouse events (a part of a move, a press, a release). A command
that has to wait for this replies when its last event is sent. While the
CPU is stopped no emulated time passes, and the mouse commands are sent at
once: all counts arrive after `run`, but a button change can then arrive
before the movement that was given first.

Measured in Snow with `samples/adb_echo` ([ADB](adb.md#tests)): the ADB
mouse driver reports exactly the counts of the commands, with the same
signs, for moves of up to 1000 counts in each direction. Each mouse event
is one report, one every 35 ms, so a move covers 31 counts in 35 ms. All
movement between `mousedown` and `mouseup` is reported while the button is
down.

The following example stops at the entry of the ZBoot trampoline and shows
the code there:

```console
$ HD_ID=1 HD_COPY=1 SPEED=fast emu/run-snow.sh build/se/zephyr/zephyr-mac.hda --break 3f1000 &
$ emu/scripts/snowctl.py "wait-stop 60" "dis 3f1000 4" "unbreak 3f1000" run
```

Snow has no GDB stub. `tools/snow_irqprof.py` builds a CPU profile from the
instruction trace ([Development environment](development.md#snow-emulator)).

## Networking

* **The device.** Snow emulates the DaynaPORT SCSI/Link, the device that
  the BlueSCSI v2 WiFi presents. `emu/run-snow.sh` puts it on SCSI ID 4, as
  on the BlueSCSI, with a random MAC address `00:80:19:xx:xx:xx`; `--mac`
  fixes the address.
* **The NAT.** The link `nat` is Snow's userland NAT. It needs no root
  rights, TAP device or bridge. The network of the emulated Mac is
  `10.0.0.0/8` with the gateway `10.0.0.1`. The NAT provides DHCP, DNS
  (forwarded to the resolver of the host) and ICMP echo. TCP and UDP to
  other addresses go out through sockets of the host.
* **Reaching the host.** TCP and UDP from the emulated Mac to
  `10.0.0.1:<port>` arrive at `127.0.0.1:<port>` of the host. This is how
  the image reaches macterm and zwebproxy; the emulator build (`emu.conf`)
  sets their address to `10.0.0.1`. `--no-host-at-gateway` switches the
  forwarding off.
* **Other links.** `tap:<interface>` is compiled out and would need root
  rights.

The differences between Snow's DaynaPORT and the BlueSCSI firmware are in
[SCSI and DaynaPORT](scsi-net.md#snow).

## The Snow GUI

`emu/run-snow-gui.sh` starts the Snow GUI release (v1.6.0) from
`emu/opt/snow-1.6.0/`, if you have unpacked it there. Disks and the
DaynaPORT are attached in its menus. Under WSLg the GUI must use X11; the
script clears `WAYLAND_DISPLAY` for that. The GUI and `snow-headless` are
different versions of Snow, so their workspace files can differ. The tests
do not use the GUI.

## MAME

MAME is not used for Zephyntosh: it has no DaynaPORT or other SCSI
Ethernet, and its `macse` and `macclasc` machines do not start without a
dump of the ADB transceiver firmware (`342s0440-b.bin`), which the project
does not have. Its source is a reference for the hardware
([Hardware reference](hardware-reference.md#references)).

`emu/run-mame.sh [<disk.hda>] [<options>]` remains for experiments. It
expects MAME 0.276 in `emu/opt/mame-0.276/`, runs the `macplus` machine
with 4 MB and without a keyboard, and attaches a copy of the disk as SCSI
ID 6. `GDB=<port>` starts MAME halted with its GDB stub on that port.
`emu/scripts/prepare-mame-roms.py` converts the ROMs in `emu/roms/` to
MAME's layout.

## Limits

* Snow is not the real Mac. Its ADB is modelled at a high level, its 5380
  has no bus timing, its DaynaPORT rejects the WiFi commands of the
  BlueSCSI, and its NAT loses TCP segments, which makes long transfers slow
  (about 0.6 KB/s for an OTA upload). What only the real Mac shows is
  listed in
  [Hardware setup](hardware.md#what-only-the-real-mac-shows).
* Snow skips the memory test of the ROM and executes the `STOP`
  instruction as a no-op, so the idle loop of Zephyr spins.
* Snow logs harmless warnings, such as `Illegal instruction at PC
  $00400402` (a probe of the ROM) and "unimplemented" messages of the SCC.
* Snow's ADB keyboard drops keys that are pressed before the ROM has set up
  ADB.
* The boot test has two optional scenarios (`with_nugget`, `key_macos`)
  that need a second bootable disk: a
  [nugget-linux](https://github.com/ActionRetro/nugget-linux) v0.6 disk
  image, whose path is set with `ZOM_NUGGET_HDA`. Without it the scenarios
  are skipped ([Boot and ZBoot](boot.md#tests)).

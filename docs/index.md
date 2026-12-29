---
title: "Zephyr RTOS on the Macintosh Classic"
description: "Zephyr RTOS running bare-metal on a Macintosh Classic or SE (68000, 4 MB), booted from a BlueSCSI disk image into a shell on the built-in screen."
hide:
  - navigation
  - toc
---

![Zephyntosh logo: a kite in six rainbow stripes](assets/zephyntosh.png){ .hero-logo }

# Zephyntosh: Zephyr RTOS on the Macintosh Classic

Zephyntosh is Zephyr RTOS running bare-metal on a compact Macintosh (Classic
or SE, 68000, 4 MB). The Mac boots from a BlueSCSI disk image into a Zephyr
shell on the built-in screen, typed on the ADB keyboard. It talks TCP/IP
over the BlueSCSI v2 WiFi and works as an [opencode](https://opencode.ai)
terminal, a text web browser and a small games machine, and it updates
itself over the network.

![Kite logo beside ZEPHYR lettering, Zephyr RTOS 4.5.99 on mac_se - Macintosh SE, 68000 @ 7.83 MHz, 4 MB, booted by ZBoot v2 from SCSI ID 2, and the prompt mac:~$](screenshots/boot-banner.png)
/// caption
The Zephyr boot banner and the shell prompt on the 512 × 342 screen, in
Snow
///

[Set up the real Mac](hardware.md){ .md-button .md-button--primary }
[Development environment](development.md){ .md-button }
[Source on GitHub](https://github.com/benjaminSchilling33/zephyntosh){ .md-button }

!!! info "Made with AI"

    The code, the tests and this documentation were written almost
    entirely by AI coding agents: [How it was made](#how-it-was-made).

## Why

The motivation for this project is to show what is possible with Zephyr
RTOS, also on old hardware.

We tend to be a society that keeps buying new things while the old ones are
still perfectly fine, so we have to find creative ways to preserve the
systems we have. That can mean "downgrading" to a smaller platform, which,
thanks to technological progress, is sometimes more efficient or works
better. Customisation can play a huge role here as well: a system that is
optimised for its use case and for the people who will use it needs less
performance.

Zephyntosh goes in this direction. It lets a Macintosh Classic be used in a
newer era, with WiFi, games and more, using a BlueSCSI v2 based on the
Raspberry Pi Pico 2 W.

## How it was made

Zephyntosh was built with AI. The code, the tests and the documentation
were written almost entirely by AI coding agents (large language models,
driven with [opencode](https://opencode.ai)), which also ran the builds and
the tests in the emulator. The author set the goals, directed and reviewed
the work, and did everything that needs the real Macintosh.

An agent can state a result that it did not measure. Each page therefore
says where a result comes from: <span class="status-hw">real Mac</span>,
<span class="status-emu">emulator</span> or not evaluated
([Requirements](requirements.md)). The rules that the agents work by are in
[AGENTS.md](https://github.com/benjaminSchilling33/zephyntosh/blob/main/AGENTS.md).

## What it does

<div class="grid cards" markdown>

-   :lucide-power:{ .lg .middle } **Boots without Mac OS**

    ---

    ZBoot, a SCSI driver that the Mac ROM runs, loads Zephyr from a
    BlueSCSI disk image. Two image slots, test boot and revert. A key at
    the ZBoot prompt starts Mac OS instead.

    [:octicons-arrow-right-24: Boot and ZBoot](boot.md)

-   :lucide-keyboard:{ .lg .middle } **Screen and keyboard**

    ---

    A text console of 85 × 34 characters with a fast renderer on the 1-bit
    screen, and the ADB keyboard.

    [:octicons-arrow-right-24: First boot](first-boot.md),
    [Shell commands](shell-commands.md), [ADB](adb.md)

-   :lucide-wifi:{ .lg .middle } **WiFi network**

    ---

    NCR 5380 SCSI and the DaynaPORT adapter of the BlueSCSI v2 WiFi: IPv4,
    TCP, UDP, DNS.

    [:octicons-arrow-right-24: Network](network.md),
    [SCSI and DaynaPORT](scsi-net.md)

-   :lucide-terminal:{ .lg .middle } **opencode terminal**

    ---

    `opencode` turns the Mac into a terminal for opencode sessions on a PC,
    with scrollback, a line editor and cancel.

    [:octicons-arrow-right-24: opencode terminal](maccon.md)

-   :lucide-globe:{ .lg .middle } **Web browser**

    ---

    `zweb`, a text-mode browser. A small proxy on the PC does TLS and the
    HTML layout; the Mac pages, follows links and fills in forms.

    [:octicons-arrow-right-24: Web browser](zweb.md)

-   :lucide-cloud-download:{ .lg .middle } **OTA updates**

    ---

    MCUmgr over UDP writes a new image to the boot disk. A test boot
    reverts by itself unless you confirm it.

    [:octicons-arrow-right-24: OTA updates](ota.md)

-   :lucide-save:{ .lg .middle } **Floppy disks**

    ---

    A driver for the internal drive: 400 KB and 800 KB GCR disks and
    1.44 MB MFM disks, with HFS (read only) and FAT.

    [:octicons-arrow-right-24: Floppy disks](floppy.md)

-   :lucide-gamepad-2:{ .lg .middle } **Games**

    ---

    Pong with a kite, snake and a falling-block puzzle, each with a mode
    that plays by itself.

    [:octicons-arrow-right-24: zpong](zpong.md), [zsnake](zsnake.md),
    [zblocks](zblocks.md)

-   :lucide-sparkles:{ .lg .middle } **40C3 demo**

    ---

    `zdemo`, a demo for the 40C3: a logo, vectors, rings, a rotozoomer, a
    scroller and credits.

    [:octicons-arrow-right-24: 40C3 demo](zdemo.md)

</div>

## How it fits together

```text
 Macintosh Classic (68000, 4 MB)                          PC on the same WiFi
┌─────────────────────────────────────────────┐        ┌────────────────────────┐
│ Mac ROM ─► ZBoot (driver of the SCSI disk)  │        │ macterm.py   :2323 TCP │
│              ▼ loads Zephyr to address 0    │        │  └─ opencode sessions  │
│ Zephyr 4.5 (m68k arch + patches)            │        │ zwebproxy.py :8023 TCP │
│  ├─ shell on the screen (85x34, ADB keys)   │        │ smpmgr / ota_upload.py │
│  │    opencode, zweb, games, zdemo, floppy  │        │          ─► UDP 1337   │
│  ├─ IPv4, TCP, UDP, DNS, MCUmgr             │        └───────────▲────────────┘
│  └─ DaynaPORT ─► NCR 5380 ── SCSI ── BlueSCSI v2 ── WiFi ────────┘
└─────────────────────────────────────────────┘     (Mac OS disk, Zephyr disk, NE4)
```

## Quick start

=== "The real Mac"

    You need a Macintosh Classic or SE FDHD with 4 MB of RAM and an ADB
    keyboard, a BlueSCSI v2 with WiFi, and a PC on the same network
    ([Requirements](requirements.md)).

    1. Build the image ([Development environment](development.md#building)).
    2. Copy it to the SD card of the BlueSCSI, with an empty `NE4.hda` and
       your WiFi credentials in `bluescsi.ini`
       ([Hardware setup](hardware.md#sd-card)).
    3. Start macterm and zwebproxy on the PC
       ([The PC](hardware.md#the-pc)).
    4. Switch the Mac on and type at the prompt `mac:~$`
       ([First boot](first-boot.md)).

    The image has a static IPv4 address, 10.0.0.14. How to change it is
    in [Network](network.md#another-network).

=== "Development"

    You need a Linux PC and the `m68k-zephyr-elf` toolchain, which is not
    part of the official Zephyr SDK ([Requirements](requirements.md#to-build-it)).

    1. Create the west workspace and apply the m68k arch patches
       ([West workspace](development.md#west-workspace)).
    2. Build the image for the real Mac or for the emulator
       ([Building](development.md#building)).
    3. Boot it in Snow ([Emulator](emulator.md#running)).
    4. Run the tests ([Testing](testing.md)).

    !!! warning "Never run a plain `west update` later"

        It drops the arch patches. Run `west update && west patch apply`
        ([The m68k arch patches](development.md#the-m68k-arch-patches)).

## Status

Zephyntosh is tested on a Macintosh Classic with a BlueSCSI v2 (firmware
v2026.08.17), and in [Snow](emulator.md) as a Macintosh SE FDHD. The
emulator is not the real Mac: the following table says which features have
run on the real Mac.

| Feature | Status |
|---|---|
| Boot from the BlueSCSI through ZBoot into the Zephyr shell on the screen | <span class="status-hw">real Mac</span> |
| ADB keyboard in the shell | <span class="status-hw">real Mac</span> |
| Network over the BlueSCSI WiFi with the static address: ping, MCUmgr | <span class="status-hw">real Mac</span> |
| `opencode` through macterm | <span class="status-hw">real Mac</span> |
| OTA update over WiFi (345 KB in 18 minutes) | <span class="status-hw">real Mac</span> |
| `zweb` through zwebproxy | <span class="status-hw">real Mac</span> |
| Floppy driver | <span class="status-emu">emulator</span> |
| `zpong`, `zsnake`, `zblocks`, `zdemo` | <span class="status-hw">real Mac</span>; frame rates not measured on the real Mac |
| `reboot`, `macos` | <span class="status-emu">emulator</span> |
| A run of 8 hours, the drift of the system clock | not evaluated |

More in [Status on the real Mac](hardware.md#status-on-the-real-mac).

## Where to find what

<div class="grid cards" markdown>

-   **Getting started**

    ---

    [Requirements](requirements.md): the Mac, the BlueSCSI, the PC, the
    toolchain, and what is not needed.
    [Hardware setup](hardware.md): SD card, the programs on the PC, the
    status on the real Mac.
    [First boot](first-boot.md): power-on and the first commands.
    [Network](network.md): addresses, WiFi, troubleshooting.

-   **Using it**

    ---

    [Shell commands](shell-commands.md): all commands with their
    arguments.
    [opencode terminal](maccon.md), [Web browser](zweb.md),
    [OTA updates](ota.md), [Floppy disks](floppy.md),
    [zpong](zpong.md), [zsnake](zsnake.md), [zblocks](zblocks.md),
    [40C3 demo](zdemo.md).

-   **Developing**

    ---

    [Development environment](development.md): west workspace, builds,
    samples.
    [Repository layout](layout.md), [Configuration](configuration.md),
    [Emulator](emulator.md), [Zephyr patches](patches.md),
    [Testing](testing.md).

-   **Internals**

    ---

    [Design](design.md): goals, decisions and how Zephyr is integrated.
    [Hardware reference](hardware-reference.md): the boards, registers,
    supported features.
    [Boot and ZBoot](boot.md), [SCSI and DaynaPORT](scsi-net.md),
    [ADB](adb.md), [Module and drivers](module.md),
    [Glossary](glossary.md).

</div>

Screenshots come from the end-to-end tests in Snow unless a page says
otherwise.

## Credits and inspiration

Three projects inspired Zephyntosh:

* [mac_rom](https://github.com/jonathanschilling/mac_rom): the Macintosh
  ROM project that the emulator's Macintosh SE FDHD ROM image is built
  from.
* [nugget-linux](https://github.com/ActionRetro/nugget-linux): Linux on the
  compact Macs. It showed that a modern kernel can boot on this hardware
  from a SCSI disk and use a DaynaPORT. It was read for facts only; no code
  was copied (nugget-linux is GPL-2.0, this project is Apache-2.0).
* Zephyr RFC
  [#114672 "RFC: Add initial m68k architecture support"](https://github.com/zephyrproject-rtos/zephyr/issues/114672)
  by dmvo: the m68k architecture port for Zephyr (68000 and 68010 on the
  QEMU `virt` machine, toolchain `m68k-zephyr-elf`) that this project
  builds on. The Zephyr tree pinned in `west.yml` is the tested revision
  `m68k-rfc-tested-v5` of that RFC, and the toolchain comes from the
  companion work on sdk-ng ([Zephyr patches](patches.md),
  [Requirements](requirements.md#to-build-it)).

## Licences

* This project: Apache-2.0
  ([LICENSE](https://github.com/benjaminSchilling33/zephyntosh/blob/main/LICENSE));
  third-party notes in
  [NOTICE](https://github.com/benjaminSchilling33/zephyntosh/blob/main/NOTICE).
* Zephyr RTOS and the m68k architecture RFC: Apache-2.0. The
  [patches](patches.md) in `zephyr/patches/` are Apache-2.0 changes to it.
* Hardware facts come from mac_rom (MIT), MAME (BSD-3-Clause), Snow (MIT)
  and the BlueSCSI v2 firmware (`network.c`, ISC; read for the protocol
  only): [References](hardware-reference.md#references).
* Font: X11 misc-fixed 6x10, public domain.

Zephyntosh is an independent hobby project and is not affiliated with or
endorsed by Apple Inc. or the Zephyr Project. Macintosh is a trademark of
Apple Inc.; Zephyr is a trademark of the Linux Foundation.

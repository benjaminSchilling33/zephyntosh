<p align="center">
  <img src="docs/assets/zephyntosh.png" alt="Zephyntosh logo: a kite in six rainbow stripes" width="320">
</p>

# Zephyntosh

Zephyntosh is Zephyr RTOS running bare-metal on a compact Macintosh
(Classic or SE, 68000, 4 MB). The Mac boots from a BlueSCSI disk image into
a Zephyr shell on the built-in screen, typed on the ADB keyboard. It talks
TCP/IP over the BlueSCSI v2 WiFi and works as an
[opencode](https://opencode.ai) terminal, a text web browser and a small
games machine, and it updates itself over the network.

Documentation: <https://benjaminschilling33.github.io/zephyntosh/>

> **Made with AI.** The code, the tests and the documentation of this
> project were written almost entirely by AI coding agents (large language
> models, driven with [opencode](https://opencode.ai)). The author set the
> goals, directed and reviewed the work and tested on the real Macintosh.
> Every page says what was verified and where: on the real Mac, in the
> emulator, or not at all.

**Why:** to show what is possible with Zephyr RTOS, also on old hardware. We
tend to buy new things while the old ones are still perfectly fine, so we
need creative ways to preserve the systems we have, even if that means
"downgrading" to a smaller platform and optimising it for its use case and
its users. Zephyntosh does this for the Macintosh Classic: WiFi, games and
more in a newer era, using a BlueSCSI v2 based on the Raspberry Pi Pico 2 W.

![Kite logo beside ZEPHYR lettering, Zephyr RTOS 4.5.99 on mac_se - Macintosh SE, 68000 @ 7.83 MHz, 4 MB, booted by ZBoot v2 from SCSI ID 2, and the prompt mac:~$](docs/screenshots/boot-banner.png)

The Zephyr boot banner and the shell prompt on the 512 × 342 screen, in the
Snow emulator.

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

## Features

The following table lists the features and the page for each.

| Feature | Description | Documentation |
|---|---|---|
| Boot | ZBoot, a SCSI driver that the Mac ROM runs, loads Zephyr from a BlueSCSI disk image; two image slots with test boot and revert | [Boot and ZBoot](https://benjaminschilling33.github.io/zephyntosh/boot/) |
| Screen and keyboard | a text console of 85 × 34 characters with a fast renderer, the ADB keyboard | [First boot](https://benjaminschilling33.github.io/zephyntosh/first-boot/), [Shell commands](https://benjaminschilling33.github.io/zephyntosh/shell-commands/), [ADB](https://benjaminschilling33.github.io/zephyntosh/adb/) |
| Network | NCR 5380 SCSI and the DaynaPORT adapter of the BlueSCSI v2 WiFi; IPv4, TCP, UDP, DNS | [Network](https://benjaminschilling33.github.io/zephyntosh/network/), [SCSI and DaynaPORT](https://benjaminschilling33.github.io/zephyntosh/scsi-net/) |
| opencode terminal | `opencode` with scrollback, line editor and cancel | [opencode terminal](https://benjaminschilling33.github.io/zephyntosh/maccon/) |
| Web | `zweb` and its proxy on the PC | [Web browser](https://benjaminschilling33.github.io/zephyntosh/zweb/) |
| OTA updates | MCUmgr over UDP | [OTA updates](https://benjaminschilling33.github.io/zephyntosh/ota/) |
| Floppy | a driver for 400 KB and 800 KB GCR disks and 1.44 MB MFM disks, with HFS and FAT | [Floppy disks](https://benjaminschilling33.github.io/zephyntosh/floppy/) |
| Games | Pong with a kite, snake, a falling-block puzzle | [zpong](https://benjaminschilling33.github.io/zephyntosh/zpong/), [zsnake](https://benjaminschilling33.github.io/zephyntosh/zsnake/), [zblocks](https://benjaminschilling33.github.io/zephyntosh/zblocks/) |
| 40C3 demo | `zdemo`, a demo of seven parts for the 40C3 | [40C3 demo](https://benjaminschilling33.github.io/zephyntosh/zdemo/) |

Verified on a real Macintosh Classic with a BlueSCSI v2: boot, the shell,
the WiFi network, `opencode`, `zweb`, the games, the demo and OTA updates.
The floppy driver has run only in the Snow emulator
([status](https://benjaminschilling33.github.io/zephyntosh/hardware/#status-on-the-real-mac)).

## Quick start: the real Mac

You need a Macintosh Classic or SE FDHD with 4 MB of RAM and an ADB
keyboard, a BlueSCSI v2 with WiFi (tested with a Raspberry Pi Pico 2 W on
firmware v2026.08.17), a 2.4 GHz WiFi network, and a PC on the same network
for `opencode`, `zweb` and OTA updates. The full list is in
[Requirements](https://benjaminschilling33.github.io/zephyntosh/requirements/).

1. Build the image: see [Quick start: development](#quick-start-development).
2. Copy `build/hw/zephyr/zephyr-mac.hda` to the SD card of the BlueSCSI as
   `HD2_512.hda` (SCSI ID 2), next to your Mac OS disk. Add an empty
   `NE4.hda` (the network adapter on ID 4) and your WiFi credentials in
   `bluescsi.ini`:

   ```ini
   [SCSI]
   WiFiSSID=<ssid>
   WiFiPassword=<password>
   ```

3. On the PC, start `python3 host/macterm/macterm.py --port 2323` (for
   `opencode`) and `tools/webproxy/zwebproxy-start.sh --install` (for
   `zweb`). Under WSL2, add the firewall rules for
   [macterm](https://benjaminschilling33.github.io/zephyntosh/maccon/#windows-firewall-wsl2) and for
   [zwebproxy](https://benjaminschilling33.github.io/zephyntosh/zweb/#windows-firewall-wsl2).
4. Switch the Mac on. ZBoot shows its banner, then the Zephyr shell
   `mac:~$` appears. Hold a key at the ZBoot banner, or type `macos`, to
   start Mac OS instead.

The image uses the static address 10.0.0.14 in the network 10.0.0.0/8
with the gateway 10.0.0.1, and expects the PC at 10.0.0.3. For
another network, see [Network](https://benjaminschilling33.github.io/zephyntosh/network/#another-network). More:
[Hardware setup](https://benjaminschilling33.github.io/zephyntosh/hardware/), [First boot](https://benjaminschilling33.github.io/zephyntosh/first-boot/) and
[Shell commands](https://benjaminschilling33.github.io/zephyntosh/shell-commands/).

## Quick start: development

Tested with the Zephyr m68k RFC tree `m68k-rfc-tested-v5`, GCC 14.3.0
(`m68k-zephyr-elf`) and west 1.5.0 on Linux x86_64. The `m68k-zephyr-elf`
toolchain is not part of the official Zephyr SDK: where to get it, and
everything else that a build needs, is in
[Requirements](https://benjaminschilling33.github.io/zephyntosh/requirements/#to-build-it).

Create the west workspace with the m68k arch patches once:

```shell
west init -m https://github.com/benjaminSchilling33/zephyntosh --mr main zephyr-on-mac-ws
cd zephyr-on-mac-ws && west update && west patch apply
cd zephyr-on-mac
pip install -r tools/requirements.txt
```

Set up the environment in every shell; `<sdk-dir>` is the directory of the
SDK with the m68k toolchain:

```shell
export ZEPHYR_SDK_INSTALL_DIR=<sdk-dir>
. tools/env.sh
```

Build the image for the real Mac (`release.conf` is the image for the SD
card):

```shell
west build -p -b mac_classic app/zephyr-mac -d build/hw -- -DEXTRA_CONF_FILE=release.conf
```

Build the image for the Snow emulator and boot it (`emu/setup-snow.sh`
builds the emulator once):

```shell
west build -p -b mac_se app/zephyr-mac -d build/se -- -DEXTRA_CONF_FILE=emu.conf
emu/setup-snow.sh
HD_ID=1 HD_COPY=1 emu/run-snow.sh build/se/zephyr/zephyr-mac.hda
```

Run the tests:

```shell
west twister -T tests -p native_sim -p qemu_m68k/qemu_virt_m68k_m68000
tests/e2e/snow_maccon_e2e.sh
```

The repository is named `zephyntosh`; inside the west workspace it is
checked out as `zephyr-on-mac` (`self: path` in `west.yml`), so the commands
and scripts use that directory name.

> [!WARNING]
> Do not run `west update` alone later: it drops the arch patches. Run
> `west update && west patch apply`.

Everything else (environment variables, worktree builds, Snow, the full
list of tests) is in [Development environment](https://benjaminschilling33.github.io/zephyntosh/development/) and
[Testing](https://benjaminschilling33.github.io/zephyntosh/testing/). The rules for contributions, including the
documentation style, are in [CONTRIBUTING.md](CONTRIBUTING.md); coding agents
start with [AGENTS.md](AGENTS.md).

## Project layout

```text
west.yml                 west manifest (this repository is the manifest and a Zephyr module)
zensical.toml            configuration of the documentation site
zephyr/                  module.yml, patches.yml and the m68k arch patches
modules/mac-classic/     boards, SoC, drivers, features (shell, opencode terminal, games, ...), ZBoot loader
app/zephyr-mac/          the firmware image: configuration only, switches the features on
samples/                 hello, adb_echo, net_dayna
tests/                   unit and driver tests (twister) and end-to-end tests in Snow
host/macterm/            the bridge to opencode for the PC
tools/                   env.sh, webproxy (the proxy of zweb), ota_upload.py, check_docs.py, ...
emu/                     the Snow runner and its scripts
docs/                    the documentation (sources of the site) and screenshots
```

What goes into `app/`, `drivers/`, `subsys/` and `lib/` is described in
[Repository layout](https://benjaminschilling33.github.io/zephyntosh/layout/). The Markdown sources of the site are in
[docs/](docs/index.md); how to preview and build it is in
[Documentation](https://benjaminschilling33.github.io/zephyntosh/development/#documentation).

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
  companion work on sdk-ng.

## Licences

* This repository: Apache-2.0 ([LICENSE](LICENSE)); third-party notes in
  [NOTICE](NOTICE).
* Zephyr RTOS and the m68k architecture RFC: Apache-2.0. The patches in
  `zephyr/patches/` are Apache-2.0 changes to it.
* Hardware facts come from mac_rom (MIT), MAME (BSD-3-Clause), Snow (MIT)
  and the BlueSCSI v2 firmware (`network.c`, ISC; read for the protocol
  only): [References](https://benjaminschilling33.github.io/zephyntosh/hardware-reference/#references).
* Font: X11 misc-fixed 6x10, public domain.

Zephyntosh is an independent hobby project and is not affiliated with or
endorsed by Apple Inc. or the Zephyr Project. Macintosh is a trademark of
Apple Inc.; Zephyr is a trademark of the Linux Foundation.

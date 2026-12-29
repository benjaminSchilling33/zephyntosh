---
title: "Requirements"
description: "Everything Zephyntosh needs: the Mac, the BlueSCSI v2 WiFi and its SD card, the programs on the PC, the m68k toolchain and Zephyr tree for building, the emulator and the tests, and what it does not need."
---

# Requirements

What you need depends on what you want to do: run the image on the real
Mac, use the programs on the PC, build the image, run the emulator and the
tests, or build this site. Each section is a table. Its last column says how
far the item is tested, with the terms of the following table.

| Status | Meaning |
|---|---|
| <span class="status-hw">real Mac</span> | verified on the real Macintosh Classic |
| <span class="status-emu">emulator</span> | has run only in [Snow](glossary.md#snow), the emulator |
| tested | in use on the development machine (build, emulator, tests) |
| not evaluated | not tested in this project |

## Tested with

The following table lists the versions that this documentation was tested
with, reviewed on 2026-12-29.

| Component | Version |
|---|---|
| Mac | Macintosh Classic, 4 MB (the real Mac); Macintosh SE FDHD, 4 MB (Snow) |
| BlueSCSI | v2 with a Raspberry Pi Pico 2 W, firmware v2026.08.17 |
| Zephyr | [dmvo/zephyr](https://github.com/dmvo/zephyr), tag `m68k-rfc-tested-v5`, plus the six [Zephyr patches](patches.md); `kernel version` reports 4.5.99 |
| Toolchain | `m68k-zephyr-elf`: GCC 14.3.0, binutils 2.43.1, picolibc 1.8.12 |
| Host tools | Python 3.13.5, CMake 3.31.6, Ninja 1.12.1, dtc 1.7.2, west 1.5.0 |
| Emulator | Snow core at commit `ff87e57`, Rust 1.95.0, QEMU 10.0.2 |
| Documentation | Zensical 0.1.8 |
| Host | Linux x86_64 (Debian 13 under WSL2) |

The reference for the BlueSCSI side (WiFi setup, `bluescsi.ini`, `NE4.hda`,
power, `log.txt`) is the BlueSCSI guide
[WiFi DaynaPORT](https://bluescsi.com/docs/WiFi-DaynaPORT).

!!! info "How to read the BlueSCSI guide"

    The guide is written for Mac OS. Its hardware part applies here: the
    BlueSCSI with WiFi, the firmware, `bluescsi.ini`, the `NE4.hda` file,
    tethering and troubleshooting. Its software part does not apply:
    MacTCP, Open Transport and the DaynaPORT driver installation are
    replaced by Zephyr's own driver and IP stack
    ([What you do not need](#what-you-do-not-need)).

## To run it on a real Mac

The following table lists what the Mac side needs.

| Item | Requirement | Why | Status |
|---|---|---|---|
| Computer | **Macintosh Classic**, or Macintosh SE FDHD | The two boards of the port, `mac_classic` and `mac_se`: 68000, the same VIA, SCC and NCR 5380 addresses, ADB. | Classic: <span class="status-hw">real Mac</span><br>SE FDHD: <span class="status-emu">emulator</span> |
| Keyboard | **ADB keyboard** | The shell is typed on it ([ADB](adb.md)). A Macintosh Plus has no ADB and is not supported ([Design](design.md#goals-and-non-goals)). | <span class="status-hw">real Mac</span> |
| RAM | **4 MB** | ZBoot compares `MemTop` with `0x00400000` and stops with `need 4 MB RAM` otherwise ([Boot and ZBoot](boot.md)). 4 MB is the maximum of both machines. | <span class="status-hw">real Mac</span> |
| SCSI device | **BlueSCSI v2 with WiFi**: a Raspberry Pi Pico W or Pico 2 W on the board | It is the boot disk and, as a DaynaPORT SCSI/Link, the network adapter ([SCSI and DaynaPORT](scsi-net.md)). | Pico 2 W: <span class="status-hw">real Mac</span><br>Pico W: not evaluated |
| BlueSCSI firmware | **v2026.08.17** (the latest [release](https://github.com/BlueSCSI/BlueSCSI-v2/releases) on 2026-12-29; [how to update](https://github.com/BlueSCSI/BlueSCSI-v2/wiki/Updating-Firmware)) | Older firmware frames DaynaPORT reads differently ([protocol](scsi-net.md#protocol)). | <span class="status-hw">real Mac</span> |
| SD card | the three files [below](#sd-card) | Zephyr image, network device, WiFi credentials | <span class="status-hw">real Mac</span> |
| WiFi | a **2.4 GHz** network | The radio of the Pico W cannot join 5 GHz networks (BlueSCSI guide, Troubleshooting). | <span class="status-hw">real Mac</span> |
| IP network | the example network **10.0.0.0/8**, or your own settings | The image has a static address: Mac 10.0.0.14, gateway 10.0.0.1, PC 10.0.0.3. Another network needs a rebuild or the `net` and `netcfg` shell commands ([Network](network.md#another-network)). | a static address: <span class="status-hw">real Mac</span> |
| Power | USB supply for the BlueSCSI: **recommended by the BlueSCSI guide** | The guide says the Pico W may draw more power than the SCSI bus provides. This project has no observation of its own about it. | not evaluated |
| Floppy drive (optional) | the internal drive | `floppy` shell command, HFS and FAT ([Floppy disks](floppy.md)) | <span class="status-emu">emulator</span> |
| Mac OS disk (optional) | on another SCSI ID | It stays bootable: hold a key at the ZBoot prompt or type `macos` ([Back to Mac OS](first-boot.md#back-to-mac-os)). | <span class="status-emu">emulator</span><br>on the Classic: still on the [checklist](hardware.md#hardware-checklist) |

### SD card

The following table lists the files on the SD card of the BlueSCSI.

| File | Requirement | Notes |
|---|---|---|
| `HD2_512.hda` | the Zephyr image `zephyr-mac.hda`, renamed | `HD2` is SCSI ID 2. Any free ID from 0 to 6 works, except the ID of the network device. |
| `NE4.hda` | an empty file | Reserves SCSI ID 4 for the DaynaPORT network device. |
| `bluescsi.ini` | `[SCSI]`, `WiFiSSID=`, `WiFiPassword=` | From the BlueSCSI guide: the name must really end in `.ini` (not `.ini.txt`); put the password in double quotes if it contains `;` or `#`; `WiFiMACAddress=` is optional. |

The steps are in [Hardware setup](hardware.md#sd-card).

### WiFi

* **Phone hotspot** (BlueSCSI guide, Tethering): let other devices join
  and switch on the 2.4 GHz or compatibility mode of the hotspot. The
  TCP/IP values the guide lists there are for MacTCP on Mac OS; Zephyntosh
  uses the addresses of [Network](network.md#addresses).
* **Did it join?** `log.txt` on the SD card has a section
  `=== Network Initialization` with the WiFi MAC address and whether the
  SSID was joined (BlueSCSI guide, Troubleshooting). On the Mac,
  `dayna wifi` shows the same ([Network](network.md#wifi)).

## The PC on the same network

A PC is needed only for the features in the following table. The shell, the
games, the demo and the floppy commands run on the Mac alone.

| Feature | Program on the PC | Needs | Port | Status |
|---|---|---|---|---|
| `opencode` terminal ([opencode terminal](maccon.md)) | `host/macterm/macterm.py` | Python 3 (standard library only) and `opencode` on `PATH` | TCP 2323, inbound on the PC | <span class="status-hw">real Mac</span> |
| `zweb` ([Web browser](zweb.md)) | `tools/webproxy/zwebproxy.py` | Python 3 (standard library only); the PC fetches the pages | TCP 8023, inbound on the PC | <span class="status-hw">real Mac</span> |
| OTA updates ([OTA updates](ota.md)) | `smpmgr`, or `tools/ota_upload.py` for the slow, lossy WiFi link | `pip install smpmgr`; `ota_upload.py` needs `smpclient` (both are in `tools/requirements.txt`) | UDP 1337, from the PC to the Mac | <span class="status-hw">real Mac</span> |

!!! warning "Windows with WSL2"

    Under WSL2 (mirrored networking) the Mac reaches ports 2323 and 8023
    only with two inbound rules per port, one in the Windows firewall and
    one in the Hyper-V firewall. The rules are on the page of each
    program: [macterm](maccon.md#windows-firewall-wsl2) and
    [zwebproxy](zweb.md#windows-firewall-wsl2).

## To build it

The following table lists what a build needs.

| Item | Requirement | Why | Status |
|---|---|---|---|
| Host | **Linux x86_64** | The m68k toolchain below is built for Linux x86_64. Development happens under WSL2. | tested |
| Host tools | Python 3, CMake, Ninja, dtc, git, west | The generic Zephyr host dependencies: see the Zephyr [Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html). Tested with Python 3.13.5, CMake 3.31.6, Ninja 1.12.1, dtc 1.7.2, west 1.5.0. | tested |
| m68k toolchain | `m68k-zephyr-elf`: GCC 14.3.0, binutils 2.43.1, picolibc 1.8.12 | **Not part of the official Zephyr SDK releases**: see [The m68k toolchain](#the-m68k-toolchain). | tested |
| Zephyr | [dmvo/zephyr](https://github.com/dmvo/zephyr) at `6bb8496925523a306d422e2dfd4e25cba20e6a52` (tag `m68k-rfc-tested-v5`) plus the six [Zephyr patches](patches.md) | The tree of the unmerged m68k RFC ([zephyr#114672](https://github.com/zephyrproject-rtos/zephyr/issues/114672)), which adds the m68k architecture to Zephyr. It is pinned in `west.yml`; `west update && west patch apply` fetches and patches it ([West workspace](development.md#west-workspace)). | tested |
| Zephyr modules | picolibc, zcbor, mcuboot, fatfs | The only modules `west.yml` imports. | tested |
| Python packages | Zephyr's `scripts/requirements.txt`, then `pip install -r tools/requirements.txt` | [`tools/requirements.txt`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/tools/requirements.txt) lists what this repository's tools and tests import beyond Zephyr's own list: pexpect, smpclient, smpmgr, and numpy, opencv-python and pillow for `tools/demo_video.py` only. | tested |

The steps are in [Development environment](development.md).

### The m68k toolchain

!!! warning "An unofficial pre-release toolchain"

    The official Zephyr SDK releases have no m68k toolchain. The one used
    here is a build from the sdk-ng work that accompanies the m68k RFC,
    published as a GitHub pre-release:
    [dmvo/sdk-ng `m68k-sdk-pr1154-tested-20261101`](https://github.com/dmvo/sdk-ng/releases/tag/m68k-sdk-pr1154-tested-20261101).

The following table lists the assets of that release.

| Asset | Content |
|---|---|
| `m68k-toolchain-picolibc-1.8.12.tar.gz` | the toolchain: GCC 14.3.0, binutils 2.43.1, picolibc 1.8.12, with the SDK's CMake files (`sdk_version`: 1.0.1) |
| `hosttools-v5-qemu-10.0.2.tar.gz` | the SDK host tools with QEMU 10.0.2, for the `qemu_m68k` tests |
| `SHA256SUMS`, `SDK-README.md` | checksums of all assets; notes on the layout |

Both archives have the layout of an SDK root (`gnu/`, `cmake/`,
`sdk_version`; `hosttools/`). Extract the toolchain into a new directory
and point `ZEPHYR_SDK_INSTALL_DIR` at it:

```shell
B=https://github.com/dmvo/sdk-ng/releases/download/m68k-sdk-pr1154-tested-20261101
mkdir -p ~/dl/m68k-sdk && cd ~/dl/m68k-sdk
curl -LO $B/m68k-toolchain-picolibc-1.8.12.tar.gz -LO $B/hosttools-v5-qemu-10.0.2.tar.gz -LO $B/SHA256SUMS
sha256sum -c SHA256SUMS --ignore-missing

mkdir -p ~/zephyr-sdk-m68k
tar xzf m68k-toolchain-picolibc-1.8.12.tar.gz -C ~/zephyr-sdk-m68k
export ZEPHYR_SDK_INSTALL_DIR=~/zephyr-sdk-m68k
```

`sha256sum` should report `OK` for both archives.

That is enough to build the image. The host tools (QEMU) are needed only
for the `qemu_m68k` tests.

!!! warning "Do not just extract the host tools"

    The host tools archive is a copy of an installed tree: its programs
    still contain the paths of the machine they were installed on, and
    `qemu-system-m68k` does not start after a plain `tar xzf` into the SDK
    directory. Install them with the installer that the archive carries,
    which relocates them.

```shell
mkdir /tmp/ht && tar xzf hosttools-v5-qemu-10.0.2.tar.gz -C /tmp/ht
/tmp/ht/hosttools/zephyr-sdk-x86_64-hosttools-standalone-0.10.sh -y -d ~/zephyr-sdk-m68k/hosttools
rm -rf /tmp/ht
~/zephyr-sdk-m68k/hosttools/sysroots/x86_64-pokysdk-linux/usr/bin/qemu-system-m68k --version
```

The last command should print version 10.0.2.

Checked on 2026-12-29 with a fresh download: the checksums match, an image
for `mac_classic` builds with the toolchain extracted this way, and QEMU
runs after the installer. The release's `SDK-README.md` says that
relocating the host tools was not tested by its author.

## To run the emulator and the tests

The following table lists what the emulator and the tests need on top of a
build.

| Item | Requirement | Why | Status |
|---|---|---|---|
| `snow-headless` | built by `emu/setup-snow.sh`: git, Rust 1.95.0 through rustup (`emu/snow-headless/rust-toolchain.toml`), network access for the clone and the crates; a clean build takes about 14 minutes | The scriptable runner of this repository on the core of [Snow](https://github.com/twvd/snow) (MIT), pinned at `ff87e57` ([Emulator](emulator.md)). | tested |
| Mac ROM | a **Macintosh SE FDHD ROM image**, `rom-mac_se_fdhd.bin` in `$ZOM_ROM_DIR` (default `emu/roms`) | Snow needs the ROM of the machine it emulates. You have to supply the ROM yourself. This project builds it from [mac_rom](https://github.com/jonathanschilling/mac_rom) ([ROM](emulator.md#rom)). | tested |
| `opencode` on `PATH` | for the terminal end-to-end test `tests/e2e/snow_maccon_e2e.sh` | macterm runs it. | tested |
| QEMU | `qemu-system-m68k` 10.0.2 from the SDK host tools | The `qemu_m68k` unit tests of twister. | tested |
| 32-bit host compiler | GCC with multilib support, for the `native_sim` target | `native_sim` is a 32-bit target; Zephyr's [native_sim documentation](https://docs.zephyrproject.org/latest/boards/native/native_sim/doc/index.html) asks for multilib support on a 64-bit host. `native_sim/native/64` does not need it. | tested (with `gcc-multilib`) |
| `smpmgr` | for the OTA end-to-end test `tests/e2e/snow_ota.sh` | The test also needs the host address 127.0.0.2 and the UDP ports 1337 (on 127.0.0.2) and 5821 free. | tested |
| pexpect | for `tests/e2e/maccon_native_e2e.py` and `tools/qemu_shell_test.py` | in `tools/requirements.txt` | tested |

The commands are in [Testing](testing.md).

## For this documentation site

The following table lists what the site build needs.

| Item | Requirement | Why |
|---|---|---|
| Python 3 | with a venv of its own | Zensical is not part of the firmware build. |
| Zensical | 0.1.8, pinned in `docs/requirements.txt` | Builds the site from `zensical.toml` and `docs/` ([Documentation](development.md#documentation)). |

## What you do not need

The BlueSCSI guide is written for Mac OS; several of its requirements do
not apply to Zephyntosh. The following table lists them.

| Not needed | Why |
|---|---|
| Mac OS on the machine | ZBoot is started by the Mac ROM and loads Zephyr itself. The emulator tests boot with only the Zephyr disk attached. |
| MacTCP or Open Transport, the DaynaPORT driver installation | Zephyr has its own DaynaPORT SCSI/Link driver and its own IP stack. The guide's "System 6 or 7" and "at least 2.5 MB of RAM" are requirements of the Mac OS driver; the 4 MB here come from ZBoot. |
| A serial cable, a floppy disk, a programmer | The image is a file that is copied to the SD card. Later updates go over WiFi ([OTA updates](ota.md)). The screen is the console. |
| A ROM file for the real Mac | Only the emulator needs one. |

## References

The following table lists the external references of this page.

| Reference | Used for |
|---|---|
| BlueSCSI guide [WiFi DaynaPORT](https://bluescsi.com/docs/WiFi-DaynaPORT) | the reference for the BlueSCSI WiFi setup: `bluescsi.ini`, `NE4.hda`, 2.4 GHz, hotspot tethering, power, `log.txt`. Its MacTCP, Open Transport and driver sections do not apply here. |
| BlueSCSI [firmware releases](https://github.com/BlueSCSI/BlueSCSI-v2/releases), [Updating Firmware](https://github.com/BlueSCSI/BlueSCSI-v2/wiki/Updating-Firmware) | firmware v2026.08.17 and how to install it |
| Zephyr RFC [#114672 "RFC: Add initial m68k architecture support"](https://github.com/zephyrproject-rtos/zephyr/issues/114672) | the m68k architecture port that this project builds on |
| [dmvo/zephyr](https://github.com/dmvo/zephyr), tag `m68k-rfc-tested-v5` | the Zephyr m68k RFC tree |
| [dmvo/sdk-ng release `m68k-sdk-pr1154-tested-20261101`](https://github.com/dmvo/sdk-ng/releases/tag/m68k-sdk-pr1154-tested-20261101) | the m68k toolchain and the host tools with QEMU |
| Zephyr [Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html) | the generic host dependencies of a Zephyr build |
| [twvd/snow](https://github.com/twvd/snow) | the emulator core |
| [mac_rom](https://github.com/jonathanschilling/mac_rom) | the source the SE FDHD ROM image is built from |

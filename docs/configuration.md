---
title: "Configuration"
description: "Overview of the Kconfig configuration of Zephyntosh: the configuration files of the application, the build variables, the switch of every feature and driver, and where each option is described."
---

# Configuration

This page is the overview of the Kconfig configuration: which files make up
the configuration of the application, which option switches which feature,
and on which page the options of a feature are described. Each option is
described in one place, the "Configuration" section of its page; this page
links there.

## Configuration files

The application
[`app/zephyr-mac`](https://github.com/benjaminSchilling33/zephyntosh/tree/main/app/zephyr-mac)
is configuration only. The following table lists its files.

| File | Content | Used |
|---|---|---|
| `prj.conf` | the base system common to all boards, and the opencode terminal (`CONFIG_MACCON`) | always |
| `boards/mac_classic.conf` | the base system (screen, keyboard, shell, SCSI, network stack), the section "features", and the network block with the static address at its end | board `mac_classic` |
| `boards/mac_se.conf` | the same, with DHCPv4 in place of the static address | board `mac_se` |
| `boards/native_sim.conf`, `boards/qemu_m68k_qemu_virt_m68k_m68000.conf` | the terminal on the host or in QEMU, for tests | those boards |
| `ota.conf` | MCUmgr, the image manager and `CONFIG_ZBOOT_OTA` | added by `CMakeLists.txt` for `mac_classic` and `mac_se`, unless `-DZOM_OTA=OFF` |
| `emu.conf` | macterm, zwebproxy and DNS at `10.0.0.1`, the gateway of Snow | `-DEXTRA_CONF_FILE=emu.conf` |
| `release.conf` | `CONFIG_ETH_DAYNAPORT_CHECK_CRC=y` | `-DEXTRA_CONF_FILE=release.conf` |

Keep `mac_classic.conf` and `mac_se.conf` identical except for the network
block at the end of `mac_classic.conf`.

The two builds are named after these files in this documentation: the
`mac_classic` image, and the `mac_se` emulator image (`emu.conf`).

### Build variables

The following table lists the CMake variables of a build. Append them to
the `west build` command after `--`.

| Variable | Default | Meaning |
|---|---|---|
| `-DEXTRA_CONF_FILE=<file>` | none | a further configuration fragment, such as `emu.conf` or `release.conf` |
| `-DZOM_OTA=OFF` | `ON` | build without MCUmgr OTA |
| `-DZBOOT_IMAGE_VERSION=<version>` | 0.0.0 | image version for OTA ([OTA updates](ota.md#use)) |
| `-DZBOOT_HDA_ARGS="<options>"` | empty | options for `mkdisk.py` ([Boot and ZBoot](boot.md#configuration)) |
| `-DCONFIG_<NAME>=<value>` | none | any single Kconfig option, for example `-DCONFIG_MACCON_PORT=2525` |

### Switching a feature off

Every block in the section "features" of the board files can be set to `n`,
in the board file or with a further fragment:

```shell
printf 'CONFIG_MAC_WEB=n\n' > /tmp/noweb.conf
west build -b mac_classic app/zephyr-mac -d build/hw -- -DEXTRA_CONF_FILE=/tmp/noweb.conf
```

Kconfig then warns about the settings of that feature that are no longer
used, which is harmless.

## Features

The following table lists the switch of every feature (in
`modules/mac-classic/subsys/`) and the page that describes its options.
"On" means: enabled in the `mac_classic` and `mac_se` images.

| Option | Feature | In the images | Options described in |
|---|---|---|---|
| `CONFIG_SHELL_BACKEND_MAC` | the Zephyr shell on the Mac screen and the ADB keyboard | on | [Shell](#shell-and-boot-banner) |
| `CONFIG_MAC_SHELL_CMDS` | the commands `mac info`, `reboot`, `macos` | on | [Shell](#shell-and-boot-banner) |
| `CONFIG_MAC_SHELL_TEXTBENCH` | the command `textbench` | on | [Shell](#shell-and-boot-banner) |
| `CONFIG_MAC_BOOT_BANNER`, `CONFIG_MAC_BOOT_LOGO` | the boot banner with the kite logo | on | [Shell](#shell-and-boot-banner) |
| `CONFIG_MACCON` | the opencode terminal (`opencode`) | on | [opencode terminal](maccon.md#configuration) |
| `CONFIG_MAC_WEB` | the web browser (`zweb`) | on | [Web browser](zweb.md#configuration) |
| `CONFIG_MAC_PONG` | `zpong` | on | [zpong](zpong.md#configuration) |
| `CONFIG_MAC_SNAKE` | `zsnake` | on | [zsnake](zsnake.md#configuration) |
| `CONFIG_MAC_BLOCKS` | `zblocks` | on | [zblocks](zblocks.md#configuration) |
| `CONFIG_MAC_DEMO` | `zdemo` | on | [40C3 demo](zdemo.md#configuration) |
| `CONFIG_ZBOOT_OTA` | OTA updates with MCUmgr (`ota`) | on (`ota.conf`) | [OTA updates](ota.md#configuration) |
| `CONFIG_MAC_NET_STATIC_IPV4` | a static IPv4 address at boot | `mac_classic` only | [Network](#network) |
| `CONFIG_MAC_NET_DNS_SHELL` | the command `netcfg dns` | on | [Network](#network) |

The features depend on each other as follows:

* The full-screen programs (`zweb`, the games, `zdemo`) need
  `CONFIG_SHELL_BACKEND_MAC`.
* `zweb` uses the keyboard input and the line editor of the opencode
  terminal: `CONFIG_MACCON=n` also switches `zweb` off.
* `CONFIG_ZBOOT_OTA` needs the flash driver for the boot disk
  (`CONFIG_FLASH_SCSI_DISK`) and the boot-info block
  (`CONFIG_MAC68K_BOOTINFO`).

The portable logic of a feature has its own option
(`CONFIG_MACCON_CORE`, `CONFIG_MAC_WEB_CORE`, `CONFIG_MAC_PONG_CORE`,
`CONFIG_MAC_SNAKE_CORE`, `CONFIG_MAC_BLOCKS_CORE`, `CONFIG_MAC_DEMO_CORE`,
`CONFIG_MAC_FLOPPY_CODEC`), which the feature selects and which the unit
tests enable alone.

## Drivers

The following table lists the switch of every driver (in
`modules/mac-classic/drivers/`). A driver with "node" in the second column
is enabled by default when its devicetree node is enabled; both boards
enable all nodes except the ADB mouse and SCC channel B.

| Option | Default | Driver | Options described in |
|---|---|---|---|
| `CONFIG_MAC_VIA_INTC` | y with the node | VIA interrupt controller | none |
| `CONFIG_MAC_VIA_TIMER` | y with the node | system timer | none |
| `CONFIG_MAC_TEXT_CONSOLE` | y with the node | text console on the screen | [Text console](#text-console) |
| `CONFIG_UART_MAC_SCC` | y with the node | SCC serial port | none |
| `CONFIG_ADB`, `CONFIG_ADB_MAC_VIA` | n; y with the node | ADB bus | [ADB](adb.md#configuration) |
| `CONFIG_INPUT_ADB_KBD`, `CONFIG_INPUT_ADB_MOUSE` | y with the node | ADB keyboard and mouse | [ADB](adb.md#configuration) |
| `CONFIG_SCSI`, `CONFIG_SCSI_NCR5380` | n; y with the node | SCSI host | [SCSI and DaynaPORT](scsi-net.md#configuration) |
| `CONFIG_ETH_DAYNAPORT` | y with the node | DaynaPORT Ethernet | [SCSI and DaynaPORT](scsi-net.md#configuration) |
| `CONFIG_FLASH_SCSI_DISK` | y with the node | the boot disk as a flash device | [OTA updates](ota.md#configuration) |
| `CONFIG_SWIM_FLOPPY` | y with the node | floppy drive | [Floppy disks](floppy.md#configuration) |
| `CONFIG_ENTROPY_MAC_JITTER` | y with the node | entropy from timing jitter | none |
| `CONFIG_MAC68K_BOOTINFO` | y | read the boot-info block of ZBoot | none |

The defaults that the SoC sets (tick rate, interrupt numbers) are in
[Design](design.md#board-and-soc).

## Shell and boot banner

The following table lists the options of the shell backend, the Mac
commands and the banner (`subsys/shell/Kconfig`, `subsys/banner/Kconfig`).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_SHELL_BACKEND_MAC` | y with `CONFIG_SHELL`, `CONFIG_MAC_TEXT_CONSOLE` and `CONFIG_INPUT` | the shell backend `shell_mac` |
| `CONFIG_SHELL_MAC_PROMPT` | `"mac:~$ "` | the prompt |
| `CONFIG_SHELL_MAC_BANNER` | a hint at `opencode` and `help` | the line printed before the first prompt |
| `CONFIG_SHELL_MAC_RX_RING_SIZE` | 64 | keyboard input buffer in bytes |
| `CONFIG_SHELL_MAC_INIT_LOG_LEVEL` | 3 | initial log level on the shell; 0 = no log backend |
| `CONFIG_SHELL_MAC_LOG_MESSAGE_QUEUE_SIZE` | 16 | log message queue |
| `CONFIG_SHELL_MAC_LOG_MESSAGE_QUEUE_TIMEOUT` | 100 | timeout of the log message queue in ms |
| `CONFIG_MAC_SHELL_CMDS` | y | `mac info`, `reboot`, `macos` |
| `CONFIG_MAC_SHELL_TEXTBENCH` | y | `textbench` |
| `CONFIG_MAC_BOOT_BANNER` | y with `CONFIG_SHELL_BACKEND_MAC` | the boot banner on the screen |
| `CONFIG_MAC_BOOT_LOGO` | y | the kite logo next to the banner |

![Kite logo beside ZEPHYR lettering, Zephyr RTOS 4.5.99 on mac_se - Macintosh SE, 68000 @ 7.83 MHz, 4 MB, booted by ZBoot v2 from SCSI ID 2, and the prompt mac:~$](screenshots/boot-banner.png)
/// caption
The boot banner with the kite logo (`CONFIG_MAC_BOOT_BANNER`,
`CONFIG_MAC_BOOT_LOGO`), the banner line of the shell and the prompt
///

The board files also set Zephyr's own shell options: a stack of 8192
bytes, the thread priority 5, a terminal of 85 × 34, no colours, and the
`kernel` and `net` commands (`CONFIG_KERNEL_SHELL`, `CONFIG_NET_SHELL`).
The input thread runs at priority 2
([Design](design.md#the-input-thread-above-the-shell)).

## Text console

The following table lists the options of `mactext`
(`drivers/console/Kconfig`).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_MAC_TEXT_CONSOLE` | y with an enabled `apple,mac-video` node | the text console |
| `CONFIG_MAC_TEXT_CONSOLE_PRINTK` | y | send `printk()` and standard output to the screen |
| `CONFIG_MAC_TEXT_CONSOLE_JUMP_SCROLL_MS` | 40 | shortest interval between two scrolls while output keeps coming |
| `CONFIG_MAC_TEXT_CONSOLE_CURSOR_BLINK_MS` | 500 | half period of the cursor blink; 0 = steady block |
| `CONFIG_MAC_TEXT_CONSOLE_INIT_PRIORITY` | 61 | init priority |

## Network

The following table lists the options of `subsys/netcfg/Kconfig`. The
values that the `mac_classic` image sets are in
[Network](network.md#addresses); the options of the network stack are in
[SCSI and DaynaPORT](scsi-net.md#network-stack).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_MAC_NET_STATIC_IPV4` | n | set a static IPv4 address at boot and do not start DHCP |
| `CONFIG_MAC_NET_STATIC_IPV4_ADDR` | `"192.168.1.42"` | the address |
| `CONFIG_MAC_NET_STATIC_IPV4_NETMASK` | `"255.255.255.0"` | the netmask |
| `CONFIG_MAC_NET_STATIC_IPV4_GW` | `""` | the gateway; empty = none |
| `CONFIG_MAC_NET_DNS_SHELL` | y | the command `netcfg dns` |

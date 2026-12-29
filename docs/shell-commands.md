---
title: "Shell commands"
description: "Reference of all commands of the Zephyr shell on the Mac screen: the programs, the network, disk and system commands, with their arguments."
---

# Shell commands

This page is the reference for the commands of the Zephyr shell on the Mac
screen (prompt `mac:~$`). It lists every command that the `mac_classic` and
`mac_se` images add to Zephyr, with all arguments, and the Zephyr commands
that the images enable. How to use a feature is on its own page, which each
entry links.

In the synopses, `<name>` is a value that you supply, `[...]` is optional
and `a|b` is a choice. ++tab++ completes a command, ++up++ and ++down++
recall the history, and `help` lists all commands.

The following table is the overview.

| Command | Purpose |
|---|---|
| [`opencode`](#opencode) | the opencode terminal |
| [`zweb`](#zweb) | the web browser |
| [`zpong`](#zpong), [`zsnake`](#zsnake), [`zblocks`](#zblocks) | the games |
| [`zdemo`](#zdemo) | the 40C3 demo |
| [`floppy`](#floppy) | the internal floppy drive |
| [`ota`](#ota) | the state of network updates |
| [`dayna`](#dayna) | the DaynaPORT driver and the BlueSCSI WiFi |
| [`scsi`](#scsi) | the SCSI bus |
| [`netcfg`](#netcfg) | the DNS server |
| [`mac`](#mac) | information about the machine |
| [`reboot`](#reboot), [`macos`](#macos) | restart into Zephyr, or once into Mac OS |
| [`textbench`](#textbench) | speed test of the text console |
| [`kernel`, `net`, `help`](#zephyr-commands) | commands of Zephyr |

The full-screen programs (`opencode`, `zweb`, the games, `zdemo`) run only
in the shell on the Mac screen; on another shell backend they print
`<command> runs on the Mac screen shell only`.

## Programs

### opencode

```text
opencode [<host> [<port>]]
```

Starts the [opencode terminal](maccon.md). `maccon` is an alias.

| Argument | Meaning |
|---|---|
| `<host>` | IPv4 address or host name of the PC that runs macterm; default `CONFIG_MACCON_SERVER` |
| `<port>` | TCP port from 1 to 65535; default `CONFIG_MACCON_PORT` (2323) |

Values given here stay until the next reboot. ++cmd+q++ or the local
command `:quit` returns to the shell. The local commands of the terminal
(they start with a colon) are in [opencode terminal](maccon.md#local-commands).

### zweb

```text
zweb [-p <host>[:<port>]] [<url>]
zweb <a.b.c.d>[:<port>] [<url>]
```

Starts the [web browser](zweb.md).

| Argument | Meaning |
|---|---|
| `-p <host>[:<port>]` | the PC that runs zwebproxy, by IPv4 address or host name; default `CONFIG_MAC_WEB_PROXY_HOST` and `CONFIG_MAC_WEB_PROXY_PORT` (8023) |
| `<a.b.c.d>[:<port>]` | the same, as a bare IPv4 address |
| `<url>` | the page to load; default: the start page, or the last page again |

The proxy stays selected until the next reboot.

### zpong

```text
zpong [demo]
```

Starts [zpong](zpong.md). With `demo` the computer plays every side whose
keys are not held.

### zsnake

```text
zsnake [demo] [wrap] [seed <n>]
```

Starts [zsnake](zsnake.md). The arguments can be given in any order.

| Argument | Meaning |
|---|---|
| `demo` | the computer steers; the arrow keys take over |
| `wrap` | open walls: the snake leaves on one side and enters on the other |
| `seed <n>` | a fixed sequence of food positions for `<n>` other than 0 (decimal, or hexadecimal with `0x`) |

### zblocks

```text
zblocks [demo]
```

Starts [zblocks](zblocks.md). With `demo` the computer plays.

### zdemo

```text
zdemo [loop] [<part>]
zdemo bench
```

Starts the [40C3 demo](zdemo.md).

| Argument | Meaning |
|---|---|
| `loop` | start again after the credits until a key quits |
| `<part>` | a digit from 1 to 7: the part to start with |
| `bench` | do not start the demo; time four drawing loops and print one line per loop |

## Disks and updates

### floppy

```text
floppy status
floppy drive [0|1]
floppy eject
floppy read <block> [<count>]
floppy sum <block> [<count>]
floppy fill <block> [<count>] [<byte>]
floppy mount
floppy umount
floppy ls [<path>]
floppy cat <file>
```

Commands for the internal [floppy drive](floppy.md). Numbers are decimal,
or hexadecimal with `0x`.

| Sub-command | Meaning |
|---|---|
| `status` | controller, drives, the disk and the counters |
| `drive [0\|1]` | show or select the drive |
| `eject` | eject the disk |
| `read <block> [<count>]` | hex dump of blocks; `<count>` defaults to 1 and is at most 8 |
| `sum <block> [<count>]` | CRC-32 of blocks, and the read speed |
| `fill <block> [<count>] [<byte>]` | overwrite blocks with `<byte>` (default `0xA5`) |
| `mount` | read the file system (HFS or FAT) and show it |
| `umount` | forget the file system |
| `ls [<path>]` | list a folder |
| `cat <file>` | print a file |

!!! warning "`floppy fill` destroys data"

    It overwrites the blocks without asking.

### ota

```text
ota status
ota confirm
ota punch <ipv4> <port>
```

State of [OTA updates](ota.md). The upload itself is started from the PC.

| Sub-command | Meaning |
|---|---|
| `status` | the running slot, the swap state, and the entries of the boot control block |
| `confirm` | confirm the running test image, so that ZBoot does not revert it |
| `punch <ipv4> <port>` | send one UDP datagram from the MCUmgr port to that address, to open a path through a NAT |

## Network

### dayna

```text
dayna status
dayna wifi [info]
dayna wifi scan
dayna wifi join <ssid> [<key> [<channel>]]
```

The [DaynaPORT driver](scsi-net.md) and the WiFi of the BlueSCSI
([Network](network.md#wifi)).

| Sub-command | Meaning |
|---|---|
| `status` | present, enabled and carrier state, SCSI ID, MAC address, frame and error counters |
| `wifi`, `wifi info` | the connected network, signal, channel, IPv4 settings and a subnet check |
| `wifi scan` | scan for networks and list them |
| `wifi join <ssid> [<key> [<channel>]]` | join a network; the join is asynchronous, check with `dayna wifi` |

### scsi

```text
scsi scan
scsi inquiry <id>
scsi stats
scsi reset
scsi bench <id> [<blocks>] [w]
```

The [SCSI host](scsi-net.md).

| Sub-command | Meaning |
|---|---|
| `scan` | INQUIRY to all IDs |
| `inquiry <id>` | INQUIRY to one ID |
| `stats` | statistics of the host: commands, selection timeouts, lost arbitrations, phase errors, timeouts, bus resets |
| `reset` | reset the SCSI bus |
| `bench <id> [<blocks>] [w]` | time a READ(10) of `<blocks>` blocks of 512 bytes from block 0 (default 128); with `w`, write the same data back |

!!! warning "`scsi reset` and `scsi bench ... w`"

    A bus reset disables the DaynaPORT until the driver enables it again.
    `scsi bench` with `w` writes to the disk; it writes back what it read.

### netcfg

```text
netcfg dns [<a.b.c.d>]
```

Shows the DNS server, or sets it ([Network](network.md#another-network)).

## System

### mac

```text
mac info
```

Prints the board, the Zephyr version, the ROM checksum and version, the RAM
size, what ZBoot reported (loader version, SCSI ID, image size, the time at
boot), the screen, the uptime and the devices on the SCSI bus.

### reboot

```text
reboot
```

Restarts through the ROM: the ROM runs ZBoot, and ZBoot loads Zephyr again
([Boot and ZBoot](boot.md#reboot-and-the-return-to-mac-os)).

### macos

```text
macos
```

Restarts into Mac OS once: ZBoot skips Zephyr at the next start
([First boot](first-boot.md#back-to-mac-os)).

### textbench

```text
textbench [pattern]
```

Measures the throughput of the text console in seven tests and prints one
line per test. It clears the screen. `textbench pattern` draws a fixed test
screen instead ([Design](design.md#text-console)).

## Zephyr commands

The images enable the following commands of Zephyr. Their sub-commands are
described by `help` and in the
[Zephyr shell documentation](https://docs.zephyrproject.org/latest/services/shell/index.html).

| Command | Examples |
|---|---|
| `help` | all commands |
| `kernel` | `kernel uptime`, `kernel threads`, `kernel version` |
| `net` | `net iface`, `net ping <address>`, `net route`, `net arp`, `net stats`, `net ipv4`, `net dhcpv4`, `net capture` ([Network](network.md#diagnostics)) |

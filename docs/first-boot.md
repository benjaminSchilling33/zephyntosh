---
title: "First boot"
description: "What the Macintosh shows at power-on with the Zephyr disk, the first commands to type, how to get back to Mac OS, and what to check when it does not boot."
---

# First boot

This page walks through the first start of the Mac from the Zephyr disk:
what you see at power-on, the first commands to type, and how to get back
to Mac OS. It assumes that the SD card is prepared as in
[Hardware setup](hardware.md#sd-card).

## Power on

1. Switch the Mac on. After the Happy Mac you see the
   [ZBoot](glossary.md#zboot) screen:

    ```text
    ZBoot 2 - Zephyr loader for the compact Macintosh
    ROM xxxx  ID 2  MemTop 00400000  SP ...  Heap ...
    Press any key now to start Mac OS instead.
    Loading ........ OK
    Starting Zephyr...
    ```

2. Wait without pressing a key. After 2 s ZBoot loads Zephyr, and you see
   the boot banner (the kite logo, the Zephyr version, the board and the
   RAM size), the network line and the prompt:

    ```text
    eth0: DaynaPORT 00:80:19:..., static IPv4 10.0.0.14/255.0.0.0 gw 10.0.0.1
    mac:~$
    ```

3. Type a first command and press ++"Return"++:

    ```console
    mac:~$ mac info
    ```

You should see the board `mac_classic`, 4096 KB of RAM, the ROM version,
the line `ZBoot v2 from SCSI ID 2` and the devices on the SCSI bus. The
whole start takes about 15 s.

<div class="grid" markdown>

![ZBoot 2 - Zephyr loader for the compact Macintosh, ROM 0276, ID 2, MemTop 00400000, Image bytes 00071374 at block 00000081, Press any key now to start Mac OS instead, Boot control block line, and Loading with three dots](screenshots/hw-image-zboot.png)
/// caption
The ZBoot screen of a `mac_classic` image, running in Snow
///

![Boot line with static IPv4 10.0.0.14, then shell output of mac info with Board mac_classic, Zephyr 4.5.99 and Boot ZBoot v2 from SCSI ID 2, kernel uptime 15316 ms and dayna status counters](screenshots/hw-image-shell.png)
/// caption
The Zephyr shell of a `mac_classic` image: `mac info`, `kernel uptime` and
`dayna status`
///

</div>

!!! note "About these two pictures"

    They show the released `mac_classic` image running in Snow, not a photo
    of the real Mac.

## First commands

++tab++ completes a command, and ++up++ and ++down++ recall the history.
The following table lists commands to try first.

| Command | What it shows |
|---|---|
| `help` | all commands |
| `mac info` | RAM, ROM, boot information, SCSI devices |
| `dayna wifi` | the WiFi network and the IPv4 settings ([Network](network.md)) |
| `zpong demo` | a game that plays by itself; ++q++ quits ([Games](zpong.md)) |
| `opencode` | the opencode terminal; ++cmd+q++ returns to the shell ([opencode terminal](maccon.md)) |

The full-screen programs (`opencode`, `zweb`, the games, `zdemo`) take over
the screen and the keyboard. ++cmd+q++ gives them back to the shell; in
`zweb`, the games and `zdemo`, ++q++ and ++esc++ do the same.

All commands with their arguments are in
[Shell commands](shell-commands.md).

## Back to Mac OS

* **Once.** Type `macos` in the shell, or hold any key other than
  ++caps-lock++ while ZBoot shows "Press any key now to start Mac OS
  instead".
* **For good.** Remove `HD2_512.hda` from the SD card, or rename it so that
  its name no longer starts with `HD`.
* **Without ZBoot.** ++cmd+option+shift+"Delete"++ at power-on makes the
  ROM skip all SCSI drivers.

How ZBoot decides, and what `reboot` and `macos` do, is in
[Boot and ZBoot](boot.md#how-it-works).

## If it does not boot

The following table lists what to check.

| Symptom | Check |
|---|---|
| No ZBoot screen, Mac OS boots | Two images claim the same SCSI ID, or the file name is wrong: read `log.txt` on the SD card ([SD card](hardware.md#sd-card)). |
| `ZBOOT ERROR: ...` | Take a photo of the screen. The message names the cause: less than 4 MB, a SCSI read error, a wrong checksum ([messages](boot.md#messages)). Mac OS boots after 15 s. |
| The shell appears, but there is no network | [Network: troubleshooting](network.md#troubleshooting) |

!!! tip "The screen is the debug channel"

    Without a serial cable, a photo of the `ZBOOT ERROR` screen is the
    only debug information before Zephyr runs.

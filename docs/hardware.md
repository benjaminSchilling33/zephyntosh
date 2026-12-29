---
title: "Hardware setup"
description: "How to set up a Macintosh Classic or SE with a BlueSCSI v2 WiFi for Zephyntosh: SD card, SCSI IDs, the programs on the PC, the status on the real Mac and a checklist."
---

# Hardware setup

This page shows how to run the image on a Macintosh Classic with a
[BlueSCSI](glossary.md#bluescsi) v2 WiFi: the SD card and the programs on
the PC. It also records what has been verified on the real Mac.
What you see at power-on is in [First boot](first-boot.md); addresses, WiFi
and network troubleshooting are in [Network](network.md).

**Status:** <span class="status-hw">real Mac</span> Tested with a Macintosh
Classic (4 MB) and a BlueSCSI v2 with a Raspberry Pi Pico 2 W on firmware
v2026.08.17.

You need a Macintosh Classic or SE FDHD with 4 MB of RAM and an ADB
keyboard, a BlueSCSI v2 with WiFi, a 2.4 GHz WiFi network, and, for
`opencode`, `zweb` and OTA updates, a PC on the same network. The full list
with the reason for each item is in
[Requirements](requirements.md#to-run-it-on-a-real-mac).

!!! warning "BlueSCSI firmware"

    Use firmware v2026.08.17. Older firmware frames DaynaPORT reads
    differently ([SCSI and DaynaPORT](scsi-net.md#protocol)).

## SD card

1. Build the image, or take `zephyr-mac.hda` from a build
   ([Development environment](development.md#building)).
2. Copy it to the SD card of the BlueSCSI as `HD2_512.hda`.
3. Create an empty file `NE4.hda` on the card.
4. Create `bluescsi.ini` on the card with the WiFi credentials:

    ```ini
    [SCSI]
    WiFiSSID=<ssid>
    WiFiPassword=<password>
    ```

    `<ssid>` and `<password>` are the name and the password of your WiFi
    network.

5. Put the card into the BlueSCSI and switch the Mac on.

You should see the ZBoot screen and then the Zephyr shell
([First boot](first-boot.md#power-on)).

The following table shows the files on the card after these steps.

| File | SCSI ID | Content |
|---|---|---|
| your Mac OS disk, for example `HD0_512.hda` | 0 (or 1) | unchanged |
| `HD2_512.hda` | 2 | the Zephyr image `zephyr-mac.hda`, renamed |
| `NE4.hda` | 4 | empty: makes ID 4 the [DaynaPORT](glossary.md#daynaport) network device |
| `bluescsi.ini` | none | WiFi credentials |

The file name sets the SCSI ID (`HD2` is ID 2) and the block size (`_512`).
The reference for `NE4.hda` and `bluescsi.ini` is the BlueSCSI guide
[WiFi DaynaPORT](https://bluescsi.com/docs/WiFi-DaynaPORT); its steps for
MacTCP, Open Transport and the driver installation are not needed
([Requirements](requirements.md#what-you-do-not-need)).

!!! warning "One image per SCSI ID"

    Each ID can hold only one image. If `log.txt` on the card says
    `Ignoring /HDx_512.hda, SCSI ID x is already in use!`, rename the
    Zephyr image to a free ID (0 to 6, not 4). [ZBoot](glossary.md#zboot)
    works from any ID.

The ROM runs the driver of every SCSI disk before it picks the startup
disk, and ZBoot is the driver of the Zephyr disk. Zephyr therefore boots
whatever the Startup Disk setting of Mac OS says
([Boot and ZBoot](boot.md#how-it-works)).

## The PC

The PC runs the two programs that the Mac connects to. Any system with
Python 3 works. Windows with WSL2 also needs firewall rules for each
program: for [macterm](maccon.md#windows-firewall-wsl2) and for
[zwebproxy](zweb.md#windows-firewall-wsl2).

1. Start [macterm](glossary.md#macterm), the bridge to opencode. It needs
   `opencode` on `PATH`:

    ```shell
    python3 host/macterm/macterm.py --port 2323
    ```

2. Start [zwebproxy](glossary.md#zwebproxy), the proxy for `zweb`, on port
   8023:

    ```shell
    tools/webproxy/zwebproxy-start.sh --install
    ```

You should see `opencode` on the Mac connect (`CONNECTED` in its status
bar) and `zweb` show its start page.

For a permanent macterm, copy `host/macterm/` to `~/macterm` and use
`macterm.service` (a systemd user unit) or `macterm-start.sh` (for WSL
without systemd).

!!! warning "macterm options"

    Run macterm without `--server-echo` and `--page`: the Mac echoes and
    pages locally.

How to use the two programs is in [opencode terminal](maccon.md) and
[Web browser](zweb.md). The addresses that the Mac expects them at are in
[Network](network.md#addresses).

## Status on the real Mac

The following has been verified on a Macintosh Classic with a BlueSCSI v2
on firmware v2026.08.17:

* Boot from the BlueSCSI through ZBoot into the Zephyr shell on the screen.
* The ADB keyboard in the shell.
* The network over the BlueSCSI WiFi with the static address: ping,
  `opencode` through macterm, [MCUmgr](glossary.md#mcumgr-and-smp).
* An OTA update over WiFi: 345 KB in 18 minutes with `tools/ota_upload.py`
  ([OTA updates](ota.md)).
* `zweb` through zwebproxy: the start page and a followed link.
* The games `zpong`, `zsnake` and `zblocks`, and `zdemo`: they run and
  play. Their frame rates were not measured on the Mac.

The following has run only in Snow and is not verified on the real Mac:
the floppy driver, the frame rates of the games and of `zdemo`, `reboot`
and `macos`, a run of 8 hours, the drift of the system clock.

!!! warning "Pseudo-DMA is off on purpose"

    SCSI data moves by programmed I/O only
    (`CONFIG_SCSI_NCR5380_PDMA=n`). With pseudo-DMA the BlueSCSI left
    data-phase handshakes unfinished and the DaynaPORT stopped delivering
    frames; Snow never showed this. Measure the transfer rate on the Mac
    with `scsi bench <id>`, where `<id>` is the SCSI ID of the Zephyr disk.
    Background:
    [Transfer mode on the real Mac](scsi-net.md#transfer-mode-on-the-real-mac).

### What only the real Mac shows

Snow emulates an SE FDHD with the SE ROM. The following can be tested only
on a Macintosh Classic:

* the boot path of the Classic ROM into ZBoot, and its low-memory values
  (screen base, top of RAM);
* the timing of the 5380 against a BlueSCSI;
* the WiFi vendor commands of the BlueSCSI;
* the timing of the ADB transceiver;
* the warm start for `macos` and `reboot` on the Classic ROM;
* the drift of the system clock over a long run;
* packet loss on WiFi.

The hardware facts that rest on a source and not on the real Mac are
listed in the
[Hardware reference](hardware-reference.md#not-verified-on-the-real-mac).

### Hardware checklist

For a new image or new firmware, go through this list and note what you
see. A photo of the screen helps. The addresses are those of the example
setup ([Network](network.md#addresses)).

- [ ] ZBoot screen: ROM version, `ID 2`, `MemTop 00400000`.
- [ ] `mac:~$` within about 15 s of power-on; the text is sharp and fully
      on the screen.
- [ ] A key at the ZBoot prompt boots Mac OS. Without the Zephyr image Mac
      OS boots as before.
- [ ] Typing, ++shift++, ++caps-lock++, ++ctrl+c++, ++"Delete"++,
      ++"Return"++, history with ++up++ and ++down++, completion with
      ++tab++; no stuck or repeated keys.
- [ ] `kernel uptime` matches a stopwatch within 1 %.
- [ ] `mac info`: RAM 4096 KB; SCSI lists the Mac OS disk, the Zephyr
      image and `Dayna SCSI/Link`.
- [ ] `dayna status`: `present 1 enabled 1 carrier 1`; `dayna wifi` shows
      the SSID.
- [ ] `ping 10.0.0.14` from the PC; afterwards `dayna status` shows no
      errors.
- [ ] `opencode`: `CONNECTED` and `ready` in the status bar; `/help`; a
      short prompt is answered; ++ctrl+c++ cancels; ++cmd+q++ returns to
      the shell.
- [ ] `zweb`: the start page, a link, ++g++ and `example.com`, ++q++.
- [ ] OTA: upload, test boot, confirm ([OTA updates](ota.md)).
- [ ] `reboot` and `macos`; the next power-on boots Zephyr again.
- [ ] 8 hours idle or in an `opencode` session without a hang; then
      `kernel uptime`, `dayna status`, `net iface`.

---
title: "Glossary"
description: "The terms that the Zephyntosh documentation uses: the names of this project's programs and of the hardware, protocols and tools it works with."
---

# Glossary

This page explains the terms that the documentation uses, in alphabetical
order. Each entry links the page that describes the subject.

## ADB

The Apple Desktop Bus: the serial bus of the keyboard and the mouse on the
Macintosh SE and later. On the SE and the Classic a small microcontroller,
the ADB transceiver, does the bit timing, and the 68000 talks to it through
the VIA. See [ADB](adb.md).

## BlueSCSI

An open hardware SCSI device that presents files on an SD card as SCSI
disks. The BlueSCSI v2 with a Raspberry Pi Pico W or Pico 2 W also presents
a network adapter over its WiFi radio (see [DaynaPORT](#daynaport)). In
this project it is the boot disk and the network adapter of the Mac. See
[Hardware setup](hardware.md).

## Boot-info block

A small structure that ZBoot writes to `0x3F0000` before it starts Zephyr.
It carries what Zephyr cannot find out later: the ROM version, the RAM
size, the SCSI ID it booted from. See [Boot and ZBoot](boot.md#how-it-works).

## DaynaPORT

The Dayna SCSI/Link, an Ethernet adapter for the SCSI port, sold for the
Macintosh in the 1990s. The BlueSCSI v2 and Snow emulate its command set,
so the Mac sends and receives Ethernet frames with SCSI commands. See
[SCSI and DaynaPORT](scsi-net.md).

## maccon

The terminal program on the Mac: the code behind the shell command
`opencode`. It shows what macterm sends, edits the input line locally and
keeps a scrollback. See [opencode terminal](maccon.md).

## macterm

The program on the PC that connects the Mac to opencode. It listens on TCP
port 2323, runs an opencode session and sends its output to the Mac as
plain text. See [opencode terminal](maccon.md#macterm).

## mactext

The text console driver of this project for the screen of the compact Mac:
85 × 34 characters in a 6x10 font. See [Design](design.md#text-console).

## MCUmgr and SMP

MCUmgr is Zephyr's device management subsystem; SMP (Simple Management
Protocol) is its protocol. Zephyntosh uses them over UDP to upload a new
image. `smpmgr` is a client for the PC. See [OTA updates](ota.md).

## Native simulator

`native_sim` is a Zephyr board that builds the application as a Linux
program. The unit
tests of the portable code run on it. See
[Testing](testing.md#unit-and-driver-tests).

## opencode

An AI coding agent that runs in a terminal on the PC. Zephyntosh makes the
Mac a terminal for it; opencode itself does not run on the Mac. See
[opencode terminal](maccon.md).

## PIO and pseudo-DMA

Two ways to move data bytes through the NCR 5380 SCSI controller. With
programmed I/O (PIO) the driver does the REQ and ACK handshake for every
byte. With pseudo-DMA the chip does the handshake and the driver reads or
writes a special address. See
[SCSI and DaynaPORT](scsi-net.md#transfer-mode-on-the-real-mac).

## SCC

The Zilog 8530 serial communications controller of the Mac, with two
channels: the modem port (channel A) and the printer port (channel B). See
[Hardware reference](hardware-reference.md#scc).

## Slot, test and confirm

The Zephyr disk has two image slots, A and B. An update is written to the
slot that is not running and marked for a test boot. ZBoot boots it once;
if Zephyr then confirms the image, it stays, otherwise ZBoot reverts to the
previous slot at the next boot. See [OTA updates](ota.md#how-it-works).

## Snow

An emulator for classic Macintosh computers, written by Thomas W. This
project uses its core in a scriptable runner, `snow-headless`, to emulate a
Macintosh SE FDHD. "Snow" on these pages means that emulated Mac. See
[Emulator](emulator.md).

## SWIM and IWM

The floppy disk controllers of the Mac. The IWM (Integrated Woz Machine)
reads and writes GCR disks of 400 KB and 800 KB. The SWIM (Sander-Wozniak
Integrated Machine) adds MFM for 720 KB and 1.44 MB disks. See
[Floppy disks](floppy.md).

## twister

Zephyr's test runner. It builds and runs the test suites in `tests/` on one
or more boards. See [Testing](testing.md#unit-and-driver-tests).

## VIA

The 6522 Versatile Interface Adapter of the Mac: two 8-bit ports, two
timers, a shift register and seven interrupt sources. Zephyr uses it as
interrupt controller, system timer and ADB interface. See
[Hardware reference](hardware-reference.md#via).

## ZBoot

The boot loader of Zephyntosh. The Mac ROM runs it as the SCSI driver of
the Zephyr disk, and it loads Zephyr from that disk. See
[Boot and ZBoot](boot.md).

## zwebproxy

The program on the PC that fetches web pages for `zweb` and sends them to
the Mac as plain text. It listens on TCP port 8023. See
[Web browser](zweb.md#the-proxy).

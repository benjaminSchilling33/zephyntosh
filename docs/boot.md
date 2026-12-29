---
title: "Boot and ZBoot"
description: "ZBoot, the boot loader that the Mac ROM runs from the Zephyr disk: the disk image and its options, the memory map, how the takeover, reboot and the return to Mac OS work, tests and limits."
---

# ZBoot: the boot loader and the disk image

ZBoot is the boot loader of Zephyntosh. It is the SCSI driver of a
dedicated disk image on the [BlueSCSI](glossary.md#bluescsi): the Mac ROM
loads and runs it during startup, and it loads Zephyr from the same disk,
without Mac OS. This page describes the loader, the disk image and the
memory map. What you see at power-on is in [First boot](first-boot.md);
updating the image over the network is in [OTA updates](ota.md).

**Status:** <span class="status-hw">real Mac</span> The Macintosh Classic
boots through ZBoot into the Zephyr shell, and loads an image that was
installed by an OTA update. <span class="status-emu">emulator</span> A key
at the prompt, `macos`, `reboot`, the test boot and its revert.

![ZBoot 2 - Zephyr loader for the compact Macintosh, ROM 0276, ID 1, MemTop 00400000, Image bytes 0000A158 at block 00000081, Press any key now to start Mac OS instead, Boot control block: Image bytes 0000A158 at block 00000081, Loading and two dots](screenshots/m1-zboot-loader.png)
/// caption
The ZBoot screen while it loads an image in Snow
///

## Use

Every build for `mac_classic` or `mac_se` writes the disk image with the
default behaviour: Zephyr boots unless a key is pressed within 2 s. To
build an image that behaves differently you need a working build
([Development environment](development.md#building)).

1. Pass the options of `mkdisk.py` through the CMake variable
   `ZBOOT_HDA_ARGS`, separated by semicolons:

    ```shell
    west build -b mac_classic app/zephyr-mac -d build/hw -- -DZBOOT_HDA_ARGS="--delay;3"
    ```

2. Copy `build/hw/zephyr/zephyr-mac.hda` to the SD card
   ([Hardware setup](hardware.md#sd-card)).

You should see the changed behaviour at the next power-on: in this example
ZBoot waits 3 s for a key.

To build a disk image from existing files without a build, run the script
yourself:

```shell
python3 -I modules/mac-classic/loader/mkdisk.py --loader <zboot.bin> \
    --image <zephyr-image.bin> --elf <zephyr.elf> --out HD2_512.hda
```

`<zboot.bin>`, `<zephyr-image.bin>` and `<zephyr.elf>` are the files of
that name in `build/<dir>/zephyr/`.

## Configuration

The following table lists the options of
[`loader/mkdisk.py`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/loader/mkdisk.py).

| Option | Default | Meaning |
|---|---|---|
| `--loader <file>` | required | `zboot.bin` |
| `--image <file>` | required | the Zephyr image (`objcopy -O binary`) |
| `--elf <file>` | none | `zephyr.elf`, for sanity checks |
| `--out <file>` | required | the disk image |
| `--delay <seconds>` | 2 | how long ZBoot waits for a key |
| `--key-boots-zephyr` | off | invert the choice: Mac OS boots silently unless a key is held |
| `--size-mb <n>` | 2 | minimum size of the disk in MiB |
| `--load <address>` | `0x100000` | staging address of the loader |
| `--version <version>` | 0.0.0 | image version, `MAJOR.MINOR.REV[+BUILD]` |
| `--ota-out <file>` | none | also write the image alone, for an OTA upload |

The build passes `--loader`, `--image`, `--elf`, `--out`, `--ota-out` and
`--version` itself. The following table lists the CMake variables.

| Variable | Default | Meaning |
|---|---|---|
| `ZBOOT_HDA_ARGS` | empty | further options for `mkdisk.py`, separated by semicolons |
| `ZBOOT_IMAGE_VERSION` | 0.0.0 | the value for `--version` ([OTA updates](ota.md#use)) |

## The disk image

`zephyr-mac.hda` is a raw disk of 2 MiB with 512-byte blocks. The following
table shows its layout.

| Blocks | Content |
|---|---|
| 0 | Driver Descriptor Map: signature `'ER'`, one driver entry of type 1 that points at block 64 |
| 1 to 63 | Apple partition map with four entries: `Apple_partition_map`, `Apple_Driver` (named "Macintosh", with the size and checksum of the loader), `Apple_HFS` (the placeholder) and `Zephyr_Image` |
| 64 to 95 | ZBoot, at most 32 blocks |
| 96 to 126 | placeholder `Apple_HFS` partition (zeros, never read) |
| 127 | boot control block ([`include/mac/zboot_ota.h`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/include/mac/zboot_ota.h)) |
| 128 to 2111 | image slot A (992 KiB) |
| 2112 to 4095 | image slot B (992 KiB) |

A slot holds the image in MCUboot format: a 512-byte header, the raw
image, and a SHA-256 ([OTA updates](ota.md#how-it-works)). The boot control
block names the image to load (first block, length, word sum), a fallback
image and the flags of a test boot.

## Memory map

The following table shows how the 4 MB of RAM are used once Zephyr runs.
The physical memory map of the machine is in the
[Hardware reference](hardware-reference.md#memory-map).

| Range | Use |
|---|---|
| `0x000000-0x0003FF` | 68000 vector table (Zephyr is linked at 0) |
| `0x000400-0x3EFFFF` | Zephyr: text, data, BSS, stacks, heap (`memory@0`, `0x3F0000` bytes) |
| `0x3F0000` | boot-info block of ZBoot ([`include/mac/bootinfo.h`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/include/mac/bootinfo.h), `mac_bootinfo()`) |
| `0x3F0FF0` | one-shot flag of the `macos` command |
| `0x3F1000` | trampoline of ZBoot and its stack, only during the takeover |
| `0x3F2700` | alternate screen buffer (unused) |
| `0x3FA700` | main screen buffer: 512 × 342, 64 bytes per row, 1 = black |
| `0x3FFD00` | sound buffer (sound is off) |

!!! warning "Image size limit: about 1 MB"

    ZBoot stages the image at `0x100000` while the ROM still runs, and the
    stack of the ROM is at about `0x1FF962`. An image is therefore limited
    to about 1 MB; ZBoot and the slot size (992 KiB) enforce it.

## Messages

ZBoot prints the following lines. `<hex>` is a value that depends on the
error.

| Message | Meaning |
|---|---|
| `ROM <version>  ID <n>  MemTop <hex>  SP <hex>  Heap <hex>` | ROM version word, the SCSI ID of the Zephyr disk, the top of RAM, the stack pointer of the ROM and the end of the system heap |
| `Press any key now to start Mac OS instead.` | the key window is open |
| `Key pressed: skipping Zephyr, starting Mac OS...` | ZBoot returns to the ROM |
| `Test boot of a new image (reverts unless confirmed)` | first boot after an OTA update that was marked for test |
| `New image was not confirmed: reverting to the previous one` | the test image was not confirmed; ZBoot loads the previous image |
| `ZBOOT ERROR: need 4 MB RAM, MemTop = <hex>` | the Mac has less than 4 MB |
| `ZBOOT ERROR: bad image length <hex>` | the image is empty or does not fit below `0x3F0000` |
| `ZBOOT ERROR: staging area overlaps heap/stack: <hex>` | the staging address collides with the system heap or the stack of the ROM |
| `ZBOOT ERROR: SCSI read failed, err/status = <hex>` | a block could not be read |
| `ZBOOT ERROR: image checksum mismatch, got <hex>` | the word sum of the image is wrong |
| `ZBOOT ERROR: bad reset vectors, PC = <hex>` | the image does not start with a valid stack pointer and entry point |
| `ZBOOT ERROR: SCSI write failed (boot control block), err/status = <hex>` | the boot control block could not be written |

After an error ZBoot waits about 15 s and returns to the ROM, so Mac OS can
still boot.

## How it works

### What the ROM does

During startup the ROM probes the SCSI IDs from 7 down to 0. For each disk
it reads the Driver Descriptor Map, loads the driver of type 1 into the
system heap and calls its first byte with the SCSI ID in register D5. It
does this for all disks before it looks at the startup disk setting in the
parameter RAM, so that setting cannot keep ZBoot from running. A ZBoot disk
on any ID runs before Mac OS starts.

The SE ROM (`mac_rom` `se/os/scsi_boot.s`, `se/boot/boot_search.s`) has
three conditions, and the disk image meets them:

* The partition map must contain an `Apple_HFS` entry, or the ROM discards
  the driver. That is what the placeholder partition is for.
* If an `Apple_Driver` entry matches the start and size of the driver
  entry, the ROM checks the checksum of the driver and refuses it on a
  mismatch. `mkdisk.py` makes the two match, so the checksum protects the
  loader.
* The driver must preserve the registers. When it returns, the ROM treats
  the ID as done and goes on.

++cmd+option+shift+"Delete"++ at power-on makes the ROM skip all SCSI
drivers, ZBoot included.

### What ZBoot does

ZBoot first shows its banner and polls the key map of the ROM for the key
window. A key that is held or pressed, other than ++caps-lock++, makes it
return to the ROM: no driver is installed for this ID, and the ROM boots
Mac OS from the next disk. The same happens when the one-shot flag of the
`macos` command is set; ZBoot clears the flag first.

Otherwise ZBoot reads the boot control block. A valid block names the image
to load; without one ZBoot loads slot A. For a test boot the block carries
a trial flag: ZBoot marks the boot as tried and loads the new image. If it
finds "tried" still set at the next boot, the image was never confirmed, and
ZBoot swaps the two entries and loads the previous image. Writing this
block is the only disk write ZBoot does; it never touches another disk.

ZBoot then checks that the Mac has 4 MB and that the staging area lies
above the system heap and at least 8 KB below the stack of the ROM. It
reads the image with the SCSI Manager of the ROM, 64 blocks per command,
into the staging area at `0x100000`, and checks a 32-bit word sum and the
reset vectors.

The takeover follows. ZBoot masks all interrupts, quiesces the VIA (all
interrupts off, sound off, 5380 interrupt masked), resets the SCC, clears
the 5380 registers and stops the floppy motor. It does not reset the SCSI
bus: the BlueSCSI keeps its WiFi association. It writes the boot-info block
at `0x3F0000` and copies a small trampoline to `0x3F1000`. The trampoline
copies the image down to address 0, over the low memory of the ROM and over
ZBoot itself, loads the stack pointer and the program counter from vectors
0 and 1, and jumps: the convention of a 68000 reset, which is also the
entry convention of the m68k arch.

The boot-info block carries what Zephyr cannot find out later: the ROM
version, the top of RAM, the SCSI ID it booted from, the time, the key map
and the loader version. `mac info` prints it.

### Reboot and the return to Mac OS

`reboot` (`sys_reboot()`) sets the `WarmStart` signature and jumps to the
reset entry of the ROM, so the ROM skips its RAM test and runs ZBoot again
([Design](design.md#reboot-and-fatal-errors)). `macos` sets the one-shot
flag at `0x3F0FF0` first; because the warm start keeps RAM intact, ZBoot
finds it ([Design](design.md#back-to-mac-os-with-a-one-shot-flag)).

Why the boot disk was chosen over the alternatives is in
[Design](design.md#boot-from-a-dedicated-scsi-disk).

## Tests

`tests/boot/test_boot.sh` boots images in Snow
([Testing](testing.md#end-to-end-tests-in-snow)). It covers ZBoot on ID 0
and on ID 1, ZBoot next to another bootable disk, a key at the prompt that
boots the other disk, the samples `hello_world` and `philosophers`, the
fatal error dump and `sys_reboot()`. It reads the shadow buffer of the text
console and the frame buffer from emulator memory and compares them pixel
by pixel.

![Boot text with ZBoot v2 from SCSI ID 1, Fault demo: word read from odd address 0x1001, ZEPHYR FATAL ERROR 0: CPU exception on CPU 0 and Halting system](screenshots/m1-fatal-error.png)
/// caption
The fatal error dump of the `fault` scenario on the screen
///

The test writes one screenshot per scenario to `docs/screenshots/`:
`m1-hello-id0.png`, `m1-hello-id1.png`, `m1-hello-with-nugget.png`,
`m1-key-skips-zephyr.png`, `m1-hello_world.png`, `m1-philosophers.png`.

The test stops the emulated Mac at an arbitrary instruction to read the
screen. A program that keeps printing can be caught with text whose pixels
are still queued, so the test samples the screen up to eight times, 250 ms
apart, and takes the first sample in which the expected text is present
and the pixels match it. A screen that is really wrong fails every sample.

## Limits

* Only the SE FDHD ROM has run ZBoot in Snow. The Classic ROM runs it on
  the real Mac; its ROM version word and low-memory values are not
  recorded.
* A key at the prompt, `macos` and `reboot` are not verified on the real
  Mac ([hardware checklist](hardware.md#hardware-checklist)).
* Snow's ADB keyboard drops keys pressed before the ROM has set up ADB
  (about 1 s). Whether a real keyboard reports a key held since power-on
  is not verified, which is why ZBoot polls for 2 s.
* The image check is a 32-bit word sum, not a CRC.
* An image larger than about 1 MB cannot be loaded.
* `philosophers` sometimes shows garbled lines: the sample positions the
  cursor and prints in separate `printk()` calls, and its threads preempt
  each other in between. The same happens on a serial terminal. The next
  update of a line puts it right, which is why the boot test samples the
  screen more than once.

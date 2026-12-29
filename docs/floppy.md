---
title: "Floppy disks"
description: "The SWIM floppy driver for the Mac SE FDHD and Classic: 400K/800K GCR and 720K/1440K MFM disks, HFS and FAT, and the floppy shell command."
---

# Floppy disks: the SWIM driver and the floppy command

The internal SuperDrive of the Macintosh SE FDHD and the Classic is driven
by the [SWIM](glossary.md#swim-and-iwm) chip. It has two register sets: the
IWM set for 400K and 800K GCR disks and the ISM set for 720K and 1440K MFM
disks. The driver supports both. The `floppy` command of the Zephyr shell
reads and writes blocks and lists and prints files on HFS disks (read-only)
and FAT disks.

**Status:** <span class="status-emu">emulator</span> the driver and the
`floppy` command are tested in [Snow](glossary.md#snow); nothing has run on
the real Mac.

## Use

You need:

* A Mac with an internal floppy drive. The Classic and the SE FDHD have a
  SuperDrive, which reads and writes 400K and 800K Mac disks
  (double-density media) and 1.44 MB disks (high-density media, the ones
  with the second hole). A plain SE has an 800K drive: 400K and 800K disks
  only.
* A disk with a file system that the shell understands: HFS (Mac disks,
  read-only) or FAT (PC disks).

Steps:

1. Insert a disk. Within a second or two (the drive spins up and the
   driver looks at track 0) the screen shows a line like this:

    ```text
    floppy: disk in drive 0: GCR 800K, HFS "My Disk"
    ```

2. If nothing appears, look at what the driver sees: the drive type,
   `disk in` or `no disk`, `(HD)` for high-density media, `(locked)` for a
   write-protected disk, and the format.

    ```console
    mac:~$ floppy status
    ```

3. List the files of the disk or of a folder. `ls` and `cat` mount the
   disk by themselves; paths use `/` for both HFS and FAT.

    ```console
    mac:~$ floppy ls
    mac:~$ floppy ls DOCS
    ```

4. Print a file:

    ```console
    mac:~$ floppy cat <file>
    ```

    `<file>` is the path of the file, for example `DOCS/README.TXT`.

5. Eject the disk. The Mac has no eject button: the drive ejects under
   software control.

    ```console
    mac:~$ floppy eject
    ```

You should see the folder listing, the text of the file followed by its
size as `(52 bytes)`, and after the eject the line
`floppy: disk ejected from drive 0`. A mounted file system is unmounted
first. The motor turns off by itself 3 s after the last access.

!!! warning "`floppy fill` destroys data"

    `floppy fill` overwrites blocks. It is a test command: do not use it on
    a disk you want to keep. Writes are refused on a locked disk
    ("write-protected").

!!! tip "A stuck disk"

    A stuck disk comes out with a straightened paper clip in the small hole
    next to the slot.

All arguments: [floppy](shell-commands.md#floppy).

### If reads fail

Every track is tried three times before a read fails. `floppy status`
counts `retries`, `crc` (sectors with a bad checksum), `seek` (sectors from
another track than expected: the head is recalibrated) and `errors`. A few
retries are normal for old disks. If a disk keeps failing:

1. Clean the drive head and try another disk: 30-year-old disks and drives
   are the usual cause.
2. Read the whole disk with `floppy sum 0 1600` (800K) or
   `floppy sum 0 2880` (1.44 MB). The command stops at the first unreadable
   block and shows how far it gets.
3. Check the media type. A 1.44 MB disk formatted as 800K on a Mac
   (high-density media with GCR) is reported as 1440K, because the driver,
   like the Mac ROM, takes high-density media as MFM. Use double-density
   media for 400K and 800K disks.
4. If every disk gives "drive not ready" or "I/O error", check the drive
   cable and listen for the drive spinning when a read starts.

### Copy files from a PC to a 1.44 MB disk

Use a high-density disk and a USB floppy drive. USB drives read and write
1.44 MB MFM disks; they cannot read 400K and 800K Mac disks.

=== "Windows"

    Format the disk as FAT (File Explorer, right-click the drive, Format,
    file system FAT, not FAT32 or exFAT), then copy the files.

=== "Linux"

    Find the device name of the drive first, then format the disk:

    ```shell
    lsblk
    sudo mkfs.fat -F 12 /dev/<disk>
    ```

    Mount it and copy the files, or copy without mounting:

    ```shell
    mformat -i /dev/<disk> -f 1440 ::
    mcopy -i /dev/<disk> <file> ::
    ```

    `<disk>` is the device name from `lsblk` and `<file>` the file to copy.

=== "macOS"

    In Disk Utility, erase the disk as "MS-DOS (FAT)", then copy the files.

=== "Disk image"

    Make an image instead of a disk:

    ```shell
    mkfs.fat -C -F 12 disk.img 1440
    mcopy -i disk.img <file> ::
    ```

    Write it to a disk with `dd if=disk.img of=/dev/<disk> bs=512`, or use
    it in Snow.

!!! tip "Keep names short"

    FatFs is built without long file names, so files show with their 8.3
    names (`README.TXT`). Text files print as they are; CR line ends
    (classic Mac) are shown as new lines.

## Configuration

The options are in
[drivers/disk/Kconfig](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/drivers/disk/Kconfig)
and
[lib/floppy/Kconfig](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/lib/floppy/Kconfig).
`mac_classic.conf` and `mac_se.conf` set `CONFIG_SWIM_FLOPPY=y`; the other
options keep their defaults. Overview of all features:
[Configuration](configuration.md#features).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_SWIM_FLOPPY` | y with an enabled `apple,mac-swim` node | the driver; registers the disk `FLOPPY` when `CONFIG_DISK_ACCESS` is on |
| `CONFIG_SWIM_FLOPPY_WRITE` | y | write support; without it the disk is read-only |
| `CONFIG_SWIM_FLOPPY_ANNOUNCE` | y | print a line on the shell when a disk goes in or comes out |
| `CONFIG_SWIM_FLOPPY_SHELL` | y | the `floppy` shell command; selects `CONFIG_MAC_HFS` |
| `CONFIG_SWIM_FLOPPY_FATFS` | y when the `fatfs` module is in the build | mount FAT disks in the `floppy` command with ELM FatFs |
| `CONFIG_SWIM_FLOPPY_THREAD_PRIORITY` | 10 | priority of the floppy thread (insert detection, motor off) |
| `CONFIG_SWIM_FLOPPY_THREAD_STACK_SIZE` | 2048 | stack size of the floppy thread in bytes |
| `CONFIG_SWIM_FLOPPY_INIT_PRIORITY` | 80 | init priority of the driver |
| `CONFIG_SWIM_FLOPPY_LOG_LEVEL` | Zephyr's default log level | log level of the driver |
| `CONFIG_MAC_FLOPPY_CODEC` | n | disk geometry, GCR 6&2 coding and MFM CRC; selected by `CONFIG_SWIM_FLOPPY` |
| `CONFIG_MAC_HFS` | n | read-only HFS reader |

The `&swim` devicetree node (compatible `apple,mac-swim`, enabled in both
board devicetrees) has these properties:

| Property | Default | Meaning |
|---|---|---|
| `disk-name` | `"FLOPPY"` | name of the disk_access disk; the FAT mount point is `/FLOPPY:` |
| `motor-off-ms` | 3000 | turn the motor off after this long without disk access |
| `poll-ms` | 1000 | how often the driver looks for a disk going in or out; 0 for never |

## Disk formats and drives

The driver supports these disk formats:

| Format | Detect | Read | Write | Tested in Snow |
|---|---|---|---|---|
| 400K GCR | yes | yes | yes | read (whole disk), write and read back (in a track, across a track and zone boundary) |
| 800K GCR | yes | yes | yes | read (whole disk), write and read back |
| 1440K MFM | yes | yes | yes | read (whole disk), write and read back |
| 720K MFM | yes | yes | yes | no: Snow has no 720K image type. Unit tests decode synthetic 720K tracks |

It supports these drives:

| Drive | Tested in Snow |
|---|---|
| SuperDrive as drive 0 (SE FDHD, Classic) | yes |
| second internal drive (drive 1, SE FDHD) | yes: insert message, read, write, eject |
| no drive 1 (Classic) | yes: `floppy status` shows `drive 1: none`, `floppy drive 1` says "no drive" at once |
| 800K drives on a plain IWM (Mac SE, not FDHD) | yes: 800K and 400K read and write |
| external drive | not used by the driver (a disk in it is ignored) |
| 400K (single-sided) drive | no: the compact Macs with an IWM or SWIM that Zephyr runs on do not have one |

The shell understands two file systems. HFS goes through the built-in
read-only reader. FAT goes through Zephyr's file system API: the disk is a
disk_access disk named `FLOPPY` and is mounted with ELM FatFs at
`/FLOPPY:`. FAT needs the `fatfs` west module, which is in `west.yml`.

## Screen messages

A work queue thread polls the drives every `poll-ms` (1 s) and writes a
line on the Mac screen when a disk goes in or comes out, also when it comes
out with `floppy eject`. The lines are not printed while a full-screen
program owns the screen.

| Message | Meaning |
|---|---|
| `floppy: disk in drive 0: GCR 800K, HFS "Zephyr Floppy"` | an 800K disk with an HFS volume of that name |
| `floppy: disk in drive 0: MFM 1440K, FAT` | a 1.44 MB disk with a FAT file system |
| `floppy: disk in drive 0: MFM 1440K` | a disk without a file system that the shell knows |
| `floppy: disk ejected from drive 0` | the disk came out |
| `floppy: FAT at /FLOPPY: unmounted (drive 0 changed)` | a mounted FAT disk was taken out or exchanged |
| `floppy: HFS "Zephyr Floppy" unmounted (drive 0 changed)` | a mounted HFS disk was taken out or exchanged |

The commands report errors as `floppy: <text> (<errno>)` with one of these
texts:

| Text | Meaning |
|---|---|
| `no drive` | the selected drive does not exist |
| `no disk` | the drive is empty |
| `unknown disk format` | the format detection did not recognise the disk |
| `write-protected` | a write to a locked disk |
| `bad block number` | the block is outside the disk |
| `drive not ready` | the drive did not become ready in time |
| `not found`, `not a folder`, `is a folder` | the path does not fit the command |
| `I/O error` | any other error, for example a read that failed after three attempts |

## How it works

The code has these parts:

| Part | Content |
|---|---|
| `modules/mac-classic/lib/floppy/floppy_codec.c` | portable code without hardware access: GCR 6&2 address and data field encode and decode, the MFM CRC-CCITT and the disk geometry (zones, sectors per track, block to track, side and sector) |
| `modules/mac-classic/lib/floppy/hfs.c` | a small read-only HFS reader: master directory block, catalog B-tree, extents of the data fork |
| `modules/mac-classic/drivers/disk/disk_swim.c` | the driver; public API in `include/mac/swim.h` |
| `modules/mac-classic/drivers/disk/disk_swim_shell.c` | the `floppy` shell command |
| `tests/lib/floppy` | unit tests of the codec and the HFS reader |
| `tests/common/floppy_images.py` | makes test images: block pattern, HFS, FAT12, DiskCopy 4.2 |
| `tests/e2e/snow_floppy.sh`, `tests/e2e/snow_floppy.py` | end-to-end test in Snow |

!!! note "Provenance"

    The code is written from Inside Macintosh, the Snow emulator's SWIM
    model (MIT) and the mac_rom equates (MIT). No GPL code (Linux `swim.c`,
    nugget-linux) was copied.

The 68000 at 7.83 MHz has about 125 CPU cycles for each disk byte (16 µs),
which is a dozen instructions. That shapes the design:

* **Whole tracks.** A read of a block that is not in the track cache reads
  every sector of that track side as it passes under the head (about one
  revolution) and decodes them afterwards. Sequential reads then come from
  the cache. Writes go one block at a time, straight to the disk, and
  update the cache.
* **Raw compares.** While the disk turns, the loops only poll the data
  register and store raw nibbles or bytes. Address fields are checked
  against precomputed raw values (5 GCR nibbles, or the MFM ID bytes with
  their CRC). Data decode and checksums happen after the burst.
* **Interrupts locked in bursts.** With interrupts on, the VIA handlers
  (ADB shift register and the system timer) take about 80% of the CPU,
  which is too much to keep up with the disk. The driver locks interrupts
  for 100 ms, keeps going while sectors it wants keep coming, and stops at
  230 ms. A whole track side usually fits into one burst.
* **No lost time.** The VIA system timer driver
  (`drivers/timer/mac_via_timer.c`) announces all ticks that passed while
  interrupts were locked, using its T2 cycle counter. The floppy driver
  reads the cycle counter at least every 15 ms or so during a burst, well
  inside T2's 84 ms wrap.
* **Motor off.** The motor is turned off after `motor-off-ms` (3 s) without
  disk access.
* **Format detection.** `floppy_detect()` in the codec follows the rules of
  ChkDiskType in the SE FDHD ROM: high-density media means 1440K MFM.
  Otherwise the driver looks for a GCR address field on track 0, whose
  format byte says 400K or 800K. If there is none and the drive is a
  SuperDrive, it looks for an MFM ID field with 512-byte sectors (720K).
  The ISM setup ($20) and the parameter RAM are the same for 720K and
  1440K, as in the ROM.
* **Drives.** The drives are found once at boot (the INSTALLED sense line).
  A missing drive reads as "none"; selecting it fails at once with
  `-ENODEV`.
* **Disk changes.** A mounted file system is unmounted when its disk is
  ejected or taken out. The shell registers for this with
  `swim_set_change_callback()` and prints a line if it happens without
  `floppy eject`.

Other code can use the disk through `include/mac/swim.h`, with
`disk_access_*("FLOPPY")` or with `fs_mount()` directly. While the `floppy`
command has a FAT disk mounted, it is a normal Zephyr file system at
`/FLOPPY:` for other Zephyr code. The zephyr-mac app does not enable
Zephyr's own `fs` shell.

### Size and speed

Measured in Snow, in emulated time:

| Operation | Speed |
|---|---|
| 800K, whole disk read | 8.7 to 8.8 KB/s (1600 blocks in about 91 s) |
| 800K DiskCopy 4.2 image, whole disk read | 9.2 KB/s |
| 400K, whole disk read | 8.7 KB/s |
| 1440K, whole disk read | 11.0 KB/s (2880 blocks in about 131 s) |
| 800K write | 0.9 to 2.4 KB/s (up to one revolution per sector) |
| 1440K write | 2.2 to 7.5 KB/s |

On GCR disks the time goes into the data decode (about 26 ms per sector on
the 68000), not into the disk. `floppy sum` reports the read time only, not
the CRC-32 time.

The size of the zephyr-mac app for `mac_classic`, in bytes:

| Build | text | data | bss |
|---|---|---|---|
| without the floppy driver | 341736 | 2360 | 406618 |
| with it | 383448 | 2464 | 430810 |
| difference | +41712 | +104 | +24192 |

That is 66 KB more RAM in total, because everything runs from RAM. The
parts are:

| Part | text | bss |
|---|---|---|
| driver | 13.6 KB | 22.1 KB (the 9 KB track cache and 8 KB of raw GCR nibbles) |
| shell command | 5.5 KB | 1.7 KB |
| codec | 4.4 KB | |
| HFS reader | 2.0 KB | |
| FatFs | 12.3 KB | |
| Zephyr file system and disk_access | 5.8 KB | |
| thread stack | | 2 KB |

`CONFIG_SWIM_FLOPPY_FATFS=n` drops FatFs and the file system layer.

## Tests

The environment is described in [Development](development.md), all tests
in [Testing](testing.md).

```shell
# unit tests of the codec and the HFS reader
west twister -T tests/lib/floppy -p native_sim -p native_sim/native/64 -p qemu_m68k/qemu_virt_m68k_m68000
# end-to-end test in Snow on three emulated machines
tests/e2e/snow_floppy.sh
# only parts of it, reading parts of the disks
tests/e2e/snow_floppy.sh --quick --only p800,fat1440
# the mac_classic image instead of the mac_se emulator image
FLOPPY_BOARD=mac_classic tests/e2e/snow_floppy.sh
```

`tests/lib/floppy` runs under [twister](glossary.md#twister) on
[native_sim](glossary.md#native-simulator), `native_sim/native/64` and the QEMU
68000 board. It covers the geometry, the GCR coding, the MFM CRC, the
decoding of whole 720K MFM tracks (encoded bit by bit and read from any
rotational position) and the HFS reader.

`tests/e2e/snow_floppy.sh` builds the app, boots it from SCSI in Snow and
inserts generated floppy images. It uses the control commands
`floppy SLOT FILE` and `eject [SLOT]` and the option `--drive SLOT=TYPE` of
`emu/snow-headless` (slot 1 is drive 0, slot 3 is drive 1, slot 2 is the
external drive). It runs on three emulated machines:

| Machine | What the test checks |
|---|---|
| SE FDHD (SWIM, SuperDrives) | `floppy status` without a disk; an 800K pattern disk: insert message, hex dump, CRC-32 of the whole disk, `kernel uptime` against emulated time over that read, writes read back, motor off, eject |
| SE FDHD, file systems | an 800K HFS volume: volume name, `ls`, `cat`, a subfolder, removal while mounted; a DiskCopy 4.2 image; a 1440K FAT12 disk: mount at `/FLOPPY:`, `ls`, `cat`, eject while mounted, insert again |
| SE FDHD, other disks and drives | a 400K disk: CRC-32, writes across a track and speed zone boundary; a 1440K pattern disk: CRC-32, writes; an 800K disk in drive 1; a disk in the external drive is not reported |
| Classic (no drive 1) | `floppy status` shows `drive 1: none`, `floppy drive 1` says "no drive" at once; CRC-32 and writes on drive 0 |
| SE (plain IWM, 800K drives) | `floppy status` shows the IWM and an 800K drive; CRC-32 and writes on 800K and 400K disks |

## Limits

* Nothing has run on the real Mac. Snow models the register behaviour of
  the SWIM, not the analogue timing of the drive. Real disks may need
  retries or different write timing (gap lengths, write splice) that Snow
  does not catch.
* 720K MFM disks have not run in Snow, which has no 720K image type. The
  format rules, the geometry and the decoding of whole 720K tracks are
  unit-tested in `tests/lib/floppy/src/test_mfm_tracks.c`; the ISM read and
  write path is the one that 1440K uses.
* Drive 1 and the "no drive 1" case are tested only in Snow. On a real
  Classic the PA4-high drive select of an absent drive should read as not
  installed, as in Snow, but this is not checked.
* The external drive port is not used; a disk in an external drive is
  ignored.
* A 400K (single-sided) drive is handled (one side only) but cannot be
  emulated in the test setup.
* HFS is read-only: the shell lists folders and prints data forks, it does
  not write files.
* FatFs is built without long file names: files show with their 8.3
  names.
* High-density media formatted as 800K GCR is reported as 1440K, because
  high-density media is always taken as MFM.
* The `floppy` command has no command to format a disk or to write a file;
  it writes only with `floppy fill`.

---
title: "OTA updates"
description: "Over-the-air updates of the Zephyr image with MCUmgr (SMP over UDP): upload, test boot, revert and confirm, the boot control block and the image slots."
---

# OTA updates: new images over the network with MCUmgr

The zephyr-mac app on the compact Macs (`mac_classic`, `mac_se`) runs an
[MCUmgr](glossary.md#mcumgr-and-smp) SMP server on UDP port 1337 with the
OS group (echo, reset, taskstat, MCUmgr parameters) and the image group. A
PC on the same network uploads a new Zephyr image and boots into it with
the usual MCUmgr tools. There is no MCUboot and no flash: the boot disk on
the [BlueSCSI](glossary.md#bluescsi) is the "flash".

**Status:** <span class="status-hw">real Mac</span> an update works on the
real Macintosh Classic over the BlueSCSI WiFi: the first one (345 KB) took
18 minutes at about 317 bytes/s with 5 resent chunks, using
`tools/ota_upload.py`.

## Use

You need:

* On the PC, `smpmgr` and `tools/ota_upload.py`, both installed with
  `pip install -r tools/requirements.txt` in the Python environment of the
  workspace ([Development](development.md#environment)).
* The Mac reachable from the PC on the network ([Network](network.md)).
* A build of the new image ([Building](development.md#building)).

Steps:

1. Build the new image with a version number. Every build writes
   `build/<dir>/zephyr/zephyr-ota.bin` next to `zephyr-mac.hda`: the same
   image in MCUmgr (MCUboot) format.

    ```shell
    west build -b mac_classic app/zephyr-mac -d build/hw -- -DZBOOT_IMAGE_VERSION=<version>
    ```

    `<version>` has the form `MAJOR.MINOR.REV`, for example `1.0.1`.

2. Set the address of the Mac and check that the SMP server answers. Slot 0
   in the state is the running image.

    ```shell
    MAC=<mac-ip>
    M="smpmgr --ip $MAC --mtu 1024 --timeout 15"
    $M os echo hello
    $M image state-read
    ```

    `<mac-ip>` is the address of the Mac, 10.0.0.14 in the example setup
    ([Network](network.md#addresses)).

3. Upload the image. A box in the top-right corner of the Mac screen shows
   the progress.

    ```shell
    python3 tools/ota_upload.py $MAC build/hw/zephyr/zephyr-ota.bin
    ```

4. Read the state again and mark the new image for a test boot. Slot 1 now
   holds the new image; `<hash>` is its hash from the state.

    ```shell
    $M image state-read
    $M image state-write <hash>
    ```

5. Reset the Mac, then wait about 2 minutes: the running image checks
   slot 1 (SHA-256) and restarts, then [ZBoot](glossary.md#zboot) loads the
   new image.

    ```shell
    $M os reset
    ```

6. Check that the new image runs. The state shows it as active and not
   confirmed.

    ```shell
    $M image state-read
    ```

7. Confirm the image to keep it. On the Mac, `ota confirm` in the Zephyr
   shell does the same.

    ```shell
    $M image state-write --confirm
    ```

You should see the new version in slot 0 as active and confirmed. On the
Mac, `ota status` shows the running area and `swap state none`.

!!! note "Unconfirmed images revert"

    If the new image is not confirmed, the next reset (MCUmgr reset,
    `reboot`, `macos` or a power cycle) boots the previous image again. A
    damaged or interrupted upload is rejected and the running image stays.

To switch without a test boot, write the state with `--confirm` and the
hash in step 4: `$M image state-write --confirm <hash>`. The image is then
permanent after the reset.

!!! tip "Use `tools/ota_upload.py` on the WiFi link"

    `tools/ota_upload.py` resends a chunk whose reply was lost and drops
    late replies. `smpmgr image upload` aborts the whole upload on the first
    lost reply (it gave up at 18 % on the real Mac). On a clean link (Snow,
    LAN) `$M image upload --format any <file>` also works. `--format any`
    is required because the image parser of smpmgr reads only little-endian
    MCUboot headers, and the 68000 images are big-endian.

While an upload runs, the box on the screen shows `OTA 43%` with a progress
bar, also over `opencode` and the games (`CONFIG_ZBOOT_OTA_OVERLAY`,
repainted every 500 ms). Afterwards `OTA DONE` or `OTA STOP` stays for
30 s.

![Zephyr shell with the command 'ota punch 10.0.0.1 5821' and, in the top-right corner of the screen, a black box with the text 'OTA 5%'](screenshots/ota-overlay-upload.png)
/// caption
The OTA progress box in the top-right corner during an upload (from the
Snow test)
///

All arguments: [ota](shell-commands.md#ota).

## Configuration

`app/zephyr-mac/CMakeLists.txt` adds `app/zephyr-mac/ota.conf` to the
builds for `mac_classic` and `mac_se`. That file switches on the flash map
and the MCUboot image manager on the boot disk, `CONFIG_ZBOOT_OTA`, and
MCUmgr over UDP (IPv4, MTU 1024) with the OS and image groups
([Configuration files](configuration.md#configuration-files)). Two build
options control it:

| Build option | Default | Meaning |
|---|---|---|
| `-DZBOOT_IMAGE_VERSION=<version>` | `0.0.0` | MCUboot image version of `zephyr-ota.bin` and of slot 0, `MAJOR.MINOR.REV[+BUILD]` |
| `-DZOM_OTA=OFF` | `ON` | leave `ota.conf` out: a build without OTA |

The Kconfig options are in
[subsys/ota/Kconfig](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/subsys/ota/Kconfig)
and
[drivers/flash/Kconfig](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/drivers/flash/Kconfig).
Overview of all features: [Configuration](configuration.md#features).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_ZBOOT_OTA` | y when its dependencies are on | the bootloader's part for MCUmgr at boot: check, switch, revert |
| `CONFIG_ZBOOT_OTA_INIT_PRIORITY` | 0 | init priority at the `APPLICATION` level |
| `CONFIG_ZBOOT_OTA_SHELL` | y | the `ota` shell command |
| `CONFIG_ZBOOT_OTA_OVERLAY` | y | the progress box in the top-right corner of the screen |
| `CONFIG_ZBOOT_OTA_LOG_LEVEL` | Zephyr's default log level | log level of the module |
| `CONFIG_FLASH_SCSI_DISK` | y with the `zom,scsi-disk-flash` node | flash API on the SCSI boot disk |
| `CONFIG_FLASH_SCSI_DISK_INIT_PRIORITY` | 56 | init priority of the disk flash, after the SCSI host |

`CONFIG_ZBOOT_OTA` depends on `CONFIG_FLASH_SCSI_DISK`,
`CONFIG_MCUBOOT_IMG_MANAGER`, `CONFIG_MAC68K_BOOTINFO` and the
`slot1_partition` node in the devicetree.

## How it works

The disk layout is described in [Boot](boot.md#the-disk-image): the boot
control block (BCB) is block 127, followed by two image areas A and B of
992 KiB each. The devicetree maps them as `slot0_partition` and
`slot1_partition`. The OTA-specific parts are these:

* **Image format.** Each area holds an MCUboot image: a 512-byte big-endian
  header, the raw `zephyr.bin`, then TLVs with the SHA-256. At the end of
  the area is the MCUboot trailer that MCUmgr uses for test and confirm.
* **The disk as flash.** `drivers/flash/flash_scsi_disk.c` presents the
  boot disk as a flash device: READ(10) and WRITE(10), and erase writes
  0xff. The stock Zephyr `img_mgmt` and MCUboot `bootutil` code runs on it
  unchanged, in MCUboot swap mode. The driver can swap the two areas, so
  the running image is always [slot](glossary.md#slot-test-and-confirm) 0
  and the other area is slot 1, just as after an MCUboot swap.
* **ZBoot.** ZBoot 2 reads the BCB (`include/mac/zboot_ota.h`), whose
  primary entry gives the block, length and word sum of the image to load.
  Without a valid BCB, ZBoot uses its own header (area A). With the trial
  flag set, ZBoot marks the boot as tried and loads the primary. If it
  later finds "tried" still set (the new image was never confirmed), it
  swaps primary and fallback, marks the BCB reverted and loads the previous
  image. The BCB write is the only disk write ZBoot does.
* **Upload.** The upload goes into the inactive area, so an interrupted or
  corrupt upload never touches the running image or the BCB. Only a fully
  checked image is ever committed.
* **Reset.** MCUmgr's reset is `sys_reboot()`. It jumps to the ROM's reset
  entry, the ROM starts ZBoot again from the disk, and ZBoot loads whatever
  the BCB says.

`subsys/ota/zboot_ota.c` takes the bootloader's role early in every boot
(`SYS_INIT`), in this order:

* It maps the area ZBoot loaded to slot 0.
* After a revert, it erases the trailer of slot 1 and clears the reverted
  flag in the BCB.
* After a test boot, it sets the MCUboot trailer of slot 0 so that
  `image state-read` shows the MCUboot states.
* If slot 1 is marked for test or permanent, it checks that image: header,
  TLV area, SHA-256 over header and body, reset vectors, and fit in the
  slot with room for the trailer.
* After a successful check it erases the running image's trailer, writes
  the new BCB (one block: the commit point; with the trial flag for "test")
  and reboots.
* A failed check cancels the request: the slot 1 trailer is erased and the
  old image keeps running.

An MCUmgr confirm (image group status hook) or `ota confirm` clears the
trial flag in the BCB.

!!! note "Migration from ZBoot 1"

    A disk written with a loader older than ZBoot 2 has no BCB. Zephyr
    refuses to switch on such a loader, because the old ZBoot would ignore
    the BCB, and prints `ZBoot OTA: loader too old (v<n>), rewrite the disk
    image to enable updates`, where `<n>` is the version of the loader.
    Write the new `zephyr-mac.hda` to the SD card once. From then on,
    updates go over the network.

### Size and speed

OTA costs this much in the `mac_classic` image:

| Item | Without OTA (`-DZOM_OTA=OFF`) | With OTA |
|---|---|---|
| RAM (linker) | 668,828 B | 719,392 B (+50.6 KB) |
| `zephyr.bin` | 282,988 B | 319,402 B (+36.4 KB) |
| ZBoot loader | 3,110 B (ZBoot 1) | 4,048 B (ZBoot 2, including the 512 B BCB buffer) |

The RAM figure includes the MCUmgr work queue and UDP thread stacks, two
1 KiB SMP buffers, a 4 KiB image write buffer, the zcbor, bootutil and
img_mgmt code and the network connection manager pulled in by the UDP
transport.

On the real Mac the WiFi link is the limit: about 317 bytes/s, 18 minutes
for 345 KB.

In [Snow](glossary.md#snow) (emulated 7.83 MHz 68000, emulated time) the
upload of 320 KB takes 183 s (1.7 KiB/s) and the SHA-256 check before the
switch 128 s. SHA-256 runs at about 4 KiB/s on this CPU. These two times
were measured with SCSI reads at about 8 KiB/s; the fast
[PIO](glossary.md#pio-and-pseudo-dma) loop reaches about 13 KB/s
(`scsi bench`).

## Tests

The environment and the Snow setup are described in
[Development](development.md), all tests in [Testing](testing.md).

The NAT of Snow forwards UDP from the guest to the host but not from the
host to the guest. The shell command `ota punch <ip> <port>` on the Mac
sends one datagram from the SMP port, and `tests/e2e/smp_udp_relay.py` uses
that NAT mapping in reverse: smpmgr talks to `127.0.0.2:1337` and the relay
forwards to the Mac.

```shell
tests/e2e/snow_ota.sh --control 5820 --shots build/ota-shots
```

The test needs `smpmgr`, the address 127.0.0.2 and the UDP ports 1337 (on
127.0.0.2) and 5821 free. Without `--shots` it writes the screenshots to
`docs/screenshots/`. It builds image A (1.0.0, banner "build ota-A") and
image B (2.0.0) and checks:

* echo and state-read,
* the upload of B,
* the test boot of B,
* the revert to A on a reset without confirm,
* test, confirm and reset: B stays,
* a corrupt upload: rejected,
* an interrupted upload: B keeps running,
* a power cycle: B boots.

<div class="grid" markdown>

![Output of 'ota status': 'running area B, swap state revert (running image not confirmed)', 'BCB seq 2 flags 3 trial tried', primary block 2113, fallback block 129](screenshots/ota-1-test-boot.png)
/// caption
Test boot of image B: the BCB has the trial and tried flags
///

![Output of 'ota status': 'running area A, swap state none', 'BCB seq 4 flags 0', primary block 129, fallback block 2113](screenshots/ota-2-reverted.png)
/// caption
Reverted to image A after a reset without confirm
///

![Output of 'ota status': 'running area B, swap state none', 'BCB seq 7 flags 0', primary block 2113, fallback block 129](screenshots/ota-3-confirmed.png)
/// caption
Image B confirmed: no flags, B is the primary
///

![Boot screen with the line 'Booting Zephyr OS build ota-B', the ZEPHYR logo with a kite, 'booted by ZBoot v2 from SCSI ID 2' and the shell prompt](screenshots/ota-4-power-cycle.png)
/// caption
Image B after a power cycle
///

</div>

## Limits

!!! warning "No signature check"

    Any image with a valid SHA-256 TLV is accepted. Anyone on the network
    who can reach UDP port 1337 can update the Mac.

* The upload over the BlueSCSI WiFi is slow (about 20 minutes for a full
  image) and loses replies now and then; `tools/ota_upload.py` copes with
  that, `smpmgr image upload` does not.
* An image must fit a 992 KiB slot with room for the 4 KiB trailer. The
  staging limit of ZBoot is about 1 MB anyway
  ([Boot](boot.md#memory-map)).
* The check of the new image after the reset takes about 2 minutes, during
  which the Mac runs the old image.
* A disk written with a loader older than ZBoot 2 cannot switch images.
* The Go `mcumgr` CLI is not evaluated. It should work the same way
  (`mcumgr --conntype udp --connstring=<mac-ip>:1337 image upload ...`).

#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Build a bootable Zephyr SCSI disk image for the compact Macintosh.

The image is a raw disk (BlueSCSI .hda) with:

  block 0         Driver Descriptor Map ('ER'), one type-1 driver entry
  blocks 1..63    Apple Partition Map ('PM'):
                    1 Apple_partition_map
                    2 Apple_Driver   "Macintosh" -> ZBoot loader
                    3 Apple_HFS      placeholder (the SE ROM only calls the
                                     driver if the map has an Apple_HFS entry)
                    4 Zephyr_Image   raw zephyr.bin
  64..            ZBoot loader (loader/zboot.S), <= 32 blocks
  96..127         placeholder "HFS" partition (zeros); block 127 = boot
                  control block (include/mac/zboot_ota.h)
  128..2111       image slot A: MCUboot-format image (512-byte big-endian
                  header, zephyr.bin, TLVs with SHA-256), rest 0xff
  2112..4095      image slot B for MCUmgr uploads (0xff = erased)

The loader header and the boot control block both point at the raw image
in slot A (block 129). --ota-out writes the same MCUboot image alone: the
file to upload with mcumgr/smpmgr (docs/ota.md).

The ROM (mac_rom se/os/scsi_boot.s) loads the DDM driver, checks that the
Apple_Driver entry's start/size match the DDM entry and that the driver
checksum over pmBootSize bytes equals pmBootCksum, then calls it with
D5 = SCSI ID.

Usage (python3 -I, standard library only):
  mkdisk.py --loader zboot.bin --image zephyr-image.bin --out zephyr-mac.hda
           [--elf zephyr.elf] [--key-boots-zephyr] [--delay S] [--size-mb N]
           [--load 0x100000] [--version 1.2.3+4] [--ota-out zephyr-ota.bin]
"""
import argparse
import hashlib
import struct
import sys

BLK = 512
DRIVER_START = 64
DRIVER_MAX_BLOCKS = 32
HFS_START = 96
HFS_BLOCKS = 32
IMAGE_START = 128
MAP_BLOCKS = 63
BCB_LBA = 127
SLOT_BLOCKS = 1984          # 992 KiB; must match the dts slot partitions
SLOT1_START = IMAGE_START + SLOT_BLOCKS
ERASE_SIZE = 4096           # trailer area kept free at the end of a slot

MCUBOOT_HDR_SIZE = 512
MCUBOOT_MAGIC = 0x96F3B83D
TLV_INFO_MAGIC = 0x6907
TLV_SHA256 = 0x10
BCB_MAGIC = 0x5A424331      # 'ZBC1'

HDR_MAGIC_OFF = 0x04
HDR_FLAGS_OFF = 0x0E
HDR_BLOCK_OFF = 0x10
HDR_LEN_OFF = 0x14
HDR_SUM_OFF = 0x18
HDR_LOAD_OFF = 0x1C
HDR_BOOTINFO_OFF = 0x24
HDR_DELAY_OFF = 0x28

# Zephyr RAM ends here (docs/design.md "Zephyr RAM ends at 0x3F0000")
RESERVED_START = 0x3F0000


def driver_checksum(data: bytes) -> int:
    """Apple driver checksum as computed by the SE ROM
    (mac_rom se/os/scsi_boot.s BOOT_SCSI_DRVR_REFNUM): for each byte,
    sum = rol16(sum + byte, 1); a result of 0 is returned as 0xFFFF."""
    s = 0
    for b in data:
        s = (s + b) & 0xFFFF
        s = ((s << 1) | (s >> 15)) & 0xFFFF
    return s if s != 0 else 0xFFFF


def word_sum(data: bytes) -> int:
    if len(data) % 4:
        data += bytes(4 - len(data) % 4)
    return sum(struct.unpack(f">{len(data) // 4}I", data)) & 0xFFFFFFFF


def parse_version(v):
    main, _, build = v.partition("+")
    parts = [int(x) for x in main.split(".")] + [0, 0, 0]
    return parts[0], parts[1], parts[2], int(build or 0)


def mcuboot_image(payload: bytes, version: str) -> bytes:
    """MCUboot image, big-endian like the 68000 reads it: header padded
    to 512 bytes, payload, TLV area with the SHA-256 of header+payload."""
    major, minor, rev, build = parse_version(version)
    hdr = struct.pack(">IIHHIIBBHII", MCUBOOT_MAGIC, 0, MCUBOOT_HDR_SIZE, 0,
                      len(payload), 0, major, minor, rev, build, 0)
    hdr += b"\xff" * (MCUBOOT_HDR_SIZE - len(hdr))
    digest = hashlib.sha256(hdr + payload).digest()
    tlvs = struct.pack(">HH", TLV_SHA256, len(digest)) + digest
    return hdr + payload + struct.pack(">HH", TLV_INFO_MAGIC, 4 + len(tlvs)) + tlvs


def bcb_block(block, length, wsum) -> bytes:
    b = bytearray(BLK)
    struct.pack_into(">IHHIII", b, 0, BCB_MAGIC, 1, 0, block, length, wsum)
    struct.pack_into(">I", b, 0x1FC, word_sum(bytes(b[:0x1FC])))
    return bytes(b)


def pm_entry(map_count, start, count, name, ptype, status,
             boot_size=0, boot_cksum=0, data_count=None):
    e = bytearray(BLK)
    struct.pack_into(">2sHIII", e, 0, b"PM", 0, map_count, start, count)
    e[16:16 + len(name)] = name.encode("ascii")
    e[48:48 + len(ptype)] = ptype.encode("ascii")
    struct.pack_into(">III", e, 80, 0, count if data_count is None else data_count, status)
    struct.pack_into(">IIIIIII", e, 92, 0, boot_size, 0, 0, 0, 0, boot_cksum)
    e[120:120 + 5] = b"68000"
    return bytes(e)


def check_elf(path, image_len):
    """Sanity check: the ELF's loadable segments start at physical 0 and
    the entry point is inside the binary."""
    with open(path, "rb") as f:
        elf = f.read()
    if elf[:4] != b"\x7fELF" or elf[4] != 1 or elf[5] != 2:
        sys.exit(f"{path}: not a 32-bit big-endian ELF")
    (e_entry, e_phoff) = struct.unpack_from(">II", elf, 24)
    (e_phentsize, e_phnum) = struct.unpack_from(">HH", elf, 42)
    lows = []
    for i in range(e_phnum):
        p_type, _off, _vaddr, p_paddr, p_filesz = struct.unpack_from(
            ">IIIII", elf, e_phoff + i * e_phentsize)
        if p_type == 1 and p_filesz:
            lows.append(p_paddr)
    if not lows or min(lows) != 0:
        sys.exit(f"{path}: image must be linked at address 0 (lowest LMA {min(lows):#x})")
    if e_entry >= image_len:
        sys.exit(f"{path}: entry {e_entry:#x} outside the image")
    return e_entry


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--loader", required=True, help="zboot.bin")
    ap.add_argument("--image", required=True, help="zephyr image (objcopy -O binary)")
    ap.add_argument("--elf", help="zephyr.elf, for sanity checks")
    ap.add_argument("--out", required=True)
    ap.add_argument("--key-boots-zephyr", action="store_true",
                    help="invert the selection: Mac OS boots by default, "
                         "holding a key at power-on boots Zephyr")
    ap.add_argument("--delay", type=float, default=2.0,
                    help="seconds ZBoot waits for a key before booting (default 2)")
    ap.add_argument("--size-mb", type=float, default=2.0,
                    help="minimum disk size in MiB (default 2)")
    ap.add_argument("--load", type=lambda s: int(s, 0), default=0x100000,
                    help="staging address used by the loader (default 0x100000)")
    ap.add_argument("--version", default="0.0.0",
                    help="MCUboot image version, MAJOR.MINOR.REV[+BUILD] (default 0.0.0)")
    ap.add_argument("--ota-out", help="also write the MCUboot image for MCUmgr upload")
    a = ap.parse_args()

    with open(a.loader, "rb") as f:
        loader = bytearray(f.read())
    with open(a.image, "rb") as f:
        image = f.read()

    if loader[HDR_MAGIC_OFF:HDR_MAGIC_OFF + 6] != b"ZBOOT1":
        sys.exit("loader: ZBOOT1 magic not found")
    if len(loader) > DRIVER_MAX_BLOCKS * BLK:
        sys.exit(f"loader too big: {len(loader)} bytes")
    if not image:
        sys.exit("empty image")
    if len(image) + a.load > RESERVED_START:
        sys.exit("image does not fit below 0x3F0000 at the staging address")
    ssp, pc = struct.unpack_from(">II", image, 0)
    if pc >= len(image) or ssp == 0 or ssp > RESERVED_START:
        sys.exit(f"image does not start with a 68000 vector table (SSP {ssp:#x}, PC {pc:#x})")
    if a.elf:
        entry = check_elf(a.elf, len(image))
        if entry != pc:
            print(f"note: ELF entry {entry:#x} != reset vector {pc:#x}", file=sys.stderr)

    img_padded = image + bytes((-len(image)) % 4)
    img_sum = word_sum(img_padded)
    ota = mcuboot_image(img_padded, a.version)
    if len(ota) + ERASE_SIZE > SLOT_BLOCKS * BLK:
        sys.exit(f"image too big for a {SLOT_BLOCKS * BLK // 1024} KiB slot")
    img_blocks = (len(ota) + BLK - 1) // BLK
    raw_block = IMAGE_START + MCUBOOT_HDR_SIZE // BLK

    flags = 1 if a.key_boots_zephyr else 0
    struct.pack_into(">H", loader, HDR_FLAGS_OFF, flags)
    struct.pack_into(">III", loader, HDR_BLOCK_OFF, raw_block, len(img_padded), img_sum)
    struct.pack_into(">I", loader, HDR_LOAD_OFF, a.load)
    struct.pack_into(">H", loader, HDR_DELAY_OFF, max(0, min(0xFFFF, round(a.delay * 60))))
    loader = bytes(loader)

    drv_blocks = (len(loader) + BLK - 1) // BLK
    drv_cksum = driver_checksum(loader)

    total = SLOT1_START + SLOT_BLOCKS
    min_blocks = int(a.size_mb * 1024 * 1024) // BLK
    total = max(total, min_blocks)
    total = (total + 127) // 128 * 128  # 64 KiB multiple

    disk = bytearray(total * BLK)

    # Block 0: Driver Descriptor Map
    struct.pack_into(">2sHIHHIH", disk, 0, b"ER", BLK, total, 1, 1, 0, 1)
    struct.pack_into(">IHH", disk, 18, DRIVER_START, drv_blocks, 1)

    parts = [
        pm_entry(4, 1, MAP_BLOCKS, "Apple", "Apple_partition_map", 0x37),
        pm_entry(4, DRIVER_START, drv_blocks, "Macintosh", "Apple_Driver", 0x7F,
                 boot_size=len(loader), boot_cksum=drv_cksum),
        pm_entry(4, HFS_START, HFS_BLOCKS, "ZBoot placeholder", "Apple_HFS", 0x37),
        pm_entry(4, IMAGE_START, total - IMAGE_START, "Zephyr", "Zephyr_Image", 0x37,
                 data_count=img_blocks),
    ]
    for i, p in enumerate(parts):
        disk[(1 + i) * BLK:(2 + i) * BLK] = p

    disk[DRIVER_START * BLK:DRIVER_START * BLK + len(loader)] = loader
    slots = slice(IMAGE_START * BLK, (SLOT1_START + SLOT_BLOCKS) * BLK)
    disk[slots] = b"\xff" * (slots.stop - slots.start)
    disk[IMAGE_START * BLK:IMAGE_START * BLK + len(ota)] = ota
    disk[BCB_LBA * BLK:(BCB_LBA + 1) * BLK] = bcb_block(raw_block, len(img_padded), img_sum)

    with open(a.out, "wb") as f:
        f.write(disk)
    if a.ota_out:
        with open(a.ota_out, "wb") as f:
            f.write(ota)

    mode = "key held boots Zephyr" if flags else "Zephyr by default, key held boots Mac OS"
    print(f"mkdisk: {a.out}: {total} blocks ({total * BLK // 1024} KiB); "
          f"loader {len(loader)} B (cksum {drv_cksum:#06x}); image {len(image)} B "
          f"(sum {img_sum:#010x}) at block {raw_block}, MCUboot v{a.version} "
          f"sha256 {hashlib.sha256(ota[:MCUBOOT_HDR_SIZE + len(img_padded)]).hexdigest()[:16]}; {mode}")


if __name__ == "__main__":
    main()

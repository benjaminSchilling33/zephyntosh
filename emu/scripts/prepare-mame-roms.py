#!/usr/bin/env python3
"""Convert our single-file Mac ROM dumps (emu/roms/) into MAME's rompath layout (emu/mame/roms/).

  python3 -I scripts/prepare-mame-roms.py [SRC_DIR] [DST_DIR]

MAME 0.276 (src/mame/apple/mac128.cpp) expects:
  macsefd/be06e171.rom   whole 256 KB SE FDHD ROM            CRC f530cb10
  macse/macse.rom        whole 256 KB SE ROM                 CRC 0f7ff80c
  macplus/342-0341-c.u6d even bytes of the 128 KB Plus v3 ROM CRC f69697e6
  macplus/342-0342-b.u8d odd bytes                           CRC 49f25913
NOT available (MAME refuses macse/macsefd without the first; macplus needs -kbd "" without the second):
  342s0440-b.bin  (ADB modem MCU, 1 KB, CRC cffb33eb) -> macse/ and macsefd/
  341-0332-a.bin  (M0110A keyboard MCU)               -> macplus/
"""
import os
import sys
import zlib

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "roms")
dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(here, "mame", "roms")

def put(name, data, crc):
    path = os.path.join(dst, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    got = zlib.crc32(data) & 0xFFFFFFFF
    print(f"{name:28s} {len(data):7d} bytes crc {got:08x} {'OK' if got == crc else 'MISMATCH (expected %08x)' % crc}")

def read(name):
    p = os.path.join(src, name)
    return open(p, "rb").read() if os.path.isfile(p) else None

d = read("rom-mac_se_fdhd.bin")
if d: put("macsefd/be06e171.rom", d, 0xF530CB10)
d = read("rom-mac_se.bin")
if d: put("macse/macse.rom", d, 0x0F7FF80C)
d = read("rom-mac_plus_v3.bin")
if d:
    put("macplus/342-0341-c.u6d", d[0::2], 0xF69697E6)
    put("macplus/342-0342-b.u8d", d[1::2], 0x49F25913)
for extra, dirs in (("342s0440-b.bin", ("macse", "macsefd")), ("341-0332-a.bin", ("macplus",))):
    d = read(extra)
    if d:
        for x in dirs:
            put(f"{x}/{extra}", d, zlib.crc32(d) & 0xFFFFFFFF)

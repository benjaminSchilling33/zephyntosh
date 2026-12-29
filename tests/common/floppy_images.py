#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Test floppy images for the SWIM driver and the HFS reader.

Pure Python, no mtools/mkfs/hfsutils needed. Images:

  pattern   raw image whose every 512-byte block is block_pattern(n): the
            text "BLK nnnnn" and bytes derived from the block number, so a
            read of the wrong block, or a corrupted byte, shows.
  hfs       HFS (Mac OS Standard) volume: MDB, volume bitmap, empty
            extents B-tree, catalog B-tree with one leaf node (the root
            folder, files and one subfolder), files stored contiguously.
  fat       FAT12 volume for a 1440K disk (BPB as MS-DOS formats it), 8.3
            names, a subdirectory, files stored contiguously.
  dc42      a DiskCopy 4.2 wrapper around a raw 400K/800K/1440K image.

Command line (writes the image, prints its CRC32 and size):

  floppy_images.py pattern 800K out.img
  floppy_images.py hfs 800K out.img [--name VOL]   (the TEST_FILES layout)
  floppy_images.py fat out.img                      (the TEST_FILES layout)
  floppy_images.py dc42 in.img out.dc42 [--name NAME]
  floppy_images.py inc in.img out.inc               (C array initialiser)
"""
import argparse
import struct
import sys
import zlib

SIZES = {"400K": 409600, "800K": 819200, "720K": 737280, "1440K": 1474560}

# The files every test volume carries: path -> contents. HFS keeps the
# Mac type/creator from TEST_TYPES.
TEST_FILES = {
    "README.TXT": b"Zephyr on the Macintosh Classic: floppy test disk.\r\n",
    "HELLO.TXT": b"Hello from the floppy!\n" * 3,
    "DATA.BIN": bytes((i * 7 + 3) & 0xFF for i in range(5000)),
    "DOCS/NOTE.TXT": b"A file in a subfolder.\n",
}
TEST_TYPES = {"README.TXT": (b"TEXT", b"ttxt"), "HELLO.TXT": (b"TEXT", b"ttxt"),
              "DATA.BIN": (b"BINA", b"ZEPH"), "DOCS/NOTE.TXT": (b"TEXT", b"ttxt")}
MAC_EPOCH_2026 = 3849984000  # 2026-01-01 in seconds since 1904-01-01


def parse_size(s):
    """'800K' etc. from SIZES, or any '<n>K'."""
    if s in SIZES:
        return SIZES[s]
    return int(s.rstrip("Kk")) * 1024


def block_pattern(n):
    head = f"BLK {n:05d} ".encode()
    body = bytes(((n * 31 + i * 13) ^ (n >> 3)) & 0xFF for i in range(512 - len(head)))
    return head + body


def pattern_image(size):
    return b"".join(block_pattern(n) for n in range(size // 512))


# ---------------------------------------------------------------- HFS

def _pstr(s, n):
    b = s.encode("mac_roman")
    return bytes([len(b)]) + b + bytes(n - 1 - len(b))


def _cat_key(parent, name):
    nb = name.encode("mac_roman")
    key = struct.pack(">BI", 0, parent) + bytes([len(nb)]) + nb
    key = bytes([len(key)]) + key
    if len(key) % 2:
        key += b"\0"
    return key


def _dir_rec(cnid, valence):
    return struct.pack(">BBHHI", 1, 0, 0, valence, cnid) + struct.pack(
        ">III", MAC_EPOCH_2026, MAC_EPOCH_2026, 0) + bytes(16 + 16 + 16)


def _file_rec(cnid, size, start, nblocks, alloc, ftype, creator):
    rec = struct.pack(">BBBB", 2, 0, 0, 0) + ftype + creator + bytes(8)
    rec += struct.pack(">IHII", cnid, 0, size, nblocks * alloc)
    rec += struct.pack(">HII", 0, 0, 0)
    rec += struct.pack(">III", MAC_EPOCH_2026, MAC_EPOCH_2026, 0) + bytes(16)
    rec += struct.pack(">H", 0)
    rec += struct.pack(">HHHHHH", start if nblocks else 0, nblocks, 0, 0, 0, 0)
    rec += bytes(12) + bytes(4)
    assert len(rec) == 102
    return rec


def _thread_rec(kind, parent, name):
    return struct.pack(">B", kind) + bytes(9) + struct.pack(">I", parent) + _pstr(name, 32)


def _node(flink, kind, height, records, size=512):
    out = bytearray(size)
    struct.pack_into(">IIbBH", out, 0, flink, 0, kind, height, len(records))
    off = 14
    offsets = []
    for r in records:
        offsets.append(off)
        out[off:off + len(r)] = r
        off += len(r)
    offsets.append(off)
    if off + 2 * len(offsets) > size:
        raise ValueError("catalog does not fit in one leaf node")
    for i, o in enumerate(offsets):
        struct.pack_into(">H", out, size - 2 * (i + 1), o)
    return bytes(out)


def _header_node(root, depth, nrecs, first, last, nnodes, free, keylen):
    hdr = struct.pack(">HIIIIHHII", depth, root, nrecs, first, last, 512, keylen, nnodes, free)
    hdr += bytes(106 - len(hdr))
    user = bytes(128)
    bitmap = bytearray(512 - 14 - 106 - 128 - 8)
    for i in range(nnodes - free):
        bitmap[i // 8] |= 0x80 >> (i % 8)
    return _node(0, 1, 0, [hdr, user, bytes(bitmap)])


def hfs_image(size, name="Zephyr Floppy", files=None, types=None):
    files = TEST_FILES if files is None else files
    types = TEST_TYPES if types is None else types
    nblocks = size // 512
    alloc = 512
    vbm_start = 3
    al_start = vbm_start + 1  # bitmap: one block covers 4096 allocation blocks
    nalloc = (nblocks - al_start - 2) // (alloc // 512)
    img = bytearray(size)

    next_ab = 0

    def allocate(nbytes):
        nonlocal next_ab
        n = (nbytes + alloc - 1) // alloc
        start = next_ab
        next_ab += n
        return start, n

    ext_nodes, cat_nodes = 4, 8
    ext_start, ext_n = allocate(ext_nodes * 512)
    cat_start, cat_n = allocate(cat_nodes * 512)

    # Catalog: folders and files with CNIDs from 16
    dirs = {"": 2}
    entries = []  # (parent, name, record)
    cnid = 16
    for path in sorted(files):
        parts = path.split("/")
        for i in range(1, len(parts)):
            d = "/".join(parts[:i])
            if d not in dirs:
                dirs[d] = cnid
                cnid += 1
    nfiles = 0
    contents = {}
    for path in sorted(files):
        data = files[path]
        start, n = allocate(len(data))
        contents[start] = data
        parent = dirs["/".join(path.split("/")[:-1])]
        ftype, creator = types.get(path, (b"BINA", b"????"))
        entries.append((parent, path.split("/")[-1],
                        _file_rec(cnid, len(data), start, n, alloc, ftype, creator)))
        cnid += 1
        nfiles += 1
    if next_ab > nalloc:
        raise ValueError("files do not fit")


    entries.append((1, name, _dir_rec(2, 0)))
    entries.append((2, "", _thread_rec(3, 1, name)))
    for d, c in dirs.items():
        if not d:
            continue
        parent = dirs["/".join(d.split("/")[:-1])]
        entries.append((parent, d.split("/")[-1], _dir_rec(c, 0)))
        entries.append((c, "", _thread_rec(3, parent, d.split("/")[-1])))
    # Folder valences (files and folders in it) now that all are known
    def valence(dcnid):
        return sum(1 for p, _, r in entries if p == dcnid and r[0] in (1, 2))

    fixed = []
    for p, n, r in entries:
        if r[0] == 1:
            dc = struct.unpack(">I", r[6:10])[0]
            r = r[:4] + struct.pack(">H", valence(dc)) + r[6:]
        fixed.append((p, n, r))
    fixed.sort(key=lambda e: (e[0], e[1].upper()))
    recs = [(p, n, _cat_key(p, n) + r) for p, n, r in fixed]
    # Leaf nodes 1..k (filled greedily, chained), then an index node as
    # the root when there is more than one leaf.
    leaves, cur, used = [], [], 14 + 2
    for rec in recs:
        if used + len(rec[2]) + 2 > 512:
            leaves.append(cur)
            cur, used = [], 14 + 2
        cur.append(rec)
        used += len(rec[2]) + 2
    leaves.append(cur)
    nleaf = len(leaves)
    nodes = []
    for i, lv in enumerate(leaves):
        node = bytearray(_node(i + 2 if i + 1 < nleaf else 0, -1, 1, [r[2] for r in lv]))
        struct.pack_into(">I", node, 4, i if i > 0 else 0)  # bLink
        nodes.append(bytes(node))
    if nleaf > 1:
        idx = []
        for i, lv in enumerate(leaves):
            p, n, _ = lv[0]
            nb = n.encode("mac_roman")
            key = bytes([37, 0]) + struct.pack(">I", p) + bytes([len(nb)]) + nb
            idx.append(key.ljust(38, b"\0") + struct.pack(">I", i + 1))
        nodes.append(_node(0, 0, 2, idx))
        root, depth = nleaf + 1, 2
    else:
        root, depth = 1, 1
    if len(nodes) + 1 > cat_nodes:
        raise ValueError("catalog too big")
    cat = _header_node(root, depth, len(recs), 1, nleaf, cat_nodes,
                       cat_nodes - 1 - len(nodes), 37) + b"".join(nodes)
    cat += bytes(cat_nodes * 512 - len(cat))
    ext = _header_node(0, 0, 0, 0, 0, ext_nodes, ext_nodes - 1, 7)
    ext += bytes(ext_nodes * 512 - len(ext))

    def ab_off(ab):
        return (al_start + ab * (alloc // 512)) * 512

    img[ab_off(ext_start):ab_off(ext_start) + len(ext)] = ext
    img[ab_off(cat_start):ab_off(cat_start) + len(cat)] = cat
    for start, data in contents.items():
        img[ab_off(start):ab_off(start) + len(data)] = data

    vbm = bytearray(512)
    for i in range(next_ab):
        vbm[i // 8] |= 0x80 >> (i % 8)
    img[vbm_start * 512:vbm_start * 512 + 512] = vbm

    ndirs = len(dirs) - 1
    root_files = sum(1 for p, _, r in fixed if p == 2 and r[0] == 2)
    root_dirs = sum(1 for p, _, r in fixed if p == 2 and r[0] == 1)
    mdb = struct.pack(">HIIHHHHHIIHIH", 0x4244, MAC_EPOCH_2026, MAC_EPOCH_2026, 0x0100,
                      root_files, vbm_start, 0, nalloc, alloc, 4 * alloc, al_start, cnid,
                      nalloc - next_ab)
    mdb += _pstr(name, 28)
    mdb += struct.pack(">IHI", 0, 0, 0)            # drVolBkUp, drVSeqNum, drWrCnt
    mdb += struct.pack(">II", ext_nodes * 512, cat_nodes * 512)  # clump sizes
    mdb += struct.pack(">HII", root_dirs, nfiles, ndirs)
    mdb += bytes(32)                               # drFndrInfo
    mdb += struct.pack(">HHH", 0, 0, 0)            # drVCSize/drEmbedSigWord, ...
    mdb += struct.pack(">I", ext_nodes * 512) + struct.pack(">HHHHHH", ext_start, ext_n, 0, 0, 0, 0)
    mdb += struct.pack(">I", cat_nodes * 512) + struct.pack(">HHHHHH", cat_start, cat_n, 0, 0, 0, 0)
    assert len(mdb) == 162, len(mdb)
    img[1024:1024 + len(mdb)] = mdb
    img[(nblocks - 2) * 512:(nblocks - 2) * 512 + len(mdb)] = mdb  # alternate MDB
    return bytes(img)


# ---------------------------------------------------------------- FAT12

def _fat_name(n):
    base, _, ext = n.partition(".")
    return (base.upper().ljust(8) + ext.upper().ljust(3)).encode()


def _dirent(name83, attr, cluster, size):
    return name83 + struct.pack("<BBBHHHHHHHI", attr, 0, 0, 0, 0, 0, 0, 0, 0x5C21, cluster, size)


def fat_image(files=None, label="ZEPHYR"):
    files = TEST_FILES if files is None else files
    size, spt, heads = SIZES["1440K"], 18, 2
    nsec = size // 512
    rsvd, nfats, root_ents, spf = 1, 2, 224, 9
    root_secs = root_ents * 32 // 512
    data0 = rsvd + nfats * spf + root_secs
    img = bytearray(size)
    bs = bytearray(512)
    bs[0:3] = b"\xEB\x3C\x90"
    bs[3:11] = b"ZEPHYR  "
    struct.pack_into("<HBHBHHBHHHII", bs, 11, 512, 1, rsvd, nfats, root_ents, nsec, 0xF0, spf,
                     spt, heads, 0, 0)
    struct.pack_into("<BBBI", bs, 36, 0, 0, 0x29, 0x2026FD01)
    bs[43:54] = label.upper().ljust(11).encode()
    bs[54:62] = b"FAT12   "
    bs[510:512] = b"\x55\xAA"
    img[0:512] = bs

    fat = {0: 0xFF0, 1: 0xFFF}
    next_cl = 2

    def alloc(nbytes):
        nonlocal next_cl
        n = max(1, (nbytes + 511) // 512)
        first = next_cl
        for i in range(n):
            fat[first + i] = first + i + 1 if i < n - 1 else 0xFFF
        next_cl += n
        return first

    def put(cl, data):
        off = (data0 + cl - 2) * 512
        img[off:off + len(data)] = data

    root = [_dirent(label.upper().ljust(11).encode(), 0x08, 0, 0)]
    subdirs = {}
    for path in sorted(files):
        parts = path.split("/")
        if len(parts) == 2:
            subdirs.setdefault(parts[0], []).append((parts[1], files[path]))
        else:
            data = files[path]
            cl = alloc(len(data)) if data else 0
            if data:
                put(cl, data)
            root.append(_dirent(_fat_name(parts[0]), 0x20, cl, len(data)))
    for d, items in sorted(subdirs.items()):
        dcl = alloc(512)
        ents = [_dirent(b".          ", 0x10, dcl, 0), _dirent(b"..         ", 0x10, 0, 0)]
        for n, data in items:
            cl = alloc(len(data))
            put(cl, data)
            ents.append(_dirent(_fat_name(n), 0x20, cl, len(data)))
        put(dcl, b"".join(ents))
        root.append(_dirent(_fat_name(d), 0x10, dcl, 0))
    rootb = b"".join(root)
    img[(rsvd + nfats * spf) * 512:(rsvd + nfats * spf) * 512 + len(rootb)] = rootb

    fatb = bytearray(spf * 512)
    for cl, v in fat.items():
        off = cl * 3 // 2
        if cl & 1:
            fatb[off] = (fatb[off] & 0x0F) | ((v << 4) & 0xF0)
            fatb[off + 1] = (v >> 4) & 0xFF
        else:
            fatb[off] = v & 0xFF
            fatb[off + 1] = (fatb[off + 1] & 0xF0) | ((v >> 8) & 0x0F)
    for i in range(nfats):
        off = (rsvd + i * spf) * 512
        img[off:off + len(fatb)] = fatb
    return bytes(img)


# ---------------------------------------------------------------- DiskCopy 4.2

def _dc42_sum(data):
    s = 0
    for i in range(0, len(data), 2):
        s = (s + ((data[i] << 8) | data[i + 1])) & 0xFFFFFFFF
        s = ((s >> 1) | (s << 31)) & 0xFFFFFFFF
    return s


def dc42_image(raw, name="Zephyr Test"):
    enc, fmt = {409600: (0, 0x02), 819200: (1, 0x22), 737280: (2, 0x22),
                1474560: (3, 0x22)}[len(raw)]
    nb = name.encode("mac_roman")[:63]
    hdr = bytes([len(nb)]) + nb.ljust(63, b"\0")
    hdr += struct.pack(">IIIIBBH", len(raw), 0, _dc42_sum(raw), 0, enc, fmt, 0x0100)
    assert len(hdr) == 84
    return hdr + raw


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("kind", choices=["pattern", "hfs", "fat", "dc42", "inc"])
    ap.add_argument("args", nargs="+")
    ap.add_argument("--name", default=None)
    a = ap.parse_args()
    if a.kind == "pattern":
        data, out = pattern_image(parse_size(a.args[0])), a.args[1]
    elif a.kind == "hfs":
        data, out = hfs_image(parse_size(a.args[0]), a.name or "Zephyr Floppy"), a.args[1]
    elif a.kind == "fat":
        data, out = fat_image(), a.args[0]
    elif a.kind == "dc42":
        data, out = dc42_image(open(a.args[0], "rb").read(), a.name or "Zephyr Test"), a.args[1]
    else:
        raw = open(a.args[0], "rb").read()
        with open(a.args[1], "w") as f:
            for i in range(0, len(raw), 16):
                f.write(", ".join(f"0x{b:02x}" for b in raw[i:i + 16]) + ",\n")
        return 0
    with open(out, "wb") as f:
        f.write(data)
    print(f"{out}: {len(data)} bytes, crc32 {zlib.crc32(data):08x}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

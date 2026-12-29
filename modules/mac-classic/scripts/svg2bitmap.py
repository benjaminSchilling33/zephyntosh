#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Rasterize the polygons of a simple SVG into a 1-bit bitmap for the Mac screen.

Made for the Zephyr kite in zephyr/doc/_static/images/logo.svg: <polygon>
elements with a solid fill (CSS class colour) or a linearGradient fill, inside
<g transform="matrix(...)">. <path> elements (the "zephyr" word mark) are
ignored. Python stdlib only; run with `python3 -I`.

Steps: each pixel belongs to the facet covering most of its SS x SS samples;
each facet gets one flat shade (gradients: value at the centroid), luminance
is contrast-stretched (--dark = solid black, --light = white) and drawn with
an 8x8 ordered (Bayer) dither; finally a 1-pixel black outline is drawn
around every facet, so the facets stay distinct on the 1-bit screen.

Output: C source with a packed 1 bpp array, MSB = leftmost pixel, 1 = black
(the compact Mac frame buffer format), rows padded to whole bytes.
Optionally a PNG preview (--png).

  python3 -I svg2bitmap.py logo.svg --height 80 --width 128 \\
      --name zephyr_logo --out zephyr_logo.c --png /tmp/logo.png
"""

import argparse
import hashlib
import re
import struct
import sys
import xml.etree.ElementTree as ET
import zlib

SVG = "{http://www.w3.org/2000/svg}"
XLINK = "{http://www.w3.org/1999/xlink}"


def parse_color(s):
    s = s.strip()
    if s.startswith("#") and len(s) == 7:
        return tuple(int(s[i:i + 2], 16) / 255.0 for i in (1, 3, 5))
    raise ValueError(f"unsupported colour {s!r}")


def lum(c):
    r, g, b = c
    return 0.299 * r + 0.587 * g + 0.114 * b


class Gradient:
    def __init__(self, x1, y1, x2, y2, stops):
        self.x1, self.y1, self.x2, self.y2, self.stops = x1, y1, x2, y2, stops

    def at(self, x, y):
        dx, dy = self.x2 - self.x1, self.y2 - self.y1
        d2 = dx * dx + dy * dy
        t = 0.0 if d2 == 0 else ((x - self.x1) * dx + (y - self.y1) * dy) / d2
        t = min(1.0, max(0.0, t))
        (o0, c0), (o1, c1) = self.stops[0], self.stops[-1]
        for (oa, ca), (ob, cb) in zip(self.stops, self.stops[1:]):
            if oa <= t <= ob:
                o0, c0, o1, c1 = oa, ca, ob, cb
                break
        f = 0.0 if o1 == o0 else (t - o0) / (o1 - o0)
        return lum(tuple(a + (b - a) * f for a, b in zip(c0, c1)))


def load(svgfile):
    root = ET.parse(svgfile).getroot()
    classes = {}
    for st in root.iter(SVG + "style"):
        for name, col in re.findall(r"\.([\w-]+)\s*\{\s*fill:\s*(#[0-9a-fA-F]{6})", st.text or ""):
            classes[name] = lum(parse_color(col))
    grads = {}
    raw = {g.get("id"): g for g in root.iter(SVG + "linearGradient")}

    def grad(gid):
        g = raw[gid]
        stops = [(float(s.get("offset")), parse_color(s.get("stop-color")))
                 for s in g.findall(SVG + "stop")]
        href = g.get(XLINK + "href")
        if not stops and href:
            stops = grad(href[1:]).stops
        return Gradient(*(float(g.get(k)) for k in ("x1", "y1", "x2", "y2")), stops)

    for gid in raw:
        grads[gid] = grad(gid)

    polys = []
    # Points stay in user space (the gradients are defined there); the group
    # transform is ignored, the result is fitted to the bitmap anyway.
    for grp in root.iter(SVG + "g"):
        for p in grp.findall(SVG + "polygon"):
            nums = [float(v) for v in re.split(r"[ ,]+", p.get("points").strip())]
            pts = list(zip(nums[0::2], nums[1::2]))
            m = re.search(r"fill:\s*url\(#([\w-]+)\)", p.get("style") or "")
            shade = grads[m.group(1)] if m else classes[p.get("class")]
            polys.append((pts, shade))
    return polys


def inside(pts, x, y):
    n, res = len(pts), False
    j = n - 1
    for i in range(n):
        xi, yi = pts[i]
        xj, yj = pts[j]
        if (yi > y) != (yj > y) and x < (xj - xi) * (y - yi) / (yj - yi) + xi:
            res = not res
        j = i
    return res


BAYER8 = [
    [0, 32, 8, 40, 2, 34, 10, 42], [48, 16, 56, 24, 50, 18, 58, 26],
    [12, 44, 4, 36, 14, 46, 6, 38], [60, 28, 52, 20, 62, 30, 54, 22],
    [3, 35, 11, 43, 1, 33, 9, 41], [51, 19, 59, 27, 49, 17, 57, 25],
    [15, 47, 7, 39, 13, 45, 5, 37], [63, 31, 55, 23, 61, 29, 53, 21],
]


def facet_shade(pts, sh):
    """Flat shade of a facet: gradient value at its centroid."""
    if not isinstance(sh, Gradient):
        return sh
    cx = sum(x for x, _ in pts) / len(pts)
    cy = sum(y for _, y in pts) / len(pts)
    return sh.at(cx, cy)


def render(polys, width, height, ss, dark, light):
    xs = [x for pts, _ in polys for x, _ in pts]
    ys = [y for pts, _ in polys for _, y in pts]
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    # fit inside width x height (1 px border for the outline), keep aspect
    sc = min((width - 3) / (x1 - x0), (height - 3) / (y1 - y0))
    ox = (width - (x1 - x0) * sc) / 2 - x0 * sc
    oy = (height - (y1 - y0) * sc) / 2 - y0 * sc
    flat = [facet_shade(pts, sh) for pts, sh in polys]
    # facet index per pixel (majority of the samples), -1 = background
    owner = [[-1] * width for _ in range(height)]
    for py in range(height):
        for px in range(width):
            votes = {}
            for sy in range(ss):
                for sx in range(ss):
                    ux = (px + (sx + 0.5) / ss - ox) / sc
                    uy = (py + (sy + 0.5) / ss - oy) / sc
                    for i, (pts, _) in enumerate(polys):
                        if inside(pts, ux, uy):
                            votes[i] = votes.get(i, 0) + 1
                            break
            if sum(votes.values()) * 2 >= ss * ss:
                owner[py][px] = max(votes, key=votes.get)
    bits = [[0] * width for _ in range(height)]
    for py in range(height):
        for px in range(width):
            i = owner[py][px]
            if i < 0:
                continue
            dens = min(1.0, max(0.0, (light - flat[i]) / (light - dark)))
            bits[py][px] = 1 if dens * 64 > BAYER8[py & 7][px & 7] + 0.5 else 0
    # outline every facet: a pixel whose right/lower neighbour (or any
    # neighbour, for the shape boundary) belongs to something else
    out = [row[:] for row in bits]
    for py in range(height):
        for px in range(width):
            i = owner[py][px]
            if i < 0:
                continue
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                qx, qy = px + dx, py + dy
                j = owner[qy][qx] if (0 <= qx < width and 0 <= qy < height) else -1
                if j < 0 or (j != i and (dx > 0 or dy > 0)):
                    out[py][px] = 1
                    break
    return out


def pack(bits):
    rows = []
    for row in bits:
        b = bytearray((len(row) + 7) // 8)
        for x, v in enumerate(row):
            if v:
                b[x >> 3] |= 0x80 >> (x & 7)
        rows.append(bytes(b))
    return rows


def write_png(path, bits, scale=1):
    bits = [[v for v in row for _ in range(scale)] for row in bits for _ in range(scale)]
    h, w = len(bits), len(bits[0])
    raw = b"".join(b"\0" + bytes(0 if v else 255 for v in row) for row in bits)

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("svg")
    ap.add_argument("--width", type=int, required=True, help="pixels (multiple of 8)")
    ap.add_argument("--height", type=int, required=True)
    ap.add_argument("--ss", type=int, default=4, help="supersampling per axis")
    ap.add_argument("--dark", type=float, default=0.34, help="luminance drawn solid black")
    ap.add_argument("--light", type=float, default=0.86, help="luminance drawn white")
    ap.add_argument("--name", default="logo")
    ap.add_argument("--source", default=None, help="provenance text for the header comment")
    ap.add_argument("--out", required=True)
    ap.add_argument("--png", help="also write a PNG preview")
    ap.add_argument("--png-scale", type=int, default=1)
    a = ap.parse_args()
    if a.width % 8:
        sys.exit("--width must be a multiple of 8")
    with open(a.svg, "rb") as f:
        data = f.read()
    bits = render(load(a.svg), a.width, a.height, a.ss, a.dark, a.light)
    rows = pack(bits)
    src = a.source or a.svg
    with open(a.out, "w") as f:
        f.write("/*\n * Generated by modules/mac-classic/scripts/svg2bitmap.py - do not edit.\n")
        f.write(f" * Source: {src}\n * sha256 {hashlib.sha256(data).hexdigest()}\n")
        f.write(f" * {a.width}x{a.height}, 1 bpp, MSB = leftmost pixel, 1 = black.\n")
        f.write(f" * Options: --width {a.width} --height {a.height} --ss {a.ss}"
                f" --dark {a.dark} --light {a.light}\n *\n")
        f.write(" * The Zephyr name and logo are trademarks of the Linux Foundation;\n"
                " * see NOTICE.\n *\n * SPDX-License-Identifier: Apache-2.0\n */\n\n")
        f.write("#include <stdint.h>\n\n")
        f.write(f"const uint16_t {a.name}_width = {a.width};\n")
        f.write(f"const uint16_t {a.name}_height = {a.height};\n\n")
        f.write(f"const uint8_t {a.name}_bits[{a.height * a.width // 8}] = {{\n")
        f.writelines("\t" + ", ".join(f"0x{v:02x}" for v in r) + ",\n" for r in rows)
        f.write("};\n")
    if a.png:
        write_png(a.png, bits, a.png_scale)


if __name__ == "__main__":
    main()

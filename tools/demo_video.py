#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Record `zdemo` in snow-headless as an MP4, a GIF preview and keyframes.

Runs snow-headless (no network card) from a generated command script: wait
for the shell on the Mac screen, type `zdemo`, then every 1/30 s of
emulated time (waitms 33, 33, 34) dump the 1-bit frame buffer and the start
of zdemo_state (address from the ELF). A script runs at full emulator
speed and the waits are exact, so the samples are a constant 30 fps on the
emulated clock: the video shows the demo at the speed it runs on the
emulated machine, including tearing (the demo does not wait for the
vertical blank). Samples before the demo runs (boot, precalc) and after it
ends are dropped.

Outputs (nearest-neighbour scaling, no smoothing):
  <out>/zdemo-40c3.mp4        whole run, --scale (2) x 512x342, 30 fps
  <out>/zdemo-40c3.gif        preview: --gif-secs seconds of every part, 2x
  <keyframes>/demo-<part>.png one 1-bit frame per part at 512x342

Needs numpy, OpenCV (cv2, with an MP4 writer) and Pillow, as in the
project's Python venv.

Usage: demo_video.py --elf build/x/zephyr/zephyr.elf --hda build/x/zephyr/zephyr-mac.hda
       [--out dist] [--keyframes docs/screenshots] [--scale 2] [--secs 190]
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

import cv2
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.environ.get("ZEPHYR_ON_MAC", os.path.join(HERE, ".."))
EMU = os.path.join(ROOT, "emu")

FPS = 30
CPU_HZ = 7833600
STATE_EVERY = 15  # samples between zdemo_state reads (part, running)
W, H = 512, 342
MAGIC = 0x40C3DE30
PARTS = ["intro", "vectors", "rings", "rotozoom", "twister", "scroller", "credits"]
# where in each part the keyframe is taken (fraction of the part)
KEY_AT = [0.55, 0.45, 0.5, 0.5, 0.5, 0.3, 0.45]


def sym(elf, name):
    out = subprocess.run(["m68k-zephyr-elf-nm", elf], capture_output=True, text=True,
                         check=True).stdout
    for line in out.splitlines():
        p = line.split()
        if len(p) == 3 and p[2] == name:
            return int(p[0], 16)
    sys.exit(f"{name} not in {elf}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--hda", required=True)
    ap.add_argument("--out", default=os.path.join(ROOT, "dist"))
    ap.add_argument("--keyframes", default=os.path.join(ROOT, "docs", "screenshots"))
    ap.add_argument("--rom", default=os.path.join(os.environ.get("ZOM_ROM_DIR", os.path.join(EMU, "roms")),
                                                  "rom-mac_se_fdhd.bin"))
    ap.add_argument("--scale", type=int, default=2, help="2: 1024x684 (mp4v, ~0.7 MB/s); 3 is ~2.5x the size")
    ap.add_argument("--secs", type=float, default=190,
                    help="emulated seconds to record after the shell is up (precalc + demo)")
    ap.add_argument("--gif-secs", type=float, default=3.0, help="seconds of each part in the GIF")
    ap.add_argument("--gif-fps", type=int, default=15)
    ap.add_argument("--args", default="", help="extra zdemo arguments, e.g. a first part")
    a = ap.parse_args()

    os.makedirs(a.out, exist_ok=True)
    os.makedirs(a.keyframes, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="zom-demovid-", dir=os.environ.get("TMPDIR", "/tmp"))
    state_addr = sym(a.elf, "zdemo_state")
    snow_bin = os.environ.get("SNOW_HEADLESS", os.path.join(EMU, "bin", "snow-headless"))
    nsamp = int(a.secs * FPS)
    script = os.path.join(tmp, "record.txt")
    with open(script, "w") as f:
        f.write("wait-serial a 180 Zephyr shell on the Mac\nwait 2\n")
        f.write(f"type zdemo {a.args}".rstrip() + "\nkey return\n")
        for k in range(nsamp):
            # screenshot and info take no emulated time, a dump about 35 ms
            f.write(f"screenshot {tmp}/f{k:05d}.png\ninfo\n")
            if k % STATE_EVERY == 0:
                f.write(f"dump {state_addr:x} 12 {tmp}/s{k:05d}.bin\n")
            f.write("waitms 33\n")
        f.write("quit 0\n")
    print(f"recording {a.secs:.0f} s of emulated time ...", flush=True)
    r = subprocess.run([snow_bin, "--rom", a.rom, "--ram-mb", "4", "--speed", "fast", "--hd-copy",
                        "--hd", f"1={a.hda}", "--serial-log", os.path.join(tmp, "serial.log"),
                        "--mouse", "off", "--script", script, "--exit-after-script",
                        "--timeout", str(int(a.secs * 1.3 + 120))],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       env=dict(os.environ, TMPDIR=tmp))
    # the cycle count of every sample, in order
    cyc = [int(m) for m in re.findall(r"script `info`: .*?cycles=(\d+)", r.stdout)]
    caps = []  # (emulated seconds, part, 512x342 uint8 image)
    running, part, ended = False, 0, False
    for k in range(min(nsamp, len(cyc))):
        sf = f"{tmp}/s{k:05d}.bin"
        if os.path.exists(sf):
            magic, run_, part = struct.unpack(">3I", open(sf, "rb").read())
            if running and not (magic == MAGIC and run_):
                ended = True
                break
            running = magic == MAGIC and run_
        if running:
            # Snow draws black as 34 and white as 238: back to pure 1 bit
            img = np.where(np.asarray(Image.open(f"{tmp}/f{k:05d}.png").convert("L")) >= 128,
                           255, 0).astype(np.uint8)
            caps.append((cyc[k] / CPU_HZ, part, img))
    shutil.rmtree(tmp, ignore_errors=True)
    if caps and not ended:
        print("warning: the demo was still running at the end of the recording, raise --secs")
    if r.returncode:
        print(f"warning: snow-headless exit code {r.returncode}")
    if len(caps) < 10:
        sys.exit("demo did not run")

    t0 = caps[0][0]
    times = np.array([c[0] - t0 for c in caps])
    length = times[-1]
    print(f"{len(caps)} samples over {length:.1f} s emulated "
          f"({len(caps) / length:.1f} per second)")

    # constant frame rate: the last sample at or before each output time
    def frame_at(sec):
        i = int(np.searchsorted(times, sec, side="right")) - 1
        return max(i, 0)

    sc = a.scale
    mp4 = os.path.join(a.out, "zdemo-40c3.mp4")
    vw = cv2.VideoWriter(mp4, cv2.VideoWriter_fourcc(*"mp4v"), FPS, (W * sc, H * sc), False)
    if not vw.isOpened():
        sys.exit("no MP4 writer in this OpenCV")
    nout = int(length * FPS)
    cache = (-1, None)
    for k in range(nout):
        i = frame_at(k / FPS)
        if i != cache[0]:
            g = caps[i][2]
            cache = (i, np.repeat(np.repeat(g, sc, axis=0), sc, axis=1).astype(np.uint8))
        vw.write(cache[1])
    vw.release()
    print(f"{mp4}: {nout} frames, {nout / FPS:.1f} s, {os.path.getsize(mp4) / 1e6:.1f} MB")

    # part boundaries in video time
    spans = {}
    for (t, p, _), tt in zip(caps, times):
        lo, hi = spans.get(p, (tt, tt))
        spans[p] = (min(lo, tt), max(hi, tt))

    # keyframes, 1-bit
    for p, (lo, hi) in sorted(spans.items()):
        i = frame_at(lo + KEY_AT[p] * (hi - lo))
        img = Image.fromarray(caps[i][2]).convert("1", dither=Image.Dither.NONE)
        path = os.path.join(a.keyframes, f"demo-{PARTS[p]}.png")
        img.save(path, optimize=True)
        print(f"{path}: part {p + 1} at {times[i]:.1f} s")

    # GIF preview: a few seconds from the middle of every part, 2x
    gframes = []
    for p, (lo, hi) in sorted(spans.items()):
        mid = lo + KEY_AT[p] * (hi - lo)
        start = max(lo, min(mid - a.gif_secs / 2, hi - a.gif_secs))
        for k in range(int(a.gif_secs * a.gif_fps)):
            g = caps[frame_at(start + k / a.gif_fps)][2]
            im = Image.fromarray(np.repeat(np.repeat(g, 2, axis=0), 2, axis=1)).convert("1", dither=Image.Dither.NONE)
            gframes.append(im.convert("P"))
    gif = os.path.join(a.out, "zdemo-40c3.gif")
    gframes[0].save(gif, save_all=True, append_images=gframes[1:], duration=int(1000 / a.gif_fps),
                    loop=0, optimize=False)
    print(f"{gif}: {len(gframes)} frames, {len(gframes) / a.gif_fps:.1f} s, "
          f"{os.path.getsize(gif) / 1e6:.1f} MB")
    return 0


if __name__ == "__main__":
    sys.exit(main())

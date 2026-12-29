#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Boot a Zephyr disk image in snow-headless (emulated Mac SE FDHD) and check
that Zephyr's text appears on the screen.

Checks, after letting the machine run for --wait emulated seconds:
  1. the mactext shadow buffer (ELF symbol mactext_chars, read from emulator
     memory) contains every --expect string;
  2. the frame buffer pixels (0x3FA700) match the shadow text rendered with
     the same 6x10 font (so the text is really on screen, not just in RAM);
  3. optionally (--serial-expect) the SCC A capture contains a string.
A PNG screenshot is saved with --screenshot.

The machine is stopped at an arbitrary instruction for checks 1 and 2. A
program that keeps printing can be caught with text in the shadow buffer
whose pixels are still queued (the console draws in batches), or, when
several threads print without a common lock, with a line that the next
update puts right. So the screen is sampled up to --samples times,
--sample-ms apart, and the first sample that passes counts; a screen that
is really wrong fails every sample.

Scenario "--expect-not" inverts check 1 (e.g. Mac OS/nugget should boot
instead of Zephyr when a key is held).

Usage (python3 -I; standard library + emu/scripts/snowctl.py):
  check_boot.py --elf build/zephyr/zephyr.elf --hd 1=build/zephyr/zephyr-mac.hda \
      --expect "Booting Zephyr" --expect MAC-HELLO-OK --screenshot out.png
"""
import argparse
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.environ.get("ZEPHYR_ON_MAC", os.path.join(HERE, "..", ".."))
EMU = os.path.join(ROOT, "emu")
LOGS = os.environ.get("ZOM_LOGS", os.path.join(ROOT, "build", "logs"))
ROM_DIR = os.environ.get("ZOM_ROM_DIR", os.path.join(EMU, "roms"))
SNOW_BIN = os.environ.get("SNOW_HEADLESS", os.path.join(EMU, "bin", "snow-headless"))
sys.path.insert(0, os.path.join(EMU, "scripts"))
from snowctl import Snow  # noqa: E402

ROWS, COLS, CW, CH = 34, 85, 6, 10
FB, STRIDE, FB_H = 0x3FA700, 64, 342
FONT_C = os.path.join(ROOT, "modules", "mac-classic", "drivers", "console", "mactext_font_6x10.c")


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def nm_symbol(elf, name):
    out = subprocess.run(["m68k-zephyr-elf-nm", elf], capture_output=True, text=True,
                         check=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name:
            return int(parts[0], 16)
    sys.exit(f"symbol {name} not found in {elf}")


def load_font():
    font = []
    with open(FONT_C) as f:
        for line in f:
            m = re.match(r"\s*\{([^}]*)\},", line)
            if m:
                font.append([int(x, 16) for x in m.group(1).split(",")])
    if len(font) != 96:
        sys.exit("could not parse font table")
    return font


def dump(snow, addr, length, tmpdir, name):
    path = os.path.join(tmpdir, name)
    r = snow.cmd(f"dump {addr:x} {length} {path}")
    if r.startswith("error"):
        sys.exit(f"dump failed: {r}")
    with open(path, "rb") as f:
        return f.read()


def fb_pixel(fb, x, y):
    return (fb[y * STRIDE + (x >> 3)] >> (7 - (x & 7))) & 1


def compare_pixels(chars, attrs, fb, font):
    """Return number of mismatching cells between shadow text and frame buffer."""
    bad = 0
    for r in range(ROWS):
        for c in range(COLS):
            ch = chars[r * COLS + c]
            inv = attrs[r * COLS + c] & 1
            if ch < 0x20 or ch > 0x7F:
                ch = ord("?")
            g = font[ch - 0x20]
            ok = True
            for y in range(CH):
                for x in range(CW):
                    want = ((g[y] >> (7 - x)) & 1) ^ inv
                    if fb_pixel(fb, 1 + c * CW + x, 1 + r * CH + y) != want:
                        ok = False
                        break
                if not ok:
                    break
            if not ok:
                bad += 1
    return bad


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--hd", action="append", required=True, help="ID=PATH (repeatable)")
    ap.add_argument("--wait", type=float, default=25.0, help="emulated seconds to run")
    ap.add_argument("--expect", action="append", default=[])
    ap.add_argument("--expect-not", action="append", default=[])
    ap.add_argument("--serial-expect", action="append", default=[])
    ap.add_argument("--serial-count", nargs=2, action="append", default=[],
                    metavar=("TEXT", "N"), help="TEXT must occur at least N times on SCC A")
    ap.add_argument("--key", help="press and hold this key (e.g. space) at --key-at")
    ap.add_argument("--key-at", type=float, default=1.3,
                    help="emulated seconds after power-on to press --key (Snow's HLE "
                         "ADB keyboard drops keys pressed before the ROM's ADB init)")
    ap.add_argument("--screenshot")
    ap.add_argument("--break-shot", nargs=2, metavar=("HEXADDR", "PNG"),
                    help="stop at HEXADDR (e.g. 3f1000 = ZBoot trampoline), save a "
                         "screenshot, then continue")
    ap.add_argument("--no-pixel-check", action="store_true")
    ap.add_argument("--samples", type=int, default=8,
                    help="screen samples to take until one passes checks 1 and 2")
    ap.add_argument("--sample-ms", type=int, default=250,
                    help="emulated time between two screen samples")
    ap.add_argument("--log", default=os.path.join(LOGS, "m1-snow.log"))
    ap.add_argument("--rom", default=os.path.join(ROM_DIR, "rom-mac_se_fdhd.bin"))
    a = ap.parse_args()

    chars_addr = nm_symbol(a.elf, "mactext_chars")
    attrs_addr = nm_symbol(a.elf, "mactext_attrs")
    font = load_font()
    port = free_port()
    tmpdir = tempfile.mkdtemp(prefix="m1boot-")
    serial_log = os.path.join(tmpdir, "serial.log")
    cmd = [SNOW_BIN, "--rom", a.rom, "--ram-mb", "4",
           "--speed", "fast", "--control", str(port), "--hd-copy",
           "--serial-log", serial_log, "--mouse", "off"]
    for hd in a.hd:
        cmd += ["--hd", hd]
    os.makedirs(os.path.dirname(a.log), exist_ok=True)
    logf = open(a.log, "w")
    env = dict(os.environ, TMPDIR=tmpdir)
    proc = subprocess.Popen(cmd, stdout=logf, stderr=subprocess.STDOUT, env=env)
    failures = []
    try:
        snow = None
        for _ in range(100):
            try:
                # wall-clock limit: a halted emulator never finishes "wait"
                snow = Snow(port, timeout=a.wait * 3 + 60)
                break
            except OSError:
                time.sleep(0.1)
        if snow is None:
            sys.exit("could not connect to snow-headless")
        waited = 0.0
        if a.key:
            snow.cmd(f"waitms {int(a.key_at * 1000)}")
            snow.cmd(f"keydown {a.key}")
            waited = a.key_at
        if a.break_shot:
            addr, png = a.break_shot
            snow.cmd(f"break {addr}")
            r = snow.cmd(f"wait-stop {a.wait * 3 + 30}")
            print(f"break at {addr}: {r.splitlines()[0] if r else ''}")
            if r.startswith("error"):
                failures.append(f"breakpoint {addr} not reached")
            os.makedirs(os.path.dirname(os.path.abspath(png)), exist_ok=True)
            snow.cmd(f"screenshot {os.path.abspath(png)}")
            snow.cmd(f"unbreak {addr}")
            snow.cmd("run")
        try:
            snow.cmd(f"wait {max(0.0, a.wait - waited)}")
        except (ConnectionError, OSError) as e:
            failures.append(f"emulator stopped responding: {e}")
            raise
        if a.key:
            snow.cmd(f"keyup {a.key}")
        for sample in range(1, max(1, a.samples) + 1):
            snow.cmd("stop")
            chars = dump(snow, chars_addr, ROWS * COLS, tmpdir, "chars.bin")
            attrs = dump(snow, attrs_addr, ROWS * COLS, tmpdir, "attrs.bin")
            fb = dump(snow, FB, STRIDE * FB_H, tmpdir, "fb.bin")
            text = [chars[r * COLS:(r + 1) * COLS].decode("latin-1").rstrip()
                    for r in range(ROWS)]
            joined = "\n".join(text)
            screen_failures = [f"expected text not on screen: {e!r}"
                               for e in a.expect if e not in joined]
            screen_failures += [f"unexpected text on screen: {e!r}"
                                for e in a.expect_not if e in joined]
            bad = None
            if a.expect and not a.no_pixel_check:
                bad = compare_pixels(chars, attrs, fb, font)
                if bad > 2:  # allow a cell or two touched by the uptime update race
                    screen_failures.append(f"frame buffer does not match text in {bad} cells")
            if not screen_failures or sample == max(1, a.samples):
                break
            print(f"sample {sample}: " + "; ".join(screen_failures))
            snow.cmd("run")
            snow.cmd(f"waitms {a.sample_ms}")
        if a.screenshot:
            os.makedirs(os.path.dirname(os.path.abspath(a.screenshot)), exist_ok=True)
            snow.cmd(f"screenshot {os.path.abspath(a.screenshot)}")
        regs = snow.cmd("regs")
        try:
            snow.cmd("quit")
        except (ConnectionError, OSError):
            pass
    finally:
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        logf.close()
        serial = ""
        if os.path.exists(serial_log):  # complete once the emulator has exited
            with open(serial_log, "rb") as f:
                serial = f.read().decode("latin-1")
        shutil.rmtree(tmpdir, ignore_errors=True)

    print("---- screen text (mactext_chars) ----")
    print("\n".join(l for l in text if l.strip()) or "(empty)")
    print("---- regs:", " ".join(regs.split()[:20]))
    failures += screen_failures
    if bad is not None:
        print(f"pixel check: {bad} of {ROWS * COLS} cells differ from the shadow text"
              f" (sample {sample} of {max(1, a.samples)})")
        black = sum(bin(b).count("1") for b in fb)
        print(f"frame buffer: {black} black pixels")
    if serial:
        print("---- serial (SCC) tail ----")
        print(serial[-600:])
    for e in a.serial_expect:
        if e not in serial:
            failures.append(f"expected serial output missing: {e!r}")
    for text, n in a.serial_count:
        if serial.count(text) < int(n):
            failures.append(f"{text!r} seen {serial.count(text)} times on serial, want >= {n}")
    if failures:
        print("FAIL:\n  " + "\n  ".join(failures))
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())

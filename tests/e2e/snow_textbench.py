#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Text console throughput on the emulated Mac SE (snow-headless).

Boots the zephyr-mac disk image to the shell prompt, takes a screenshot of
`textbench pattern` (fixed test screen, for pixel comparisons between
console versions), runs `textbench` and prints its chars/s results (times
are emulated: VIA timer at 783.36 kHz), and the time `help` takes to
appear.

Usage: snow_textbench.py --elf build/x/zephyr/zephyr.elf --hda build/x/zephyr/zephyr-mac.hda
       [--control 5860] [--shots DIR] [--prefix NAME] [--json FILE]
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from snow_maccon_e2e import EMU, Mac, Snow, at_prompt, nm  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--hda", required=True)
    ap.add_argument("--rom", default=os.path.join(os.environ.get("ZOM_ROM_DIR", os.path.join(EMU, "roms")),
                                                  "rom-mac_se_fdhd.bin"))
    ap.add_argument("--control", type=int, default=5860)
    ap.add_argument("--shots", default="build/logs")
    ap.add_argument("--prefix", default="textbench")
    ap.add_argument("--json")
    a = ap.parse_args()
    os.makedirs(a.shots, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="zom-tb-")
    snow_bin = os.environ.get("SNOW_HEADLESS", os.path.join(EMU, "bin", "snow-headless"))
    cmd = [snow_bin, "--rom", a.rom, "--ram-mb", "4", "--speed", "fast", "--control", str(a.control),
           "--hd-copy", "--hd", f"1={a.hda}", "--mouse", "off",
           "--serial-log", os.path.join(tmp, "serial.log")]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT,
                            env=dict(os.environ, TMPDIR=tmp))
    res = {}
    try:
        for _ in range(100):
            try:
                snow = Snow(a.control)
                break
            except OSError:
                time.sleep(0.1)
        else:
            sys.exit("snow-headless did not start")
        mac = Mac(snow, nm(a.elf, "mactext_chars"), tmp)
        if mac.wait_for(at_prompt, 90, 200) is None:
            sys.exit("no shell prompt")
        mac.cmd("waitms 1000")

        # fixed test screen
        mac.cmd("type textbench pattern")
        mac.cmd("key return")
        if mac.wait_for(lambda s: any("PATTERN DONE" in l for l in s), 30, 100) is None:
            sys.exit("pattern did not finish")
        mac.cmd("waitms 200")
        mac.shot(os.path.join(a.shots, f"{a.prefix}-pattern.png"))
        res["pattern_hash"] = mac.cmd("screen-hash").strip()
        mac.wait_for(at_prompt, 20, 200)

        # `help` (shell output, scrolls)
        mac.cmd("type clear")
        mac.cmd("key return")
        mac.wait_for(at_prompt, 20, 100)
        mac.cmd("type help")
        mac.cmd("key return")
        t0 = mac.now()
        dt = mac.wait_for(lambda s: at_prompt(s) and "reboot" in "\n".join(s), 30, 20)
        res["shell_help_s"] = dt and round(dt, 3)

        # throughput
        mac.cmd("type textbench")
        mac.cmd("key return")
        mac.cmd("waitms 2000")
        scr = None
        dt = mac.wait_for(lambda s: at_prompt(s) and "textbench grid" in "\n".join(s), 300, 500)
        if dt is None:
            sys.exit("textbench did not finish")
        for l in mac.screen():
            m = re.match(r"textbench raw\s+(\d+) chars/s lines, (\d+) us/scroll .*cpu (\d+)%", l)
            if m:
                res["raw_lines"], res["raw_scroll_us"], res["cpu_free_pct"] = map(int, m.groups())
                print(l)
            m = re.match(r"textbench (\w+)\s+(\d+) chars\s+(\d+) ms\s+(\d+) chars/s", l)
            if m:
                res[m.group(1)] = int(m.group(4))
                print(l)
        mac.shot(os.path.join(a.shots, f"{a.prefix}-results.png"))
        print(json.dumps(res))
        if a.json:
            with open(a.json, "w") as f:
                json.dump(res, f, indent=1)
        return 0
    finally:
        try:
            snow.cmd("quit")
        except Exception:
            pass
        proc.terminate()
        proc.wait(10)


if __name__ == "__main__":
    sys.exit(main())

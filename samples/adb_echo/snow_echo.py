#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Mouse part of the samples/adb_echo test in snow-headless.

Boots the disk image of the sample on the emulated Mac SE and runs the mouse
commands of snow-headless from a script, each step without a pause between
its commands: move, click, button held (mousedown), moves while it is held,
keys while it is held, release (mouseup), and moves of up to 1000 counts in
every direction. After each step the script dumps the struct adb_echo_mouse
of the sample (found by its symbol in the ELF file): the sums of the
movement that the ADB mouse driver reported, the movement while the button
was down, the button edges and the number of reports.

Checked per step: the reported counts equal the counts of the commands, the
movement of a drag is all reported between the press and the release, the
button changes only when a command says so, and every mouse event of the
runner arrives as one report (so none carries more than 31 counts).

Usage: snow_echo.py --elf build/x/zephyr/zephyr.elf --hda build/x/zephyr/zephyr-mac.hda
       [--out DIR] [--logs DIR]
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.environ.get("ZEPHYR_ON_MAC", os.path.join(HERE, "..", ".."))
EMU = os.path.join(ROOT, "emu")

HW_HZ = 783360  # CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC
# struct adb_echo_mouse in src/main.c
FIELDS = ("x", "y", "drag_x", "drag_y", "reports", "presses", "releases", "max_step",
          "burst_cyc", "last_cyc", "burst_reports", "btn")
FORMAT = ">iiiiIIIIIIII"
STEP_MAX = 31  # counts per axis in one report of Snow's ADB mouse


def step(name, cmds, x=0, y=0, drag=(0, 0), presses=0, releases=0, btn=0, reports=None):
    """One step: commands, then the expected change of the state and the button after it."""
    return dict(name=name, cmds=cmds.split("; "), x=x, y=y, drag_x=drag[0], drag_y=drag[1],
                presses=presses, releases=releases, btn=btn, reports=reports)


def parts(dx, dy):
    """Number of mouse events that the runner makes of one move."""
    return max(1, -(-max(abs(dx), abs(dy)) // STEP_MAX))


def move(name, dx, dy):
    return step(name, f"mouse {dx} {dy}", x=dx, y=dy, reports=parts(dx, dy))


STEPS = [
    # the commands that existed before
    move("move", 20, 10),
    step("click", "click", presses=1, releases=1, reports=2),
    # button held: down, nothing for two seconds, moves, keys, up
    step("down", "mousedown", presses=1, btn=1, reports=1),
    step("held", "wait 2", btn=1, reports=0),
    step("held_move", "mouse 20 10", x=20, y=10, drag=(20, 10), btn=1, reports=1),
    step("held_move_back", "mouse -7 -3", x=-7, y=-3, drag=(-7, -3), btn=1, reports=1),
    step("held_keys", "key a; type bc", btn=1, reports=0),
    step("up", "mouseup", releases=1, reports=1),
    step("down_up", "mousedown; mouseup", presses=1, releases=1, reports=2),
    # large moves, one command each
    move("one_report", STEP_MAX, -STEP_MAX),
    move("two_reports", STEP_MAX + 1, 0),
    move("right_200", 200, 0),
    move("left_200", -200, 0),
    move("down_200", 0, 200),
    move("up_200", 0, -200),
    move("diagonal", 300, -150),
    move("far", 1000, -1000),
    move("far_back", -1000, 1000),
    # drags: all of the movement between the press and the release
    step("drag_small", "mousedown; mouse 5 5; mouseup", x=5, y=5, drag=(5, 5),
         presses=1, releases=1, reports=3),
    step("drag_two_moves", "mousedown; mouse 20 0; mouse 20 0; mouseup", x=40, drag=(40, 0),
         presses=1, releases=1, reports=4),
    step("drag_200", "mousedown; mouse 200 100; mouseup", x=200, y=100, drag=(200, 100),
         presses=1, releases=1, reports=2 + parts(200, 100)),
    step("drag_and_back", "mouse 10 0; mousedown; mouse -310 40; mouseup; mouse 300 -40",
         x=0, y=0, drag=(-310, 40), presses=1, releases=1, reports=1 + 1 + 10 + 1 + 10),
    # what ends a hold besides mouseup
    step("release_all", "mousedown; release-all", presses=1, releases=1, reports=2),
    step("click_ends_hold", "mousedown; click", presses=1, releases=1, reports=2),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--hda", required=True)
    ap.add_argument("--out", default=os.path.join(os.environ.get("TMPDIR", "/tmp"), "adb-snow"))
    ap.add_argument("--logs", default=os.environ.get("ZOM_LOGS", os.path.join(ROOT, "build", "logs")))
    ap.add_argument("--rom", default=os.path.join(os.environ.get("ZOM_ROM_DIR", os.path.join(EMU, "roms")),
                                                  "rom-mac_se_fdhd.bin"))
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    os.makedirs(a.logs, exist_ok=True)

    nm = subprocess.run(["m68k-zephyr-elf-nm", a.elf], capture_output=True, text=True, check=True).stdout
    addr = [int(line.split()[0], 16) for line in nm.splitlines() if line.endswith(" adb_echo_mouse")]
    if not addr:
        sys.exit("no symbol adb_echo_mouse in " + a.elf)

    tmp = tempfile.mkdtemp(prefix="zom-echo-", dir=os.environ.get("TMPDIR", "/tmp"))
    dump = f"dump {addr[0]:x} {struct.calcsize(FORMAT)} {tmp}/state-%d.bin"
    lines = ["wait-serial a 60 ADB-ECHO-READY", "wait 1", dump % 0]
    for i, st in enumerate(STEPS):
        lines += st["cmds"] + ["wait 1", dump % (i + 1)]
    script = os.path.join(a.out, "echo-mouse.snow")
    with open(script, "w") as f:
        f.write("\n".join(lines) + "\n")

    serial_log = os.path.join(a.logs, "adb-snow-mouse-serial.log")
    if os.path.exists(serial_log):
        os.remove(serial_log)
    snow_bin = os.environ.get("SNOW_HEADLESS", os.path.join(EMU, "bin", "snow-headless"))
    cmd = [snow_bin, "--rom", a.rom, "--ram-mb", "4", "--speed", "fast", "--hd-copy",
           "--hd", f"1={a.hda}", "--serial-log", serial_log, "--mouse", "relative",
           "--script", script, "--exit-after-script", "--timeout", "600"]
    with open(os.path.join(a.logs, "adb-snow-mouse-run.log"), "w") as log:
        rc = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, timeout=300,
                            env=dict(os.environ, TMPDIR=tmp)).returncode

    results = []

    def ok(name, cond, detail=""):
        results.append((name, bool(cond)))
        print(f"[{'PASS' if cond else 'FAIL'}] {name} {detail}", flush=True)

    # a command that the runner does not know or that fails sets exit code 1
    ok("script", rc == 0, f"snow-headless exit code {rc}")

    states = []
    for i in range(len(STEPS) + 1):
        try:
            with open(f"{tmp}/state-{i}.bin", "rb") as f:
                states.append(dict(zip(FIELDS, struct.unpack(FORMAT, f.read()))))
        except (OSError, struct.error):
            break
    shutil.rmtree(tmp, ignore_errors=True)
    ok("boot", states and not any(states[0][k] for k in ("x", "y", "reports", "presses", "btn")),
       f"state before the first command: {states[0] if states else 'no dump'}")

    period = None
    for st, before, after in zip(STEPS, states, states[1:]):
        got = {k: after[k] - before[k] for k in ("x", "y", "drag_x", "drag_y", "presses", "releases",
                                               "reports")}
        got["btn"] = after["btn"]
        want = {k: st[k] for k in got if st[k] is not None}
        ok(st["name"], all(got[k] == v for k, v in want.items()),
           f"`{'; '.join(st['cmds'])}`: {got}" + ("" if got == want else f", expected {want}"))
        if st["name"] == "far" and after["burst_reports"] > 1:
            period = (((after["last_cyc"] - after["burst_cyc"]) & 0xFFFFFFFF) * 1000 / HW_HZ
                      / (after["burst_reports"] - 1))
    ok("steps", len(states) == len(STEPS) + 1, f"{len(states) - 1} of {len(STEPS)} steps have a dump")
    if states:
        ok("max_step", 0 < states[-1]["max_step"] <= STEP_MAX,
           f"largest movement in one report: {states[-1]['max_step']} counts")
    if period is not None:
        print(f"[INFO] `mouse 1000 -1000`: one report every {period:.1f} ms", flush=True)

    # keys typed while the button is held arrive, and the button stays down (step held_keys)
    try:
        with open(serial_log, errors="replace") as f:
            serial = re.sub(r"\[mouse [^\]]*\]", "", f.read())
    except OSError:
        serial = ""
    ok("held_keys_echo", "abc" in serial.split("ADB-ECHO-READY")[-1], "the echo of `key a`, `type bc`")

    failed = [n for n, r in results if not r]
    print(f"snow_echo.py: {len(results) - len(failed)}/{len(results)} passed"
          + (f", FAILED: {' '.join(failed)}" if failed else "")
          + f" (serial: {serial_log})", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

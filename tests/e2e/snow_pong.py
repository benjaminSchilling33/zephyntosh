#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""End-to-end test of `zpong` (two-player Pong with a Zephyr kite) in snow-headless.

Boots the app/zephyr-mac disk image on the emulated Mac SE, types `zpong` in the
shell on the Mac screen and plays on the emulated ADB keyboard (held keys =
keydown/keyup). Game state is read from the ELF symbol zpong_game, screen
text from mactext_chars, pixels from the frame buffer.

Part A, `zpong`, two players on the keyboard:
  start     `zpong` takes over the screen (labels, "first to 11")
  paddles   W + Down held together: left paddle to the top, right to the
            bottom; stop on key-up; S + Up held while the kite flies
  serve     Space serves, the kite moves
  pause     P freezes the kite and shows "Paused", P resumes
  point     nobody moves: the kite passes a paddle -> 1 point, READY
  fb_*      frame buffer = walls + net + paddles at the game-state positions
            + the kite, nothing else (XOR erase leaves no trails)
  quit      Q -> shell prompt, screen restored, keyboard back to the shell,
            frame rate from the stats line on the serial console
Part B, `zpong demo` (the computer plays both sides): a rally of >= 4 hits
  (speed-up), frame buffer check at speed, points scored, Esc quits; then
  `zpong` again and Cmd-Q quits.

Screenshots (<shots>): pong-1.png (serve, both paddles moving), pong-2.png
(demo rally), pong-point.png, pong-quit.png.

The control port costs ~100 ms of emulated time per command at "fast" (the
guest keeps running), so timing-sensitive steps switch to "speed video".

Usage: snow_pong.py --elf build/x/zephyr/zephyr.elf --hda build/x/zephyr/zephyr-mac.hda
       [--shots DIR] [--logs DIR] [--control PORT] [--no-dayna] [--min-fps 29]
"""
import argparse
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.environ.get("ZEPHYR_ON_MAC", os.path.join(HERE, "..", ".."))
EMU = os.path.join(ROOT, "emu")
sys.path.insert(0, os.path.join(EMU, "scripts"))
from snowctl import Snow  # noqa: E402

ROWS, COLS = 34, 85
CPU_HZ = 7833600
FB, STRIDE, FB_H = 0x3FA700, 64, 342

# <mac/pong.h>
TOP, BOTTOM, PADDLE_H, KITE = 40, 338, 40, 16
PADDLE_X = (16, 488)
READY, PLAY, PAUSED, OVER = range(4)
NET_BYTE = 31
MSG_ROWS = (9, 11)  # mactext rows used for messages


def nm(elf):
    out = subprocess.run(["m68k-zephyr-elf-nm", elf], capture_output=True, text=True,
                         check=True).stdout
    syms = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) == 3:
            syms[p[2]] = int(p[0], 16)
    return syms


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Mac:
    def __init__(self, snow, syms, tmp):
        self.s = snow
        self.syms = syms
        self.tmp = tmp

    def cmd(self, c):
        r = self.s.cmd(c)
        if r.startswith("error:"):
            raise RuntimeError(f"{c}: {r}")
        return r

    def now(self):
        for tok in self.cmd("info").split():
            if tok.startswith("cycles="):
                return int(tok[7:]) / CPU_HZ
        raise RuntimeError("no cycles in info")

    def mem(self, addr, n):
        f = os.path.join(self.tmp, "mem.bin")
        self.cmd(f"dump {addr:x} {n} {f}")
        return open(f, "rb").read()

    def screen(self):
        b = self.mem(self.syms["mactext_chars"], ROWS * COLS)
        return [b[r * COLS:(r + 1) * COLS].decode("latin-1").rstrip(" \0") for r in range(ROWS)]

    def text(self):
        return "\n".join(self.screen())

    def game(self):
        b = self.mem(self.syms["zpong_game"], 40)
        kx, ky, vx, vy, speed, p0, p1, s0, s1, st, sd, ls, win, rally, rng, frames = \
            struct.unpack(">iiiiihhBBBbbbHII", b)
        return dict(kx=kx >> 8, ky=ky >> 8, vx=vx, vy=vy, speed=speed, py=(p0, p1),
                    score=(s0, s1), state=st, last_scorer=ls, winner=win, rally=rally,
                    frames=frames)

    def wait_for(self, pred, timeout, step_ms=200):
        t0 = self.now()
        while True:
            v = pred()
            if v:
                return v
            if self.now() - t0 > timeout:
                return None
            self.cmd(f"waitms {step_ms}")

    def shot(self, path):
        self.cmd(f"screenshot {path}")


def at_prompt(scr):
    rows = [i for i, l in enumerate(scr) if l.startswith("mac:~$")]
    return bool(rows) and scr[rows[-1]].strip() == "mac:~$"


def expected_field(g):
    """Expected frame-buffer bytes of rows TOP-3..BOTTOM+3 without the kite."""
    exp = {}
    for y in range(TOP - 3, BOTTOM + 3):
        row = bytearray(STRIDE)
        if y in (TOP - 3, TOP - 2, BOTTOM + 1, BOTTOM + 2):
            row[:] = b"\xff" * STRIDE
        elif TOP <= y < BOTTOM:
            if (y - TOP) % 12 < 6:
                row[NET_BYTE] |= 0x01
                row[NET_BYTE + 1] |= 0x80
            for i in range(2):
                if g["py"][i] <= y < g["py"][i] + PADDLE_H:
                    row[PADDLE_X[i] // 8] = 0xFF
        exp[y] = bytes(row)
    return exp


def fb_check(mac):
    """Compare the field with the game state; the kite box and text rows are skipped.

    The guest is stopped for the snapshot, so state and pixels belong together
    (unless it stopped in the middle of drawing a frame: the caller retries).
    """
    mac.cmd("stop")
    try:
        g = mac.game()
        fb = mac.mem(FB, STRIDE * FB_H)
    finally:
        mac.cmd("run")
    exp = expected_field(g)
    text_rows = set()
    if g["state"] != PLAY:
        for r in MSG_ROWS:
            text_rows.update(range(1 + r * 10, 1 + (r + 1) * 10))
    kb0, kb1 = (g["kx"] >> 3), (g["kx"] >> 3) + 2
    bad = []
    for y, row in exp.items():
        if y in text_rows:
            continue
        got = fb[y * STRIDE:(y + 1) * STRIDE]
        for b in range(STRIDE):
            if g["ky"] <= y < g["ky"] + KITE and kb0 <= b <= kb1:
                continue
            if got[b] != row[b]:
                bad.append((y, b, got[b], row[b]))
    # the kite itself: some black pixels inside its box
    kite_px = 0
    for y in range(g["ky"], g["ky"] + KITE):
        for b in range(max(kb0, 0), min(kb1, STRIDE - 1) + 1):
            kite_px += bin(fb[y * STRIDE + b] ^ exp.get(y, bytes(STRIDE))[b]).count("1")
    return bad, kite_px, g


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--hda", required=True)
    ap.add_argument("--shots", default=os.path.join(ROOT, "docs", "screenshots"))
    ap.add_argument("--logs", default=os.environ.get("ZOM_LOGS", os.path.join(ROOT, "build", "logs")))
    ap.add_argument("--rom", default=os.path.join(os.environ.get("ZOM_ROM_DIR", os.path.join(EMU, "roms")),
                                                  "rom-mac_se_fdhd.bin"))
    ap.add_argument("--control", type=int, default=0, help="snow control port (0 = free port)")
    ap.add_argument("--no-dayna", action="store_true", help="no DaynaPORT (faster emulation)")
    ap.add_argument("--min-fps", type=float, default=29.0)
    ap.add_argument("--boot-timeout", type=float, default=90)
    a = ap.parse_args()

    os.makedirs(a.shots, exist_ok=True)
    os.makedirs(a.logs, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="zom-pong-", dir=os.environ.get("TMPDIR", "/tmp"))
    results = []
    proc = None
    serial_log = os.path.join(a.logs, "pong-serial.log")

    def ok(name, cond, detail=""):
        results.append((name, bool(cond)))
        print(f"[{'PASS' if cond else 'FAIL'}] {name} {detail}", flush=True)
        return cond

    try:
        ctl = a.control or free_port()
        snow_bin = os.environ.get("SNOW_HEADLESS", os.path.join(EMU, "bin", "snow-headless"))
        cmd = [snow_bin, "--rom", a.rom, "--ram-mb", "4", "--speed", "fast", "--control", str(ctl),
               "--hd-copy", "--hd", f"1={a.hda}", "--serial-log", serial_log, "--mouse", "off"]
        if not a.no_dayna:
            cmd += ["--daynaport", "4", "--net", "nat"]
        sl = open(os.path.join(a.logs, "pong-snow.log"), "w")
        proc = subprocess.Popen(cmd, stdout=sl, stderr=subprocess.STDOUT, env=dict(os.environ, TMPDIR=tmp))
        for _ in range(100):
            try:
                # no command takes long: a guest left stopped (keys and waits
                # then never finish) fails the test instead of hanging it
                snow = Snow(ctl, timeout=120)
                break
            except OSError:
                time.sleep(0.1)
        else:
            sys.exit("snow-headless did not start")
        mac = Mac(snow, nm(a.elf), tmp)
        shot = lambda name: mac.shot(os.path.join(a.shots, f"{name}.png"))

        def type_line(line):
            mac.cmd(f"type {line}")
            mac.cmd("key return")
            mac.cmd("waitms 300")

        def start():
            type_line("zpong")
            return mac.wait_for(lambda: "first to 11 wins" in mac.text() and
                                "P1  W/S" in mac.text(), 10)

        def back_at_shell():
            return mac.wait_for(lambda: at_prompt(mac.screen()) and "zpong: " in mac.text(), 10)

        # boot
        if not ok("boot", mac.wait_for(lambda: at_prompt(mac.screen()), a.boot_timeout),
                  "shell prompt"):
            shot("pong-boot-fail")
            return 1
        type_line("help")
        ok("help", mac.wait_for(lambda: "zpong" in mac.text(), 10), "help lists zpong")
        type_line("clear")

        def stats_from_log(tag):
            mac.cmd("waitms 200")
            log = open(serial_log, errors="replace").read()
            m = re.findall(r"zpong: (\d+) frames in (\d+) ms = ([\d.]+) fps, (\d+) late, "
                           r"(\d+) us/frame avg, (\d+) max, score (\d+):(\d+)", log)
            if not m:
                return ok(f"fps_{tag}", False, "no stats line in the serial log")
            frames, ms, fps, late, avg, mx, s0, s1 = m[-1]
            return ok(f"fps_{tag}", float(fps) >= a.min_fps,
                      f"{fps} fps ({frames} frames / {ms} ms emulated), {late} late periods, "
                      f"busy {avg} us/frame avg ({int(avg) / 333.33:.1f}% of 33.3 ms), {mx} us max, "
                      f"score {s0}:{s1}")

        def fb_ok(name, extra=""):
            for _ in range(3):  # may have stopped in the middle of a frame
                bad, kite_px, g = fb_check(mac)
                if not bad and kite_px > 20:
                    break
                mac.cmd("waitms 11")
            return ok(name, not bad and kite_px > 20,
                      f"{len(bad)} wrong bytes {bad[:4]}, kite {kite_px} px at "
                      f"{g['kx']},{g['ky']} {extra}"), g

        # ---- part A: two players on the keyboard ----
        if not ok("start", start(), "`zpong` owns the screen"):
            shot("pong-start-fail")
            return 1
        g = mac.game()
        ok("ready", g["state"] == READY and g["score"] == (0, 0), str(g))
        # control-port commands cost emulated time; real time keeps it small
        mac.cmd("speed video")
        fb_ok("fb_start")

        # both players hold a key at the same time
        mac.cmd("keydown w")
        mac.cmd("keydown down")
        mac.cmd("waitms 1800")
        g = mac.game()
        ok("paddles_hold", g["py"] == (TOP, BOTTOM - PADDLE_H), f"py={g['py']} after W + Down held")
        mac.cmd("keyup w")
        mac.cmd("keyup down")
        mac.cmd("waitms 100")
        g1 = mac.game()
        mac.cmd("waitms 300")
        ok("paddles_release", mac.game()["py"] == g1["py"], "paddles stop on key-up")

        # serve; then left down (S) and right up (Up) held while the kite flies
        mac.cmd("key space")
        g1 = mac.game()
        mac.cmd("keydown s")
        mac.cmd("keydown up")
        mac.cmd("waitms 150")
        shot("pong-1")
        g2 = mac.game()
        mac.cmd("keyup s")
        mac.cmd("keyup up")
        ok("serve", g1["state"] == PLAY and g2["state"] == PLAY and g2["kx"] != g1["kx"],
           f"kite x {g1['kx']} -> {g2['kx']}, vx={g2['vx'] / 256:.2f} px/frame")
        ok("paddles_move", g2["py"][0] > TOP and g2["py"][1] < BOTTOM - PADDLE_H,
           f"py {g1['py']} -> {g2['py']} (S + Up held)")

        # pause / resume while the kite is in flight
        mac.cmd("key p")
        g1 = mac.game()
        mac.cmd("waitms 300")
        g2 = mac.game()
        ok("pause", g1["state"] == PAUSED and (g1["kx"], g1["ky"]) == (g2["kx"], g2["ky"]) and
           "Paused" in mac.text(), f"state {g1['state']}, kite {g1['kx']},{g1['ky']}")
        fb_ok("fb_paused")
        mac.cmd("key p")
        mac.cmd("waitms 100")
        g3 = mac.game()
        ok("resume", g3["frames"] > g2["frames"] and "Paused" not in mac.text(),
           f"game frames {g2['frames']} -> {g3['frames']}, state {g3['state']}")
        fb_ok("fb_resumed", "(message cleared, net intact)")

        # a point: nobody moves, the kite passes a paddle
        mac.cmd("speed fast")
        t0 = mac.now()
        pt = mac.wait_for(lambda: (lambda g: sum(g["score"]) >= 1 and g)(mac.game()), 30, 100)
        ok("point", pt and pt["state"] == READY and sum(pt["score"]) == 1 and
           f"Point for player {pt['last_scorer'] + 1}" in mac.text(),
           f"score {pt and pt['score']} after {mac.now() - t0:.1f} s")
        fb_ok("fb_point", "(score drawn, no kite trails)")
        shot("pong-point")
        mac.cmd("key space")
        mac.cmd("waitms 2000")

        # quit with Q
        mac.cmd("key q")
        ok("quit_q", back_at_shell(), "Q -> shell prompt")
        shot("pong-quit")
        scr = mac.text()
        ok("screen_restored", "P1  W/S" not in scr and "first to 11" not in scr)
        stats_from_log("2p")
        type_line("kernel uptime")
        ok("shell_keys", mac.wait_for(lambda: "Uptime" in mac.text(), 10), "keyboard back to the shell")

        # ---- part B: `zpong demo` (computer vs computer): rallies, speed-up ----
        type_line("clear")
        type_line("zpong demo")
        ok("demo_start", mac.wait_for(lambda: "P1  W/S" in mac.text(), 10))
        t0, best, top = mac.now(), 0, 0
        while mac.now() - t0 < 60:
            g = mac.game()
            best = max(best, g["rally"])
            top = max(top, g["speed"])
            if best >= 4 and g["state"] == PLAY and abs(g["kx"] - 248) < 150:
                break
            mac.cmd("waitms 300")
        ok("demo_rally", best >= 4 and top > 5 * 256,
           f"{best} paddle hits in one rally, top speed {top / 256:.2f} px/frame (serve 5.00), "
           f"score {g['score']}")
        mac.cmd("speed video")
        _, g = fb_ok("fb_demo", "(fast kite, paddles moving)")
        shot("pong-2")
        mac.cmd("speed fast")
        mac.cmd("wait 20")
        g = mac.game()
        ok("demo_scores", sum(g["score"]) >= 1, f"score {g['score']} after a minute")
        mac.cmd("key esc")
        ok("quit_esc", back_at_shell(), "Esc -> shell prompt")
        stats_from_log("demo")

        # Cmd-Q
        type_line("clear")
        ok("start3", start())
        mac.cmd("key cmd+q")
        ok("quit_cmdq", back_at_shell(), "Cmd-Q -> shell prompt")
        return 0 if all(r[1] for r in results) else 1
    finally:
        if proc:
            try:
                Snow(ctl).cmd("quit 0")
            except Exception:
                pass
            try:
                proc.wait(5)
            except subprocess.TimeoutExpired:
                proc.kill()
        n_ok = sum(1 for r in results if r[1])
        print(f"{n_ok}/{len(results)} checks passed")


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""End-to-end test of `zsnake` (snake with kites to eat) in snow-headless.

Boots the app/zephyr-mac disk image on the emulated Mac SE, types `zsnake` in
the shell on the Mac screen and plays on the emulated ADB keyboard. Game
state is read from the ELF symbol zsnake_game (struct snake, <mac/snake.h>),
screen text from mactext_chars, pixels from the frame buffer.

Part A, `zsnake seed 42` (repeatable food):
  start      the title message, status line, snake of 4 in the middle
  steer      Up starts the game heading up
  double tap Left+Down pressed within one step: two consecutive turns
  reversal   Up while heading down is ignored
  eat        the test steers to the food (from the game state): score, growth
  pause      P freezes the snake and shows "Paused", Space resumes
  crash      straight into a wall: game over text, crashed head
  again      Space: a new game, best score kept
  fb_*       frame buffer = border + every cell drawn from the game state
             (head sprite and direction, body, food, star), nothing else
  quit_q     Q -> shell prompt, screen restored, keyboard back to the shell,
             step rate and step cost from the stats line on the serial console
Part B, `zsnake demo`: the autopilot eats (length, speed-up), frame buffer
  checks at speed, Esc quits.
Part C, `zsnake wrap`: dashed border, the snake leaves on the right and comes
  back on the left; Cmd-Q quits.

Screenshots (<shots>): snake-play.png, snake-demo.png, snake-over.png,
snake-wrap.png.

Usage: snow_snake.py --elf build/x/zephyr/zephyr.elf --hda build/x/zephyr/zephyr-mac.hda
       [--shots DIR] [--logs DIR] [--control PORT] [--no-dayna] [--tag NAME]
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

# <mac/snake.h>, snake_draw.h
MAX_W, MAX_H = 62, 39
MAX_CELLS = MAX_W * MAX_H
NONE = 0xFFFF
RIGHT, DOWN, LEFT, UP = range(4)
READY, PLAY, PAUSED, OVER, WON = range(5)
F_WRAP = 1
BONUS_BLINK = 20
X0_BYTE, Y0 = 1, 24
BORDER_TOP, BORDER_BOTTOM = Y0 - 3, Y0 + MAX_H * 8 + 1
MSG_ROW1, MSG_ROW2 = 9, 11
MSG_R0, MSG_R1 = (1 + MSG_ROW1 * 10 - Y0) // 8, (1 + (MSG_ROW2 + 1) * 10 - 1 - Y0) // 8
DIRNAME = "RDLU"
STEP = {RIGHT: (1, 0), DOWN: (0, 1), LEFT: (-1, 0), UP: (0, -1)}

SNAKE_FMT = ">BBBBBBBB" + "H" * 10 + "IIIII"
SNAKE_HDR = struct.calcsize(SNAKE_FMT)  # 48
SNAKE_SIZE = SNAKE_HDR + 2 * MAX_CELLS + (MAX_CELLS + 7) // 8


def nm(elf):
    out = subprocess.run(["m68k-zephyr-elf-nm", "-S", elf], capture_output=True, text=True,
                         check=True).stdout
    syms = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) >= 3:
            syms[p[-1]] = int(p[0], 16)
    return syms


def load_sprites():
    """The ASCII art of snake_draw.c (head/dead rotated like sd_init())."""
    src = open(os.path.join(ROOT, "modules", "mac-classic", "subsys", "games", "snake",
                            "snake_draw.c")).read()
    art = {}
    for name, body in re.findall(r"static const char \*const (\w+)_art\[8\] = \{(.*?)\};", src, re.S):
        rows = re.findall(r'"([.#]{8})"', body)
        assert len(rows) == 8, name
        art[name] = [[1 if ch == "#" else 0 for ch in r] for r in rows]

    def to_bytes(m):
        return bytes(sum(m[r][c] << (7 - c) for c in range(8)) for r in range(8))

    def rots(m):
        out = {RIGHT: m}
        out[DOWN] = [[m[7 - c][r] for c in range(8)] for r in range(8)]
        out[LEFT] = [[m[r][7 - c] for c in range(8)] for r in range(8)]
        out[UP] = [[m[c][7 - r] for c in range(8)] for r in range(8)]
        return {d: to_bytes(v) for d, v in out.items()}

    spr = {"empty": bytes(8), "body": to_bytes(art["body"]), "food": to_bytes(art["food"]),
           "bonus": to_bytes(art["bonus"])}
    for d, b in rots(art["head"]).items():
        spr[("head", d)] = b
    for d, b in rots(art["dead"]).items():
        spr[("dead", d)] = b
    return spr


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

    def game(self, full=False):
        b = self.mem(self.syms["zsnake_game"], SNAKE_SIZE if full else SNAKE_HDR)
        v = struct.unpack(SNAKE_FMT, b[:SNAKE_HDR])
        g = dict(w=v[0], h=v[1], state=v[2], flags=v[3], dir=v[4], nq=v[5], len=v[8],
                 head_i=v[9], grow=v[10], food=v[11], bonus=v[12], bonus_left=v[13],
                 prev_head=v[14], freed=v[15], eaten=v[16], ticks=v[17], score=v[18],
                 high=v[19], steps=v[20])
        if full:
            ring = struct.unpack(f">{MAX_CELLS}H", b[SNAKE_HDR:SNAKE_HDR + 2 * MAX_CELLS])
            g["body"] = [ring[(g["head_i"] - i) % MAX_CELLS] for i in range(g["len"])]
        # head position (body[head_i]) needs the ring entry
        else:
            off = self.syms["zsnake_game"] + SNAKE_HDR + 2 * g["head_i"]
            g["head"] = struct.unpack(">H", self.mem(off, 2))[0]
        if full:
            g["head"] = g["body"][0]
        g["hx"], g["hy"] = g["head"] % MAX_W, g["head"] // MAX_W
        return g

    def stats(self):
        b = self.mem(self.syms["zsnake_stats"], 44)
        k = ("steps", "wakes", "ticks", "late", "ms", "busy_cyc", "step_cyc", "max_cyc", "games",
             "logic_cyc", "draw_cyc")
        return dict(zip(k, struct.unpack(">11I", b)))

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


def expected_screen(g, spr):
    """Expected frame-buffer rows BORDER_TOP..BORDER_BOTTOM+1 from the game state."""
    wrap = bool(g["flags"] & F_WRAP)
    hb = 0xCC if wrap else 0xFF
    occ = set(g["body"])
    head = g["body"][0]
    bonus_vis = g["bonus"] != NONE and (g["bonus_left"] > BONUS_BLINK or g["bonus_left"] & 2)
    exp = {}
    for y in (BORDER_TOP, BORDER_TOP + 1, BORDER_BOTTOM, BORDER_BOTTOM + 1):
        exp[y] = bytes([0x07 & hb]) + bytes([hb]) * (STRIDE - 2) + bytes([0xE0 & hb])
    cells = {}
    for c in range(MAX_CELLS):
        if c == head:
            k = ("dead" if g["state"] == OVER else "head", g["dir"])
        elif c in occ:
            k = "body"
        elif c == g["food"]:
            k = "food"
        elif c == g["bonus"] and bonus_vis:
            k = "bonus"
        else:
            continue
        cells[c] = spr[k]
    for y in range(BORDER_TOP + 2, BORDER_BOTTOM):
        row = bytearray(STRIDE)
        if not wrap or ((y - BORDER_TOP) & 2) == 0:
            row[0] = 0x06
            row[STRIDE - 1] = 0x60
        if Y0 <= y < Y0 + MAX_H * 8:
            cy, r = (y - Y0) // 8, (y - Y0) % 8
            for cx in range(MAX_W):
                s = cells.get(cy * MAX_W + cx)
                if s:
                    row[X0_BYTE + cx] = s[r]
        exp[y] = bytes(row)
    return exp


def fb_check(mac, spr, stopped=False):
    """Frame buffer vs game state (guest stopped: state and pixels belong together)."""
    if not stopped:
        mac.cmd("stop")
    try:
        g = mac.game(full=True)
        fb = mac.mem(FB, STRIDE * FB_H)
    finally:
        if not stopped:
            mac.cmd("run")
    exp = expected_screen(g, spr)
    skip = set()
    if g["state"] != PLAY:  # message text over the field
        skip = set(range(Y0 + MSG_R0 * 8, Y0 + (MSG_R1 + 1) * 8))
    bad = []
    for y, row in exp.items():
        if y in skip:
            continue
        got = fb[y * STRIDE:(y + 1) * STRIDE]
        for b in range(STRIDE):
            if got[b] != row[b]:
                bad.append((y, b, got[b], row[b]))
    return bad, g


def body_dirs(g):
    """Directions of the moves that built the body, oldest first."""
    cells = g["body"][::-1]
    out = []
    for a, b in zip(cells, cells[1:]):
        dx, dy = b % MAX_W - a % MAX_W, b // MAX_W - a // MAX_W
        if abs(dx) > 1:
            dx = -1 if dx > 0 else 1  # wrapped
        if abs(dy) > 1:
            dy = -1 if dy > 0 else 1
        out.append({(1, 0): RIGHT, (0, 1): DOWN, (-1, 0): LEFT, (0, -1): UP}[(dx, dy)])
    return out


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
    ap.add_argument("--tag", default="snake", help="log file prefix")
    ap.add_argument("--boot-timeout", type=float, default=120)
    a = ap.parse_args()

    os.makedirs(a.shots, exist_ok=True)
    os.makedirs(a.logs, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="zom-snake-", dir=os.environ.get("TMPDIR", "/tmp"))
    results = []
    proc = None
    serial_log = os.path.join(a.logs, f"{a.tag}-serial.log")
    spr = load_sprites()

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
        sl = open(os.path.join(a.logs, f"{a.tag}-snow.log"), "w")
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

        def start(args=""):
            type_line(f"zsnake {args}".strip())
            return mac.wait_for(lambda: "Arrows/WASD steer" in mac.text() and
                                "starts" in mac.text(), 10)

        def back_at_shell():
            return mac.wait_for(lambda: at_prompt(mac.screen()) and "zsnake: score" in mac.text(), 10)

        def stats_from_log(tag, min_sps=None):
            mac.cmd("waitms 300")
            log = open(serial_log, errors="replace").read()
            m = re.findall(r"zsnake: (\d+) steps in (\d+) ms = ([\d.]+) steps/s, (\d+) ticks, (\d+) late, "
                           r"(\d+) us/step avg \(logic (\d+), cells (\d+)\), (\d+) max, (\d+)% busy, score (\d+) length (\d+) "
                           r"best (\d+) games (\d+)", log)
            if not m:
                return ok(f"stats_{tag}", False, "no stats line in the serial log")
            steps, ms, sps, ticks, late, avg, logic, cells, mx, busy, score, length, best, games = m[-1]
            cond = int(steps) > 0 and (min_sps is None or float(sps) >= min_sps)
            ok(f"stats_{tag}", cond,
               f"{steps} steps in {ms} ms emulated = {sps} steps/s, {ticks} ticks, {late} late, "
               f"{avg} us/step avg (logic {logic}, cells {cells}), {mx} us max, {busy}% busy; score {score} length {length} "
               f"best {best}, {games} games")
            return dict(steps=int(steps), ms=int(ms), sps=float(sps), late=int(late), avg=int(avg),
                        logic=int(logic), cells=int(cells),
                        max=int(mx), busy=int(busy), score=int(score), length=int(length),
                        best=int(best), games=int(games))

        def fb_ok(name, extra="", stopped=False):
            for _ in range(1 if stopped else 3):  # may have stopped in the middle of a step
                bad, g = fb_check(mac, spr, stopped)
                if not bad:
                    break
                mac.cmd("waitms 7")
            return ok(name, not bad,
                      f"{len(bad)} wrong bytes {bad[:4]}, len {g['len']}, head {g['hx']},{g['hy']} "
                      f"{DIRNAME[g['dir']]}, state {g['state']} {extra}"), g

        def steer_to_food(g):
            """One steering decision towards the food: keep going while that
            brings the head closer on its axis, else turn towards the food
            (never a reversal, never past the food into a wall)."""
            fx, fy = g["food"] % MAX_W, g["food"] // MAX_W
            dx, dy = fx - g["hx"], fy - g["hy"]
            d = g["dir"]
            if d in (LEFT, RIGHT):
                if (d == RIGHT and dx > 0) or (d == LEFT and dx < 0):
                    return None
                new = DOWN if dy > 0 else UP if dy < 0 else (UP if g["hy"] > MAX_H // 2 else DOWN)
            else:
                if (d == DOWN and dy > 0) or (d == UP and dy < 0):
                    return None
                new = RIGHT if dx > 0 else LEFT if dx < 0 else (LEFT if g["hx"] > MAX_W // 2 else RIGHT)
            return new

        # boot
        if not ok("boot", mac.wait_for(lambda: at_prompt(mac.screen()), a.boot_timeout),
                  "shell prompt"):
            shot("snake-boot-fail")
            return 1
        type_line("help")
        ok("help", mac.wait_for(lambda: "zsnake" in mac.text(), 10), "help lists zsnake")
        type_line("clear")

        # ---- part A ----
        if not ok("start", start("seed 42"), "`zsnake seed 42` owns the screen"):
            shot("snake-start-fail")
            return 1
        g = mac.game()
        ok("ready", g["state"] == READY and g["len"] == 4 and g["dir"] == RIGHT and
           (g["hx"], g["hy"]) == (MAX_W // 2 + 1, MAX_H // 2) and "Score" in mac.text(), str(g))
        mac.cmd("speed video")
        fb_ok("fb_start", "(title message)")

        # Up starts the game heading up
        mac.cmd("key up")
        mac.cmd("waitms 350")
        g = mac.game()
        ok("steer_start", g["state"] == PLAY and g["dir"] == UP and g["hy"] < MAX_H // 2,
           f"state {g['state']} dir {DIRNAME[g['dir']]} head {g['hx']},{g['hy']} after Up")

        # eat: steer to the food from the game state. A control-port command
        # costs ~0.1 s of emulated time (one step), so the test stops the
        # guest at every step (breakpoint on the step function) and queues
        # the turn in zsnake_game.q, exactly like a key press would (the
        # keyboard path is covered by steer_start, double_tap, no_reversal).
        bp = mac.syms.get("snake_step.part.0", mac.syms.get("snake_step"))
        gaddr = mac.syms["zsnake_game"]

        def at_step():
            mac.cmd("wait-stop 10")
            return mac.game()

        t0 = mac.now()
        mac.cmd(f"break {bp:x}")
        for _ in range(600):
            g = at_step()
            if g["eaten"] >= 3 or g["state"] != PLAY:
                break
            d = steer_to_food(g) if g["nq"] == 0 else None
            if d is not None:
                mac.cmd(f"poke {gaddr + 5:x} 01 {d:02x}")  # nq = 1, q[0] = d
            mac.cmd("run")
        # still stopped at a step: state and screen belong together
        ok("eat", g["eaten"] >= 3 and g["score"] == 10 * g["eaten"] and
           g["len"] + g["grow"] == 4 + g["eaten"] and g["state"] == PLAY,
           f"{g['eaten']} kites eaten in {mac.now() - t0:.1f} s, score {g['score']}, "
           f"length {g['len']} (+{g['grow']})")
        _, g = fb_ok("fb_play", "(after eating)", stopped=True)
        shot("snake-play")
        ok("status", re.search(rf"Score\s+{g['score']}\b", mac.text()) and
           re.search(rf"Length\s+{g['len']}\b", mac.text()), "status line numbers")

        # Room for the next checks: 10 steps towards the middle of the
        # field (queued in the game state at the breakpoint).
        cx, cy = MAX_W // 2 - g["hx"], MAX_H // 2 - g["hy"]
        if abs(cy) * MAX_W >= abs(cx) * MAX_H:
            target, side = (DOWN if cy > 0 else UP), (RIGHT if cx > 0 else LEFT)
        else:
            target, side = (RIGHT if cx > 0 else LEFT), (DOWN if cy > 0 else UP)
        if target == g["dir"]:
            q = []
        elif target == (g["dir"] + 2) % 4:
            q = [side, target]
        else:
            q = [target]
        mac.cmd(f"poke {gaddr + 5:x} {len(q):02x} " + " ".join(f"{d:02x}" for d in (q + [0, 0])[:2]))
        mac.cmd("run")
        for i in range(10):
            g = at_step()
            if i < 9:
                mac.cmd("run")
        # remove the breakpoint while stopped, then run: with `run` first
        # the game could reach the breakpoint again before `unbreak` and
        # stay stopped (key events are ignored then, the taps never end)
        mac.cmd(f"unbreak {bp:x}")
        mac.cmd("run")
        g = mac.game()

        # double tap: two turns pressed within one step (the body is long
        # enough now to show the last moves)
        second = (g["dir"] + 2) % 4  # a U-turn: perpendicular, then back
        if g["dir"] in (LEFT, RIGHT):
            first = UP if g["hy"] > MAX_H // 2 else DOWN
        else:
            first = LEFT if g["hx"] > MAX_W // 2 else RIGHT
        names = ["right", "down", "left", "up"]
        mac.cmd(f"key {names[first]}+{names[second]}")
        mac.cmd("waitms 100")
        mac.cmd("stop")
        g = mac.game(full=True)
        mac.cmd("run")
        moves = "".join(DIRNAME[d] for d in body_dirs(g))
        pat = DIRNAME[first] + DIRNAME[second]
        ok("double_tap", pat in moves and g["dir"] == second,
           f"{names[first]}+{names[second]} in one step -> last moves {moves} (oldest first): "
           f"a U-turn in two consecutive steps")
        # reversal: the opposite key is ignored
        mac.cmd(f"key {names[(second + 2) % 4]}")
        g = mac.game()
        ok("no_reversal", g["dir"] == second and g["state"] == PLAY,
           f"dir {DIRNAME[g['dir']]} after {names[(second + 2) % 4]} (reversal ignored)")

        # pause / resume
        mac.cmd("key p")
        mac.cmd("waitms 100")
        g1 = mac.game()
        mac.cmd("waitms 400")
        g2 = mac.game()
        ok("pause", g1["state"] == PAUSED and g1["steps"] == g2["steps"] and "Paused" in mac.text(),
           f"state {g1['state']}, steps {g1['steps']} -> {g2['steps']}")
        fb_ok("fb_paused")
        mac.cmd("key space")
        mac.cmd("waitms 300")
        g3 = mac.game()
        ok("resume", g3["state"] == PLAY and g3["steps"] > g2["steps"] and "Paused" not in mac.text(),
           f"steps {g2['steps']} -> {g3['steps']}")
        fb_ok("fb_resumed", "(message cleared, cells repaired)")

        # crash: no more steering, straight into a wall (or itself)
        over = mac.wait_for(lambda: (lambda g: g["state"] == OVER and g)(mac.game()), 20, 100)
        ok("crash", over and "Game over" in mac.text() and "Space to play again, Q to quit" in mac.text(),
           f"head {over and (over['hx'], over['hy'])} dir {over and DIRNAME[over['dir']]}, "
           f"score {over and over['score']}, best {over and over['high']}")
        _, g = fb_ok("fb_over", "(crashed head)")
        shot("snake-over")
        best = g["high"]

        # play again
        mac.cmd("key space")
        mac.cmd("waitms 300")
        g = mac.game()
        st = mac.stats()
        ok("again", g["state"] == PLAY and g["score"] == 0 and g["len"] == 4 and g["high"] == best and
           st["games"] == 2, f"len {g['len']} score {g['score']} best {g['high']} games {st['games']}")
        fb_ok("fb_again", "(field redrawn)")
        mac.cmd("speed fast")

        # quit with Q
        mac.cmd("key q")
        ok("quit_q", back_at_shell(), "Q -> shell prompt")
        scr = mac.text()
        ok("screen_restored", "Arrows/WASD" not in scr and "Score" not in scr)
        stats_from_log("play")
        type_line("kernel uptime")
        ok("shell_keys", mac.wait_for(lambda: "Uptime" in mac.text(), 10), "keyboard back to the shell")

        # ---- part B: demo ----
        type_line("clear")
        type_line("zsnake demo")
        ok("demo_start", mac.wait_for(lambda: "demo" in mac.text() and "Arrows/WASD" in mac.text(), 10))
        t0, top = mac.now(), 0
        while mac.now() - t0 < 90:
            g = mac.game()
            top = max(top, g["len"])
            if g["eaten"] >= 12 and g["state"] == PLAY:
                break
            mac.cmd("waitms 500")
        ok("demo_eats", g["eaten"] >= 12,
           f"{g['eaten']} kites in {mac.now() - t0:.0f} s, length {g['len']}, score {g['score']}, "
           f"period {max(4, 12 - g['eaten'] // 4)} ticks")
        mac.cmd("speed video")
        fb_ok("fb_demo", "(at speed)")
        fb_ok("fb_demo2")
        shot("snake-demo")
        mac.cmd("speed fast")
        mac.cmd("wait 15")
        mac.cmd("key esc")
        ok("quit_esc", back_at_shell(), "Esc -> shell prompt")
        demo_stats = stats_from_log("demo")

        # ---- part C: wrap mode ----
        type_line("clear")
        ok("wrap_start", start("wrap seed 7"))
        mac.cmd("speed video")
        mac.cmd("key space")
        fb_ok("fb_wrap_border", "(dashed border)")
        crossed = mac.wait_for(lambda: (lambda g: g["hx"] < 5 and g["steps"] > 20 and g)(mac.game()),
                               15, 100)
        ok("wrap", crossed and crossed["state"] == PLAY,
           f"head {crossed and (crossed['hx'], crossed['hy'])} after {crossed and crossed['steps']} "
           "steps: through the right wall")
        fb_ok("fb_wrap")
        shot("snake-wrap")
        mac.cmd("key cmd+q")
        ok("quit_cmdq", back_at_shell(), "Cmd-Q -> shell prompt")
        mac.cmd("speed fast")
        if demo_stats:
            print(f"demo: {demo_stats['sps']} steps/s, {demo_stats['avg']} us per step "
                  f"(logic + drawing), {demo_stats['max']} us max, {demo_stats['busy']}% busy")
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

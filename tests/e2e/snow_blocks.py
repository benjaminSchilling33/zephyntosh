#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""End-to-end test of `zblocks` (falling-block puzzle) in snow-headless.

Boots the app/zephyr-mac disk image on the emulated Mac SE, types `zblocks` in
the shell on the Mac screen and plays on the emulated ADB keyboard (held keys
= keydown/keyup). Game state is read from the ELF symbol zblocks_game, the
cell patterns from zblocks_pat, screen text from mactext_chars, pixels from
the frame buffer (guest stopped for each snapshot).

Part A, `zblocks`:
  start     the game owns the screen (title text, NEXT/HOLD, help)
  fb_*      every well cell in the frame buffer = the pattern the game state
            asks for (stack, falling piece, landing ghost), frame and NEXT box
  move      Left / Right / A / D taps move one column
  repeat    Left held: the piece runs to the wall (key repeat), stops on key-up
  rotate    Up, W, X rotate clockwise, Z back
  soft      Down held: the piece falls fast, 1 point per row
  lock      on the floor, the piece locks after the lock delay
  hard      Space: lands and locks at once, a new piece appears (fresh piece:
            see the comment at the check)
  hold      C puts the piece in the hold slot
  clear     two prepared rows (written into the board with `poke`) and an I
            piece: Up, Right held, Space -> 2 rows flash and go, score/lines
  pause     P hides the well and shows PAUSED; P resumes
  over      Space spam until the well overflows: GAME OVER, grey stack,
            "Space to play again"; Space starts a new game
  quit      Q -> shell prompt, screen restored, keyboard back to the shell,
            frame rate from the stats line on the serial console
Part B, `zblocks demo`: the autopilot clears lines; frame buffer check at
  speed; Esc quits. Then `zblocks` again and Cmd-Q quits.

Screenshots (<shots>): blocks-1.png (game with a stack, ghost, hold),
blocks-clear.png (rows flashing), blocks-over.png, blocks-demo.png.

Usage: snow_blocks.py --elf build/x/zephyr/zephyr.elf --hda build/x/zephyr/zephyr-mac.hda
       [--shots DIR] [--logs DIR] [--control PORT] [--no-dayna] [--min-fps 29] [--tag NAME]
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
if os.environ.get("SNOW_HEADLESS"):
    sys.path.insert(0, os.path.join(os.path.dirname(os.environ["SNOW_HEADLESS"]), "..", "scripts"))
from snowctl import Snow  # noqa: E402

ROWS, COLS = 34, 85
CPU_HZ = 7833600
FB, STRIDE, FB_H = 0x3FA700, 64, 342

# <mac/blocks.h>, blocks_draw.h
W, H = 10, 20
PLAY, CLEARING, PAUSED, OVER = range(4)
I_, O_, T_, S_, Z_, J_, L_ = range(1, 8)
SHAPES = [
    (0x0F00, 0x2222, 0x00F0, 0x4444), (0x6600,) * 4, (0x4E00, 0x4640, 0x0E40, 0x4C40),
    (0x6C00, 0x4620, 0x06C0, 0x8C40), (0xC600, 0x2640, 0x0C60, 0x4C80),
    (0x8E00, 0x6440, 0x0E20, 0x44C0), (0x2E00, 0x4460, 0x0E80, 0xC440),
]
CLEAR_POINTS = (0, 30, 80, 150, 300)
CELL, WELL_X, WELL_Y = 16, 176, 11
BOX_X, NEXT_Y, HOLD_Y = 376, 40, 110
PAT_EMPTY, PAT_DEAD, PAT_GHOST, PAT_FLASH, NPATS = 0, 8, 9, 10, 11
GAME_SIZE = 266
OFF_BOARD, OFF_BYTES = 38, 245


def nm(elf):
    out = subprocess.run(["m68k-zephyr-elf-nm", "-S", elf], capture_output=True, text=True,
                         check=True).stdout
    syms, sizes = {}, {}
    for line in out.splitlines():
        p = line.split()
        if len(p) == 4:
            syms[p[3]] = int(p[0], 16)
            sizes[p[3]] = int(p[1], 16)
        elif len(p) == 3:
            syms[p[2]] = int(p[0], 16)
    return syms, sizes


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def cells(mask):
    return [(i >> 2, i & 3) for i in range(16) if mask & (0x8000 >> i)]


def fits(board, kind, rot, x, y):
    for r, c in cells(SHAPES[kind - 1][rot & 3]):
        rr, cc = y + r, x + c
        if cc < 0 or cc >= W or rr >= H:
            return False
        if rr >= 0 and board[rr][cc]:
            return False
    return True


def parse_game(b):
    clear_mask, score, frames, version, _best, _rand, lines, pieces, c1, c2, c3, c4, _ai = \
        struct.unpack(">IIIIiIHH4HH", b[:OFF_BOARD])
    board = [list(b[OFF_BOARD + r * W:OFF_BOARD + (r + 1) * W]) for r in range(H)]
    (bag_n, cur, rot, px, py, nxt, hold, hold_used, state, paused_from, level, fall, lock,
     lock_resets, das_dir, das_cnt, anim, last_lines) = struct.unpack(
        ">BBBbbBBBBBBBBBBBBB", b[OFF_BYTES:OFF_BYTES + 18])
    return dict(clear_mask=clear_mask, score=score, frames=frames, version=version, lines=lines,
                pieces=pieces, cleared=(c1, c2, c3, c4), board=board, cur=cur, rot=rot, px=px,
                py=py, next=nxt, hold=hold, state=state, level=level, anim=anim,
                last_lines=last_lines)


def piece_cols(g):
    return [g["px"] + c for _, c in cells(SHAPES[g["cur"] - 1][g["rot"]])]


def ghost_y(g):
    y = g["py"]
    while fits(g["board"], g["cur"], g["rot"], g["px"], y + 1):
        y += 1
    return y


def expected_cells(g):
    """The pattern of every well cell for a game state (as blocks_shell.c draws it)."""
    hide, over = g["state"] == PAUSED, g["state"] == OVER
    flash = (g["anim"] >> 1) & 1
    want = []
    for r in range(H):
        full = (g["clear_mask"] >> r) & 1
        row = []
        for c in range(W):
            v = 0 if hide else g["board"][r][c]
            if over and v:
                v = PAT_DEAD
            elif full and g["state"] == CLEARING and flash:
                v = PAT_FLASH
            row.append(v)
        want.append(row)
    if g["state"] == PLAY and g["cur"]:
        sc = cells(SHAPES[g["cur"] - 1][g["rot"]])
        gy = ghost_y(g)
        for r, c in sc:
            if 0 <= gy + r < H and want[gy + r][g["px"] + c] == 0:
                want[gy + r][g["px"] + c] = PAT_GHOST
        for r, c in sc:
            if 0 <= g["py"] + r < H:
                want[g["py"] + r][g["px"] + c] = g["cur"]
    return want


def expected_preview(kind, pats):
    """Rows of the 4x2-cell preview box (8 bytes each)."""
    rows = [bytearray(8) for _ in range(2 * CELL)]
    if not kind:
        return rows
    m = SHAPES[kind - 1][0]
    top = 0
    while top < 2 and not (m & (0xF000 >> (4 * top))):
        top += 1
    off = 0 if kind in (I_, O_) else 1
    for r in range(2):
        for c in range(4):
            if m & (0x8000 >> ((top + r) * 4 + c)):
                for i in range(CELL):
                    v = pats[kind][i]
                    rows[r * CELL + i][c * 2 + off] = v >> 8
                    rows[r * CELL + i][c * 2 + off + 1] = v & 0xFF
    return rows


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

    def poke(self, addr, data):
        self.cmd(f"poke {addr:x} " + " ".join(f"{b:02x}" for b in data))

    def screen(self):
        b = self.mem(self.syms["mactext_chars"], ROWS * COLS)
        return [b[r * COLS:(r + 1) * COLS].decode("latin-1").rstrip(" \0") for r in range(ROWS)]

    def text(self):
        return "\n".join(self.screen())

    def game(self):
        return parse_game(self.mem(self.syms["zblocks_game"], GAME_SIZE))

    def pats(self):
        b = self.mem(self.syms["zblocks_pat"], NPATS * CELL * 2)
        return [struct.unpack(">16H", b[p * 32:(p + 1) * 32]) for p in range(NPATS)]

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


def fb_compare(g, fb, pats):
    """Wrong spots: well cells, the well frame, the NEXT/HOLD boxes."""
    bad = []
    want = expected_cells(g)
    for r in range(H):
        for c in range(W):
            p = want[r][c]
            for i in range(CELL):
                y = WELL_Y + r * CELL + i
                o = y * STRIDE + WELL_X // 8 + 2 * c
                got = (fb[o] << 8) | fb[o + 1]
                if got != pats[p][i]:
                    bad.append(("cell", c, r, i, got, pats[p][i]))
                    break
    for y in range(WELL_Y, WELL_Y + H * CELL + 4):
        if fb[y * STRIDE + 21] & 0x0F != 0x0F or fb[y * STRIDE + 42] & 0xF0 != 0xF0:
            bad.append(("frame", y))
    for y in range(WELL_Y + H * CELL, WELL_Y + H * CELL + 4):
        if fb[y * STRIDE + 22:y * STRIDE + 42] != b"\xff" * 20:
            bad.append(("floor", y))
    for name, by, kind in (("next", NEXT_Y, g["next"]), ("hold", HOLD_Y, g["hold"])):
        exp = expected_preview(kind, pats)
        for i, row in enumerate(exp):
            y = by + i
            if fb[y * STRIDE + BOX_X // 8:y * STRIDE + BOX_X // 8 + 8] != bytes(row):
                bad.append((name, i))
                break
    return bad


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
    ap.add_argument("--tag", default="", help="name for the log files")
    ap.add_argument("--no-shots", action="store_true", help="do not write screenshots")
    a = ap.parse_args()

    tag = f"-{a.tag}" if a.tag else ""
    os.makedirs(a.shots, exist_ok=True)
    os.makedirs(a.logs, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="zom-blocks-", dir=os.environ.get("TMPDIR", "/tmp"))
    results = []
    proc = None
    serial_log = os.path.join(a.logs, f"blocks-serial{tag}.log")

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
        sl = open(os.path.join(a.logs, f"blocks-snow{tag}.log"), "w")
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
        syms, sizes = nm(a.elf)
        mac = Mac(snow, syms, tmp)

        def shot(name):
            if not a.no_shots:
                mac.shot(os.path.join(a.shots, f"{name}.png"))

        def type_line(line):
            mac.cmd(f"type {line}")
            mac.cmd("key return")
            mac.cmd("waitms 300")

        def start(arg=""):
            type_line("zblocks" + arg)
            return mac.wait_for(lambda: "falling blocks for Zephyr" in mac.text() and
                                "NEXT" in mac.text(), 10)

        def back_at_shell():
            return mac.wait_for(lambda: at_prompt(mac.screen()) and "zblocks: " in mac.text(), 10)

        pats = None

        def snapshot():
            mac.cmd("stop")
            try:
                g = mac.game()
                fb = mac.mem(FB, STRIDE * FB_H)
            finally:
                mac.cmd("run")
            return g, fb

        def fb_ok(name, extra=""):
            for _ in range(4):  # may have stopped in the middle of a frame
                g, fb = snapshot()
                bad = fb_compare(g, fb, pats)
                if not bad:
                    break
                mac.cmd("waitms 13")
            return ok(name, not bad, f"{len(bad)} wrong {bad[:3]} (state {g['state']}, "
                      f"piece {g['cur']} rot {g['rot']} at {g['px']},{g['py']}) {extra}"), g

        def stats_from_log(name):
            mac.cmd("waitms 200")
            log = open(serial_log, errors="replace").read()
            m = re.findall(r"zblocks: (\d+) frames in (\d+) ms = ([\d.]+) fps, (\d+) late, "
                           r"(\d+) us/frame avg, (\d+) max, (\d+) cells max, ai (\d+) us max, score (\d+) "
                           r"lines (\d+) level (\d+)", log)
            if not m:
                return ok(f"fps_{name}", False, "no stats line in the serial log")
            frames, ms, fps, late, avg, mx, cmax, ai, score, lines, level = m[-1]
            return ok(f"fps_{name}", float(fps) >= a.min_fps,
                      f"{fps} fps ({frames} frames / {ms} ms emulated), {late} late periods, "
                      f"busy {avg} us/frame avg ({int(avg) / 333.33:.1f}% of 33.3 ms), {mx} us max, "
                      f"{cmax} cells max in a frame, autopilot {ai} us max, score {score} lines {lines} level {level}")

        # boot
        if not ok("boot", mac.wait_for(lambda: at_prompt(mac.screen()), a.boot_timeout),
                  "shell prompt"):
            shot("blocks-boot-fail")
            return 1
        ram = sum(sizes.get(s, 0) for s in ("zblocks_game", "zblocks_stats", "zblocks_pat",
                                            "shown", "zblocks_best"))
        print(f"RAM (static): zblocks_game {sizes.get('zblocks_game')} B, zblocks_pat "
              f"{sizes.get('zblocks_pat')} B, shown {sizes.get('shown')} B, zblocks_stats "
              f"{sizes.get('zblocks_stats')} B, total ~{ram} B")
        type_line("help")
        ok("help", mac.wait_for(lambda: "zblocks" in mac.text(), 10), "help lists zblocks")
        type_line("clear")

        # ---- part A ----
        if not ok("start", start(), "`zblocks` owns the screen"):
            shot("blocks-start-fail")
            return 1
        pats = mac.pats()
        ok("patterns", pats[PAT_EMPTY] == (0,) * 15 + (1,) and pats[I_][0] == 0xFFFE and
           len(set(pats[1:8])) == 7, "empty = grid dot, outline, 7 different piece patterns")
        g = mac.game()
        ok("ready", g["state"] == PLAY and g["pieces"] == 1 and g["score"] == 0 and
           1 <= g["cur"] <= 7 and 1 <= g["next"] <= 7, f"piece {g['cur']} next {g['next']}")
        mac.cmd("speed video")
        fb_ok("fb_start")

        def tap(key, n=1):
            for _ in range(n):
                mac.cmd(f"key {key}")
                mac.cmd("waitms 70")

        # taps: one column each
        g0 = mac.game()
        tap("left")
        g1 = mac.game()
        tap("d")
        tap("d")
        g2 = mac.game()
        tap("a")
        g3 = mac.game()
        ok("move", g1["px"] == g0["px"] - 1 and g2["px"] == g0["px"] + 1 and g3["px"] == g0["px"],
           f"px {g0['px']} -left-> {g1['px']} -D,D-> {g2['px']} -A-> {g3['px']}")

        # key repeat: Left held runs to the wall
        mac.cmd("keydown left")
        mac.cmd("waitms 900")
        mac.cmd("keyup left")
        g1 = mac.game()
        mac.cmd("waitms 300")
        g2 = mac.game()
        ok("repeat", min(piece_cols(g1)) == 0 and g2["px"] == g1["px"],
           f"leftmost column {min(piece_cols(g1))} after Left held 0.9 s, stays on key-up")
        t0 = mac.now()
        mac.cmd("keydown right")
        mac.cmd("waitms 60")  # shorter than the repeat delay (7 frames = 233 ms)
        mac.cmd("keyup right")
        held = mac.now() - t0  # upper bound of the hold time
        mac.cmd("waitms 100")
        g3 = mac.game()
        frames = int(held * 30) + 1
        most = 1 + (0 if frames < 7 else (frames - 7) // 2 + 1)
        ok("repeat_delay", 1 <= g3["px"] - g2["px"] <= most and (frames >= 7 or g3["px"] - g2["px"] == 1),
           f"px {g2['px']} -> {g3['px']} for a hold of at most {held * 1000:.0f} ms "
           f"(expected 1..{most} moves)")

        # rotation (move away from the wall first)
        tap("right", 3)
        rots = []
        for k in ("up", "w", "x", "z"):
            tap(k)
            rots.append(mac.game()["rot"])
        g = mac.game()
        r0 = (rots[0] - 1) & 3
        exp = [(r0 + 1) & 3, (r0 + 2) & 3, (r0 + 3) & 3, (r0 + 2) & 3]
        ok("rotate", g["cur"] == O_ or rots == exp, f"rotations {rots} (Up, W, X, Z) for piece {g['cur']}")
        fb_ok("fb_moved", "(after moves and rotations)")

        # soft drop
        g0 = mac.game()
        mac.cmd("keydown down")
        mac.cmd("waitms 80")
        mac.cmd("keyup down")
        g1 = mac.game()
        ok("soft_drop", g1["py"] >= g0["py"] + 2 and g1["score"] >= g0["score"] + 2,
           f"row {g0['py']} -> {g1['py']}, score {g0['score']} -> {g1['score']}")

        # lock: the piece falls to the floor and locks by itself after the lock
        # delay (no key: Down still held at the lock, the key-up arriving late
        # included, would soft-drop the next piece too). The hard drop below
        # must act on a fresh piece:
        # the soft-dropped one may already lie on the floor with its lock
        # timer (15 frames = 500 ms) running, and the control commands in
        # between (keyup, game reads, the 80 ms tap) can take that long in
        # emulated time when the host is busy (the guest runs at video speed
        # meanwhile). It then locked on its own before Space arrived and Space
        # dropped the next piece: "pieces 1 -> 3, 8 cells", which looked like
        # a double key press but was one ADB press and one release.
        g0 = mac.game()
        # level 1: 27 frames per row, at most ~8 rows to go, then 15 frames
        locked = mac.wait_for(lambda: mac.game()["pieces"] == g0["pieces"] + 1, 10, step_ms=100)
        g1 = mac.game()
        ok("lock", locked and g1["py"] < ghost_y(g1) - 2,
           f"pieces {g0['pieces']} -> {g1['pieces']}, new piece at row {g1['py']} (lands at {ghost_y(g1)})")

        # hard drop (a fresh piece near the top: a row takes 27 frames to fall)
        g0 = mac.game()
        tap("space")
        g1 = mac.game()
        stack = sum(1 for r in g1["board"] for v in r if v)
        ok("hard_drop", g1["pieces"] == g0["pieces"] + 1 and stack == 8 and
           g1["cur"] == g0["next"] and g1["score"] >= g0["score"] + 2 * (ghost_y(g0) - g0["py"] - 1),
           f"pieces {g0['pieces']} -> {g1['pieces']}, {stack} cells in the stack, "
           f"score {g0['score']} -> {g1['score']}")
        fb_ok("fb_stack")

        # hold
        g0 = mac.game()
        tap("c")
        g1 = mac.game()
        ok("hold", g1["hold"] == g0["cur"] and g1["cur"] == g0["next"],
           f"hold {g1['hold']} (was falling), now {g1['cur']}")
        tap("space")
        tap("left", 2)
        mac.cmd("waitms 300")
        shot("blocks-1")
        fb_ok("fb_hold", "(hold box drawn)")

        # line clear: two prepared rows with a gap in column 9 and an I piece
        mac.cmd("stop")
        g0 = mac.game()
        base = syms["zblocks_game"]
        board = [row[:] for row in g0["board"]]
        for r in (H - 2, H - 1):
            for c in range(W - 1):
                if not board[r][c]:
                    board[r][c] = [S_, J_][r & 1]
            board[r][W - 1] = 0
        for r in range(H - 2):
            board[r][W - 1] = 0
        mac.poke(base + OFF_BOARD, bytes(v for row in board for v in row))
        # falling piece: I, flat, at the spawn place
        mac.poke(base + OFF_BYTES + 1, bytes([I_, 0, 3, 0xFF]))
        mac.cmd("run")
        tap("up")  # vertical: box column 2
        mac.cmd("keydown right")
        mac.cmd("waitms 900")
        mac.cmd("keyup right")
        g1 = mac.game()
        # The rows flash for 9 frames (300 ms). Stopping with `key space` +
        # `stop` missed them when the host was busy (control command latency
        # while the guest runs), so stop at the entry of blk_step() instead,
        # frame by frame: there the previous frame is completely drawn.
        # Snow ignores key events while stopped: key down before the
        # breakpoint, key up after the last `run`.
        bp = syms["blk_step"]
        mac.cmd("keydown space")
        mac.cmd(f"break {bp:x}")
        for _ in range(30):  # the key press arrives within a few frames
            mac.cmd("wait-stop 10")
            gc = mac.game()
            fbc = mac.mem(FB, STRIDE * FB_H)
            if gc["state"] == CLEARING and not fb_compare(gc, fbc, pats):
                break
            mac.cmd("run")
        mac.cmd(f"unbreak {bp:x}")
        if gc["state"] == CLEARING:
            shot("blocks-clear")
        mac.cmd("run")
        mac.cmd("keyup space")
        ok("clear_flash", gc["state"] == CLEARING and gc["clear_mask"] == 3 << (H - 2) and
           not fb_compare(gc, fbc, pats),
           f"I at column {max(piece_cols(g1))}, state {gc['state']}, rows {gc['clear_mask']:#x}")
        mac.cmd("waitms 600")
        g2 = mac.game()
        ok("clear", g2["state"] == PLAY and g2["lines"] == g0["lines"] + 2 and
           g2["cleared"][1] == g0["cleared"][1] + 1 and
           g2["score"] >= g0["score"] + CLEAR_POINTS[2] and
           g2["board"][H - 1][W - 1] == I_ and g2["board"][H - 2][W - 1] == I_ and
           g2["board"][H - 3][W - 1] == 0,
           f"lines {g0['lines']} -> {g2['lines']}, score {g0['score']} -> {g2['score']}, "
           f"bottom row {g2['board'][H - 1]}")
        fb_ok("fb_cleared", "(rows gone, stack moved down)")

        # pause / resume
        tap("p")
        g1 = mac.game()
        mac.cmd("waitms 500")
        g2 = mac.game()
        ok("pause", g1["state"] == PAUSED and g2["frames"] == g1["frames"] and
           g2["py"] == g1["py"] and "PAUSED" in mac.text(), f"state {g1['state']}")
        fb_ok("fb_paused", "(well hidden)")
        tap("p")
        mac.cmd("waitms 300")
        g3 = mac.game()
        ok("resume", g3["state"] == PLAY and g3["frames"] > g2["frames"] and "PAUSED" not in mac.text(),
           f"frames {g2['frames']} -> {g3['frames']}")
        fb_ok("fb_resumed")

        # game over: hard drops in the middle until the well overflows
        for _ in range(80):
            if mac.game()["state"] == OVER:
                break
            tap("space")
        g = mac.game()
        txt = mac.text()
        ok("game_over", g["state"] == OVER and "GAME OVER" in txt and "Space to play again" in txt
           and "Q to quit" in txt, f"after {g['pieces']} pieces, score {g['score']}")
        mac.cmd("waitms 200")
        fb_ok("fb_over", "(grey stack)")
        shot("blocks-over")
        best = struct.unpack(">I", mac.mem(syms["zblocks_best"], 4))[0]
        ok("best", best >= g["score"] and "BEST" in txt, f"session best {best} (this game {g['score']})")
        tap("space")
        mac.cmd("waitms 200")
        g = mac.game()
        ok("again", g["state"] == PLAY and g["score"] == 0 and
           sum(1 for r in g["board"] for v in r if v) == 0 and "GAME OVER" not in mac.text(),
           "Space starts a new game")
        fb_ok("fb_again")

        # quit with Q
        tap("q")
        ok("quit_q", back_at_shell(), "Q -> shell prompt")
        scr = mac.text()
        ok("screen_restored", "falling blocks" not in scr and "NEXT" not in scr)
        mac.cmd("speed fast")
        stats_from_log("play")
        type_line("kernel uptime")
        ok("shell_keys", mac.wait_for(lambda: "Uptime" in mac.text(), 10), "keyboard back to the shell")

        # ---- part B: demo ----
        type_line("clear")
        ok("demo_start", start(" demo") and "DEMO" in mac.text())
        t0 = mac.now()
        g = mac.wait_for(lambda: (lambda g: g["lines"] >= 8 and g)(mac.game()), 120, 1000)
        ok("demo_lines", g, f"{g and g['lines']} lines, level {g and g['level']}, "
           f"{g and g['pieces']} pieces after {mac.now() - t0:.0f} s")
        # The numbers on screen are the game's (multi-digit: score, pieces).
        # Retries: the autopilot keeps playing between reading the two.
        def shown_nums():
            t = mac.text()
            return {k: int(m.group(1)) for k in ("SCORE", "LINES", "LEVEL", "PIECES")
                    if (m := re.search(rf"{k}\s+(\d+)", t))}
        nums_ok, nums = False, {}
        for _ in range(10):
            nums, gs = shown_nums(), mac.game()
            if (nums.get("SCORE"), nums.get("LINES"), nums.get("PIECES")) == \
                    (gs["score"], gs["lines"], gs["pieces"]):
                nums_ok = True
                break
        ok("demo_numbers", nums_ok, f"screen {nums} vs game score {gs['score']} "
           f"lines {gs['lines']} pieces {gs['pieces']}")
        mac.cmd("speed video")
        _, g = fb_ok("fb_demo", "(autopilot at speed)")
        shot("blocks-demo")
        mac.cmd("speed fast")
        mac.cmd("wait 20")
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

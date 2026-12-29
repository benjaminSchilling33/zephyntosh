#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""End-to-end test of `zdemo` (the 40C3 demo) in snow-headless.

Boots the app/zephyr-mac disk image on the emulated Mac, types `zdemo` in the
shell on the Mac screen and watches the run. Demo state comes from the ELF
symbol zdemo_state (magic, running, part, demo time, frames, per-part
counters), pixels from the frame buffer, screen text from mactext_chars.

  boot       shell prompt, `help` lists zdemo
  start      `zdemo`: precalc, then running with part 1
  part_N     every part shows up in timeline order on its own; while it is on
             the screen the frame buffer changes from frame to frame
             (animated), is neither empty nor all white, and differs from
             the other parts (hash); screenshot <logs>/demo-part-N.png
  clock      demo time follows emulated time (cycle counter clock)
  end        after the credits the demo returns to the shell by itself;
             the screen is restored and lists the frame rates
  fps_N      one serial stats line per part, frame rate >= --min-fps and
             share of the CPU time spent drawing >= --min-cpu
  skip       `zdemo loop 6`: Space -> part 7, Space -> part 1 again with
             loops = 1 (loop mode wraps), skips counted
  quit_q     Q -> shell prompt, keyboard back to the shell
  quit_esc   `zdemo 3` + Esc;  quit_cmdq: `zdemo 5` + Cmd-Q

Usage: snow_demo.py --elf build/x/zephyr/zephyr.elf --hda build/x/zephyr/zephyr-mac.hda
       [--logs DIR] [--control PORT] [--no-dayna] [--min-fps 4] [--min-cpu 80]
       [--tag NAME]
"""
import argparse
import hashlib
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

# demo_shell.c struct zdemo_state, demo_core.c demo_parts[]
MAGIC = 0x40C3DE30
PARTS = ["intro", "vectors", "rings", "rotozoom", "twister", "scroller", "credits"]
PART_MS = [14000, 28000, 16000, 18000, 18000, 46000, 20000]
NP = len(PARTS)
STATE_FMT = ">8I" + f"{4 * NP}I"
STATE_SIZE = struct.calcsize(STATE_FMT)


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


def parse_state(b):
    v = struct.unpack(STATE_FMT, b[:STATE_SIZE])
    magic, running, part, t_ms, frames, loops, precalc_ms, skips = v[:8]
    arr = v[8:]
    return dict(magic=magic, running=running, part=part, t_ms=t_ms, frames=frames, loops=loops,
                precalc_ms=precalc_ms, skips=skips, part_frames=arr[0:NP],
                part_ms=arr[NP:2 * NP], part_busy_us=arr[2 * NP:3 * NP],
                part_max_us=arr[3 * NP:4 * NP])


def white_fraction(fb):
    """Share of white pixels (bit 0) on the screen."""
    black = sum(bin(x).count("1") for x in fb)
    return 1.0 - black / (len(fb) * 8)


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

    def state(self):
        return parse_state(self.mem(self.syms["zdemo_state"], STATE_SIZE))

    def fb(self):
        return self.mem(FB, STRIDE * FB_H)

    def wait_for(self, pred, timeout, step_ms=200):
        t0 = self.now()
        while True:
            v = pred()
            if v:
                return v
            if self.now() - t0 > timeout:
                return None
            self.cmd(f"waitms {step_ms}")


def at_prompt(scr):
    rows = [i for i, l in enumerate(scr) if l.startswith("mac:~$")]
    return bool(rows) and scr[rows[-1]].strip() == "mac:~$"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--hda", required=True)
    ap.add_argument("--logs", default=os.environ.get("ZOM_LOGS", os.path.join(ROOT, "build", "logs")))
    ap.add_argument("--rom", default=os.path.join(os.environ.get("ZOM_ROM_DIR", os.path.join(EMU, "roms")),
                                                  "rom-mac_se_fdhd.bin"))
    ap.add_argument("--control", type=int, default=0, help="snow control port (0 = free port)")
    ap.add_argument("--no-dayna", action="store_true", help="no DaynaPORT (faster emulation)")
    ap.add_argument("--min-fps", type=float, default=4.0,
                    help="lowest acceptable frame rate of any part (emulated time)")
    ap.add_argument("--min-cpu", type=int, default=80,
                    help="least share of a part's time spent drawing, percent")
    ap.add_argument("--boot-timeout", type=float, default=90)
    ap.add_argument("--tag", default="", help="name for the log files")
    a = ap.parse_args()

    tag = f"-{a.tag}" if a.tag else ""
    os.makedirs(a.logs, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="zom-demo-", dir=os.environ.get("TMPDIR", "/tmp"))
    results = []
    proc = None
    serial_log = os.path.join(a.logs, f"demo-serial{tag}.log")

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
        sl = open(os.path.join(a.logs, f"demo-snow{tag}.log"), "w")
        proc = subprocess.Popen(cmd, stdout=sl, stderr=subprocess.STDOUT, env=dict(os.environ, TMPDIR=tmp))
        for _ in range(100):
            try:
                snow = Snow(ctl)
                break
            except OSError:
                time.sleep(0.1)
        else:
            sys.exit("snow-headless did not start")
        syms, sizes = nm(a.elf)
        mac = Mac(snow, syms, tmp)

        def type_line(line):
            mac.cmd(f"type {line}")
            mac.cmd("key return")
            mac.cmd("waitms 300")

        def running():
            st = mac.state()
            return st["magic"] == MAGIC and st["running"] == 1 and st

        def back_at_shell(timeout=15):
            return mac.wait_for(lambda: at_prompt(mac.screen()) and "zdemo: " in mac.text()
                                and mac.state()["running"] == 0, timeout, 500)

        def log_text():
            mac.cmd("waitms 300")
            return open(serial_log, errors="replace").read()

        # ---- boot ----
        if not ok("boot", mac.wait_for(lambda: at_prompt(mac.screen()), a.boot_timeout),
                  "shell prompt"):
            mac.cmd(f"screenshot {os.path.join(a.logs, f'demo-boot-fail{tag}.png')}")
            return 1
        big = sorted(((sz, n) for n, sz in sizes.items()
                      if n in ("zdemo_state", "ring_bm", "tex_h", "tex_l", "tw_pix", "tw_msk",
                               "strip", "strip_h", "strip_l", "dd_back", "wave_strip")), reverse=True)
        print("RAM (static, largest demo tables): " +
              ", ".join(f"{n} {sz} B" for sz, n in big) + f", total {sum(s for s, _ in big)} B")
        type_line("help")
        ok("help", mac.wait_for(lambda: "zdemo" in mac.text(), 10), "help lists zdemo")
        type_line("clear")

        # ---- full run ----
        type_line("zdemo")
        st = mac.wait_for(running, 60, 500)
        if not ok("start", st and st["part"] == 0,
                  f"running, precalc {st and st['precalc_ms']} ms"):
            mac.cmd(f"screenshot {os.path.join(a.logs, f'demo-start-fail{tag}.png')}")
            return 1
        hashes = {}
        clock = []
        for p in range(NP):
            st = mac.wait_for(lambda: (lambda s: s["part"] >= p and s)(mac.state()),
                              PART_MS[p - 1] / 1000 + 20 if p else 5, 500)
            if not st or st["part"] != p:
                ok(f"part_{p + 1}", False, f"{PARTS[p]}: part {st and st['part']} instead")
                continue
            # into the part, away from the fade-in
            mac.cmd(f"waitms {min(PART_MS[p] // 3, 6000)}")
            mac.cmd("speed video")
            fbs, sts = [], []
            for _ in range(3):
                mac.cmd("stop")
                try:
                    sts.append(mac.state())
                    fbs.append(mac.fb())
                    t_emu = mac.now()
                finally:
                    mac.cmd("run")
                clock.append((t_emu, sts[-1]["t_ms"]))
                mac.cmd("waitms 400")
            mac.cmd("speed fast")
            mac.cmd(f"screenshot {os.path.join(a.logs, f'demo-part-{p + 1}{tag}.png')}")
            same_part = all(s["part"] == p for s in sts)
            moving = len({hashlib.sha1(f).hexdigest() for f in fbs}) == len(fbs)
            frames_up = sts[-1]["frames"] > sts[0]["frames"]
            wf = white_fraction(fbs[0])
            hashes[p] = hashlib.sha1(fbs[0]).hexdigest()
            ok(f"part_{p + 1}", same_part and moving and frames_up and 0.01 < wf < 0.99,
               f"{PARTS[p]}: animated {moving}, frames {sts[0]['frames']} -> {sts[-1]['frames']}, "
               f"{wf * 100:.0f}% white, t {sts[0]['t_ms']} ms")
        ok("parts_differ", len(set(hashes.values())) == len(hashes), f"{len(hashes)} parts hashed")
        if len(clock) >= 2:
            de = clock[-1][0] - clock[0][0]
            dt = (clock[-1][1] - clock[0][1]) / 1000
            ok("clock", de > 0 and abs(dt - de) <= 0.05 * de + 0.5,
               f"demo time {dt:.1f} s over {de:.1f} s emulated")
        ok("end", back_at_shell(PART_MS[-1] / 1000 + 20) and "fps" in mac.text(),
           "back at the shell after the credits, frame rates listed")
        st = mac.state()
        log = log_text()
        total = sum(PART_MS)
        ok("timeline", st["skips"] == 0 and st["loops"] == 0 and
           abs(sum(st["part_ms"]) - total) <= 1000,
           f"{sum(st['part_ms'])} ms on screen for {total} ms of timeline")
        for p in range(NP):
            m = re.findall(rf"zdemo: part {p + 1} {PARTS[p]}: (\d+) frames in (\d+) ms = ([\d.]+) fps, "
                           r"draw (\d+) us/frame avg \(([\d.]+) fps possible\), (\d+) max, "
                           r"cpu (\d+)%", log)
            if not m:
                ok(f"fps_{p + 1}", False, f"{PARTS[p]}: no stats line")
                continue
            frames, ms, fps, avg, cap, mx, cpu = m[-1]
            ok(f"fps_{p + 1}", float(fps) >= a.min_fps and int(cpu) >= a.min_cpu,
               f"{PARTS[p]:9s} {fps:>5s} fps ({frames} frames / {ms} ms emulated), draw {avg} us "
               f"avg = {cap} fps possible, {mx} us max, CPU {cpu} % drawing")
        m = re.findall(r"zdemo: (\d+) frames in (\d+) ms, precalc (\d+) ms", log)
        if m:
            print(f"total: {m[-1][0]} frames in {m[-1][1]} ms, precalc {m[-1][2]} ms")

        # ---- loop + Space ----
        type_line("clear")
        type_line("zdemo loop 6")
        st = mac.wait_for(lambda: (lambda s: s["running"] and s["part"] == 5 and s)(mac.state()), 30, 300)
        ok("start_part", st, "`zdemo loop 6` starts at the scroller")
        mac.cmd("waitms 1500")
        mac.cmd("key space")
        st = mac.wait_for(lambda: (lambda s: s["part"] == 6 and s)(mac.state()), 5, 100)
        ok("skip", st and st["skips"] == 1, f"Space -> part {st and st['part'] + 1}")
        mac.cmd("waitms 1500")
        mac.cmd("key space")
        st = mac.wait_for(lambda: (lambda s: s["part"] == 0 and s)(mac.state()), 5, 100)
        ok("loop_wrap", st and st["loops"] == 1 and st["skips"] == 2,
           f"Space after the credits -> part {st and st['part'] + 1}, loops {st and st['loops']}")
        mac.cmd("waitms 1000")
        mac.cmd("key q")
        ok("quit_q", back_at_shell(), "Q -> shell prompt")
        type_line("kernel uptime")
        ok("shell_keys", mac.wait_for(lambda: "Uptime" in mac.text(), 10), "keyboard back to the shell")

        # ---- Esc, Cmd-Q ----
        for name, part, key in (("quit_esc", 3, "esc"), ("quit_cmdq", 5, "cmd+q")):
            type_line("clear")
            type_line(f"zdemo {part}")
            st = mac.wait_for(lambda: (lambda s: s["running"] and s["part"] == part - 1 and s)(
                mac.state()), 30, 300)
            mac.cmd("waitms 1000")
            mac.cmd(f"key {key}")
            ok(name, st and back_at_shell(), f"`zdemo {part}` + {key} -> shell prompt")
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

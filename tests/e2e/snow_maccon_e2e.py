#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""End-to-end test of the opencode terminal in the zephyr-mac disk image
(snow-headless).

Chain: Mac SE FDHD ROM -> ZBoot (SCSI ID 1) -> Zephyr shell on the built-in
screen -> `opencode` -> maccon -> DaynaPORT (SCSI ID 4) on Snow's NAT -> DHCP -> TCP to macterm on
the host (guest 10.0.0.1:PORT = host 127.0.0.1:PORT) -> keys typed on the
emulated ADB keyboard -> replies on the Mac screen.

The screen text is read from the mactext shadow buffer (ELF symbol
mactext_chars) in emulator memory; times are emulated seconds (7.8336 MHz).

Steps (each with a screenshot <shots>/<prefix>-<n>-<name>.png):
  1 boot      ZBoot, Zephyr boot messages, shell prompt "mac:~$" on screen;
              boot banner version line on screen and in the SCC A serial log
  2 shell     `help`, `kernel version`, `mac info` typed on the ADB keyboard
  3 net       `net iface` shows the DHCP lease
  4 opencode  `opencode` -> maccon full screen, "CONNECTED | ready"
  5 help      "/help" -> macterm's command list (throughput measured here)
  6 status    "/status" -> macterm settings
  7 cancel    text + Ctrl-C / Cmd-. at idle discard the input line
  8 prompt    (--prompts >= 1) "Reply with only the word OK, use no tools" -> OK
  9 cancel2   (--prompts >= 2) a running reply cancelled with Cmd-.
 10 exit      Cmd-Q -> back at the shell prompt
 11 again     `opencode` again, `:quit` -> shell, `kernel uptime`
 12 macos     (--macos) `macos` -> ZBoot returns to the ROM once (no Zephyr boot)

--boot-only: steps 1 + `kernel uptime` (used for the hardware image, which
points at 10.0.0.3 and must not connect from the emulator).

Usage: snow_maccon_e2e.py --elf build/x/zephyr/zephyr.elf --hda build/x/zephyr/zephyr-mac.hda
       --port 2525 [--prompts 0|1|2] [--shots DIR] [--logs DIR]
       [--macterm "python3 host/macterm/macterm.py --host 127.0.0.1 --port 2525 ..."]
The image must be built with -DEXTRA_CONF_FILE=emu.conf -DCONFIG_MACCON_PORT=<port>.
"""
import argparse
import json
import os
import re
import shlex
import socket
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


def nm(elf, name):
    out = subprocess.run(["m68k-zephyr-elf-nm", elf], capture_output=True, text=True,
                         check=True).stdout
    for line in out.splitlines():
        p = line.split()
        if len(p) == 3 and p[2] == name:
            return int(p[0], 16)
    sys.exit(f"symbol {name} not in {elf}")


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Mac:
    def __init__(self, snow, chars_addr, tmp):
        self.s = snow
        self.chars = chars_addr
        self.tmp = tmp

    def cmd(self, c):
        r = self.s.cmd(c)
        if r.startswith("error:"):
            raise RuntimeError(f"{c}: {r}")
        return r

    def now(self):
        info = self.cmd("info")
        for tok in info.split():
            if tok.startswith("cycles="):
                return int(tok[7:]) / CPU_HZ
        raise RuntimeError(info)

    def screen(self):
        f = os.path.join(self.tmp, "chars.bin")
        self.cmd(f"dump {self.chars:x} {ROWS * COLS} {f}")
        b = open(f, "rb").read()
        return [b[r * COLS:(r + 1) * COLS].decode("latin-1").rstrip(" \0")
                for r in range(ROWS)]

    def text(self):
        return "\n".join(self.screen())

    def wait_for(self, pred, timeout, step_ms=250):
        t0 = self.now()
        while True:
            scr = self.screen()
            if pred(scr):
                return self.now() - t0
            if self.now() - t0 > timeout:
                return None
            self.cmd(f"waitms {step_ms}")

    def shot(self, path):
        self.cmd(f"screenshot {path}")


def status(scr):
    return scr[0]


def prompt_line(scr):
    """Index of the last row starting with the shell prompt, or None."""
    rows = [i for i, l in enumerate(scr) if l.startswith("mac:~$")]
    return rows[-1] if rows else None


def at_prompt(scr):
    p = prompt_line(scr)
    return p is not None and scr[p].strip() == "mac:~$"


def input_area(scr):
    """Input line(s) below the rule (rows 31..33 in the grid layout)."""
    return "\n".join(scr[31:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--hda", required=True)
    ap.add_argument("--port", type=int, default=2525)
    ap.add_argument("--prompts", type=int, default=0)
    ap.add_argument("--shots", default=os.path.join(ROOT, "docs", "screenshots"))
    ap.add_argument("--shot-prefix", default="e2e")
    ap.add_argument("--logs", default=os.environ.get("ZOM_LOGS", os.path.join(ROOT, "build", "logs")))
    ap.add_argument("--macterm", help="command to start a macterm on --port (else use a running one)")
    ap.add_argument("--rom", default=os.path.join(os.environ.get("ZOM_ROM_DIR", os.path.join(EMU, "roms")),
                                                  "rom-mac_se_fdhd.bin"))
    ap.add_argument("--boot-only", action="store_true",
                    help="stop after step 1 (e.g. hardware image: expect DHCP/connect state)")
    ap.add_argument("--macos", action="store_true",
                    help="finally test `macos` (ZBoot must hand the boot back to the ROM)")
    ap.add_argument("--boot-timeout", type=float, default=90)
    a = ap.parse_args()

    os.makedirs(a.shots, exist_ok=True)
    os.makedirs(a.logs, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="zom-e2e-", dir=os.environ.get("TMPDIR", "/tmp"))
    results, metrics = [], {}
    procs = []

    def ok(name, cond, detail=""):
        results.append((name, bool(cond), detail))
        print(f"[{'PASS' if cond else 'FAIL'}] {name} {detail}", flush=True)
        return cond

    try:
        if a.macterm:
            ml = open(os.path.join(a.logs, "e2e-macterm.log"), "w")
            procs.append(subprocess.Popen(shlex.split(a.macterm), stdout=ml, stderr=subprocess.STDOUT,
                                          stdin=subprocess.DEVNULL))
            time.sleep(2)
        ctl = free_port()
        snow_bin = os.environ.get("SNOW_HEADLESS", os.path.join(EMU, "bin", "snow-headless"))
        cmd = [snow_bin, "--rom", a.rom, "--ram-mb", "4", "--speed", "fast", "--control", str(ctl),
               "--hd-copy", "--hd", f"1={a.hda}", "--daynaport", "4", "--net", "nat",
               "--pcap", os.path.join(a.logs, f"{a.shot_prefix}.pcap"),
               "--serial-log", os.path.join(a.logs, f"{a.shot_prefix}-serial.log"), "--mouse", "off"]
        sl = open(os.path.join(a.logs, f"{a.shot_prefix}-snow.log"), "w")
        env = dict(os.environ, TMPDIR=tmp)
        procs.append(subprocess.Popen(cmd, stdout=sl, stderr=subprocess.STDOUT, env=env))
        for _ in range(100):
            try:
                snow = Snow(ctl)
                break
            except OSError:
                time.sleep(0.1)
        else:
            sys.exit("snow-headless did not start")
        mac = Mac(snow, nm(a.elf, "mactext_chars"), tmp)
        shot = lambda n, name: mac.shot(os.path.join(a.shots, f"{a.shot_prefix}-{n}-{name}.png"))

        def shell_cmd(line, expect, timeout=20):
            """Type a shell command; wait for the expect strings and a fresh prompt."""
            mac.cmd(f"type {line}")
            mac.cmd("key return")
            mac.cmd("waitms 300")
            return mac.wait_for(lambda scr: at_prompt(scr) and
                                all(e in "\n".join(scr) for e in expect), timeout)

        # 1: boot -> shell prompt
        t_boot0 = mac.now()
        if mac.wait_for(lambda scr: at_prompt(scr) and "Zephyr shell on the Mac screen" in "\n".join(scr),
                        a.boot_timeout, 200) is None:
            ok("boot", False, "no shell prompt")
            shot(1, "boot")
            return 1
        metrics["boot_to_prompt_s"] = round(mac.now() - t_boot0, 2)
        shot(1, "boot")
        ok("boot", True, f"prompt at {metrics['boot_to_prompt_s']} s emulated")
        # boot banner (CONFIG_MAC_BOOT_BANNER): on the screen and in the SCC A log
        banner_re = re.compile(r"Zephyr RTOS \S+ on mac_\w+ - Macintosh")
        with open(os.path.join(a.logs, f"{a.shot_prefix}-serial.log"), errors="replace") as f:
            serial = f.read()
        ok("boot_banner", banner_re.search("\n".join(mac.screen())) and banner_re.search(serial)
           and "The Zephyr Project RTOS" in serial, "screen + serial log")
        if a.boot_only:
            dt = shell_cmd("kernel uptime", ["Uptime:"])
            ok("boot_cmd", dt is not None, "kernel uptime")
            shot(2, "shell")
            return 0 if all(r[1] for r in results) else 1

        # 2: shell commands typed on the ADB keyboard
        ok("shell_help", shell_cmd("help", ["opencode", "macos", "reboot"]) is not None)
        ok("shell_kernel_version", shell_cmd("kernel version", ["Zephyr version"]) is not None)
        ok("shell_mac_info", shell_cmd("mac info", ["ROM", "Screen", "SCSI 4"], 30) is not None)
        shot(2, "shell")

        # 3: DHCP lease
        ok("net_iface", shell_cmd("clear", []) is not None and
           shell_cmd("net iface", ["10.0.0."], 30) is not None, "DHCP address shown")
        shot(3, "net-iface")

        def ready(scr):
            return "| ready" in status(scr)

        def opencode(n, name):
            mac.cmd("type opencode")
            mac.cmd("key return")
            t0, seen = mac.now(), {}
            def pred(scr):
                st = status(scr)
                for key in ("NO IP", "CONNECTING", "CONNECTED"):
                    if key in st and key not in seen:
                        seen[key] = round(mac.now() - t0, 2)
                return "CONNECTED | ready" in st
            dt = mac.wait_for(pred, 60, 200)
            ok(name, dt is not None, f"{status(mac.screen())!r} after {dt and round(dt, 2)} s {seen}")
            shot(n, name)
            return dt, seen

        # 4: opencode -> maccon
        dt, seen = opencode(4, "opencode")
        metrics["opencode_to_ready_s"] = dt and round(dt, 2)
        metrics["opencode_status_transitions_s"] = seen
        if dt is None:
            return 1

        def run_line(line, expect, timeout, settle_ms=300, step_ms=250):
            before = mac.text()
            mac.cmd(f"type {line}")
            mac.cmd("key return")
            t0 = mac.now()
            mac.cmd(f"waitms {settle_ms}")
            dt = mac.wait_for(lambda s: ready(s) and all(e in "\n".join(s) for e in expect), timeout,
                              step_ms)
            return dt and dt + settle_ms / 1000, before, t0

        # 2: /help
        # fine-grained polling: the reply takes well under a second
        dt, _, _ = run_line("/help", ["/status", "/sessions"], 30, settle_ms=20, step_ms=20)
        if ok("help", dt is not None, f"{dt and round(dt, 2)} s"):
            body = [l for l in mac.screen()[1:31] if l.strip()]
            nchars = sum(len(l) for l in body)
            metrics["help_reply_s"] = round(dt, 2)
            metrics["help_chars_on_screen"] = nchars
            metrics["help_chars_per_s"] = round(nchars / dt, 1) if dt else None
        shot(5, "help")

        # 3: /status
        dt, _, _ = run_line("/status", ["dir:"], 30)
        ok("status", dt is not None, f"{dt and round(dt, 2)} s")
        shot(6, "status")

        # 4: Ctrl-C and Cmd-. at idle discard the input line
        mac.cmd("type discard me")
        mac.cmd("waitms 400")
        typed = "discard me" in input_area(mac.screen())
        mac.cmd("key ctrl+c")
        mac.cmd("waitms 400")
        cleared = "discard me" not in input_area(mac.screen())
        mac.cmd("type and me")
        mac.cmd("waitms 400")
        mac.cmd("key cmd+.")
        mac.cmd("waitms 400")
        cleared2 = "and me" not in input_area(mac.screen())
        ok("cancel_idle", typed and cleared and cleared2, f"typed={typed} ctrl-c={cleared} cmd-.={cleared2}")
        shot(7, "cancel-idle")

        # 5: one tiny real prompt
        if a.prompts >= 1:
            dt, _, _ = run_line("Reply with only the word OK, use no tools", [], 180)
            scr = mac.screen()
            got = any(l.strip() == "OK" for l in scr[1:31])
            metrics["prompt_reply_s"] = dt and round(dt, 2)
            ok("prompt", dt is not None and got, f"{dt and round(dt, 2)} s, OK on screen={got}")
            shot(8, "prompt")

        # 6: cancel a running reply with Cmd-.
        if a.prompts >= 2:
            mac.cmd("type Count slowly from 1 to 200, one number per line, use no tools")
            mac.cmd("key return")
            mac.cmd("wait 2")
            busy = "busy" in status(mac.screen())
            mac.cmd("key cmd+.")
            dt = mac.wait_for(lambda s: ready(s) and "cancel" in "\n".join(s).lower(), 60)
            ok("cancel_running", busy and dt is not None, f"busy={busy}, ready after {dt and round(dt, 2)} s")
            shot(9, "cancel-running")

        def back_in_shell(scr):
            return at_prompt(scr) and "back in the shell" in "\n".join(scr)

        # 10: Cmd-Q -> shell
        mac.cmd("key cmd+q")
        ok("exit_cmd_q", mac.wait_for(back_in_shell, 20) is not None)
        shot(10, "back-in-shell")

        # 11: again, leave with :quit
        opencode(11, "opencode-again")
        mac.cmd("type :quit")
        mac.cmd("key return")
        ok("exit_quit", mac.wait_for(back_in_shell, 20) is not None)
        ok("shell_after_exit", shell_cmd("kernel uptime", ["Uptime:"]) is not None)
        shot(12, "shell-after-quit")

        # 12: macos -> ZBoot returns to the ROM (no disk on ID 0: ROM shows "?" disk)
        if a.macos:
            serial = os.path.join(a.logs, f"{a.shot_prefix}-serial.log")
            n0 = open(serial, errors="replace").read().count("Booting Zephyr")
            mac.cmd("type macos")
            mac.cmd("key return")
            mac.cmd("wait 25")
            scr = mac.screen()
            n1 = open(serial, errors="replace").read().count("Booting Zephyr")
            print("---- screen after macos ----")
            print("\n".join(scr))
            shot(13, "macos")
            # second reboot: the flag was one-shot, Zephyr boots again
            mac.cmd("reset")
            dt = mac.wait_for(at_prompt, a.boot_timeout, 500)
            ok("macos", n1 == n0 and dt is not None,
               f"Zephyr boots {n0}->{n1} after macos; shell again after reset: {dt is not None}")

        print("---- screen ----")
        print(mac.text())
        return 0 if all(r[1] for r in results) else 1
    finally:
        print("metrics:", json.dumps(metrics))
        with open(os.path.join(a.logs, f"{a.shot_prefix}-result.json"), "w") as f:
            json.dump({"results": results, "metrics": metrics}, f, indent=1)
        for p in reversed(procs):
            p.terminate()
            try:
                p.wait(5)
            except subprocess.TimeoutExpired:
                p.kill()


if __name__ == "__main__":
    sys.exit(main())

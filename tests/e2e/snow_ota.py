#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""End-to-end test of MCUmgr OTA updates (SMP over UDP) in snow-headless.

Boots image A from a private copy of its disk image (writes persist across
resets in the run), reaches the SMP server through smp_udp_relay.py (the
Mac punches the NAT with `ota punch`), and drives smpmgr:

  smp_echo      os echo; image state-read lists A (1.0.0) active in slot0
  upload        image upload of B (2.0.0) into slot1 (timed)
  test_boot     state-write <B> (test) + os reset: Zephyr checks slot1,
                switches ZBoot, reboots; B boots as a test image
                (serial: "Booting Zephyr OS build ota-B"); state-read shows
                B active but not confirmed, A confirmed in slot1
  revert        os reset without confirming: ZBoot boots A again
  confirm       test B again, reset, confirm (state-write --confirm),
                reset: B stays (permanent)
  corrupt       upload A with one payload byte flipped (SHA-256 mismatch),
                test it, reset: the update is rejected, B keeps running
  interrupted   kill the upload of A half way, reset: B boots, marking the
                partial image fails
  power_cycle   restart snow-headless on the same disk: B boots

Screenshots: <shots>/ota-*.png. Serial log: <logs>/ota-serial.log.

Usage: snow_ota.py --hda-a build/ota-A/zephyr/zephyr-mac.hda --elf-a .../zephyr.elf
                   --ota-a build/ota-A/zephyr/zephyr-ota.bin --ota-b build/ota-B/zephyr/zephyr-ota.bin
                   [--control 5820] [--guest-port 5821] [--shots DIR] [--logs DIR]
"""
import argparse
import os
import re
import shutil
import signal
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
# smpmgr: $SMPMGR, else the one in $ZOM_VENV (tools/env.sh), else from PATH
SMPMGR = os.environ.get("SMPMGR") or (
    os.path.join(os.environ["ZOM_VENV"], "bin", "smpmgr") if os.environ.get("ZOM_VENV")
    else "smpmgr")
CLIENT_IP = "127.0.0.2"
BANNER = re.compile(r"Booting Zephyr OS build (\S+)")


def nm(elf):
    out = subprocess.run(["m68k-zephyr-elf-nm", elf], capture_output=True, text=True,
                         check=True).stdout
    return {p[2]: int(p[0], 16) for p in (l.split() for l in out.splitlines()) if len(p) == 3}


class Run:
    def __init__(self, a, tmp):
        self.a = a
        self.tmp = tmp
        self.proc = None
        self.snow = None
        self.syms = nm(a.elf_a)
        self.serial = os.path.join(a.logs, "ota-serial.log")
        self.serial_base = ""  # text of earlier Snow runs (the log restarts)
        self.relay_log = os.path.join(a.logs, "ota-relay.log")
        self.relay = subprocess.Popen(
            [sys.executable, "-u", os.path.join(HERE, "smp_udp_relay.py"),
             "--guest-port", str(a.guest_port), "--client", f"{CLIENT_IP}:1337"],
            stdout=open(self.relay_log, "w"), stderr=subprocess.STDOUT)

    # ---- emulator
    def start(self):
        if os.path.exists(self.serial):
            self.serial_base += open(self.serial, errors="replace").read()
            os.rename(self.serial, self.serial + f".{len(self.serial_base)}")
        snow_bin = os.environ.get("SNOW_HEADLESS", os.path.join(EMU, "bin", "snow-headless"))
        cmd = [snow_bin, "--rom", self.a.rom, "--ram-mb", "4", "--speed", "fast",
               "--control", str(self.a.control), "--hd", f"2={self.a.disk}",
               "--daynaport", "4", "--net", "nat", "--serial-log", self.serial,
               "--mouse", "off"]
        self.proc = subprocess.Popen(cmd, stdout=open(os.path.join(self.a.logs, "ota-snow.log"), "a"),
                                     stderr=subprocess.STDOUT, env=dict(os.environ, TMPDIR=self.tmp))
        for _ in range(100):
            try:
                self.snow = Snow(self.a.control)
                return
            except OSError:
                time.sleep(0.1)
        raise RuntimeError("snow-headless did not start")

    def stop(self):
        if self.snow:
            try:
                self.snow.cmd("quit")
            except Exception:
                pass
            self.snow = None
        if self.proc:
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
            self.proc = None

    def cmd(self, c):
        r = self.snow.cmd(c)
        if r.startswith("error:"):
            raise RuntimeError(f"{c}: {r}")
        return r

    def now(self):
        for tok in self.cmd("info").split():
            if tok.startswith("cycles="):
                return int(tok[7:]) / CPU_HZ
        raise RuntimeError("no cycles in info")

    def wait_for(self, pred, timeout, step_ms=250):
        t0 = self.now()
        while True:
            v = pred()
            if v:
                return v
            if self.now() - t0 > timeout:
                return None
            self.cmd(f"waitms {step_ms}")

    def screen(self):
        f = os.path.join(self.tmp, "mem.bin")
        self.cmd(f"dump {self.syms['mactext_chars']:x} {ROWS * COLS} {f}")
        b = open(f, "rb").read()
        return [b[r * COLS:(r + 1) * COLS].decode("latin-1").rstrip(" \0") for r in range(ROWS)]

    def at_prompt(self):
        scr = self.screen()
        rows = [i for i, l in enumerate(scr) if l.startswith("mac:~$")]
        return bool(rows) and scr[rows[-1]].strip() == "mac:~$"

    def type_line(self, line):
        self.cmd(f"type {line}")
        self.cmd("key return")
        self.cmd("waitms 300")

    def shot(self, name):
        self.cmd(f"screenshot {os.path.join(self.a.shots, name + '.png')}")

    # ---- logs
    def serial_text(self):
        try:
            return open(self.serial, errors="replace").read()
        except FileNotFoundError:
            return ""

    def boots(self):
        return BANNER.findall(self.serial_text())

    def wait_boot(self, n_before, count=1, timeout=900):
        """Wait for `count` new boot banners, then the shell prompt.
        Returns the list of new build names (shorter on timeout)."""
        self.wait_for(lambda: len(self.boots()) >= n_before + count, timeout, step_ms=1000)
        builds = self.boots()[n_before:]
        if len(builds) < count:
            return builds
        self.cmd("waitms 3000")
        return builds if self.wait_for(self.at_prompt, 300, step_ms=1000) else builds + ["no-prompt"]

    def punch(self, timeout=60):
        """`ota punch` until the relay has seen the Mac (DHCP may still be running)."""
        n = open(self.relay_log).read().count("guest ")
        t0 = self.now()
        while self.now() - t0 < timeout:
            self.type_line("clear")
            self.type_line(f"ota punch 10.0.0.1 {self.a.guest_port}")
            self.cmd("waitms 1500")
            if open(self.relay_log).read().count("guest ") > n:
                return True
        return False

    # ---- smpmgr
    def smp(self, *args, timeout=8.0, wall=120, bg=False):
        cmd = [SMPMGR, "--ip", CLIENT_IP, "--mtu", "1024", "--timeout", str(timeout), *args]
        if bg:
            return subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                    env=dict(os.environ, COLUMNS="200"))
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=wall,
                           env=dict(os.environ, COLUMNS="200"))
        out = r.stdout + r.stderr
        with open(os.path.join(self.a.logs, "ota-smpmgr.log"), "a") as f:
            f.write(f"$ {' '.join(cmd)}\n{out}\nrc={r.returncode}\n")
        return r.returncode, out


def image_states(out):
    """Parse smpmgr state-read output into [{slot, version, hash, active, ...}] (strings)."""
    imgs = []
    for m in re.finditer(r"ImageState\((.*?)\n\)", out, re.S):
        d = {}
        for k, v in re.findall(r"(\w+)=(.*?),?\n", m.group(1) + "\n"):
            d[k] = v.strip("'")
        if "hash" in d:
            d["hash"] = re.sub(r"HashBytes\('?([0-9A-Fa-f]*)'?\)", r"\1", d["hash"]).lower()
        imgs.append(d)
    return imgs


def ota_hash(path):
    """SHA-256 TLV of an image written by mkdisk (big-endian MCUboot image)."""
    import struct
    data = open(path, "rb").read()
    hdr_size, img_size = struct.unpack_from(">H", data, 8)[0], struct.unpack_from(">I", data, 12)[0]
    off = hdr_size + img_size
    magic, tot = struct.unpack_from(">HH", data, off)
    assert magic == 0x6907
    p = off + 4
    while p < off + tot:
        t, ln = struct.unpack_from(">HH", data, p)
        if t == 0x10:
            return data[p + 4:p + 4 + ln].hex()
        p += 4 + ln
    raise ValueError("no hash")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--hda-a", required=True)
    ap.add_argument("--elf-a", required=True)
    ap.add_argument("--ota-a", required=True)
    ap.add_argument("--ota-b", required=True)
    ap.add_argument("--shots", default=os.path.join(ROOT, "docs", "screenshots"))
    ap.add_argument("--logs", default=os.environ.get("ZOM_LOGS", os.path.join(ROOT, "build", "logs")))
    ap.add_argument("--rom", default=os.path.join(os.environ.get("ZOM_ROM_DIR", os.path.join(EMU, "roms")),
                                                  "rom-mac_se_fdhd.bin"))
    ap.add_argument("--control", type=int, default=5820)
    ap.add_argument("--guest-port", type=int, default=5821)
    a = ap.parse_args()
    os.makedirs(a.shots, exist_ok=True)
    os.makedirs(a.logs, exist_ok=True)
    for f in ("ota-serial.log", "ota-smpmgr.log", "ota-snow.log"):
        try:
            os.remove(os.path.join(a.logs, f))
        except FileNotFoundError:
            pass
    tmp = tempfile.mkdtemp(prefix="zom-ota-", dir=os.environ.get("TMPDIR", "/tmp"))
    a.disk = os.path.join(tmp, "HD2_512.hda")
    shutil.copy(a.hda_a, a.disk)
    hash_a, hash_b = ota_hash(a.ota_a), ota_hash(a.ota_b)
    bad_a = os.path.join(tmp, "zephyr-ota-corrupt.bin")
    data = bytearray(open(a.ota_a, "rb").read())
    # Inside the payload (the SHA-256 TLV no longer matches), near the end:
    # the "interrupted" step later re-uploads A part way over this slot and
    # must not reach (and repair) the flipped byte.
    data[len(data) * 9 // 10] ^= 0x55
    open(bad_a, "wb").write(data)

    results = []

    def ok(name, cond, detail=""):
        results.append((name, bool(cond)))
        print(f"[{'PASS' if cond else 'FAIL'}] {name} {detail}", flush=True)
        return cond

    run = Run(a, tmp)

    def states():
        rc, out = run.smp("image", "state-read")
        return image_states(out) if rc == 0 else None, out

    def slot(st, n):
        return next((s for s in (st or []) if s.get("slot") == str(n)), {})

    def reset_and_wait(expect_reboots=1):
        n = len(run.boots())
        rc, out = run.smp("os", "reset")
        return rc, run.wait_boot(n, expect_reboots)

    try:
        run.start()
        b = run.wait_boot(0)
        ok("boot_a", b == ["ota-A"], f"first boot: build {b}")
        if b != ["ota-A"]:
            run.shot("ota-boot-fail")
            return 1
        ok("punch", run.punch(), "relay sees the Mac's SMP port")
        rc, out = run.smp("os", "echo", "hello mac")
        ok("smp_echo", rc == 0 and "hello mac" in out, out.strip()[-80:])
        st, out = states()
        s0 = slot(st, 0)
        ok("state_a", s0.get("version") == "1.0.0" and s0.get("active") == "True"
           and s0.get("hash") == hash_a, f"slot0 {s0}")

        # ---- upload B
        t0 = time.time()
        e0 = run.now()
        rc, out = run.smp("image", "upload", "--format", "any", a.ota_b, timeout=15, wall=1800)
        size = os.path.getsize(a.ota_b)
        dt, de = time.time() - t0, run.now() - e0
        ok("upload", rc == 0, f"{size} B in {dt:.0f} s wall / {de:.0f} s emulated "
           f"({size / 1024 / max(de, 1e-3):.1f} KiB/s emulated)")
        st, out = states()
        ok("state_uploaded", slot(st, 1).get("hash") == hash_b and slot(st, 1).get("version", "").startswith("2.0.0"),
           f"slot1 {slot(st, 1)}")

        # ---- test boot of B
        rc, out = run.smp("image", "state-write", hash_b)
        st, out = states()
        ok("pending", slot(st, 1).get("pending") == "True", f"slot1 {slot(st, 1)}")
        rc, builds = reset_and_wait(2)
        log = run.serial_text()
        m = re.findall(r"slot1 image OK \((\d+) bytes, checked in (\d+) ms\)", log)
        ok("switch", m and builds == ["ota-A", "ota-B"],
           f"check {m[-1][1] if m else '?'} ms emulated for {m[-1][0] if m else '?'} B; "
           f"boots after reset: {builds}")
        run.type_line("clear")
        run.type_line("ota status")
        run.cmd("waitms 500")
        run.shot("ota-1-test-boot")
        ok("punch_b", run.punch())
        st, out = states()
        s0, s1 = slot(st, 0), slot(st, 1)
        ok("state_test", s0.get("version", "").startswith("2.0.0") and s0.get("active") == "True"
           and s0.get("confirmed") != "True" and s1.get("confirmed") == "True",
           f"slot0 {s0} slot1 {s1}")

        # ---- not confirmed: reset reverts
        rc, builds = reset_and_wait(1)
        ok("revert", builds == ["ota-A"] and "reverted to the previous image" in run.serial_text(),
           f"boot after unconfirmed reset: {builds}")
        run.type_line("clear")
        run.type_line("ota status")
        run.cmd("waitms 500")
        run.shot("ota-2-reverted")
        ok("punch_a2", run.punch())
        st, out = states()
        ok("state_reverted", slot(st, 0).get("version", "").startswith("1.0.0")
           and slot(st, 1).get("pending") != "True", f"slot0 {slot(st, 0)} slot1 {slot(st, 1)}")

        # ---- test again, confirm, reset: B stays
        rc, out = run.smp("image", "state-write", hash_b)
        rc, builds = reset_and_wait(2)
        ok("test_again", builds[-1:] == ["ota-B"], f"boots {builds}")
        ok("punch_b2", run.punch())
        rc, out = run.smp("image", "state-write", "--confirm")
        ok("confirm", rc == 0 and "running image confirmed" in run.serial_text(), out.strip()[-80:])
        rc, builds = reset_and_wait(1)
        ok("confirmed_stays", builds == ["ota-B"], f"boot after reset: {builds}")
        run.type_line("clear")
        run.type_line("ota status")
        run.cmd("waitms 500")
        run.shot("ota-3-confirmed")
        ok("punch_b3", run.punch())
        st, out = states()
        s0 = slot(st, 0)
        ok("state_confirmed", s0.get("version", "").startswith("2.0.0") and s0.get("confirmed") == "True",
           f"slot0 {s0} slot1 {slot(st, 1)}")

        # ---- corrupt image: rejected, B keeps running
        rc, out = run.smp("image", "upload", "--format", "any", bad_a, timeout=15, wall=1800)
        ok("upload_corrupt", rc == 0, "upload of A with a flipped payload byte")
        rc, out = run.smp("image", "state-write", hash_a)
        rc, builds = reset_and_wait(1)
        log = run.serial_text()
        ok("corrupt_rejected", builds == ["ota-B"] and "hash mismatch" in log
           and "update cancelled" in log, f"boot after reset: {builds}")
        ok("punch_b4", run.punch())
        st, out = states()
        ok("state_after_corrupt", slot(st, 0).get("version", "").startswith("2.0.0")
           and slot(st, 1).get("pending") != "True", f"slot0 {slot(st, 0)} slot1 {slot(st, 1)}")

        # ---- interrupted upload: B keeps running
        p = run.smp("image", "upload", "--format", "any", a.ota_a, timeout=15, bg=True)
        run.cmd("wait 40")
        run.shot("ota-overlay-upload")  # progress box in the top-right corner
        p.send_signal(signal.SIGINT)
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()
        n_cancel = run.serial_text().count("update cancelled")
        rc, out = run.smp("image", "state-write", hash_a)
        marked = rc == 0 and "rc=" not in out.replace(" ", "")
        rc, builds = reset_and_wait(1)
        rejected = run.serial_text().count("update cancelled") > n_cancel
        # Marking can succeed when the slot still ends with an older upload's
        # TLVs; then the SHA-256 check at boot must reject the image.
        ok("interrupted", builds == ["ota-B"] and (not marked or rejected),
           f"partial upload {'marked, rejected at boot' if marked and rejected else 'not markable' if not marked else 'MARKED, NOT REJECTED'}; boot after reset: {builds}")

        # ---- power cycle on the same disk
        run.stop()
        run.start()
        b = run.wait_boot(0)
        ok("power_cycle", b == ["ota-B"], f"cold start: build {b}")
        run.shot("ota-4-power-cycle")
    finally:
        try:
            run.stop()
        finally:
            run.relay.terminate()
            shutil.rmtree(tmp, ignore_errors=True)

    failed = [n for n, r in results if not r]
    print(f"{len(results) - len(failed)}/{len(results)} passed" + (f"; failed: {failed}" if failed else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""End-to-end test of `zweb` (text web browser) in snow-headless.

Chain: Mac SE FDHD ROM -> ZBoot -> Zephyr shell -> `zweb` -> DaynaPORT on
Snow's NAT -> TCP to zwebproxy on the host (guest 10.0.0.1:PORT = host
127.0.0.1:PORT) -> pages rendered to text by the proxy -> Mac screen.
Keys are typed on the emulated ADB keyboard; the screen text is read from
the mactext shadow buffer (ELF symbol mactext_chars); times are emulated
seconds.

Steps (screenshots <shots>/web-<n>-<name>.png):
  1 start     `zweb` -> built-in start page (about:start)
  2 go        G about:test Return -> the proxy's built-in test page
  3 paging    Space -> next screen; B back; Down/Up one line
  4 link      1 Return -> follows link [1] to test page 2
  5 back      H -> test page again, scroll position restored
  6 find      / Macintosh SE Return -> match highlighted; End
  7 field     start page, 2 Return -> prompt for the search field; Esc
  8 search    (external) the search field -> DuckDuckGo lite results
  9 real      (external) G https://example.com/ -> a real https page; U
 10 wiki      (external, --wikipedia) a Wikipedia article (slow in Snow)
 11 quit      Q -> shell; `zweb` again shows the last page without
              loading; Esc -> shell; `zweb 10.0.0.1:PORT about:test2`
              (proxy override + URL argument) and Cmd-Q
 12 shell     `kernel uptime`, `dayna status` after zweb

--boot-only: boot, `zweb` starts and shows its screen, Q back to the shell
(used for the hardware image, which points at 10.0.0.3).

Usage: snow_web.py --elf build/x/zephyr/zephyr.elf --hda build/x/zephyr/zephyr-mac.hda
       --port PORT [--proxy "python3 tools/webproxy/zwebproxy.py --port PORT"]
       [--no-external] [--wikipedia] [--shots DIR] [--logs DIR]
The image must be built with -DEXTRA_CONF_FILE=emu.conf -DCONFIG_MAC_WEB_PROXY_PORT=<port>.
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
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.environ.get("ZEPHYR_ON_MAC", os.path.join(HERE, "..", ".."))
EMU = os.path.join(ROOT, "emu")
sys.path.insert(0, os.path.join(EMU, "scripts"))
sys.path.insert(0, HERE)
from snowctl import Snow  # noqa: E402
from snow_maccon_e2e import Mac, nm, free_port, at_prompt  # noqa: E402

POS = re.compile(r"(\d+)-(\d+)/(\d+) +\d+%")


def png_to_1bit(path):
    """Rewrite an 8-bit RGB(A)/gray PNG (Snow's screenshot) as 1-bit grayscale."""
    data = open(path, "rb").read()
    pos, idat, hdr = 8, b"", None
    while pos < len(data):
        n, typ = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + n]
        if typ == b"IHDR":
            hdr = struct.unpack(">IIBBBBB", chunk)
        elif typ == b"IDAT":
            idat += chunk
        pos += 12 + n
    w, h, depth, ctype = hdr[0], hdr[1], hdr[2], hdr[3]
    if depth != 8 or ctype not in (0, 2, 6):
        return
    bpp = {0: 1, 2: 3, 6: 4}[ctype]
    raw = zlib.decompress(idat)
    stride = w * bpp
    prev = bytearray(stride)
    out = bytearray()
    i = 0
    for _ in range(h):
        f = raw[i]
        line = bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        row = bytearray((w + 7) // 8)
        for x in range(w):
            if line[x * bpp] >= 128:  # white pixel = 1 in grayscale
                row[x >> 3] |= 0x80 >> (x & 7)
        out += b"\0" + row

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 1, 0, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(bytes(out), 9)) + chunk(b"IEND", b""))
    open(path, "wb").write(png)


def status(scr):
    return scr[0]


def bottom(scr):
    return scr[33] if len(scr) > 33 else ""


def body(scr):
    return "\n".join(scr[1:33])


def page_ready(title):
    """Status bar shows the title and a position (= not loading)."""
    return lambda scr: title in status(scr) and POS.search(status(scr)) is not None


def position(scr):
    m = POS.search(status(scr))
    return tuple(int(x) for x in m.groups()) if m else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--hda", required=True)
    ap.add_argument("--port", type=int, default=8023)
    ap.add_argument("--proxy", help="command that starts zwebproxy on --port (else use a running one)")
    ap.add_argument("--no-external", action="store_true", help="skip steps that fetch real web pages")
    ap.add_argument("--wikipedia", action="store_true", help="also load a Wikipedia article (slow in Snow)")
    ap.add_argument("--boot-only", action="store_true")
    ap.add_argument("--shots", default=os.path.join(ROOT, "docs", "screenshots"))
    ap.add_argument("--shot-prefix", default="web")
    ap.add_argument("--logs", default=os.environ.get("ZOM_LOGS", os.path.join(ROOT, "build", "logs")))
    ap.add_argument("--rom", default=os.path.join(os.environ.get("ZOM_ROM_DIR", os.path.join(EMU, "roms")),
                                                  "rom-mac_se_fdhd.bin"))
    ap.add_argument("--boot-timeout", type=float, default=90)
    a = ap.parse_args()

    os.makedirs(a.shots, exist_ok=True)
    os.makedirs(a.logs, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="zom-web-", dir=os.environ.get("TMPDIR", "/tmp"))
    results, metrics = [], {}
    procs = []
    pre = a.shot_prefix

    def ok(name, cond, detail=""):
        results.append((name, bool(cond), detail))
        print(f"[{'PASS' if cond else 'FAIL'}] {name} {detail}", flush=True)
        return cond

    try:
        proxy = {}

        def proxy_start():
            pl = open(os.path.join(a.logs, f"{pre}-proxy.log"), "a")
            proxy["p"] = subprocess.Popen(shlex.split(a.proxy), stdout=pl, stderr=subprocess.STDOUT,
                                          stdin=subprocess.DEVNULL)
            procs.append(proxy["p"])
            for _ in range(50):
                try:
                    socket.create_connection(("127.0.0.1", a.port), 0.2).close()
                    break
                except OSError:
                    time.sleep(0.1)

        def proxy_kill():
            proxy["p"].kill()
            proxy["p"].wait(5)
            procs.remove(proxy["p"])

        if a.proxy:
            open(os.path.join(a.logs, f"{pre}-proxy.log"), "w").close()
            proxy_start()
        ctl = free_port()
        dead_port = free_port()  # nothing listens there
        snow_bin = os.environ.get("SNOW_HEADLESS", os.path.join(EMU, "bin", "snow-headless"))
        serial = os.path.join(a.logs, f"{pre}-serial.log")
        if os.path.exists(serial):
            os.remove(serial)  # snow appends; count this run only
        cmd = [snow_bin, "--rom", a.rom, "--ram-mb", "4", "--speed", "fast", "--control", str(ctl),
               "--hd-copy", "--hd", f"1={a.hda}", "--daynaport", "4", "--net", "nat",
               "--pcap", os.path.join(a.logs, f"{pre}.pcap"),
               "--serial-log", serial, "--mouse", "off"]
        sl = open(os.path.join(a.logs, f"{pre}-snow.log"), "w")
        procs.append(subprocess.Popen(cmd, stdout=sl, stderr=subprocess.STDOUT,
                                      env=dict(os.environ, TMPDIR=tmp)))
        for _ in range(100):
            try:
                snow = Snow(ctl)
                break
            except OSError:
                time.sleep(0.1)
        else:
            sys.exit("snow-headless did not start")
        mac = Mac(snow, nm(a.elf, "mactext_chars"), tmp)
        def shot(n, name):
            path = os.path.join(a.shots, f"{pre}-{n}-{name}.png")
            mac.shot(path)
            png_to_1bit(path)

        def key(k, ms=400):
            mac.cmd(f"key {k}")
            mac.cmd(f"waitms {ms}")

        def typ(t, ms=300):
            mac.cmd(f"type {t}")
            mac.cmd(f"waitms {ms}")

        def wait(pred, timeout=30, step=250):
            return mac.wait_for(pred, timeout, step)

        def shell_cmd(line, expect, timeout=20):
            typ(line)
            key("return", 300)
            return wait(lambda scr: at_prompt(scr) and all(e in "\n".join(scr) for e in expect), timeout)

        def back_in_shell(scr):
            t = "\n".join(scr)
            return at_prompt(scr) and "zweb:" in t and "pages" in t

        # boot
        t0 = mac.now()
        if wait(lambda scr: at_prompt(scr) and "Zephyr shell on the Mac screen" in "\n".join(scr),
                a.boot_timeout, 300) is None:
            ok("boot", False, "no shell prompt")
            shot(0, "boot")
            return 1
        metrics["boot_to_prompt_s"] = round(mac.now() - t0, 2)
        ok("boot", True, f"{metrics['boot_to_prompt_s']} s")

        if a.boot_only:
            typ("zweb")
            key("return", 1000)
            dt = wait(lambda scr: "zweb |" in status(scr), 20)
            ok("zweb_screen", dt is not None, repr(status(mac.screen())))
            mac.cmd("wait 3")
            shot(1, "zweb")
            print("\n".join(mac.screen()[:2] + mac.screen()[33:]))
            key("q", 500)
            ok("zweb_quit", wait(back_in_shell, 30) is not None)
            ok("shell_after", shell_cmd("kernel uptime", ["Uptime:"]) is not None)
            shot(2, "shell")
            return 0 if all(r[1] for r in results) else 1

        # 1 start page
        typ("zweb")
        key("return", 300)
        t1 = mac.now()
        dt = wait(page_ready("zweb start page"), 60)
        # the title bar can be drawn before the body: wait for the text too
        if dt is not None:
            wait(lambda scr: "Text-friendly sites" in body(scr), 10)
        ok("start_page", dt is not None and "Text-friendly sites" in body(mac.screen()),
           f"{dt and round(dt, 2)} s")
        metrics["start_page_s"] = dt and round(mac.now() - t1, 2)
        shot(1, "start")
        if dt is None:
            print(mac.text())
            return 1

        # 2 G about:test
        key("g")
        ok("go_prompt", "URL" in bottom(mac.screen()), repr(bottom(mac.screen())))
        typ("about:test")
        shot(2, "go-prompt")
        key("return", 300)
        dt = wait(page_ready("zweb test page"), 60)
        scr = mac.screen()
        p = position(scr)
        ok("test_page", dt is not None and "zweb test page" in body(scr) and p and p[2] > 60,
           f"{dt and round(dt, 2)} s, {p}")
        ok("unicode_mapped", 'Cafe "quotes" -- dashes & entities <ok>.' in body(scr))
        shot(3, "test-page")

        # 3 paging
        key("space", 300)
        t3 = mac.now()
        wait(lambda scr: (position(scr) or (0,))[0] == 32 and scr[1].startswith("13. List"), 10, 100)
        metrics["page_down_s"] = round(mac.now() - t3 + 0.3, 2)
        scr = mac.screen()
        p = position(scr)
        ok("page_down", p and p[0] == 32 and "List item number" in body(scr),
           f"{p} after {metrics['page_down_s']} s")
        shot(4, "page-down")
        key("b", 300)
        wait(lambda scr: (position(scr) or (0,))[0] == 1, 10, 100)
        p = position(mac.screen())
        ok("page_up", p and p[0] == 1, f"{p}")
        key("down")
        key("down")
        key("up")
        p = position(mac.screen())
        ok("line_scroll", p and p[0] == 2, f"{p}")

        # 4 follow link 1
        key("1", 300)
        ok("link_prompt", "link" in bottom(mac.screen()).lower(), repr(bottom(mac.screen())))
        key("return", 300)
        dt = wait(page_ready("zweb test page 2"), 60)
        ok("follow_link", dt is not None and "Second test page" in body(mac.screen()),
           f"{dt and round(dt, 2)} s")
        shot(5, "link")

        # 5 back (H): scroll position restored
        key("h", 300)
        dt = wait(lambda scr: page_ready("zweb test page")(scr) and "page 2" not in status(scr), 60)
        p = position(mac.screen())
        ok("back", dt is not None and p and p[0] == 2, f"{dt and round(dt, 2)} s, {p}")

        # 6 find on the page, End
        key("/", 300)
        typ("Macintosh SE")
        key("return", 300)
        wait(lambda scr: "found in line" in bottom(scr) and "Macintosh SE" in body(scr), 10, 100)
        scr = mac.screen()
        ok("find", "found in line" in bottom(scr) and "Macintosh SE" in body(scr), repr(bottom(scr)))
        shot(6, "find")
        typ(">", 300)  # (Snow's "key >" sends no shift)
        wait(lambda scr: "END OF TEST PAGE" in body(scr), 10, 100)
        ok("end_key", "END OF TEST PAGE" in body(mac.screen()))

        # 7 form field prompt on the start page
        key("g")
        typ("about:start")
        key("return", 300)
        wait(page_ready("zweb start page"), 60)
        key("2", 200)
        key("return", 300)
        dt = wait(lambda scr: "[2]" in bottom(scr), 30)
        ok("field_prompt", dt is not None, repr(bottom(mac.screen())))
        shot(7, "field")
        key("esc", 300)
        ok("field_cancel", "[2]" not in bottom(mac.screen()), repr(bottom(mac.screen())))

        if a.proxy:
            # 7b the proxy dies while a page arrives (about:slow is sent in
            # small pieces): zweb reconnects by itself, asks for the page again
            # (PAGE), the new proxy has no session (X) and zweb fetches the URL
            key("g")
            typ("about:slow")
            key("return", 300)
            dt = wait(lambda scr: "loading" in status(scr) and "Slow line 5 " in body(scr), 60, 200)
            ok("slow_page_loading", dt is not None, repr(status(mac.screen())))
            reqlog = os.path.join(a.logs, "web-requests.log")
            log0 = os.path.getsize(reqlog) if os.path.exists(reqlog) else 0
            proxy_kill()
            seen = {}

            def note(scr):
                if "retry" in bottom(scr) or "retry" in status(scr):
                    seen["retry"] = bottom(scr) or status(scr)
                return False
            wait(note, 3, 250)
            proxy_start()
            dt = wait(lambda scr: note(scr) or page_ready("zweb slow page")(scr), 120, 500)
            scr = mac.screen()
            ok("reconnect_mid_page", dt is not None and (position(scr) or (0, 0, 0))[2] >= 200,
               f"{position(scr)}, retry seen: {seen.get('retry')!r}")
            typ(">", 300)  # (Snow's "key >" sends no shift)
            ok("slow_page_complete", wait(lambda scr: "END OF SLOW PAGE" in body(scr), 15, 200) is not None)
            shot(14, "reconnected")
            with open(reqlog, errors="replace") as f:
                f.seek(log0)
                log = f.read()  # the restarted proxy's requests
            ok("resume_requests", re.search(r"X page expired.*\| PAGE \d+", log) and
               re.search(r"\| GET about:slow", log), "PAGE (expired) then GET about:slow")
            key("g")
            typ("about:start")
            key("return", 300)
            wait(page_ready("zweb start page"), 60)

        if not a.no_external:
            # 8 web search through the form field (about:search -> DuckDuckGo lite)
            key("2", 200)
            key("return", 300)
            wait(lambda scr: "[2]" in bottom(scr), 30)
            typ("zephyr rtos")
            key("return", 300)
            t8 = mac.now()
            dt = wait(page_ready("DuckDuckGo"), 150, 500)
            scr = mac.screen()
            ok("search", dt is not None and "zephyr" in body(scr).lower(),
               f"{dt and round(dt, 2)} s, {position(scr)}")
            metrics["search_s"] = dt and round(mac.now() - t8, 2)
            shot(8, "search")

            # 9 a real https page via G
            key("g")
            typ("https://example.com/")
            key("return", 300)
            dt = wait(page_ready("Example Domain"), 90, 500)
            ok("real_page", dt is not None and "documentation examples" in body(mac.screen()),
               f"{dt and round(dt, 2)} s")
            shot(9, "example")
            key("u", 300)
            ok("show_url", "https://example.com" in bottom(mac.screen()), repr(bottom(mac.screen())))

            if a.wikipedia:
                key("g")
                typ("https://en.wikipedia.org/wiki/Macintosh_Classic")
                key("return", 300)
                t9 = mac.now()
                dt0 = wait(lambda scr: "Macintosh Classic" in status(scr) and
                           "Also known as" in body(scr), 120, 500)
                shot(10, "wikipedia-loading")
                dt = wait(page_ready("Macintosh Classic - Wikipedia"), 300, 1000)
                ok("wikipedia", dt is not None, f"first screen {dt0 and round(dt0, 1)} s, "
                   f"complete {dt and round(mac.now() - t9, 1)} s, {position(mac.screen())}")
                metrics["wikipedia_first_screen_s"] = dt0 and round(dt0, 1)
                metrics["wikipedia_complete_s"] = dt and round(mac.now() - t9, 1)
                key("space", 300)
                wait(lambda scr: (position(scr) or (0,))[0] == 32, 15, 200)
                mac.cmd("wait 2")  # the status bar is updated after the text
                shot(11, "wikipedia")

        # 11 quit with Q, resume without loading, Esc, URL argument, Cmd-Q
        key("q", 500)
        ok("quit_q", wait(back_in_shell, 30) is not None)
        shot(12, "shell")
        n0 = open(serial, errors="replace").read().count("zweb: page")
        shell_cmd("clear", [])
        typ("zweb")
        key("return", 300)
        dt = wait(lambda scr: "the last page again" in bottom(scr), 20)
        ok("resume", dt is not None, repr(bottom(mac.screen())))
        key("esc", 500)
        ok("quit_esc", wait(back_in_shell, 30) is not None)
        n1 = open(serial, errors="replace").read().count("zweb: page")
        ok("resume_no_load", n1 == n0, f"pages loaded during resume: {n1 - n0}")
        # proxy that is not there: retries, Cmd-. stops them, then the
        # firewall hint after the last retry
        shell_cmd("clear", [])
        typ(f"zweb -p 10.0.0.1:{dead_port} about:test")
        key("return", 300)
        dt = wait(lambda scr: "retry" in bottom(scr), 60, 250)
        ok("dead_proxy_retry", dt is not None, repr(bottom(mac.screen())))
        key("cmd+.", 300)
        dt = wait(lambda scr: "stopped" in bottom(scr), 10, 200)
        ok("cancel_cmd_dot", dt is not None, repr(bottom(mac.screen())))
        key("r", 300)
        dt = wait(lambda scr: "cannot reach proxy" in bottom(scr), 120, 500)
        ok("unreachable_message", dt is not None and "docs/zweb.md" in bottom(mac.screen()),
           f"{dt and round(dt, 1)} s {bottom(mac.screen())!r}")
        shot(15, "unreachable")
        if not a.no_external:
            # a proxy host name, resolved through Snow's NAT DNS. example.com:80
            # accepts the connection and closes it after our HELLO (a port
            # that does not answer would stall Snow's NAT: it connects to the
            # outside world with a blocking 5 s connect in its packet loop)
            key("q", 500)
            wait(back_in_shell, 30)
            shell_cmd("clear", [])
            typ("zweb -p example.com:80 about:test")
            key("return", 300)
            dt = wait(lambda scr: "connection closed" in bottom(scr), 60, 200)
            ok("dns_resolves", dt is not None, f"connected to the resolved address: {bottom(mac.screen())!r}")
            key("cmd+.", 300)
            key("q", 500)
            wait(back_in_shell, 30)
            shell_cmd("clear", [])
            typ("zweb -p no-such-host.invalid about:test")
            key("return", 300)
            dt = wait(lambda scr: "cannot resolve no-such-host.invalid" in bottom(scr), 60, 250)
            ok("dns_unknown_host", dt is not None, repr(bottom(mac.screen())))
        key("q", 500)
        wait(back_in_shell, 30)
        ok("netcfg_dns", shell_cmd("netcfg dns", ["DNS server 10.0.0.1"]) is not None)
        shell_cmd("clear", [])
        typ(f"zweb 10.0.0.1:{a.port} about:test2")
        key("return", 300)
        dt = wait(page_ready("zweb test page 2"), 60)
        ok("url_arg_and_proxy_override", dt is not None, f"{dt and round(dt, 2)} s")
        key("cmd+q", 500)
        ok("quit_cmd_q", wait(back_in_shell, 30) is not None)

        # 12 the shell still works; DaynaPORT counters for the record
        ok("shell_after", shell_cmd("kernel uptime", ["Uptime:"]) is not None)
        shell_cmd("clear", [])
        shell_cmd("dayna status", [], 20)
        m = re.search(r"rx[_ ]?drop\w*\D*(\d+)", mac.text(), re.I)
        if m:
            metrics["dayna_rx_dropped"] = int(m.group(1))
        shot(13, "shell-after")
        with open(serial, errors="replace") as f:
            loads = re.findall(r"zweb: page \d+: (\d+) lines, \d+ links, (\d+) bytes in (\d+) ms", f.read())
        metrics["page_loads"] = [{"lines": int(l), "bytes": int(b), "ms": int(t)} for l, b, t in loads]
        print("---- screen ----")
        print(mac.text())
        return 0 if all(r[1] for r in results) else 1
    finally:
        print("metrics:", json.dumps(metrics))
        with open(os.path.join(a.logs, f"{pre}-result.json"), "w") as f:
            json.dump({"results": results, "metrics": metrics}, f, indent=1)
        for p in reversed(procs):
            p.terminate()
            try:
                p.wait(5)
            except subprocess.TimeoutExpired:
                p.kill()


if __name__ == "__main__":
    sys.exit(main())

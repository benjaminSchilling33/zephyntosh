#!/usr/bin/env python3
"""End-to-end test: maccon native_sim binary against a real macterm.

    python3 -I tests/e2e/maccon_native_e2e.py --exe build/native/zephyr/zephyr.exe \
        --port 2424 [--prompts 2] [--log FILE]

Start macterm first (own instance, never the production one on 2323):
    python3 host/macterm/macterm.py --host 127.0.0.1 --port 2424 \
        --dir /tmp/macterm-test-dir --width 84 --rows 30

--prompts 0  only local/slash commands (no model calls)
--prompts 1  + one tiny real prompt ("Reply with only the word OK, use no tools")
--prompts 2  + a second prompt that is cancelled with Ctrl-C
--macterm "CMD"  the test starts macterm itself (CMD split on blanks) and
             also checks reconnect after a macterm restart
"""
import argparse
import os
import shlex
import subprocess
import sys
import tempfile
import time

import pexpect

PROMPT_RE = r"\r+\n> "


class Step:
    def __init__(self):
        self.ok = []
        self.fail = []

    def check(self, name, fn):
        t0 = time.monotonic()
        try:
            fn()
            self.ok.append(name)
            print(f"PASS {name} ({time.monotonic() - t0:.1f}s)", flush=True)
        except (pexpect.TIMEOUT, pexpect.EOF, AssertionError) as e:
            self.fail.append(name)
            print(f"FAIL {name}: {type(e).__name__} {str(e)[:300]}", flush=True)


def spawn(exe, port, log, extra=()):
    args = [f"--maccon-port={port}", *extra]
    p = pexpect.spawn(exe, args, encoding="latin-1", dimensions=(34, 85),
                      timeout=20, codec_errors="replace")
    p.logfile_read = log
    return p


def sendline(p, s):
    # maccon reads keys one by one from the console UART; type at a
    # moderate pace and finish with Return (CR).
    for ch in s:
        p.send(ch)
        time.sleep(0.005)
    p.send("\r")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--port", type=int, default=2424)
    ap.add_argument("--prompts", type=int, default=2, choices=(0, 1, 2))
    ap.add_argument("--log", default=os.path.join(tempfile.gettempdir(), "maccon-e2e.log"))
    ap.add_argument("--macterm", help="command line to start macterm (enables restart test)")
    a = ap.parse_args()

    mt = [None]

    def macterm_start():
        mt[0] = subprocess.Popen(shlex.split(a.macterm), stdin=subprocess.DEVNULL,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.5)

    def macterm_stop():
        if mt[0]:
            mt[0].terminate()
            mt[0].wait(10)
            mt[0] = None

    if a.macterm:
        macterm_start()
    try:
        return run(a, macterm_start if a.macterm else None, macterm_stop)
    finally:
        macterm_stop()


def run(a, macterm_start, macterm_stop):

    log = open(a.log, "w", encoding="latin-1")
    st = Step()

    # ---- stream terminal (default on native_sim) ----
    p = spawn(a.exe, a.port, log)

    def banner():
        p.expect_exact("[connected to 127.0.0.1:%d]" % a.port)
        p.expect_exact("opencode via macterm  -  /help for commands")
        p.expect(PROMPT_RE)

    def autosize_hidden_and_applied():
        # The /width and /rows replies are filtered; /status proves they
        # reached macterm (84 = 85 columns - margin, 30 rows of output area).
        time.sleep(1.0)
        sendline(p, "/status")
        p.expect(r"screen  : (\d+)x(\d+)")
        w, r = p.match.group(1), p.match.group(2)
        # Stream terminal: no status bar/rule/input rows -> all 34 rows.
        assert (w, r) == ("84", "34"), f"geometry {w}x{r}"
        p.expect(PROMPT_RE)
        log.flush()
        assert "screen: 84x" not in log_text(a.log), "autosize reply not hidden"

    def help_():
        sendline(p, "/help")
        p.expect_exact("Ctrl-C cancels a running reply.")
        p.expect(PROMPT_RE)

    def local_help():
        sendline(p, ":help")
        p.expect_exact("local: :connect [host[:port]] :disconnect")
        time.sleep(0.5)

    def prompt_ok():
        sendline(p, "Reply with only the word OK, use no tools")
        p.expect(r"\r+\nOK\.?\r+\n", timeout=240)
        p.expect(PROMPT_RE, timeout=60)

    def ctrl_c_cancel():
        sendline(p, "Count from 1 to 300, one number per line, use no tools")
        time.sleep(4.0)
        p.send("\x03")
        p.expect_exact("[cancelled]", timeout=30)
        p.expect(PROMPT_RE, timeout=30)

    def ctrl_c_idle():
        # Ctrl-C at an idle prompt: line discarded, still connected.
        for ch in "garbage":
            p.send(ch)
        p.send("\x03")
        time.sleep(0.5)
        sendline(p, "/status")
        p.expect_exact("screen  : 84x34")
        p.expect(PROMPT_RE)

    st.check("banner+connect", banner)
    st.check("autosize /width /rows", autosize_hidden_and_applied)
    st.check("/help", help_)
    st.check(":help (local)", local_help)
    def sessions_new():
        sendline(p, "/sessions")
        p.expect(r"No sessions\.|Use /resume <number>")
        p.expect(PROMPT_RE, timeout=30)
        sendline(p, "/new")
        p.expect_exact("Next prompt starts a new session.")
        p.expect(PROMPT_RE)

    def reconnect():
        macterm_stop()
        p.expect_exact("disconnected: closed by server - retry in")
        macterm_start()
        p.expect_exact("[connected to 127.0.0.1:%d]" % a.port, timeout=30)
        p.expect_exact("opencode via macterm")
        p.expect(PROMPT_RE)
        time.sleep(1.0)
        sendline(p, "/status")
        p.expect_exact("screen  : 84x34")  # autosize sent again
        p.expect(PROMPT_RE)

    st.check("Ctrl-C idle", ctrl_c_idle)
    st.check("/sessions + /new", sessions_new)
    if macterm_start:
        st.check("reconnect after macterm restart", reconnect)
    if a.prompts >= 1:
        st.check("prompt OK", prompt_ok)
    if a.prompts >= 2:
        st.check("Ctrl-C cancel", ctrl_c_cancel)

    def quit_():
        sendline(p, ":quit")
        p.expect_exact("bye")
        p.expect(pexpect.EOF, timeout=10)

    st.check(":quit (clean exit, tty restored)", quit_)
    p.terminate(force=True)

    # ---- ANSI grid terminal (what the Mac screen layout looks like) ----
    p = spawn(a.exe, a.port, log, ["--maccon-term=ansi"])

    def ansi_status_bar():
        # The grid backend sends only changed cells, so the status bar
        # goes "CONNECTING" -> "ED | busy" -> "ready".
        p.expect_exact("maccon | 127.0.0.1:%d | CONNECTING" % a.port)
        p.expect_exact("ED | busy")
        p.expect_exact("opencode via macterm")
        p.expect_exact("ready")
        time.sleep(1.0)
        sendline(p, "/status")
        # 30 = the output area between status bar and rule (rows 2..31)
        p.expect_exact("screen  : 84x30")

    st.check("ANSI grid: status bar + /status", ansi_status_bar)
    p.terminate(force=True)

    log.close()
    print(f"\n{len(st.ok)} passed, {len(st.fail)} failed; log {a.log}")
    return 1 if st.fail else 0


def log_text(path):
    with open(path, encoding="latin-1") as f:
        return f.read()


if __name__ == "__main__":
    sys.exit(main())

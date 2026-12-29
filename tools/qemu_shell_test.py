#!/usr/bin/env python3
"""Drive samples/subsys/shell/shell_module on QEMU non-interactively.

Usage: tools/qemu_shell_test.py [build_dir]   (default: build/shell)
Requires tools/env.sh to be sourced (west + QEMU on the path via the SDK).
"""
import sys
import pexpect

build = sys.argv[1] if len(sys.argv) > 1 else "build/shell"
child = pexpect.spawn("west", ["build", "-d", build, "-t", "run"],
                      encoding="utf-8", timeout=30)
child.logfile_read = sys.stdout
PROMPT = "uart:~\\$ "

def cmd(line, expect):
    # Type slowly-ish; the Goldfish TTY RX path is interrupt driven.
    child.send(line + "\r")
    child.expect(expect)
    child.expect(PROMPT)

child.expect(PROMPT)
cmd("version", r"Zephyr version \S+")
cmd("kernel uptime", r"Uptime: \d+ ms")
cmd("kernel thread list", r"shell_uart")
cmd("demo ping", "pong")
cmd("demo board", r"qemu_m68k")
cmd("kernel cycles", r"cycles: \d+ hw cycles")
cmd("kernel sleep 500", r"(?s).")
print("\n\n*** SHELL TEST PASSED ***")
child.sendcontrol("a")
child.send("x")
child.expect(pexpect.EOF)

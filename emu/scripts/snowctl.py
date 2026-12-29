#!/usr/bin/env python3
"""Tiny client for the snow-headless TCP control port.

Usage:
  snowctl.py [--port 5555] CMD...            # send one command per argument, print replies
  echo -e 'info\\nscreenshot /tmp/x.png' | snowctl.py [--port 5555] -   # commands from stdin

Each command gets exactly one reply, terminated by a line containing only '.'.
Exit status is 1 if any reply starts with 'error:'.

As a library:
  from snowctl import Snow
  s = Snow(5555); print(s.cmd('regs'))
"""
import socket
import sys


class Snow:
    def __init__(self, port=5555, host="127.0.0.1", timeout=None):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.f = self.sock.makefile("rw", encoding="utf-8", newline="\n")

    def cmd(self, line):
        self.f.write(line.rstrip("\n") + "\n")
        self.f.flush()
        out = []
        for l in self.f:
            l = l.rstrip("\n")
            if l == ".":
                break
            out.append(l)
        else:
            raise ConnectionError("snow-headless closed the connection")
        return "\n".join(out)

    def close(self):
        self.sock.close()


def main(argv):
    port = 5555
    if len(argv) >= 2 and argv[0] == "--port":
        port = int(argv[1])
        argv = argv[2:]
    cmds = [l for l in sys.stdin.read().splitlines() if l.strip()] if argv == ["-"] else argv
    s = Snow(port)
    rc = 0
    for c in cmds:
        r = s.cmd(c)
        print(r)
        if r.startswith("error:"):
            rc = 1
    s.close()
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

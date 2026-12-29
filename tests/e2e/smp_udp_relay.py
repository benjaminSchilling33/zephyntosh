#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""UDP relay that lets an SMP client on the host reach the Mac in Snow.

Snow's userland NAT forwards guest -> host UDP (10.0.0.1:PORT -> host
127.0.0.1:PORT) and the replies, but nothing host -> guest. The Mac's
shell command `ota punch 10.0.0.1 <guest-port>` sends one datagram from
its SMP port (1337); its NAT mapping is then used in reverse:

  smpmgr --ip 127.0.0.2  ->  127.0.0.2:1337 (this relay)
     -> from 127.0.0.1:<guest-port> to the NAT socket -> Mac 10.0.0.x:1337
  replies take the same way back.

Usage: smp_udp_relay.py [--guest-port 5821] [--client 127.0.0.2:1337]
Prints "guest <addr>" when the punch arrives. Standard library only.
"""
import argparse
import select
import socket
import sys


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--guest-port", type=int, default=5821)
    ap.add_argument("--client", default="127.0.0.2:1337")
    a = ap.parse_args()
    host, port = a.client.rsplit(":", 1)

    g = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    g.bind(("127.0.0.1", a.guest_port))
    c = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    c.bind((host, int(port)))
    guest = client = None
    print(f"relay: guest side 127.0.0.1:{a.guest_port}, client side {a.client}", flush=True)
    while True:
        r, _, _ = select.select([g, c], [], [])
        if g in r:
            data, src = g.recvfrom(65536)
            if data == b"smp":
                print(f"guest {src[0]}:{src[1]}", flush=True)
                guest = src
            elif client is not None:
                c.sendto(data, client)
        if c in r:
            data, src = c.recvfrom(65536)
            client = src
            if guest is not None:
                g.sendto(data, guest)


if __name__ == "__main__":
    sys.exit(main())

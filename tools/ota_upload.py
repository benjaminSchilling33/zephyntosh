#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""MCUmgr image upload over UDP that survives lost packets.

smpmgr aborts the whole upload when one request times out. On the Mac's
BlueSCSI WiFi link single UDP packets do get lost, so this resends the
same chunk (same offset) until the server answers; the server always
replies with its current offset, so the upload simply continues.

  tools/ota_upload.py 10.0.0.14 build/.../zephyr/zephyr-ota.bin
"""

import argparse
import asyncio
import sys
import time
from hashlib import sha256

from smpclient import SMPClient
from smpclient.exceptions import SMPBadSequence
from smpclient.generics import error, success
from smpclient.requests.image_management import ImageUploadWrite
from smpclient.transport.udp import SMPUDPTransport


async def request_retry(client, req, timeout_s, retries):
    for attempt in range(1, retries + 1):
        try:
            return await client.request(req, timeout_s=timeout_s)
        except (TimeoutError, asyncio.TimeoutError):
            print(f"\n  timeout (attempt {attempt}/{retries}), resending off={req.off}",
                  flush=True)
        except SMPBadSequence:
            # a late reply to an earlier (timed-out) request: drop it, resend
            print(f"\n  stale reply dropped (attempt {attempt}/{retries}), "
                  f"resending off={req.off}", flush=True)
    raise SystemExit(f"giving up after {retries} timeouts at off={req.off}")


async def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("host")
    ap.add_argument("image")
    ap.add_argument("--port", type=int, default=1337)
    ap.add_argument("--mtu", type=int, default=1024)
    ap.add_argument("--timeout", type=float, default=15.0, help="per request, seconds")
    ap.add_argument("--first-timeout", type=float, default=60.0)
    ap.add_argument("--retries", type=int, default=20)
    a = ap.parse_args()

    image = open(a.image, "rb").read()
    client = SMPClient(SMPUDPTransport(mtu=a.mtu), a.host)
    await client.connect()
    t0 = time.monotonic()

    req = client._maximize_upload_packet(
        ImageUploadWrite(off=0, data=b"", image=0, len=len(image),
                         sha=sha256(image).digest(), upgrade=False), image)
    rsp = await request_retry(client, req, a.first_timeout, a.retries)
    while True:
        if error(rsp):
            raise SystemExit(f"server error: {rsp}")
        assert success(rsp)
        off = rsp.off
        dt = time.monotonic() - t0
        print(f"\r  {off:7d}/{len(image)} bytes  {100 * off / len(image):5.1f}%  "
              f"{off / dt if dt else 0:6.0f} B/s", end="", flush=True)
        if off == len(image):
            break
        req = client._maximize_upload_packet(
            ImageUploadWrite(off=off, data=b"",
                             len=len(image) if off == 0 else None,
                             image=0 if off == 0 else None,
                             upgrade=False if off == 0 else None), image)
        rsp = await request_retry(client, req, a.timeout, a.retries)

    print(f"\nupload complete in {time.monotonic() - t0:.0f} s, match={rsp.match}")
    await client.disconnect()
    return 0 if rsp.match in (None, True) else 1


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))

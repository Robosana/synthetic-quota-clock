#!/usr/bin/env python3
"""Client for the clock's QFLASH UDP recovery service (port 6969).

Works with the factory recovery agent and with the main firmware's setup
portal, independently of the HTTP server. Run with --help for commands.
"""
import argparse
import socket
import struct
import sys
import time

DEFAULT_HOST = "192.168.4.1"
DEFAULT_PORT = 6969
BLOCK = 512


def open_sock(host, port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.connect((host, port))
    return s


def recv_reply(sock, timeout):
    sock.settimeout(timeout)
    try:
        data = sock.recv(2048)
    except socket.timeout:
        return None
    return data


def command(host, port, text, timeout=5.0):
    sock = open_sock(host, port)
    sock.send(text.encode())
    data = recv_reply(sock, timeout)
    sock.close()
    if data is None:
        raise SystemExit(f"no reply from {host}:{port} (timeout)")
    return data.decode(errors="replace").strip()


def cmd_status(args):
    print(command(args.host, args.port, "STATUS"))


def cmd_recover(args):
    print(command(args.host, args.port, "RECOVER"))


def cmd_boot(args):
    if args.slot not in ("0", "1"):
        raise SystemExit("slot must be 0 or 1")
    print(command(args.host, args.port, f"BOOT {args.slot}"))


def cmd_flash(args):
    t0 = time.time()
    with open(args.file, "rb") as f:
        data = f.read()
    if not data:
        raise SystemExit("empty file")
    slot = -1 if args.slot == "auto" else int(args.slot)
    sock = open_sock(args.host, args.port)
    sock.send(f"BEGIN {len(data)} {slot}".encode())
    reply = recv_reply(sock, 60.0)
    if reply is None:
        raise SystemExit("device did not answer BEGIN (erase may have timed out)")
    if reply.startswith(b"ERR") or reply.strip() != b"READY":
        raise SystemExit("BEGIN rejected: " + reply.decode(errors="replace").strip())

    blocks = (len(data) + BLOCK - 1) // BLOCK
    print(f"uploading {len(data)} bytes in {blocks} blocks to {args.host}:{args.port}",
          file=sys.stderr)
    last_report = -1
    for i in range(blocks):
        off = i * BLOCK
        chunk = data[off:off + BLOCK]
        pkt = struct.pack(">I", i + 1) + chunk
        acked = False
        for attempt in range(15):
            sock.send(pkt)
            r = recv_reply(sock, 1.5)
            if r is None:
                continue
            if len(r) == 4:
                if struct.unpack(">I", r)[0] == i + 1:
                    acked = True
                    break
                continue
            if r.startswith(b"ERR"):
                raise SystemExit(f"block {i + 1} failed: " + r.decode(errors="replace").strip())
            if r.startswith(b"DONE"):
                # Last block ACK may have been skipped/compressed; treat as complete.
                print(r.decode(errors="replace").strip())
                return
            # Ignore unexpected short/text replies and retry.
        if not acked:
            raise SystemExit(f"block {i + 1}/{blocks} not acknowledged")
        pct = (i + 1) * 100 // blocks
        if pct // 10 != last_report:
            last_report = pct // 10
            print(f"{pct}%", file=sys.stderr)

    # The last block is ACKed before the device finishes; wait for DONE/ERR.
    print(f"upload complete in {time.time() - t0:.1f}s; awaiting finalize result",
          file=sys.stderr)
    deadline = time.time() + args.done_timeout
    while time.time() < deadline:
        r = recv_reply(sock, max(0.5, deadline - time.time()))
        if r is None:
            continue
        text = r.decode(errors="replace").strip()
        if text.startswith("DONE") or text.startswith("ERR") or len(r) != 4:
            print(text)
            return
    raise SystemExit("timed out waiting for final installation result")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--host", default=DEFAULT_HOST)
    ap.add_argument("-p", "--port", type=int, default=DEFAULT_PORT)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("status", help="query device mode/status")
    p.set_defaults(func=cmd_status)

    p = sub.add_parser("flash", help="upload a firmware image")
    p.add_argument("file")
    p.add_argument("--slot", choices=("auto", "0", "1"), default="auto")
    p.add_argument("--done-timeout", type=float, default=240.0,
                   help="seconds to wait for the final DONE/ERR after the last block")
    p.set_defaults(func=cmd_flash)

    p = sub.add_parser("recover", help="erase otadata and reboot into factory recovery")
    p.set_defaults(func=cmd_recover)

    p = sub.add_parser("boot", help="select an OTA slot and reboot")
    p.add_argument("slot", choices=("0", "1"))
    p.set_defaults(func=cmd_boot)

    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()

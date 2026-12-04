#!/usr/bin/env python3
"""Receive the Atom's CSI over UDP: a live motion score, and a CSV if you like.

    ATOM2_OTA_TOKEN=... ./csi-rx.py [--host atom2.local] [--csv out.csv]

It asks the Atom (POST /csi/udp) to stream to this computer, prints one line a
second, and stops the stream on Ctrl-C or kill. Python's standard library
only. The motion score is the same as the Atom's (see main/csi.c).
"""
import argparse
import csv
import math
import os
import signal
import socket
import struct
import time
import urllib.request
from collections import deque

SC = 64
USED = [k for k in range(SC) if 1 <= k <= 26 or 38 <= k <= 63]
FMT = "<4sIIbB%db" % (SC * 2)
SIZE = struct.calcsize(FMT)


def ask(ip, port, token):
    req = urllib.request.Request(
        "http://%s/csi/udp?port=%d" % (ip, port), method="POST", headers={"X-Token": token}
    )
    with urllib.request.urlopen(req, timeout=10) as r:
        return r.read().decode().strip()


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--host", default="atom2.local")
    p.add_argument("--port", type=int, default=5566)
    p.add_argument("--csv", help="write every frame: time, seq, rssi, 64 amplitudes")
    a = p.parse_args()
    token = os.environ.get("ATOM2_OTA_TOKEN")
    if not token:
        raise SystemExit("set ATOM2_OTA_TOKEN")

    # The Atom sends to the address the request came from, and only over IPv4.
    ip = socket.getaddrinfo(a.host, 80, socket.AF_INET)[0][4][0]
    # Listen only on the address this computer uses to reach the Atom.
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    probe.connect((ip, 80))
    local = probe.getsockname()[0]
    probe.close()
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((local, a.port))
    sock.settimeout(1.0)
    print(ask(ip, a.port, token))

    out = None
    if a.csv:
        f = open(a.csv, "w", newline="")
        out = csv.writer(f)
        out.writerow(["t", "seq", "rssi"] + ["a%d" % k for k in range(SC)])

    # kill (SIGTERM) stops the stream too, like Ctrl-C.
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    win = deque(maxlen=100)
    count, lost, last_seq, second = 0, 0, None, time.time()
    try:
        while True:
            try:
                data, _ = sock.recvfrom(512)
            except socket.timeout:
                data = None
            if data and len(data) == SIZE:
                magic, seq, _t, rssi, _ch, *buf = struct.unpack(FMT, data)
                if magic == b"CSI1":
                    if last_seq is not None and seq > last_seq + 1:
                        lost += seq - last_seq - 1
                    last_seq = seq
                    amp = [math.hypot(buf[2 * k], buf[2 * k + 1]) for k in range(SC)]
                    mean = sum(amp[k] for k in USED) / len(USED) or 1
                    win.append([amp[k] / mean for k in USED])
                    count += 1
                    if out:
                        out.writerow(["%.3f" % time.time(), seq, rssi] + ["%.1f" % x for x in amp])
            now = time.time()
            if now - second >= 1:
                score = 0.0
                if len(win) > 1:
                    n = len(win)
                    for col in zip(*win):
                        m = sum(col) / n
                        score += math.sqrt(max(sum(x * x for x in col) / n - m * m, 0))
                    score = score / len(USED) * 1000
                bar = "#" * min(int(score / 5), 60)
                print("%3d Hz  lost %4d  motion %6.1f  %s" % (count, lost, score, bar), flush=True)
                count, second = 0, now
    except KeyboardInterrupt:
        pass
    finally:
        print(ask(ip, 0, token))


if __name__ == "__main__":
    main()

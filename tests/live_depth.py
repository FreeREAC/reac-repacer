#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Pau Aliagas <linuxnow@gmail.com>
"""A depth that was set on the running daemon outlives a change of the sample rate.

The whole program, between two veth pairs in a network namespace of its own. It starts with
a depth of 20 ms at 48 kHz, SIGHUP makes it read 60 ms from a stand-in for uci, and then the
input goes to 96 kHz: the daemon locks every port again, at the depth that is set.

usage: live_depth.py /path/to/reac-repacer     exit 0, 1, or 77 where a namespace cannot be made
"""
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time

SKIP = 77
FRAME = b"\xff" * 6 + b"\x02\0\0\0\0\x09" + b"\x88\x19"


class Sender(threading.Thread):
    """Broadcast audio frames, `pps` of them a second, handed down every 4 ms."""

    def __init__(self, ifname, pps):
        super().__init__(daemon=True)
        self.sock = socket.socket(socket.AF_PACKET, socket.SOCK_RAW)
        self.sock.bind((ifname, 0))
        self.pps = pps

    def run(self):
        counter, due, last = 0, 0.0, time.monotonic()
        while True:
            time.sleep(0.004)
            now = time.monotonic()
            due += (now - last) * self.pps
            last = now
            for _ in range(int(due)):
                self.sock.send(FRAME + counter.to_bytes(2, "little") + bytes(1474) + b"\xc2\xea")
                counter = (counter + 1) & 0xFFFF
            due -= int(due)


def wait_for(path, pattern, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        with open(path, encoding="utf-8", errors="replace") as f:
            m = re.search(pattern, f.read())
        if m:
            return m
        time.sleep(0.1)
    with open(path, encoding="utf-8", errors="replace") as f:
        print(f"FAIL: no /{pattern}/ in {seconds} s; the daemon said:\n{f.read()[-1500:]}")
    sys.exit(1)


def inside(exe):
    for a, b in (("src0", "in0"), ("out0", "far0")):
        subprocess.run(["ip", "link", "add", a, "type", "veth", "peer", "name", b], check=True)
        for i in (a, b):
            subprocess.run(["ip", "link", "set", i, "up"], check=True)
    with tempfile.TemporaryDirectory() as d:
        uci, log = os.path.join(d, "uci"), os.path.join(d, "log")
        with open(uci, "w", encoding="utf-8") as f:
            f.write('#!/bin/sh\ncase "$3" in *.prefill_ms) echo 60;; esac\n')
        os.chmod(uci, 0o755)
        sender = Sender("src0", 4000)
        sender.start()
        with open(log, "w", encoding="utf-8") as out:
            daemon = subprocess.Popen(
                [exe, "--port", "in0:out0", "--prefill-ms", "20", "--no-warm-start", "--forward-only",
                 "--cpu", "0", "--detect-ms", "300"],
                stderr=out, env=dict(os.environ, PATH=d + ":" + os.environ["PATH"]))
        try:
            wait_for(log, r"prefilled, pacing", 40)
            daemon.send_signal(signal.SIGHUP)
            wait_for(log, r"reconfig: prefill=60ms\(80->240 slots\)", 5)
            time.sleep(1)
            sender.pps = 8000
            m = wait_for(log, r"re-locked all ports, period=(\d+) ns, eq_floor=(\d+)", 15)
        finally:
            daemon.kill()
            daemon.wait()
    ms = int(m[1]) * int(m[2]) / 1e6
    print(f"the depth after the change to 96 kHz: {m[2]} frames, {ms:.1f} ms")
    if not 58 <= ms <= 75:
        print("FAIL: 60 ms were set")
        return 1
    print("OK")
    return 0


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--inside":
        return inside(sys.argv[2])
    if not shutil.which("unshare") or not shutil.which("ip"):
        print("SKIP: no unshare or no ip")
        return SKIP
    if subprocess.run(["unshare", "-rn", "true"], stderr=subprocess.DEVNULL, check=False).returncode:
        print("SKIP: unprivileged user and network namespaces are not available")
        return SKIP
    return subprocess.run(["unshare", "-rn", sys.executable, os.path.abspath(__file__), "--inside",
                           os.path.abspath(sys.argv[1])], check=False).returncode


if __name__ == "__main__":
    sys.exit(main())

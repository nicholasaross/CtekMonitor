#!/usr/bin/env python3
"""Record camera streams with each frame's arrival time on the latency clock's time scale.

With latency-clock.py's page on a screen in front of the cameras, every saved frame shows the
clock at the moment it was captured, and its file name is the clock at the moment it finished
arriving here: OUTDIR/<camera>_<SS.mmm>.jpg (mod 100 s, as the page shows it). Latency is the
file name minus the time in the picture. Read a sample of frames by eye.

    python tools/record-latency.py shots/latency                 # ctek-pi and ctek-esp32, 10 s
    python tools/record-latency.py shots/latency -t 20 http://ctek-esp32:8000

This PC's offset from the clock server is measured before and after (lowest of 30 round trips);
the error is at most half that round trip. Uses only the Python standard library.
"""
import argparse
import http.client
import importlib
import os
import sys
import threading
import time
from urllib.parse import urlsplit

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
read_part = importlib.import_module("measure-stream").read_part

DEFAULT_CAMERAS = ["http://ctek-pi:8000", "http://ctek-esp32:8000"]


def clock_offset(host, port, samples=30):
    """(server clock minus this PC's clock, round trip) in ms, from the fastest sample."""
    conn = http.client.HTTPConnection(host, port, timeout=5)
    best = (float("inf"), 0.0)
    for _ in range(samples):
        t0 = time.perf_counter()
        w0 = time.time() * 1000
        conn.request("GET", "/time")
        server = float(conn.getresponse().read())
        rtt = (time.perf_counter() - t0) * 1000
        best = min(best, (rtt, server - (w0 + rtt / 2)))
    conn.close()
    return best[1], best[0]


def record(base, outdir, seconds, offset, counts):
    u = urlsplit(base)
    name = u.hostname
    conn = http.client.HTTPConnection(u.hostname, u.port or 80, timeout=10)
    conn.request("GET", "/stream.mjpg")
    resp = conn.getresponse()
    end = time.time() + seconds
    counts[name] = 0
    while time.time() < end:
        data = read_part(resp)
        if data is None:
            break
        arrived = (time.time() * 1000 + offset) % 100000
        with open(os.path.join(outdir, f"{name}_{arrived / 1000:06.3f}.jpg"), "wb") as f:
            f.write(data)
        counts[name] += 1
    conn.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("outdir", help="folder for the frames")
    ap.add_argument("cameras", nargs="*", default=DEFAULT_CAMERAS,
                    help="base URLs (default: %(default)s)")
    ap.add_argument("-t", "--seconds", type=float, default=10, help="how long to record")
    ap.add_argument("--clock", default="ctek-pi:8080", help="latency-clock.py's host:port")
    args = ap.parse_args()

    host, _, port = args.clock.partition(":")
    port = int(port or 8080)
    os.makedirs(args.outdir, exist_ok=True)
    off1, rtt1 = clock_offset(host, port)
    print(f"clock minus this PC: {off1:+.1f} ms (round trip {rtt1:.1f} ms)")
    counts = {}
    threads = [threading.Thread(target=record, args=(c, args.outdir, args.seconds, off1, counts))
               for c in args.cameras]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    off2, rtt2 = clock_offset(host, port)
    print(f"afterwards:          {off2:+.1f} ms (round trip {rtt2:.1f} ms), "
          f"drift {off2 - off1:+.1f} ms")
    for name, n in counts.items():
        print(f"{name}: {n} frames")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Measure MJPEG camera streams side by side: frame rate, timing, frame size, bandwidth.

All streams are read at the same time, so they see the same network conditions.

    python tools/measure-stream.py                      # ctek-pi and ctek-esp32, 30 s
    python tools/measure-stream.py -t 60 --save shots   # also save one frame from each
    python tools/measure-stream.py http://ctek-pi:8000  # just one camera

Uses only the Python standard library.
"""
import argparse
import http.client
import os
import statistics
import sys
import threading
import time
from urllib.parse import urlsplit

DEFAULT_CAMERAS = ["http://ctek-pi:8000", "http://ctek-esp32:8000"]


def jpeg_size(data):
    """Return (width, height) from a JPEG's start-of-frame marker, or None."""
    i = 2
    while i + 9 < len(data):
        if data[i] != 0xFF:
            return None
        marker = data[i + 1]
        length = int.from_bytes(data[i + 2:i + 4], "big")
        if marker in (0xC0, 0xC1, 0xC2):
            return int.from_bytes(data[i + 7:i + 9], "big"), int.from_bytes(data[i + 5:i + 7], "big")
        i += 2 + length
    return None


def read_part(resp):
    """Read one part of a multipart/x-mixed-replace stream. Returns the JPEG bytes or None."""
    line = resp.readline()
    while line and not line.startswith(b"--"):
        line = resp.readline()
    if not line:
        return None
    length = None
    while True:
        line = resp.readline()
        if not line:
            return None
        line = line.strip()
        if not line:
            break
        name, _, value = line.partition(b":")
        if name.strip().lower() == b"content-length":
            length = int(value)
    if length is None:
        return None
    data = resp.read(length)
    return data if len(data) == length else None


class Measurement:
    def __init__(self, base):
        self.base = base.rstrip("/")
        self.name = urlsplit(self.base).netloc
        self.error = None
        self.connect_s = None
        self.first_frame_s = None
        self.snapshot_s = []
        self.times = []
        self.sizes = []
        self.resolution = None
        self.sample = None

    def _get(self, path, timeout=10):
        u = urlsplit(self.base)
        conn = http.client.HTTPConnection(u.hostname, u.port or 80, timeout=timeout)
        conn.request("GET", path)
        return conn, conn.getresponse()

    def snapshots(self, count=5):
        for _ in range(count):
            t0 = time.perf_counter()
            conn, resp = self._get("/snapshot.jpg")
            body = resp.read()
            conn.close()
            if resp.status == 200 and body:
                self.snapshot_s.append(time.perf_counter() - t0)

    def stream(self, seconds):
        t0 = time.perf_counter()
        conn, resp = self._get("/stream.mjpg")
        self.connect_s = time.perf_counter() - t0
        if resp.status != 200:
            raise RuntimeError(f"HTTP {resp.status} {resp.reason}")
        try:
            end = time.perf_counter() + seconds
            while time.perf_counter() < end:
                frame = read_part(resp)
                if frame is None:
                    raise RuntimeError("stream ended")
                now = time.perf_counter()
                if self.first_frame_s is None:
                    self.first_frame_s = now - t0
                    self.resolution = jpeg_size(frame)
                    self.sample = frame
                self.times.append(now)
                self.sizes.append(len(frame))
        finally:
            conn.close()

    def run(self, seconds):
        try:
            self.snapshots()
            self.stream(seconds)
        except Exception as e:  # report it in the table, keep the other cameras going
            self.error = f"{type(e).__name__}: {e}"

    def rows(self):
        """Labels and values for the results table."""
        gaps = [(b - a) * 1000 for a, b in zip(self.times, self.times[1:])]
        span = self.times[-1] - self.times[0] if len(self.times) > 1 else 0
        fps = (len(self.times) - 1) / span if span else 0
        kb = [s / 1024 for s in self.sizes]

        def fmt(v, spec, unit):
            return f"{format(v, spec)} {unit}" if v is not None else "-"

        return [
            ("connect", fmt(self.connect_s and self.connect_s * 1000, ".0f", "ms")),
            ("first frame", fmt(self.first_frame_s and self.first_frame_s * 1000, ".0f", "ms")),
            ("snapshot request (median)",
             fmt(statistics.median(self.snapshot_s) * 1000 if self.snapshot_s else None, ".0f", "ms")),
            ("resolution", "x".join(map(str, self.resolution)) if self.resolution else "-"),
            ("frames received", str(len(self.times))),
            ("frame rate", f"{fps:.1f} fps"),
            ("frame interval mean", fmt(statistics.mean(gaps) if gaps else None, ".0f", "ms")),
            ("frame interval std dev", fmt(statistics.pstdev(gaps) if gaps else None, ".0f", "ms")),
            ("longest gap", fmt(max(gaps) if gaps else None, ".0f", "ms")),
            ("frame size mean", fmt(statistics.mean(kb) if kb else None, ".1f", "KB")),
            ("frame size min / max",
             f"{min(kb):.1f} / {max(kb):.1f} KB" if kb else "-"),
            ("bandwidth", f"{sum(self.sizes[1:]) / 1024 / span:.0f} KB/s" if span else "-"),
            ("error", self.error or "none"),
        ]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cameras", nargs="*", default=DEFAULT_CAMERAS,
                    help="base URLs (default: %(default)s)")
    ap.add_argument("-t", "--seconds", type=float, default=30, help="how long to read each stream")
    ap.add_argument("--save", metavar="DIR", help="save the first frame from each camera here")
    args = ap.parse_args()

    ms = [Measurement(c) for c in args.cameras]
    print(f"Reading {len(ms)} stream(s) for {args.seconds:.0f} s ...", file=sys.stderr)
    threads = [threading.Thread(target=m.run, args=(args.seconds,)) for m in ms]
    for t in threads:
        t.start()
    for t in threads:
        t.join()

    table = [[""] + [m.name for m in ms]]
    for i, (label, _) in enumerate(ms[0].rows()):
        table.append([label] + [m.rows()[i][1] for m in ms])
    widths = [max(len(r[c]) for r in table) for c in range(len(table[0]))]
    for row in table:
        print("  ".join(cell.ljust(w) for cell, w in zip(row, widths)).rstrip())

    if args.save:
        os.makedirs(args.save, exist_ok=True)
        for m in ms:
            if m.sample:
                path = os.path.join(args.save, m.name.replace(":", "_") + ".jpg")  # no ":" in Windows names
                with open(path, "wb") as f:
                    f.write(m.sample)
                print(f"saved {path}", file=sys.stderr)


if __name__ == "__main__":
    main()

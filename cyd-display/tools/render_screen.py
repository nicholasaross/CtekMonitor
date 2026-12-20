"""render_screen.py - draws the CYD display's screen on the PC, with the display's own code.

The CYD can't send a screenshot, and a photo of its panel is hard to read. This runs
ctek_board.py on CPython against a stand-in display that keeps every pixel sent to it, and saves
them as a PNG. MicroPython's framebuf, uctypes, micropython.const and ticks are replaced by small
CPython versions here; the board's files and RailInfo's shared ones are used unchanged.

    python -I cyd-display/tools/render_screen.py OUT.png [--view zoom|whole|live] [--scale 2]
        [--esp http://ctek-esp32:8000] [--at 2026-12-12T19:59:20 [--log FILE]] [--rssi -72]
        [--panel FILE.rgb565]

Live (the default): /status, then /charges.json (or /history if that has nothing that agrees
with /status) from the ESP32, as the CYD reads them.
--at TIME: the screen as it was at TIME (the ESP32's clock), from the card's log (/log, or
--log FILE). The changes since the ESP32 last started before TIME stand in for /history, and
the last of them for /status. The log has no WiFi strength, so give it with --rssi. That's how
the CYD found stage times until 13 Dec; since then it takes them from /charges.json, which
also leaves out a step lit for under 15 s before the next (step 6 just before Float).

--view live: the camera's picture of the LEDs comes from the ESP32's /panel.rgb565, as the CYD
asks for it (now, even with --at), or from --panel FILE, one saved earlier or made from a
snapshot by tools/test-panel.ps1 --raw.

The PNG holds the RGB565 values the CYD sends. The panel itself shows green more strongly
(make_art.py's --green), so the colours differ a little from the real screen.
"""

import argparse
import calendar
import json
import os
import struct
import sys
import tempfile
import time
import types
import urllib.request
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CYD = os.path.dirname(HERE)
sys.path[:0] = [CYD, os.path.join(CYD, "lib")]


# --- MicroPython stand-ins ---

def _install_shims():
    fb = types.ModuleType("framebuf")
    fb.MONO_HLSB, fb.MONO_HMSB = 3, 4

    class FrameBuffer:
        """The 1-bit formats Writer and ctek_board use: fill, pixel and blit."""

        def __init__(self, buf, width, height, fmt, stride=None):
            self._fb = (buf, width, height, fmt, (width + 7) // 8)

        def _bit(self, x, y):
            _, _, _, fmt, stride = self._fb
            return y * stride + (x >> 3), (0x80 >> (x & 7)) if fmt == fb.MONO_HLSB else 1 << (x & 7)

        def pixel(self, x, y, c=None):
            buf, w, h = self._fb[:3]
            if not (0 <= x < w and 0 <= y < h):
                return None
            i, m = self._bit(x, y)
            if c is None:
                return 1 if buf[i] & m else 0
            buf[i] = buf[i] | m if c else buf[i] & ~m & 0xFF

        def fill(self, c):
            buf = self._fb[0]
            for i in range(len(buf)):
                buf[i] = 0xFF if c else 0

        def blit(self, src, x, y, key=-1, palette=None):
            _, sw, sh = src._fb[:3]
            for sy in range(sh):
                for sx in range(sw):
                    c = src.pixel(sx, sy)
                    if c != key:
                        self.pixel(x + sx, y + sy, c)

    fb.FrameBuffer = FrameBuffer
    uc = types.ModuleType("uctypes")
    uc.bytearray_at = uc.addressof = None          # only CWriter uses them
    mp = types.ModuleType("micropython")
    mp.const = lambda v: v
    cfg = types.ModuleType("ctek_config")          # not the board's: no WiFi, no demo
    cfg.DEMO = False
    sys.modules.update(framebuf=fb, uctypes=uc, micropython=mp, ctek_config=cfg)
    # MicroPython's ticks, and its clock: seconds from an 8-tuple taken as given (no time zone).
    time.ticks_ms = lambda: int(time.monotonic() * 1000)
    time.ticks_diff = lambda a, b: a - b
    time.ticks_add = lambda a, b: a + b
    time.sleep_ms = lambda ms: None


def _micro_time():
    return types.SimpleNamespace(
        mktime=lambda t: calendar.timegm(tuple(t[:6]) + (0, 0, 0)),
        localtime=time.gmtime,
        ticks_ms=time.ticks_ms, ticks_diff=time.ticks_diff, ticks_add=time.ticks_add)


class Screen:
    """Stands in for ili9341.ILI9341: 320x240, big-endian RGB565 written window by window."""

    def __init__(self, width=320, height=240):
        self.width, self.height = width, height
        self.px = bytearray(width * height * 2)

    def block(self, x0, y0, x1, y1, buf):
        w, h, buf = x1 - x0 + 1, y1 - y0 + 1, bytes(buf)
        assert len(buf) == w * h * 2 and 0 <= x0 <= x1 < self.width and 0 <= y0 <= y1 < self.height
        for r in range(h):
            i = ((y0 + r) * self.width + x0) * 2
            self.px[i:i + w * 2] = buf[r * w * 2:(r + 1) * w * 2]

    def fill_rectangle(self, x, y, w, h, colour):
        self.block(x, y, x + w - 1, y + h - 1, bytes((colour >> 8, colour & 0xFF)) * (w * h))

    def png(self, path, scale):
        rows = []
        for y in range(self.height):
            row = bytearray()
            for x in range(self.width):
                v = self.px[(y * self.width + x) * 2] << 8 | self.px[(y * self.width + x) * 2 + 1]
                r, g, b = v >> 11, (v >> 5) & 63, v & 31
                row += bytes(((r << 3 | r >> 2), (g << 2 | g >> 4), (b << 3 | b >> 2))) * scale
            rows += [b"\0" + bytes(row)] * scale

        def chunk(kind, data):
            return struct.pack(">I", len(data)) + kind + data + \
                struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

        with open(path, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n")
            f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", self.width * scale,
                                               self.height * scale, 8, 2, 0, 0, 0)))
            f.write(chunk(b"IDAT", zlib.compress(b"".join(rows), 9)))
            f.write(chunk(b"IEND", b""))


# --- The readings ---

def _get(url):
    with urllib.request.urlopen(url, timeout=30) as r:
        return r.read().decode()


def live(esp):
    status = json.loads(_get(esp + "/status"))
    try:
        charges = json.loads(_get(esp + "/charges.json"))
    except OSError as exc:
        print("charges.json failed:", exc)
        charges = None
    history = json.loads(_get(esp + "/history"))["changes"]
    return status, charges, history


def at(esp, when, log_file, rssi):
    text = open(log_file, encoding="utf-8").read() if log_file else _get(esp + "/log")
    log = [json.loads(line) for line in text.splitlines() if line.strip()]
    stamp = when[:19]
    before = [e for e in log if e.get("time") and e["time"][:19] <= stamp]
    if not before:
        sys.exit("no change in the log before " + when)
    # /history holds only the changes since the ESP32 last started: its uptime drops at a start.
    start = 0
    for k in range(1, len(before)):
        if before[k].get("uptime", 0) < before[k - 1].get("uptime", 0):
            start = k
    history = before[start:][-100:]
    status = dict(history[-1], time=stamp + history[-1]["time"][19:])
    if rssi is not None:
        status["rssi"] = rssi
    return status, history


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("out")
    ap.add_argument("--view", choices=("zoom", "whole", "live"), default="zoom")
    ap.add_argument("--panel", help="with --view live: the picture as a file, not from the ESP32")
    ap.add_argument("--esp", default="http://ctek-esp32:8000")
    ap.add_argument("--at", help="a time on the ESP32's clock, e.g. 2026-12-12T19:59:20")
    ap.add_argument("--log", help="the card's log as a file, instead of the ESP32's /log")
    ap.add_argument("--rssi", type=int, help="the WiFi strength to show, in dBm")
    ap.add_argument("--scale", type=int, default=2, help="pixels per screen pixel (default 2)")
    args = ap.parse_args()

    _install_shims()
    import ctek_art
    import ctek_board
    import ctek_stages
    ctek_board.time = ctek_stages.time = _micro_time()
    # The board's files are at /ctek/...; learning goes to a scratch file, not the board's.
    for name, v in list(ctek_art.VIEWS.items()):
        ctek_art.VIEWS[name] = (os.path.join(CYD, v[0].lstrip("/")),
                                os.path.join(CYD, v[1].lstrip("/"))) + v[2:]
    ctek_stages.LEARNED_FILE = os.path.join(tempfile.mkdtemp(), "learned.json")

    charges = None
    if args.at:
        status, history = at(args.esp, args.at, args.log, args.rssi)
    else:
        status, charges, history = live(args.esp)
        if args.rssi is not None:
            status["rssi"] = args.rssi

    # As ctek_client.run() does: paint, take the reading, then the stage times.
    screen = Screen()
    board = ctek_board.Board(screen)
    board.view = ctek_board.VIEW_ORDER.index(args.view)
    board.repaint()
    board.reading(status)
    if board.stages.want_history():
        if charges and board.stages.from_charges(charges.get("current")):
            print("stages from charges.json:", board.stages.list)
        else:
            board.stages.begin_history()
            for e in history:
                board.stages.history_entry(e)
            board.stages.end_history()
            print("stages from history:", board.stages.list)
        board.redraw_text()
    if board.live_view():
        if args.panel:
            with open(args.panel, "rb") as f:
                board.live_picture(f)
        else:
            url = args.esp + "/panel.rgb565?w=%d&h=%d&green=90" % (screen.width, ctek_board.LIVE_H)
            with urllib.request.urlopen(url, timeout=30) as r:
                board.live_picture(r)
    screen.png(args.out, args.scale)
    print("saved", args.out)


if __name__ == "__main__":
    main()

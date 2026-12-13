"""screenshot.py - reads the CYD's screen back from its display memory, over USB, as a PNG.

    python cyd-display/tools/screenshot.py PORT OUT.png
    python cyd-display/tools/screenshot.py PORT OUT.png --draw whole --at 2026-12-12T19:59:20 --rssi -72

Needs pyserial: run it with the uv mpremote tool's Python (see CLAUDE.md).

It opens the port with DTR and RTS low, so the board isn't reset, and prints the client's log for
a few seconds. Then it stops the client with Ctrl-C (the screen keeps its picture) and runs a few
lines in the raw REPL. They set the display's window and read its memory with RAMRD (0x2E) over
the display's MISO (GPIO 12), a row at a time. After a dummy byte, the ILI9342 sends 3 bytes a
pixel, the top 6 bits of each colour, but each pixel's red comes one pixel late: in the bytes
read, pixel x is red 3x+3, green 3x+1, blue 3x+2. With that, a screen read back matched
render_screen.py's drawing of it exactly. At the end the board is reset, so the client starts
again.

--draw VIEW: first has the board draw VIEW itself with ctek_board.py, from the readings at a
past moment, as render_screen.py --at does, then reads it back. Learning is switched off for it,
so the board's /ctek/learned.json isn't touched.
"""

import argparse
import base64
import os
import sys
import time

import serial

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import render_screen  # noqa: E402  (the PNG writer and the log reader)

READ = r"""
import gc, ubinascii, network
from machine import Pin, SPI
gc.collect()
print('mac', ubinascii.hexlify(network.WLAN(network.STA_IF).config('mac'), ':').decode())
spi = SPI(1, baudrate=10_000_000, polarity=0, phase=0, sck=Pin(14), mosi=Pin(13), miso=Pin(12))
cs = Pin(15, Pin.OUT, value=1)
dc = Pin(2, Pin.OUT, value=1)
def _cmd(c, data):
    cs(0); dc(0); spi.write(bytes((c,))); dc(1); spi.write(data); cs(1)
buf = bytearray(961)
_cmd(0x2A, bytes((0, 0, 1, 63)))
print('BEGIN')
for y in range(240):
    _cmd(0x2B, bytes((0, y, 0, y)))
    cs(0); dc(0); spi.write(b'\x2e'); dc(1)
    spi.read(1)
    spi.readinto(buf)
    cs(1)
    print(ubinascii.b2a_base64(buf).decode(), end='')
print('END')
"""

DRAW = r"""
import gc
gc.collect()
import ctek_stages, ctek_board
from boards import init_display
ctek_stages.Durations.add = lambda self, *a: None
_d, _ = init_display()
_b = ctek_board.Board(_d)
_b.view = %d
_b.repaint()
_b.reading(%r)
_b.stages.begin_history()
for _e in %r:
    _b.stages.history_entry(_e)
_b.stages.end_history()
_b.redraw_text()
del _b, _d
gc.collect()
"""

KEEP = ("valid", "uptime", "step", "stage", "mode", "power", "error", "leds", "time", "since", "rssi")


_pending = [b""]   # read from the board but not yet used


def _until(s, marker, timeout=10):
    """Returns what the board sends up to and including marker; keeps the rest for next time."""
    buf, end = _pending[0], time.time() + timeout
    while marker not in buf:
        if time.time() > end:
            raise TimeoutError("no %r from the board; got %r" % (marker, buf[-200:]))
        buf += s.read(s.in_waiting or 1)
    k = buf.index(marker) + len(marker)
    _pending[0] = buf[k:]
    return buf[:k]


def _exec(s, code, timeout=120):
    """Runs code in the raw REPL; returns its output."""
    for i in range(0, len(code), 128):          # paced, so the board's input buffer keeps up
        s.write(code[i:i + 128].encode())
        time.sleep(0.02)
    s.write(b"\x04")
    _until(s, b"OK", 10)
    out = _until(s, b"\x04", timeout)[:-1]
    err = _until(s, b"\x04", 10)[:-1]
    if err.strip():
        raise RuntimeError(err.decode("utf-8", "replace"))
    return out.decode("utf-8", "replace")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("port")
    ap.add_argument("out")
    ap.add_argument("--draw", choices=("zoom", "whole"))
    ap.add_argument("--at", help="with --draw: a time on the ESP32's clock")
    ap.add_argument("--log", help="with --draw: the card's log as a file, instead of /log")
    ap.add_argument("--rssi", type=int)
    ap.add_argument("--esp", default="http://192.168.1.229:8000")
    ap.add_argument("--scale", type=int, default=2)
    args = ap.parse_args()
    if args.draw and not args.at:
        ap.error("--draw needs --at")

    s = serial.Serial()
    s.port, s.baudrate, s.timeout = args.port, 115200, 0.2
    s.dtr = s.rts = False                        # high would reset the board
    s.open()
    try:
        end = time.time() + 3
        while time.time() < end:
            data = s.read(4096)
            if data:
                sys.stdout.write("log: " + data.decode("utf-8", "replace").replace("\n", "\nlog: "))
        print()
        s.write(b"\r\x03\x03")                   # stop the client
        time.sleep(0.5)
        s.reset_input_buffer()
        _pending[0] = b""
        s.write(b"\r\x01")                       # raw REPL
        _until(s, b"raw REPL; CTRL-B to exit\r\n>")
        if args.draw:
            status, history = render_screen.at(args.esp, args.at, args.log, args.rssi)
            status = {k: status[k] for k in KEEP if k in status}
            history = [{k: e[k] for k in KEEP if k in e} for e in history]
            view = ("zoom", "whole").index(args.draw)
            print(_exec(s, DRAW % (view, status, history)).strip() or "drawn")
        out = _exec(s, READ)
    finally:
        s.write(b"import machine; machine.reset()\x04")   # start the client again
        time.sleep(0.5)
        s.close()

    lines = [line.rstrip("\r") for line in out.split("\n")]
    print(lines[0])                              # the board's MAC
    rows = lines[lines.index("BEGIN") + 1:lines.index("END")]
    assert len(rows) == 240, len(rows)
    screen = render_screen.Screen()
    for y, row in enumerate(rows):
        px = base64.b64decode(row)
        for x in range(320):
            r, g, b = px[3 * x + 3] >> 3, px[3 * x + 1] >> 2, px[3 * x + 2] >> 3
            v = r << 11 | g << 5 | b
            i = (y * 320 + x) * 2
            screen.px[i], screen.px[i + 1] = v >> 8, v & 0xFF
    screen.png(args.out, args.scale)
    print("saved", args.out)


if __name__ == "__main__":
    main()

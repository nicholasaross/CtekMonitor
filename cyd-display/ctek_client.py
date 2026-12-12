# ctek_client.py - the CTEK MXS 5.0 charger on a CYD (ESP32-2432S028), MicroPython.
#
# Shows CTEK's picture of the charger with each of its 14 LEDs drawn lit, off or blinking, as
# the ESP32 camera in the charger box reports them at /status, with the step, program and age
# of the reading as text below. The BOOT button or a tap switches between two views: zoomed on
# the lights, and the whole charger.
#
# Pictures: tools/make_art.py turns the photo into, per view, a base picture with every LED
# off (/ctek/base_<view>.rgb) and each LED's cell lit and unlit (/ctek/leds_<view>.bin), all
# raw big-endian RGB565 as the display driver's block() wants; ctek_art.py says where they go.
# This is an original ESP32 with no PSRAM, so nothing holds a whole screen: the base picture
# streams from flash in 8-row chunks, and a changed LED is one ~1 KB cell.
#
# Text, input and HTTP are RailInfo's CYD client's (D:/Projects/RailInfo/clients/cyd):
# Peter Hinch's Writer draws dotmatrix19 into a 1-bit strip that's coloured as it's sent, a
# region is only resent when its pixels change, and BOOT and the touch screen are polled.
#
# Files: this as /main.py (and /ctek_client.py), ctek_config.py, ctek_art.py, /ctek/*, plus
# RailInfo's boards.py and lib/ (ili9341, writer, dotmatrix19). See deploy.ps1.

import gc
import sys
import json
import time
import network

try:
    import usocket as socket
except ImportError:
    import socket

import framebuf
from machine import Pin, SoftSPI

from ctek_config import WIFI_SSID, WIFI_PASSWORD, STATUS_URL
try:
    from ctek_config import POLL_INTERVAL_S
except ImportError:
    POLL_INTERVAL_S = 5
try:
    from ctek_config import DEMO
except ImportError:
    DEMO = False

from boards import init_display
from ili9341 import color565
from writer import Writer
import dotmatrix19
import ctek_art

FONT = dotmatrix19
VIEW_ORDER = ("zoom", "whole")       # the first is shown at start
SMALL_LINES = {"zoom": 2, "whole": 4}
BIG_SCALE = 2

HTTP_TIMEOUT_S = 4       # the box's WiFi loses packets while charging hard: don't hang
STALE_MS = 15000         # no good reply for this long: say so, in red
BLINK_MS = 500           # a blinking LED's on and off time
TICK_MS = 50             # how often the wait loop runs Board.tick
INPUT_POLL_MS = 15
PRESS_DEBOUNCE_MS = 300
TOUCH_Z_THRESH = 400     # XPT2046 Z1 reads ~0 untouched, several hundred when pressed

WIFI_MAX_ATTEMPTS = 5
WIFI_POLL_COUNT = 20
WIFI_POLL_INTERVAL_MS = 500
WIFI_RETRY_DELAY_S = 5
WIFI_FAIL_SLEEP_S = 10

# Colours (RGB565). This TFT shows green strongly: RailInfo's tuned amber is (255,150,0).
BG = 0x0000
ORANGE = color565(255, 130, 0)
GREEN = color565(110, 230, 0)
RED = color565(255, 0, 0)
WHITE = color565(225, 225, 225)
GREY = color565(140, 140, 140)

PROGRAMS = {"motorcycle": "Motorcycle", "car": "Car", "agm": "AGM", "recond": "Recond"}
N_LEDS = 14
ERROR = 0

# Readings DEMO = True cycles through, to check every LED's look on the panel.
DEMO_LEDS = (
    ("00000000000000", 0, "no step lit"),
    ("01000000000000", 0, "no step lit"),
    ("01111000000110", 3, "Bulk"),
    ("01111111100110", 7, "Float"),
    ("11111111111111", 8, "Pulse"),
    ("bbbbbbbbbbbbbb", 8, "Pulse"),
)


# --- Text ---

class Strip(framebuf.FrameBuffer):
    """A 1-bit drawing strip that Writer renders into; coloured as it's sent to the screen."""

    def __init__(self, width, height):
        self.width = width
        self.height = height
        self._stride = (width + 7) // 8
        self._buf = bytearray(self._stride * height)
        super().__init__(self._buf, width, height, framebuf.MONO_HLSB)


def _writer(strip):
    wri = Writer(strip, FONT, verbose=False)
    wri.set_clip(True, True, False)  # clip rows and columns, no wrap
    return wri


def _fit(wri, s, max_px):
    while len(s) > 1 and wri.stringlen(s) > max_px:
        s = s[:-1]
    return s


def _draw(wri, x, s):
    Writer.set_textpos(wri.device, 0, x)
    wri.printstring(s, False)


def _clock(iso, n=8):
    """'2026-12-12T17:32:05+00:00' -> '17:32:05' (n=8) or '17:32' (n=5); '' if none."""
    return iso[11:11 + n] if iso and len(iso) >= 19 else ""


def _ago(ms):
    s = ms // 1000
    if s < 120:
        return "%d s" % s
    m = s // 60
    if m < 120:
        return "%d min" % m
    return "%d h %d min" % (m // 60, m % 60)


def _program(mode):
    if not mode or mode == "none":
        return "No program lit"
    return " + ".join(PROGRAMS.get(m, m) for m in mode.split("+"))


def _state(code):
    return "on" if code == "1" else "blinking" if code == "b" else "off"


# --- The screen ---

class Board:
    def __init__(self, display):
        self.d = display
        w = display.width
        h = FONT.height() + 1     # Writer needs the strip taller than the font
        self.small = Strip(w, h)
        self.big = Strip(w // BIG_SCALE, h)
        self.wri_small = _writer(self.small)
        self.wri_big = _writer(self.big)
        self._rgb = bytearray(w * h * BIG_SCALE * 2)  # a coloured line, the big one's size
        self._chunk = bytearray(w * 8 * 2)                         # 8 rows of picture
        biggest = 0
        for v in ctek_art.VIEWS.values():
            for c in v[4]:
                biggest = max(biggest, c[2] * c[3] * 2)
        self._cell = bytearray(biggest)
        self.view = 0
        self._leds_file = None
        self._cache = {}
        self.data = None          # the last good reading
        self.last_ok = None       # ticks_ms of the last good reply
        self.failed = False       # has a request failed since then?
        self.note = None          # a message for the bottom line (WiFi), or None
        self._drawn = [False] * N_LEDS
        self._phase = True        # blinking LEDs are lit while True
        self._next_blink = time.ticks_ms()

    # --- sending strips, picture and cells ---

    def _blit_strip(self, strip, y, colour, scale):
        """Sends a strip's lit pixels in `colour` (unlit black), scaled up `scale` times, at
        x=0, y. Big-endian RGB565, row by row, as the ILI9342 fills its landscape window."""
        w, h, buf, stride = strip.width, strip.height, strip._buf, strip._stride
        rgb = self._rgb
        hi, lo = colour >> 8, colour & 0xFF
        ow, oh = w * scale, h * scale
        n = ow * oh * 2
        if scale == 1:
            i = 0
            for row in range(h):
                base = row * stride
                for col in range(w):
                    if buf[base + (col >> 3)] & (0x80 >> (col & 7)):
                        rgb[i] = hi
                        rgb[i + 1] = lo
                    else:
                        rgb[i] = 0
                        rgb[i + 1] = 0
                    i += 2
            self.d.block(0, y, ow - 1, y + oh - 1, memoryview(rgb)[:n])
            return
        for k in range(n):
            rgb[k] = 0
        for row in range(h):
            base = row * stride
            for col in range(w):
                if buf[base + (col >> 3)] & (0x80 >> (col & 7)):
                    for dy in range(scale):
                        idx = ((row * scale + dy) * ow + col * scale) * 2
                        for dx in range(scale):
                            rgb[idx] = hi
                            rgb[idx + 1] = lo
                            idx += 2
        self.d.block(0, y, ow - 1, y + oh - 1, memoryview(rgb)[:n])

    def _emit(self, slot, strip, y, colour, scale):
        """Sends a strip only if its pixels or colour changed since it was last sent."""
        snap = bytes(strip._buf)
        if self._cache.get(slot) == (snap, colour):
            return False
        self._blit_strip(strip, y, colour, scale)
        self._cache[slot] = (snap, colour)
        return True

    def _art(self):
        return ctek_art.VIEWS[VIEW_ORDER[self.view]]

    def _picture(self):
        base, leds, w, h, _ = self._art()
        rows = len(self._chunk) // (w * 2)
        mv = memoryview(self._chunk)
        with open(base, "rb") as f:
            y = 0
            while y < h:
                n = min(rows, h - y)
                f.readinto(mv[:w * n * 2])
                self.d.block(0, y, w - 1, y + n - 1, mv[:w * n * 2])
                y += n
        if self._leds_file:
            self._leds_file.close()
        self._leds_file = open(leds, "rb")
        self._drawn = [False] * N_LEDS     # the base picture has every LED off

    def _cell_out(self, i, lit):
        x, y, w, h, offset = self._art()[4][i]
        n = w * h * 2
        mv = memoryview(self._cell)[:n]
        self._leds_file.seek(offset if lit else offset + n)
        self._leds_file.readinto(mv)
        self.d.block(x, y, x + w - 1, y + h - 1, mv)
        self._drawn[i] = lit

    def _leds(self):
        codes = self.data.get("leds", "") if self.data else ""
        if len(codes) != N_LEDS:
            codes = "0" * N_LEDS
        for i in range(N_LEDS):
            c = codes[i]
            lit = c == "1" or (c == "b" and self._phase)
            if lit != self._drawn[i]:
                self._cell_out(i, lit)

    # --- text ---

    def _layout(self):
        """(slot, y, scale) for each text line under the picture."""
        pic_h = self._art()[3]
        hh = self.small.height
        y = pic_h + 3
        slots = [("big", y, BIG_SCALE)]
        y += hh * BIG_SCALE + 3
        n = SMALL_LINES[VIEW_ORDER[self.view]]
        pitch = (self.d.height - y) // n
        for k in range(n):
            slots.append((k, y + k * pitch, 1))
        return slots

    def _status_line(self):
        if self.note:
            return (self.note, "", ORANGE)
        if DEMO:
            return ("Demo readings", "", GREY)
        if self.last_ok is None:
            return ("No reply yet", "", RED) if self.failed else ("Asking the charger box", "", GREY)
        age = time.ticks_diff(time.ticks_ms(), self.last_ok)
        last = _clock(self.data.get("time"))
        if age >= STALE_MS:
            return ("No reply for " + _ago(age), ("last " + last[:5]) if last else "", RED)
        rssi = self.data.get("rssi")
        return ("Updated " + last if last else "Updated", "%d dBm" % rssi if rssi else "", GREY)

    def _lines(self):
        """The text: [(left, right, colour)], big line first."""
        d = self.data
        status = self._status_line()
        if not d:
            lines = [("Waiting", "", GREY)]
        elif not d.get("valid"):
            lines = [("Reading LEDs", "", GREY)]
        else:
            step = d.get("step") or 0
            if step:
                lines = [("%d %s" % (step, d.get("stage", "")), "", GREEN if step >= 7 else ORANGE)]
            else:
                lines = [("No step lit", "", WHITE)]
        since = _clock(d.get("since"), 5) if d else ""
        program = _program(d.get("mode")) if d and d.get("valid") else ""
        error = d.get("error", "off") if d else "off"
        if VIEW_ORDER[self.view] == "zoom":
            if error != "off":
                lines.append(("Error light " + error, "", RED))
            else:
                lines.append((program, ("since " + since) if since and program else "", WHITE))
        else:
            if d and d.get("mode", "none") != "none" and \
                    self.wri_small.stringlen("Program: " + program) < self.small.width - 8:
                program = "Program: " + program
            lines.append((program, "", WHITE))
            lines.append((("Last change " + since) if since else "", "", WHITE))
            if d and d.get("valid"):
                lines.append(("Power " + d.get("power", "off"), "Error " + error,
                              RED if error != "off" else WHITE))
            else:
                lines.append(("", "", WHITE))
        lines.append(status)
        return lines

    def _text(self):
        for (slot, y, scale), (left, right, colour) in zip(self._layout(), self._lines()):
            strip = self.big if scale > 1 else self.small
            wri = self.wri_big if scale > 1 else self.wri_small
            strip.fill(0)
            rw = wri.stringlen(right) if right else 0
            if right:
                _draw(wri, strip.width - rw - 1, right)
            if left:
                _draw(wri, 1, _fit(wri, left, strip.width - rw - 8))
            if self._emit(slot, strip, y, colour, scale):
                print("line %s: %s | %s" % (slot, left, right))   # for checking over USB

    # --- what the main loop calls ---

    def repaint(self):
        """Draws the whole screen: the picture, the LEDs and the text."""
        pic_h = self._art()[3]
        self.d.fill_rectangle(0, pic_h, self.d.width, self.d.height - pic_h, BG)
        self._cache = {}
        self._picture()
        self._leds()
        self._text()

    def toggle_view(self):
        self.view = (self.view + 1) % len(VIEW_ORDER)
        print("view ->", VIEW_ORDER[self.view])
        self.repaint()

    def reading(self, data):
        self.data = data
        self.last_ok = time.ticks_ms()
        self.failed = False
        self.note = None
        self._leds()
        self._text()

    def no_reply(self):
        self.failed = True
        self._text()

    def message(self, note):
        self.note = note
        self._text()

    def tick(self):
        """Runs often while waiting: blinks blinking LEDs."""
        now = time.ticks_ms()
        if time.ticks_diff(now, self._next_blink) >= 0:
            self._next_blink = time.ticks_add(now, BLINK_MS)
            self._phase = not self._phase
            if self.data and "b" in self.data.get("leds", ""):
                self._leds()


# --- Input: BOOT button and touch screen, polled (RailInfo's CYD client) ---
# The XPT2046's IRQ line (GPIO36) fires ~9 times a second by itself on the CYD and a real tap
# doesn't pull it low, so a tap is found by reading the touch pressure instead.

class Inputs:
    def __init__(self, cfg):
        self.btn = Pin(cfg["button"], Pin.IN, Pin.PULL_UP)
        self.tspi = SoftSPI(baudrate=1_000_000, polarity=0, phase=0,
                            sck=Pin(cfg["touch_sck"]), mosi=Pin(cfg["touch_mosi"]),
                            miso=Pin(cfg["touch_miso"]))
        self.tcs = Pin(cfg["touch_cs"], Pin.OUT, value=1)
        self._pb = 1
        self._touch = False
        self._last_ms = 0
        self._cmd = b"\xb0"          # XPT2046 Z1
        self._rbuf = bytearray(2)

    def _z1(self):
        self.tcs(0)
        self.tspi.write(self._cmd)
        self.tspi.readinto(self._rbuf)
        self.tcs(1)
        return ((self._rbuf[0] << 8) | self._rbuf[1]) >> 3

    def pressed(self):
        """True on a fresh BOOT press or screen tap (edge-triggered, debounced)."""
        hit = None
        vb = self.btn.value()
        if vb == 0 and self._pb == 1:
            hit = "BOOT"
        self._pb = vb
        z = self._z1()
        touching = z > TOUCH_Z_THRESH
        if touching and not self._touch:
            hit = "tap, pressure %d" % z
        self._touch = touching
        if hit:
            now = time.ticks_ms()
            if time.ticks_diff(now, self._last_ms) > PRESS_DEBOUNCE_MS:
                self._last_ms = now
                print("press:", hit)
                return True
        return False

    def wait(self, secs, on_tick):
        """Waits up to `secs`, running on_tick every TICK_MS; True as soon as there's a press."""
        end = time.ticks_add(time.ticks_ms(), int(secs * 1000))
        next_tick = time.ticks_ms()
        while time.ticks_diff(end, time.ticks_ms()) > 0:
            if self.pressed():
                return True
            if time.ticks_diff(time.ticks_ms(), next_tick) >= 0:
                on_tick()
                next_tick = time.ticks_add(time.ticks_ms(), TICK_MS)
            time.sleep_ms(INPUT_POLL_MS)
        return False


# --- Network ---

def connect_wifi(board):
    wlan = network.WLAN(network.STA_IF)
    wlan.active(True)
    for attempt in range(1, WIFI_MAX_ATTEMPTS + 1):
        if wlan.isconnected():
            return wlan
        board.message("Connecting to WiFi %d/%d" % (attempt, WIFI_MAX_ATTEMPTS))
        try:
            wlan.connect(WIFI_SSID, WIFI_PASSWORD)
        except Exception:
            pass
        for _ in range(WIFI_POLL_COUNT):
            if wlan.isconnected():
                return wlan
            time.sleep_ms(WIFI_POLL_INTERVAL_MS)
        try:
            wlan.disconnect()
        except Exception:
            pass
        if attempt < WIFI_MAX_ATTEMPTS:
            time.sleep(WIFI_RETRY_DELAY_S)
    return None


def http_get_json(url):
    """A minimal HTTP/1.0 GET returning parsed JSON. The URL needs an IP address: MicroPython
    here can't resolve local host names."""
    _, _, rest = url.partition("://")
    hostport, _, path = rest.partition("/")
    host, _, port = hostport.partition(":")
    addr = socket.getaddrinfo(host, int(port) if port else 80)[0][-1]
    s = socket.socket()
    s.settimeout(HTTP_TIMEOUT_S)
    try:
        s.connect(addr)
        s.send(("GET /" + path + " HTTP/1.0\r\nHost: " + host +
                "\r\nConnection: close\r\n\r\n").encode())
        buf = b""
        while True:
            chunk = s.recv(512)
            if not chunk:
                break
            buf += chunk
    finally:
        s.close()
    head, _, body = buf.partition(b"\r\n\r\n")
    status = int(head.split(b" ")[1])
    if status != 200:
        raise OSError("HTTP " + str(status))
    return json.loads(body)


def demo_reading(n):
    codes, step, stage = DEMO_LEDS[n % len(DEMO_LEDS)]
    modes = [m for m, c in zip(("motorcycle", "car", "agm", "recond"), codes[10:]) if c != "0"]
    return {"valid": True, "step": step, "stage": stage, "leds": codes,
            "mode": "+".join(modes) or "none", "power": _state(codes[1]),
            "error": _state(codes[0]), "time": "", "since": "", "rssi": 0}


# --- Main loop ---

def run():
    display, cfg = init_display()
    board = Board(display)
    inputs = Inputs(cfg)
    board.repaint()
    demo_n = 0
    while True:
        wlan = None
        if not DEMO:
            wlan = connect_wifi(board)
            if not wlan:
                board.message("WiFi failed; retrying")
                time.sleep(WIFI_FAIL_SLEEP_S)
                continue
            board.message(None)
        pending = False
        while True:
            # Nothing may escape this loop, or the screen freezes: log, tidy up, carry on.
            try:
                if pending or inputs.pressed():
                    pending = False
                    board.toggle_view()
                if DEMO:
                    board.reading(demo_reading(demo_n))
                    demo_n += 1
                else:
                    try:
                        data = http_get_json(STATUS_URL)
                        board.reading(data)
                        print("step", data.get("step"), data.get("leds"), "rssi", data.get("rssi"),
                              "heap", gc.mem_free())
                    except Exception as exc:
                        print("no reply:", exc)
                        board.no_reply()
                        if not wlan.isconnected():
                            break
                gc.collect()
                pending = inputs.wait(POLL_INTERVAL_S, board.tick)
                if wlan and not wlan.isconnected():
                    break
            except Exception as exc:
                print("loop error:", exc)
                sys.print_exception(exc)
                gc.collect()
                if wlan and not wlan.isconnected():
                    break
                pending = inputs.wait(2, board.tick)


if __name__ == "__main__":
    run()

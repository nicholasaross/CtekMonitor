# ctek_client.py - the CTEK MXS 5.0 charger on a CYD (ESP32-2432S028), MicroPython.
#
# Shows CTEK's picture of the charger with each of its 14 LEDs drawn lit, off or blinking, as
# the ESP32 camera in the charger box reports them at /status, with the step, the ESP32's WiFi
# strength, the program and the age of the reading as text below. Both views also list
# when each stage of this charge began, from the ESP32's /charges.json (or /history), and an
# estimate of when the next one starts, from how long each step has taken before. The BOOT button or a tap switches
# between three views: zoomed on the lights, the whole charger, and the ESP32 camera's own
# picture of the lights, ringed where it reads each one (/panel.rgb565, fetched with each reading).
#
# Pictures: tools/make_art.py turns the photo into, per view, a base picture with every LED
# off (/ctek/base_<view>.rgb) and each LED's cell lit and unlit (/ctek/leds_<view>.bin), all
# raw big-endian RGB565 as the display driver's block() wants; ctek_art.py says where they go.
# This is an original ESP32 with no PSRAM, so nothing holds a whole screen: the base picture
# streams from flash a few rows at a time, and a changed LED is one ~1 KB cell.
#
# Memory: the Python heap starts at 56 KB and grows into the memory the WiFi driver needs
# whenever an allocation won't fit its free space, and never gives it back. So the WiFi driver
# starts first, the code is split into modules small enough to compile without a big peak
# (ctek_board: the screen; ctek_stages: stage times and estimates; this: input, network and
# the main loop), and the screen has one 12 KB buffer.
#
# Text, input and HTTP are RailInfo's CYD client's (D:/Projects/RailInfo/clients/cyd):
# Peter Hinch's Writer draws dotmatrix19 into a 1-bit strip that's coloured as it's sent, a
# region is only resent when its pixels change, and BOOT and the touch screen are polled.
#
# Files: this as /main.py (and /ctek_client.py), ctek_board.py, ctek_stages.py,
# ctek_config.py, ctek_art.py, /ctek/* (and /ctek/learned.json, written here), plus RailInfo's
# boards.py and lib/ (ili9341, writer, dotmatrix19). See deploy.ps1.

import gc
import sys
import json
import time
import esp32
import network

try:
    import usocket as socket
except ImportError:
    import socket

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
HISTORY_URL = STATUS_URL.rsplit("/", 1)[0] + "/history"   # the ESP32's last 100 changes
CHARGES_URL = STATUS_URL.rsplit("/", 1)[0] + "/charges.json"   # each charge, from its card
# The camera's picture of the LEDs for the live view, made on the ESP32 at the size it's shown,
# its green scaled as make_art.py's --green does for the pictures of the other views.
PANEL_URL = STATUS_URL.rsplit("/", 1)[0] + "/panel.rgb565?w=%d&h=%d&green=90"

from boards import init_display
from ctek_board import Board, LIVE_H

HTTP_TIMEOUT_S = 4       # the box's WiFi loses packets while charging hard: don't hang
CHARGES_TIMEOUT_S = 10   # /charges.json reads the card's whole log: 0.34 s for 572 lines
PANEL_TIMEOUT_S = 10     # /panel.rgb565 is ~100 KB
TICK_MS = 50             # how often the wait loop runs Board.tick
INPUT_POLL_MS = 15
PRESS_DEBOUNCE_MS = 300
TOUCH_Z_THRESH = 400     # XPT2046 Z1 reads ~0 untouched, several hundred when pressed

WIFI_MAX_ATTEMPTS = 5
WIFI_POLL_COUNT = 20
WIFI_POLL_INTERVAL_MS = 500
WIFI_RETRY_DELAY_S = 5
WIFI_FAIL_SLEEP_S = 10

# Readings DEMO = True cycles through, to check every LED's look on the panel.
DEMO_LEDS = (
    ("00000000000000", 0, "no step lit"),
    ("01000000000000", 0, "no step lit"),
    ("01111000000110", 3, "Bulk"),
    ("01111111100110", 7, "Float"),
    ("11111111111111", 8, "Pulse"),
    ("bbbbbbbbbbbbbb", 8, "Pulse"),
)


def _idf_free():
    """Free memory outside the Python heap, which the WiFi driver uses, in bytes."""
    return sum(h[1] for h in esp32.idf_heap_info(esp32.HEAP_DATA))


def _state(code):
    return "on" if code == "1" else "blinking" if code == "b" else "off"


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
        board.message("Joining WiFi %d/%d" % (attempt, WIFI_MAX_ATTEMPTS))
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


_addrs = {}   # (host, port) -> address, kept until a connection to it fails


def _http_open(url, timeout=HTTP_TIMEOUT_S):
    """Sends a minimal HTTP/1.0 GET and returns the socket. The host can be a name: the router's
    DNS resolves ctek-esp32, whose address DHCP can change. It's looked up once, and again after
    a connection fails, so a moment's DNS trouble can't stop the polls."""
    _, _, rest = url.partition("://")
    hostport, _, path = rest.partition("/")
    host, _, port = hostport.partition(":")
    key = (host, int(port) if port else 80)
    addr = _addrs.get(key)
    if addr is None:
        addr = _addrs[key] = socket.getaddrinfo(key[0], key[1])[0][-1]
    s = socket.socket()
    s.settimeout(timeout)
    try:
        s.connect(addr)
        s.send(("GET /" + path + " HTTP/1.0\r\nHost: " + host +
                "\r\nConnection: close\r\n\r\n").encode())
    except Exception:
        s.close()
        _addrs.pop(key, None)   # it may have moved: look it up again next time
        raise
    return s


def fetch_history(url, stages):
    """Reads /history into `stages` a line at a time: each change is one line of JSON, and the
    whole reply (up to ~33 KB for 100 changes) wouldn't fit in memory at once."""
    s = _http_open(url)
    try:
        status = s.readline()
        if b" 200 " not in status:
            raise OSError("HTTP " + status.decode().strip())
        while s.readline() not in (b"", b"\r\n"):   # the headers
            pass
        stages.begin_history()
        n = 0
        while True:
            line = s.readline()
            if not line:
                break
            line = line.strip()
            if line.startswith(b'{"seq"'):
                stages.history_entry(json.loads(line[:-1] if line.endswith(b",") else line))
                n += 1
        stages.end_history()
        return n
    finally:
        s.close()


def fetch_charges(url, stages):
    """This charge's stages from /charges.json into `stages`. False if it has none that agree
    with /status, e.g. with no card in the ESP32. Parsed straight from the socket: the reply
    grows with the stage lengths it lists (at most 10 per step), and isn't held whole."""
    s = _http_open(url, CHARGES_TIMEOUT_S)
    try:
        status = s.readline()
        if b" 200 " not in status:
            raise OSError("HTTP " + status.decode().strip())
        while s.readline() not in (b"", b"\r\n"):   # the headers
            pass
        data = json.load(s)
    finally:
        s.close()
    return stages.from_charges(data.get("current"))


def fetch_stages(stages):
    """This charge's stage times: from /charges.json, which the ESP32 works out from its card's
    log and so outlasts its restarts; else from /history, its changes since it last started.
    Returns where they came from."""
    try:
        if fetch_charges(CHARGES_URL, stages):
            return "charges.json"
    except Exception as exc:
        print("charges.json failed:", exc)
    gc.collect()
    return "history (%d changes)" % fetch_history(HISTORY_URL, stages)


def fetch_panel(board):
    """The camera's picture of the LEDs, drawn by the board as it arrives: at 320 x 159 it's
    ~100 KB, which nothing here could hold at once."""
    s = _http_open(PANEL_URL % (board.d.width, LIVE_H), PANEL_TIMEOUT_S)
    try:
        status = s.readline()
        if b" 200 " not in status:
            raise OSError("HTTP " + status.decode().strip())
        while s.readline() not in (b"", b"\r\n"):   # the headers
            pass
        board.live_picture(s)
    finally:
        s.close()


def http_get_json(url):
    """A minimal HTTP/1.0 GET returning parsed JSON."""
    s = _http_open(url)
    try:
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
    clock = "2026-12-12T%02d:%02d:00+00:00" % (17 + n // 20, (n * 3) % 60)  # made-up times
    return {"valid": True, "step": step, "stage": stage, "leds": codes,
            "mode": "+".join(modes) or "none", "power": _state(codes[1]),
            "error": _state(codes[0]), "time": clock, "since": clock, "rssi": -60 - n % 10}


# --- Main loop ---

def run():
    # Start the WiFi driver before anything big is allocated: with no PSRAM, the Python heap
    # grows into the memory the driver needs, and activating it later failed with "WiFi Out of
    # Memory" once the client and its buffers grew.
    gc.collect()
    network.WLAN(network.STA_IF).active(True)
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
                board.message("No WiFi; retrying")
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
                              "heap", gc.mem_free(), "wifi-mem", _idf_free())
                    except Exception as exc:
                        print("no reply:", exc)
                        board.no_reply()
                        if not wlan.isconnected():
                            break
                    else:
                        if board.stages.want_history():
                            gc.collect()
                            try:
                                source = fetch_stages(board.stages)
                                print("stages from %s: %s" % (source, board.stages.list))
                                board.redraw_text()
                            except Exception as exc:
                                print("history failed:", exc)
                                board.stages.history_failed()
                        if board.live_view():
                            gc.collect()
                            t0 = time.ticks_ms()
                            try:
                                fetch_panel(board)
                                print("picture in %d ms" % time.ticks_diff(time.ticks_ms(), t0))
                            except Exception as exc:
                                print("picture failed:", exc)
                                board.picture_failed()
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

# ctek_board.py - the CYD display's screen: the charger picture, its LEDs and the text.
#
# Part of ctek_client.py (see there), split out to keep each module small enough to compile on
# the board without starving the WiFi driver of memory.
#
# Views: "zoom" and "whole" draw CTEK's photo with each LED drawn lit or off. "live" shows the
# ESP32 camera's own picture of the LEDs instead (its /panel.rgb565), turned so steps 1-8 lie
# level and ringed where the ESP32 reads each LED: drawn as it arrives, by live_picture().

import time

import framebuf

from ili9341 import color565
from writer import Writer
import dotmatrix19
import ctek_art
from ctek_stages import Stages, Durations, _clock

try:
    from ctek_config import DEMO
except ImportError:
    DEMO = False



class _Font:
    """dotmatrix19 plus a "~", which it lacks (it draws a box), in the font's own 2-pixel dots:
    low, high, low, high, on the rows the "=" sits on."""

    _TILDE = bytes(b for r in range(18)
                   for b in ((0x33, 0) if r in (6, 7) else (0xCC, 0) if r in (8, 9) else (0, 0)))

    def __getattr__(self, name):
        return getattr(dotmatrix19, name)

    def get_ch(self, ch):
        if ch == "~":
            return memoryview(self._TILDE), 18, 10
        return dotmatrix19.get_ch(ch)


FONT = _Font()
VIEW_ORDER = ("zoom", "whole", "live")   # the first is shown at start
SMALL_LINES = {"zoom": 2, "whole": 4, "live": 2}
LIVE_H = 159             # the live picture's height: the zoomed view's, so the text sits the same
BIG_SCALE = 2
BIG_W = 122              # the big line's source width: 244 px on screen, "1 Desulphation"
WIFI_W = 76              # the WiFi strength's strip, right of the big line: "-100 dBm"
CELL_GAP = 8             # between the two stage-time columns
LEFT_GAP = 6             # between the left-hand text and the stage times

STALE_MS = 15000         # no good reply for this long: say so, in red
BLINK_MS = 500           # a blinking LED's on and off time

# Colours (RGB565). This TFT shows green strongly: RailInfo's tuned amber is (255,150,0).
BG = 0x0000
ORANGE = color565(255, 130, 0)
GREEN = color565(110, 230, 0)
RED = color565(255, 0, 0)
WHITE = color565(225, 225, 225)
GREY = color565(140, 140, 140)

PROGRAMS = {"motorcycle": "Motorcycle", "car": "Car", "agm": "AGM", "recond": "Recond"}
N_LEDS = 14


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


# --- The screen ---

class Board:
    def __init__(self, display):
        self.d = display
        w = display.width
        h = FONT.height() + 1     # Writer needs the strip taller than the font
        # One buffer for everything sent to the screen: a coloured text line (12 KB), the big
        # line in bands, picture rows and LED cells. Allocated first, and no bigger: with no
        # PSRAM, a buffer that won't fit the heap's free space grows the heap into the memory
        # the WiFi driver needs.
        self._buf = bytearray(w * h * 2)
        self.small = Strip(w, h)
        self.big = Strip(BIG_W, h)
        self.wifi = Strip(WIFI_W, h)
        self.wri_small = _writer(self.small)
        self.wri_big = _writer(self.big)
        self.wri_wifi = _writer(self.wifi)
        self.stages = Stages(Durations())
        for v in ctek_art.VIEWS.values():
            for c in v[4]:
                assert c[2] * c[3] * 2 <= len(self._buf), "an LED cell won't fit the buffer"
        self.view = 0
        self._leds_file = None
        self._cache = {}
        self.data = None          # the last good reading
        self.last_ok = None       # ticks_ms of the last good reply
        self.failed = False       # has a request failed since then?
        self.note = None          # a message for the bottom line (WiFi), or None
        self.pic_failed = False   # did the live view's last picture fail?
        self.pic_at = ""          # the reading's time when the last one arrived
        self._drawn = [False] * N_LEDS
        self._phase = True        # blinking LEDs are lit while True
        self._next_blink = time.ticks_ms()

    # --- sending strips, picture and cells ---

    def _blit_strip(self, strip, x, y, parts, scale=1):
        """Sends a strip at x, y: lit pixels coloured, unlit black. `parts` is
        ((first column, colour), ...) in order, the first from column 0; scaled up, only the first
        colour is used. Big-endian RGB565, row by row, as the ILI9342 fills its landscape window."""
        w, h, buf, stride = strip.width, strip.height, strip._buf, strip._stride
        rgb = self._buf
        colour = parts[0][1]
        hi, lo = colour >> 8, colour & 0xFF
        ow, oh = w * scale, h * scale
        n = ow * oh * 2
        if scale == 1:
            starts = [p[0] for p in parts[1:]] + [w]   # where each part ends
            his = [p[1] >> 8 for p in parts]
            los = [p[1] & 0xFF for p in parts]
            i = 0
            for row in range(h):
                base = row * stride
                k, end, hi, lo = 0, starts[0], his[0], los[0]
                for col in range(w):
                    while col >= end:
                        k += 1
                        end, hi, lo = starts[k], his[k], los[k]
                    if buf[base + (col >> 3)] & (0x80 >> (col & 7)):
                        rgb[i] = hi
                        rgb[i + 1] = lo
                    else:
                        rgb[i] = 0
                        rgb[i + 1] = 0
                    i += 2
            self.d.block(x, y, x + ow - 1, y + oh - 1, memoryview(rgb)[:n])
            return
        # Scaled up, it's too big for the buffer at once: send it in bands of source rows.
        band = len(rgb) // (ow * scale * 2)
        for r0 in range(0, h, band):
            rows = min(band, h - r0)
            n = ow * rows * scale * 2
            for k in range(n):
                rgb[k] = 0
            for row in range(rows):
                base = (r0 + row) * stride
                for col in range(w):
                    if buf[base + (col >> 3)] & (0x80 >> (col & 7)):
                        for dy in range(scale):
                            idx = ((row * scale + dy) * ow + col * scale) * 2
                            for dx in range(scale):
                                rgb[idx] = hi
                                rgb[idx + 1] = lo
                                idx += 2
            y0 = y + r0 * scale
            self.d.block(x, y0, x + ow - 1, y0 + rows * scale - 1, memoryview(rgb)[:n])

    def _emit(self, slot, strip, x, y, parts, scale=1):
        """Sends a strip only if its pixels or colours changed since it was last sent."""
        key = (bytes(strip._buf), parts)
        if self._cache.get(slot) == key:
            return False
        self._blit_strip(strip, x, y, parts, scale)
        self._cache[slot] = key
        return True

    def _art(self):
        return ctek_art.VIEWS[VIEW_ORDER[self.view]]

    def live_view(self):
        return VIEW_ORDER[self.view] == "live"

    def _pic_h(self):
        return LIVE_H if self.live_view() else self._art()[3]

    def _picture(self):
        if self.live_view():          # black until the camera's picture arrives
            self.d.fill_rectangle(0, 0, self.d.width, LIVE_H, BG)
            return
        base, leds, w, h, _ = self._art()
        rows = len(self._buf) // (w * 2)
        mv = memoryview(self._buf)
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
        mv = memoryview(self._buf)[:n]
        self._leds_file.seek(offset if lit else offset + n)
        self._leds_file.readinto(mv)
        self.d.block(x, y, x + w - 1, y + h - 1, mv)
        self._drawn[i] = lit

    def _leds(self):
        if self.live_view():          # the camera's picture has its own rings
            return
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
        """Where the text goes under the picture: (big line's y, [each small line's y])."""
        pic_h = self._pic_h()
        big_y = pic_h + 3
        y = big_y + self.small.height * BIG_SCALE + 3
        n = SMALL_LINES[VIEW_ORDER[self.view]]
        pitch = (self.d.height - y) // n
        return big_y, [y + k * pitch for k in range(n)]

    def _fresh(self):
        return self.last_ok is not None and \
            time.ticks_diff(time.ticks_ms(), self.last_ok) < STALE_MS

    def _status_line(self):
        """The bottom line: (text, colour)."""
        if self.note:
            return self.note, ORANGE
        if DEMO:
            return "Demo readings", GREY
        if self.last_ok is None:
            return ("No reply yet", RED) if self.failed else ("Asking the charger box", GREY)
        last = _clock(self.data.get("time"))
        if not self._fresh():
            if last:
                return "No reply since " + last[:5], RED
            return "No reply for " + _ago(time.ticks_diff(time.ticks_ms(), self.last_ok)), RED
        if self.live_view() and self.pic_failed:
            return ("No picture since " + self.pic_at[:5]) if self.pic_at else "No picture yet", ORANGE
        return ("Updated " + last) if last else "Updated", GREY

    def _big_line(self):
        """The step and stage: (text, colour)."""
        d = self.data
        if not d:
            return "Waiting", GREY
        if not d.get("valid"):
            return "Reading LEDs", GREY
        step = d.get("step") or 0
        if step:
            return "%d %s" % (step, d.get("stage", "")), GREEN if step >= 7 else ORANGE
        return "No step lit", WHITE

    def _wifi_text(self):
        """The ESP32's WiFi strength, while its reading is fresh."""
        rssi = self.data.get("rssi") if self.data else None
        return "%d dBm" % rssi if rssi and self._fresh() else ""

    def _stage_cells(self):
        """[(step, rest, colour)]: start times of the newest stages that fit, two per small
        line, oldest first, then the next stage's estimate in grey, e.g. ('3', 'by 17:26'),
        ('4', '17:32'), ('5', '~21:27')."""
        n = 2 * SMALL_LINES[VIEW_ORDER[self.view]]
        eta = self.stages.eta(self.data.get("time") if self.data else None)
        stages = self.stages.list[-(n - 1 if eta else n):]
        cells = [(str(s[0]), ("" if s[2] else "by ") + (s[1] or "--:--"), WHITE) for s in stages]
        if eta:
            cells.append((str(eta[0]), eta[1], GREY))
        return cells

    def _columns(self, rows):
        """The two stage columns' (left, right) edges, or None if empty. Each column is as wide
        as its widest cell; numbers go at the left edge and times at the right, so both line
        up down the column."""
        wri = self.wri_small
        space = wri.stringlen(" ")
        widths = [0, 0]
        for row in rows:
            for c, (step, rest, _) in enumerate(row):
                widths[c] = max(widths[c], wri.stringlen(step) + space + wri.stringlen(rest))
        right = self.small.width - 1
        edges = [None, None]
        for c in (1, 0):
            if widths[c]:
                edges[c] = (right - widths[c], right)
                right -= widths[c] + CELL_GAP
        return edges

    def _small_lines(self):
        """The small lines, [([(text, colour), ...] on the left, [stage cells on the right])],
        and the stage columns' edges."""
        d = self.data
        valid = bool(d and d.get("valid"))
        cells = self._stage_cells()
        rows = [cells[k:k + 2] for k in range(0, 2 * SMALL_LINES[VIEW_ORDER[self.view]], 2)]
        edges = self._columns(rows)
        status = self._status_line()
        program = _program(d.get("mode")) if valid else ""
        error = d.get("error", "off") if d else "off"
        if VIEW_ORDER[self.view] != "whole":      # zoom and live: two lines
            top = ("Error light " + error, RED) if error != "off" else (program, WHITE)
            return [([top], rows[0]), ([status], rows[1])], edges
        since = _clock(d.get("since"), 5) if d else ""
        room = (edges[0][0] if rows[0] else self.small.width) - LEFT_GAP
        if valid and d.get("mode", "none") != "none" and \
                self.wri_small.stringlen("Program: " + program) <= room:
            program = "Program: " + program
        power = [("Power " + d.get("power", "off"), WHITE)] if valid else []
        if error != "off":
            power.append(("Error", RED))         # only when the error light is lit
        return [([(program, WHITE)], rows[0]),
                ([(("Last change " + since) if since else "", WHITE)], rows[1]),
                (power, rows[2]),
                ([status], rows[3])], edges

    def _text(self):
        big_y, ys = self._layout()
        # The big line, with the WiFi strength right of it, on its baseline.
        text, colour = self._big_line()
        self.big.fill(0)
        _draw(self.wri_big, 1, _fit(self.wri_big, text, BIG_W - 1))
        if self._emit("big", self.big, 0, big_y, ((0, colour),), BIG_SCALE):
            print("big:", text)                       # for checking over USB
        wifi = self._wifi_text()
        self.wifi.fill(0)
        if wifi:
            _draw(self.wri_wifi, WIFI_W - self.wri_wifi.stringlen(wifi) - 1, wifi)
        if self._emit("wifi", self.wifi, BIG_W * BIG_SCALE,
                      big_y + FONT.baseline() * (BIG_SCALE - 1), ((0, GREEN),)):
            print("wifi:", wifi)
        # The small lines: coloured text on the left; stage times in two columns on the right.
        wri, strip = self.wri_small, self.small
        gap = wri.stringlen("  ")
        lines, edges = self._small_lines()
        for k, (y, (left, cells)) in enumerate(zip(ys, lines)):
            strip.fill(0)
            split = strip.width
            cell_parts = []
            for c, (step, rest, cell_colour) in enumerate(cells):
                x0, x1 = edges[c]
                _draw(wri, x0, step)
                _draw(wri, x1 - wri.stringlen(rest), rest)
                split = min(split, x0)
                cell_parts.append((x0, cell_colour))
            parts, x = [], 1
            for text, colour in left:
                room = split - LEFT_GAP - x
                if not text or room < 10:
                    continue
                text = _fit(wri, text, room)
                _draw(wri, x, text)
                parts.append((x if parts else 0, colour))
                x += wri.stringlen(text) + gap
            if not parts:
                parts.append((0, WHITE))
            parts += cell_parts
            if self._emit(k, strip, 0, y, tuple(parts)):
                print("line %d: %s | %s" % (k, "  ".join(t for t, c in left),
                                            "  ".join(s + " " + r for s, r, c in cells)))

    # --- what the main loop calls ---

    def repaint(self):
        """Draws the whole screen: the picture, the LEDs and the text."""
        pic_h = self._pic_h()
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
        self.stages.from_status(data)
        self._leds()
        self._text()

    def redraw_text(self):
        self._text()

    def live_picture(self, stream):
        """Draws the camera's picture of the LEDs as it arrives from `stream` (anything with
        readinto): the screen's width by LIVE_H, big-endian RGB565, row by row. It's ~100 KB, so
        it goes through the one buffer a band of rows at a time; cut short, the rows sent stay."""
        w = self.d.width
        band = len(self._buf) // (w * 2)
        mv = memoryview(self._buf)
        y = 0
        while y < LIVE_H:
            rows = min(band, LIVE_H - y)
            n = w * rows * 2
            got = 0
            while got < n:
                k = stream.readinto(mv[got:n])
                if not k:
                    raise OSError("picture cut short at row %d" % (y + got // (w * 2)))
                got += k
            self.d.block(0, y, w - 1, y + rows - 1, mv[:n])
            y += rows
        self.pic_failed = False
        self.pic_at = _clock(self.data.get("time")) if self.data else ""
        self._text()

    def picture_failed(self):
        self.pic_failed = True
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

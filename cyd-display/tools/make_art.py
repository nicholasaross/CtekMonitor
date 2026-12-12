"""make_art.py - builds the CYD's charger pictures from CTEK's product photo of the MXS 5.0.

    D:/Projects/RailInfo/.venv/Scripts/python.exe -I cyd-display/tools/make_art.py [--green 0.9]

Any Python with Pillow will do. Pillow isn't installed for this project, and `uv run --offline
--with pillow` can't resolve it here; RailInfo's venv has it.

The photo is art/mxs5-front.webp (2000x1000). It's the picture the firmware's panel model was
measured on: the LED centres below are MX/MY in esp32-camera-stream/ctek_leds.cpp.

Two views, each 320 px wide, are drawn at the top of the CYD's 320x240 screen:
  zoom   the lights: error, power, MODE, steps 1-8 and the program row
  whole  the whole charger, the white surround turned black

Each LED gets a cell, a rectangle round its centre that no other cell overlaps, in two
versions: on and off. The base picture has every LED off; the CYD draws a cell's on or off
version over it as /status changes. Off steps keep their white ring and number on a dark disc;
on steps are the photo's own, plus a glow kept inside the cell.

Writes (the device's files; commit them, since the deploy doesn't rebuild them):
  ctek_art.py               geometry: picture size, and each cell's place and file offsets
  ctek/base_<view>.rgb      the picture with every LED off: RGB565, big-endian, row by row
  ctek/leds_<view>.bin      for each LED in order, its on cell, then its off cell, same format
and, for checking on the PC (not in git), art/preview/<view>-<reading>.png at 3x.

--green scales the green channel of the device files only (not the previews): the CYD's TFT
shows green strongly, and RailInfo had to cut amber's green from 176 to 150.
"""
import argparse
import os

from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # cyd-display/
SRC = os.path.join(HERE, "art", "mxs5-front.webp")
SCREEN_W = 320

NAMES = ("error", "power", "step1", "step2", "step3", "step4", "step5", "step6", "step7",
         "step8", "motorcycle", "car", "agm", "recond")
# LED centres in the photo's pixels (ctek_leds.cpp MX/MY).
MX = (448, 448, 573, 600, 628, 655, 683, 710, 738, 765, 628, 656, 684, 711)
MY = (434, 549, 443, 443, 443, 443, 443, 443, 443, 443, 563, 563, 563, 563)
ERROR, POWER, STEP1, STEP7, STEP8, MOTORCYCLE, CAR, AGM, RECOND = 0, 1, 2, 8, 9, 10, 11, 12, 13

# Half-size of each LED's cell in photo pixels (x, y). The steps are 27.4 apart and the program
# lights 27.7, so 13 leaves neighbours clear of each other.
def half(i):
    return (12, 12) if i in (ERROR, POWER) else (13, 12)

ORANGE = (255, 140, 20)
GREEN = (160, 220, 50)
RED = (255, 40, 30)

def glow_colour(i):
    if i == ERROR:
        return RED
    if i in (POWER, STEP7, STEP8):
        return GREEN
    return ORANGE

# Crops of the photo for each view: (left, top, right, bottom).
VIEWS = (
    ("zoom", (425, 400, 795, 584)),
    ("whole", (288, 302, 1302, 680)),
)

# Readings for the previews: the /status "leds" codes, 14 characters in NAMES order.
PREVIEWS = {
    "off": "0" * 14,
    "on": "1" * 14,
    "bulk": "01111000000110",   # power, steps 1-3, car + AGM: 12 Dec, 17:26
    "float": "01111111100110",  # power, steps 1-7, car + AGM
}


def clamp(v, lo=0.0, hi=1.0):
    return lo if v < lo else hi if v > hi else v


def lum(p):
    return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]


def coloured(p):
    """How coloured a pixel is, 0..1: 0 for the faceplate's greys, whites and blacks."""
    return clamp((max(p) - min(p) - 25) / 60.0)


def mix(a, b, t):
    return tuple(int(round(x + (y - x) * t)) for x, y in zip(a, b))


def cell_box(i):
    hx, hy = half(i)
    return (MX[i] - hx, MY[i] - hy, MX[i] + hx + 1, MY[i] + hy + 1)


def darken_colour(cell):
    """Turns a lit step's coloured fill dark grey; its white ring and number stay."""
    out = cell.copy()
    px = out.load()
    for y in range(out.height):
        for x in range(out.width):
            p = px[x, y]
            t = coloured(p)
            if t:
                d = lum(p) * 0.3
                px[x, y] = mix(p, (d, d, d), t)
    return out


def paste_dot(cell, dot, radius):
    """Blends a round dot (a cell-sized crop centred on another LED) into the cell's centre."""
    out = cell.copy()
    po, pd = out.load(), dot.load()
    cx, cy = out.width // 2, out.height // 2
    for y in range(out.height):
        for x in range(out.width):
            r = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
            t = clamp(radius + 0.5 - r)   # 1 inside, a 1 px soft edge
            if t:
                po[x, y] = mix(po[x, y], pd[x, y], t)
    return out


def tint_red(cell):
    """The lit orange dot recoloured red, for the error light."""
    out = cell.copy()
    px = out.load()
    for y in range(out.height):
        for x in range(out.width):
            p = px[x, y]
            t = coloured(p)
            if t:
                v = max(p)
                px[x, y] = mix(p, (v, v * 0.18, v * 0.12), t)
    return out


def add_glow(cell, colour, strength=0.6, blur=2.5):
    """Adds a soft halo round the cell's coloured pixels, fading to nothing at the cell's edge."""
    w, h = cell.size
    mask = Image.new("L", cell.size)
    pm, pc = mask.load(), cell.load()
    for y in range(h):
        for x in range(w):
            pm[x, y] = int(255 * coloured(pc[x, y]))
    mask = mask.filter(ImageFilter.GaussianBlur(blur))
    out = cell.copy()
    po, pm = out.load(), mask.load()
    for y in range(h):
        for x in range(w):
            edge = min(x, y, w - 1 - x, h - 1 - y)
            a = strength * pm[x, y] / 255.0 * clamp(edge / 3.0)
            if a > 0.004:
                p = po[x, y]
                po[x, y] = tuple(min(255, int(round(c + k * a))) for c, k in zip(p, colour))
    return out


def build_cells(photo):
    """Returns (off, on): each LED's cell in its off and on versions, at photo resolution."""
    crop = lambda i: photo.crop(cell_box(i))
    unlit_dot = crop(MOTORCYCLE)        # a grey, unlit program light
    lit_orange = crop(CAR)              # the lit car light
    off, on = [], []
    for i in range(len(NAMES)):
        own = crop(i)
        if STEP1 <= i <= STEP8:         # the photo shows every step lit
            off_c, on_c = darken_colour(own), own
        elif i == POWER:                # lit in the photo
            off_c, on_c = paste_dot(own, unlit_dot, 9), own
        elif i == CAR:                  # lit in the photo
            off_c, on_c = paste_dot(own, unlit_dot, 9), own
        elif i == ERROR:                # unlit in the photo
            off_c, on_c = own, paste_dot(own, tint_red(lit_orange), 9)
        else:                           # motorcycle, AGM, recond: unlit in the photo
            off_c, on_c = own, paste_dot(own, lit_orange, 9)
        off.append(off_c)
        on.append(add_glow(on_c, glow_colour(i)))
    return off, on


def black_surround(img):
    """Turns the white background connected to the picture's edge black, and darkens the light
    fringe along it, so the charger sits on black like the rest of the screen."""
    work = img.copy()
    key = (255, 0, 255)
    w, h = work.size
    for x in range(0, w, 20):
        for y in (0, h - 1):
            if min(work.getpixel((x, y))) > 235:
                ImageDraw.floodfill(work, (x, y), key, thresh=60)
    bg = Image.new("L", work.size)
    pb, pw = bg.load(), work.load()
    for y in range(h):
        for x in range(w):
            if pw[x, y] == key:
                pb[x, y] = 255
    band = bg.filter(ImageFilter.MaxFilter(5))
    out = img.copy()
    po, pn = out.load(), band.load()
    for y in range(h):
        for x in range(w):
            if pb[x, y]:
                po[x, y] = (0, 0, 0)
            elif pn[x, y]:
                p = po[x, y]
                k = 1.0 - 0.8 * clamp((lum(p) - 120) / 135.0)
                po[x, y] = tuple(int(c * k) for c in p)
    return out


def screen_cells(box, scale, h):
    """Each LED's cell on screen: (x, y, w, h), rounded outwards, then trimmed to not overlap."""
    cells = []
    for i in range(len(NAMES)):
        l, t, r, b = cell_box(i)
        x0 = int((l - box[0]) * scale)
        y0 = int((t - box[1]) * scale)
        x1 = -int(-(r - box[0]) * scale)   # ceil
        y1 = -int(-(b - box[1]) * scale)
        cells.append([max(0, x0), max(0, y0), min(SCREEN_W, x1), min(h, y1)])
    for i in range(len(cells)):           # neighbours in a row: give the overlap to the left one
        for j in range(len(cells)):
            a, c = cells[i], cells[j]
            if i != j and a[0] < c[0] < a[2] and a[1] < c[3] and c[1] < a[3]:
                c[0] = a[2]
    for i, a in enumerate(cells):
        for j, c in enumerate(cells):
            if i < j:
                assert not (a[0] < c[2] and c[0] < a[2] and a[1] < c[3] and c[1] < a[3]), (i, j)
    return [(x0, y0, x1 - x0, y1 - y0) for x0, y0, x1, y1 in cells]


BAYER = ((0, 8, 2, 10), (12, 4, 14, 6), (3, 11, 1, 9), (15, 7, 13, 5))


def rgb565(img, ox, oy, green):
    """Big-endian RGB565 bytes, ordered-dithered by screen position (ox, oy is the image's
    top-left on screen), so a cell matches the base picture round it exactly."""
    out = bytearray()
    px = img.load()
    for y in range(img.height):
        for x in range(img.width):
            r, g, b = px[x, y]
            d = (BAYER[(oy + y) & 3][(ox + x) & 3] + 0.5) / 16.0 - 0.5
            r5 = int(clamp(r * 31 / 255.0 + d, 0, 31) + 0.5)
            g6 = int(clamp(g * green * 63 / 255.0 + d, 0, 63) + 0.5)
            b5 = int(clamp(b * 31 / 255.0 + d, 0, 31) + 0.5)
            v = (min(r5, 31) << 11) | (min(g6, 63) << 5) | min(b5, 31)
            out += bytes((v >> 8, v & 0xFF))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--green", type=float, default=0.9, help="green scale for the CYD's TFT")
    args = ap.parse_args()

    photo = Image.open(SRC).convert("RGB")
    off, on = build_cells(photo)
    base_src = photo.copy()
    for i in range(len(NAMES)):
        base_src.paste(off[i], cell_box(i)[:2])

    os.makedirs(os.path.join(HERE, "ctek"), exist_ok=True)
    os.makedirs(os.path.join(HERE, "art", "preview"), exist_ok=True)
    art = ["# ctek_art.py - generated by tools/make_art.py; don't edit.",
           "# Per view: (base file, LED file, picture width, picture height,",
           "#            cells: (x, y, w, h, offset of the on version; the off one follows))",
           "VIEWS = {"]
    for name, box in VIEWS:
        scale = SCREEN_W / (box[2] - box[0])
        size = (SCREEN_W, int(round((box[3] - box[1]) * scale)))
        view_src = base_src.crop(box)
        if name == "whole":
            view_src = black_surround(view_src)   # the LED cells are well inside the panel
        base = view_src.resize(size, Image.LANCZOS)
        cells = screen_cells(box, scale, size[1])

        with open(os.path.join(HERE, "ctek", "base_%s.rgb" % name), "wb") as f:
            f.write(rgb565(base, 0, 0, args.green))
        on_cells = []
        rows, offset = [], 0
        with open(os.path.join(HERE, "ctek", "leds_%s.bin" % name), "wb") as f:
            for i, (x, y, w, h) in enumerate(cells):
                lit = view_src.copy()
                lit.paste(on[i], (cell_box(i)[0] - box[0], cell_box(i)[1] - box[1]))
                on_cell = lit.resize(size, Image.LANCZOS).crop((x, y, x + w, y + h))
                on_cells.append(on_cell)
                f.write(rgb565(on_cell, x, y, args.green))
                f.write(rgb565(base.crop((x, y, x + w, y + h)), x, y, args.green))
                rows.append("(%d, %d, %d, %d, %d)" % (x, y, w, h, offset))
                offset += 2 * w * h * 2
        art.append('    "%s": ("/ctek/base_%s.rgb", "/ctek/leds_%s.bin", %d, %d, (' %
                   (name, name, name, size[0], size[1]))
        art += ["        %s,  # %s" % (r, n) for r, n in zip(rows, NAMES)]
        art.append("    )),")

        for label, codes in PREVIEWS.items():
            shot = Image.new("RGB", (SCREEN_W, 240))
            shot.paste(base, (0, 0))
            for i, (x, y, w, h) in enumerate(cells):
                if codes[i] != "0":
                    shot.paste(on_cells[i], (x, y))
            shot = shot.resize((SCREEN_W * 3, 240 * 3), Image.NEAREST)
            shot.save(os.path.join(HERE, "art", "preview", "%s-%s.png" % (name, label)))
        print("%-5s %dx%d, scale %.3f, cells %s" % (name, size[0], size[1], scale,
                                                     " ".join("%dx%d" % c[2:] for c in cells)))
    art.append("}")
    with open(os.path.join(HERE, "ctek_art.py"), "w", newline="\n") as f:
        f.write("\n".join(art) + "\n")


if __name__ == "__main__":
    main()

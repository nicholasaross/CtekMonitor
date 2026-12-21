# CtekMonitor

A camera that reads a battery charger's lights. A CTEK MXS 5.0 sits in a waterproof box
outdoors, charging the car. An ESP32-S3 camera board in the same box reads the charger's LEDs:
the charging step, the program, power and error. It serves the reading as a web page and as
JSON, logs every change to a microSD card, and a small screen indoors (a CYD) shows it.

The project began as CtekPiCamera, with a Raspberry Pi 1 B+ (`ctek-pi`) as the camera. The Pi
and the ESP32 were compared side by side, and the ESP32 was chosen. The Pi's setup and the
comparison are in [docs/raspberry-pi.md](docs/raspberry-pi.md).

The project is under the MIT License ([LICENSE](LICENSE)), except for the work of others listed
in [Files in this folder](#files-in-this-folder).

## How it works, in pictures

### The charger

![The CTEK MXS 5.0](docs/images/ctek-mxs5.jpg)

The MXS 5.0 shows its progress on its lights (CTEK's product photo):
- **Steps 1–8:** along the top row, 1–6 orange and 7–8 green.
- **The program:** below them (motorcycle, car, AGM, Recond).
- **Power:** green, at the lower left. **Error:** red, at the upper left.

See [The MXS 5.0's lights](#the-mxs-50s-lights).

### The box

![The charger box, open on the bench](docs/images/charger-box.jpg)

The box open on the bench:
- **The charger:** along the left side.
- **The 4-way power strip:** across the top, powering the charger and the ESP32's USB-C adapter
  (right, with its cable coiled).
- **The ESP32:** the red board at the bottom right, as far from the charger as the box allows,
  looking across at the charger's lights.

See [The charger box](#the-charger-box-esp32--ctek-mxs-50).

### What the camera sees

![A snapshot from the ESP32 in the closed box](docs/images/esp32-snapshot.jpg)

A snapshot from the ESP32 in the closed box, in Float. At the fixed exposure that brightness
tuning chose, only the lit LEDs show: steps 1–7 in a row (7 is the green one), car and AGM
below, and the green power light on the left.

### What the ESP32 makes of it

![The ESP32's charger page](docs/images/esp32-charger-page.png)

The ESP32's own page, http://ctek-esp32:8000/: the reading at the top, and a circle on each LED,
filled when lit and dashed when off. The ESP32 reads the LEDs itself from every frame, about 10
times a second, so nothing else needs to be running. See
[Reading the lights on the ESP32](#reading-the-lights-on-the-esp32).

![The ESP32's charges page](docs/images/esp32-charges-page.png)

http://ctek-esp32:8000/charges lists every charge in the microSD card's log: when each stage
began and how long it lasted. This is the charge that began on 12 Dec, still in Float the next
afternoon.

### The display indoors

| Zoomed on the lights | The whole charger |
|---|---|
| ![The CYD's zoomed view, drawn on the PC](docs/images/cyd-zoom.png) | ![The CYD's whole view, drawn on the PC](docs/images/cyd-whole.png) |
| ![The CYD's zoomed view, photographed](docs/images/cyd-zoom-photo.jpg) | ![The CYD's whole view, photographed](docs/images/cyd-whole-photo.jpg) |

A CYD (a cheap ESP32 board with a 2.8" screen) asks the ESP32 for the reading every 5 s and
draws the charger with its LEDs as read. A tap switches between the two views pictured here,
and a third: the camera's own picture of the LEDs, ringed where the ESP32 reads each one.
- **Below the picture:** the step and stage, the ESP32's WiFi strength, the program, and when
  each stage of this charge began.
- **The top row** is screenshots, read back from the CYD's display memory over USB
  (`cyd-display/tools/screenshot.py`). The CYD drew them from the readings at 19:58:59 and
  19:59:20 on 12 Dec. `render_screen.py` draws the same on the PC, pixel for pixel.
- **The bottom row** is photos of the screen at those moments. Their blue cast comes from the
  phone's camera: the colours look right on the screen itself.

See [The CYD display](#the-cyd-display-cyd-display).

## Bill of materials

| Part | What it does | Notes | Bought from |
|---|---|---|---|
| CTEK MXS 5.0 | The charger being watched | 12 V, up to 5 A, 8 charging steps. See [The MXS 5.0's lights](#the-mxs-50s-lights) | [Amazon UK](https://www.amazon.co.uk/dp/B00FC42HAA) |
| Waterproof outdoor box, with a 4-way power strip | Holds the charger and the ESP32; the strip powers the charger and the ESP32's USB-C adapter | Its label: IP54 with the lid closed and the cables in its seals, which take cables 6.0–9.8 mm across | [Amazon UK](https://www.amazon.co.uk/dp/B0062GTL42) |
| Freenove ESP32-S3-WROOM camera board, with its camera, a USB-C cable and a microSD card | Reads the charger's lights, serves the pages, logs to the microSD card | Kit FNK0085. The camera is a GC0308 (640×480, no JPEG encoder). `esptool` found an N16R8 module: 16 MB flash, 8 MB PSRAM. The cable is 17 AWG, ~4.5–5 mm across. The card is 1 GB, FAT-formatted; the firmware never formats it. See [Hardware](#hardware) | [Amazon UK](https://www.amazon.co.uk/dp/B0F48DV38M) |
| Clip-on ferrite cores | Keep the charger's noise off the ESP32's WiFi | A 13 mm one on the ESP32's USB-C cable, with 3 turns near the board; others on the charger's leads. See [WiFi in the box](#wifi-in-the-box) | [Amazon UK](https://www.amazon.co.uk/dp/B01MG8GQ1F) |
| CYD (ESP32-2432S028) | The display indoors | An original ESP32 with no PSRAM, a 2.8" 320×240 touch screen. This one's panel is an ILI9342. See [The CYD display](#the-cyd-display-cyd-display) | [Amazon UK](https://www.amazon.co.uk/dp/B0FX9F59HF) |
| Raspberry Pi 27 W USB-C power supply | Powers the ESP32 in the box | 5.1 V, up to 5 A, against the ESP32's well under 1 A | — |
| USB cable and power for the CYD | | | — |

Listings change, so check a listing against these notes before buying. The Raspberry Pi
(`ctek-pi`) isn't in this list, since it isn't used: see [docs/raspberry-pi.md](docs/raspberry-pi.md).

## Files in this folder

| File | Runs on | Purpose |
|---|---|---|
| `esp32-camera-stream/` | the ESP32-S3 | Arduino firmware: reads the LEDs from every frame, serves the pages, JSON and stream, logs to the microSD card, installs updates over WiFi |
| `cyd-display/` | the CYD | MicroPython client showing the charger's picture with its LEDs as the ESP32 reads them, or the camera's own picture of the LEDs |
| `cyd-display/tools/make_art.py` | the PC | Makes the CYD's pictures from CTEK's photo |
| `cyd-display/tools/screenshot.py` | the PC, with the CYD on USB | Reads the CYD's screen back from its display memory, as a PNG |
| `cyd-display/tools/render_screen.py` | the PC | Draws the CYD's screen as a PNG with the CYD's own code, without the board |
| `tools/esp32-ota.ps1` | the PC | Builds the ESP32 firmware and installs it over WiFi, in pieces, then waits for it to confirm itself |
| `tools/test-upload.ps1`, `tools/upload-host-test.cpp` | the PC | Test `ctek_upload.cpp`: CRC-32, SHA-256 and the rules for update pieces |
| `tools/fake-esp32-update.py` | the PC | Stands in for the ESP32's update requests on 127.0.0.1, dropping some on purpose, to test `esp32-ota.ps1` |
| `tools/esp32-serial.py` | the PC | Reads the ESP32's serial log on COM3 without resetting it, and sends it commands |
| `tools/ctek-events.ps1` | the PC | Follows the ESP32's live LED readings (`/events`) and logs each change |
| `tools/ctek-leds.ps1` | the PC (PowerShell 7) | Reads the LEDs from the ESP32's snapshots; the PC's copy of discovery |
| `tools/ctek-mxs5-layout.json` | (read by `ctek-leds.ps1`) | Where each LED appears in the ESP32's picture, and the thresholds |
| `tools/test-charges.js`, `tools/charges-host-test.cpp` | the PC | Test the charges page's code, and `ctek_charges.cpp` against it |
| `tools/test-panel.ps1`, `tools/panel-host-test.cpp` | the PC | Run `ctek_panel.cpp` (the CYD's live picture) on a JPEG snapshot |
| `tools/test-leds.ps1`, `tools/leds-host-test.cpp`, `tools/host/` | the PC | Run the LED reader (`ctek_leds.cpp`) on made-up blinking lights; `-Compare` runs git's copy too. `host/` stands in for the two Arduino headers it uses |
| `docs/raspberry-pi.md` | | The Raspberry Pi camera, and how it compared with the ESP32 |
| `docs/images/` | | The pictures in these pages |
| `pi-camera-stream.py`, `pi-camera-stream.service`, `compare.html`, and in `tools/`: `measure-stream.py`, `latency-clock.py`, `record-latency.py`, `nm-netplan-to-keyfile.sh` | the Pi, or the PC | The Pi's stream and the comparison's tools: see [docs/raspberry-pi.md](docs/raspberry-pi.md#files) |

**Other people's work in this folder,** not under this project's licence:
- **`cyd-display/lib/writer.py`:** Peter Hinch's Writer, under the MIT License; see
  [LICENSE-writer.txt](cyd-display/lib/LICENSE-writer.txt).
- **`cyd-display/lib/dotmatrix19.py`:** a bitmap version of Daniel Hart's font Dot Matrix,
  under the SIL Open Font License; see [OFL-dotmatrix.txt](cyd-display/lib/OFL-dotmatrix.txt).
- **CTEK's product photo of the MXS 5.0:** `cyd-display/art/mxs5-front.webp`, cropped as
  `docs/images/ctek-mxs5.jpg`. The CYD's pictures (`cyd-display/ctek/`) are made from it.

## The charger box (ESP32 + CTEK MXS 5.0)

Since 2026-12-11 the ESP32 watches the charger's LEDs, which can't otherwise be seen.

- **What's in the box:** a waterproof box outdoors holds the CTEK MXS 5.0, the ESP32 and a 4-way
  power strip that powers both (see [the photo](#the-box)). The charger's leads go to the car.
- **Power:** the ESP32 runs from a Raspberry Pi 27 W USB-C adapter. That's suitable: 5.1 V at up
  to 5 A against the ESP32 and camera's well under 1 A, well regulated, isolated and mains
  filtered. Check its rated operating temperature against winter lows outdoors.
- **Address:** from the router by DHCP, so it can change: 192.168.1.229 until 12 Dec, then
  192.168.1.230 on 20 Dec. Use the name `ctek-esp32`, which the router's DNS resolves. The CYD
  display uses the name too (since 20 Dec), and looks it up again when a connection fails. A
  DHCP reservation on the router would keep the address fixed.
- **The picture:** the panel sits low and left of centre.
  - **Under auto exposure:** the dark box brightens, and each lit LED is a saturated white dot
    with a coloured halo.
  - **Since 20:46 on 12 Dec:** a fixed exposure of 128 lines, chosen by brightness tuning, shows
    little but the lit LEDs, unsaturated (see [What the camera sees](#what-the-camera-sees)).

### The MXS 5.0's lights

| Lights | Meaning |
|---|---|
| Step 1–8, one row (1–6 orange, 7–8 green) | 1 Desulphation, 2 Soft start, 3 Bulk, 4 Absorption, 5 Analyse, 6 Recond, 7 Float, 8 Pulse. So far each has stayed lit once reached, so the step is the highest lit light |
| Motorcycle, car, AGM, RECOND, a row below | The charging program. Seen so far: car and AGM lit together, the AGM program |
| Green, left of the mode row | Power |
| Red, left of the step row | Error |

**Energy-save mode:** without a battery for about 2 minutes, the charger goes into energy-save
mode. The program lights go out and the power light flashes (CTEK's
[MXS troubleshooting](https://www.ctek.com/support/troubleshooting/consumer/mxs-series)). Seen on
16 Dec: the steps went out at 12:55:29, and the flashing began at 12:56:52.

Seen on 2026-12-11: before the charger was connected to the car, only the power light was lit.
Once it was charging, the car and AGM lights came on, and the step lights went from 3 (Bulk) to
4 (Absorption) during the evening.

Overnight to 12 Dec, logged every minute:
- **Absorption:** step 4 until about 00:45, roughly 3 h 55 min after it started at ~20:50.
- **Analyse:** step 5 for about 3 minutes.
- **Float:** step 7 from 00:48, steady since.
- **Recond:** step 6 was never seen on its own. It lit together with step 7, since the Recond
  program isn't selected.

**Step 7 is dimmer on camera.** It's a yellow-green LED and its centre doesn't saturate: its
brightest pixels read 247–251, while the orange steps read 251–255 (419 readings in Float).
Moving the reading circle doesn't help: across the whole light, pixels read 238–249.

**How long each step can last,** from the MXS 5.0 manual (model 1075, 2012), "Charging
programs and options combinations":

| Step | Time limit | Ends when |
|---|---|---|
| 1 Desulphation, 2 Soft start | max 8 h (together) | 2: the battery accepts charge |
| 3 Bulk | max 20 h | the battery reaches ~80% at 5 A |
| 4 Absorption | max 8 h | the current has declined at 14.4 V (14.7 V AGM) |
| 5 Analyse | 3 minutes | always 3 minutes; error if the voltage drops to 12 V |
| 6 Recond | 2 h or 6 h | only with the Recond option |
| 7 Float | 10 days | the cycle restarts if the voltage drops |
| 8 Pulse | none | the cycle restarts if the voltage drops |

- **Empty to 80%:** the manual's estimates are 4 h for 20 Ah, 12 h for 60 Ah and 26 h for
  110 Ah.
- **Its safety note:** no step 7 within 50 hours means a fault.
- **Seen here:** on 11–12 Dec, Absorption took 3 h 55 min (20:50–00:45) and Analyse ~3 min.

### WiFi in the box

- **The problem:** before the charger started charging the car (the lid may also have been open
  then), the link was as good as indoors: 0% loss, ~20 ms. Once it was charging hard, with the
  lid closed, it fell to **40–84% ping loss** with replies taking 90–1,100 ms. The stream then
  can't keep a connection, and frames that do arrive are often cut short; the bottom of the
  picture is missing. It recovered as the charging current tapered (see the overnight log
  below).
- **Signal isn't the cause:** the router reports the ESP32 at **−64 dBm**, which should be
  nearly loss-free. The router hears the ESP32 fine, but the ESP32 can't reliably hear the
  router, a few centimetres from the charger. So the cause is noise from the charger at the
  ESP32's end, while it's charging.
- **Fixes, most effective first:**
  1. An ESP32-S3 board with an antenna connector (a WROOM-1U module), with the antenna on the
     far wall of the box or outside it through a waterproof gland.
  2. Clip-on ferrites on the charger's battery and mains leads, where they leave the charger.
  3. A ferrite on the ESP32's USB-C cable, next to the board (2–3 turns), and an EMI/RFI
     filtered power strip.
  4. The ESP32 as far from the charger as the box allows, the antenna end of its module (the
     bare board beyond the metal can) facing the house.
  5. A mesh node nearer the box, for more signal over the noise.
- **For the LED reader:** a reading from the PC is one ~5–30 KB snapshot, which still gets
  through between drops. The firmware that reads the LEDs on the ESP32 needs only a few hundred
  bytes per change, and `/status` reports the WiFi signal the ESP32 sees.

**Overnight, 11–12 Dec.** The PC pinged the ESP32 about every 3 s from 20:47 to 08:49, and
fetched a snapshot every 10 minutes. The charging step comes from the LED log.

| Time | Charging | Pings | Loss | Median reply |
|---|---|---|---|---|
| 20:47–21:12 | Bulk, then Absorption from ~20:50 | 900 | 64% | 404 ms |
| 21:13–22:25 | Absorption, early | 1,139 | 45% (25–67% per 10 min) | 140–590 ms |
| 22:25–22:45 | Absorption, tapering | 341 | 8% (13%, then 2%) | 90–150 ms |
| 22:47–00:44 | Absorption, late | 1,989 | 0.4% | 60–110 ms |
| 00:45–08:49 | Analyse (3 min), then Float | 8,786 | 0.8% | 63–110 ms, ~200 ms 08:09–08:29 |

- **Loss follows the charging current, not the step.**
  - **When it recovered:** within 20 minutes, from about 45% to under 1%, at 22:25–22:45.
    That was two hours before Float, as Absorption's current tapered off.
  - **What it means:** the charger being on doesn't hurt the link, but charging hard does.
  - **Not measured:** the current itself. The taper is how Absorption works, not a
    measurement.
- **Float was clean:** 0.8% loss over 8 hours, with two exceptions.
  - **An outage at 03:00:35–03:02:06:** 20 pings lost in a row. The LED reader's only slow
    reading after 22:23 was at the same time. Its timing suggests something scheduled, perhaps
    the router, but the cause is unknown.
  - **Slower replies at 08:09–08:29:** the median doubled to about 200 ms. The cause is also
    unknown.
- **Replies stay slower than before charging:** 60–110 ms median, against ~20 ms with the lid
  open before charging. The slowest reply in each 10 minutes is 0.6–2 s even with no loss. The
  closed lid and the charger haven't been separated as causes.
- **Snapshots:** 69 of 70 arrived; the one at 21:34 failed. Four were cut short, all before
  22:00. From 22:04 every one was whole, 6.4–6.6 KB (slightly larger once steps 5–7 lit).
- **What it means:**
  - **When the problem happens:** in the first hours of a charge, until about 22:30 here. A
    flatter battery would make that longer.
  - **Riding it out:** the ESP32's own LED reading and microSD log can record through that
    time.
  - **Judging the ferrites:** compare loss over the first two hours of a similar charge with
    them fitted. Float can't show a difference.

**Changed on 12 Dec**, before the ESP32 went back in the box at ~17:00:
- **Ferrites:** a 13 mm one on the ESP32's USB-C cable (17 AWG, ~4.5–5 mm), with 3 turns near
  the board, and others on the charger's leads.
- **The ESP32:** moved as far from the charger as the box allows.
- **The box:** turned so that the ESP32's antenna is nearer the access point it uses.
- **The firmware:** the new version, which encodes JPEGs only when a picture is wanted.

**The 4 hours after, 17:21–21:21 on 12 Dec** (logs in `logs/ferrite-2026-12-12/`, which git
ignores):
- **Totals:** 40 of 4,382 pings lost (0.9%). The median of the 10-minute medians was 34 ms
  (27–55 ms). All 24 snapshots arrived.
- **Our own doing:** 5 of the losses were restarts, after updates (17:25, 20:45) and calibration
  (17:28).
- **Unexplained:** 11 lost at 18:44–18:47, mid-Absorption, and about 25 scattered over
  19:43–20:18, from Absorption through Analyse to Float. That spell overlaps the first
  calibration in Float and the flickering reading it caused.
- **The first 50 minutes, Bulk then Absorption from 17:32:47:** 2 of 945 pings lost (0.2%),
  with medians of 29–34 ms. On 11 Dec the same stages lost 43–67%, with medians of 300–590 ms.
- **Signal:** the ESP32 hears the access point at −69 dBm (−43 dBm on the desk).

**What it shows:**
- **The link is better:** replies are 2–3 times faster than even 11 Dec's quietest hours
  (Float overnight, medians of 92 ms).
- **Loss can't be credited yet:**
  - **Four changes at once:** the ferrites, the distance from the charger, the box's turn and the
    firmware.
  - **Probably a lower current:** the battery had been full in Float that morning, and loss
    follows the charging current.
  - **Quiet-time loss is about the same:** 0.4–1%, as on 11 Dec.
- **Still to do:** log the first ~2 hours of a charge from a flatter battery, e.g. after the car
  has been used, with `logs/overnight/esp32-overnight.sh <hours> <folder>`.

## ESP32-S3 camera (`ctek-esp32`)

A Freenove ESP32-S3-WROOM board running `esp32-camera-stream/`. It started as a second camera
for comparison with the Pi, with the same stream URLs, size and frame rate (see
[docs/raspberry-pi.md](docs/raspberry-pi.md#comparing-the-two-cameras)). It now watches the
CTEK charger and reads its LEDs itself (see [The charger box](#the-charger-box-esp32--ctek-mxs-50)).

| URL | What it gives you |
|---|---|
| http://ctek-esp32:8000/ | The charger: a picture with each LED's state drawn on it and the reading above, updated live |
| http://ctek-esp32:8000/status | The current reading as JSON: step, stage, program, power, error, every LED's state and brightness, WiFi signal |
| http://ctek-esp32:8000/events | Live readings ([Server-Sent Events](https://developer.mozilla.org/en-US/docs/Web/API/Server-sent_events)): the current one on connecting, then one per change, with a keep-alive every 15 s |
| http://ctek-esp32:8000/history | The last 100 changes, oldest first, as JSON |
| http://ctek-esp32:8000/charges | Every charge in the card's log: its stages, when each began and how long it lasted, and each stage's typical length |
| http://ctek-esp32:8000/charges.json | The same, summed up for the CYD display: each step's lengths (the newest 10) and the current charge's stages |
| http://ctek-esp32:8000/layout | Where each LED is in the picture, the threshold, and when it was found |
| http://ctek-esp32:8000/calibrate | GET: find the LEDs in a fresh frame and show the result. POST: also save and use it |
| http://ctek-esp32:8000/update?key=… | POST a whole firmware `.bin` to install it over WiFi (firmware before 2026-12-20) |
| http://ctek-esp32:8000/update/…?key=… | Install over WiFi in pieces: `begin`, `piece`, `status`, `commit`, `abort` (`tools/esp32-ota.ps1`; see [How the firmware works](#how-the-firmware-works)) |
| http://ctek-esp32:8000/version | Which firmware runs (git commit, build time, partition) and whether it's on probation or confirmed |
| http://ctek-esp32:8000/log | Every change ever recorded, from the microSD card (one JSON object per line) |
| http://ctek-esp32:8000/statuslog | A status line every 10 minutes from the card (reading, WiFi signal, memory) |
| http://ctek-esp32:8000/snaps | The pictures saved on the card, one per change, as JSON; each at `/snaps/<name>`. Older firmware blocked the ESP32 for minutes while it listed: see below |
| http://ctek-esp32:8000/live | Web page with the live stream |
| http://ctek-esp32:8000/stream.mjpg | Raw MJPEG stream (VLC, Home Assistant, etc.) |
| http://ctek-esp32:8000/snapshot.jpg | A fresh single frame as a JPEG |
| http://ctek-esp32:8000/panel.rgb565?w=320&h=159&green=90 | The LEDs alone, for the CYD display's live view: cropped, turned level, ringed as read, as raw RGB565 (see [How the firmware works](#how-the-firmware-works)). Since 2026-12-20 |

**`/snaps` held the card's lock while it listed, and the ESP32 stopped answering meanwhile.**
- **What happened:** on 2026-12-20 a `/snaps` request at ~13:42 ran for ~15 minutes. The card
  had thousands of pictures (32 MB used, ~6 KB each at the fixed exposure).
- **What waited for the card:** at 13:51:31 the capture task, writing the change to Absorption
  to the card's log, stopped reading the LEDs. The main loop, writing its 10-minute status
  line, stopped accepting connections. Pings went from ~20 ms to 300–1100 ms, with losses.
- **What it cost:** nothing was lost. The change reached the card's log once the listing
  ended, at 13:57:33.
- **Why it was slow:** Arduino's `openNextFile()` opens each file by name. On FAT each open
  searches the folder from its start, so listing n pictures read ~n²/2 folder entries.
- **The fix** (installed at ~20:20 on 2026-12-20):
  - **One pass:** the listing reads the folder with FatFs's own `f_readdir()`, which gives each
    name and size in one step along it.
  - **Short holds:** it holds the card's lock only while reading ~80 entries at a time, and
    sends each batch with the lock released. The reply is streamed, not built whole in memory.
  - **The main loop never waits for the card:** if another task has it, the 10-minute status
    line is tried again on the loop's next pass.
  - **Tested on the device, 20:23:** 1,976 pictures (11.7 MB) listed in 31 s, and `/status`
    answered every second throughout. The time went on the slow link carrying the 87 KB
    reply; the time on the card itself is in the serial log only.
- **Older firmware still blocks:** don't open `/snaps` on it. Single pictures at
  `/snaps/<name>` are fine.

The charger page and the JSON endpoints came with the firmware written on 2026-12-11. It was
installed by USB on 2026-12-12, and every update since has gone over WiFi, the last at 22:13
that evening.

`ctek-esp32.lan` (the router's DNS, from the DHCP hostname) and `ctek-esp32.local` (mDNS) also work.

### Hardware

- **Board:** Freenove ESP32-S3-WROOM (kit FNK0085, [docs](https://docs.freenove.com/projects/fnk0085/en/latest/)).
  ESP32-S3 (revision v0.2): dual-core Xtensa LX7 at 240 MHz, 512 KB internal RAM, 8 MB octal
  PSRAM, 2.4 GHz WiFi built in. `esptool` detects **16 MB of flash**, so the module is an
  **N16R8**, not an N8R8. The build uses 8 MB, which is plenty (the firmware is 1.3 MB, in
  one of two 3.2 MB app partitions, so it can be updated over WiFi).
- **Camera:** a **GalaxyCore GC0308**, a 0.3-megapixel sensor whose full resolution is 640×480.
  **It has no JPEG encoder**, so the ESP32 compresses every frame itself (see below). It sits in
  the board's camera connector, wired to the ESP32-S3-EYE pin map: XCLK 15, SDA 4, SCL 5,
  D0–D7 = 11, 9, 8, 10, 12, 18, 17, 16, VSYNC 6, HREF 7, PCLK 13 (no power-down or reset pin).
- **microSD card:** 1 GB, in the board's slot (SD/MMC 1-bit mode: CLK 39, CMD 38, D0 40, as in
  Freenove's example). It must be FAT-formatted; the firmware never formats it.
  - **On 2026-12-12:** the first start-ups of the new firmware found no card. The log showed
    `sdmmc_init_ocr: send_op_cond (1) returned 0x107`, a timeout, which is what an empty slot
    gives.
  - **After reseating:** the card was taken out, checked and reformatted FAT on the PC, and put
    back. Then it mounted (`microSD: 960 MB card`), and `/log`, `/snaps` and `/snaps/<name>`
    worked.
  - **Checked only at start-up:** a card fitted later needs a restart.
- **USB:** use the port wired to the CH343 USB-serial chip. Windows shows it as
  "USB-Enhanced-SERIAL CH343 (COM3)". Flashing and the serial log both go through it.
- **Network:** MAC `28:84:85:25:42:98`. It gets its address by DHCP (first seen at
  `192.168.1.229`) and joined a mesh access point (channel 1) at about
  −40 dBm on the desk. In the box it hears its access point at about −69 dBm.

### How the firmware works

- **JPEG encoding:** sensors with their own JPEG encoder (OV2640, OV3660, OV5640) are used as they
  are. The GC0308 has none, so the firmware switches it to raw YUV422 and encodes each frame with
  Espressif's SIMD-optimised `esp_new_jpeg`. That takes **~83 ms per 640×480 frame**, so it keeps
  one of the two cores ~85% busy at 10 fps and tops out at **11.4 fps**. Swapping in an OV2640
  module would remove that work; the firmware picks it up automatically (untested here).
- **One capture task, one task per viewer:** the capture task takes a frame every 1/`FPS` s,
  reads the charger's LEDs from it (`ctek_leds.cpp`), and, **only while a picture or stream is
  wanted**, encodes it into PSRAM and wakes every viewer. A snapshot keeps encoding on for 3 s; a
  stream for as long as it's open. Each connection has its own task, so a slow viewer doesn't
  hold up the others. This is the same design as the Pi script.
- **Settings kept in flash:** the LED layout found by `/calibrate` (positions, threshold,
  exposure) is stored in NVS (namespace `ctek`), so it survives restarts and firmware updates.
- **Updates over WiFi, in pieces** (since 2026-12-20, `ctek_upload.cpp`): made for the box's poor
  link. `pwsh tools/esp32-ota.ps1` builds the firmware and installs it this way.
  - **Pieces:** the PC sends the image in 16 KB pieces, each a short request with its CRC-32
    (`/update/begin`, `/update/piece`). A failed piece is sent again after a pause that grows
    (1, 2, 4 … 30 s), and if the ESP32 restarts and loses them, the PC starts again. The camera
    and the LED reader carry on meanwhile.
  - **Checked before writing:** `/update/commit` writes flash only if the whole image's SHA-256
    matches the one the PC named at `begin`. Only then does the camera stop (~3 s of writing),
    and the ESP32 restarts into the new firmware.
  - **Probation and going back:** a new firmware starts on probation. It confirms itself once
    it has been up a minute with WiFi, the LED reader reading and a request answered. If not by
    ten minutes, or if it restarts first, the bootloader goes back to the previous firmware
    (ESP-IDF's rollback, which Arduino normally skips: the firmware overrides
    `verifyRollbackLater()`). So a build that breaks WiFi undoes itself.
  - **While on probation:** ESP-IDF won't install over it, so installs are refused (409) and
    the PC waits.
  - **`/version`:** the git commit built (`fw_version.h`, written by `esp32-ota.ps1`, with
    `-dirty` for uncommitted changes), the build time, the partition, and the state: `pending`
    on probation, `valid` once confirmed. `rolled_back` names any update taken back.
  - **What the PC does:** it checks `/version` first, waits out any probation, sends the
    pieces, commits, then waits for the new version to be `valid` or to go back, and says
    which.
  - **From the box, 2026-12-20 at 22:33:** all 82 pieces got through at the first try, 1,306 KB
    in 308 s (4.2 KB/s). Every piece's request was answered, so the ESP32's network stayed up,
    where every whole-image install that day nearly stopped it (below). The ESP32 wrote the
    image, restarted into it at ~22:38:36 and confirmed itself. It was still `valid` in Float
    the next morning. No separate ping probe ran during it.
  - **Old firmware** (no `/version`): the PC sends the whole image to `/update`, below, with a
    30-minute timeout.
  - **Testing it without the ESP32:**
    - `pwsh tools/test-upload.ps1` checks the C++: CRC-32 and SHA-256 against published
      values, and the rules for pieces.
    - `tools/fake-esp32-update.py` stands in for the ESP32 on 127.0.0.1. It can drop requests,
      forget the pieces, corrupt one, lose the commit's reply, act as old firmware or go back.
      On 2026-12-20, `esp32-ota.ps1 -Key test` against it got the image across unchanged with
      30% of requests dropped (46 retries). It also started again after a lost upload, resent
      everything after a SHA-256 mismatch, fell back to `/update` for old firmware, and
      reported a firmware that went back.
    - **A lost commit reply hung the script, fixed 2026-12-21:** from the box, the commit
      reply's head arrived but its body never did, since the ESP32 restarts half a second
      after sending them. `Invoke-WebRequest -TimeoutSec` limits only the wait for the head,
      so the script waited ten hours for the body. It now also sets `-OperationTimeoutSeconds`.
      With `--lose-commit-reply`, it gave up after 60 s, and `/version` showed the install.
  - **`-TestRollback`** builds a firmware that never confirms itself, to check going back
    (after two minutes).
- **Updates over WiFi, whole** (`/update`): the firmware receives the whole image into PSRAM,
  then writes it to flash. For 1.3 MB on 2026-12-12 that was 14 s receiving and 3 s writing.
  Firmware from before 2026-12-20 has only this.
  - **Why not write as it arrives:** each flash erase locks out PSRAM, where the core keeps WiFi
    and network buffers (`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`).
  - **What happened when it did:** every transfer stalled. Only 37 KB or 129 KB of 1.3 MB
    arrived before 30 s with no data, though 1400-byte pings got through with no loss.
  - **Installs from the box on 2026-12-20 nearly stopped the ESP32's network:** six failed,
    and the seventh took ~14 minutes (cause unknown):
    - **14:41:53, unpaced:** the link had lost no pings for 90 minutes before. From 5 s
      after the upload began, every ping was lost. The PC gave up at 300 s, but data trickled
      on until the ESP32 restarted on the old firmware at 14:50:44.
    - **15:01:15, paced at 24 KB/s** (`esp32-ota.ps1 -LimitKBps 24`): pings died again within
      5 s, and curl handed over ~150 KB before the ESP32 gave up and restarted at 15:02:52.
    - **15:09:27, paced at 64 KB/s:** pings died 4 s in, ~460 KB was handed over in 75 s, and
      the ESP32 restarted at 15:10:46.
    - **15:54:07, up to 200 KB/s,** after 40 minutes without a lost ping: pings died 4–8 s in,
      ~950 KB was handed over before the PC stopped at 120 s, and the ESP32 restarted at
      15:56:40.
    - **19:20:56, in Float, unpaced,** with pings every ~0.8 s: the last reply came at
      19:20:54, and none from 19:20:55 until the ESP32 restarted at 19:22:41. The link had lost
      no ping in the three hours before.
    - **20:00:31, in Float, curl unpaced:** pings died ~5 s in. curl handed over the whole
      image within its 120 s, but no reply came, and the ESP32 restarted at ~20:03:30, a
      minute after curl stopped.
    - **20:06:51, the same, and it worked:** a probe twice a second got HTTP 503
      ("installing") at 0.6 and 1.2 s. From 3.2 s, nothing got through bar an occasional 503
      or a ping of 0.5–1.7 s. But Windows went on sending after curl stopped at 120 s, the
      ESP32 never went 30 s without data, and it had the whole image by ~20:20:40: about
      1.5 KB/s. It wrote it to flash and restarted into it at ~20:20:42.
    - **So the six probably failed only because the trickle stopped** before the image was in.
    - **21:20:02, to install the pieces firmware, the same way:** from ~8 s in, not one of ~3,500
      pings or HTTP requests over 29½ minutes got an answer, though the ESP32 still answered
      ARP. curl handed over the whole image (742 bytes/s on average), but the ESP32 gave up and
      restarted on the old firmware at ~21:49:45, so a gap of 30 s came first.
    - **22:04:43, the same, and it worked:** curl gave up after 28 minutes (795 bytes/s), but
      the ESP32 had restarted into the new firmware at ~22:31:48. So two of nine whole-image
      installs from the box worked, in ~14 and ~27 minutes: a gamble, which installs in
      pieces now avoid.
    - **"Handed over" isn't "arrived":** curl counts the bytes Windows accepted, and Windows
      kept sending after curl stopped, which is why the ESP32 restarted later. So these
      figures are only upper bounds on what arrived.
    - **The faster the start, the more was handed over:** ~150, ~460 and ~950 KB at 24, 64
      and 200 KB/s. That hints that what stops it is tied to time, not to the amount sent, but
      as upper bounds they can't show it.
    - **Between them:** the link was poor even without an upload (30% loss, replies up to
      1.7 s). Before the third attempt it was better (14 of 15 pings, median 82 ms).
    - **So it's systematic:** pings died 4–5 s after every start, at every pace. The clients
      don't flood the ESP32 when it refuses them during an install: the PC's event logger
      waits 10 s between tries and the CYD 5 s. Five installs on 12 Dec, one from the box in
      Bulk, all worked.
    - **Not the charging current:** Float draws little, and the fifth attempt failed the same
      way, within a second.
    - **Perhaps the firmware doing the receiving:** every install that worked on 12 Dec was
      received by an earlier build. But the build that received all seven today differs from
      the one that received the 22:15 install fine only in `/charges.json`, which runs only on
      request, so it's a weak suspect.
    - **What would show it:** the ESP32's serial log during an install, on USB (COM3). The
      new firmware has the same update handler, so expect the same until then.
    - **The safeguard worked:** nothing is written to flash until the whole image is in, so
      each failure only cost a restart. The watching stopped for ~9, ~2, ~1.5, ~2.5, ~2, ~3,
      ~14, ~30 and ~27 minutes.
- **microSD card:** each change of reading is appended to `/ctek/changes.jsonl`, with a JPEG of
  that moment in `/ctek/snaps/`. Every 10 minutes a status line goes to `/ctek/status.jsonl`.
  So nothing is lost while WiFi is down, and the record outlives restarts (the in-memory
  `/history` keeps only the last 100). Pictures are ~6–40 KB, and the card holds tens of
  thousands. Without a readable card the firmware carries on without it.
  - **Which changes get a picture:** a change of step, power, error light or program gets one at
    once. Any other change, such as a light flickering between lit and blinking, gets at most one
    a minute. Every change is still logged. On 2026-12-12 a flickering step 7 saved 557 pictures
    in 44 minutes before this limit.
    - **Flicker between two states** (since 20 Dec): a change straight back
      to the state before the last picture, within the minute, also gets at most one a minute.
      On 16 Dec the power light's flips between blinking and off saved 1,402 pictures in 80
      minutes (see [Reading the lights on the ESP32](#reading-the-lights-on-the-esp32)).
  - **Picture names:** date and time, or `up<seconds since start>` until the clock is set.
  - **When the name is taken:** `-2`, `-3` and so on are added. That happens with two changes in
    one second, or with the `up` names after a reset that clears the clock.
  - **Clock after a reset:** a reset by the EN pin or USB clears it; a software restart, such as
    after an update, keeps it.
- **The LEDs alone, for the CYD** (`/panel.rgb565`, `ctek_panel.cpp`): the CYD has no PSRAM and
  no JPEG decoder, so the ESP32 makes the picture it shows, at the size it shows it, as
  big-endian RGB565 it can send straight to its screen.
  - **What's in it:** the part of the next raw frame around the 14 LEDs. Margins are 0.8 LED
    spacings, and 1.45 below, for the labels.
  - **Turned level:** the frame is turned so steps 1–8 lie level, by the slope from step 1 to
    step 8 in the layout: −8.9° on 20 Dec. Each output pixel is looked up in the frame and
    interpolated between its four neighbours, so turning costs nothing beyond the cropping and
    scaling. `level=0` leaves it unturned.
  - **Scaled to fit:** for 320×159 on 20 Dec, scale 1.86, so the LEDs are 22.9 px apart.
  - **The rings:** as on the charger page. Lit is a solid ring in the LED's colour, blinking a
    dashed one, and off a thin dashed grey one. Each LED's label (`E`, `P`, `1`–`8`, `M`, `C`,
    `A`, `R`) is below, in a 5×7 font with a black outline.
  - **`green`:** scales green, in percent, after the rings are drawn. The CYD asks for 90, as
    `make_art.py --green` does for its pictures.
  - **Cost:** it copies one raw frame, as discovery does, so it answers 503 while discovery
    runs. The C++ takes ~2 ms on the PC; on the ESP32 only the serial log gives its time.
  - **Testing it on the PC:** `pwsh tools/test-panel.ps1 SNAPSHOT.jpg LAYOUT.json CODES
    OUT.png [--raw OUT.rgb565] [--green 90] [--flat]`. It builds `tools/panel-host-test.cpp`
    with MSVC, turns a JPEG snapshot back into a YUV422 frame, and runs `ctek_panel.cpp` on it.
    LAYOUT.json is `/layout`; CODES is `/status`'s `leds`.
- **Clock:** set from `pool.ntp.org` once WiFi is up, in UK time, for the timestamps in the
  readings. Until then readings carry only the uptime.
- **It recovers by restarting:** if WiFi stays down for 2 minutes, or 20 captures in a row fail.
  If the camera doesn't start, it restarts after 10 s (like the Pi service's `RestartSec=10`).
- **Serial log** (115200 baud): the camera sensor, the LED layout, the microSD card, the WiFi
  connection (address, access point, signal strength), each request, each LED change, and every
  10 s the LED sampling rate and reading, JPEG frame rate, frame size, encode time, viewers,
  event feeds, signal and free memory. With the stream-only firmware that line looked like
  `10.0 fps, 21.6 KB/frame, encode 80.0 ms, 0 viewers, RSSI -41 dBm, free RAM 202 KB, free PSRAM 6642 KB`.
- **USB serial commands** (one per line; not reachable over the network):

  | Command | Does |
  |---|---|
  | `s` | Prints the latest frame as base64 between `-----BEGIN JPEG` and `-----END JPEG-----` lines |
  | `y [X Y W H]` | Brightness of the next raw frame (mean, median, 99th percentile, max, % saturated); with a box, also its mean and max brightness and colour (Cb, Cr) |
  | `state` | Exposure-related sensor registers |
  | `r REG` / `w REG VAL` | Read / write a sensor register on page 0 (hex as `0x..`) |
  | `exp N` / `gain N` | Manual exposure (lines) / global gain; needs auto exposure off, see below |
  | `aec 0\|1` / `agc 0\|1` | The camera driver's auto exposure / gain switches (`aec` has no effect on the GC0308) |
  | `leds` | The charger reading, as `/status` gives it |
  | `cal` / `cal save` | Find the charger's LEDs and print each position (`save` also stores and uses the result) |

Settings are constants at the top of `esp32-camera-stream.ino`:

| Setting | Default | Notes |
|---|---|---|
| `HOSTNAME` | `ctek-esp32` | DHCP and mDNS name |
| `PORT` | 8000 | Same as the Pi |
| `FPS` | 10 | Same as the Pi |
| `FRAME_SIZE` | `FRAMESIZE_VGA` (640×480) | Same as the Pi |
| `ENCODER_QUALITY` | 50 | ESP32 encoder, 1–100, higher is better. 50 gives ~22 KB frames, close to the Pi's ~20 KB; 70 gives ~28 KB |
| `SENSOR_JPEG_QUALITY` | 10 | Only for sensors with their own encoder: 0–63, lower is better |
| `GC0308_GREEN_GAIN` | 0x90 | GC0308 green pre-gain (0x80 = ×1); 0x90 removes this module's magenta tint (see [the comparison](docs/raspberry-pi.md#results)) |
| `MAX_CONNECTIONS` | 8 | Open HTTP connections, streams and event feeds included |
| `JPEG_ON_DEMAND_MS` | 3000 | How long a snapshot request keeps JPEG encoding on |
| `HISTORY_SIZE` | 100 | Changes kept for `/history` |
| `EVENTS_PING_MS` | 15000 | Keep-alive interval on `/events` |
| `TIME_ZONE` | UK (`GMT0BST,…`) | For timestamps |
| `STATUS_LOG_EVERY_MS` | 600000 | How often a status line goes to the microSD card |
| `SD_PIN_CLK` / `CMD` / `D0` | 39 / 38 / 40 | The Freenove board's microSD slot |

`secrets.h` also holds `OTA_KEY`, the key for installing firmware over WiFi. Without it, `/update`
is switched off.

### Manual exposure (for the LED reader)

Reading the CTEK charger's LEDs in the dark needs a fixed, short exposure, or auto exposure
brightens the scene and the lit LEDs blur together. Tested on 2026-12-10:

- **Auto exposure is switched by bit 7 of register 0xD2** (`w 0xd2 0x10` off, `w 0xd2 0x90` on,
  the power-on default). The camera driver's `set_exposure_ctrl()` changes bit 0 of 0x22 instead,
  which doesn't stop auto exposure: the exposure registers kept changing by themselves.
- **Exposure** is in lines, in registers 0x03 (bits 11–8) and 0x04 (bits 7–0), as the Linux
  driver has it (`exp N`). The esp32-camera driver's `set_aec_value()` splits the value differently.
  A new value applies from the next frame.
- **Gain** is register 0x50 (`gain N`; default 0x14).
- **Range:** in a daylit room, 1 line at gain 0x01 gives a black frame (everything at the black
  level, ~12), and 600 lines at gain 0x30 is 43% saturated, so there's plenty either side.
- **It stays put:** at 20 lines, gain 0x14, the registers held for 60 s and frame brightness
  only followed the daylight (39.3 → 37.9).
- **Small LEDs show up:** two indicator LEDs a metre or so away, a few pixels across, stayed
  visible at 20 lines with the room mostly dark. A green one peaked at 142–163 against a black
  level of ~13–15. A red one showed clear red colour (Cr +21.6) at 120 lines but was too dim at 20.

The settings are lost at reset. An LED reader would set them at start-up.

### WiFi details

The WiFi name and password go in `esp32-camera-stream/secrets.h`, which git ignores. Copy
`secrets.h.example` to `secrets.h` and fill it in. The ESP32 only joins 2.4 GHz networks. On a
mesh network it joins the strongest access point with that name.

The current `secrets.h` was written from the home network's profile saved in Windows on this PC,
by a script that never displayed the password.

### Building and flashing

The firmware is built with [`arduino-cli`](https://arduino.github.io/arduino-cli/) 1.6.0 and
Espressif's ESP32 Arduino core **4.0.0** (Freenove's guide uses the much older 2.0.5).
`arduino-cli` is the portable zip from its GitHub release, in `C:\Users\nicho\arduino-cli\` (not
on `PATH`). The winget package is an MSI that needs administrator rights. Run these from this
folder.

Install the ESP32 core (once; it's ~1–2 GB and took ~40 minutes, most of it unpacking):

```powershell
& 'C:\Users\nicho\arduino-cli\arduino-cli.exe' core install esp32:esp32 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
```

Build and flash:

```powershell
& 'C:\Users\nicho\arduino-cli\arduino-cli.exe' compile --fqbn esp32:esp32:esp32s3:FlashSize=8M,PSRAM=opi,PartitionScheme=default_8MB esp32-camera-stream
```

```powershell
& 'C:\Users\nicho\arduino-cli\arduino-cli.exe' upload -p COM3 --fqbn esp32:esp32:esp32s3:FlashSize=8M,PSRAM=opi,PartitionScheme=default_8MB esp32-camera-stream
```

Watch the log:

```powershell
& 'C:\Users\nicho\arduino-cli\arduino-cli.exe' monitor -p COM3 -c baudrate=115200
```

`PSRAM=opi` is required: the module's PSRAM is octal, and without it there's nowhere to put
640×480 frames.

### Why a viewer gets ~8 fps, not 10

The camera side makes a steady 10 fps, but each viewer receives fewer. **The limit is how fast
the ESP32 can send to one connection,** about 150–190 KB/s:

- The ESP32 Arduino core's network stack (lwIP) is built with a **5.7 KB TCP send buffer**
  (`CONFIG_LWIP_TCP_SND_BUF_DEFAULT=5744`), so only ~4 packets can be unacknowledged at once. A
  sketch can't change it: `SO_SNDBUF` is unimplemented and the setting is compiled into the core.
- The round trip to the ESP32 over the mesh WiFi averages 15 ms idle and 24 ms for full-size
  packets, with peaks of 40–53 ms (5 ms to the router). 5.7 KB per ~30 ms is ~190 KB/s.
- Each extra viewer gets its own connection at about the same rate, but encoding slows a little
  (83 → ~100 ms) as the network work competes for memory bandwidth.

Ways round it: smaller frames (a lower `ENCODER_QUALITY`; ~16 KB frames would give 10 fps), a
closer access point, or building with ESP-IDF directly, where the TCP buffers can be enlarged.

## Reading the lights

The ESP32 reads the LEDs itself, from every frame. Discovery finds where they are in the
picture after the camera moves. The PC's reader came first: it reads the ESP32's snapshots,
and is now kept for checking pictures and testing discovery.

### Reading the lights on the ESP32

The firmware written on 2026-12-11 reads the LEDs on the ESP32 from every raw frame, about 10
times a second. Each LED is judged over the last 4 seconds (40 samples):
- **On** if lit in at least 90% of samples.
- **Off** if lit in at most 10%. A light reading blinking reads off only once it has been dark
  for 12 s (`Reader::kBlinkHold`; since 20 Dec).
- **Blinking** if in between and it changed at least twice.

So a change takes up to ~4 s to show, and ~12 s for a blink to end. A single bad frame never
shows. The step is the highest step light that isn't off.

**Slow blinks** (fixed in the firmware installed on 20 Dec; not yet seen on the device):
- **What happened:** on 16 Dec at 12:55 the charger lost its battery. At 12:56:52 it went into
  energy-save mode: the program lights went out and the power light flashed, as CTEK describe.
  The reading then flipped between power `blinking` and `off` 1,402 times by 14:17:19 (17 a
  minute), and each flip saved a picture.
- **What the camera saw:** a flat frame. Every position read luma 28, against 11 when the
  charger's lights are on, with the power light either a bright dot or absent.
- **Why it flipped:** the flash was lit for about 10% of each 4 s window. A window holding 5
  lit frames read blinking; one holding 4 read off.
- **The fix:** blinking now holds until the light has been dark for 12 s. Entering blinking is
  unchanged, so stray frames don't count for more than before.
- **Tested on the PC** (`pwsh tools/test-leds.ps1 -Compare`, which runs git's copy of the
  reader and the working tree's on the same made-up frames):
  - **Slow flashes:** every 1–10 s, lit 0.1–1 s. The old reader flipped 720–4,800 times an
    hour wherever it flipped; the new one changes at most once, then holds.
  - **Flashes too short to count:** under 5 lit frames in any 4 s, such as 0.2 s every 2.5 s.
    These still read off, as before, but now steadily.
  - **Unchanged:** a steady Float reading, a 1 Hz blink, step 8 lit 0.5 s every 2 s, and the
    time for on and off to show.
  - **Stray single frames:** none counted at one every 10 or 30 s. At one every 3 s, 29 changes
    an hour where there were 76.
  - **Slower to show:** a blink that stops reads off ~12 s later, not ~3 s.
- **Pictures:** a change straight back to the state before the last picture, within a minute,
  now counts as flicker, so at most one picture a minute. Replayed over the 12–16 Dec log, that
  gives 81 pictures where there were 1,405.

- **Data:** `/status`, `/events` (live) and `/history`, from a few hundred bytes per change.
  Over this link that's far more reliable than pictures.
- **On the microSD card:** every change (`/log`), with a picture of it (`/snaps`), and status
  every 10 minutes (`/statuslog`). The ESP32 keeps recording through WiFi dropouts.
- **Pictures on demand:** `/snapshot.jpg`. JPEG encoding, ~85% of a core, runs only when a
  picture is wanted.
- **The charger page** at http://ctek-esp32:8000/:
  - **Overlay:** a fresh picture with a circle on each LED: filled and coloured when lit,
    dashed grey when off, pulsing when blinking.
  - **Reading:** the step, program, power and error above it.
  - **Updates:** the reading updates live from `/events`, and the picture every minute or on
    request.
  - **Find the LEDs:** a button that runs discovery and saves it.
- **The charges page** at http://ctek-esp32:8000/charges: every charge in the card's log, newest
  first, with a coloured timeline and a table of stages. Below that is each stage's typical
  length. The browser does the work, from the whole of `/log`.
  - **A charge:** a run of readings with a step lit and the power light on. It ends when
    neither holds, or when the step drops, which starts a new charge. Readings of a bench, with
    the power light off, don't count.
  - **Exact or not:** a start is exact only if the change itself was seen.
    - **"by":** marks a stage already under way when first seen. Its length is a minimum (≥).
    - **"≤":** marks a change first seen after a restart, which could have happened earlier.
  - **Ignored:** a step lit for under 15 s just before the next one isn't a stage. Steps light
    cumulatively, so step 6 can light a moment before step 7.
  - **Changes from before the clock was set** (added 20 Dec): they're logged with an uptime but
    no time.
    - **How they're placed:** by uptime, from the first later line of the same boot that has a
      time. For the boot still running, the ESP32's clock and uptime now are used instead (the
      page reads them from `/status`).
    - **Why:** on 20 Dec the ESP32 and the charger were switched on together. Soft start
      (uptime 1) and Bulk (uptime 9) came before the clock was set, so the charge had no start
      and Bulk's length couldn't count.
    - **Restarts:** a restart is now also seen when `seq` starts again, since two restarts can
      each log their first line at uptime 1. Untimed changes from a restart that never got a
      time are dropped.
    - **The limit:** at most the newest 64 untimed changes per boot are kept.
  - **Typical length:** the median of stages seen to begin and end, and ended by the next stage,
    not by unplugging. With an even count, it's the average of the two middle values.
  - **Tested** against the card's real log and made-up logs covering restarts, unplugging, a
    step drop and bench readings. The splitting code sits between `//<charges-js>` markers in
    the firmware, so it can be tested with Node.
- **`/charges.json`:** the same splitting, done on the ESP32 (`ctek_charges.cpp`), for the CYD
  display, which has too little memory to read the whole log.
  - **What it gives:**
    - `lengths`: for each step, the newest 10 lengths that count as "typical", each as
      `[start time, seconds, program]`.
    - `current`: the charge still going, with each stage's start and whether it's exact.
    - `lines` and `charges`.
  - **On 2026-12-12:** 520 bytes in 0.35 s for 572 lines, against 115 KB for `/log`.
  - **Tested:** `node tools/test-charges.js --cpp [log]` builds `ctek_charges.cpp` on this PC
    with MSVC (via `tools/charges-host-test.cpp`), and checks it agrees with the page's code.
    - **The cases:** the made-up logs, a real log, and a summer-time log (+01:00) of 12
      charges, which also checks the limit of 10.
    - **Untimed changes:** placed from a later line or from a clock, in UTC, summer time and
      across midnight; two restarts at uptime 1; and the limit of 64.
    - **With a clock:** `--clock TIME UPTIME` after the log gives the ESP32's clock when the
      log was taken. On 20 Dec's log, it placed Bulk at 13:08:47, exact.
    - **Live:** `/charges.json` also agreed with the page's code on the live log.
- **PC tools:**
  - **`tools/ctek-events.ps1 -Log logs/ctek-events.log`:** follows `/events` and logs each
    change, catching up from `/history` after a dropout.
    - **Silent connections:** 45 s with nothing, not even the 15 s keep-alive, counts as a
      dropout, since a WiFi drop can leave the connection open but dead. Tested on 12 Dec
      against a fake feed that went silent: it gave up after exactly 45 s.
    - **Not yet tested:** catching up from `/history` after a real dropout.
  - **`tools/esp32-ota.ps1`:** builds the firmware and installs it over WiFi, in pieces, then
    waits for it to confirm itself (see [How the firmware works](#how-the-firmware-works)).
    `-NoBuild` installs the last build; `-Force` installs even the version already running.

**Installing it** (once, by USB; after that `tools/esp32-ota.ps1` installs updates over WiFi):

1. Take the ESP32 out of the box and connect it to the PC (COM3).
2. Build and flash it as in [Building and flashing](#building-and-flashing). The layout starts
   as the built-in positions from before the move. The serial log should show
   `microSD: ... MB card` at start-up.
3. Put the ESP32 back, fit the ferrites, and close the box.
4. With the charger charging, ideally in Float (step 7 lit, see above), open
   http://ctek-esp32:8000/, press **Find the LEDs**, and check that the circles sit on the lit
   LEDs. It takes ~5–10 s: it finds the positions, then tunes the brightness. From the PC
   instead: `Invoke-WebRequest -Method Post http://ctek-esp32:8000/calibrate`.
5. For the PC-side reader too, copy the ESP32's `/layout` into `tools/ctek-mxs5-layout.json`:
   the positions, `threshold` as `minPeak` and `dim_threshold` as `minPeakDim`. Only if the
   ESP32 stayed on auto exposure (no brightness tuning) does
   `pwsh tools/ctek-leds.ps1 -Discover -SaveLayout -Annotate leds.png` suit instead (see
   [Reading the lights: `tools/ctek-leds.ps1`](#reading-the-lights-toolsctek-ledsps1)).

### Finding the lights after the camera moves

The LED positions depend on exactly where the camera sits, so they have to be found again
whenever the ESP32 is moved, e.g. when it's unplugged to fit ferrites. **Discovery** does this
from whichever LEDs are lit. It's in the ESP32 firmware (`/calibrate`, `cal`) and in
`tools/ctek-leds.ps1 -Discover`; the two are the same algorithm.

1. **Find the lit LEDs:** pixels at or above brightness 245, grouped into spots. Each spot's
   colour (green or orange) comes from its halo, since the core is saturated white.
   - **Fragments:** pieces of one LED are merged. Two spots merge only when their gap is under
     3 px and the smaller one's centre lies within one diameter of the larger one's centre.
   - **Why the second condition:** lit neighbours that don't touch are always further apart.
     Without it, the ESP32's raw frames merged neighbours on 2026-12-12 (see the test below).
2. **Fit a model of the panel:** the 14 LED centres as laid out on the MXS 5.0's front panel
   (measured from CTEK's product photo). Every pair of spots is tried as every pair of LEDs. That
   fixes the scale, rotation and position, so the camera can be at any angle and distance (LED
   spacing 5–80 pixels).
3. **Score each fit:** 10 points for each spot that lands on an LED, then adjustments:
   - **Colour:** +1 when the spot's colour matches the LED's, −2 when it doesn't.
   - **Steps:** −6 for each lit step whose previous step isn't lit, since steps light
     cumulatively.

   The lit power light and the car and AGM lights rule out the step row being shifted by one
   place.
4. **Refine:** a least-squares affine fit to the matched spots, which also allows for the camera
   looking at the panel slightly from the side. Then project all 14 positions, unlit ones
   included.
5. **Count dim step lights:** step 7 doesn't saturate (see "The MXS 5.0's lights"), so it may
   make no spot. A step light with no spot still counts as lit if it reads at least 220 and the
   step before it is lit. An unlit step beside a lit one glows at most ~165.
6. **Set the threshold:**
   - **Normally:** three-quarters of the way from the brightest unlit position to the dimmest
     lit one, so that it sits nearer the lit level, since glow varies over time.
   - **Limits:** at least 215, and at most 240 so that step 7 still reads lit even if it isn't
     lit during discovery. The 240 ceiling rises to 5 above the brightest glow, up to 245, if
     the glow is that high.
   - **Radius:** set from the LED spacing.
7. **Refuse to save a doubtful result:**
   - **Too few lights:** fewer than 3 matched.
   - **Ambiguous:** another placement that moves a lit LED by over half a spacing scores as
     well.
   - **No power light found.**
8. **Tune the brightness** (ESP32 only, after a sound fit). How bright the LEDs look depends on
   the distance and angle, and under auto exposure an unlit LED picks up glow from lit
   neighbours (180–228 here, against 247–255 lit).
   - **Only when step 7 is lit:** it's the dimmest LED, and at a shorter exposure its
     brightness relative to the others can't be known until measured. Tuned without it, the
     threshold could land above it, and Float would read as step 6.
   - **Otherwise:** auto exposure is kept, with the threshold from step 6. The reply's
     `brightness_tuning` says to run it again in Float.

   The tuning itself:
   1. **Try fixed exposures:** 4, 8 … 512 lines at the sensor's default gain. At each, measure
      the dimmest lit LED and the brightest unlit position, over 8 frames, keeping the worst of
      each.
      - **Why 8 frames:** the charger's LEDs are pulsed, and a short exposure catches a varying
        share of each pulse. At 4–32 lines even lit LEDs read black (12–15).
      - **What one frame did on 2026-12-12:** it chose 64 lines, where step 7 then read 114–204
        against a threshold of 137. In 44 minutes there were 521 spurious changes.
      - **With 8 frames:** it chose 128 lines. Step 7 then read 192–241 against 174 over a
        minute, with no spurious changes. It takes ~13 s.
   2. **Choose:** keep the exposure that separates them best, if it beats auto exposure by at
      least 10 and lit LEDs still read 150 or more. Otherwise stay on auto exposure.
   3. **Set the threshold:** 60% of the way from unlit to lit at that exposure. With step 7
      lit, that's set by step 7, the dimmest LED. It's conservative for the error light, never
      yet seen lit.
   4. **Give steps 7 and 8 their own threshold** (`dim_threshold`, the dimmer yellow-green
      lights):
      - **How:** a longer look at the chosen exposure, 30 frames (~3 s), then halfway between
        step 7's dimmest reading and the brightest unlit glow. It's kept only if it's below the
        main threshold.
      - **Why:** 8 frames saw step 7 at 212 at worst, but a minute of readings saw 192, only 18
        above the main threshold of 174.
      - **On 2026-12-12 at 21:59:** step 7 read at least 203 and the unlit glow at most 133 over
        30 frames, giving 168.
      - **Over the next 80 readings:** step 7 read 200–238 and the glow at most 138. There
        were no spurious changes, and tuning took ~16 s.
   5. **Report:** `/calibrate`'s reply gives the outcome (`brightness_tuning`, `dim_threshold`,
      `step7_min`, `confirm_unlit_max`) and lists every exposure tried. With a fixed exposure the pictures show little but the LEDs, which is all
      the overlay needs.

   Discovery itself always runs under auto exposure, so the lit LEDs saturate as step 1
   expects. A dry run (GET) puts the previous exposure back afterwards.

**Tested on 2026-12-11** with the two saved pictures (steps 3 and 4) and copies of the step-4
picture:
- **Moved camera:** rotated by 8–180°, scaled 0.7–1.6× and shifted, then saved as JPEG at
  quality 50.
- **Other charger states:** steps 6, 7 and 8, and the error light, painted in from real lit LEDs.

Every one found all 14 positions to within 1 pixel of the truth, at LED spacings of 8.7–19.9
pixels, and the reader then read each state correctly.

**Tested on 2026-12-12** for step 7's dim light, on the overnight snapshots (PC version):

| Case | Result |
|---|---|
| Float, step 7 found as a spot | Threshold 240; step 7 (249) reads lit |
| Float, spot level raised to 250 so step 7 makes no spot | Counted as lit from its brightness (247); threshold 239 |
| Float, step 7 dimmed to 241 or 231 | Counted as lit; threshold 234 or 227, below it |
| Float, step 7 dimmed to 211 | Not counted: below 220, it reads off (the limit of the rule) |
| Absorption and Analyse (00:07, 00:47) | Steps 5 and 6 glow up to 127 and aren't counted lit; threshold 240 |
| All 62 snapshots with a sound fit | No step counted lit without a spot; thresholds 235–240 |

Two cases show the limits of the rule. At 231, step 7 sits within a few points of the motorcycle
light's glow, which reached 228 overnight. Only brightness tuning, which then runs because step
7 is lit, could separate them. Below 220 it isn't counted at all.

**First run on the ESP32, 2026-12-12 at 17:20** (Bulk, after moving the ESP32 further from the
charger): the camera had moved, so the built-in positions missed every LED.
- **First try:** wrong by ~5–7 px.
  - **The cause:** lit LED cores in the raw frame were ~70–80 px in area, ~4.9 px in radius,
    and neighbours were 12.7 px apart.
  - **What went wrong:** the old merge rule (gap under 3 px) joined steps 2 and 3, and car and
    AGM. Discovery then fitted the car LED to the middle of the car/AGM pair.
  - **The PC's copy was right:** the JPEG cores were smaller, so it found all 6 lit LEDs.
- **With the second merge condition:**
  - **On the ESP32:** all 6 lit LEDs became spots and matched. Fit error 0.48 px, spacing
    12.6 px, rotation −9.5°, 299 ms. That agrees with the PC (0.5 px, 12.7 px, −9.3°).
  - **Saved:** threshold 240, with the brightest unlit LED at 213 and lit ones at 254.
  - **The PC's copy on all 76 snapshots:** 64 unchanged. 9 Float fits kept all 10 lit LEDs,
    with an equal or lower fit error, and kept fragments of the dim step 7 as extra unmatched
    spots. One overnight fit improved, and the 3-LED bench shots went from "only 2 matched" to
    "ambiguous", correctly.

**On the ESP32 since 12 Dec:** the firmware's version is a straight port of the PC version, and
runs in the box. It found the LEDs in Bulk from 6 lit LEDs (299 ms), and in Float from 10, with
steps 1–7 in one row of lit neighbours (967 ms, plus ~13–16 s of brightness tuning).

**What it needs:** the charger charging, so that power, the car and AGM lights, and at least
one step are lit. With only the power light lit (before charging), it refuses: one light can't
place the panel.

**Best run in Float (step 7 lit):** brightness tuning runs only then. Earlier in the charge,
discovery still works, but stays on auto exposure with its threshold of 240 or less.

### Reading the lights: `tools/ctek-leds.ps1`

```powershell
pwsh tools/ctek-leds.ps1                                   # one reading from the ESP32
pwsh tools/ctek-leds.ps1 -Watch -Every 60 -Log ctek.log    # print each change, log every reading
pwsh tools/ctek-leds.ps1 -Frames 4                         # 4 snapshots; on in some = blinking
pwsh tools/ctek-leds.ps1 -Image snap.jpg -Annotate leds.png  # check the layout on a picture
pwsh tools/ctek-leds.ps1 -Image snap.jpg -Find             # list bright spots, to recalibrate
```

Output is one line, e.g. `step 4/8 Absorption  mode car+agm  power on  error off`. `-Json`
gives every light's state and peak brightness.

- **How it works:**
  1. It fetches a snapshot, retrying up to 6 times, and rejects frames that arrive short.
  2. It decodes the picture with .NET, so nothing needs installing.
  3. At each light's position in `tools/ctek-mxs5-layout.json`, it takes the peak brightness
     within 3 pixels. A light counts as lit if that peak is at least `minPeak`, and at least 80
     above the picture's median.
- **Now 174, and 168 for steps 7 and 8, copied from the ESP32** at 21:59 on 12 Dec, along with
  its positions. The layout's `minPeakDim` holds the steps 7–8 threshold, from the ESP32's
  `dim_threshold`. The PC's own `-Discover` drops it when saving.
  - **Why copied:** brightness tuning set the ESP32 to a fixed exposure of 128 lines, so
    snapshots no longer saturate the LEDs. At that exposure, step 7 reads 192–241 and the
    brightest unlit light up to 138.
  - **Don't use `-Discover -SaveLayout` at a fixed exposure:** discovery expects auto exposure.
    On such a snapshot it picked 215, only 5 below step 7.
- **From 17:29 to 20:46 on 12 Dec, 236:** set by `-Discover -SaveLayout` in Bulk, under auto
  exposure, after the camera moved.
- **Before that, 238:** it sat midway between the extremes seen overnight on 11–12 Dec, with
  the camera's old position.
  - **Lit lights:** the others saturate, the green power light included, reading 250–255.
    Step 7 (green) reads only 247–251.
  - **Unlit lights:** they pick up glow from their neighbours, 12 pixels away, and the glow
    varies. The motorcycle light, next to the lit car light, read 198–228 and crept up through
    the night. RECOND read 138–183, and an unlit step next to a lit orange one up to 163.
    Step 8, next to the dimmer step 7, read only 30–45. Lights with no lit neighbour read
    12–33.
  - **History:** the threshold was 235 until 12 Dec. Raising it towards 245, as once planned,
    would miss step 7.
  - **Little room:** if an unlit light ever reads lit, or step 7 reads off, the camera's
    exposure needs changing rather than the threshold.
- **Tested:**
  - **First tests:** three saved pictures (before charging, step 3 and step 4) and the live
    camera (3 snapshots, step 4, car + AGM, power on). All read correctly. Over the poor link,
    the live reading took 153 s for its 3 snapshots.
  - **Overnight, 11–12 Dec:** 599 readings in watch mode, with none failed and every step change
    seen.
  - **With the 12 Dec layout:** all 57 readable overnight snapshots read correctly (steps 4, 5
    and 7).
- **Positions:**
  - **Now:** the ESP32's, from discovery in Float at 21:59 on 12 Dec. 10 lit LEDs matched (power,
    steps 1–7, car and AGM), with a fit error of 1.2 px.
  - **Projected, never seen lit:** step 8 (Pulse) and the error light. Check them with
    `-Annotate` when they first light.
  - **After the camera moves** in the box: find the LEDs again on the ESP32, ideally in Float,
    then copy its `/layout` as in step 5 of "Installing it" above.
  - **Before the move on 12 Dec:** measured by hand on lit LEDs and faint glow, with step 8 and
    error estimated.

## The CYD display (`cyd-display/`)

A CYD (ESP32-2432S028: an original ESP32 with no PSRAM, a 2.8" 320×240 colour screen and
touch) shows the charger indoors. It draws CTEK's picture of the MXS 5.0, with each LED lit,
off or blinking as `/status` reports it. A third view shows the camera's own picture of the
LEDs instead. The first two are pictured in [The display indoors](#the-display-indoors).

- **The board:** the second of RailInfo's two landscape CYDs.
  - **Identity:** MAC 28:05:a5:2e:f3:30, MicroPython 1.27.0, ILI9342 panel. Its CH340 was on
    COM4 on 12 Dec and COM7 on 13 Dec: COM ports shuffle, so check the MAC.
  - **Shared with RailInfo:** the display driver, `boards.py` and the font are RailInfo's
    (`D:\Projects\RailInfo\clients\cyd`), unchanged, so both clients can live on the board.
- **The screen:**
  - **Three views:** BOOT or a tap moves on to the next.
    - **Zoomed on the lights** (picture 320×159), shown at start.
    - **The whole charger** (320×119, the white background turned black).
    - **Live** (320×159): the camera's picture of the LEDs and nothing else, turned so steps
      1–8 lie level, with the ESP32's rings and labels (see "The live view" below). The text
      below is the zoomed view's.
  - **The LEDs:**
    - **Steps:** lit ones are orange or green with a glow. Unlit ones are a dark disc with
      their white ring and number.
    - **Program, power and error:** dots, either lit or grey.
    - **Blinking:** half a second on, half off.
  - **The text below:**
    - **Large:** the step and stage, e.g. `4 Absorption`: orange for steps 1–6, green for 7–8.
      The ESP32's WiFi strength is to its right in green, e.g. `-71 dBm`.
    - **Zoomed, on the left:** the program, or `Error light on` in red, then
      `Updated 18:05:17`, the ESP32's clock at the last reading.
    - **On the right, in both views:** when each stage of this charge began, e.g.
      `3 by 17:26  4 17:32`.
      - **Layout:** two per line, oldest first. That's the newest four in the zoomed view, and up
        to all eight in the whole view.
      - **The columns:** each is as wide as its widest cell. Stage numbers sit at its left edge
        and times at its right, so both line up down the column, with any "by" between.
      - **"by":** the stage was already under way when the ESP32's record of it begins, so it
        began by then.
      - **Clearing:** they clear when the step drops, i.e. a new charge.
      - **The next stage's estimate:** the last cell, in grey, e.g. `5 ~21:27`. Once that
        time has passed it shows `5 due`. See "Estimating the next stage" below.
      - **The "~":** the Dot Matrix font has no "~" (nor "@" or "^"); it draws a box. So
        `ctek_board.py` wraps the font and adds one in its own 2-pixel dots, leaving
        RailInfo's shared font file unchanged.
    - **The whole view, on the left:** the program, the time of the last change, `Power on`,
      then `Updated`. `Error` appears in red beside Power only while the error light is lit.
  - **When the box doesn't answer:** the last reading stays. After 15 s the bottom line turns
    red: `No reply since 18:05`. The WiFi strength disappears until a reply.
- **The live view:**
  - **The picture:** `/panel.rgb565?w=320&h=159&green=90`, made on the ESP32 (see
    [How the firmware works](#how-the-firmware-works)). It's fetched after each reading while
    the view is shown, so every ~5 s, with a 10 s timeout.
  - **Drawn as it arrives:** at ~100 KB it's far too big for memory, so it goes from the socket
    to the screen through the screen's one 12 KB buffer, 19 rows at a time. Cut short, the rows
    already drawn stay.
  - **The rings:** lit is solid in the LED's colour, blinking dashed in it, off thin and grey.
    So the view shows both what the camera sees and what the ESP32 makes of it, and where it
    looks.
  - **When a picture fails:** the last one stays, and the bottom line says `No picture since
    13:41` (or `No picture yet`) in orange. Firmware older than 2026-12-20 answers 404, so the
    view stays black.
  - **Its load on the box's link:** ~100 KB per picture, after every reading. With the link
    at ~10 KB/s, as just after the install, a picture takes ~10 s and keeps the link busy.
  - **Tested on the device, 20 Dec at 20:22:** tapped to the live view, the CYD drew the
    camera's picture in 11.7 s and 9.9 s, with the WiFi driver's memory at ~33 KB. Drawn on
    the PC from one fetched at 20:21, it showed steps 1–7, power, car and AGM lit and ringed,
    the frame turned level. That fetch took 14.8 s (first byte at 3.8 s).
  - **Tested earlier on 20 Dec, before the new firmware was in:**
    - **The picture, on the PC:** `tools/test-panel.ps1` on the 13:31 and 13:41 snapshots
      (Bulk), and on 12 Dec 21:11 (Float, step 7 lit). The rings land on the lit LEDs. Today
      the power LED's ring sits ~3 camera pixels right of its glow; it was centred on 12 Dec.
    - **The screen, on the PC:** `render_screen.py --view live --panel FILE`.
    - **On the board:** the CYD drew a picture from a file on its flash in 209 ms, with no
      large allocation. The screen, read back with `screenshot.py`, matched.
    - **Memory:** with the new client running, the WiFi driver kept ~33 KB and free heap was
      ~50–54 KB in the zoomed view, as before.
- **How it works:**
  - **Polling:** `/status` every 5 s, with a 4 s timeout so a lossy link can't hang it.
  - **Stage times:** fetched at start and at each new stage. A failed fetch is retried after
    60 s.
    - **From `/charges.json`** (since 13 Dec): its `current.stages`, which the ESP32 works out
      from its card's log, so they outlast the ESP32's restarts.
      - **Parsed from the socket** as it arrives, since the reply grows with the stage lengths
        it lists (at most 10 per step).
      - **Timeout:** 10 s, since the ESP32 reads its whole log for it: 0.34 s for 572 lines on
        13 Dec.
      - **Used only if it agrees:** its last stage must be the step `/status` gives.
      - **Short steps left out:** a step lit for under 15 s before the next isn't a stage there.
        So step 6, lit for a moment before Float on 12 Dec, no longer shows; the pictures at the
        top are from before.
    - **Else from `/history`:** the ESP32's last 100 changes since it last started, read a line
      at a time, since all 100 would be ~33 KB. That's the fallback with no card, an older
      firmware, or a reply that disagrees or fails.
    - **In between:** a new stage's time is the `since` of the `/status` that first showed it.
    - **Why `/history` wasn't enough:** after the ESP32 restarts, its `/history` starts afresh,
      with no stage change in it, and the CYD skips its first readings (under 10 s of uptime).
      - **A CYD already running:** it kept the times it had.
      - **A CYD that started then:** it showed no stage times until the next stage. Seen on
        13 Dec, with the ESP32 up since 22:13 on 12 Dec: first in `render_screen.py`, then on
        the board itself, once it was moved to the PC and had started again (`Updated
        17:12:24`, and nothing on the right).
  - **Drawing:**
    - **The picture:** no whole screen fits in memory, so the base picture (every LED off)
      streams from flash, 19 rows at a time.
    - **A changed LED:** one cell of about 1 KB is resent, the LED's on or off version.
    - **Text:** RailInfo's way: Writer draws into a 1-bit strip, coloured as it's sent, and
      only changed lines are resent.
  - **Over USB:** it prints each reading, the free heap, the WiFi driver's free memory
    (`wifi-mem`) and each changed text line, which shows what's on the screen.
  - **The modules:** `ctek_client.py` (input, network, the main loop; installed as
    `main.py`), `ctek_board.py` (the screen) and `ctek_stages.py` (stage times and
    estimates).
- **Estimating the next stage:** the current stage's start plus the median of how long that
  step has taken before.
  - **What it has seen:** seeds from the PC's logs, plus what the CYD learns.
    - **Absorption:** 235 min, 11–12 Dec, ~20:50 to 00:45:43.
    - **Analyse:** 3 min, 00:45:43 to 00:48:44.
    - **Bulk:** 15 min, 12 Dec, started 17:15–17:20, ended 17:32:47.
  - **Learning:** the CYD learns each stage it sees begin and end in `/history`, with the
    power on and the same program throughout, so bench readings don't count. It keeps them in
    `/ctek/learned.json`, the newest 10 per step, and the deploy leaves that file alone.
  - **No estimate:** a step that has never been seen to finish has none, e.g. Float. The
    manual gives Float up to 10 days.
  - **How good it is:** rough. Bulk and Absorption end on the battery's state, which the
    camera can't see, so a flatter battery runs longer. It gets better as charges are
    learned.
- **Memory:** this ESP32 has no PSRAM.
  - **The problem:** the Python heap starts at 56 KB and grows in 56 KB steps into the memory
    the WiFi driver needs, whenever an allocation won't fit its free space. It never gives that
    memory back. The stage-time version failed at start-up with `OSError: WiFi Out of Memory`.
  - **The fix:**
    - **WiFi first:** the WiFi driver starts before anything else.
    - **Smaller modules:** the code is split into three.
    - **One buffer:** the screen uses one 12 KB buffer, where before it had 24 KB + 5 KB +
      1 KB.
  - **Now:** the heap grows once, to 112 KB, and the WiFi driver keeps ~32 KB once joined.
- **The pictures:** `tools/make_art.py` makes them from `art/mxs5-front.webp`.
  - **The source:** CTEK's product photo, the one the firmware's panel model was measured on,
    so the LED centres come from `ctek_leds.cpp` (MX/MY).
  - **Running it:** it needs Pillow, which RailInfo's venv has; `uv run --offline --with
    pillow` can't resolve it here.
    `D:\Projects\RailInfo\.venv\Scripts\python.exe -I cyd-display\tools\make_art.py`
  - **Output:** `ctek_art.py` and `ctek/*` go to the device and are in git. Previews at 3× go
    to `art/preview/`, which git ignores.
  - **`--green`** (default 0.9): scales the device files' green, since this TFT shows green
    strongly.
- **Screenshots:** photos of the panel are hard to read, so there are two ways to get the
  screen as a PNG. Both store the RGB565 values the CYD sends, and the panel shows green more
  strongly than they do.
  - **`tools/screenshot.py`, from the board over USB:** it reads the screen back from the
    display's own memory.
    - **How:** it opens the port with DTR and RTS low, so the board isn't reset, and stops the
      client with Ctrl-C; the screen keeps its picture. In the raw REPL it reads the display's
      memory with RAMRD (0x2E) over the display's MISO (GPIO 12), a row at a time, then resets
      the board so the client starts again. It needs pyserial, so run it with the uv mpremote
      tool's Python.
    - **A quirk:** each pixel's red byte comes one pixel late. The first try showed coloured
      fringes, and the tool allows for it.
    - **As the screen is:** `screenshot.py COM7 now.png`. It takes ~30 s, mostly the serial
      transfer.
    - **At a past moment:** `--draw zoom|whole --at TIME --rssi N` has the board draw that view
      itself, with `ctek_board.py`, from the card's log as below. Learning is switched off for
      it, so `/ctek/learned.json` isn't touched.
  - **`tools/render_screen.py`, on the PC:** runs `ctek_board.py` on CPython against a
    stand-in display that keeps every pixel sent to it. MicroPython's `framebuf`, `uctypes` and
    ticks are replaced by small CPython versions; the board's files and RailInfo's shared ones
    are used unchanged.
    - **Live,** from the ESP32's `/status`, then `/charges.json` (or `/history`), as the CYD
      reads them: `python -I cyd-display\tools\render_screen.py zoom.png --view zoom`
    - **At a past moment,** from the card's log: the changes since the ESP32 last started stand
      in for `/history`. The log has no WiFi strength, so give it, e.g.
      `--at 2026-12-12T19:58:59 --rssi -71`.
    - **The live view:** `--view live` fetches the picture from `/panel.rgb565` now, even with
      `--at`. `--panel FILE` takes it from a file instead, such as `test-panel.ps1 --raw`'s.
  - **Checked on 13 Dec:** for the moments of the photos in
    [The display indoors](#the-display-indoors) (`--at 2026-12-12T19:58:59 --rssi -71`, and
    `--view whole` or `--draw whole` with `--at 2026-12-12T19:59:20 --rssi -72`):
    - **Board and PC agree:** the board's screens, read back, matched the PC's drawings in all
      76,800 pixels of each view. The PNG files are identical.
    - **The text:** the same as in the photos, line for line.
    - **Afterwards:** the client restarted and read every ~5 s, with the WiFi driver's memory at
      ~33 KB.
- **Installing:**
  1. Copy `ctek_config.py.example` to `ctek_config.py` (ignored by git) and fill in the WiFi.
  2. `pwsh cyd-display/deploy.ps1 -Port COM4 -Autostart`.
     - **Without `-Autostart`:** RailInfo stays `main.py`. Try the display with
       `mpremote connect COM4 run cyd-display/ctek_client.py`.
     - **If the board is busy:** it often resets as mpremote first connects while the client
       runs, and mpremote then says `could not enter raw repl`. The script retries, and a
       second try works.
  3. **Back to RailInfo:** `mpremote connect COM4 cp :railinfo_client.py :main.py`, then
     `mpremote connect COM4 reset`. The board's `railinfo_client.py` is the one it ran,
     older than RailInfo's repo copy.
- **`DEMO = True`** in `ctek_config.py` cycles made-up readings (all off, power only, Bulk,
  Float, all on, all blinking), to check every LED's look without the charger changing.
- **Tested on 12 Dec:**
  - **Live:** it showed step 4 Absorption, `01111100000110`, the same as the ESP32 gave the PC.
  - **No reply:** with replies cut off after two, the reading stayed, and the red line appeared
    19 s after the last good reply.
  - **10-minute run:** 111 readings, none missed. Free heap stayed flat: ~53.9 KB in the
    zoomed view, ~40.0 KB in the whole view.
  - **Stage times:** from boot it showed `4 by 17:32` from `/status`, then `/history` (3
    changes) gave `3 by 17:26  4 17:32`. Bulk began at ~17:20, before the ESP32 restarted at
    17:25:55.
    - **The demo readings:** filled both views' columns, and cleared at a new charge. In the
      whole view, `Error` appeared beside Power only for the error-lit readings.
    - **Memory:** free heap before each clean-up was then ~47 KB zoomed and ~35 KB in the
      whole view, flat over 2 minutes.
  - **The estimate:** checked on the board with made-up history.
    - **Learning:** a full night gave Bulk 9 min, Absorption 235 min and Analyse 3 min, and
      the same history again added nothing.
    - **Bench readings:** taught nothing.
    - **Today's charge:** it gave step 5 at `~21:28`, then `due` after that. After Analyse,
      without Recond, it predicts step 7.
    - **Live from boot:** `3 by 17:26  4 17:32  5 ~21:27`.
  - **The estimate's first real test:** it gave Absorption's end as ~21:27, from the seed of
    235 min. Analyse began at 19:55:06, after 2 h 22 min.
    - **Learned:** at 21:37 `/ctek/learned.json` held step 4, 8,539 s (from 17:32:47), and
      step 5, 178 s (from 19:55:06). Both match the event log to the second.
    - **Not changed yet:** with two figures, the median takes the upper one, so Absorption
      still estimates 235 min until a third charge.
  - **Colours:** they look right on the panel with `--green` at 0.9.
- **Stage times from `/charges.json`, tested on 13 Dec** (the ESP32 up since 22:13 on 12 Dec):
  - **On the PC:** `Stages.from_charges` passed made-up cases: no charge, no stages, a last
    stage that disagrees with `/status`, `exact` kept, and a new stage after it, provisional
    until the next fetch.
  - **On the board, from start-up:** `stages from charges.json`, then `3 by 17:26  4 17:32` and
    `5 19:55  7 19:58`, where before it showed none. A screenshot read back from the board
    showed the same.
  - **The fallback, on the board:** with `/charges.json` answering 404, or a port that resets
    the connection, it fell back to `/history` in ~0.4–0.5 s. The real fetch took 825 ms.
  - **Memory:** the WiFi driver kept ~33.3 KB, as before, so the heap didn't grow. Free heap
    was ~51–52 KB in the zoomed view.
- **Watching it over USB:** connecting with `mpremote` stops the running client, so reset the
  board afterwards. Reading the serial port with DTR and RTS low watches it without stopping
  it.

## The Raspberry Pi camera

The first camera, a Raspberry Pi 1 B+ with the original camera module, is shut down. Its setup
(the stream service, boot-time tuning, the SD card, known issues) and the side-by-side
comparison with the ESP32 (frame rate, latency, colour) are in
[docs/raspberry-pi.md](docs/raspberry-pi.md).

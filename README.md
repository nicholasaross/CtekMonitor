# CtekPiCamera

A live camera stream from a Raspberry Pi 1 Model B+ (`ctek-pi`) with the original
Raspberry Pi camera, viewable in any browser on the local network.

| URL | What it gives you |
|---|---|
| http://ctek-pi:8000/ | Web page with the live stream |
| http://ctek-pi:8000/stream.mjpg | Raw MJPEG stream (VLC, Home Assistant, etc.) |
| http://ctek-pi:8000/snapshot.jpg | The latest single frame as a JPEG |

Stream: 640×480 at ~9–10 fps, ~200 KB/s per viewer. `ctek-pi-snapshot.jpg` in this
folder is a sample frame.

An ESP32-S3 camera board (`ctek-esp32`) serves the same stream on the same URLs, port, size and
frame rate, so the two can be compared. See [ESP32-S3 camera](#esp32-s3-camera-ctek-esp32) and
[Comparing the two cameras](#comparing-the-two-cameras).

## Files in this folder

| File | Installed on the Pi as | Purpose |
|---|---|---|
| `pi-camera-stream.py` | `/usr/local/bin/pi-camera-stream.py` | Picamera2 capture + hardware MJPEG encoder + small HTTP server |
| `pi-camera-stream.service` | `/etc/systemd/system/pi-camera-stream.service` | systemd unit: starts the stream on boot, restarts it if it crashes |
| `tools/nm-netplan-to-keyfile.sh` | `/root/nm-netplan-to-keyfile.sh` (one-off, already run) | Moves the WiFi connection from netplan to a native NetworkManager keyfile, rolling back automatically if WiFi doesn't reconnect (see [Tuning](#tuning)) |
| `esp32-camera-stream/` | (flashed to the ESP32-S3, not the Pi) | Arduino firmware for the ESP32-S3 camera: the same web page, stream and snapshot as the Pi |
| `compare.html` | (open on the PC) | Both live streams side by side |
| `tools/measure-stream.py` | (run on the PC) | Reads both streams at once and reports frame rate, frame timing, frame size and bandwidth |
| `tools/latency-clock.py` | (run on the Pi when needed, from `/tmp`) | Serves a millisecond clock page for latency tests; the page keeps in step with the server's clock |
| `tools/record-latency.py` | (run on the PC) | Saves every frame from both streams, named by its arrival time on the latency clock |
| `tools/ctek-leds.ps1` | (run on the PC, PowerShell 7) | Reads the CTEK MXS 5.0's LEDs from the ESP32's snapshots: charging step, program, power, error |
| `tools/ctek-mxs5-layout.json` | (read by `ctek-leds.ps1`) | Where each charger LED appears in the ESP32's picture, and the brightness threshold |
| `tools/ctek-events.ps1` | (run on the PC) | Follows the ESP32's live LED readings (`/events`) and logs each change |
| `tools/esp32-ota.ps1` | (run on the PC) | Builds the ESP32 firmware and installs it over WiFi |
| `cyd-display/` | (copied to a CYD, not the Pi) | MicroPython client showing the charger's picture with its LEDs as the ESP32 reads them (see [The CYD display](#the-cyd-display-cyd-display)) |

## Hardware

- **Board:** Raspberry Pi 1 Model B+ Rev 1.2 (BCM2835, single-core ARMv6 at 700 MHz, 512 MB RAM)
- **Camera:** Raspberry Pi Camera v1.3 (OmniVision OV5647 sensor)
  - **Cable at the Pi end** (the CAMERA connector, between HDMI and the audio jack): the silver contacts face the HDMI port.
  - **Cable at the camera end:** the silver contacts face the camera's circuit board. It was originally fitted the wrong way round here, so the camera wasn't detected.
- **Network:** D-Link USB WiFi adapter (Ralink rt2800usb driver, MAC `00:26:5A:7F:AA:5B`). The B+ has no built-in WiFi. The Pi gets its address by DHCP (last seen at `192.168.1.116`), and the hostname resolves as `ctek-pi` / `ctek-pi.lan`. The WiFi profile is the NetworkManager keyfile `/etc/NetworkManager/system-connections/<network name>.nmconnection` (not netplan; see [Tuning](#tuning)).

## Operating system

Raspberry Pi OS 13 "Trixie", 32-bit (Raspbian), kernel 6.18 `rpi-v6`. The Pi boots to a
**text console without the desktop** to save CPU and memory (see [Tuning](#tuning)).

## SD card

- **Current card:** SanDisk 32 GB (`SL32G`, made 05/2016, before the A1 rating existed).
- **The B+'s card reader is the speed limit.** It runs the card at 50 MHz "high-speed", 4-bit,
  so about **25 MB/s maximum** for any card. Small 4 KB reads measured ~2 MB/s (~500 reads/s).
- **Space used (2026-12-09):** about **3.9 GB** (3.8 GB system, 98 MB boot), most of it
  programs in `/usr`. It grows very little: logs are capped at 64 MB, there's no swap file, no
  video is stored, and the planned LED reader's data would be under 1 MB a year.
- **Reclaimable if ever needed:** `sudo apt clean` (~126 MB), the unused `rpi-v7` and `rpi-v8`
  kernels, and the desktop packages (~1 GB+).

### Recommended replacement card

| Card | Part number | Verdict |
|---|---|---|
| **Kingston Industrial microSD 8 GB** | `SDCIT2/8GB` (`SDCIT2/8GBSP` without adapter) | **First choice.** A1, U3, V30; pSLC flash, ~1,920 TB written endurance; −40 to 85 °C; 3-year warranty |
| Transcend Industrial 8 GB (USD410M) | `TS8GUSD410M` | Alternative. A1, industrial MLC, but only U1 (lower rated speeds) |
| SanDisk Industrial 8 GB | (various) | Avoid: not A1-rated |

- **Size:** 8 GB fits with ~3 GB to spare. 16 GB leaves room for a future OS upgrade.
- **Expect a modest gain, not a dramatic one.** Booting and loading programs is mostly small
  random reads, which A1 guarantees a minimum rate for. Sequential ratings (80–100 MB/s) are
  wasted behind the 25 MB/s reader.
- **A good 32 GB A1/A2 card** (Raspberry Pi's own, or Samsung PRO Endurance) performs about the
  same on this Pi, is often cheaper, and needs no shrinking. The Kingston's advantages are
  endurance and its industrial-grade build, which suit an always-on device.

### Moving to a smaller card

The system partition was expanded to fill the 32 GB card, so a byte-for-byte image won't fit a
smaller one. Options:

1. **Clone on the Pi**, with the new card in a USB card reader, using a tool that copies files
   rather than the raw card.
2. **Shrink the image on a Linux machine** (e.g. PiShrink), then write it to the new card.
3. **Fresh install** with Raspberry Pi Imager, then reapply the setup described in this README.

## Access

| Account | Purpose | Login |
|---|---|---|
| `ctek-controller` | Owner account | Password (set in Raspberry Pi Imager) |
| `claude` | Admin account used by Claude Code | SSH key only: no password, passwordless `sudo`, member of `video` |
| `camstream` | System account the stream service runs as | No login; member of `video` |

The `claude` key pair lives on the Windows PC at `~\.ssh\ctek-pi_claude` (ed25519, no passphrase).

```powershell
ssh -i ~\.ssh\ctek-pi_claude claude@ctek-pi
```

To remove the `claude` account:

```bash
sudo deluser --remove-home claude && sudo rm /etc/sudoers.d/010_claude-nopasswd
```

## Camera setup

In `/boot/firmware/config.txt` (the original is saved as `config.txt.bak-before-camera`):

```ini
camera_auto_detect=0      # was 1
[all]
dtoverlay=ov5647          # load the v1.3 camera driver explicitly
```

Check the camera is detected:

```bash
rpicam-hello --list-cameras     # should list: 0 : ov5647 [2592x1944 ...]
```

### Why the stream reads the sensor at 1296×972

The OV5647's native **640×480 mode is broken on this Pi**: frames arrive with magenta and green
banding, the bottom ~40% is missing, and capture then stalls. The 1296×972 and 2592×1944 modes
are clean. The stream therefore reads out the 1296×972 binned mode and lets the ISP scale it to
640×480 (`STREAM_SENSOR_MODE=1296x972`). Don't change this to 640x480.

### PipeWire must not touch the camera

WirePlumber (part of the PipeWire audio/video service) has a libcamera monitor that opens the
camera devices. That interrupted captures, which then stalled. It is disabled for all users by
`/etc/wireplumber/wireplumber.conf.d/50-disable-libcamera.conf`:

```
wireplumber.profiles = {
  main = {
    monitor.libcamera = disabled
  }
}
```

PipeWire and WirePlumber are also masked for the `claude` user (`systemctl --user mask ...`), so
SSH logins don't start them.

## The stream service

The service runs `python3 /usr/local/bin/pi-camera-stream.py` as `camstream`. The script uses
Picamera2 with a YUV420 main stream and `MJPEGEncoder`, which uses the Pi's hardware JPEG
encoder.

Settings are environment variables in the service file:

| Variable | Default | Notes |
|---|---|---|
| `STREAM_WIDTH` / `STREAM_HEIGHT` | 640 / 480 | Output size |
| `STREAM_FPS` | 10 | The B+ manages ~9–10 fps; 15 gives no real gain |
| `STREAM_PORT` | 8000 | |
| `STREAM_SENSOR_MODE` | 1296x972 | See above; avoid 640x480 |

Useful commands on the Pi:

```bash
systemctl status pi-camera-stream
sudo journalctl -u pi-camera-stream -b          # this boot's log
sudo journalctl -u pi-camera-stream -b -1       # previous boot's log
```

### Updating the stream from this PC

```powershell
scp -i ~\.ssh\ctek-pi_claude pi-camera-stream.py pi-camera-stream.service claude@ctek-pi:/tmp/
```

```powershell
ssh -i ~\.ssh\ctek-pi_claude claude@ctek-pi "sudo systemctl stop pi-camera-stream && sudo install -m 755 /tmp/pi-camera-stream.py /usr/local/bin/ && sudo install -m 644 /tmp/pi-camera-stream.service /etc/systemd/system/ && sudo systemctl daemon-reload && sudo systemctl start pi-camera-stream"
```

The stream is stopped **before** `daemon-reload`, so systemd's reload doesn't overrun the
watchdog. See [Known issues](#known-issues).

## Tuning

Changes made to cut boot time and free memory and CPU:

| Change | How | Undo |
|---|---|---|
| Boot to console, no desktop | `raspi-config nonint do_boot_behaviour B2` | `sudo raspi-config nonint do_boot_behaviour B4` (desktop with auto-login, as originally set up) |
| No console auto-login | Removed `/etc/systemd/system/getty@tty1.service.d/autologin.conf` | Restored by the `B4` command above |
| cloud-init off (only needed for Imager's first-boot setup) | `/etc/cloud/cloud-init.disabled` | `sudo rm /etc/cloud/cloud-init.disabled` |
| Desktop display tests off | `systemctl disable rp1-test glamor-test` | `sudo systemctl enable rp1-test glamor-test` |
| NFS services off (port 111 closed) | `systemctl disable --now rpcbind.socket rpcbind.service nfs-blkmap.service nfs-client.target` | `sudo systemctl enable --now rpcbind.socket nfs-client.target` |
| Persistent logs | `/etc/systemd/journald.conf.d/90-persistent-storage.conf`: `Storage=persistent`, `SystemMaxUse=64M`, `SyncIntervalSec=30s` | Delete the file, then `sudo systemctl restart systemd-journald` |
| Swap: plain zram, `rpi-swap` replaced | `rpi-swap-generator` masked (`/etc/systemd/system-generators/rpi-swap-generator -> /dev/null`). Static config in `/etc/systemd/zram-generator.conf.d/20-rpi-swap-zram0-ctrl.conf`: zram0, size = RAM (426 MB), zstd, priority 100, no backing file. `/var/swap` deleted. | Delete both files and reboot. `rpi-swap` recreates `/var/swap`. |
| WiFi as a native NetworkManager keyfile, not netplan | `tools/nm-netplan-to-keyfile.sh`: `/etc/NetworkManager/system-connections/<network name>.nmconnection`. `/etc/netplan/` is empty; the original is in `/root/netplan-backup/`. | Copy the backup into `/etc/netplan/`, delete the keyfile, then `sudo systemctl restart NetworkManager` (stream stopped first) |

**Why the swap and WiFi changes help.** Each `systemctl daemon-reload` re-runs about 20
systemd generators. On this B+ just starting a program takes ~1 s, and `rpi-swap-generator`
took **14 s**, because it starts Python. `rpi-swap` also re-sized and re-initialised the
`/var/swap` writeback file at every boot (`rpi-resize-swap-file`, ~48 s), using Python and Perl,
yet nothing was ever written back to it. Separately, Raspberry Pi OS's NetworkManager (built with
netplan support) runs a netplan "split/dedup" pass at every start while any netplan-generated
connection exists. Each pass is `netplan generate` plus a `daemon-reload`, three of them, which
added ~2 minutes to boot. With no netplan connections it does just one.

Effect, measured on 2026-12-09:

| | Original (desktop, auto-login, cloud-init) | After service trimming | After swap + WiFi changes |
|---|---|---|---|
| Boot (`systemd-analyze`) | 6 min 28 s | 5 min 9 s | **2 min 44 s** |
| `NetworkManager.service` at boot | 2 min 20 s | 2 min 46 s | **1 min 2 s** |
| systemd reloads at boot | 3 × 30–45 s | 3 × 30–45 s | **1 × 22 s** |
| Camera ready after its service starts | ~4 min | ~15 s | ~20 s |
| Stream available after power-on | ~6½–10 min | ~5 min | **~3 min** |
| Free memory (`available`) | 186 MB | 278 MB | 281 MB |
| Idle CPU with the stream running | ~23% | ~46% | ~46% |

The biggest remaining boot items are `NetworkManager.service` (~1 min, of which ~22 s is its
one remaining netplan reload) and the SD card itself (~35 s).

The 40 package updates installed on 2026-12-09 were security and bug fixes (OpenSSL, glibc,
D-Bus, wpa_supplicant, ffmpeg and WiFi firmware for other chips). None were kernel, boot firmware
or camera updates. The first two attempts were cut short by watchdog resets (see
[Known issues](#known-issues)). With the stream stopped, they completed cleanly.

## Known issues

- **The watchdog resets the Pi if `systemctl daemon-reload` runs while it's busy.**
  - **The watchdog:** Raspberry Pi OS enables the hardware watchdog with `RuntimeWatchdogSec=1m`
    (`/usr/lib/systemd/system.conf.d/40-rpi-enable-watchdog.conf`).
  - **Reloads are slow:** on this B+, every `daemon-reload` takes **~10–20 s** because systemd
    re-runs about 17 generators. That's down from ~25–45 s before `rpi-swap-generator` was masked
    (see [Tuning](#tuning)).
  - **Load pushes it past the limit:** with the camera stream also using the CPU, a reload can
    pass 60 s, and the watchdog hard-resets the Pi. Note that `systemctl enable`/`disable`,
    `raspi-config` and many package installers reload too.
  - **Every unexplained reboot so far was this.** Logs persist, so after an unexpected reboot
    check `sudo journalctl -b -1 -e`. If the log ends at `Reloading...`, it was the watchdog.
  - **Rule:** stop the stream first (`sudo systemctl stop pi-camera-stream`) before running `apt`
    upgrades, enabling or disabling services, or using `raspi-config`. Start it again afterwards,
    or reboot.
  - **Possible permanent fix (not applied):** raise the limit, e.g. a
    `/etc/systemd/system.conf.d/50-watchdog.conf` with `[Manager]` and `RuntimeWatchdogSec=3min`.
- **Slow start-up.** Allow ~3 minutes after power-on for the stream to appear.
- **WiFi roaming.** The adapter regularly switches between mesh access points. This is harmless,
  but it can drop SSH sessions. Run long jobs on the Pi with `systemd-run` or `nohup`.
- **CPU-bound.** The stream process uses ~40–50% of the single core with no viewers. A Pi Zero 2 W
  or any Pi 4/5 would manage 1080p30 from this camera. A Pi 5 needs a 15-pin to 22-pin
  "standard to mini" camera cable.

## ESP32-S3 camera (`ctek-esp32`)

A Freenove ESP32-S3-WROOM board running `esp32-camera-stream/`. It started as a second camera
for comparison with the Pi (the same stream URLs, size and frame rate). It now watches the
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
| http://ctek-esp32:8000/update?key=… | POST a firmware `.bin` to install it over WiFi (`tools/esp32-ota.ps1`) |
| http://ctek-esp32:8000/log | Every change ever recorded, from the microSD card (one JSON object per line) |
| http://ctek-esp32:8000/statuslog | A status line every 10 minutes from the card (reading, WiFi signal, memory) |
| http://ctek-esp32:8000/snaps | The pictures saved on the card, one per change, as JSON; each at `/snaps/<name>` |
| http://ctek-esp32:8000/live | Web page with the live stream |
| http://ctek-esp32:8000/stream.mjpg | Raw MJPEG stream (VLC, Home Assistant, etc.) |
| http://ctek-esp32:8000/snapshot.jpg | A fresh single frame as a JPEG |

The charger page and the JSON endpoints came with the firmware written on 2026-12-11, installed
on 2026-12-12 (by USB, then twice over WiFi).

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
  −40 dBm.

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
- **Updates over WiFi** (`/update`): the firmware receives the whole image into PSRAM, then
  writes it to flash. For 1.3 MB on 2026-12-12 that was 14 s receiving and 3 s writing.
  - **Why not write as it arrives:** each flash erase locks out PSRAM, where the core keeps WiFi
    and network buffers (`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`).
  - **What happened when it did:** every transfer stalled. Only 37 KB or 129 KB of 1.3 MB
    arrived before 30 s with no data, though 1400-byte pings got through with no loss.
- **microSD card:** each change of reading is appended to `/ctek/changes.jsonl`, with a JPEG of
  that moment in `/ctek/snaps/`. Every 10 minutes a status line goes to `/ctek/status.jsonl`.
  So nothing is lost while WiFi is down, and the record outlives restarts (the in-memory
  `/history` keeps only the last 100). Pictures are ~6–40 KB, and the card holds tens of
  thousands. Without a readable card the firmware carries on without it.
  - **Which changes get a picture:** a change of step, power, error light or program gets one at
    once. Any other change, such as a light flickering between lit and blinking, gets at most one
    a minute. Every change is still logged. On 2026-12-12 a flickering step 7 saved 557 pictures
    in 44 minutes before this limit.
  - **Picture names:** date and time, or `up<seconds since start>` until the clock is set.
  - **When the name is taken:** `-2`, `-3` and so on are added. That happens with two changes in
    one second, or with the `up` names after a reset that clears the clock.
  - **Clock after a reset:** a reset by the EN pin or USB clears it; a software restart, such as
    after an update, keeps it.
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
| `GC0308_GREEN_GAIN` | 0x90 | GC0308 green pre-gain (0x80 = ×1); 0x90 removes this module's magenta tint (see [Results](#results)) |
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

## The charger box (ESP32 + CTEK MXS 5.0)

Since 2026-12-11 the ESP32 watches the charger's LEDs, which can't otherwise be seen.

- **What's in the box:** a waterproof box outdoors holds the CTEK MXS 5.0, the ESP32 and a 4-way
  power strip that powers both. The charger's leads go to the car.
- **Power:** the ESP32 runs from a Raspberry Pi 27 W USB-C adapter. That's suitable: 5.1 V at up
  to 5 A against the ESP32 and camera's well under 1 A, well regulated, isolated and mains
  filtered. Check its rated operating temperature against winter lows outdoors.
- **Address:** the ESP32 still gets 192.168.1.229 from the router (`ctek-esp32`).
- **The picture:** in the dark box, auto exposure shows each lit LED as a saturated white dot with
  a coloured halo. The panel sits low and left of centre.

### The MXS 5.0's lights

| Lights | Meaning |
|---|---|
| Step 1–8, one row (1–6 orange, 7–8 green) | 1 Desulphation, 2 Soft start, 3 Bulk, 4 Absorption, 5 Analyse, 6 Recond, 7 Float, 8 Pulse. So far each has stayed lit once reached, so the step is the highest lit light |
| Motorcycle, car, AGM, RECOND, a row below | The charging program. Seen so far: car and AGM lit together, the AGM program |
| Green, left of the mode row | Power |
| Red, left of the step row | Error |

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
  - **Measured on lit lights:** power, steps 1–4, car and AGM. Steps 5–7 were measured on
    eight Float snapshots on 12 Dec and moved 1–2 pixels from their first estimates.
  - **Measured from faint glow:** motorcycle and RECOND.
  - **Still estimated:** step 8 is extrapolated along the row, and error from the panel's layout.
    Check them with `-Annotate` when they first light, and edit the JSON file if they're off.
  - **After the camera moves** in the box: run `-Discover -SaveLayout` on a snapshot taken while
    the charger is charging (see below).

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

**Firmware status:** the firmware's version is a straight port of the PC version. It compiles,
but hasn't yet been run on the ESP32 (see the install steps below). Nor have brightness tuning,
the microSD logging or updates over WiFi, which need the camera and card.

**What it needs:** the charger charging, so that power, the car and AGM lights, and at least
one step are lit. With only the power light lit (before charging), it refuses: one light can't
place the panel.

**Best run in Float (step 7 lit):** brightness tuning runs only then. Earlier in the charge,
discovery still works, but stays on auto exposure with its threshold of 240 or less.

### Reading the lights on the ESP32

The firmware written on 2026-12-11 reads the LEDs on the ESP32 from every raw frame, about 10
times a second. Each LED is judged over the last 4 seconds (40 samples):
- **On** if lit in at least 90% of samples.
- **Off** if lit in at most 10%.
- **Blinking** if in between and it changed at least twice.

So a change takes up to ~4 s to show, and a single bad frame never does. The step is the
highest step light that isn't off.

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
    - **Live:** `/charges.json` also agreed with the page's code on the live log.
- **PC tools:**
  - **`tools/ctek-events.ps1 -Log logs/ctek-events.log`:** follows `/events` and logs each
    change, catching up from `/history` after a dropout.
    - **Silent connections:** 45 s with nothing, not even the 15 s keep-alive, counts as a
      dropout, since a WiFi drop can leave the connection open but dead. Tested on 12 Dec
      against a fake feed that went silent: it gave up after exactly 45 s.
    - **Not yet tested:** catching up from `/history` after a real dropout.
  - **`tools/esp32-ota.ps1`:** builds the firmware and installs it over WiFi.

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
5. For the PC-side reader too: `pwsh tools/ctek-leds.ps1 -Discover -SaveLayout -Annotate leds.png`.
   This saves discovery's own threshold, at most 240 unless the glow is high.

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

### The CYD display (`cyd-display/`)

A CYD (ESP32-2432S028: an original ESP32 with no PSRAM, a 2.8" 320×240 colour screen and
touch) shows the charger indoors. It draws CTEK's picture of the MXS 5.0, with each LED lit,
off or blinking as `/status` reports it.

- **The board:** the second of RailInfo's two landscape CYDs.
  - **Identity:** MAC 28:05:a5:2e:f3:30, MicroPython 1.27.0, ILI9342 panel. Its CH340 was on
    COM4 on 12 Dec, but COM ports shuffle, so check the MAC.
  - **Shared with RailInfo:** the display driver, `boards.py` and the font are RailInfo's
    (`D:\Projects\RailInfo\clients\cyd`), unchanged, so both clients can live on the board.
- **The screen:**
  - **Two views:** zoomed on the lights (picture 320×159), and the whole charger (320×119, the
    white background turned black). BOOT or a tap switches between them.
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
      - **"by":** the stage was already under way when the ESP32's history begins, so it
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
- **How it works:**
  - **Polling:** `/status` every 5 s, with a 4 s timeout so a lossy link can't hang it.
  - **Stage times:** they come from `/history`, the ESP32's last 100 changes since it last
    started.
    - **When:** fetched at start and at each new stage, a line at a time, since all 100 would
      be ~33 KB. A failed fetch is retried after 60 s.
    - **In between:** a new stage's time is the `since` of the `/status` that first showed it.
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
  - **Colours:** they look right on the panel with `--green` at 0.9.
- **Watching it over USB:** connecting with `mpremote` stops the running client, so reset the
  board afterwards. Reading the serial port with DTR and RTS low watches it without stopping
  it.

## Comparing the two cameras

- **`compare.html`:** open it in a browser on the local network to see both live streams side by
  side. If a name doesn't resolve, pass addresses: `compare.html?pi=192.168.1.116&esp=192.168.1.229`.
- **`tools/measure-stream.py`:** reads both streams at the same time (default 30 s), so they get
  the same network conditions. It reports connect time, time to first frame, snapshot time,
  resolution, frame rate, frame interval and its variation, longest gap, frame sizes and
  bandwidth. `--save DIR` keeps one frame from each camera.

```powershell
python tools/measure-stream.py -t 60 --save shots
```

### How latency is measured

Latency here is the time from the scene changing to the whole frame having arrived on the PC.
A browser then adds its own decode and display time.

1. Run `tools/latency-clock.py` on the Pi (see its header) and open `http://ctek-pi:8080/` on a
   phone held in front of both cameras. The page shows the time six times, and keeps in step with
   the Pi's clock rather than the phone's.
2. `python tools/record-latency.py shots/latency` reads both streams for 10 s and saves every
   frame. Its file name is the clock time it finished arriving, using the same clock: the script
   measures this PC's offset from it first. This PC's own clock was ~0.5 s off internet time,
   so the shared clock matters.
3. Read the clock in a sample of frames by eye; latency is the file name minus the time in the
   picture. The last digit or two blur because the page redraws faster than the camera's
   exposure, so a reading is good to ~20 ms.

The absolute figures carry up to ~±30 ms from the two clock syncs, plus the phone screen's own
display delay (~10–30 ms, which makes both cameras look slower). The difference between the two
cameras doesn't depend on either.

### Results

Measured on 2026-12-10 with the two cameras side by side, pointed at the same corner of a room
lit by a lamp and fading daylight. The stream figures come from two 60 s `measure-stream.py`
runs that read both cameras at the same time; where there are two numbers, they are run 1 / run 2.
During both runs a Chrome tab on the PC was also watching the ESP32, so it was serving two
viewers while the Pi served one.

| | Raspberry Pi 1 B+ (`ctek-pi`) | ESP32-S3 (`ctek-esp32`) |
|---|---|---|
| Camera sensor | OV5647, 5 MP, read out at 1296×972 and scaled down | GC0308, 0.3 MP, 640×480 is its full resolution |
| JPEG encoding | Pi's hardware encoder | Software on the ESP32: ~83 ms per frame alone, ~90 ms with two viewers |
| Stream | 640×480 | 640×480 |
| Frames made | ~9–10 fps | 10 fps alone (11.4 fps maximum); 9.2–9.8 fps with two viewers |
| Frame size (same scene) | 18.5 / 18.8 KB | 14.9 / 17.4 KB (quality 50; ~22 KB in a brighter scene) |
| One viewer receives | **9.9 / 10.0 fps**, ~185 KB/s | **7.3 / 8.6 fps**, ~127 KB/s (7.8 fps earlier with no other viewer) |
| Frame interval spread (std dev) | 37 / 38 ms | 134 / 50 ms |
| Longest gap between frames | 651 / 363 ms | 2165 / 330 ms (the 2.2 s stall didn't recur) |
| Two viewers, each | not measured | 6.9 fps, ~150 KB/s |
| Snapshot request (median) | ~100 ms | 127–207 ms |
| **Latency** (scene → frame received on the PC; 10 s run, ~20 frames read) | **~190 ms** (177–200 ms); ~570 ms at worst during a 1 s delivery stall, back to normal within a second | **~365 ms** (275–440 ms, varies frame to frame) |
| Stream available after power-on | **~3 min** | **~4–5 s** (WiFi joins in ~4 s) |
| Free memory | 281 MB | 202 KB internal RAM, 6.6 MB PSRAM |
| WiFi | USB adapter (rt2800usb) | Built in, 2.4 GHz, ~−40 dBm here |

Picture, same scene:

| | Raspberry Pi | ESP32 |
|---|---|---|
| Field of view | ~54°×41° (Camera v1.3 lens) | About the same angle per pixel: matching objects are about the same size. Portrait while the board lies on its side (the picture is rotated 90°) |
| Colour, room scene | Cool: black objects look blue, the lamp-lit wall green-yellow | With the green fix: lamp light warm yellow, black objects neutral, the wall olive. Before it: a strong orange-pink cast |
| Colour, white card (see below) | Shadowed patch blue (b* −7 to −10); lamp-lit band **green** (a* −5 to −8) | **Near neutral under both lights** with the green fix (a* −0.8 to −0.2); before the fix, magenta (a* +15.6) |
| Detail | Clean, little noise, smooth gradients; close objects are out of focus (fixed-focus lens) | Sharper on close objects (small print readable where the Pi's is blurred); more noise and visible JPEG blocks at quality 50 |

**Why the ESP32 is ~175 ms slower:** each frame is encoded in software (~90 ms). Sending it then
takes ~120 ms, since ~15 KB goes out at ~130 KB/s (see
[Why a viewer gets ~8 fps](#why-a-viewer-gets-8-fps-not-10)). On top of that, a frame can wait
up to one more frame time for the previous send to finish, which is why its latency varies by
~170 ms. The Pi encodes in hardware and sends faster. In the latency run, the ESP32's left and
right copies of the clock read one screen refresh (~17 ms) apart: with the board on its side, its
sensor reads the picture out from one side to the other.

**White card:** a sheet of white paper ~20 cm from both cameras, in the evening with the room
lamp on. Most of the sheet was in a sharp-edged shadow, lit by cooler light than the lamp, with
a lamp-lit band along two edges. Both cameras were measured on the same shadowed patch, just
above a phone lying on it, in 5–7 snapshots each. Both white balances were automatic. Nothing
was clipped, and readings varied by less than 1 between snapshots.

| | Raspberry Pi | ESP32 before the fix | ESP32 with the green fix |
|---|---|---|---|
| Mean RGB | 179, 189, 204 | 230, 200, 228 | 227, 230, 232 |
| CIELAB L*, a*, b* | 76.2, −0.2, −9.1 | 83.7, +15.6, −10.3 | 91.1, −0.8, −1.4 |
| R/G, B/G | 0.95, 1.08 | 1.15, 1.14 | 0.99, 1.01 |
| Colour error (√(a*² + b*²)) | 9.1 | 18.7 | **1.6** |

A perfect render of white paper has a* and b* near 0. A difference of about 2 is just visible,
and over 10 is obvious.

- **The ESP32 was strongly magenta** (a* +15.6): its green came out ~13% below red and blue.
  The tint was in the sensor's own output, not added by the ESP32's JPEG encoding: the raw
  frame's colour for the same patch (`y 410 9 100 120` over USB) was Cb +5, Cr +15, matching
  the JPEG. Auto white balance doesn't correct it, and it resets its own green gain (0x5B) to
  0x40 if that's changed.
- **The fix:** raise the sensor's green pre-gains, registers 0x53 and 0x56 (the two green pixels
  of each 2×2 block; 0x80 = ×1). Auto white balance leaves them alone. Measured on the card with
  auto white balance running:

  | Green pre-gain | 0x80 (×1) | 0x88 | 0x8C | **0x90 (×1.125)** | 0x94 |
  |---|---|---|---|---|---|
  | a*, b* | +14.6, −5.9 | +7.2, −0.1 | +3.6, +1.0 | **+0.1, +3.1** | −3.9, +4.5 |

  The firmware now sets 0x90 at start-up (`GC0308_GREEN_GAIN`). After a restart, auto white
  balance settled near neutral (a* −0.8, b* −1.4). Checked under evening lamp light only.
- **The Pi's blue on that patch is mostly the light, not a fault.** The Pi balances for the
  lamp, the main light in its view, and renders the lamp-lit band of the same sheet close to
  neutral on the blue–yellow axis (b* +1 to +3). A patch lit by cooler light then comes out blue
  under that same white balance. The ESP32 corrects the lamp less: it shows the shadowed patch
  neutral and the lamp-lit band warm (raw Cb −12, Cr +5 with exposure halved to avoid clipping).
  Under mixed light, both are defensible.
- **The Pi is green under the lamp.** In a second run, the card was moved further into the
  lamp's light. A soft shadow still covered most of it, with a directly lit band along the top
  that both cameras could see. On that band both agree on warmth (b* +2.4 Pi, +2.6 ESP32), but
  the Pi reads a* −8.2 against the ESP32's −0.5. On the rest of the card the Pi reads a* −2.4 to
  +0.8, b* −6.5 to −7.6, and the ESP32 a* −0.5 to −0.2, b* −2.9 to +2.6. The ESP32 is near neutral
  under both lights, though its green fix was set under only one, so it's a fair reference.
  The Pi renders the lamp's light ~8% too green relative to the other light, which no single
  white balance can correct. That points to the Pi's colour matrix not suiting this lamp's
  (probably LED) spectrum.
- **Tuning tried on the Pi**, each with auto white balance:
  - **`sensitivity_r` / `sensitivity_b`** only relabel the colour temperature; the gains, and so
    the picture, stay the same.
  - **`bias_ct`** 4400 K at `bias_proportion` 0.1 / 0.3 / 1.0 moved the estimate only from
    3,740 K to 3,860 K (shadowed patch b* −10.9 → −8.1).
  - **Widening `transverse_pos` / `transverse_neg`** from 0.032 / 0.043 to 0.08 and 0.15, which
    lets the search go further off the ideal-light curve, left the lamp band green (a* −9.5,
    −10.4).
  - **The Incandescent, Tungsten and Indoor modes** were bluer still, at colour errors of 20, 18
    and 12.5.
  - **Manual gains** can make one light neutral but not both: about red ×1.08 and blue ×0.88 for
    the shadowed patch (turning lamp-lit white yellow), or about red ×1.14 and blue ×1.03 for the
    lamp band (turning the rest magenta).

  So the Pi stays on its standard tuning. A proper fix would recalibrate its colour matrix with
  a colour chart (for example a ColorChecker) and Raspberry Pi's camera tuning tool. libcamera
  reads a modified tuning only once per process, so test each setting in a fresh one.

**Still to do:** power draw (needs a USB power meter), and the ESP32's green fix in daylight.
For the LED reader, the ESP32's white balance would be locked as well as its exposure (0x22
bit 1).

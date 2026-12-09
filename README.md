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

## Files in this folder

| File | Installed on the Pi as | Purpose |
|---|---|---|
| `pi-camera-stream.py` | `/usr/local/bin/pi-camera-stream.py` | Picamera2 capture + hardware MJPEG encoder + small HTTP server |
| `pi-camera-stream.service` | `/etc/systemd/system/pi-camera-stream.service` | systemd unit: starts the stream on boot, restarts it if it crashes |
| `tools/nm-netplan-to-keyfile.sh` | `/root/nm-netplan-to-keyfile.sh` (one-off, already run) | Moves the WiFi connection from netplan to a native NetworkManager keyfile, rolling back automatically if WiFi doesn't reconnect (see [Tuning](#tuning)) |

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

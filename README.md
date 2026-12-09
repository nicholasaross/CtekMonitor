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

## Hardware

- **Board:** Raspberry Pi 1 Model B+ Rev 1.2 (BCM2835, single-core ARMv6 at 700 MHz, 512 MB RAM)
- **Camera:** Raspberry Pi Camera v1.3 (OmniVision OV5647 sensor)
  - **Cable at the Pi end** (the CAMERA connector, between HDMI and the audio jack): the silver contacts face the HDMI port.
  - **Cable at the camera end:** the silver contacts face the camera's circuit board. It was originally fitted the wrong way round here, so the camera wasn't detected.
- **Network:** D-Link USB WiFi adapter (Ralink rt2800usb driver, MAC `00:26:5A:7F:AA:5B`). The B+ has no built-in WiFi. The Pi gets its address by DHCP (last seen at `192.168.1.116`), and the hostname resolves as `ctek-pi` / `ctek-pi.lan`.

## Operating system

Raspberry Pi OS 13 "Trixie", 32-bit (Raspbian), kernel 6.18 `rpi-v6`. The Pi boots to a
**text console without the desktop** to save CPU and memory (see [Tuning](#tuning)).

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
ssh -i ~\.ssh\ctek-pi_claude claude@ctek-pi "sudo install -m 755 /tmp/pi-camera-stream.py /usr/local/bin/ && sudo install -m 644 /tmp/pi-camera-stream.service /etc/systemd/system/ && sudo systemctl daemon-reload && sudo systemctl reboot"
```

Reboot rather than `systemctl restart`; see [Known issues](#known-issues).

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

Before these changes: boot took ~6½ minutes, and ~186 MB of memory was free with the desktop
running. Removing the desktop alone raised that to ~268 MB and roughly doubled the idle CPU.

The 40 pending package updates on 2026-12-09 were security and bug fixes (OpenSSL, glibc, D-Bus,
wpa_supplicant, ffmpeg and WiFi firmware for other chips). None were kernel, boot firmware or
camera updates.

## Known issues

- **Stopping the camera can freeze the Pi.** Restarting `pi-camera-stream` while it was streaming
  hung the Pi until the hardware watchdog (1 minute) rebooted it. Prefer a full reboot. Logs now
  persist, so after an unexpected reboot the previous boot's log can be read:
  `sudo journalctl -b -1 -e`.
- **Slow start-up.** Allow up to ~10 minutes after power-on: about 6 minutes to boot before
  tuning, then a few minutes for Picamera2 to start the camera.
- **WiFi roaming.** The adapter regularly switches between mesh access points. This is harmless,
  but it can drop SSH sessions. Run long jobs on the Pi with `systemd-run` or `nohup`.
- **CPU-bound.** The stream process uses ~40–50% of the single core with no viewers. A Pi Zero 2 W
  or any Pi 4/5 would manage 1080p30 from this camera. A Pi 5 needs a 15-pin to 22-pin
  "standard to mini" camera cable.

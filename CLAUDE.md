# CtekPiCamera: notes for Claude

Cameras watching a **CTEK MXS 5.0** battery charger. It sits in a waterproof box outdoors,
charging the car, with an ESP32-S3 camera reading its LEDs. `README.md` is the full reference
(hardware, setup, measurements, tools); read the relevant section before changing anything. This
file is the current state, the next steps, and how we work.

## Devices

- **ESP32-S3 `ctek-esp32`:** the important one now.
  - **Address:** 192.168.1.229, MAC 28:84:85:25:42:98.
  - **Board:** Freenove ESP32-S3-WROOM N16R8 with a GC0308 camera and a 1 GB microSD card.
  - **Where it is:** in the charger box, powered by a Raspberry Pi 27 W USB-C adapter from the
    box's 4-way power strip. It's on COM3 only when brought indoors.
  - **Firmware:** `esp32-camera-stream/`.
- **Raspberry Pi 1 B+ `ctek-pi`:** the first camera, now only for comparison.
  - **Address:** 192.168.1.116.
  - **SSH:** `ssh -i ~/.ssh/ctek-pi_claude claude@ctek-pi` (key only, passwordless sudo).
  - **Boot:** ~3 min to the stream.

## State on the morning of 2026-12-12

- **Git:**
  - **Pushed:** main = origin/main = `a846522`: the step 7 fix in the firmware and
    `tools/ctek-leds.ps1`, the new layout, and docs.
  - **Not yet committed:** the overnight WiFi results in the README and this file.
- **ESP32 firmware:** still runs the **older firmware**: stream, snapshot, `/` page, green-gain fix,
  USB serial test commands. The **new firmware** (`581f0cc` plus the 12 Dec step 7 fix) has
  **never run on the device**:
  - **What it adds:** on-device LED reader, `/status`, `/events`, `/history`, `/calibrate`
    discovery with brightness tuning, microSD logging, OTA `/update`.
  - **Installing it:** the first install must be **by USB**; after that `tools/esp32-ota.ps1`
    installs over WiFi.
- **Charger:** charging the car, program car + AGM.
  - **11 Dec:** step 3 (Bulk) at ~20:45, then step 4 (Absorption) from ~20:50.
  - **12 Dec:** step 5 (Analyse) at ~00:45 for ~3 min, then step 7 (Float) from 00:48. Still
    Float at 07:55.
  - **Step 7 is a yellow-green LED** that reads only 247–251 on camera; the orange LEDs saturate
    at 250–255. See README "The MXS 5.0's lights".
- **WiFi in the box:** bad while charging hard. The router hears the ESP32 at −64 dBm, so it's
  the charger's noise at the ESP32. Full results are in README "WiFi in the box".
  - **Loss follows the charging current, not the step:**
    - 64% during Bulk and early Absorption (20:47–21:12).
    - 45% from 21:13 to 22:25.
    - Down to under 1% by 22:45, as Absorption tapered, two hours before Float.
    - 0.4% for the rest of Absorption and 0.8% over 8 h of Float.
  - **Two blips in Float:** a ~90 s outage at 03:00:35, and ~200 ms median replies at
    08:09–08:29. The causes are unknown.
  - **Fixes planned:** the user will fit clip-on ferrites: a 13 mm one on the ESP32's USB-C cable
    (17 AWG, ~4.5–5 mm) with 3 turns near the board, others on the charger's leads. README
    "WiFi in the box" lists the full set of fixes.
- **Pi:** shut down (`shutdown -h`) on 2026-12-11; it needs a power cycle to start.
- **Background jobs** started 2026-12-11; they stop if that session ends:
  - **LED watcher:** `pwsh tools/ctek-leds.ps1 -Watch -Every 60 -Log logs/ctek-leds.log` (one
    JSON reading per ~62 s).
    - **Restarted:** ~08:05 on 12 Dec with the new layout. Readings before that used threshold
      235 and the old step 5–7 positions.
    - **Up to 07:55:** 599 readings, none failed.
  - **Connection log:** `logs/overnight/esp32-overnight.sh`, finished at 08:49 on 12 Dec.
    `logs/overnight/summary.log` has 10-minute loss and latency, `pings.log` every ping, and
    `snaps/` a snapshot every 10 min. An earlier short log is in `logs/esp32-ping-2026-12-11-2047.log`.
    The script takes the hours and the folder as arguments, for the ferrite test.
  - **Storage:** `logs/` is ignored by git.

## Next steps

1. **Judge the ferrites** once they're fitted:
   - **When:** log the connection over the first ~2 hours of the next charge, Bulk and early
     Absorption. Float can't show a difference.
   - **How:** `bash logs/overnight/esp32-overnight.sh <hours> <folder>`. The script isn't in git,
     since `logs/` is ignored.
   - **Compare with:** 64% loss (20:47–21:12) and 45% (21:13–22:25) on 11 Dec, without
     ferrites.
   - **Caveat:** a flatter or fuller battery changes the current, so note the battery's state.
2. **Check the remaining LED positions when they light:**
   - **Done on 12 Dec:** steps 5–7 were measured on eight Float snapshots and moved 1–2 px in
     the layout.
   - **Still estimated:** step 8 (Pulse) and the error light.
   - **How:** `pwsh tools/ctek-leds.ps1 -Image <snap> -Discover -Annotate check.png`.
3. **Watch the PC reader's threshold:** `minPeak` is now 238.
   - **Why 238:** it's midway between the brightest unlit glow overnight (the motorcycle light,
     228, creeping up through the night) and the dimmest lit LED (step 7, 247).
   - **Don't raise it to 245:** that would miss step 7.
   - **If either margin closes:** the exposure needs changing, not the threshold.
4. **Install the new firmware** when the user brings the ESP32 indoors:
   1. **Flash by USB:** see README "Building and flashing", or compile with `--build-path` and
      `upload -p COM3`.
   2. **Check the serial log:** `microSD: ... MB card`, `LED layout: built-in default`, `Ready on
      http://ctek-esp32:8000/`.
   3. **Bench tests**, while the charger isn't visible: `/status`, `/snapshot.jpg`, `/log`,
      `/snaps`, `/statuslog`, the `/` page, and an OTA round trip (`pwsh tools/esp32-ota.ps1`).
      Discovery can't be tested on the bench: it needs lit charger LEDs.
   4. **Reinstall in the box:** the user fits the ferrites. Then, **with the charger charging,
      ideally in Float (step 7 lit)**, run
      `Invoke-WebRequest -Method Post http://ctek-esp32:8000/calibrate`, or press the page's
      **Find the LEDs** button. Unplugging the ESP32 doesn't touch the charger's power, so it
      should still be in Float.
   5. **Check the result:**
      - The circles land on the lit LEDs.
      - Step 7 shows `"lit":true` in the reply. Whether it has a spot shows in `"spot"`.
      - `brightness_tuning` says what tuning did, and `brightness_trials` and the chosen
        exposure make sense.
      - `/status` then shows step 7.
   6. **Switch the PC over:**
      - Run `pwsh tools/ctek-leds.ps1 -Discover -SaveLayout` for the PC reader. It saves
        discovery's own threshold, at most 240 unless the glow is high.
      - Then log with `pwsh tools/ctek-events.ps1 -Log logs/ctek-events.log` instead of polling
        snapshots.
5. **Things to watch in the new firmware**, since it's untested on hardware:
   - **`/events` over the lossy link:** keep-alives and reconnects.
   - **Discovery:** its runtime on the ESP32 (it yields every outer loop for the watchdog).
   - **The microSD card:** writes, and the mount on the Freenove pins CLK 39, CMD 38, D0 40 in
     1-bit mode.
   - **OTA:** it deinitialises the camera, then restarts.
   - **Step 7's dim light** (fixed 12 Dec; tested offline only):
     - **The problem:** step 7 reads 247–251, just above discovery's spot level of 245.
     - **The fix:**
       - `discover()` counts a step with no spot as lit if it reads ≥ `kDimStepLevel` (220)
         after a lit step.
       - The threshold under auto exposure is capped at `kMaxAutoThreshold` (240).
       - `tuneExposure()` runs only when step 7 is lit.
       - The PC tool mirrors this.
     - **On the device, check:**
       - Raw frames may read step 7 differently from the JPEG snapshots.
       - Which exposure tuning picks in Float.
       - That step 8 (Pulse, also green) reads lit when it comes.
6. **Open items:**
   - **Power draw:** needs a USB power meter.
   - **ESP32 green-gain fix:** check it in daylight.
   - **Pi colour:** the Pi renders this LED lamp ~8% too green; a fix needs a colour chart and
     re-tuning, and isn't planned.
   - **Long-term power supply:** a Mean Well HDR-15-5 (DIN rail, −30 to +70 °C) was suggested,
     plus silica gel or a vent against condensation.

## How we work

- **Commits:** only when the user asks. They usually say "Commit the working tree changes with
  a sensible message".
  1. Since main is the default branch, create a branch and commit there.
  2. Before committing, check the diff for secrets.
  3. End the message with the trailer
     `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
  4. Then ask whether to update main. On "Yes, update and push", fast-forward main and push.
- **Secrets:** `esp32-camera-stream/secrets.h` (ignored by git) holds `WIFI_SSID`,
  `WIFI_PASSWORD` and `OTA_KEY`. **Never print, log or commit them.** `tools/esp32-ota.ps1` reads
  the key itself and doesn't print it.
- **The user:** often follows remotely. Keep replies concise, in plain British English, with
  measurements as evidence. Say plainly what is untested or estimated, and correct earlier
  claims when the evidence changes.

## Toolchain and gotchas

- **arduino-cli:** `C:\Users\nicho\arduino-cli\arduino-cli.exe`, ESP32 core 4.0.0, FQBN
  `esp32:esp32:esp32s3:FlashSize=8M,PSRAM=opi,PartitionScheme=default_8MB`.
- **In `.ino` files, static functions get no automatic prototypes:** define them before use, and
  declare types used in function signatures before the first function. The LED logic lives in
  `ctek_leds.cpp`/`.h`.
- **Python on this PC has no Pillow, NumPy or OpenCV.** Downloads from PyPI need the user's
  approval. Image work uses PowerShell 7 with System.Drawing, and C# via `Add-Type` (see
  `tools/ctek-leds.ps1` for the assembly references).
- **PowerShell variable names ignore case:** `$Y` is `$y`.
- **Serial:** pyserial is in the uv `mpremote` tool's Python
  (`C:\Users\nicho\AppData\Roaming\uv\tools\mpremote\Scripts\python.exe`; set
  `PYTHONIOENCODING=utf-8`). Open COM3 with DTR and RTS low, or the ESP32 resets.
- **Windows `ping`:** reports success on "Destination host unreachable"; check for `TTL=`.
- **Pi:**
  - **Before camera tests, `apt` or `daemon-reload`:** stop `pi-camera-stream` first, or the
    watchdog can reset the Pi (README "Known issues").
  - **libcamera tuning changes:** a modified tuning is read once per process, so test each
    setting in a fresh one.
- **`pkill -f <pattern>` over SSH:** can kill its own shell, so check afterwards.
- **GC0308 registers (page 0):**
  - **Auto exposure:** 0xD2 bit 7 (0x90 on, 0x10 off).
  - **Exposure:** 0x03/0x04.
  - **Gain:** 0x50.
  - **Green pre-gain:** 0x53/0x56, set to 0x90.

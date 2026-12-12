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

## State on 2026-12-12 at ~16:30

- **Git:**
  - **Pushed:** main = origin/main = `3866ccf`: the three firmware fixes below,
    `tools/esp32-serial.py`, and docs.
  - **Not yet committed:** this file's notes on the box and the status log.
- **ESP32 firmware:** the **new firmware** runs on the device. It was flashed by USB at ~16:00
  on 12 Dec, then installed three times over WiFi, the last time with fix 3.
  - **What it adds:** on-device LED reader, `/status`, `/events`, `/history`, `/calibrate`
    discovery with brightness tuning, microSD logging, OTA `/update`.
  - **Fix 1, OTA:** the first two WiFi installs stalled after 37 KB and 129 KB of 1.3 MB.
    `handleUpdate` now receives the whole image into PSRAM before writing flash: 14 s to
    receive, 3 s to write. Details are in README "How the firmware works".
  - **Fix 2, discovery's reply:** a failed discovery printed uninitialised positions (`-nan`),
    which broke the page's JSON parse. `Layout`'s `x`/`y` now start at zero.
  - **Bench tests passed:** `/status`, `/layout`, `/history`, `/events`, `/`, `/live`,
    `/snapshot.jpg`, GET `/calibrate` (82 ms for a failed run), OTA twice, and no resets.
  - **Fix 3, picture names:** a second change in the same second overwrote the first picture,
    and the `up…` names, used until the clock is set, were reused after each reset. Names now
    get `-2`, `-3` when taken. Tested: `up00000001-2.jpg` after a reset.
  - **microSD card:** at first none was found (`send_op_cond ... 0x107`). The user took it out,
    reformatted it FAT on the PC and put it back. Now it mounts (`960 MB card`), and `/log`,
    `/snaps` and `/snaps/<name>` work. So does `/statuslog`: its first line arrived at 600 s of
    uptime (16:50:03).
  - **Where it is:** back in the box since ~17:00 on 12 Dec, on WiFi (10 of 10 pings, 11 ms).
  - **Not calibrated yet:** it still uses the built-in default layout.
    - **The camera moved:** the default positions now miss every LED by ~15–25 px, so `/status`
      reads nothing lit.
    - **Lit at 17:00:** only power (green, ~229,349) and two mode LEDs (~327,338 and
      ~337,338). The background was 12 under auto exposure.
    - **Why so few:** the charger was on the bench, not connected to the car.
- **Fitted on 12 Dec** (the user): the ferrites, and the ESP32 moved as far from the charger as
  the box allows.
- **Charger:** on the bench, not connected to the car, at 17:00 on 12 Dec. Before that it was
  charging the car, program car + AGM.
  - **11 Dec:** step 3 (Bulk) at ~20:45, then step 4 (Absorption) from ~20:50.
  - **12 Dec:** step 5 (Analyse) at ~00:45 for ~3 min, then step 7 (Float) from 00:48. Still
    Float at 10:11, the last reading before the ESP32 came indoors.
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
  - **Ferrites:** a 13 mm one on the ESP32's USB-C cable (17 AWG, ~4.5–5 mm) with 3 turns near
    the board, others on the charger's leads. Fitted on 12 Dec, not yet judged. README "WiFi in
    the box" lists the full set of fixes.
- **Pi:** shut down (`shutdown -h`) on 2026-12-11; it needs a power cycle to start.
- **Background jobs** started 2026-12-11, now all ended:
  - **LED watcher:** `pwsh tools/ctek-leds.ps1 -Watch -Every 60 -Log logs/ctek-leds.log` (one
    JSON reading per ~62 s).
    - **Restarted:** ~08:05 on 12 Dec with the new layout. Readings before that used threshold
      235 and the old step 5–7 positions.
    - **Up to 07:55:** 599 readings, none failed.
    - **Stopped at 16:44 on 12 Dec.**
      - **Last charger reading:** 10:11:17, still Float, car + AGM.
      - **After that:** 118 failed readings while the ESP32 was unplugged, then readings of the
        bench from 15:57. Ignore those.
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
4. **Finish installing the new firmware:**
   1. **Done on 12 Dec:** flashed by USB, start-up log checked, bench tests and two OTA
      installs passed (see State).
   2. **Card done on 12 Dec:** the microSD card mounts after reseating (see State).
   3. **Calibrate once the charger is back on the car:** the ESP32 is in the box with the
      ferrites fitted.
      - **When:** with the charger charging, ideally in Float (step 7 lit). Until then only power
        and the mode LEDs are lit, which isn't enough.
      - **How:** run `Invoke-WebRequest -Method Post http://ctek-esp32:8000/calibrate`, or press
        the page's **Find the LEDs** button.
      - **At the same time:** start the ferrite connection log (step 1), since the first ~2 hours
        of the charge are the ones that count.
   4. **Check the result:**
      - The circles land on the lit LEDs.
      - Step 7 shows `"lit":true` in the reply. Whether it has a spot shows in `"spot"`.
      - `brightness_tuning` says what tuning did, and `brightness_trials` and the chosen
        exposure make sense.
      - `/status` then shows step 7.
   5. **Switch the PC over:**
      - Run `pwsh tools/ctek-leds.ps1 -Discover -SaveLayout` for the PC reader. It saves
        discovery's own threshold, at most 240 unless the glow is high.
      - Then log with `pwsh tools/ctek-events.ps1 -Log logs/ctek-events.log` instead of polling
        snapshots.
5. **Things to watch in the new firmware**, tested only on the bench so far:
   - **`/events` over the lossy link:** keep-alives and reconnects. It streamed fine on the bench.
   - **Discovery:** its runtime on the ESP32 with lit LEDs (it yields every outer loop for the
     watchdog). A failed run on the bench took 82 ms.
   - **The microSD card:** it mounts and writes, and `/statuslog` works. Still to see: long-term
     use (~40 KB per picture, one per change).
   - **OTA over the lossy link:** it worked three times on the bench at −43 dBm (15–32 s). In the box during
     heavy charging, a transfer can stall: the ESP32 gives up after 30 s with no data and
     restarts on the old firmware.
   - **Reading changes on the bench:** with the reader near its threshold, the reading changed
     several times a second. Each change writes a picture to the card, so watch the card's use
     if that ever happens in the box.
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
  `tools/esp32-serial.py [--reset] SECONDS [COMMAND ...]` does this; `--reset` catches the
  start-up log.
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

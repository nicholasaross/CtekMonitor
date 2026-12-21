# CtekMonitor: notes for Claude

Cameras watching a **CTEK MXS 5.0** battery charger. It sits in a waterproof box outdoors,
charging the car, with an ESP32-S3 camera reading its LEDs. `README.md` is the full reference
(hardware, setup, measurements, tools), opening with the story in pictures (`docs/images/`)
and a bill of materials. Keep its links as bare `https://www.amazon.co.uk/dp/<ASIN>`, without
the user's order-history `ref=` codes.
The Pi's setup and the Pi/ESP32 comparison are in `docs/raspberry-pi.md`. Read the relevant
section before changing anything. This file is the current state, the next steps, and how we
work.

## Devices

- **ESP32-S3 `ctek-esp32`:** the important one now.
  - **Address:** from DHCP, so it can change: 192.168.1.229 until 12 Dec, 192.168.1.230 on
    20 Dec. MAC 28:84:85:25:42:98. Use the name `ctek-esp32`, or look the MAC up with
    `Get-NetNeighbor -LinkLayerAddress 28-84-85-25-42-98`. `logs/overnight/esp32-overnight.sh`
    takes the address as its third argument.
  - **Board:** Freenove ESP32-S3-WROOM N16R8 with a GC0308 camera and a 1 GB microSD card.
  - **Where it is:** in the charger box, powered by a Raspberry Pi 27 W USB-C adapter from the
    box's 4-way power strip. It's on COM3 only when brought indoors.
  - **Firmware:** `esp32-camera-stream/`.
- **Raspberry Pi 1 B+ `ctek-pi`:** the first camera, now only for comparison
  (`docs/raspberry-pi.md`).
  - **Address:** 192.168.1.116.
  - **SSH:** `ssh -i ~/.ssh/ctek-pi_claude claude@ctek-pi` (key only, passwordless sudo).
  - **Boot:** ~3 min to the stream.
- **CYD `cyd-display/`:** an indoor display of the charger (README "The CYD display").
  - **Board:** RailInfo's second landscape CYD (ESP32-2432S028, ILI9342, no PSRAM), MAC
    28:05:a5:2e:f3:30, MicroPython 1.27.0. CH340 on COM4 on 12 Dec, COM7 on 13 Dec (plugged into this PC); ports shuffle, so check
    the MAC (`mpremote connect COMx exec` with `network.WLAN().config('mac')`).
  - **Shared with RailInfo:** `boards.py` and `lib/` are RailInfo's `clients/cyd` files,
    unchanged, so both clients live on the board. Ours are prefixed `ctek_`, plus `/ctek/`.
  - **Screenshots** (README "The CYD display"):
    - **From the board:** `cyd-display/tools/screenshot.py COMx OUT.png [--draw VIEW --at TIME
      --rssi N]`, with the mpremote tool's Python. It reads the display's memory back over USB
      without a reset, then resets the board so the client restarts. Each pixel's red byte
      arrives one pixel late; the tool allows for it.
    - **Without the board:** `python -I cyd-display/tools/render_screen.py OUT.png [--view
      whole] [--at TIME --rssi N]` runs `ctek_board.py` on the PC against a stand-in display.
    - **Checked 13 Dec:** both views drawn by the board matched the PC's in all 76,800 pixels.

## 20 Dec: a charge after a few days off the charger

- **Switched on at ~13:08:38** (the ESP32's boot), charger and ESP32 together, program car + AGM.
  - **The ESP32 saw:** step 2 Soft start at uptime 1, step 3 Bulk at uptime 9 (~13:08:47).
    Step 1 wasn't lit.
  - **Untouched since 12 Dec,** the user says. The 13:12 snapshot's circles land on all six
    lit LEDs.
- **Running** (background jobs of this session):
  - **The event logger:** connected at 13:09:22.
- **The ferrite test (Next steps 1), finished:** `logs/ferrite-2026-12-20/`, 13:11:53–21:14:59,
  a ping every ~3.3 s to .230. Leaving out the windows we disturbed (below), 4 of 7,506 pings
  were lost:

  | Spell | Pings | Lost | Median | p90 |
  |---|---|---|---|---|
  | Bulk, 13:11–13:51 | 718 | 0 | 23 ms | 75 ms |
  | Absorption to 15:11 (the first 2 h) | 914 | 0 | 27 ms | 193 ms |
  | Absorption, 15:11–19:14 | 4,094 | 2 | 35 ms | 177 ms |
  | Analyse and Float, old firmware, to 20:21 | 853 | 1 | 29 ms | 125 ms |
  | Float, new firmware, 20:21–21:15 | 927 | 1 | 47 ms | 497 ms |

  - **A heavier charge than 11 Dec's:** Bulk 43 min and Absorption 5 h 23 min, against ~5 min
    and ~4 h then. 11 Dec, without ferrites, lost 64% (20:47–21:12) and 45% (21:13–22:25).
  - **The verdict:** the link no longer fails under charging current. Which of 12 Dec's four
    changes did it can't be told apart (Next steps 1).
  - **What did hurt it was us:** the `/snaps` stall and the seven installs, 454 of the 641
    pings in those windows lost. After each restart replies were slow for a while: 40% lost at
    14:51–15:01, median 245 ms at 20:20–20:30.
  - **On the new firmware:** median 26–55 ms per 10 min from 20:30, but p90 ~500 ms at
    20:50–21:10. Perhaps the CYD's live view (~100 KB per picture); not checked.
- **The CYD (COM7) couldn't reach the ESP32** at its new address. Its `ctek_config.py` now uses
  the name `ctek-esp32`, which it resolves through the router's DNS (6 ms; the old note that it
  couldn't was out of date). `ctek_client.py` keeps the address and looks it up again after a
  failed connection. Deployed ~13:31: reading step 3 Bulk, `wifi-mem` ~33 KB. No stage times
  until the firmware fix is installed.
- **The charger's power light went off at 14:17 on 16 Dec,** the card log's last line before
  today, with the ESP32 up 317,032 s (since 22:13 on 12 Dec). When the ESP32 itself went off
  isn't logged.
- **First 10 minutes of Bulk (13:11:41–13:21:41):** 179 of 179 pings, median 17 ms, max 499 ms.
  On 11 Dec, without ferrites, Bulk and early Absorption lost 64%.
- **Absorption (step 4) from 13:51:31,** in the card's log (checked 13:59), so this boot now
  has a timed line.
- **Analyse (step 5) at 19:14:25, Float (step 7) at 19:17:24:** Bulk ~43 min, Absorption 5 h
  23 min (2 h 22 min on 12 Dec, from a full battery), Analyse 179 s.
- **The new firmware is installed:** commit `6e99482`, running since ~20:20:42. The seventh
  install over WiFi went in, but took ~14 minutes (see below).
  - **The uptime fix works:** `/charges.json`'s current charge now has Bulk from 13:08:47,
    Absorption 13:51:31, Analyse 19:14:25 and Float 19:17:24, all `exact`. Before, it began
    "by 13:51". Lengths: Bulk 2,564 s, Absorption 19,374 s (and 8,539 s on 12 Dec), Analyse
    178 and 179 s. Soft start (8 s) is left out, as a step under 15 s.
  - **`/panel.rgb565` works:** a 320×159 picture in Float, rings and labels on all 14 LEDs, steps
    1–7 lit. One fetch took 14.8 s (first byte 3.8 s), on a slow link.
  - **The `/snaps` fix works:** 1,976 pictures (11.7 MB) listed in 31 s, with `/status`
    answering every second throughout. Before, ~15 minutes with the ESP32 unreachable. The
    time on the card itself is only in the serial log.
  - **The slow-blink fix:** installed, not yet seen; it needs the charger to lose its battery.
  - **The seventh install, 20:06:51, curl unpaced** (README "Updates over WiFi"):
    - **The network nearly died:** a probe twice a second (`logs/ferrite-2026-12-20/
      ota-7-probe.log`) got HTTP 503 ("installing") at 0.6 s and 1.2 s. From 3.2 s, no ping or
      HTTP got through, bar an occasional 503 or a ping at 0.5–1.7 s.
    - **But data trickled in:** Windows kept sending after curl gave up at 120 s, the ESP32
      never went 30 s without data, and it had the whole image by ~20:20:40: ~1.5 KB/s on
      average.
    - **So the earlier six probably failed only because the trickle stopped** before the image
      was in.
    - **The cause of the near-dead network is still unknown,** and the new firmware has the
      same update handler. Expect future installs over WiFi to behave the same until the
      serial log shows why.
  - **The pieces firmware is installed and confirmed:** `8983b85-dirty`, from the box, by the
    overnight loop below. At 08:27 on 21 Dec: `valid` on app0, up since 22:38:36, reading
    Float; 20 of 20 pings, but median 216 ms.
    - **The overnight loop, from 22:04 on 20 Dec, at the user's request** ("keep trying the
      install until it works"; the box was out of reach): `logs/ota-2026-12-20/retry-install.ps1`,
      logging to `retry-loop.log` there. Each round: wait for a clean link, try a whole image,
      wait for an answer, pause 3 minutes. Once in: reinstall the same build in pieces.
    - **Its first round worked, whole:** sent from 22:04:43. curl gave up after 1,682 s (795
      bytes/s), but the ESP32 had restarted into it at ~22:31:48 (app1). `valid` by 22:33:17.
    - **Then in pieces, from the box: 82 of 82 pieces at the first try,** 1,306 KB in 308 s
      (4.2 KB/s), 22:33:20–22:38:26. The commit wrote app0; the ESP32 restarted at ~22:38:36
      and confirmed itself. Every piece's request was answered, so its network stayed up,
      unlike in every whole-image install. No separate probe ran.
    - **But the script hung after the commit, fixed 21 Dec:** the reply's head arrived, its
      body never did (the ESP32 sends them as two writes and restarts 0.5 s later), and
      `Invoke-WebRequest -TimeoutSec` covers only the head. It waited from 22:38 until
      stopped at 08:27. `Invoke-Esp` now sets `-OperationTimeoutSeconds` too.
      - **Tested:** `fake-esp32-update.py --lose-commit-reply` reproduced it (the script waited
        until the stand-in shut down at 100 s); with the fix it gave up at 60 s, found the new
        version by `/version`, and exited 0. A run with 30% of requests dropped still passed.
      - **Not changed:** the firmware's commit reply. One write and a close before restarting
        would usually get it through; it needs a new install.
    - **Not done yet:** a deliberate rollback test (`esp32-ota.ps1 -TestRollback`), left for
      when the user is around.
    - **21:20:02, whole image:** for 29½ minutes nothing answered but ARP. curl handed over
      the whole image (742 bytes/s), but the ESP32 restarted on `6e99482` at ~21:49:45: a
      30 s gap came first. Logs: `logs/ota-2026-12-20/` (`install-legacy.log`, and
      `probe-legacy.log`, a ping and HTTP probe twice a second).
    - **So a whole-image install from the box is a gamble:** of nine on 20 Dec, two worked (in
      ~14 and ~27 minutes) and seven failed. Earlier notes said "eight failed"; that was
      wrong. Installs in pieces avoid it.
  - **Six installs over WiFi failed before it:** four in Absorption and one in Float at the
    user's request, and one in Float as planned (README "How the firmware works", "Updates
    over WiFi"). Each time pings died soon after the upload started, and the ESP32 restarted
    on the old firmware.
    - **14:41:53, unpaced:** restarted at 14:50:44.
    - **15:01:15, at 24 KB/s:** curl handed over ~150 KB; restarted at 15:02:52.
    - **15:09:27, at 64 KB/s:** ~460 KB handed over; restarted at 15:10:46.
    - **15:54:07, up to 200 KB/s,** after 40 min with no lost ping: ~950 KB handed over;
      restarted at 15:56:40.
    - **19:20:56, in Float, unpaced,** after 3 h with no lost ping: pinging every ~0.8 s
      (`logs/ferrite-2026-12-20/ota-float-pings.log`), the last reply was 19:20:54 and none
      came from 19:20:55 until the restart at 19:22:41. So not the charging current.
    - **20:00:31, in Float, curl unpaced:** pings died ~5 s in. curl handed over the whole
      image within its 120 s, but no reply came, and the ESP32 restarted at ~20:03:30, a
      minute after curl stopped.
    - **"Handed over" isn't "arrived":** curl counts bytes Windows accepted, and Windows kept
      sending after curl stopped. So the figures are upper bounds on what arrived.
    - **A weaker suspect than it looked:** every install that worked on 12 Dec was received by
      an earlier build, but the build that received all seven today (`727416a`) differs from
      the 21:57 build, which received the 22:15 install fine, only in `/charges.json`, which
      runs only on request.
    - **The faster the start, the more was handed over:** perhaps what stops it is tied to
      time, not to the amount sent; uncertain, since those figures are upper bounds.
    - **Systematic, cause unknown:** every pace failed the same way, so it isn't just a poor
      link. The event logger (10 s between tries) and the CYD (5 s) don't flood it. Only the
      serial log would show it, which needs the ESP32 on COM3.
    - **Leave 14:41:53–15:03, 15:09:27–15:11, 15:54–15:57, 19:20:55–19:22:47,
      20:00:31–20:03:35 and 20:06:51–20:21 out of the ferrite verdict too.**
  - **The link after the install:** slow, as after the earlier restarts: pings median 135 ms
    (20:21–20:24), 420 ms average at 20:24, against ~30 ms before 19:20. Watch whether it
    settles.
- **The CYD's third view, "live":** deployed ~14:01 (COM7), working end to end since the
  install (README "The CYD display", "The live view").
  - **On the board, 20:22:** the user tapped to it; pictures arrived in 11.7 s and 9.9 s.
    `wifi-mem` stayed ~33 KB.
  - **Its load on the box's link:** ~100 KB per picture after every reading. At today's
    ~10 KB/s that keeps the link busy, which may slow it further. If it does, fetch the
    picture less often (say every 30 s).
  - **Stage times on the CYD:** it still showed `4 by 13:51` at 20:22. It fetches them only at
    start and at a new stage, so it gets the exact ones at its next restart or stage.
  - **Tested before:** the C++ on snapshots on the PC, the screen on the PC, and the board
    drawing from a file (209 ms, screenshot matched).
  - **Seen in the pictures:** the power LED's ring sits right of and above its glow. It was
    already so on 12 Dec (measured 21 Dec, below); the earlier note that it was centred then
    was wrong.
- **Ring offsets, measured 21 Dec at 08:43** (glow centroids in snapshots, against `/layout`):
  - **Power:** the layout is 2.1 px right of and 1.0 px above its glow (1.6 and 0.6 at 21:21 on
    12 Dec). **Step 7:** 2.9 px right. Steps 1–4, car and AGM: within 0.7 px.
  - **Since 12 Dec:** every glow moved ~0.5 px left. A fresh affine fit of the model to today's
    10 lit LEDs moves positions by ~0.5 px and still leaves power 2.0 px and step 7 2.5 px off
    (rms 1.28 px). The limit is the model, not drift: the step glows' spacing shrinks from 12.3
    px to 11.6 px left to right, which an affine fit can't follow.
  - **The reading doesn't suffer:** the reader takes the brightest pixel within 3 px, so power
    still reads 254. Step 7's disc catches only its glow's edge: 234 against 245 at its centre
    in the JPEG. In the event log since 12 Dec it read 214–239 lit, against 168; the brightest
    unlit (motorcycle) 128, against 174.
  - **The page's SVG draws circles at pixel corners:** half a pixel up and left of the pixel the
    reader uses. The CYD's panel (`ctek_panel.cpp`) uses pixel centres and is right.
  - **The user chose to leave both as they are** (21 Dec): no half-pixel fix to the page and no
    recalibration. Revisit only if step 7's lit readings come near 168.
- **My `/snaps` request stalled the ESP32, 13:42–13:57:33.** The listing held the card's lock
  for ~15 min (thousands of pictures).
  - **What waited:** from 13:51:31, writing the change to Absorption stalled the capture task,
    and the 10-minute status write stalled the main loop, so no new connections.
  - **Pings:** 300–1100 ms with losses from 13:51:32. **Leave 13:51–13:58 out of the ferrite
    verdict.**
  - **Nothing was lost:** the change reached the log afterwards.
- **Why there are thousands of pictures:** on 16 Dec the charger lost its battery (steps out
  12:55:29) and went into energy-save mode (12:56:52): program lights out, power flashing.
  - **What the reader did:** it read power as `blinking` and `off` by turns, 1,402 times by
    14:17:19, each with a picture.
  - **What the camera saw:** a flat frame, luma 28 everywhere (`/statuslog`), with the power
    light a bright dot or absent. Each flash was lit for ~10% of the 4 s window, right at the
    off/blinking boundary.
  - **Fixed in the 14:34 build:** see above. `pwsh tools/test-leds.ps1 -Compare` simulates it:
    the old reader flips 720–4,800 times an hour on slow flashes, the new one at most once.
    Replayed over the log, the picture rule gives 81 pictures where there were 1,405.

## State on 2026-12-12 at ~22:10

- **Git:**
  - **The repo:** https://github.com/nicholasaross/CtekMonitor, **public** since 13 Dec, under
    the MIT License (`LICENSE`, the user's). Renamed from CtekPiCamera, whose GitHub repo the
    user deleted. The local folder is still `D:\Projects\CtekPiCamera`.
  - **Its history:** GitHub's "Initial commit" (the licence), merged with this project's history
    as rewritten on 13 Dec.
    - **The 13 Dec rewrite:** every commit's email is the GitHub no-reply address, and the mesh
      access point's hardware address is out of the README. The trees otherwise matched exactly.
    - **Earlier, on 12 Dec:** the WiFi name was taken out of the README. Hashes from before
      either rewrite no longer exist.
  - **Old commits:** deleted from this PC on 13 Dec, after the push (the `refs/original/`
    backup and the reflog, then pruned). No object in the repo holds the old email.
  - **This repo's git config** sets `user.email` to the no-reply address. The global config
    still has the user's own address.
  - **Still the user's to decide:** whether CTEK's product photo and the CYD art made from it
    should stay in the public repo.
- **CYD display:** the board's autostart (`main.py`) since ~18:19 on 12 Dec, in place of
  RailInfo. See Next steps 7.
  - **Stage times** (the user's layout):
    - **Right-hand columns, both views:** when each stage of this charge began, from
      `/history`: the newest four zoomed, up to eight in the whole view.
    - **WiFi strength:** in green, right of the big stage text.
    - **The whole view:** `Power on`, with `Error` in red beside it only while the error light
      is lit.
  - **Next-stage estimate, installed ~19:35 on 12 Dec** (the user chose "based on previous
    observations"):
    - **The figure:** the current stage's start plus the median duration of that step, shown
      as a last grey cell. It turns to `due` once passed.
    - **What it draws on:** seeds from the PC's logs (Bulk 15, Absorption 235, Analyse 3 min),
      plus what the CYD learns into `/ctek/learned.json`.
    - **Showing now:** `3 by 17:26  4 17:32  5 ~21:27`.
    - **Fixed on 12 Dec, after the user's look at the panel:**
      - **The "~":** it showed as a box, since the font has no "~". `ctek_board.py`'s `_Font`
        adds one.
      - **Alignment:** stage numbers now line up down each column, and so do the times.
      - **The user confirmed both on the panel on 12 Dec.**
  - **Memory (no PSRAM):** `OSError: WiFi Out of Memory` at start-up, fixed 12 Dec.
    - **The cause:** the Python heap starts at 56 KB and grows in 56 KB steps into the WiFi
      driver's memory, and never gives it back.
    - **The fix:** start the WiFi driver first, split the code into three modules, and give the
      screen one 12 KB buffer.
    - **Now:** the heap grows once (to 112 KB), and WiFi keeps ~32 KB.
    - **Watching it:** the serial log's `wifi-mem` shows the WiFi driver's free memory. If code
      grows again, check it.
    - **The next step if it runs short:** precompile with `mpy-cross`, a PyPI download that
      needs the user's approval.
  - **Live:** it read step 4 Absorption, `01111100000110`, the same as the ESP32 gave the PC at
    the same moment.
  - **Also tested:**
    - **No reply:** the reading stays, and the bottom line turns red after 15 s.
    - **Demo readings:** through both views with no errors.
    - **Boot:** after a reset it comes up in the charger display.
  - **10-minute soak:** 111 readings, none missed. Free heap, measured before each `gc`,
    stayed flat: ~53.9 KB zoomed, ~40.0 KB in the whole view.
  - **Don't leave it stopped:** connecting with `mpremote` stops `main.py`, so finish with
    `mpremote connect COM4 reset`. To watch it without stopping it, read the serial port with
    DTR and RTS low, as `tools/esp32-serial.py` does (that script is fixed to COM3).
  - **The picture:** CTEK's photo 1 (the one `ctek_leds.cpp` MX/MY were measured on), built by
    `cyd-display/tools/make_art.py` with RailInfo's venv Python (it has Pillow).
- **ESP32 firmware:** the **new firmware** runs on the device. It was flashed by USB at ~16:00
  on 12 Dec, then installed four times over WiFi, the last time with fix 4. That install took
  65 s, from the box during Bulk.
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
  - **Fix 4, discovery merged neighbours:**
    - **The problem:** in raw frames, lit LED cores have ~4.9 px radius and sit 12.7 px apart.
      The fragment-merge rule (gap under 3 px) joined steps 2+3 and car+AGM, so the first fit
      was ~5–7 px off.
    - **The fix:** spots now also have to lie within one diameter of the larger spot's centre
      to merge. It's in both copies, and tested on all 76 snapshots (README "Finding the
      lights after the camera moves").
  - **Where it is:** back in the box since ~17:00 on 12 Dec.
  - **Calibrated at 17:26:28 on 12 Dec, in Bulk:**
    - **The fit:** 6 lit LEDs matched (power, steps 1–3, car, AGM). Fit error 0.48 px,
      spacing 12.6 px, rotation −9.5°, 299 ms.
    - **The threshold:** 240 under auto exposure. The brightest unlit LED reads 213
      (motorcycle) and lit ones 254.
    - **Checked:** the circles land on the LEDs, and `/status` reads step 3, Bulk, car + AGM,
      power on.
    - **Brightness tuning was skipped,** since step 7 isn't lit.
  - **Recalibrated in Float, with brightness tuning:**
    - **20:02, first try:** 10 lit LEDs matched, fit error 1.2 px. Tuning chose a fixed
      exposure of 64 lines, threshold 137.
    - **What went wrong:** the LEDs are pulsed, and at 64 lines step 7 read 114–204. The
      reading flipped between lit and blinking: 521 spurious changes and 557 pictures (9 MB)
      by 20:46.
  - **Fix 5, tuning on 8 frames:** each trial exposure is now judged on 8 frames, by the
    dimmest lit and brightest unlit reading. It was one frame, which could catch step 7 at a
    good moment. Tuning now takes ~13 s.
  - **20:46:25, saved:** exposure 128 lines, gain 0x14, threshold 174.
    - **The trials:** at 64 lines step 7 fell to 132, under the 150 floor. At 128, lit LEDs
      read at least 212 and unlit ones at most 117.
    - **Over a minute after saving:** one reading only (Float). Step 7 read 192–241, and the
      brightest unlit LED (motorcycle) up to 134. No spurious change logged by 20:48.
    - **The tightest margin:** step 7's 18 points. The 8 frames saw 212 at worst, but a minute
      of sampling saw 192.
  - **Next steps 9 and 10, installed over WiFi at ~21:57 (72 s):**
    - **Steps 7 and 8 get their own threshold** (`dimThreshold`, in `/status`, `/layout` and
      `/calibrate` as `dim_threshold`). It's set halfway between step 7's dimmest reading and
      the brightest unlit glow, over 30 frames at the chosen exposure.
      - **Stored where the layout had a padding byte:** the size is unchanged (a
        `static_assert` keeps it at 136 bytes), so version 2 layouts still load, with it off.
    - **Pictures to the card:** at once for a change of step, power, error or program; at most
      one a minute otherwise.
    - **`/charges`:** a page of every charge in the card's log, with stages, lengths and typical
      lengths. `node tools/test-charges.js [log]` tests its splitting code.
  - **`/charges.json`, installed over WiFi at ~22:15 (57 s):** the same splitting in C++ on the
    ESP32 (`ctek_charges.cpp`), summed up for the CYD.
    - **What it gives:** each step's lengths (newest 10, as `[start, seconds, program]`) and the
      current charge's stages.
    - **On the live log:** 520 bytes in 0.35 s for 572 lines, agreeing with the page's code.
    - **Tested on this PC:** `node tools/test-charges.js --cpp [log]` builds it with MSVC (VS
      2022 Build Tools) and checks it against the page's code, summer time included.
  - **21:59:12, saved in Float:** exposure 128, threshold 174, steps 7–8 threshold **168**.
    - **The longer look:** over 30 frames, step 7 read at least 203 and unlit glow at most 133.
    - **Then 80 readings:** one reading only (Float). Step 7 read 200–238 against 168, so at
      least 32 points clear. The motorcycle glow read up to 138 against 174.
    - **The PC layout:** copied again, with `minPeakDim` 168. The PC reader reads step 7 Float.
    - **The page, in a browser:** this charge reads by 17:26, Bulk ≥ 6 min, Absorption 2 h 22 min,
      Analyse 3 min, Float ongoing.
- **Changed on 12 Dec** (the user):
  - **Ferrites:** fitted.
  - **The ESP32:** moved as far from the charger as the box allows.
  - **The box:** rotated so the ESP32's antenna is nearer the access point it uses.
- **Charger:** charging the car again, program car + AGM.
  - **12 Dec, evening:** back on the car at ~17:15 after a spell on the bench. Step 3 (Bulk)
    at 17:20.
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
    the board, others on the charger's leads. Fitted on 12 Dec, and the ESP32 is now further
    from the charger. README "WiFi in the box" lists the full set of fixes.
  - **Connection log, 17:21–21:21 on 12 Dec,** in `logs/ferrite-2026-12-12/`:
    - **Totals:** 40 of 4,382 pings lost (0.9%), and the median 10-minute median was 34 ms
      (27–55 ms). All 24 snapshots arrived.
    - **From our own work:** 5 of the losses, from restarts after updates (17:25, 20:45) and
      calibration (17:28).
    - **Unexplained clusters:** 11 lost at 18:44–18:47, mid-Absorption. About 25 scattered at
      19:43–20:18, around Absorption to Analyse to Float. That spell overlaps the first Float
      calibration and its reading flicker.
    - **Verdict:** reply times are ~2–3× faster than even 11 Dec's quiet hours (92 ms), but
      quiet-time loss is about the same (0.4–1% then). The hard-charging test is still to do
      (see Next steps 1).
  - **First 50 min (17:21–18:11):**
    - **Loss:** 2 of 945 pings (0.2%).
    - **Median replies:** 29–34 ms per 10 minutes. Every snapshot arrived.
    - **The charger:** Absorption from 17:32:47, after 12 min of Bulk.
    - **11 Dec at the same stage:** 43–67% loss and 300–590 ms medians. Even the quietest time
      then, Float overnight, had medians of 92 ms (63–222 ms).
  - **Why it can't be credited yet:**
    - **Four changes at once:** the ferrites, the ESP32's distance from the charger, the box's
      rotation towards the access point, and the new firmware, which encodes JPEGs only on
      demand.
    - **Probably a lower current:** today's battery was full in Float this morning, and loss
      follows the charging current.
    - **What does stand:** the 3× shorter reply times show the link itself is better, not just
      quieter.
  - **Signal:** the ESP32 hears the access point at −69 dBm (−43 on the desk). There's no
    earlier reading from the ESP32's side in the box; the router heard it at −64 dBm.
- **Pi:** shut down (`shutdown -h`) on 2026-12-11; it needs a power cycle to start.
- **Event logger:** running since 17:30 on 12 Dec, also a background job of this session:
  `pwsh tools/ctek-events.ps1 -Log logs/ctek-events.log`. It logs the ESP32's own readings, one
  line per change, in place of the PC polling snapshots.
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

0. **After the 20 Dec firmware (installed ~20:20:42; see State, 20 Dec):**
   - **Updates in pieces, with probation and going back** (README "How the firmware works"):
     installed, and tested from the box at 22:33 on 20 Dec: 82 of 82 pieces at the first try,
     confirmed (State, 20 Dec).
     - **Still to do:** the rollback test (`esp32-ota.ps1 -TestRollback`), with the user around.
       It installs a build that never confirms itself, which should go back after two minutes.
     - **Optional, at the next install:** send the commit's reply in one write and close the
       connection before restarting, so the PC usually hears "installed".
   - **Why a whole-image install nearly stops the network:** nine tries on 20 Dec, two worked.
     Pieces now avoid it, so it matters only for firmware older than 20 Dec. Only the serial
     log can show it, with the ESP32 on COM3. Moving the ESP32 risks moving the camera, which
     would mean finding the LEDs again.
   - **The link after the install:** slow at first (median 135 ms). If it stays slow while the
     CYD shows the live view, make the CYD fetch the picture less often.
   - **A screenshot of the live view** for README "The display indoors" (`docs/images/`):
     `screenshot.py` on COM7, while the CYD shows it.
   - **The slow-blink fix on the device:** the next time the charger loses its battery, power
     should read `blinking` steadily, and read `off` ~12 s after the flashing stops.
   - **`/panel.rgb565`'s drawing time:** in the ESP32's serial log only.
1. **Judge the ferrites: done on 20 Dec** (see State, 20 Dec, "The ferrite test"). A heavier
   charge than 11 Dec's lost no pings in its first 2 h, against 64% and 45% then.
   - **Not separable:** the ferrites, the ESP32's distance from the charger, the box's rotation
     and the new firmware all changed on 12 Dec, so the credit goes to the set.
   - **The script, if needed again:** `bash logs/overnight/esp32-overnight.sh <hours> <folder>
     [host]`. It isn't in git, since `logs/` is ignored.
2. **Check the remaining LED positions when they light:**
   - **Since the move on 12 Dec:** all 14 positions come from discovery in Float on 10 lit LEDs
     (power, steps 1–7, car, AGM), fit error 1.2 px.
   - **Projected, not seen lit:** step 8 (Pulse) and the error light.
   - **How:** `pwsh tools/ctek-leds.ps1 -Image <snap> -Discover -Annotate check.png`.
3. **Watch the thresholds at the fixed exposure** (128 lines since 20:46 on 12 Dec):
   - **Both readers use 174, and 168 for steps 7 and 8:** the ESP32's thresholds.
     `tools/ctek-mxs5-layout.json` is a copy of the ESP32's layout (`minPeakDim` for steps 7–8).
   - **Why a copy:** the snapshots now come at the fixed exposure, where LEDs don't saturate.
     PC discovery expects auto exposure, and on one of these snapshots it picked 215, only 5
     below step 7. At a fixed exposure it now refuses to save ("power LED not found").
   - **The margins:** step 7, the dimmest lit LED, read 192–241 against 168. The motorcycle glow,
     the brightest unlit, read up to 138 against 174, and crept up over a night before the move.
   - **If spurious changes appear in `logs/ctek-events.log`:** run Find the LEDs again in Float.
     If that doesn't help, take more frames for the longer look.
   - **Don't re-run `-Discover -SaveLayout` on the PC:** it would replace the copy with a
     threshold meant for auto exposure.
4. **Finish installing the new firmware:**
   1. **Done on 12 Dec:** flashed by USB, start-up log checked, bench tests and two OTA
      installs passed (see State).
   2. **Card done on 12 Dec:** the microSD card mounts after reseating (see State).
   3. **Calibrated in Float on 12 Dec at 20:46,** with fix 5 (see State).
      - **How, next time:** `Invoke-WebRequest -Method Post http://ctek-esp32:8000/calibrate`,
        or the page's **Find the LEDs** button. A GET previews it without saving.
      - **Check afterwards:** sample `/status` for a minute and watch the event log for
        spurious changes. The reply's single snapshot can't show flicker.
   4. **Checked on 12 Dec:** the circles land on all 10 lit LEDs, step 7 included, and
      `/status` and the PC reader both read step 7 Float.
   5. **PC switched over on 12 Dec at 17:30:**
      - **The PC's layout:** `tools/ctek-mxs5-layout.json` was rediscovered from a live
        snapshot, and a live reading with it gave step 3 Bulk.
      - **The event logger:** running.
        - **Fixed:** it now gives up on a connection silent for 45 s. Before, it waited forever
          on one that WiFi had killed. Tested against a fake silent feed.
        - **Not yet tested:** catching up from `/history` after a real dropout.
      - **The PC's layout since 20:46:** a copy of the ESP32's, with its threshold (see step 3).
5. **Things to watch in the new firmware:**
   - **`/events` over the lossy link:** keep-alives and reconnects. It streamed fine on the bench,
     and the logger has followed it from the box since 17:30. Its warnings show any reconnects.
   - **Discovery:** it worked in the box with 6 lit LEDs in Bulk (299 ms), and with 10 in Float,
     where steps 1–7 sit in one row of lit neighbours (967 ms, plus ~13 s of tuning).
   - **The microSD card:** it mounts and writes, and `/statuslog` works. Still to see: long-term
     use (~40 KB per picture, one per change).
   - **OTA over the lossy link:** it worked three times on the bench at −43 dBm (15–32 s), and
     once in the box during Bulk at −69 dBm (65 s). If a transfer stalls, the ESP32 gives up
     after 30 s with no data and restarts on the old firmware.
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
7. **The CYD display:**
   - **Colours:** the user confirmed on 12 Dec that they look right with `make_art.py --green`
     at 0.9, the default. To change them: rerun it, then `deploy.ps1 -Port COM4 -Autostart`.
   - **Taps work:** the user switched views by tapping during the first live run. Each press is
     logged over USB as `press:`, with BOOT or the touch pressure.
   - **Step 8 and the error light:** never seen lit for real. The demo readings draw them.
   - **Stage times at a real stage change:** so far seen only from boot and in the demo.
     - **What to check:** at 5 (Analyse) and then 7 (Float), the new time appears without "by",
       and `/history` gives the same time.
     - **Over USB:** the serial log prints `history: N changes, stages [...]`.
   - **The estimate's first real test:** this charge's Absorption (from 17:32:47) is estimated
     to end ~21:27.
     - **To learn:** when step 5 lights, the CYD should print `learned: step 4 took N min`,
       and again for step 5 when step 7 lights.
     - **To check:** that `/ctek/learned.json` holds them.
     - **Checked at 21:37 on 12 Dec:** it holds step 4, 8,539 s (2 h 22 min 19 s from
       17:32:47), and step 5, 178 s (from 19:55:06). Both match the event log to the second.
     - **Not learned yet:** Float and Pulse durations; only a Float that ends shows one.
   - **The median with two figures:** `typical()` takes the upper one, so Absorption still
     estimates 235 min (the seed) against tonight's 142.
     - **An option:** average the two middle values when the count is even, so one learned
       charge counts at once.
     - **Otherwise:** a third charge gives a true median.
8. **Alerts to the user's phone,** the most valuable next feature. Everything is read and
   logged, but nobody is told.
   - **When:**
     - The error light comes on.
     - The power light goes off (mains lost).
     - The charge reaches Float.
     - Pulse starts.
     - The ESP32 stops answering. That one needs a watcher elsewhere, such as the CYD.
   - **Where:** on the ESP32, so nothing depends on the PC being on. It would send a short HTTP
     message on a change of reading.
   - **Needs the user's choice:** which service: ntfy, Pushover, or Home Assistant if they
     use it. Any service key goes in `secrets.h`.
9. **Make the reader harder to fool:** done on 12 Dec (see State). Steps 7 and 8 have their own
   threshold, and pictures to the card are limited.
   - **Still to watch:** step 8 (Pulse) uses step 7's threshold. It's a green step light too,
     but it has never been seen lit.
10. **A history of each charge:** the page (`/charges`) and the CYD's summary (`/charges.json`)
    are done on 12 Dec (see State).
    - **Stage times from `/charges.json` on the CYD: done 13 Dec,** deployed ~17:28 (COM7).
      - **How:** `fetch_stages()` in `ctek_client.py` tries `/charges.json` (10 s timeout,
        `json.load` straight from the socket), and `Stages.from_charges()` takes
        `current.stages` if its last step is the step `/status` gives. Else it falls back to
        `/history`, as before.
      - **Why:** after an ESP32 restart, `/history` held only the start (uptime 1, which the CYD
        skips), so a CYD started then showed no stage times. Seen at 17:12 on 13 Dec.
      - **Tested:** made-up cases on the PC, then on the board: `stages from charges.json`,
        `3 by 17:26  4 17:32  5 19:55  7 19:58`, and the fallback on a 404 and a reset
        connection. `wifi-mem` stayed ~33.3 KB; free heap ~51–52 KB zoomed.
      - **A visible change:** `/charges.json` leaves out a step lit for under 15 s before the
        next, so step 6 (a moment before Float) no longer shows.
    - **Still to do, in the CYD's code:** learn lengths from `/charges.json`. Today the CYD
      learns only from its own stage list, which now comes from `/charges.json` when it can.
      - **Lengths:** at start-up, and at each new stage, add `lengths[step]` to `Durations`.
        Each entry is `[start, seconds, program]`; skip any start already learned, as
        `Durations.add` does. The rules match the CYD's own, except that the program must match
        only at the stage's end.
      - **Size:** ~0.5 KB now. At most 10 lengths per step keep it under ~6 KB, fine for the
        CYD's ~51 KB of free heap. `fetch_charges()` already parses the whole reply.
    - **The PC event logger is now optional:** the card keeps the record, and `/charges` shows
      it.

## How we work

- **Commits:** only when the user asks. They usually say "Commit the working tree changes with
  a sensible message".
  1. Since main is the default branch, create a branch and commit there.
  2. Before committing, check the diff for secrets.
  3. End the message with the trailer
     `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`. Commits use the user's GitHub
     no-reply email (this repo's git config), never their own address.
  4. Then ask whether to update main. On "Yes, update and push", fast-forward main and push.
     The repo is public: a push publishes at once.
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
- **The ESP32's `/snaps` is safe since the 20 Dec firmware:** the old listing held the card's
  lock for many minutes with thousands of pictures, and the ESP32 stopped accepting
  connections. Any older firmware still does.
- **Installing firmware:** `pwsh tools/esp32-ota.ps1` (or `-NoBuild`). It sends pieces if the
  ESP32 has `/version`, else the whole image with a 30-minute timeout.
  - **Pieces from the box:** ~5 minutes (4.2 KB/s), with the ESP32 answering throughout.
  - **A whole image crawls:** on 20 Dec the ESP32's network nearly stopped during each, and two
    of nine got in (14 and 27 min). Only firmware older than 20 Dec needs one.
  - **`Invoke-WebRequest -TimeoutSec`** limits only the wait for a reply's head; add
    `-OperationTimeoutSeconds`, or a body lost as the ESP32 restarts is waited for forever.
  - **Probation blocks installs:** a new firmware refuses one (409) until `/version` says
    `valid`, about a minute after it starts.
  - **Don't restart a new firmware on probation:** by `/update`, a reset or a power cut. That
    takes it back to the previous firmware.
  - **`fw_version.h`** (not in git) holds the version the script built; `-TestRollback` adds
    `CTEK_TEST_ROLLBACK`. A build by plain arduino-cli says what's in it, or `unknown`.
- **Pi:**
  - **Before camera tests, `apt` or `daemon-reload`:** stop `pi-camera-stream` first, or the
    watchdog can reset the Pi (`docs/raspberry-pi.md` "Known issues").
  - **libcamera tuning changes:** a modified tuning is read once per process, so test each
    setting in a fresh one.
- **`pkill -f <pattern>` over SSH:** can kill its own shell, so check afterwards.
- **GC0308 registers (page 0):**
  - **Auto exposure:** 0xD2 bit 7 (0x90 on, 0x10 off).
  - **Exposure:** 0x03/0x04.
  - **Gain:** 0x50.
  - **Green pre-gain:** 0x53/0x56, set to 0x90.

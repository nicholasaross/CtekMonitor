/*
  ESP32-S3 camera watching a CTEK MXS 5.0 charger: reads its LEDs on the device and serves the
  readings, pictures on demand, and an MJPEG stream.

    http://ctek-esp32:8000/              the charger: a picture with the LED readings drawn on it
    http://ctek-esp32:8000/status        the current reading as JSON (step, program, power, error)
    http://ctek-esp32:8000/events        live readings: Server-Sent Events, one per change
    http://ctek-esp32:8000/history       the last 100 changes as JSON
    http://ctek-esp32:8000/charges       every charge in the card's log, its stages and their lengths
    http://ctek-esp32:8000/charges.json  the same, summed up: each step's lengths and the current charge
    http://ctek-esp32:8000/layout        where each LED is in the picture, as JSON
    http://ctek-esp32:8000/calibrate     GET: find the LEDs and show the result; POST: and save it
    http://ctek-esp32:8000/update?key=K  POST a firmware .bin to install it (key in secrets.h)
    http://ctek-esp32:8000/update/...    the same in pieces, for a poor link: begin, piece, status,
                                         commit, abort (ctek_upload.h; tools/esp32-ota.ps1 uses them)
    http://ctek-esp32:8000/version       which firmware this is, and whether it's on probation
    http://ctek-esp32:8000/live          web page with the live stream
    http://ctek-esp32:8000/stream.mjpg   raw MJPEG stream (VLC, Home Assistant, etc.)
    http://ctek-esp32:8000/snapshot.jpg  a fresh single frame as a JPEG
    http://ctek-esp32:8000/panel.rgb565?w=320&h=159[&green=90][&level=0]
                                         the LEDs alone, turned level and ringed, for the CYD display

  JPEGs are only encoded while a picture or stream is wanted; the LEDs are read from every raw
  frame (ctek_leds.cpp). Started as the counterpart of pi-camera-stream.py (same port, picture
  size and frame rate) so the two cameras could be compared.

  If the camera sensor has its own JPEG encoder (OV2640, OV3660, OV5640) it is
  used. Otherwise (e.g. this board's GC0308) the sensor sends raw YUV422 frames and the ESP32
  compresses them with Espressif's SIMD-optimised esp_new_jpeg encoder.

  Board: Freenove ESP32-S3-WROOM (FNK0085), ESP32-S3-WROOM-1 module with 8 MB
  octal PSRAM, camera wired to the ESP32-S3-EYE pin map. README.md has the build
  and flash commands.
*/
#include <Arduino.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <SD_MMC.h>
#include <ff.h>       // FatFs itself, for listing the pictures in one pass (handleSnapsList)
#include <Update.h>
#include <WiFi.h>
#include <esp_camera.h>
#include <esp_heap_caps.h>
#include <esp_jpeg_enc.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <mbedtls/base64.h>
#include <time.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

#include "ctek_charges.h"
#include "ctek_leds.h"
#include "ctek_panel.h"
#include "ctek_upload.h"

static_assert(ctek::kPanelLeds == ctek::kLeds, "ctek_panel.h and ctek_leds.h disagree on the number of LEDs");

#if __has_include("secrets.h")
#include "secrets.h"  // WIFI_SSID, WIFI_PASSWORD and OTA_KEY; not in git
#else
#error "Copy secrets.h.example to secrets.h and fill in the WiFi name and password"
#endif
#if __has_include("fw_version.h")
#include "fw_version.h"   // FW_VERSION, the git commit built: written by tools/esp32-ota.ps1, not in git
#endif
#ifndef FW_VERSION
#define FW_VERSION "unknown"
#endif

// ---- Settings (the Pi's equivalents are in pi-camera-stream.service) ----
static const char *HOSTNAME = "ctek-esp32";
static const uint16_t PORT = 8000;
static const int FPS = 10;                             // the Pi streams at 10 fps
static const framesize_t FRAME_SIZE = FRAMESIZE_VGA;  // 640x480, as on the Pi
// ESP32 encoder, 1-100: higher is better and bigger. 50 gives ~22 KB frames, close to
// the Pi's ~20 KB. lwIP's ~5.7 KB TCP send buffer limits each viewer to ~150-190 KB/s
// over this mesh WiFi (~30 ms round trip), so a viewer gets ~8 fps at 50; frames of
// ~16 KB would reach 10 fps.
static const int ENCODER_QUALITY = 50;
static const int SENSOR_JPEG_QUALITY = 10;             // sensors with their own encoder, 0-63: lower is better
// GC0308 green pre-gain (registers 0x53 and 0x56; 0x80 = x1). At x1 this module renders white
// paper magenta, its green ~13% short, and auto white balance doesn't correct it; 0x90 (x1.125)
// makes it neutral. See the README's white card results.
static const int GC0308_GREEN_GAIN = 0x90;
static const int MAX_CONNECTIONS = 8;                  // open HTTP connections, streams and event feeds included
static const uint32_t JPEG_ON_DEMAND_MS = 3000;        // keep encoding this long after a picture is asked for
static const int HISTORY_SIZE = 100;                   // LED changes kept for /history
static const uint32_t EVENTS_PING_MS = 15000;          // keep-alive comment on /events when nothing changes
static const char *TIME_ZONE = "GMT0BST,M3.5.0/1,M10.5.0";  // UK time, for timestamps
static const uint32_t STATUS_LOG_EVERY_MS = 600000;    // a status line to the microSD card every 10 minutes
// microSD card, 1-bit SD/MMC mode: the Freenove ESP32-S3-WROOM's slot.
static const int SD_PIN_CLK = 39;
static const int SD_PIN_CMD = 38;
static const int SD_PIN_D0 = 40;
static const uint32_t FRAME_WAIT_MS = 5000;            // give up on a client if no frame arrives for this long
static const uint32_t WIFI_RESTART_MS = 120000;        // restart if WiFi stays down this long
static const int CAMERA_FAILS_RESTART = 20;            // restart after this many failed captures in a row
static const uint32_t STATS_EVERY_MS = 10000;          // how often to log fps, frame size and memory
// Viewers' tasks outrank encoding. They mostly wait for TCP ACKs, but with lwIP's
// small (~5.7 KB) send buffer they need to refill it promptly when one arrives.
static const UBaseType_t CAPTURE_PRIORITY = 1;
static const UBaseType_t CONNECTION_PRIORITY = 3;

// ---- Camera pins: ESP32-S3-EYE map, used by the Freenove ESP32-S3-WROOM ----
static const int CAM_PIN_PWDN = -1;
static const int CAM_PIN_RESET = -1;
static const int CAM_PIN_XCLK = 15;
static const int CAM_PIN_SIOD = 4;
static const int CAM_PIN_SIOC = 5;
static const int CAM_PIN_D7 = 16;  // Y9
static const int CAM_PIN_D6 = 17;  // Y8
static const int CAM_PIN_D5 = 18;  // Y7
static const int CAM_PIN_D4 = 12;  // Y6
static const int CAM_PIN_D3 = 10;  // Y5
static const int CAM_PIN_D2 = 8;   // Y4
static const int CAM_PIN_D1 = 9;   // Y3
static const int CAM_PIN_D0 = 11;  // Y2
static const int CAM_PIN_VSYNC = 6;
static const int CAM_PIN_HREF = 7;
static const int CAM_PIN_PCLK = 13;

#define LOG(fmt, ...) Serial.printf("[%9.3f] " fmt "\n", millis() / 1000.0, ##__VA_ARGS__)

// One JPEG frame, copied out of the camera driver's buffer into PSRAM so the
// driver can reuse its buffer while viewers are still sending this frame.
struct Frame {
  uint8_t *data = nullptr;
  size_t len = 0;
  uint32_t seq = 0;
  uint32_t capturedMs = 0;
  ~Frame() { heap_caps_free(data); }
};
using FramePtr = std::shared_ptr<const Frame>;

// An HTTP request's first line and Content-Length; any body is left unread on the connection.
struct Request {
  String method, path, query;
  size_t contentLength = 0;
};

// The most recent frame, and a condition that wakes waiting viewers when it
// changes (the same design as StreamingOutput in pi-camera-stream.py).
static std::mutex frameMutex;
static std::condition_variable frameCond;
static FramePtr latestFrame;

static std::atomic<int> openConnections{0};
static std::atomic<int> streamClients{0};
static std::atomic<uint32_t> statFrames{0};
static std::atomic<uint32_t> statBytes{0};
static std::atomic<uint32_t> statEncodeUs{0};

static std::atomic<uint32_t> statLedSamples{0};
static std::atomic<int> eventClients{0};
static std::atomic<uint32_t> jpegWantedUntil{0};       // millis() until which to encode JPEGs
static std::atomic<bool> otaInProgress{false};         // the capture task idles during an update

// LED reader state, shared by the capture task (which samples) and HTTP tasks (which report).
static std::mutex ledMutex;
static std::condition_variable ledCond;               // wakes /events feeds on a change
static ctek::Reader ledReader;
static uint32_t ledSeq = 0;                            // bumps on every change of reading or layout
static time_t ledChangedAt = 0;                        // when the reading last changed (0: clock not set)
struct LedEvent {
  char json[320];
};
static LedEvent *history = nullptr;                    // ring buffer of changes, in PSRAM
static int historyCount = 0, historyNext = 0;

// LED discovery: the capture task copies one raw frame here when asked.
static std::mutex calibrateMutex;
static uint8_t *rawCopy = nullptr;
static std::atomic<bool> rawRequested{false};
static std::atomic<uint32_t> rawSeq{0};
static std::atomic<bool> calibrating{false};           // LED sampling pauses while discovery runs
static Preferences prefs;

// microSD card: a log of changes (with a picture of each) and of status every 10 minutes.
static bool sdOk = false;
static std::mutex sdMutex;
static std::atomic<uint32_t> sdUsedMb{0}, sdSizeMb{0};
static const char *CHANGES_LOG = "/ctek/changes.jsonl";
static const char *STATUS_LOG = "/ctek/status.jsonl";
static const char *SNAPS_DIR = "/ctek/snaps";

static WiFiServer server(PORT);
static char page[1024];                                // the /live page
static int frameWidth = 0, frameHeight = 0;
static const char *sensorName = "unknown";

// Used only when the sensor can't make JPEGs itself.
static bool encodeOnEsp32 = false;
static jpeg_enc_handle_t encoder = nullptr;
static uint8_t *encodeOut = nullptr;     // encoder output, sized for the worst case
static size_t encodeOutSize = 0;
static uint8_t *alignedIn = nullptr;     // 16-byte aligned copy of a frame, if the driver's isn't aligned
static size_t alignedInSize = 0;

// ---------------------------------------------------------------- camera ---

static esp_err_t initCamera(pixformat_t format) {
  camera_config_t c = {};
  c.pin_pwdn = CAM_PIN_PWDN;
  c.pin_reset = CAM_PIN_RESET;
  c.pin_xclk = CAM_PIN_XCLK;
  c.pin_sccb_sda = CAM_PIN_SIOD;
  c.pin_sccb_scl = CAM_PIN_SIOC;
  c.pin_d7 = CAM_PIN_D7;
  c.pin_d6 = CAM_PIN_D6;
  c.pin_d5 = CAM_PIN_D5;
  c.pin_d4 = CAM_PIN_D4;
  c.pin_d3 = CAM_PIN_D3;
  c.pin_d2 = CAM_PIN_D2;
  c.pin_d1 = CAM_PIN_D1;
  c.pin_d0 = CAM_PIN_D0;
  c.pin_vsync = CAM_PIN_VSYNC;
  c.pin_href = CAM_PIN_HREF;
  c.pin_pclk = CAM_PIN_PCLK;
  c.xclk_freq_hz = 20000000;
  c.ledc_timer = LEDC_TIMER_0;
  c.ledc_channel = LEDC_CHANNEL_0;
  c.pixel_format = format;
  c.frame_size = FRAME_SIZE;
  c.jpeg_quality = SENSOR_JPEG_QUALITY;
  c.fb_count = 2;                     // capture the next frame while one is being processed
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;   // always hand out the newest frame
  return esp_camera_init(&c);
}

static bool startEncoder() {
  jpeg_enc_config_t cfg = DEFAULT_JPEG_ENC_CONFIG();
  cfg.width = frameWidth;
  cfg.height = frameHeight;
  cfg.src_type = JPEG_PIXEL_FORMAT_YCbYCr;  // the camera driver's YUV422 byte order
  cfg.subsampling = JPEG_SUBSAMPLE_420;     // as most MJPEG streams, the Pi's included
  cfg.quality = ENCODER_QUALITY;
  // No helper task: measured on this board it was slower (99 ms vs 83 ms per frame)
  // and used ~130 KB of internal RAM.
  cfg.task_enable = false;
  jpeg_error_t err = jpeg_enc_open(&cfg, &encoder);
  if (err != JPEG_ERR_OK) {
    LOG("JPEG encoder failed to start (%d)", err);
    return false;
  }
  encodeOutSize = frameWidth * frameHeight;  // far more than any frame at sane quality
  encodeOut = static_cast<uint8_t *>(heap_caps_malloc(encodeOutSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  return encodeOut != nullptr;
}

static bool startCamera() {
  esp_err_t err = initCamera(PIXFORMAT_JPEG);
  if (err == ESP_ERR_NOT_SUPPORTED) {
    LOG("Sensor has no JPEG encoder: using YUV422 and encoding on the ESP32");
    esp_camera_deinit();
    encodeOnEsp32 = true;
    err = initCamera(PIXFORMAT_YUV422);
  }
  if (err != ESP_OK) {
    LOG("Camera init failed: 0x%x (%s)", err, esp_err_to_name(err));
    return false;
  }

  sensor_t *s = esp_camera_sensor_get();
  camera_sensor_info_t *info = esp_camera_sensor_get_info(&s->id);
  if (info) sensorName = info->name;
  LOG("Camera sensor: %s (PID 0x%04x)", sensorName, s->id.PID);
  // Per-sensor settings: orientation for this board's camera mounting, and the GC0308's
  // green pre-gain.
  if (s->id.PID == OV2640_PID) {
    s->set_vflip(s, 1);
    s->set_hmirror(s, 1);
  } else if (s->id.PID == OV3660_PID) {
    s->set_vflip(s, 0);
    s->set_hmirror(s, 1);
  } else if (s->id.PID == GC0308_PID) {
    s->set_reg(s, 0xfe, 0xff, 0x00);  // register page 0
    s->set_reg(s, 0x53, 0xff, GC0308_GREEN_GAIN);
    s->set_reg(s, 0x56, 0xff, GC0308_GREEN_GAIN);
  }
  frameWidth = resolution[FRAME_SIZE].width;
  frameHeight = resolution[FRAME_SIZE].height;
  if (encodeOnEsp32 && !startEncoder()) return false;
  return true;
}

// GC0308 registers (page 0), for exposure control and the serial commands. Raw register access
// doesn't select the page, so select page 0 first.
static int readReg(sensor_t *s, int reg) {
  s->set_reg(s, 0xfe, 0xff, 0x00);
  return s->get_reg(s, reg, 0xff);
}

static void writeReg(sensor_t *s, int reg, int value) {
  s->set_reg(s, 0xfe, 0xff, 0x00);
  s->set_reg(s, reg, 0xff, value);
}

// Brightness statistics of one raw frame, measured when the serial "y" command asks.
struct LumaStats {
  float mean = 0, saturatedPct = 0;
  int p50 = 0, p99 = 0, max = 0;
  // Optional region: mean and max luma, mean chroma (Cb, Cr; 0 = grey).
  int roiX = 0, roiY = 0, roiW = 0, roiH = 0;
  float roiMean = 0, roiCb = 0, roiCr = 0;
  int roiMax = 0;
};
static int lumaRoi[4];  // x, y, w, h of the region to measure; w = 0 for none
static std::atomic<bool> lumaRequested{false};
static std::atomic<uint32_t> lumaCount{0};
static std::mutex lumaMutex;
static LumaStats lumaStats;

// Luma (Y) histogram of a YUV422 (Y Cb Y Cr) frame, sampling every 4th pixel.
static void measureLuma(const camera_fb_t *fb) {
  static uint32_t hist[256];
  memset(hist, 0, sizeof hist);
  uint32_t n = 0;
  for (size_t i = 0; i + 8 <= fb->len; i += 8, n++) hist[fb->buf[i]]++;
  LumaStats st;
  uint64_t sum = 0;
  uint32_t seen = 0, saturated = 0;
  st.p50 = st.p99 = -1;
  for (int v = 0; v < 256; v++) {
    sum += (uint64_t)v * hist[v];
    seen += hist[v];
    if (v >= 240) saturated += hist[v];
    if (hist[v]) st.max = v;
    if (st.p50 < 0 && seen * 2 >= n) st.p50 = v;
    if (st.p99 < 0 && seen * 100 >= n * 99) st.p99 = v;
  }
  st.mean = n ? (float)sum / n : 0;
  st.saturatedPct = n ? 100.0f * saturated / n : 0;

  const int w = fb->width, h = fb->height;
  st.roiX = constrain(lumaRoi[0], 0, w - 1);
  st.roiY = constrain(lumaRoi[1], 0, h - 1);
  st.roiW = constrain(lumaRoi[2], 0, w - st.roiX);
  st.roiH = constrain(lumaRoi[3], 0, h - st.roiY);
  if (st.roiW > 0 && st.roiH > 0) {
    uint32_t ySum = 0, cnt = 0;
    int32_t cbSum = 0, crSum = 0;
    for (int row = st.roiY; row < st.roiY + st.roiH; row++) {
      for (int x = st.roiX; x < st.roiX + st.roiW; x++) {
        const uint8_t *px = fb->buf + ((size_t)row * w + x) * 2;
        const uint8_t *pair = fb->buf + ((size_t)row * w + (x & ~1)) * 2;  // Y0 Cb Y1 Cr
        ySum += px[0];
        st.roiMax = max(st.roiMax, (int)px[0]);
        cbSum += pair[1] - 128;
        crSum += pair[3] - 128;
        cnt++;
      }
    }
    st.roiMean = (float)ySum / cnt;
    st.roiCb = (float)cbSum / cnt;
    st.roiCr = (float)crSum / cnt;
  }
  std::lock_guard<std::mutex> lock(lumaMutex);
  lumaStats = st;
  lumaCount++;
}

// Turns a camera frame into a heap-allocated JPEG frame (nullptr on failure).
static std::shared_ptr<Frame> toJpegFrame(const camera_fb_t *fb) {
  const uint8_t *jpeg = fb->buf;
  size_t len = fb->len;
  if (encodeOnEsp32) {
    const int64_t t0 = esp_timer_get_time();
    const uint8_t *in = fb->buf;
    if (reinterpret_cast<uintptr_t>(in) % 16 != 0) {  // the encoder needs 16-byte aligned input
      if (alignedInSize < fb->len) {
        jpeg_free_align(alignedIn);
        alignedIn = static_cast<uint8_t *>(jpeg_calloc_align(fb->len, 16));
        alignedInSize = alignedIn ? fb->len : 0;
        if (!alignedIn) return nullptr;
      }
      memcpy(alignedIn, fb->buf, fb->len);
      in = alignedIn;
    }
    int outLen = 0;
    jpeg_error_t err = jpeg_enc_process(encoder, in, fb->len, encodeOut, encodeOutSize, &outLen);
    if (err != JPEG_ERR_OK) {
      LOG("JPEG encode failed (%d)", err);
      return nullptr;
    }
    statEncodeUs += esp_timer_get_time() - t0;
    jpeg = encodeOut;
    len = outLen;
  }
  auto frame = std::make_shared<Frame>();
  frame->data = static_cast<uint8_t *>(heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!frame->data) {
    LOG("Out of PSRAM for a %u-byte frame", (unsigned)len);
    return nullptr;
  }
  memcpy(frame->data, jpeg, len);
  frame->len = len;
  return frame;
}

// ------------------------------------------------------------ LED reader ---

static bool clockSet() { return time(nullptr) > 1700000000; }

// ISO 8601 local time with offset, e.g. 2026-12-12T09:30:00+00:00; empty if the clock isn't set.
static void isoTime(time_t t, char *out, size_t n) {
  out[0] = 0;
  if (t < 1700000000 || n < 26) return;
  struct tm tm;
  localtime_r(&t, &tm);
  size_t len = strftime(out, n, "%Y-%m-%dT%H:%M:%S%z", &tm);   // ...+0000
  if (len == 24) {                                              // -> ...+00:00
    out[25] = 0;
    out[24] = out[23];
    out[23] = out[22];
    out[22] = ':';
  }
}

static const char *stateName(ctek::State s) { return s == ctek::kOn ? "on" : s == ctek::kBlinking ? "blinking" : "off"; }

// The current reading as JSON; call with ledMutex held. full adds peaks, layout and WiFi details.
static int readingJson(char *out, size_t n, bool full) {
  const ctek::Reading &r = ledReader.reading();
  char mode[48], codes[ctek::kLeds + 1], now[32], since[32];
  r.mode(mode, sizeof mode);
  r.ledCodes(codes);
  isoTime(time(nullptr), now, sizeof now);
  isoTime(ledChangedAt, since, sizeof since);
  int len = snprintf(out, n,
                     "{\"seq\":%u,\"time\":\"%s\",\"uptime\":%u,\"valid\":%s,\"step\":%d,\"stage\":\"%s\","
                     "\"mode\":\"%s\",\"power\":\"%s\",\"error\":\"%s\",\"leds\":\"%s\",\"since\":\"%s\"",
                     (unsigned)ledSeq, now, (unsigned)(millis() / 1000), r.valid ? "true" : "false", r.step,
                     r.stage(), mode, stateName(r.leds[ctek::kPower]), stateName(r.leds[ctek::kError]), codes, since);
  if (full && len < (int)n) {
    const ctek::Layout &l = ledReader.layout();
    char cal[32];
    isoTime(l.calibratedAt, cal, sizeof cal);
    len += snprintf(out + len, n - len, ",\"peaks\":[");
    for (int i = 0; i < ctek::kLeds && len < (int)n; i++) len += snprintf(out + len, n - len, "%s%d", i ? "," : "", r.peaks[i]);
    if (len < (int)n)
      len += snprintf(out + len, n - len,
                      "],\"background\":%u,\"threshold\":%u,\"dim_threshold\":%u,\"exposure\":%u,\"layout\":\"%s\","
                      "\"calibrated\":\"%s\",\"rssi\":%d,\"free_ram_kb\":%u,\"viewers\":%d,\"event_clients\":%d,"
                      "\"sd\":%s,\"sd_used_mb\":%u,\"sd_size_mb\":%u",
                      r.background, l.threshold, l.dimThreshold, l.exposure, l.matched ? "discovered" : "default", cal,
                      WiFi.RSSI(),
                      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), streamClients.load(),
                      eventClients.load(), sdOk ? "true" : "false", (unsigned)sdUsedMb.load(),
                      (unsigned)sdSizeMb.load());
  }
  if (len < (int)n) len += snprintf(out + len, n - len, "}");
  return std::min(len, (int)n - 1);
}

// ---------------------------------------------------------------- microSD ---

static void startSd() {
  SD_MMC.setPins(SD_PIN_CLK, SD_PIN_CMD, SD_PIN_D0);
  // 1-bit mode; never format: a card that won't mount is left alone.
  if (!SD_MMC.begin("/sdcard", true, false, SDMMC_FREQ_DEFAULT, 5)) {
    LOG("microSD: no card, or it can't be read (needs FAT); logging to the card is off");
    return;
  }
  SD_MMC.mkdir("/ctek");
  SD_MMC.mkdir(SNAPS_DIR);
  sdSizeMb = SD_MMC.cardSize() / (1024 * 1024);
  sdUsedMb = SD_MMC.usedBytes() / (1024 * 1024);
  sdOk = true;
  LOG("microSD: %u MB card, %u MB used", (unsigned)sdSizeMb.load(), (unsigned)sdUsedMb.load());
}

// Appends a line to a log on the card; sdMutex held.
static void appendLine(const char *path, const char *line) {
  File f = SD_MMC.open(path, FILE_APPEND);
  if (!f) return;
  f.print(line);
  f.print('\n');
  f.close();
}

static void sdAppend(const char *path, const char *line) {
  if (!sdOk) return;
  std::lock_guard<std::mutex> lock(sdMutex);
  appendLine(path, line);
}

// Saves a JPEG to the card as /ctek/snaps/YYYYMMDD-HHMMSS.jpg (or up<uptime>.jpg before the
// clock is set), adding -2, -3, ... if that name is taken: two changes in one second, or the up
// names again after a restart. Returns the file name, or "" if not saved.
static String saveSnapshot(const Frame &frame) {
  if (!sdOk) return String();
  char base[32], name[40];
  const time_t now = time(nullptr);
  if (clockSet()) {
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(base, sizeof base, "%Y%m%d-%H%M%S", &tm);
  } else {
    snprintf(base, sizeof base, "up%08u", (unsigned)(millis() / 1000));
  }
  std::lock_guard<std::mutex> lock(sdMutex);
  snprintf(name, sizeof name, "%s.jpg", base);
  for (int k = 2; k < 1000 && SD_MMC.exists(String(SNAPS_DIR) + "/" + name); k++)
    snprintf(name, sizeof name, "%s-%d.jpg", base, k);
  File f = SD_MMC.open(String(SNAPS_DIR) + "/" + name, FILE_WRITE);
  if (!f) return String();
  const bool ok = f.write(frame.data, frame.len) == frame.len;
  f.close();
  return ok ? String(name) : String();
}

// Records a change of reading: bumps ledSeq, keeps it in the history, logs it, and copies its
// JSON to out for the microSD log. ledMutex held.
static void recordChange(char *out, size_t n) {
  ledSeq++;
  if (clockSet()) ledChangedAt = time(nullptr);
  readingJson(out, n, false);
  if (history) {
    strlcpy(history[historyNext].json, out, sizeof history[historyNext].json);
    historyNext = (historyNext + 1) % HISTORY_SIZE;
    if (historyCount < HISTORY_SIZE) historyCount++;
  }
  const ctek::Reading &r = ledReader.reading();
  char mode[48], codes[ctek::kLeds + 1];
  r.mode(mode, sizeof mode);
  r.ledCodes(codes);
  LOG("LEDs: step %d/8 %s, mode %s, power %s, error %s (%s)", r.step, r.stage(), mode,
      stateName(r.leds[ctek::kPower]), stateName(r.leds[ctek::kError]), codes);
}

// Pictures to the card: one at once for a change of step, power, error light or program, but at
// most one a minute for other changes, such as a light flickering between lit and blinking. On
// 2026-12-12 a flickering step 7 saved 557 pictures in 44 minutes. Every change is still logged.
// A change straight back to the state before the last picture, within the minute, is flicker
// too: on 2026-12-16 the power light read blinking and off by turns, and saved a picture at each
// of 1,402 changes in 80 minutes (the reader holds a slow blink now; see Reader::kBlinkHold).
static const uint32_t PICTURE_MIN_GAP_MS = 60000;
static char lastPictureKey[ctek::kLeds + 4] = "";
static char previousPictureKey[ctek::kLeds + 4] = "";   // the one before lastPictureKey
static uint32_t lastPictureMs = 0;

static bool pictureWanted(const ctek::Reading &r) {   // ledMutex held
  char key[ctek::kLeds + 4];
  r.ledCodes(key);
  for (int i = 0; i < ctek::kLeds; i++) {
    if (key[i] == 'b') key[i] = '1';                    // lit or blinking: not a new picture
    if (i >= ctek::kStep1 && i <= ctek::kStep8) key[i] = '-';   // the step number stands for them
  }
  snprintf(key + ctek::kLeds, 4, "%d", r.step);
  const uint32_t now = millis();
  const bool same = strcmp(key, lastPictureKey) == 0, back = strcmp(key, previousPictureKey) == 0;
  if ((same || back) && lastPictureMs && now - lastPictureMs < PICTURE_MIN_GAP_MS) return false;
  if (!same) {
    strlcpy(previousPictureKey, lastPictureKey, sizeof previousPictureKey);
    strlcpy(lastPictureKey, key, sizeof lastPictureKey);
  }
  lastPictureMs = now;
  return true;
}

// Called by the capture task for every raw frame. Returns true if the reading changed; picture
// says whether to save a picture of it to the card.
static bool sampleLeds(const camera_fb_t *fb, bool &picture) {
  picture = false;
  if (rawRequested.load() && rawCopy) {   // a copy for discovery
    memcpy(rawCopy, fb->buf, std::min(fb->len, (size_t)frameWidth * frameHeight * 2));
    rawRequested = false;
    rawSeq++;
  }
  if (calibrating) return false;          // exposure is being changed: readings would be wrong
  const ctek::Yuv422 f = {fb->buf, (int)fb->width, (int)fb->height};
  bool changed;
  char json[sizeof(LedEvent::json)];
  {
    std::lock_guard<std::mutex> lock(ledMutex);
    changed = ledReader.sample(f) && ledReader.reading().valid;
    if (changed) {
      recordChange(json, sizeof json);
      picture = sdOk && pictureWanted(ledReader.reading());
    }
  }
  statLedSamples++;
  if (changed) {
    ledCond.notify_all();
    sdAppend(CHANGES_LOG, json);
  }
  return changed;
}

static void saveLayout(const ctek::Layout &l) {
  prefs.begin("ctek", false);
  prefs.putBytes("layout", &l, sizeof l);
  prefs.end();
}

static bool loadLayout(ctek::Layout &l) {
  if (!prefs.begin("ctek", true)) return false;   // namespace not created yet
  ctek::Layout tmp;
  bool ok = prefs.getBytesLength("layout") == sizeof tmp && prefs.getBytes("layout", &tmp, sizeof tmp) == sizeof tmp &&
            (tmp.version == 2 || tmp.version == 3);
  prefs.end();
  if (ok && tmp.version == 2) {   // dimThreshold was a padding byte then: whatever it held means nothing
    tmp.dimThreshold = 0;
    tmp.version = 3;
  }
  if (ok) l = tmp;
  return ok;
}

static bool isGc0308() {
  sensor_t *s = esp_camera_sensor_get();
  return s && s->id.PID == GC0308_PID;
}

// Auto exposure (layout exposure 0), or the layout's fixed exposure and gain. GC0308 only: its
// auto exposure is switched by bit 7 of register 0xD2 (see the README's manual exposure notes).
static void applyExposure(const ctek::Layout &l) {
  if (!isGc0308()) return;
  sensor_t *s = esp_camera_sensor_get();
  if (l.exposure == 0) {
    writeReg(s, 0xd2, 0x90);
    return;
  }
  writeReg(s, 0xd2, 0x10);
  writeReg(s, 0x03, (l.exposure >> 8) & 0x0f);
  writeReg(s, 0x04, l.exposure & 0xff);
  writeReg(s, 0x50, l.gain);
}

// Copies the next raw frame into rawCopy. False if none arrives within 3 s.
static bool grabRawFrame() {
  if (!rawCopy) rawCopy = static_cast<uint8_t *>(heap_caps_malloc((size_t)frameWidth * frameHeight * 2, MALLOC_CAP_SPIRAM));
  if (!rawCopy) return false;
  const uint32_t before = rawSeq.load(), start = millis();
  rawRequested = true;
  while (rawSeq.load() == before && millis() - start < 3000) delay(10);
  if (rawSeq.load() != before) return true;
  rawRequested = false;
  return false;
}

// Brightest unlit and dimmest lit LED in rawCopy, at the discovered positions.
static void litUnlitPeaks(const ctek::Discovery &d, int &litMin, int &unlitMax) {
  const ctek::Yuv422 f = {rawCopy, frameWidth, frameHeight};
  litMin = 999;
  unlitMax = 0;
  for (int i = 0; i < ctek::kLeds; i++) {
    const int x = lroundf(d.layout.x[i]), y = lroundf(d.layout.y[i]);
    if (x < 0 || y < 0 || x >= frameWidth || y >= frameHeight) continue;
    const int p = ctek::peakAt(f, x, y, d.layout.radius);
    if (d.lit[i]) litMin = std::min(litMin, p);
    else unlitMax = std::max(unlitMax, p);
  }
}

// Brightness tuning: with the positions found, tries fixed exposures and keeps the one that best
// separates lit LEDs from unlit ones (whose glow comes from lit neighbours), if it beats auto
// exposure by a clear margin. Sets the layout's exposure, gain and threshold.
//
// Only when step 7 is lit: it's the dimmest LED (yellow-green, unsaturated under auto exposure),
// and at a shorter exposure its brightness relative to the others is unknown until measured. Tuned
// without it, the threshold could land above it, and Float would read as step 6.
//
// The LEDs are pulsed, so a short exposure catches a varying share of each pulse: each exposure
// is judged on several frames, by the dimmest lit and brightest unlit reading among them. Judged on
// one frame on 2026-12-12, 64 lines was chosen, and step 7 then read 114-204 against a threshold of
// 137, flipping between lit and blinking every few seconds.
//
// Steps 7 and 8 get their own threshold (dimThreshold), set from a longer look at the chosen
// exposure: halfway between step 7's dimmest reading and the brightest unlit glow. The others keep
// the threshold set from the dimmest lit LED, which is conservative for the error light, never yet
// seen lit. On 2026-12-12, 8 frames saw step 7 at 212 at worst, but a minute of readings saw 192,
// 18 above that threshold.
static const int kTrialFrames = 8;
static const int kConfirmFrames = 30;   // ~3 s at the chosen exposure, for steps 7 and 8's threshold
struct ExposureTrial {
  uint16_t exposure;
  int litMin, unlitMax;
};
static ExposureTrial exposureTrials[9];
static int exposureTrialCount = 0;
static const char *tuningResult = "";
static int confirmStep7Min = -1, confirmUnlitMax = -1;   // from the longer look; -1 if none

// Peak brightness at one LED's discovered position in rawCopy.
static int ledPeak(const ctek::Discovery &d, int i) {
  const int x = lroundf(d.layout.x[i]), y = lroundf(d.layout.y[i]);
  if (x < 0 || y < 0 || x >= frameWidth || y >= frameHeight) return 0;
  return ctek::peakAt({rawCopy, frameWidth, frameHeight}, x, y, d.layout.radius);
}

static void tuneExposure(ctek::Discovery &d) {
  exposureTrialCount = 0;
  confirmStep7Min = confirmUnlitMax = -1;
  d.layout.dimThreshold = 0;
  int aeLit, aeUnlit;
  litUnlitPeaks(d, aeLit, aeUnlit);                       // rawCopy is still the auto-exposure frame
  exposureTrials[exposureTrialCount++] = {0, aeLit, aeUnlit};
  int bestMargin = aeLit - aeUnlit, bestLit = aeLit, bestUnlit = aeUnlit;
  uint16_t bestExposure = 0;
  if (!isGc0308()) {
    tuningResult = "skipped: not a GC0308 sensor";
    return;
  }
  if (!d.lit[ctek::kStep7]) {
    tuningResult = "skipped: step 7 isn't lit, so its brightness can't be checked; run again in Float";
    d.layout.exposure = 0;
    LOG("Brightness tuning %s (threshold %u)", tuningResult, d.layout.threshold);
    return;
  }
  static const uint16_t candidates[] = {4, 8, 16, 32, 64, 128, 256, 512};
  ctek::Layout trial = d.layout;
  trial.gain = 0x14;   // the sensor's default global gain
  for (uint16_t e : candidates) {
    trial.exposure = e;
    applyExposure(trial);
    delay(350);        // a new exposure applies from the next frame; skip a couple
    int lit = 999, unlit = 0, frames = 0;
    for (; frames < kTrialFrames && grabRawFrame(); frames++) {
      int l, u;
      litUnlitPeaks(d, l, u);
      lit = std::min(lit, l);
      unlit = std::max(unlit, u);
    }
    if (frames < kTrialFrames) break;
    exposureTrials[exposureTrialCount++] = {e, lit, unlit};
    if (lit >= 150 && lit - unlit > bestMargin + 10) {
      bestMargin = lit - unlit;
      bestLit = lit;
      bestUnlit = unlit;
      bestExposure = e;
    }
  }
  d.layout.gain = 0x14;
  d.layout.exposure = bestExposure;
  if (bestExposure) d.layout.threshold = std::min(250, (int)lroundf(bestUnlit + 0.6f * (bestLit - bestUnlit)));
  if (bestExposure) {   // the longer look, for steps 7 and 8
    trial.exposure = bestExposure;
    applyExposure(trial);
    delay(350);
    int step7 = 999, unlit = 0, frames = 0;
    for (; frames < kConfirmFrames && grabRawFrame(); frames++) {
      int l, u;
      litUnlitPeaks(d, l, u);
      unlit = std::max(unlit, u);
      step7 = std::min(step7, ledPeak(d, ctek::kStep7));
    }
    if (frames == kConfirmFrames) {
      confirmStep7Min = step7;
      confirmUnlitMax = unlit;
      const int dim = (int)lroundf(unlit + 0.5f * (step7 - unlit));
      if (step7 >= unlit + 20 && dim < d.layout.threshold) d.layout.dimThreshold = dim;
    }
  }
  tuningResult = bestExposure ? "fixed exposure chosen" : "auto exposure kept";
  LOG("Brightness tuning: %s (lit LEDs >= %d, unlit <= %d, threshold %u; over %d frames step 7 >= %d, unlit <= %d, "
      "steps 7-8 threshold %u)",
      tuningResult, bestLit, bestUnlit, d.layout.threshold, kConfirmFrames, confirmStep7Min, confirmUnlitMax,
      d.layout.dimThreshold);
}

// Finds the LEDs in a fresh raw frame (under auto exposure), then tunes the brightness. Saves and
// applies the layout if save and it's sound; otherwise puts the previous exposure back.
static bool runDiscovery(ctek::Discovery &d, bool save, bool &saved) {
  saved = false;
  if (!encodeOnEsp32) {
    snprintf(d.message, sizeof d.message, "needs a sensor that sends raw frames");
    return false;
  }
  ctek::Layout previous;
  {
    std::lock_guard<std::mutex> lock(ledMutex);
    previous = ledReader.layout();
  }
  calibrating = true;
  ctek::Layout autoExposure = previous;
  autoExposure.exposure = 0;
  if (previous.exposure) {
    applyExposure(autoExposure);
    delay(2500);       // auto exposure settles
  }
  const bool grabbed = grabRawFrame();
  if (grabbed) {
    d = ctek::discover({rawCopy, frameWidth, frameHeight});
    tuningResult = "not run";
    if (d.ok) tuneExposure(d);
  } else {
    snprintf(d.message, sizeof d.message, "no frame from the camera (or out of memory)");
  }
  if (save && d.ok) {
    d.layout.calibratedAt = clockSet() ? time(nullptr) : 0;
    applyExposure(d.layout);
    {
      std::lock_guard<std::mutex> lock(ledMutex);
      ledReader.setLayout(d.layout);
      ledSeq++;
    }
    ledCond.notify_all();
    saveLayout(d.layout);
    saved = true;
  } else {
    applyExposure(previous);
  }
  calibrating = false;
  if (!grabbed) return false;
  LOG("LED discovery: %s; %d lit LEDs matched of %u spots, fit error %.1f px, spacing %.1f px, rotation %.1f deg, "
      "exposure %u, threshold %u, %u ms%s",
      d.message, d.layout.matched, (unsigned)d.spots.size(), d.layout.rms, d.layout.pitch, d.rotationDeg,
      d.layout.exposure, d.layout.threshold, (unsigned)d.ms, saved ? "; saved" : "");
  return true;
}

// Grabs a frame every 1/FPS seconds: reads the LEDs from it, and publishes it as latestFrame if
// anyone wants a JPEG.
static void captureTask(void *) {
  const int64_t frameUs = 1000000 / FPS;
  int64_t nextUs = esp_timer_get_time();
  int failures = 0;
  for (;;) {
    int64_t waitUs = nextUs - esp_timer_get_time();
    if (waitUs > 0) vTaskDelay(pdMS_TO_TICKS(waitUs / 1000));
    nextUs += frameUs;
    if (nextUs < esp_timer_get_time()) nextUs = esp_timer_get_time();  // fell behind: don't try to catch up
    if (otaInProgress) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }

    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
      LOG("Camera capture failed");
      if (++failures >= CAMERA_FAILS_RESTART) {
        LOG("Camera failed %d times in a row; restarting", failures);
        ESP.restart();
      }
      continue;
    }
    failures = 0;

    bool changed = false, picture = false;
    if (encodeOnEsp32) {
      if (lumaRequested.exchange(false)) measureLuma(fb);
      changed = sampleLeds(fb, picture);
    }
    const bool snapToCard = changed && picture;   // a picture of the change (see pictureWanted)
    const bool wanted = snapToCard || streamClients.load() > 0 || (int32_t)(jpegWantedUntil.load() - millis()) > 0;
    if (!wanted && encodeOnEsp32) {
      esp_camera_fb_return(fb);
      continue;
    }

    std::shared_ptr<Frame> frame = toJpegFrame(fb);
    esp_camera_fb_return(fb);
    if (!frame) continue;
    if (snapToCard) {
      String name = saveSnapshot(*frame);
      if (name.length()) LOG("Picture of the change saved to the card: %s", name.c_str());
    }

    {
      std::lock_guard<std::mutex> lock(frameMutex);
      frame->seq = latestFrame ? latestFrame->seq + 1 : 1;
      frame->capturedMs = millis();
      latestFrame = frame;
    }
    frameCond.notify_all();
    statFrames++;
    statBytes += frame->len;
  }
}

static void requestJpeg() { jpegWantedUntil = millis() + JPEG_ON_DEMAND_MS; }

static FramePtr currentFrame() {
  std::lock_guard<std::mutex> lock(frameMutex);
  return latestFrame;
}

// Waits for a frame newer than afterSeq. Returns nullptr after FRAME_WAIT_MS.
static FramePtr nextFrame(uint32_t afterSeq) {
  std::unique_lock<std::mutex> lock(frameMutex);
  bool ok = frameCond.wait_for(lock, std::chrono::milliseconds(FRAME_WAIT_MS),
                               [&] { return latestFrame && latestFrame->seq != afterSeq; });
  return ok ? latestFrame : nullptr;
}

// ------------------------------------------------------------------ HTTP ---

static bool writeAll(WiFiClient &c, const void *data, size_t len) {
  const uint8_t *p = static_cast<const uint8_t *>(data);
  while (len > 0) {
    size_t n = c.write(p, len);
    if (n == 0) return false;
    p += n;
    len -= n;
  }
  return true;
}

static const char *reasonPhrase(int code) {
  switch (code) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 411: return "Length Required";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    default: return "Error";
  }
}

static bool sendResponse(WiFiClient &c, int code, const char *type, const void *body, size_t len) {
  char head[300];
  int n = snprintf(head, sizeof head,
                   "HTTP/1.1 %d %s\r\n"
                   "Content-Type: %s\r\n"
                   "Content-Length: %u\r\n"
                   "Cache-Control: no-cache, private\r\n"
                   "Access-Control-Allow-Origin: *\r\n"
                   "Connection: close\r\n\r\n",
                   code, reasonPhrase(code), type, (unsigned)len);
  return writeAll(c, head, n) && writeAll(c, body, len);
}

static bool sendJson(WiFiClient &c, const char *json, size_t len) {
  return sendResponse(c, 200, "application/json", json, len);
}

static void sendError(WiFiClient &c, int code, const char *message) {
  char body[160];
  int n = snprintf(body, sizeof body, "<html><body><h1>%d %s</h1><p>%s</p></body></html>\n",
                   code, reasonPhrase(code), message);
  sendResponse(c, code, "text/html; charset=utf-8", body, n);
}

// Reads the request line ("GET /path?query HTTP/1.1") and the headers, keeping Content-Length.
// Leaves any body unread.
static bool readRequest(WiFiClient &c, Request &req) {
  String line;
  bool first = true;
  const uint32_t deadline = millis() + 5000;
  while (c.connected() && (int32_t)(deadline - millis()) > 0) {
    int b = c.read();
    if (b < 0) {
      delay(2);
      continue;
    }
    if (b != '\n') {
      if (b != '\r' && line.length() < 512) line += (char)b;
      continue;
    }
    if (first) {
      first = false;
      int sp1 = line.indexOf(' ');
      int sp2 = line.indexOf(' ', sp1 + 1);
      if (sp1 < 0) return false;
      req.method = line.substring(0, sp1);
      String target = line.substring(sp1 + 1, sp2 < 0 ? line.length() : sp2);
      int q = target.indexOf('?');
      req.path = q < 0 ? target : target.substring(0, q);
      req.query = q < 0 ? String() : target.substring(q + 1);
    } else if (line.length() == 0) {
      return true;   // blank line: end of headers
    } else if (line.length() > 15 && line.substring(0, 15).equalsIgnoreCase("content-length:")) {
      req.contentLength = strtoul(line.c_str() + 15, nullptr, 10);
    }
    line = "";
  }
  return false;
}

// Value of name=value in a query string ("" if absent). No URL decoding: values here are plain.
static String queryParam(const String &query, const char *name) {
  const size_t nameLen = strlen(name);
  int start = 0;
  while (start < (int)query.length()) {
    int end = query.indexOf('&', start);
    if (end < 0) end = query.length();
    if (end - start > (int)nameLen && query.substring(start, start + nameLen) == name && query[start + nameLen] == '=')
      return query.substring(start + nameLen + 1, end);
    start = end + 1;
  }
  return String();
}

static void streamTo(WiFiClient &c, const String &ip) {
  static const char head[] =
      "HTTP/1.1 200 OK\r\n"
      "Age: 0\r\n"
      "Cache-Control: no-cache, private\r\n"
      "Pragma: no-cache\r\n"
      "Connection: close\r\n"
      "Content-Type: multipart/x-mixed-replace; boundary=FRAME\r\n\r\n";
  if (!writeAll(c, head, sizeof head - 1)) return;

  int clients = ++streamClients;   // the capture task encodes while this is above 0
  LOG("%s stream started (%d viewer%s)", ip.c_str(), clients, clients == 1 ? "" : "s");
  const uint32_t startMs = millis();
  FramePtr old = currentFrame();   // may be stale: start from the next one
  uint32_t sent = 0, lastSeq = old ? old->seq : 0;
  const char *why = "disconnected";
  for (;;) {
    FramePtr f = nextFrame(lastSeq);
    if (!f) {
      why = "no frame from camera";
      break;
    }
    lastSeq = f->seq;
    char part[96];
    int n = snprintf(part, sizeof part, "--FRAME\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",
                     (unsigned)f->len);
    if (!writeAll(c, part, n) || !writeAll(c, f->data, f->len) || !writeAll(c, "\r\n", 2)) break;
    sent++;
  }
  clients = --streamClients;
  float secs = (millis() - startMs) / 1000.0f;
  LOG("%s stream ended (%s) after %.0f s, %u frames (%.1f fps); %d viewer%s left", ip.c_str(), why, secs,
      sent, secs > 0 ? sent / secs : 0.0f, clients, clients == 1 ? "" : "s");
}

// The charger page: a fresh picture with each LED's state drawn over it, updated live from
// /events. The picture refreshes every minute (or on request); readings arrive as they change.
static const char CHARGER_PAGE[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>CTEK charger</title>
<style>
body{margin:0;background:#111;color:#ddd;font-family:system-ui,sans-serif}
main{max-width:720px;margin:auto;padding:10px}
h1{font-size:1.5rem;margin:.3em 0}
#sub{color:#bbb;margin-bottom:.6em}
#wrap{position:relative;background:#000;line-height:0}
#wrap img{width:100%;height:auto;min-height:120px}
#wrap svg{position:absolute;left:0;top:0;width:100%;height:100%}
button{background:#333;color:#eee;border:1px solid #555;border-radius:4px;padding:.4em .8em;margin:.2em .3em .2em 0}
a{color:#8ab4f8}
#msg{color:#e9a23b}
#meta{color:#888;font-size:.9em}
@keyframes blink{50%{opacity:.15}}
.b{animation:blink 1s infinite}
</style></head><body><main>
<h1 id="step">Connecting&hellip;</h1>
<div id="sub"></div>
<div id="wrap"><img id="img" alt="The charger"><svg id="ov" viewBox="0 0 640 480"></svg></div>
<p><button id="pic">New picture</button><label><input type="checkbox" id="auto" checked> new picture every minute</label></p>
<p><button id="cal">Find the LEDs</button> <a href="live">Live video</a> &middot; <a href="charges">Charges</a> &middot;
<a href="history">History</a> &middot;
<a href="log">Card log</a> &middot; <a href="snaps">Card pictures</a> &middot; <a href="status">Status</a></p>
<p id="msg"></p>
<p id="meta"></p>
</main><script>
const $=id=>document.getElementById(id);
const MODES={motorcycle:'Motorcycle',car:'Car',agm:'AGM',recond:'RECOND'};
let L=null,S=null;
const colour=i=>i==0?'#ff4040':(i==1||i==8||i==9)?'#4f4':'#ffa030';
async function layout(){
  L=await (await fetch('layout')).json();
  $('msg').textContent=L.matched?'':'Using the built-in LED positions. After moving the camera, press "Find the LEDs" while the charger is charging.';
  draw();
}
function pic(){$('img').src='snapshot.jpg?t='+Date.now();}
function draw(){
  if(!L)return;
  const o=$('ov'),r=Math.max(4,L.pitch*.45);
  o.setAttribute('viewBox','0 0 '+L.width+' '+L.height);
  let h='';
  for(let i=0;i<L.names.length;i++){
    const s=S?S.leds[i]:'0',on=s!='0',c=colour(i);
    h+='<circle cx="'+L.x[i]+'" cy="'+L.y[i]+'" r="'+r+'" fill="'+(on?c:'none')+'" fill-opacity=".35" stroke="'+(on?c:'#888')+
       '" stroke-width="'+(on?2:1)+'"'+(on?'':' stroke-dasharray="2 2"')+(s=='b'?' class="b"':'')+'/>';
    h+='<text x="'+L.x[i]+'" y="'+(L.y[i]+r+10)+'" fill="'+(on?c:'#999')+'" font-size="10" text-anchor="middle">'+L.short[i]+'</text>';
  }
  o.innerHTML=h;
}
function when(t){return t?new Date(t).toLocaleString():'';}
function show(s){
  S=s;
  $('step').textContent=!s.valid?'Reading the LEDs…':s.step?'Step '+s.step+'/8 · '+s.stage:'No step light lit';
  const mode=s.mode=='none'?'none lit':s.mode.split('+').map(m=>MODES[m]||m).join(' + ');
  const blink=s.leds.indexOf('b')>=0?' · some lights blinking':'';
  $('sub').textContent='Program: '+mode+' · power '+s.power+' · error '+s.error+blink;
  $('meta').textContent=(s.since?'Last change '+when(s.since)+' · ':'')+'updated '+(s.time?when(s.time):'(clock not set)')+
    (s.rssi?' · WiFi '+s.rssi+' dBm':'');
  draw();
}
function events(){
  const es=new EventSource('events');
  es.onmessage=e=>show(JSON.parse(e.data));
  es.onerror=()=>{$('meta').textContent='Connection lost; reconnecting…';};
}
$('pic').onclick=pic;
setInterval(()=>{if($('auto').checked)pic();},60000);
$('cal').onclick=async()=>{
  if(!confirm('Find the LED positions now, from the lights that are lit? Do this after moving the camera, while the charger is charging, best in Float (step 7 lit).'))return;
  $('msg').textContent='Finding the LEDs…';
  try{
    const r=await (await fetch('calibrate',{method:'POST'})).json();
    $('msg').textContent=r.saved?'Found and saved: '+r.matched+' lit LEDs, fit error '+r.rms.toFixed(1)+' px, spacing '+r.pitch.toFixed(1)+
                                 ' px; '+(r.exposure?'fixed exposure '+r.exposure:'auto exposure')+', threshold '+r.threshold+
                                 (r.dim_threshold?' (steps 7 and 8: '+r.dim_threshold+')':'')+
                                 '. Brightness tuning: '+r.brightness_tuning+'.'
                                :'Not saved: '+r.message;
    await layout();pic();
  }catch(e){$('msg').textContent='Failed: '+e;}
};
layout().then(()=>{pic();events();});
</script></body></html>
)HTML";

// The charges page: every charge in the card's log (/log), its stages and how long each took,
// and the typical length of each stage. The browser does the work, from the whole log.
static const char CHARGES_PAGE[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>CTEK charges</title>
<style>
body{margin:0;background:#111;color:#ddd;font-family:system-ui,sans-serif}
main{max-width:720px;margin:auto;padding:10px}
h1{font-size:1.5rem;margin:.3em 0}
h2{font-size:1.1rem;margin:1.2em 0 .4em}
a{color:#8ab4f8}
.note{color:#999;font-size:.9em}
.bar{display:flex;height:22px;border-radius:3px;overflow:hidden;background:#222;margin:.3em 0}
.bar div{min-width:2px;border-right:1px solid #111}
table{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}
td,th{text-align:left;padding:.2em .6em .2em 0;border-bottom:1px solid #2a2a2a}
th{color:#999;font-weight:normal}
.sw{display:inline-block;width:.8em;height:.8em;border-radius:2px;margin-right:.4em;vertical-align:-1px}
</style></head><body><main>
<h1>Charges</h1>
<p class="note" id="sum">Reading the card&rsquo;s log&hellip;</p>
<div id="charges"></div>
<h2>Typical stage lengths</h2>
<p class="note">Medians of the stages seen from start to end. &ldquo;by&rdquo; marks a stage already under way when first
seen, so its length is a minimum (&ge;); a change first seen after a restart could have happened earlier (&le;).</p>
<div id="typical"></div>
<p><a href="/">Charger</a> &middot; <a href="log">Card log</a></p>
</main><script>
//<charges-js>
// Splits the card's log into charges. A charge is a run of readings with a step lit and the power
// light on; it ends at a reading with neither, or when the step drops (a new charge). A stage's
// start is exact only when its change was seen: the first stage of a charge only if it's step 1 or
// 2 just after a reading with nothing lit or a higher step, and no change first seen after the ESP32
// restarted. Changes logged before the ESP32's clock was set have no time: they're placed by their
// uptime, from the first later line of the same boot with a time, or from clock ({time,uptime},
// the ESP32's /status now) for the boot still running.
function splitCharges(lines,clock){
  const charges=[];let cur=null,prev=null,boot=0,lastTimed=null,pending=[];
  const placePending=off=>{const p=pending;pending=[];for(const r of p)place(r,off+r.uptime*1000);};
  for(const r of lines){
    if(prev&&(r.uptime<prev.uptime||r.seq<=prev.seq)){boot++;pending=[];}   // the ESP32 restarted
    prev=r;
    const t=r.time?Date.parse(r.time):NaN;
    if(!isNaN(t)&&r.uptime!=null&&pending.length)placePending(t-r.uptime*1000);   // the clock is set now
    if(!r.valid)continue;
    if(isNaN(t)){                                   // no clock yet: kept until a time for this boot is known
      if(r.uptime!=null){if(pending.length>=64)pending.shift();pending.push(r);}
      continue;
    }
    place(r,t);
  }
  if(clock&&clock.time&&pending.length&&clock.uptime>=pending[pending.length-1].uptime)
    placePending(Date.parse(clock.time)-clock.uptime*1000);
  function place(r,t){
    const on=r.step>=1&&r.power!=='off';
    let dropped=false;
    if(cur&&(!on||r.step<cur.step)){
      dropped=on;
      cur.end=t;cur.endExact=cur.boot===boot;
      cur.endReason=!on?(r.power==='off'?'power light off':'no step lit'):'a new charge began';
      charges.push(cur);cur=null;
    }
    if(on){
      if(!cur){
        const seen=!!lastTimed&&lastTimed.boot===boot&&(!lastTimed.on||dropped);
        cur={mode:r.mode,boot,step:r.step,end:null,endExact:false,endReason:'',
             stages:[{step:r.step,stage:r.stage,start:t,exact:seen&&r.step<=2}]};
      }else if(r.step>cur.step){
        cur.stages.push({step:r.step,stage:r.stage,start:t,exact:cur.boot===boot});
        cur.step=r.step;
      }
      cur.boot=boot;cur.mode=r.mode;cur.last=t;
    }
    lastTimed={boot,on};
  }
  if(cur)charges.push(cur);
  for(const c of charges){
    // Steps light cumulatively, so one can light a moment before the next: not a stage of its own.
    c.stages=c.stages.filter((s,i,a)=>!(i+1<a.length&&a[i+1].start-s.start<15000));
    c.stages.forEach((s,i,a)=>{
      const next=a[i+1],end=next?next.start:c.end;
      s.seconds=end==null?null:Math.round((end-s.start)/1000);
      s.endExact=next?next.exact:c.endExact;
      s.byNext=!!next;                              // ended by the charger, not by unplugging
    });
  }
  return charges;
}
// Median length of each step, in seconds: {step:[median,count]}. Only stages seen to begin and to
// end, and ended by the next stage: a stage cut short by unplugging says nothing about the charger.
function typicalLengths(charges){
  const by={};
  for(const c of charges)for(const s of c.stages)
    if(s.byNext&&s.exact&&s.endExact)(by[s.step]=by[s.step]||[]).push(s.seconds);
  const out={};
  for(const k in by){const v=by[k].sort((a,b)=>a-b),n=v.length;
    out[k]=[n%2?v[(n-1)/2]:Math.round((v[n/2-1]+v[n/2])/2),n];}
  return out;
}
//</charges-js>
const $=id=>document.getElementById(id);
const COL=['','#7e57c2','#5c6bc0','#ef6c00','#f9a825','#26a69a','#8d6e63','#9ccc65','#66bb6a'];
const dur=s=>{s=Math.max(0,Math.round(s/60));return s<60?s+' min':Math.floor(s/60)+' h '+String(s%60).padStart(2,'0')+' min';};
const hm=t=>new Date(t).toLocaleTimeString('en-GB',{hour:'2-digit',minute:'2-digit'});
const day=t=>new Date(t).toLocaleDateString('en-GB',{weekday:'short',day:'numeric',month:'short',year:'numeric'});
const esc=s=>String(s).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
function lengthText(s,now){
  if(s.seconds==null)return dur((now-s.start)/1000)+' so far';
  return (s.exact?(s.endExact?'':'&le; '):(s.endExact?'&ge; ':'~ '))+dur(s.seconds);
}
// The status gives the ESP32's clock and uptime, to place changes made before its clock was set.
Promise.all([fetch('log').then(r=>{if(!r.ok)throw new Error(r.status+' '+r.statusText);return r.text();}),
             fetch('status').then(r=>r.ok?r.json():null).catch(()=>null)]).then(([text,st])=>{
  const lines=[];let bad=0;
  for(const l of text.split('\n'))if(l.trim()){try{lines.push(JSON.parse(l));}catch(e){bad++;}}
  const charges=splitCharges(lines,st),now=Date.now();
  $('sum').textContent=lines.length+' changes in the card\'s log, '+charges.length+' charge'+(charges.length==1?'':'s')+
                       (bad?' ('+bad+' unreadable lines skipped)':'')+'.';
  let html='';
  for(const c of charges.slice().reverse()){
    const first=c.stages[0],total=(c.end==null?now:c.end)-first.start;
    html+='<h2>'+day(first.start)+', '+(first.exact?'':'by ')+hm(first.start)+' &rarr; '+
          (c.end==null?'still charging':hm(c.end)+' ('+esc(c.endReason)+')')+'</h2>';
    html+='<p class="note">Program '+esc(c.mode)+'; '+(first.exact?'':'at least ')+dur(total/1000)+
          (c.end==null?' so far, last change '+hm(c.last):'')+'.</p><div class="bar">';
    for(const s of c.stages){const len=(s.seconds==null?(now-s.start)/1000:s.seconds);
      html+='<div style="flex:'+Math.max(len,1)+';background:'+COL[s.step]+'" title="'+s.step+' '+esc(s.stage)+'"></div>';}
    html+='</div><table><tr><th>Stage</th><th>Began</th><th>Lasted</th></tr>';
    for(const s of c.stages)
      html+='<tr><td><span class="sw" style="background:'+COL[s.step]+'"></span>'+s.step+' '+esc(s.stage)+'</td><td>'+
            (s.exact?'':'by ')+hm(s.start)+'</td><td>'+lengthText(s,now)+'</td></tr>';
    html+='</table>';
  }
  $('charges').innerHTML=html||'<p class="note">No charges in the log yet.</p>';
  const typ=typicalLengths(charges),names={};
  for(const c of charges)for(const s of c.stages)names[s.step]=s.stage;
  let t='<table><tr><th>Stage</th><th>Typical</th><th>Seen</th></tr>';
  for(const k of Object.keys(typ).sort((a,b)=>a-b))
    t+='<tr><td><span class="sw" style="background:'+COL[k]+'"></span>'+k+' '+esc(names[k])+'</td><td>'+dur(typ[k][0])+
       '</td><td>'+typ[k][1]+' time'+(typ[k][1]==1?'':'s')+'</td></tr>';
  $('typical').innerHTML=Object.keys(typ).length?t+'</table>':'<p class="note">None seen from start to end yet.</p>';
}).catch(e=>{$('sum').textContent='Couldn\'t read the card\'s log: '+e.message;});
</script></body></html>
)HTML";

static void handleStatus(WiFiClient &c) {
  char json[1024];
  int len;
  {
    std::lock_guard<std::mutex> lock(ledMutex);
    len = readingJson(json, sizeof json, true);
  }
  sendJson(c, json, len);
}

static void handleLayout(WiFiClient &c) {
  char json[1400];
  ctek::Layout l;
  {
    std::lock_guard<std::mutex> lock(ledMutex);
    l = ledReader.layout();
  }
  char cal[32];
  isoTime(l.calibratedAt, cal, sizeof cal);
  int len = snprintf(json, sizeof json, "{\"width\":%d,\"height\":%d,\"pitch\":%.2f,\"threshold\":%u,\"dim_threshold\":%u,"
                     "\"radius\":%u,\"exposure\":%u,\"gain\":%u,\"matched\":%u,\"rms\":%.2f,\"calibrated\":\"%s\",\"names\":[",
                     frameWidth, frameHeight, l.pitch, l.threshold, l.dimThreshold, l.radius, l.exposure, l.gain,
                     l.matched, l.rms, cal);
  for (int i = 0; i < ctek::kLeds; i++) len += snprintf(json + len, sizeof json - len, "%s\"%s\"", i ? "," : "", ctek::kNames[i]);
  len += snprintf(json + len, sizeof json - len, "],\"short\":[");
  for (int i = 0; i < ctek::kLeds; i++) len += snprintf(json + len, sizeof json - len, "%s\"%s\"", i ? "," : "", ctek::kShortNames[i]);
  len += snprintf(json + len, sizeof json - len, "],\"x\":[");
  for (int i = 0; i < ctek::kLeds; i++) len += snprintf(json + len, sizeof json - len, "%s%.1f", i ? "," : "", l.x[i]);
  len += snprintf(json + len, sizeof json - len, "],\"y\":[");
  for (int i = 0; i < ctek::kLeds; i++) len += snprintf(json + len, sizeof json - len, "%s%.1f", i ? "," : "", l.y[i]);
  len += snprintf(json + len, sizeof json - len, "]}");
  sendJson(c, json, len);
}

static void handleHistory(WiFiClient &c) {
  const size_t cap = (size_t)HISTORY_SIZE * (sizeof(LedEvent) + 2) + 32;
  char *json = static_cast<char *>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM));
  if (!json) {
    sendError(c, 503, "Out of memory");
    return;
  }
  int len = snprintf(json, cap, "{\"changes\":[");
  {
    std::lock_guard<std::mutex> lock(ledMutex);
    for (int i = 0; i < historyCount; i++) {   // oldest first
      const int idx = (historyNext - historyCount + i + HISTORY_SIZE) % HISTORY_SIZE;
      len += snprintf(json + len, cap - len, "%s%s", i ? ",\n" : "\n", history[idx].json);
    }
  }
  len += snprintf(json + len, cap - len, "\n]}\n");
  sendJson(c, json, len);
  heap_caps_free(json);
}

// Live readings as Server-Sent Events: the current reading at once, then one per change, with a
// keep-alive comment every EVENTS_PING_MS. Browsers reconnect by themselves.
static void handleEvents(WiFiClient &c, const String &ip) {
  static const char head[] =
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: text/event-stream\r\n"
      "Cache-Control: no-cache\r\n"
      "Access-Control-Allow-Origin: *\r\n"
      "Connection: close\r\n\r\n"
      "retry: 5000\n\n";
  if (!writeAll(c, head, sizeof head - 1)) return;
  int clients = ++eventClients;
  LOG("%s events started (%d feed%s)", ip.c_str(), clients, clients == 1 ? "" : "s");
  std::unique_ptr<char[]> json(new char[1024]);
  uint32_t sentSeq = 0;
  bool first = true;
  for (;;) {
    int len = 0;
    uint32_t seq;
    {
      std::unique_lock<std::mutex> lock(ledMutex);
      if (!first)
        ledCond.wait_for(lock, std::chrono::milliseconds(EVENTS_PING_MS),
                         [&] { return ledSeq != sentSeq || otaInProgress.load(); });
      seq = ledSeq;
      if (first || seq != sentSeq) len = readingJson(json.get(), 1024, true);
    }
    if (otaInProgress) break;
    bool ok;
    if (len) {
      ok = writeAll(c, "data: ", 6) && writeAll(c, json.get(), len) && writeAll(c, "\n\n", 2);
      sentSeq = seq;
      first = false;
    } else {
      ok = writeAll(c, ": ping\n\n", 8);
    }
    if (!ok || !c.connected()) break;
  }
  clients = --eventClients;
  LOG("%s events ended; %d feed%s left", ip.c_str(), clients, clients == 1 ? "" : "s");
}

static const char *colourName(int c) {
  return c == ctek::kGreen ? "green" : c == ctek::kOrange ? "orange" : c == ctek::kRed ? "red" : "unknown";
}

static void handleCalibrate(WiFiClient &c, const String &ip, bool save) {
  std::unique_lock<std::mutex> busy(calibrateMutex, std::try_to_lock);
  if (!busy.owns_lock()) {
    sendError(c, 503, "LED discovery is already running");
    return;
  }
  ctek::Discovery d;
  bool saved = false;
  if (!runDiscovery(d, save, saved)) {
    char json[200];
    int len = snprintf(json, sizeof json, "{\"ok\":false,\"saved\":false,\"message\":\"%s\"}", d.message);
    sendJson(c, json, len);
    return;
  }
  const size_t cap = 4096;
  std::unique_ptr<char[]> json(new char[cap]);
  char *j = json.get();
  const ctek::Layout &l = d.layout;
  int len = snprintf(j, cap,
                     "{\"ok\":%s,\"saved\":%s,\"ambiguous\":%s,\"message\":\"%s\",\"ms\":%u,\"matched\":%u,"
                     "\"rms\":%.2f,\"pitch\":%.2f,\"rotation\":%.1f,\"threshold\":%u,\"dim_threshold\":%u,"
                     "\"radius\":%u,\"exposure\":%u,\"gain\":%u,\"brightness_tuning\":\"%s\",\"step7_min\":%d,"
                     "\"confirm_unlit_max\":%d,\"confirm_frames\":%d,\"brightness_trials\":[",
                     d.ok ? "true" : "false", saved ? "true" : "false", d.ambiguous ? "true" : "false", d.message,
                     (unsigned)d.ms, l.matched, l.rms, l.pitch, d.rotationDeg, l.threshold, l.dimThreshold, l.radius,
                     l.exposure, l.gain, tuningResult, confirmStep7Min, confirmUnlitMax, kConfirmFrames);
  for (int i = 0; d.ok && i < exposureTrialCount && len < (int)cap; i++)
    len += snprintf(j + len, cap - len, "%s{\"exposure\":%u,\"lit_min\":%d,\"unlit_max\":%d}", i ? "," : "",
                    exposureTrials[i].exposure, exposureTrials[i].litMin, exposureTrials[i].unlitMax);
  if (len < (int)cap) len += snprintf(j + len, cap - len, "],\"leds\":[");
  for (int i = 0; i < ctek::kLeds && len < (int)cap; i++)
    len += snprintf(j + len, cap - len, "%s{\"name\":\"%s\",\"x\":%.1f,\"y\":%.1f,\"lit\":%s,\"spot\":%s,\"peak\":%d}",
                    i ? "," : "", ctek::kNames[i], l.x[i], l.y[i], d.lit[i] ? "true" : "false",
                    d.spotFor[i] >= 0 ? "true" : "false", d.peaks[i]);
  if (len < (int)cap) len += snprintf(j + len, cap - len, "],\"spots\":[");
  for (size_t k = 0; k < d.spots.size() && len < (int)cap; k++)
    len += snprintf(j + len, cap - len, "%s{\"x\":%.1f,\"y\":%.1f,\"area\":%d,\"colour\":\"%s\"}", k ? "," : "",
                    d.spots[k].x, d.spots[k].y, d.spots[k].area, colourName(d.spots[k].colour));
  if (len < (int)cap) len += snprintf(j + len, cap - len, "]}\n");
  sendJson(c, j, std::min(len, (int)cap - 1));
  LOG("%s %s /calibrate: %s", ip.c_str(), save ? "POST" : "GET", d.message);
}

// ------------------------------------------------- firmware updates over WiFi ---

// Probation. The bootloader starts a newly installed firmware as "pending verify", and if it
// restarts before being confirmed, it goes back to the previous firmware. Arduino confirms it at
// once unless verifyRollbackLater() says otherwise, so here it does: the firmware confirms itself
// once it has been up a minute with WiFi connected, the LED reader reading and a request answered.
// If it isn't healthy by ten minutes, it goes back itself. So a build that breaks WiFi, the
// camera or the server undoes itself, with no trip to the box. (A restart for any other reason
// while on probation goes back too.)
extern "C" bool verifyRollbackLater() { return true; }

static const uint32_t PROBATION_MIN_MS = 60000;
#ifdef CTEK_TEST_ROLLBACK   // tools/esp32-ota.ps1 -TestRollback: never confirms itself, to test going back
static const uint32_t PROBATION_MAX_MS = 120000;
#else
static const uint32_t PROBATION_MAX_MS = 600000;
#endif
static std::atomic<bool> onProbation{false};
static std::atomic<uint32_t> requestsServed{0};

static const char *otaStateName(esp_ota_img_states_t s) {
  switch (s) {
    case ESP_OTA_IMG_NEW: return "new";
    case ESP_OTA_IMG_PENDING_VERIFY: return "pending";
    case ESP_OTA_IMG_VALID: return "valid";
    case ESP_OTA_IMG_INVALID: return "invalid";
    case ESP_OTA_IMG_ABORTED: return "aborted";
    default: return "undefined";   // e.g. flashed by USB: nothing to confirm
  }
}

static void startProbation() {
  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
      state == ESP_OTA_IMG_PENDING_VERIFY) {
    onProbation = true;
    LOG("New firmware, on probation: it must be healthy within %u s, or the previous firmware comes back",
        (unsigned)(PROBATION_MAX_MS / 1000));
  }
}

// Called from loop(): confirms the firmware once healthy, or goes back if it isn't in time.
static void checkProbation() {
  static uint32_t lastMs = 0;
  if (!onProbation || millis() - lastMs < 1000) return;
  lastMs = millis();
  bool reading;
  {
    std::lock_guard<std::mutex> lock(ledMutex);
    reading = ledReader.reading().valid;
  }
#ifdef CTEK_TEST_ROLLBACK
  reading = false;
#endif
  const uint32_t up = millis();
  if (up >= PROBATION_MIN_MS && WiFi.status() == WL_CONNECTED && reading && requestsServed.load() > 0) {
    const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    onProbation = false;
    LOG("New firmware confirmed after %u s (WiFi, LED reader and %u requests): %s", (unsigned)(up / 1000),
        (unsigned)requestsServed.load(), esp_err_to_name(err));
  } else if (up >= PROBATION_MAX_MS) {
    LOG("New firmware not healthy after %u s (WiFi %s, reader %s, %u requests): going back to the previous one",
        (unsigned)(up / 1000), WiFi.status() == WL_CONNECTED ? "up" : "down", reading ? "reading" : "not reading",
        (unsigned)requestsServed.load());
    delay(200);
    const esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();   // returns only if it can't
    LOG("Can't go back (%s): carrying on", esp_err_to_name(err));
    onProbation = false;
  }
}

// Writes an image to the update partition and sets it to boot: nullptr, or what went wrong. Stop
// the camera first: each flash erase locks out PSRAM, where the image is.
static const char *writeFirmware(const uint8_t *image, size_t size) {
  const char *error = nullptr;
  if (!Update.begin(size)) error = Update.errorString();
  for (size_t done = 0; !error && done < size; done += 4096) {
    const size_t n = std::min(size - done, (size_t)4096);
    if (Update.write(const_cast<uint8_t *>(image) + done, n) != n) error = Update.errorString();
    delay(1);
  }
  if (!error && !Update.end(true)) error = Update.errorString();   // checks the image, sets it to boot
  if (error) Update.abort();   // after reading errorString(), which abort() would overwrite with "Aborted"
  return error;
}

// Installs a firmware image sent as the request body. The key must match OTA_KEY in secrets.h.
// The whole image goes into PSRAM first and is written to flash only once it's all here: each
// flash erase locks out PSRAM, where the core keeps WiFi and network buffers, and receiving while
// writing stalled every transfer on 2026-12-12 (37 KB and 129 KB of 1.3 MB arrived, then nothing).
// Firmware older than 2026-12-20 has only this; tools/esp32-ota.ps1 uses it for those.
static void handleUpdate(WiFiClient &c, const Request &req, const String &ip) {
#ifndef OTA_KEY
  sendError(c, 501, "Updates over WiFi are off: no OTA_KEY in secrets.h");
#else
  if (queryParam(req.query, "key") != OTA_KEY) {
    sendError(c, 403, "Wrong or missing key");
    LOG("%s POST /update refused: wrong key", ip.c_str());
    return;
  }
  if (onProbation) {   // this would end in a restart, which would take the firmware back
    sendError(c, 409, "This firmware is on probation: try again once /version says it's valid");
    return;
  }
  if (req.contentLength == 0) {
    sendError(c, 411, "Send the firmware as the body, with a Content-Length");
    return;
  }
  const esp_partition_t *target = esp_ota_get_next_update_partition(nullptr);
  if (!target || req.contentLength > target->size) {
    sendError(c, 413, "Firmware too big for the update partition");
    return;
  }
  const size_t size = req.contentLength;
  LOG("%s firmware update: receiving %u bytes", ip.c_str(), (unsigned)size);
  otaInProgress = true;
  ledCond.notify_all();      // let /events feeds close
  frameCond.notify_all();
  delay(500);                // the capture task finishes its frame (grab + encode < 200 ms) and idles
  esp_camera_deinit();       // frees its PSRAM, and no camera DMA while flash is being written
  uint8_t *image = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
  const char *error = image ? nullptr : "not enough PSRAM for the image";
  size_t got = 0;
  const uint32_t t0 = millis();
  uint32_t lastData = t0;
  while (image && got < size && millis() - lastData < 30000) {
    int avail = c.available();
    if (avail <= 0) {
      if (!c.connected()) break;
      delay(1);
      continue;
    }
    int n = c.read(image + got, std::min(size - got, (size_t)avail));
    if (n <= 0) {
      delay(1);
      continue;
    }
    got += n;
    lastData = millis();
  }
  const uint32_t t1 = millis();
  if (!error && got < size) error = c.connected() ? "no data for 30 s" : "connection closed";
  if (!error) {
    LOG("Firmware update: %u bytes received in %.1f s; writing to flash", (unsigned)size, (t1 - t0) / 1000.0);
    error = writeFirmware(image, size);
  }
  heap_caps_free(image);
  if (!error) {
    static const char msg[] = "Firmware installed; restarting\n";
    sendResponse(c, 200, "text/plain; charset=utf-8", msg, sizeof msg - 1);
    LOG("Firmware update installed (flash written in %.1f s); restarting", (millis() - t1) / 1000.0);
  } else {
    char msg[160];
    snprintf(msg, sizeof msg, "Update failed (%s; %u of %u bytes received); restarting with the old firmware", error,
             (unsigned)got, (unsigned)size);
    sendError(c, 500, msg);
    LOG("%s", msg);
  }
  c.flush();
  delay(500);
  ESP.restart();
#endif
}

// Updates in pieces, for the box's poor WiFi. On 2026-12-20 a 1.3 MB image sent in one go never
// got through: from ~3 s in, the ESP32's network all but stopped (cause unknown), six tries failed,
// and a seventh crept in over 14 minutes. Here the PC sends pieces of ctek::Upload::kPiece bytes,
// each its own short request with its CRC-32, and resends any that fail. The camera and the LED
// reader carry on meanwhile; only the commit, once every piece is here and the whole image's
// SHA-256 matches, stops them to write flash and restart. All need ?key= (OTA_KEY).
//   POST /update/begin?size=N&sha256=HEX   start, or carry on with the same image: which pieces are wanted
//   POST /update/piece?i=I&crc=HEX         piece I as the body (CRC-32 in hex)
//   GET  /update/status                    how far it's got
//   POST /update/commit                    check the SHA-256, write flash, restart into it
//   POST /update/abort                     drop the pieces
// The pieces are kept in PSRAM until a restart, or half an hour without one.
static void *psramAlloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static ctek::Upload upload(psramAlloc, heap_caps_free);
static std::mutex uploadMutex;
static uint32_t uploadTouchedMs = 0;
static const uint32_t UPLOAD_IDLE_MS = 1800000;

static void sendJsonCode(WiFiClient &c, int code, const char *json) {
  sendResponse(c, code, "application/json", json, strlen(json));
}

// The upload's state as JSON, with an optional result first; uploadMutex held.
static void uploadJson(char *out, size_t n, const char *result) {
  char wanted[512];
  upload.missing(wanted, sizeof wanted);
  snprintf(out, n,
           "{%s%s%s\"active\":%s,\"size\":%u,\"sha256\":\"%s\",\"piece\":%u,\"pieces\":%u,\"have\":%u,"
           "\"missing\":\"%s\",\"probation\":%s}",
           result ? "\"result\":\"" : "", result ? result : "", result ? "\"," : "", upload.active() ? "true" : "false",
           (unsigned)upload.size(), upload.sha256(), (unsigned)ctek::Upload::kPiece, (unsigned)upload.pieces(),
           (unsigned)upload.have(), wanted, onProbation ? "true" : "false");
}

// A whole decimal (or hex) number from the query; false if absent or not a number.
static bool numberParam(const String &query, const char *name, unsigned long &out, int base = 10) {
  const String s = queryParam(query, name);
  if (s.isEmpty()) return false;
  char *end;
  out = strtoul(s.c_str(), &end, base);
  return *end == 0;
}

// Reads len bytes of the request body; false if the connection ends or nothing comes for idleMs.
static bool readBody(WiFiClient &c, uint8_t *dst, size_t len, uint32_t idleMs) {
  size_t got = 0;
  uint32_t last = millis();
  while (got < len) {
    const int avail = c.available();
    if (avail > 0) {
      const int n = c.read(dst + got, std::min(len - got, (size_t)avail));
      if (n > 0) {
        got += n;
        last = millis();
        continue;
      }
    } else if (!c.connected()) {
      return false;
    }
    if (millis() - last > idleMs) return false;
    delay(1);
  }
  return true;
}

static void handleUpdatePieces(WiFiClient &c, const Request &req, const String &ip) {
#ifndef OTA_KEY
  sendJsonCode(c, 501, "{\"error\":\"updates over WiFi are off: no OTA_KEY in secrets.h\"}");
#else
  if (queryParam(req.query, "key") != OTA_KEY) {
    sendJsonCode(c, 403, "{\"error\":\"wrong or missing key\"}");
    LOG("%s %s refused: wrong key", ip.c_str(), req.path.c_str());
    return;
  }
  const String &path = req.path;
  char json[800];
  if (path == "/update/status" && req.method == "GET") {
    std::lock_guard<std::mutex> lock(uploadMutex);
    uploadJson(json, sizeof json, nullptr);
    sendJsonCode(c, 200, json);
    return;
  }
  if (req.method != "POST") {
    sendJsonCode(c, 405, "{\"error\":\"use POST (GET only for /update/status)\"}");
    return;
  }
  if (path == "/update/abort") {
    std::lock_guard<std::mutex> lock(uploadMutex);
    upload.reset();
    uploadJson(json, sizeof json, "dropped");
    sendJsonCode(c, 200, json);
    LOG("%s update: dropped", ip.c_str());
    return;
  }
  if (onProbation) {   // ESP-IDF won't install over a firmware still pending verification
    sendJsonCode(c, 409, "{\"error\":\"this firmware is on probation: try again once /version says it's valid\"}");
    return;
  }
  if (path == "/update/begin") {
    unsigned long size = 0;
    numberParam(req.query, "size", size);
    const esp_partition_t *target = esp_ota_get_next_update_partition(nullptr);
    const char *why = "no partition to update";
    std::lock_guard<std::mutex> lock(uploadMutex);
    if (!target || !upload.begin(size, queryParam(req.query, "sha256").c_str(), target->size, &why)) {
      snprintf(json, sizeof json, "{\"error\":\"%s\"}", why);
      sendJsonCode(c, 400, json);
      LOG("%s update: begin refused: %s", ip.c_str(), why);
      return;
    }
    uploadTouchedMs = millis();
    uploadJson(json, sizeof json, nullptr);
    sendJsonCode(c, 200, json);
    LOG("%s update: %u bytes in %u pieces, %u already here", ip.c_str(), (unsigned)upload.size(),
        (unsigned)upload.pieces(), (unsigned)upload.have());
    return;
  }
  if (path == "/update/piece") {
    unsigned long i = 0, crc = 0;
    size_t len;
    {
      std::lock_guard<std::mutex> lock(uploadMutex);
      len = upload.active() && numberParam(req.query, "i", i) ? upload.pieceLength(i) : 0;
    }
    if (!len || req.contentLength != len || !numberParam(req.query, "crc", crc, 16)) {
      snprintf(json, sizeof json, "{\"error\":\"%s\",\"expected\":%u}",
               !upload.active() ? "no upload started" : !len ? "no such piece" : req.contentLength != len
                   ? "wrong length for that piece" : "crc missing or not hex",
               (unsigned)len);
      sendJsonCode(c, upload.active() ? 400 : 409, json);
      return;
    }
    std::unique_ptr<uint8_t, decltype(&heap_caps_free)> body(static_cast<uint8_t *>(psramAlloc(len)), heap_caps_free);
    if (!body) {
      sendJsonCode(c, 503, "{\"error\":\"out of memory\"}");
      return;
    }
    if (!readBody(c, body.get(), len, 15000)) {   // the PC gave up, or the link died: it'll send it again
      LOG("%s update: piece %u cut short", ip.c_str(), (unsigned)i);
      return;
    }
    std::lock_guard<std::mutex> lock(uploadMutex);
    const ctek::Upload::Result r = upload.piece(i, body.get(), len, crc);
    uploadTouchedMs = millis();
    uploadJson(json, sizeof json, ctek::Upload::describe(r));
    const bool ok = r == ctek::Upload::kStored || r == ctek::Upload::kDuplicate;
    sendJsonCode(c, ok ? 200 : r == ctek::Upload::kNoUpload ? 409 : 400, json);
    if (!ok || upload.have() % 16 == 0 || upload.complete())
      LOG("%s update: piece %u %s; %u of %u here", ip.c_str(), (unsigned)i, ctek::Upload::describe(r),
          (unsigned)upload.have(), (unsigned)upload.pieces());
    return;
  }
  if (path == "/update/commit") {
    std::lock_guard<std::mutex> lock(uploadMutex);
    if (!upload.complete()) {
      uploadJson(json, sizeof json, "not all pieces are here");
      sendJsonCode(c, 409, json);
      return;
    }
    char actual[65];
    const uint32_t t0 = millis();
    if (!upload.verify(actual)) {   // the pieces were whole, but not of the image named: start again
      snprintf(json, sizeof json, "{\"error\":\"the pieces' SHA-256 is %s, not %s: dropped them\"}", actual, upload.sha256());
      upload.reset();
      sendJsonCode(c, 409, json);
      LOG("%s update: SHA-256 mismatch, dropped", ip.c_str());
      return;
    }
    LOG("%s update: all %u bytes here, SHA-256 matches (checked in %u ms); writing to flash", ip.c_str(),
        (unsigned)upload.size(), (unsigned)(millis() - t0));
    otaInProgress = true;
    ledCond.notify_all();      // let /events feeds close
    frameCond.notify_all();
    delay(500);                // the capture task finishes its frame and idles
    esp_camera_deinit();       // no camera DMA while flash is written
    const uint32_t t1 = millis();
    const char *error = writeFirmware(upload.image(), upload.size());
    upload.reset();
    if (!error) {
      sendJsonCode(c, 200, "{\"result\":\"installed; restarting\"}");
      LOG("Firmware update installed (flash written in %.1f s); restarting", (millis() - t1) / 1000.0);
    } else {
      snprintf(json, sizeof json, "{\"error\":\"writing flash failed: %s; restarting with the old firmware\"}", error);
      sendJsonCode(c, 500, json);
      LOG("Firmware update failed writing flash (%s); restarting", error);
    }
    c.flush();
    delay(500);
    ESP.restart();   // the camera is stopped either way
    return;
  }
  sendJsonCode(c, 404, "{\"error\":\"no such update request\"}");
#endif
}

// Drops an upload left alone for half an hour, from loop(); never waits for the lock.
static void expireUpload() {
  std::unique_lock<std::mutex> lock(uploadMutex, std::try_to_lock);
  if (!lock.owns_lock() || !upload.active() || millis() - uploadTouchedMs < UPLOAD_IDLE_MS) return;
  LOG("Update: dropped an upload left for %u minutes (%u of %u pieces)", (unsigned)(UPLOAD_IDLE_MS / 60000),
      (unsigned)upload.have(), (unsigned)upload.pieces());
  upload.reset();
}

// Which firmware this is (FW_VERSION, the git commit tools/esp32-ota.ps1 built), and its state:
// "pending" while on probation, "valid" once confirmed, "undefined" if flashed by USB. If an
// update was ever taken back, rolled_back names its partition and when that build was made.
static void handleVersion(WiFiClient &c) {
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  if (running) esp_ota_get_state_partition(running, &state);
  const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
  char rolledBack[96] = "null";
  esp_app_desc_t desc;
  if (bad && esp_ota_get_partition_description(bad, &desc) == ESP_OK)
    snprintf(rolledBack, sizeof rolledBack, "{\"partition\":\"%s\",\"built\":\"%s %s\"}", bad->label, desc.date, desc.time);
  else if (bad)
    snprintf(rolledBack, sizeof rolledBack, "{\"partition\":\"%s\"}", bad->label);
  char json[400];
  const int len = snprintf(json, sizeof json,
                           "{\"version\":\"%s\",\"built\":\"%s %s\",\"partition\":\"%s\",\"state\":\"%s\","
                           "\"probation\":%s,\"rolled_back\":%s,\"uptime\":%u}",
                           FW_VERSION, __DATE__, __TIME__, running ? running->label : "?", otaStateName(state),
                           onProbation ? "true" : "false", rolledBack, (unsigned)(millis() / 1000));
  sendJson(c, json, len);
}

// Sends a file from the microSD card, in chunks (the card lock is held only per chunk).
static void serveSdFile(WiFiClient &c, const String &path, const char *type) {
  if (!sdOk) {
    sendError(c, 503, "No microSD card");
    return;
  }
  File f;
  {
    std::lock_guard<std::mutex> lock(sdMutex);
    f = SD_MMC.open(path, FILE_READ);
  }
  if (!f || f.isDirectory()) {
    sendError(c, 404, "Not on the card");
    return;
  }
  char head[256];
  int n = snprintf(head, sizeof head,
                   "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %u\r\nCache-Control: no-cache, private\r\n"
                   "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n",
                   type, (unsigned)f.size());
  bool ok = writeAll(c, head, n);
  std::unique_ptr<uint8_t[]> buf(new uint8_t[4096]);
  while (ok) {
    size_t got;
    {
      std::lock_guard<std::mutex> lock(sdMutex);
      got = f.read(buf.get(), 4096);
    }
    if (got == 0) break;
    ok = writeAll(c, buf.get(), got);
  }
  std::lock_guard<std::mutex> lock(sdMutex);
  f.close();
}

// The card's log split into charges (ctek_charges.cpp): how long each stage took, and the current
// charge's stages, for the CYD display, which has too little memory to read the whole log. The
// same rules as the charges page; the card lock is held only per chunk.
static void handleChargesJson(WiFiClient &c) {
  if (!sdOk) {
    sendError(c, 503, "No microSD card");
    return;
  }
  File f;
  {
    std::lock_guard<std::mutex> lock(sdMutex);
    f = SD_MMC.open(CHANGES_LOG, FILE_READ);
  }
  ctek::ChargeLog log;
  if (f) {
    std::unique_ptr<char[]> buf(new char[4096]);
    std::string line;
    for (;;) {
      size_t got;
      {
        std::lock_guard<std::mutex> lock(sdMutex);
        got = f.read(reinterpret_cast<uint8_t *>(buf.get()), 4096);
      }
      if (got == 0) break;
      for (size_t i = 0; i < got; i++) {
        if (buf[i] != '\n') {
          if (line.size() < 1024) line += buf[i];
        } else if (!line.empty()) {
          log.add(line.c_str());
          line.clear();
        }
      }
      delay(1);   // let the other tasks on this core run: a year's log is a few MB
    }
    if (!line.empty()) log.add(line.c_str());
    std::lock_guard<std::mutex> lock(sdMutex);
    f.close();
  }
  if (clockSet()) {   // places this boot's changes from before the clock was set
    char now[32];
    isoTime(time(nullptr), now, sizeof now);
    log.anchor(now, (long)(millis() / 1000));
  }
  log.finish();
  const std::string json = log.json();
  sendJson(c, json.c_str(), json.size());
}

// Opens the pictures' folder with FatFs; sdMutex held. FatFs numbers its volumes ("0:/ctek/snaps")
// and the card is the only one mounted, but its number isn't exposed, so each is tried once.
static FRESULT openSnapsDir(FF_DIR &dir) {
  static int drive = -1;
  char path[32];
  for (int d = drive < 0 ? 0 : drive; d < (drive < 0 ? FF_VOLUMES : drive + 1); d++) {
    snprintf(path, sizeof path, "%d:%s", d, SNAPS_DIR);
    if (f_opendir(&dir, path) == FR_OK) {
      drive = d;
      return FR_OK;
    }
  }
  return FR_NO_PATH;
}

// The pictures saved on the card, as JSON: {"snaps":[{"name":..,"size":..},...]}, in the folder's
// order (oldest first), sent as it's read.
//
// Arduino's openNextFile() opens each file by name, and on FAT each open searches the folder from
// its start, so listing n pictures took ~n^2/2 entry reads, all holding the card's lock. On
// 2026-12-20, with thousands of pictures, that took ~15 minutes: the capture task and the main
// loop waited for the card, and nothing new could connect. FatFs's f_readdir() gives each name and
// size in one step along the folder, and the lock is held only while reading a batch of entries,
// never while sending them.
static void handleSnapsList(WiFiClient &c, const String &ip) {
  if (!sdOk) {
    sendError(c, 503, "No microSD card");
    return;
  }
  FF_DIR dir;   // FatFs's DIR, renamed by ESP-IDF to keep clear of POSIX's
  FRESULT opened;
  {
    std::lock_guard<std::mutex> lock(sdMutex);
    opened = openSnapsDir(dir);
  }
  if (opened != FR_OK) {
    sendError(c, 500, "Can't read the pictures' folder on the card");
    return;
  }
  static const char head[] =
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: application/json\r\n"
      "Cache-Control: no-cache, private\r\n"
      "Access-Control-Allow-Origin: *\r\n"
      "Connection: close\r\n\r\n"   // no length: the reply ends when the connection closes
      "{\"snaps\":[";
  const uint32_t t0 = millis();
  uint32_t cardMs = 0;
  unsigned count = 0;
  bool ok = writeAll(c, head, sizeof head - 1), more = true;
  const size_t cap = 4096;
  std::unique_ptr<char[]> batch(new char[cap]);
  while (ok && more) {
    size_t len = 0;
    {
      std::lock_guard<std::mutex> lock(sdMutex);
      const uint32_t t = millis();
      FILINFO fi;
      while (len + 300 < cap) {   // room for another entry: a name is at most 255 bytes
        if (f_readdir(&dir, &fi) != FR_OK || !fi.fname[0]) {
          more = false;
          break;
        }
        if (fi.fattrib & AM_DIR) continue;
        len += snprintf(batch.get() + len, cap - len, "%s{\"name\":\"%s\",\"size\":%u}", count ? ",\n" : "\n",
                        fi.fname, (unsigned)fi.fsize);
        count++;
      }
      cardMs += millis() - t;
    }
    if (len) ok = writeAll(c, batch.get(), len);
  }
  {
    std::lock_guard<std::mutex> lock(sdMutex);
    f_closedir(&dir);
  }
  if (ok) ok = writeAll(c, "\n]}\n", 4);
  LOG("%s GET /snaps: %u pictures in %u ms (card %u ms)%s", ip.c_str(), count, (unsigned)(millis() - t0),
      (unsigned)cardMs, ok ? "" : ", not all sent");
}

static bool safeFileName(const String &name) {
  if (name.isEmpty() || name.length() > 40) return false;
  for (char ch : name)
    if (!isalnum((unsigned char)ch) && ch != '-' && ch != '_' && ch != '.') return false;
  return name.indexOf("..") < 0;
}

static void handleSnapshot(WiFiClient &c, const String &ip) {
  requestJpeg();
  FramePtr f = currentFrame();
  if (!f || millis() - f->capturedMs > 1000) f = nextFrame(f ? f->seq : 0);   // wait for a fresh one
  if (f) {
    sendResponse(c, 200, "image/jpeg", f->data, f->len);
    LOG("%s GET /snapshot.jpg 200 (%u bytes)", ip.c_str(), (unsigned)f->len);
  } else {
    sendError(c, 503, "No frame available from camera");
    LOG("%s GET /snapshot.jpg 503", ip.c_str());
  }
}

// The LEDs alone, for the CYD display's third view (ctek_panel.cpp): w x h big-endian RGB565 from
// the next raw frame, turned so steps 1-8 lie level (level=0: not turned), with a ring on each LED
// as the reader sees it. green scales the green channel, in percent, for the CYD's TFT. The CYD has
// no PSRAM and no JPEG decoder, so it gets pixels it can send straight to its screen.
static void handlePanel(WiFiClient &c, const Request &req, const String &ip) {
  const String w = queryParam(req.query, "w"), h = queryParam(req.query, "h"), g = queryParam(req.query, "green");
  ctek::PanelView v;
  v.width = w.length() ? w.toInt() : 320;
  v.height = h.length() ? h.toInt() : 160;
  v.greenPct = g.length() ? g.toInt() : 100;
  v.level = queryParam(req.query, "level") != "0";
  if (v.width < 16 || v.width > 640 || v.height < 16 || v.height > 480 || v.greenPct < 50 || v.greenPct > 150) {
    sendError(c, 400, "w 16-640, h 16-480, green 50-150");
    return;
  }
  if (!encodeOnEsp32) {
    sendError(c, 501, "Needs a sensor that sends raw frames");
    return;
  }
  {
    std::lock_guard<std::mutex> lock(ledMutex);
    const ctek::Layout &l = ledReader.layout();
    std::copy(l.x, l.x + ctek::kLeds, v.x);
    std::copy(l.y, l.y + ctek::kLeds, v.y);
    v.pitch = l.pitch;
    ledReader.reading().ledCodes(v.codes);
  }
  const size_t len = (size_t)v.width * v.height * 2;
  std::unique_ptr<uint8_t, decltype(&heap_caps_free)> out(
      static_cast<uint8_t *>(heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)), heap_caps_free);
  int64_t renderUs;
  {
    // rawCopy is discovery's: wait for neither it nor the frame while it runs.
    std::unique_lock<std::mutex> busy(calibrateMutex, std::try_to_lock);
    if (!busy.owns_lock()) {
      sendError(c, 503, "LED discovery is running");
      return;
    }
    if (!out || !grabRawFrame()) {
      sendError(c, 503, "No frame from the camera (or out of memory)");
      LOG("%s GET /panel.rgb565 503", ip.c_str());
      return;
    }
    v.yuv = rawCopy;
    v.frameWidth = frameWidth;
    v.frameHeight = frameHeight;
    const int64_t t0 = esp_timer_get_time();
    const bool ok = ctek::renderPanel(v, out.get());
    renderUs = esp_timer_get_time() - t0;
    if (!ok) {
      sendError(c, 500, "The layout makes no picture");
      return;
    }
  }
  const uint32_t t1 = millis();
  const bool sent = sendResponse(c, 200, "application/octet-stream", out.get(), len);
  LOG("%s GET /panel.rgb565 %dx%d, turned %.1f deg, scale %.2f, drawn in %u ms, %s in %u ms", ip.c_str(), v.width,
      v.height, v.angleDeg, v.scale, (unsigned)(renderUs / 1000), sent ? "sent" : "not all sent",
      (unsigned)(millis() - t1));
}

static void handleConnection(WiFiClient &c) {
  Request req;
  if (!readRequest(c, req)) return;
  requestsServed++;   // one of the signs of health a new firmware needs (checkProbation)
  const String ip = c.remoteIP().toString();
  const String &path = req.path;
  const bool get = req.method == "GET", post = req.method == "POST";

  if (otaInProgress) {
    sendError(c, 503, "Installing new firmware");
  } else if (post && path == "/update") {
    handleUpdate(c, req, ip);
  } else if (path.startsWith("/update/")) {
    handleUpdatePieces(c, req, ip);
  } else if (get && path == "/version") {
    handleVersion(c);
  } else if (path == "/calibrate" && (get || post)) {
    handleCalibrate(c, ip, post);
  } else if (!get) {
    sendError(c, 405, "Use GET (POST only for /calibrate and /update)");
    LOG("%s %s %s 405", ip.c_str(), req.method.c_str(), path.c_str());
  } else if (path == "/" || path == "/index.html") {
    sendResponse(c, 200, "text/html; charset=utf-8", CHARGER_PAGE, sizeof CHARGER_PAGE - 1);
  } else if (path == "/charges") {
    sendResponse(c, 200, "text/html; charset=utf-8", CHARGES_PAGE, sizeof CHARGES_PAGE - 1);
  } else if (path == "/charges.json") {
    handleChargesJson(c);
  } else if (path == "/live") {
    sendResponse(c, 200, "text/html; charset=utf-8", page, strlen(page));
  } else if (path == "/status") {
    handleStatus(c);
  } else if (path == "/events") {
    handleEvents(c, ip);
  } else if (path == "/history") {
    handleHistory(c);
  } else if (path == "/layout") {
    handleLayout(c);
  } else if (path == "/log") {
    serveSdFile(c, CHANGES_LOG, "application/x-ndjson");
  } else if (path == "/statuslog") {
    serveSdFile(c, STATUS_LOG, "application/x-ndjson");
  } else if (path == "/snaps") {
    handleSnapsList(c, ip);
  } else if (path.startsWith("/snaps/") && safeFileName(path.substring(7))) {
    serveSdFile(c, String(SNAPS_DIR) + "/" + path.substring(7), "image/jpeg");
  } else if (path == "/snapshot.jpg") {
    handleSnapshot(c, ip);
  } else if (path == "/panel.rgb565") {
    handlePanel(c, req, ip);
  } else if (path == "/stream.mjpg") {
    streamTo(c, ip);
  } else {
    sendError(c, 404, "Not found");
    LOG("%s GET %s 404", ip.c_str(), path.c_str());
  }
}

// One task per connection, like the Pi script's ThreadingMixIn.
static void connectionTask(void *arg) {
  WiFiClient *client = static_cast<WiFiClient *>(arg);
  handleConnection(*client);
  client->stop();
  delete client;
  openConnections--;
  vTaskDelete(nullptr);
}

// ------------------------------------------------------------------ WiFi ---

static void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    LOG("WiFi connected: %s, %s (%s), channel %d, RSSI %d dBm", WiFi.localIP().toString().c_str(),
        WiFi.SSID().c_str(), WiFi.BSSIDstr().c_str(), WiFi.channel(), WiFi.RSSI());
  } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    LOG("WiFi disconnected (reason %d)", info.wifi_sta_disconnected.reason);
  }
}

static void startWiFi() {
  WiFi.onEvent(onWiFiEvent);
  WiFi.setHostname(HOSTNAME);  // DHCP name, so the router's DNS knows it (ctek-esp32.lan)
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);  // power saving adds latency and drops frames
  // Mesh networks have several access points with the same name: join the strongest.
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);  // connects in the background; checkWiFi() watches it
}

// Restarts if WiFi stays down too long. Starts mDNS on the first connection.
static void checkWiFi() {
  static uint32_t lastConnectedMs = 0;
  static bool announced = false;
  if (WiFi.status() == WL_CONNECTED) {
    lastConnectedMs = millis();
    if (!announced) {
      announced = true;
      if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", PORT);  // ctek-esp32.local
      configTzTime(TIME_ZONE, "pool.ntp.org", "time.google.com");     // sets the clock in the background
      LOG("Ready on http://%s:%u/ (%s): %dx%d @ %d fps, %.1f s after reset", HOSTNAME, PORT,
          WiFi.localIP().toString().c_str(), frameWidth, frameHeight, FPS, millis() / 1000.0);
    }
  } else if (millis() - lastConnectedMs > WIFI_RESTART_MS) {
    LOG("No WiFi for %u s; restarting", (unsigned)(WIFI_RESTART_MS / 1000));
    ESP.restart();
  }
}

// Prints the latest frame as base64 between BEGIN/END lines.
static void printSnapshot() {
  FramePtr f = currentFrame();
  if (!f) {
    LOG("No frame yet");
    return;
  }
  size_t outLen = 0;
  mbedtls_base64_encode(nullptr, 0, &outLen, f->data, f->len);
  unsigned char *b64 = static_cast<unsigned char *>(heap_caps_malloc(outLen, MALLOC_CAP_SPIRAM));
  if (!b64 || mbedtls_base64_encode(b64, outLen, &outLen, f->data, f->len) != 0) {
    heap_caps_free(b64);
    LOG("Out of memory for the snapshot");
    return;
  }
  Serial.printf("-----BEGIN JPEG %u bytes-----\n", (unsigned)f->len);
  for (size_t i = 0; i < outLen; i += 76) {
    Serial.write(b64 + i, std::min<size_t>(76, outLen - i));
    Serial.write('\n');
  }
  Serial.println("-----END JPEG-----");
  heap_caps_free(b64);
}

static void printSensorState(sensor_t *s) {
  int en = readReg(s, 0x22), e3 = readReg(s, 0x03), e4 = readReg(s, 0x04), gain = readReg(s, 0x50);
  LOG("sensor: 0x22=0x%02x (AEC %s, AGC %s), exp regs 0x03=0x%02x 0x04=0x%02x, gain 0x50=0x%02x", en,
      en & 0x01 ? "on" : "off", en & 0x04 ? "on" : "off", e3, e4, gain);
}

static void printLuma(int x, int y, int w, int h) {
  if (!encodeOnEsp32) {
    LOG("y: needs raw frames (this sensor makes JPEGs itself)");
    return;
  }
  uint32_t before = lumaCount.load();
  lumaRoi[0] = x;
  lumaRoi[1] = y;
  lumaRoi[2] = w;
  lumaRoi[3] = h;
  lumaRequested = true;
  const uint32_t start = millis();
  while (lumaCount.load() == before && millis() - start < 2000) delay(5);
  if (lumaCount.load() == before) {
    LOG("y: no frame within 2 s");
    return;
  }
  LumaStats st;
  {
    std::lock_guard<std::mutex> lock(lumaMutex);
    st = lumaStats;
  }
  char roi[96] = "";
  if (st.roiW > 0)
    snprintf(roi, sizeof roi, "; region %d,%d %dx%d: mean %.1f, max %d, Cb %+.1f, Cr %+.1f", st.roiX, st.roiY,
             st.roiW, st.roiH, st.roiMean, st.roiMax, st.roiCb, st.roiCr);
  LOG("luma mean %.1f, median %d, p99 %d, max %d, saturated %.2f%%%s", st.mean, st.p50, st.p99, st.max,
      st.saturatedPct, roi);
}

// Line commands on the USB serial port (not reachable over the network):
//   s                 latest frame as base64 JPEG
//   y [X Y W H]       brightness statistics of the next raw frame, optionally of a region too
//   r REG / w REG VAL read / write a sensor register (page 0; hex as 0x..)
//   aec 0|1, agc 0|1  auto exposure / auto gain, through the camera driver
//   exp N             manual exposure: registers 0x03 (bits 11-8) and 0x04 (bits 7-0)
//   gain N            global gain register 0x50
//   state             exposure-related register values
//   leds              the charger LED reading, as /status gives it
//   cal / cal save    find the charger LEDs (and save the layout)
static void printDiscovery(const ctek::Discovery &d, bool saved) {
  LOG("discovery: %s%s", d.message, saved ? " (saved)" : "");
  for (int i = 0; i < ctek::kLeds; i++)
    LOG("  %-10s %6.1f,%6.1f  peak %3d  %s", ctek::kNames[i], d.layout.x[i], d.layout.y[i], d.peaks[i],
        d.spotFor[i] >= 0 ? "lit" : d.lit[i] ? "lit (too dim for a spot)" : "");
  LOG("  brightness tuning: %s", tuningResult);
}

static void handleCommand(String line) {
  line.trim();
  char word[8] = "";
  char a[16] = "", b[16] = "";
  int roi[4] = {0, 0, 0, 0};
  sscanf(line.c_str(), "%7s %15s %15s", word, a, b);
  const String cmd(word);
  const long x = strtol(a, nullptr, 0), y = strtol(b, nullptr, 0);
  sensor_t *s = esp_camera_sensor_get();
  if (cmd == "s") {
    printSnapshot();
  } else if (cmd == "y") {
    sscanf(line.c_str(), "%*s %d %d %d %d", &roi[0], &roi[1], &roi[2], &roi[3]);
    printLuma(roi[0], roi[1], roi[2], roi[3]);
  } else if (cmd == "state") {
    printSensorState(s);
  } else if (cmd == "r" && a[0]) {
    LOG("reg 0x%02lx = 0x%02x", x, readReg(s, x));
  } else if (cmd == "w" && b[0]) {
    writeReg(s, x, y);
    LOG("reg 0x%02lx <- 0x%02lx, reads 0x%02x", x, y, readReg(s, x));
  } else if (cmd == "aec" && a[0]) {
    int r = s->set_exposure_ctrl(s, x);
    LOG("set_exposure_ctrl(%ld) returned %d", x, r);
    printSensorState(s);
  } else if (cmd == "agc" && a[0]) {
    int r = s->set_gain_ctrl(s, x);
    LOG("set_gain_ctrl(%ld) returned %d", x, r);
    printSensorState(s);
  } else if (cmd == "exp" && a[0]) {
    writeReg(s, 0x03, (x >> 8) & 0x0f);
    writeReg(s, 0x04, x & 0xff);
    printSensorState(s);
  } else if (cmd == "gain" && a[0]) {
    writeReg(s, 0x50, x & 0xff);
    printSensorState(s);
  } else if (cmd == "leds") {
    char json[1024];
    {
      std::lock_guard<std::mutex> lock(ledMutex);
      readingJson(json, sizeof json, true);
    }
    LOG("%s", json);
  } else if (cmd == "cal") {
    std::unique_lock<std::mutex> busy(calibrateMutex, std::try_to_lock);
    if (!busy.owns_lock()) {
      LOG("discovery already running");
      return;
    }
    ctek::Discovery d;
    bool saved = false;
    if (runDiscovery(d, strcmp(a, "save") == 0, saved)) printDiscovery(d, saved);
    else LOG("discovery failed: %s", d.message);
  } else {
    LOG("commands: s | y [X Y W H] | state | r REG | w REG VAL | aec 0|1 | agc 0|1 | exp N | gain N | leds | "
        "cal [save]");
  }
}

static void serialCommands() {
  static String line;
  while (Serial.available() > 0) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (line.length()) handleCommand(line);
      line = "";
    } else if (line.length() < 40) {
      line += c;
    }
  }
}

// --------------------------------------------------------------- main -----

void setup() {
  Serial.begin(115200);
  LOG("%s camera stream starting (ESP32 Arduino core %d.%d.%d)", HOSTNAME, ESP_ARDUINO_VERSION_MAJOR,
      ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH);
  LOG("PSRAM: %u KB, flash: %u KB, CPU: %u MHz", (unsigned)(ESP.getPsramSize() / 1024),
      (unsigned)(ESP.getFlashChipSize() / 1024), (unsigned)getCpuFrequencyMhz());
  LOG("Firmware %s, built %s %s, running from %s", FW_VERSION, __DATE__, __TIME__,
      esp_ota_get_running_partition() ? esp_ota_get_running_partition()->label : "?");
  startProbation();

  if (!startCamera()) {
    delay(10000);  // like the Pi service's RestartSec=10
    ESP.restart();
  }
  ctek::Layout layout = ctek::defaultLayout();
  const bool stored = loadLayout(layout);
  ledReader.setLayout(layout);
  applyExposure(layout);
  LOG("LED layout: %s (%u lit LEDs, fit error %.1f px, spacing %.1f px, threshold %u, steps 7-8 %u, %s)",
      stored ? "found by discovery, from flash" : "built-in default", layout.matched, layout.rms, layout.pitch,
      layout.threshold, layout.dimThreshold, layout.exposure ? "fixed exposure" : "auto exposure");
  startSd();
  history = static_cast<LedEvent *>(heap_caps_calloc(HISTORY_SIZE, sizeof(LedEvent), MALLOC_CAP_SPIRAM));
  snprintf(page, sizeof page,
           "<!doctype html>\n"
           "<html lang=\"en\">\n"
           "<head>\n"
           "<meta charset=\"utf-8\">\n"
           "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
           "<title>%s camera</title>\n"
           "<style>\n"
           "  body { margin: 0; background: #111; color: #ddd; font-family: system-ui, sans-serif; text-align: center; }\n"
           "  h1 { font-size: 1.1rem; font-weight: 500; margin: 0.8em 0; }\n"
           "  img { max-width: 100%%; height: auto; background: #000; }\n"
           "  a { color: #8ab4f8; }\n"
           "</style>\n"
           "</head>\n"
           "<body>\n"
           "<h1>%s camera &middot; %d&times;%d @ %d fps</h1>\n"
           "<img src=\"stream.mjpg\" width=\"%d\" height=\"%d\" alt=\"Live camera stream\">\n"
           "<p><a href=\"/\">Charger readings</a> &middot; <a href=\"snapshot.jpg\" download>Download snapshot</a></p>\n"
           "</body>\n"
           "</html>\n",
           HOSTNAME, HOSTNAME, frameWidth, frameHeight, FPS, frameWidth, frameHeight);
  // Encoding keeps a core ~85% busy, so it gets core 1 (shared with loop() at the same
  // priority), leaving core 0 to WiFi and the network stack.
  xTaskCreatePinnedToCore(captureTask, "capture", 4096, nullptr, CAPTURE_PRIORITY, nullptr, 1);

  startWiFi();
  server.begin();
  server.setNoDelay(true);
}

static void logStats() {
  static uint32_t lastMs = 0;
  uint32_t now = millis();
  if (now - lastMs < STATS_EVERY_MS) return;
  float secs = (now - lastMs) / 1000.0f;
  lastMs = now;
  uint32_t frames = statFrames.exchange(0);
  uint32_t bytes = statBytes.exchange(0);
  uint32_t encodeUs = statEncodeUs.exchange(0);
  uint32_t ledSamples = statLedSamples.exchange(0);
  char encode[32] = "", leds[64];
  if (encodeOnEsp32 && frames) snprintf(encode, sizeof encode, ", encode %.1f ms", encodeUs / 1000.0f / frames);
  {
    std::lock_guard<std::mutex> lock(ledMutex);
    const ctek::Reading &r = ledReader.reading();
    snprintf(leds, sizeof leds, "step %d, power %s, error %s", r.step, stateName(r.leds[ctek::kPower]),
             stateName(r.leds[ctek::kError]));
  }
  LOG("LEDs %.1f/s (%s); JPEG %.1f fps, %.1f KB/frame%s; %d viewer%s, %d event feed%s; RSSI %d dBm, free RAM %u KB, "
      "free PSRAM %u KB",
      ledSamples / secs, leds, frames / secs, frames ? bytes / 1024.0f / frames : 0.0f, encode, streamClients.load(),
      streamClients.load() == 1 ? "" : "s", eventClients.load(), eventClients.load() == 1 ? "" : "s", WiFi.RSSI(),
      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned)(ESP.getFreePsram() / 1024));
}

// Every STATUS_LOG_EVERY_MS: the full status (reading, WiFi signal, memory) to the card.
// The main loop also accepts connections, so this never waits for the card: if another task is
// using it, the line is tried again on the loop's next pass. On 2026-12-20 it waited behind a
// /snaps listing, and for minutes nothing new could connect.
static void logStatusToCard() {
  static uint32_t lastMs = 0;
  if (!sdOk || millis() - lastMs < STATUS_LOG_EVERY_MS) return;
  char json[1024];
  {
    std::lock_guard<std::mutex> lock(ledMutex);
    readingJson(json, sizeof json, true);
  }
  std::unique_lock<std::mutex> card(sdMutex, std::try_to_lock);
  if (!card.owns_lock()) return;
  lastMs = millis();
  sdUsedMb = SD_MMC.usedBytes() / (1024 * 1024);
  appendLine(STATUS_LOG, json);
}

void loop() {
  WiFiClient client = server.accept();
  if (client) {
    if (openConnections >= MAX_CONNECTIONS) {
      Request req;
      readRequest(client, req);
      sendError(client, 503, "Too many connections");
      client.stop();
    } else {
      WiFiClient *owned = new WiFiClient(client);  // copies share the socket
      openConnections++;
      if (xTaskCreate(connectionTask, "http", 8192, owned, CONNECTION_PRIORITY, nullptr) != pdPASS) {
        openConnections--;
        sendError(*owned, 503, "Out of memory");
        owned->stop();
        delete owned;
      }
    }
  } else {
    delay(10);
  }
  logStats();
  logStatusToCard();
  checkWiFi();
  checkProbation();
  expireUpload();
  serialCommands();
}

/*
  Live MJPEG stream from the ESP32-S3 camera, viewable in any browser.

  The ESP32 counterpart of pi-camera-stream.py: the same URLs, port, picture size
  and frame rate, so the two cameras can be compared side by side.

    http://ctek-esp32:8000/              web page with the live stream
    http://ctek-esp32:8000/stream.mjpg   raw MJPEG stream (VLC, Home Assistant, etc.)
    http://ctek-esp32:8000/snapshot.jpg  latest single frame as a JPEG

  If the camera sensor has its own JPEG encoder (OV2640, OV3660, OV5640) it is
  used. Otherwise (e.g. this board's GC0308) the sensor sends raw YUV422 frames and the ESP32
  compresses them with Espressif's SIMD-optimised esp_new_jpeg encoder.

  Board: Freenove ESP32-S3-WROOM (FNK0085), ESP32-S3-WROOM-1 module with 8 MB
  octal PSRAM, camera wired to the ESP32-S3-EYE pin map. README.md has the build
  and flash commands.
*/
#include <Arduino.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_camera.h>
#include <esp_heap_caps.h>
#include <esp_jpeg_enc.h>
#include <esp_timer.h>
#include <mbedtls/base64.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

#if __has_include("secrets.h")
#include "secrets.h"  // WIFI_SSID and WIFI_PASSWORD; not in git
#else
#error "Copy secrets.h.example to secrets.h and fill in the WiFi name and password"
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
static const int MAX_CONNECTIONS = 6;                  // open HTTP connections, streams included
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
  ~Frame() { heap_caps_free(data); }
};
using FramePtr = std::shared_ptr<const Frame>;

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

static WiFiServer server(PORT);
static char page[1024];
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
    if (lumaRequested.exchange(false)) measureLuma(fb);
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

// Grabs a frame every 1/FPS seconds and publishes it as latestFrame.
static void captureTask(void *) {
  const int64_t frameUs = 1000000 / FPS;
  int64_t nextUs = esp_timer_get_time();
  int failures = 0;
  for (;;) {
    int64_t waitUs = nextUs - esp_timer_get_time();
    if (waitUs > 0) vTaskDelay(pdMS_TO_TICKS(waitUs / 1000));
    nextUs += frameUs;
    if (nextUs < esp_timer_get_time()) nextUs = esp_timer_get_time();  // fell behind: don't try to catch up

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

    std::shared_ptr<Frame> frame = toJpegFrame(fb);
    esp_camera_fb_return(fb);
    if (!frame) continue;

    {
      std::lock_guard<std::mutex> lock(frameMutex);
      frame->seq = latestFrame ? latestFrame->seq + 1 : 1;
      latestFrame = frame;
    }
    frameCond.notify_all();
    statFrames++;
    statBytes += frame->len;
  }
}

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
    case 404: return "Not Found";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    default: return "Error";
  }
}

static bool sendResponse(WiFiClient &c, int code, const char *type, const void *body, size_t len) {
  char head[256];
  int n = snprintf(head, sizeof head,
                   "HTTP/1.1 %d %s\r\n"
                   "Content-Type: %s\r\n"
                   "Content-Length: %u\r\n"
                   "Cache-Control: no-cache, private\r\n"
                   "Connection: close\r\n\r\n",
                   code, reasonPhrase(code), type, (unsigned)len);
  return writeAll(c, head, n) && writeAll(c, body, len);
}

static void sendError(WiFiClient &c, int code, const char *message) {
  char body[160];
  int n = snprintf(body, sizeof body, "<html><body><h1>%d %s</h1><p>%s</p></body></html>\n",
                   code, reasonPhrase(code), message);
  sendResponse(c, code, "text/html; charset=utf-8", body, n);
}

// Reads the request line ("GET /path HTTP/1.1") and skips the headers.
static bool readRequest(WiFiClient &c, String &method, String &path) {
  String line;
  bool inFirstLine = true;
  uint32_t last4 = 0;  // the last four bytes received, to spot the blank line ending the headers
  const uint32_t deadline = millis() + 3000;
  while (c.connected() && (int32_t)(deadline - millis()) > 0) {
    int b = c.read();
    if (b < 0) {
      delay(2);
      continue;
    }
    last4 = (last4 << 8) | (uint8_t)b;
    if (inFirstLine) {
      if (b == '\n') inFirstLine = false;
      else if (b != '\r' && line.length() < 256) line += (char)b;
    }
    if (last4 == 0x0D0A0D0A) {
      int sp1 = line.indexOf(' ');
      int sp2 = line.indexOf(' ', sp1 + 1);
      if (sp1 < 0) return false;
      method = line.substring(0, sp1);
      path = line.substring(sp1 + 1, sp2 < 0 ? line.length() : sp2);
      int q = path.indexOf('?');
      if (q >= 0) path.remove(q);
      return true;
    }
  }
  return false;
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

  int clients = ++streamClients;
  LOG("%s stream started (%d viewer%s)", ip.c_str(), clients, clients == 1 ? "" : "s");
  const uint32_t startMs = millis();
  uint32_t sent = 0, lastSeq = 0;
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

static void handleConnection(WiFiClient &c) {
  String method, path;
  if (!readRequest(c, method, path)) return;
  const String ip = c.remoteIP().toString();

  if (method != "GET") {
    sendError(c, 501, "Only GET is supported");
    LOG("%s %s %s 501", ip.c_str(), method.c_str(), path.c_str());
  } else if (path == "/" || path == "/index.html") {
    sendResponse(c, 200, "text/html; charset=utf-8", page, strlen(page));
    LOG("%s GET %s 200", ip.c_str(), path.c_str());
  } else if (path == "/snapshot.jpg") {
    FramePtr f = currentFrame();
    if (!f) f = nextFrame(0);
    if (f) {
      sendResponse(c, 200, "image/jpeg", f->data, f->len);
      LOG("%s GET %s 200 (%u bytes)", ip.c_str(), path.c_str(), (unsigned)f->len);
    } else {
      sendError(c, 503, "No frame available from camera");
      LOG("%s GET %s 503", ip.c_str(), path.c_str());
    }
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
      LOG("Streaming %dx%d @ %d fps on http://%s:%u/ (%s), %.1f s after reset", frameWidth, frameHeight, FPS,
          HOSTNAME, PORT, WiFi.localIP().toString().c_str(), millis() / 1000.0);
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

// GC0308 registers used for exposure tests (page 0). Raw register access doesn't
// select the page, so select page 0 first.
static int readReg(sensor_t *s, int reg) {
  s->set_reg(s, 0xfe, 0xff, 0x00);
  return s->get_reg(s, reg, 0xff);
}

static void writeReg(sensor_t *s, int reg, int value) {
  s->set_reg(s, 0xfe, 0xff, 0x00);
  s->set_reg(s, reg, 0xff, value);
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
  } else {
    LOG("commands: s | y [X Y W H] | state | r REG | w REG VAL | aec 0|1 | agc 0|1 | exp N | gain N");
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

  if (!startCamera()) {
    delay(10000);  // like the Pi service's RestartSec=10
    ESP.restart();
  }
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
           "<p><a href=\"snapshot.jpg\" download>Download snapshot</a></p>\n"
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
  char encode[32] = "";
  if (encodeOnEsp32 && frames) snprintf(encode, sizeof encode, ", encode %.1f ms", encodeUs / 1000.0f / frames);
  LOG("%.1f fps, %.1f KB/frame%s, %d viewer%s, RSSI %d dBm, free RAM %u KB, free PSRAM %u KB", frames / secs,
      frames ? bytes / 1024.0f / frames : 0.0f, encode, streamClients.load(), streamClients.load() == 1 ? "" : "s",
      WiFi.RSSI(), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
      (unsigned)(ESP.getFreePsram() / 1024));
}

void loop() {
  WiFiClient client = server.accept();
  if (client) {
    if (openConnections >= MAX_CONNECTIONS) {
      String method, path;
      readRequest(client, method, path);
      sendError(client, 503, "Too many connections");
      client.stop();
    } else {
      WiFiClient *owned = new WiFiClient(client);  // copies share the socket
      openConnections++;
      if (xTaskCreate(connectionTask, "http", 6144, owned, CONNECTION_PRIORITY, nullptr) != pdPASS) {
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
  checkWiFi();
  serialCommands();
}

// Reading the CTEK MXS 5.0 charger's LEDs from the camera's raw YUV422 frames.
//
//   Layout     where each of the 14 LEDs is in the picture, the brightness threshold, and the
//              sampling radius. Found by discover(); kept in flash (NVS) across restarts.
//   discover() finds the layout from whichever LEDs are lit, by fitting a model of the front
//              panel to the lit spots. The same algorithm as tools/ctek-leds.ps1 -Discover.
//   Reader     samples every frame, tracks each LED over the last few seconds (on / off /
//              blinking), and works out the charging step, program, power and error.
#pragma once
#include <Arduino.h>

#include <vector>

namespace ctek {

constexpr int kLeds = 14;
enum LedIndex { kError, kPower, kStep1, kStep7 = kStep1 + 6, kStep8, kMotorcycle, kCar, kAgm, kRecond };
extern const char *const kNames[kLeds];       // "error", "power", "step1".."step8", "motorcycle", ...
extern const char *const kStepNames[8];       // "Desulphation" .. "Pulse"
extern const char kShortNames[kLeds][3];      // labels for the overlay: "E", "P", "1".."8", "M", ...

// A raw camera frame: YUV422 stored as Y0 Cb Y1 Cr.
struct Yuv422 {
  const uint8_t *buf;
  int width, height;
  uint8_t y(int x, int yy) const { return buf[((size_t)yy * width + x) * 2]; }
  int cb(int x, int yy) const { return buf[((size_t)yy * width + (x & ~1)) * 2 + 1] - 128; }
  int cr(int x, int yy) const { return buf[((size_t)yy * width + (x & ~1)) * 2 + 3] - 128; }
};

struct Layout {
  uint32_t version = 3;       // 3 added dimThreshold, in what was padding; 2 still loads
  float x[kLeds] = {}, y[kLeds] = {};  // zero until set, so a failed discovery reports valid JSON
  float pitch = 12.4f;        // LED spacing in pixels
  uint8_t threshold = 235;    // peak luma for "lit"
  uint8_t radius = 3;         // pixels around each position to search for the peak
  uint8_t matched = 0;        // lit LEDs the layout was found from (0: the built-in default)
  float rms = 0;              // fit error of the discovery, pixels
  uint32_t calibratedAt = 0;  // unix time of the discovery, 0 if unknown
  uint16_t exposure = 0;      // fixed GC0308 exposure in lines (registers 0x03/0x04); 0 = auto exposure
  uint8_t gain = 0x14;        // global gain (register 0x50) used with the fixed exposure
  uint8_t dimThreshold = 0;   // for steps 7 and 8, the dimmer yellow-green lights; 0 = threshold.
                              // Set by brightness tuning, from step 7's own lit level
  int thresholdFor(int led) const;
};
// Stored in flash as raw bytes: the size must not change, or saved layouts stop loading.
static_assert(sizeof(Layout) == 136, "Layout's size changed: saved layouts would no longer load");
Layout defaultLayout();       // positions found on 2026-12-11, before the camera was moved

uint8_t medianLuma(const Yuv422 &f);
int peakAt(const Yuv422 &f, int cx, int cy, int r);

struct Spot {
  float x, y;
  int area, peak, colour;     // colour: kOrange / kGreen / kRed / kUnknown
  float greenRatio;
};
enum { kUnknown = -1, kOrange = 0, kGreen = 1, kRed = 2 };

// Step 7 is a yellow-green LED whose centre doesn't saturate: under auto exposure it read 247-251
// on 2026-12-12, against 250-255 for the others, so it may make no spot at satLevel 245.
constexpr int kDimStepLevel = 220;       // a step after a lit step reading this much counts as lit
                                         // (an unlit step beside a lit one glows up to ~165)
constexpr int kMaxAutoThreshold = 240;   // threshold ceiling under auto exposure, below step 7

struct Discovery {
  bool ok = false, ambiguous = false;
  char message[96] = "";
  Layout layout;
  int spotFor[kLeds];         // spot matched to each LED, -1 if none
  bool lit[kLeds];            // matched to a spot, or a step light too dim to make one
  int dimLit = 0;             // how many of the latter
  int peaks[kLeds];
  std::vector<Spot> spots;
  float rotationDeg = 0;
  uint32_t ms = 0;            // time taken
};
Discovery discover(const Yuv422 &f, int satLevel = 245);

enum State : uint8_t { kOff, kOn, kBlinking };

struct Reading {
  State leds[kLeds];
  int peaks[kLeds];
  int step = 0;               // 0: no step light lit
  uint8_t background = 0;
  bool valid = false;         // false until enough frames have been seen
  bool sameAs(const Reading &o) const;
  const char *stage() const { return step ? kStepNames[step - 1] : "no step lit"; }
  void mode(char *out, size_t n) const;    // "car+agm", or "none"
  void ledCodes(char *out) const;          // 14 chars + NUL: '1' on, '0' off, 'b' blinking
};

class Reader {
 public:
  static constexpr int kWindow = 40;       // samples per LED (4 s at 10 fps)
  // A blinking light stays blinking until it has been dark this many samples (12 s): a slow blink
  // with short flashes can be lit in under 10% of the window, and without this hold it read as
  // blinking and off by turns. On 2026-12-16 the power light in the charger's energy-save mode
  // (no battery) did so 1,402 times in 80 minutes.
  static constexpr int kBlinkHold = 120;
  void setLayout(const Layout &l);
  const Layout &layout() const { return layout_; }
  // Samples one frame. Returns true if the reading (any LED's state) changed.
  bool sample(const Yuv422 &f);
  const Reading &reading() const { return reading_; }

 private:
  Layout layout_ = defaultLayout();
  uint64_t history_[kLeds] = {};
  uint16_t dark_[kLeds] = {};               // samples since each LED was last lit
  int samples_ = 0;
  Reading reading_ = {};
};

}  // namespace ctek

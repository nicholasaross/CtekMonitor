#include "ctek_panel.h"

#include <algorithm>
#include <cmath>

namespace ctek {

namespace {

enum { kError = 0, kPower = 1, kStep1 = 2, kStep7 = 8, kStep8 = 9 };

struct Rgb {
  int r, g, b;
};

// As on the charger page: the error light red, the green ones (power, steps 7 and 8) green, the
// rest orange; an unlit LED's ring and label grey.
Rgb ledColour(int i) {
  if (i == kError) return {255, 64, 64};
  if (i == kPower || i == kStep7 || i == kStep8) return {68, 255, 68};
  return {255, 160, 48};
}
const Rgb kOffRing = {136, 136, 136}, kOffLabel = {153, 153, 153}, kBlack = {0, 0, 0};

// Room around the LEDs' centres, in LED spacings: the ring and a small border, and below the LEDs
// room for their labels too.
constexpr float kRingRadius = 0.45f;   // as on the charger page
constexpr float kMargin = 0.8f;
constexpr float kMarginBelow = 1.45f;
constexpr float kPi = 3.14159265f;

// The labels, in a 5x7 font: a byte per row, top first, bit 4 the left column.
const uint8_t kGlyphs[kPanelLeds][7] = {
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},  // E
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},  // P
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},  // 1
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},  // 2
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},  // 3
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},  // 4
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},  // 5
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},  // 6
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},  // 7
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},  // 8
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},  // M
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},  // C
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},  // A
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},  // R
};

int clamp8(float v) { return v <= 0 ? 0 : v >= 255 ? 255 : (int)(v + 0.5f); }

// The picture being drawn, as big-endian RGB565.
struct Canvas {
  uint8_t *px;
  int w, h;

  void set(int x, int y, Rgb c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    uint8_t *p = px + ((size_t)y * w + x) * 2;
    p[0] = (uint8_t)((c.r & 0xF8) | (c.g >> 5));
    p[1] = (uint8_t)(((c.g << 3) & 0xE0) | (c.b >> 3));
  }
  Rgb get(int x, int y) const {
    const uint8_t *p = px + ((size_t)y * w + x) * 2;
    const int v = p[0] << 8 | p[1], r = v >> 11, g = (v >> 5) & 63, b = v & 31;
    return {r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2};
  }
  void blend(int x, int y, Rgb c, float a) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    const Rgb o = get(x, y);
    set(x, y, {clamp8(o.r + (c.r - o.r) * a), clamp8(o.g + (c.g - o.g) * a), clamp8(o.b + (c.b - o.b) * a)});
  }
  void fill(int x0, int y0, int x1, int y1, Rgb c) {   // inclusive
    for (int y = std::max(0, y0); y <= std::min(h - 1, y1); y++)
      for (int x = std::max(0, x0); x <= std::min(w - 1, x1); x++) set(x, y, c);
  }
};

// The frame's colour at (fx, fy), in its pixel indices, interpolated between the four nearest
// pixels; black outside it. Each pixel takes its pair's chroma.
Rgb sample(const PanelView &v, float fx, float fy) {
  const int fw = v.frameWidth, fh = v.frameHeight;
  if (fx < -0.5f || fy < -0.5f || fx > fw - 0.5f || fy > fh - 0.5f) return kBlack;
  const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
  const float ax = fx - x0, ay = fy - y0;
  float yy = 0, cb = 0, cr = 0;
  for (int k = 0; k < 4; k++) {
    const int x = std::min(std::max(x0 + (k & 1), 0), fw - 1), y = std::min(std::max(y0 + (k >> 1), 0), fh - 1);
    const float wgt = ((k & 1) ? ax : 1 - ax) * ((k >> 1) ? ay : 1 - ay);
    const uint8_t *row = v.yuv + (size_t)y * fw * 2;
    yy += wgt * row[x * 2];
    cb += wgt * row[(x & ~1) * 2 + 1];
    cr += wgt * row[(x & ~1) * 2 + 3];
  }
  cb -= 128;   // JFIF's full-range conversion, as the JPEG snapshots are encoded
  cr -= 128;
  return {clamp8(yy + 1.402f * cr), clamp8(yy - 0.344136f * cb - 0.714136f * cr), clamp8(yy + 1.772f * cb)};
}

// A ring of radius r and line width lw around (cx, cy), with soft edges; dashed if asked.
void ring(Canvas &c, float cx, float cy, float r, float lw, Rgb col, bool dashed) {
  const float reach = r + lw / 2 + 1;
  const int dashes = std::max(6, (int)std::lround(2 * kPi * r / 6));   // ~3 px dashes and gaps
  for (int y = (int)std::floor(cy - reach); y <= (int)std::ceil(cy + reach); y++)
    for (int x = (int)std::floor(cx - reach); x <= (int)std::ceil(cx + reach); x++) {
      const float dx = x - cx, dy = y - cy;
      const float cover = std::min(1.0f, lw / 2 + 0.5f - std::fabs(std::sqrt(dx * dx + dy * dy) - r));
      if (cover <= 0) continue;
      if (dashed && ((int)((std::atan2(dy, dx) + kPi) / (2 * kPi) * dashes * 2) & 1)) continue;
      c.blend(x, y, col, cover);
    }
}

// LED i's label, fs pixels per font dot, centred on cx below top, outlined in black.
void label(Canvas &c, int i, float cx, float top, int fs, Rgb col) {
  const int x0 = (int)std::lround(cx - 5 * fs / 2.0f), y0 = (int)std::lround(top);
  for (int pass = 0; pass < 2; pass++)
    for (int row = 0; row < 7; row++)
      for (int dot = 0; dot < 5; dot++) {
        if (!(kGlyphs[i][row] & (0x10 >> dot))) continue;
        const int x = x0 + dot * fs, y = y0 + row * fs;
        if (pass == 0) c.fill(x - 1, y - 1, x + fs, y + fs, kBlack);
        else c.fill(x, y, x + fs - 1, y + fs - 1, col);
      }
}

}  // namespace

bool renderPanel(PanelView &v, uint8_t *out) {
  if (!v.yuv || !out || v.frameWidth < 2 || v.frameHeight < 2 || v.width < 8 || v.height < 8 || v.width > 2048 ||
      v.height > 2048 || !(v.pitch > 1 && v.pitch < 1000))
    return false;
  for (int i = 0; i < kPanelLeds; i++)
    if (!std::isfinite(v.x[i]) || !std::isfinite(v.y[i])) return false;

  // Turned by -angle, steps 1-8 lie level: u along them, v down.
  const float angle = v.level ? std::atan2(v.y[kStep8] - v.y[kStep1], v.x[kStep8] - v.x[kStep1]) : 0;
  const float cs = std::cos(angle), sn = std::sin(angle);
  float u[kPanelLeds], w[kPanelLeds];
  float u0 = 1e9f, u1 = -1e9f, w0 = 1e9f, w1 = -1e9f;
  for (int i = 0; i < kPanelLeds; i++) {
    u[i] = v.x[i] * cs + v.y[i] * sn;
    w[i] = -v.x[i] * sn + v.y[i] * cs;
    u0 = std::min(u0, u[i]);
    u1 = std::max(u1, u[i]);
    w0 = std::min(w0, w[i]);
    w1 = std::max(w1, w[i]);
  }
  u0 -= kMargin * v.pitch;
  u1 += kMargin * v.pitch;
  w0 -= kMargin * v.pitch;
  w1 += kMarginBelow * v.pitch;
  // Scaled to fit, centred: the other way, a little more of the surroundings shows.
  const float s = std::min(v.width / (u1 - u0), v.height / (w1 - w0));
  const float uc = (u0 + u1) / 2, wc = (w0 + w1) / 2, oxc = (v.width - 1) / 2.0f, oyc = (v.height - 1) / 2.0f;
  v.angleDeg = angle * 180 / kPi;
  v.scale = s;

  // The camera's picture: each output pixel's place in the frame, stepped along each row.
  Canvas c = {out, v.width, v.height};
  const float stepX = cs / s, stepY = sn / s;   // frame movement per output column
  for (int oy = 0; oy < v.height; oy++) {
    const float uu = uc - oxc / s, ww = wc + (oy - oyc) / s;
    float fx = uu * cs - ww * sn, fy = uu * sn + ww * cs;
    for (int ox = 0; ox < v.width; ox++, fx += stepX, fy += stepY) c.set(ox, oy, sample(v, fx, fy));
  }

  // The rings and labels, where the reader samples each LED.
  const float pitchOut = v.pitch * s, r = kRingRadius * pitchOut;
  const float lwOn = std::max(1.5f, 0.09f * pitchOut), lwOff = std::max(1.0f, 0.045f * pitchOut);
  const int fs = std::min(4, std::max(1, (int)std::lround(pitchOut / 14)));
  for (int i = 0; i < kPanelLeds; i++) {
    const char code = v.codes[i];
    const bool lit = code == '1' || code == 'b';
    const float cx = (u[i] - uc) * s + oxc, cy = (w[i] - wc) * s + oyc, lw = lit ? lwOn : lwOff;
    ring(c, cx, cy, r, lw, lit ? ledColour(i) : kOffRing, code != '1');
    if (pitchOut >= 8) label(c, i, cx, cy + r + lw / 2 + fs, fs, lit ? ledColour(i) : kOffLabel);
  }

  // The green scale, last, so the rings get it too.
  if (v.greenPct != 100) {
    const int pct = std::min(200, std::max(0, v.greenPct));
    for (size_t k = 0; k < (size_t)v.width * v.height; k++) {
      uint8_t *p = out + k * 2;
      const int px = p[0] << 8 | p[1];
      const int g = std::min(63, (((px >> 5) & 63) * pct + 50) / 100);
      const int q = (px & 0xF81F) | g << 5;
      p[0] = (uint8_t)(q >> 8);
      p[1] = (uint8_t)q;
    }
  }
  return true;
}

}  // namespace ctek

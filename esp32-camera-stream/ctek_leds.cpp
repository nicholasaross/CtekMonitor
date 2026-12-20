#include "ctek_leds.h"

#include <esp_heap_caps.h>

#include <algorithm>
#include <cmath>

namespace ctek {

const char *const kNames[kLeds] = {"error", "power", "step1", "step2", "step3", "step4", "step5",
                                   "step6", "step7", "step8", "motorcycle", "car", "agm", "recond"};
const char *const kStepNames[8] = {"Desulphation", "Soft start", "Bulk", "Absorption",
                                   "Analyse", "Recond", "Float", "Pulse"};
const char kShortNames[kLeds][3] = {"E", "P", "1", "2", "3", "4", "5", "6", "7", "8", "M", "C", "A", "R"};

// The front panel: LED centres in the units of CTEK's product photo (step pitch ~27.4).
static const float MX[kLeds] = {448, 448, 573, 600, 628, 655, 683, 710, 738, 765, 628, 656, 684, 711};
static const float MY[kLeds] = {434, 549, 443, 443, 443, 443, 443, 443, 443, 443, 563, 563, 563, 563};
static const float kModelPitch = (765.0f - 573.0f) / 7.0f;
static const int MC[kLeds] = {kRed,    kGreen,  kOrange, kOrange, kOrange, kOrange, kOrange,
                              kOrange, kGreen,  kGreen,  kOrange, kOrange, kOrange, kOrange};

Layout defaultLayout() {
  // Found by discovery on a step-4 picture on 2026-12-11 (camera as first mounted in the box).
  static const float x[kLeds] = {245.7f, 248.1f, 302.1f, 314.3f, 326.9f, 339.0f, 351.6f,
                                 363.8f, 376.4f, 388.5f, 329.4f, 342.0f, 354.6f, 366.8f};
  static const float y[kLeds] = {314.6f, 366.8f, 313.5f, 312.4f, 311.2f, 310.1f, 308.9f,
                                 307.8f, 306.6f, 305.5f, 365.7f, 364.5f, 363.3f, 362.2f};
  Layout l;
  for (int i = 0; i < kLeds; i++) {
    l.x[i] = x[i];
    l.y[i] = y[i];
  }
  l.pitch = 12.4f;
  l.threshold = 234;
  l.radius = 3;
  return l;
}

uint8_t medianLuma(const Yuv422 &f) {
  uint32_t hist[256] = {};
  uint32_t n = 0;
  const size_t len = (size_t)f.width * f.height * 2;
  for (size_t i = 0; i < len; i += 16, n++) hist[f.buf[i]]++;   // every 8th pixel
  uint32_t seen = 0;
  for (int v = 0; v < 256; v++) {
    seen += hist[v];
    if (seen * 2 >= n) return v;
  }
  return 255;
}

int peakAt(const Yuv422 &f, int cx, int cy, int r) {
  int peak = 0;
  for (int y = cy - r; y <= cy + r; y++)
    for (int x = cx - r; x <= cx + r; x++) {
      if (x < 0 || y < 0 || x >= f.width || y >= f.height) continue;
      if ((x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) continue;
      peak = std::max(peak, (int)f.y(x, y));
    }
  return peak;
}

// ------------------------------------------------------------ discovery ---

// Lit LED cores: connected pixels at or above satLevel, with the colour of the halo around each.
static std::vector<Spot> findLitSpots(const Yuv422 &f, int satLevel, uint8_t background) {
  const int w = f.width, h = f.height, n = w * h;
  std::vector<Spot> spots;
  uint8_t *seen = static_cast<uint8_t *>(heap_caps_calloc((n + 7) / 8, 1, MALLOC_CAP_SPIRAM));
  int32_t *stack = static_cast<int32_t *>(heap_caps_malloc((size_t)n * sizeof(int32_t), MALLOC_CAP_SPIRAM));
  if (!seen || !stack) {
    heap_caps_free(seen);
    heap_caps_free(stack);
    return spots;
  }
  auto isSeen = [&](int p) { return seen[p >> 3] & (1 << (p & 7)); };
  auto setSeen = [&](int p) { seen[p >> 3] |= 1 << (p & 7); };
  for (int p0 = 0; p0 < n; p0++) {
    if (isSeen(p0) || f.buf[(size_t)p0 * 2] < satLevel) continue;
    double sx = 0, sy = 0;
    int area = 0, peak = 0, top = 0;
    stack[top++] = p0;
    setSeen(p0);
    while (top > 0) {
      const int p = stack[--top], x = p % w, y = p / w;
      sx += x;
      sy += y;
      area++;
      peak = std::max(peak, (int)f.buf[(size_t)p * 2]);
      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
          const int xx = x + dx, yy = y + dy;
          if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
          const int q = yy * w + xx;
          if (!isSeen(q) && f.buf[(size_t)q * 2] >= satLevel) {
            setSeen(q);
            stack[top++] = q;
          }
        }
    }
    if (area < 2 || area > 2500) continue;
    Spot s = {(float)(sx / area), (float)(sy / area), area, peak, kUnknown, 0};
    const float r0 = std::sqrt(area / (float)M_PI) + 1.5f, r1 = r0 + 4;
    double sr = 0, sg = 0;
    int cnt = 0;
    for (int y = (int)(s.y - r1); y <= (int)(s.y + r1); y++)
      for (int x = (int)(s.x - r1); x <= (int)(s.x + r1); x++) {
        if (x < 0 || y < 0 || x >= w || y >= h) continue;
        const float d = std::sqrt((x - s.x) * (x - s.x) + (y - s.y) * (y - s.y));
        const int lum = f.y(x, y);
        if (d < r0 || d > r1 || lum >= satLevel || lum < background + 20) continue;
        const int cb = f.cb(x, y), cr = f.cr(x, y);
        sr += lum + 1.402f * cr;
        sg += lum - 0.344f * cb - 0.714f * cr;
        cnt++;
      }
    if (cnt >= 5 && sr > 0) {
      s.greenRatio = sg / sr;
      s.colour = s.greenRatio >= 0.9f ? kGreen : s.greenRatio >= 0.45f ? kOrange : kRed;
    }
    spots.push_back(s);
  }
  heap_caps_free(seen);
  heap_caps_free(stack);

  // A lit LED can break into fragments: merge spots closer than two separate LEDs could be.
  // A fragment lies within one diameter of the main piece's centre. Two lit neighbours that
  // don't touch are further apart than that: on 2026-12-12 their raw-frame cores were ~4.9 px
  // in radius, 12.7 px apart, which the "+ 3" gap alone would have merged.
  for (bool merged = true; merged;) {
    merged = false;
    for (size_t i = 0; i < spots.size() && !merged; i++)
      for (size_t j = i + 1; j < spots.size() && !merged; j++) {
        Spot &a = spots[i];
        const Spot &b = spots[j];
        const float ra = std::sqrt(a.area / (float)M_PI), rb = std::sqrt(b.area / (float)M_PI);
        const float d = std::hypot(a.x - b.x, a.y - b.y);
        if (d >= ra + rb + 3 || d >= 2 * std::max(ra, rb)) continue;
        const int area = a.area + b.area;
        a.x = (a.x * a.area + b.x * b.area) / area;
        a.y = (a.y * a.area + b.y * b.area) / area;
        if (b.area > a.area) {
          a.colour = b.colour;
          a.greenRatio = b.greenRatio;
        }
        a.area = area;
        a.peak = std::max(a.peak, b.peak);
        spots.erase(spots.begin() + j);
        merged = true;
      }
  }
  std::sort(spots.begin(), spots.end(), [](const Spot &a, const Spot &b) { return a.area > b.area; });
  if (spots.size() > 24) spots.resize(24);
  return spots;
}

static bool colourFits(int spot, int model) {
  if (spot == kUnknown) return true;
  if (model == kGreen) return spot == kGreen;
  return spot != kGreen;   // orange and red look alike in a bloomed halo
}

// Assigns spots to the projected model points within tol (closest first, one each).
static int assign(const std::vector<Spot> &spots, const float *px, const float *py, float tol,
                  int *spotFor, float &sq, int &colour) {
  struct Pair {
    float d2;
    uint8_t k, m;
  };
  static Pair pairs[24 * kLeds];
  int np = 0;
  const float tol2 = tol * tol;
  for (size_t k = 0; k < spots.size(); k++)
    for (int m = 0; m < kLeds; m++) {
      const float dx = spots[k].x - px[m], dy = spots[k].y - py[m], d2 = dx * dx + dy * dy;
      if (d2 < tol2) pairs[np++] = {d2, (uint8_t)k, (uint8_t)m};
    }
  std::sort(pairs, pairs + np, [](const Pair &a, const Pair &b) { return a.d2 < b.d2; });
  for (int m = 0; m < kLeds; m++) spotFor[m] = -1;
  bool used[24] = {};
  int matched = 0;
  sq = 0;
  colour = 0;
  for (int i = 0; i < np; i++) {
    const Pair &p = pairs[i];
    if (used[p.k] || spotFor[p.m] >= 0) continue;
    used[p.k] = true;
    spotFor[p.m] = p.k;
    matched++;
    sq += p.d2;
    const int c = spots[p.k].colour;
    colour += colourFits(c, MC[p.m]) ? (c == kUnknown ? 0 : 1) : -2;
  }
  return matched;
}

// Steps light cumulatively: count lit steps whose previous step isn't lit.
static int stepGaps(const int *spotFor) {
  int gaps = 0;
  for (int s = kStep1 + 1; s <= kStep8; s++)
    if (spotFor[s] >= 0 && spotFor[s - 1] < 0) gaps++;
  return gaps;
}

// Least squares for t = a*x + b*y + c. Returns false if degenerate.
static bool solveAffine(const std::vector<float> &x, const std::vector<float> &y, const std::vector<float> &t,
                        double out[3]) {
  double A[3][4] = {};
  for (size_t i = 0; i < x.size(); i++) {
    const double row[3] = {x[i], y[i], 1};
    for (int p = 0; p < 3; p++) {
      for (int q = 0; q < 3; q++) A[p][q] += row[p] * row[q];
      A[p][3] += row[p] * t[i];
    }
  }
  for (int c = 0; c < 3; c++) {
    int piv = c;
    for (int r = c + 1; r < 3; r++)
      if (std::fabs(A[r][c]) > std::fabs(A[piv][c])) piv = r;
    for (int k = 0; k < 4; k++) std::swap(A[c][k], A[piv][k]);
    if (std::fabs(A[c][c]) < 1e-9) return false;
    for (int r = 0; r < 3; r++) {
      if (r == c) continue;
      const double f = A[r][c] / A[c][c];
      for (int k = c; k < 4; k++) A[r][k] -= f * A[c][k];
    }
  }
  for (int i = 0; i < 3; i++) out[i] = A[i][3] / A[i][i];
  return true;
}

Discovery discover(const Yuv422 &f, int satLevel) {
  const uint32_t t0 = millis();
  Discovery r;
  for (int m = 0; m < kLeds; m++) r.spotFor[m] = -1, r.peaks[m] = 0, r.lit[m] = false;
  const uint8_t background = medianLuma(f);
  r.spots = findLitSpots(f, satLevel, background);
  const std::vector<Spot> &spots = r.spots;
  if (spots.size() < 2) {
    snprintf(r.message, sizeof r.message, "fewer than 2 lit LEDs found (%u)", (unsigned)spots.size());
    r.ms = millis() - t0;
    return r;
  }

  // Try every pair of spots as every pair of model LEDs. Pass 1 finds the best placement; pass 2
  // finds the best one that moves an LED found lit by more than half a spacing. If that scores as
  // well, the picture doesn't pin the panel down.
  float bestScore = -1e9f, bestSq = 0, rivalScore = -1e9f;
  float best[6] = {}, bestPx[kLeds], bestPy[kLeds], px[kLeds], py[kLeds];
  int bestFor[kLeds], spotFor[kLeds];
  bool found = false;
  for (int pass = 1; pass <= 2; pass++)
    for (size_t i = 0; i < spots.size(); i++) {
      vTaskDelay(1);   // let lower-priority tasks (and the idle task's watchdog) run
      for (size_t j = 0; j < spots.size(); j++) {
        if (i == j) continue;
        const float sdx = spots[j].x - spots[i].x, sdy = spots[j].y - spots[i].y;
        for (int a = 0; a < kLeds; a++)
          for (int b = 0; b < kLeds; b++) {
            if (a == b) continue;
            const float mdx = MX[b] - MX[a], mdy = MY[b] - MY[a], den = mdx * mdx + mdy * mdy;
            // z = (spot vector) / (model vector) as complex numbers: scale and rotation
            const float zr = (sdx * mdx + sdy * mdy) / den, zi = (sdy * mdx - sdx * mdy) / den;
            const float pitch = std::sqrt(zr * zr + zi * zi) * kModelPitch;
            if (pitch < 5 || pitch > 80) continue;
            for (int m = 0; m < kLeds; m++) {
              const float qx = MX[m] - MX[a], qy = MY[m] - MY[a];
              px[m] = spots[i].x + zr * qx - zi * qy;
              py[m] = spots[i].y + zr * qy + zi * qx;
            }
            float sq;
            int colour;
            const int matched = assign(spots, px, py, 0.33f * pitch, spotFor, sq, colour);
            const float score = matched * 10 - stepGaps(spotFor) * 6 + colour;
            if (pass == 1) {
              if (score > bestScore || (score == bestScore && sq < bestSq)) {
                bestScore = score;
                bestSq = sq;
                found = true;
                memcpy(bestFor, spotFor, sizeof bestFor);
                memcpy(bestPx, px, sizeof bestPx);
                memcpy(bestPy, py, sizeof bestPy);
                const float z[6] = {zr, zi, spots[i].x, spots[i].y, MX[a], MY[a]};
                memcpy(best, z, sizeof best);
              }
            } else if (score > rivalScore) {
              float far = 0;
              for (int m = 0; m < kLeds; m++)
                if (bestFor[m] >= 0) far = std::max(far, std::hypot(px[m] - bestPx[m], py[m] - bestPy[m]));
              if (far > 0.5f * pitch) rivalScore = score;
            }
          }
      }
    }
  if (!found) {
    snprintf(r.message, sizeof r.message, "no fit with a plausible LED spacing");
    r.ms = millis() - t0;
    return r;
  }
  memcpy(r.spotFor, bestFor, sizeof bestFor);
  int matched = 0;
  for (int m = 0; m < kLeds; m++)
    if (r.spotFor[m] >= 0) matched++;
  r.ambiguous = rivalScore >= bestScore;

  // Refine by least squares: affine when the matches span two dimensions, else the similarity
  // transform from the search.
  std::vector<float> mx, my, sx, sy;
  float minY = 1e9f, maxY = -1e9f;
  for (int m = 0; m < kLeds; m++)
    if (r.spotFor[m] >= 0) {
      mx.push_back(MX[m]);
      my.push_back(MY[m]);
      sx.push_back(spots[r.spotFor[m]].x);
      sy.push_back(spots[r.spotFor[m]].y);
      minY = std::min(minY, MY[m]);
      maxY = std::max(maxY, MY[m]);
    }
  double ax[3], ay[3];
  const bool affine = mx.size() >= 4 && maxY - minY > 0.5f * kModelPitch && solveAffine(mx, my, sx, ax) &&
                      solveAffine(mx, my, sy, ay);
  Layout &l = r.layout;
  double sq = 0;
  for (int m = 0; m < kLeds; m++) {
    if (affine) {
      l.x[m] = ax[0] * MX[m] + ax[1] * MY[m] + ax[2];
      l.y[m] = ay[0] * MX[m] + ay[1] * MY[m] + ay[2];
    } else {
      const float qx = MX[m] - best[4], qy = MY[m] - best[5];
      l.x[m] = best[2] + best[0] * qx - best[1] * qy;
      l.y[m] = best[3] + best[0] * qy + best[1] * qx;
    }
    if (r.spotFor[m] >= 0) {
      const Spot &s = spots[r.spotFor[m]];
      sq += (s.x - l.x[m]) * (s.x - l.x[m]) + (s.y - l.y[m]) * (s.y - l.y[m]);
    }
  }
  l.matched = matched;
  l.rms = matched ? std::sqrt(sq / matched) : 0;
  l.pitch = std::hypot(l.x[kStep8] - l.x[kStep1], l.y[kStep8] - l.y[kStep1]) / 7;
  r.rotationDeg = std::atan2(l.y[kStep8] - l.y[kStep1], l.x[kStep8] - l.x[kStep1]) * 180 / M_PI;
  l.radius = std::max(2, std::min(6, (int)std::lround(0.25f * l.pitch)));

  // Brightness at every position. A step light too dim to make a spot (step 7) still counts as lit
  // if the step before it is lit and it reads well above any glow.
  for (int m = 0; m < kLeds; m++) {
    r.peaks[m] = peakAt(f, std::lround(l.x[m]), std::lround(l.y[m]), l.radius);
    r.lit[m] = r.spotFor[m] >= 0;
  }
  for (int m = kStep1 + 1; m <= kStep8; m++)
    if (!r.lit[m] && r.lit[m - 1] && r.peaks[m] >= kDimStepLevel) {
      r.lit[m] = true;
      r.dimLit++;
    }

  // Lit LEDs against unlit ones sets the threshold. Unlit LEDs' glow from lit neighbours varies
  // over time, so sit nearer the lit level, but no higher than kMaxAutoThreshold (unless the glow
  // needs it), so that step 7 reads lit even if it wasn't lit now.
  int minLit = 999, maxUnlit = 0;
  for (int m = 0; m < kLeds; m++) {
    const int x = std::lround(l.x[m]), y = std::lround(l.y[m]);
    const bool inside = x >= 0 && y >= 0 && x < f.width && y < f.height;
    if (r.lit[m]) minLit = std::min(minLit, r.peaks[m]);
    else if (inside) maxUnlit = std::max(maxUnlit, r.peaks[m]);
  }
  const bool separated = minLit > maxUnlit + 10;
  const int ceiling = std::min(245, std::max(kMaxAutoThreshold, maxUnlit + 5));
  l.threshold = separated ? std::max(215, std::min(ceiling, (int)std::lround(maxUnlit + 0.75f * (minLit - maxUnlit)))) : 235;

  if (matched < 3) snprintf(r.message, sizeof r.message, "only %d LEDs matched; need 3 or more", matched);
  else if (r.ambiguous) snprintf(r.message, sizeof r.message, "ambiguous: another placement fits equally well");
  else if (r.spotFor[kPower] < 0) snprintf(r.message, sizeof r.message, "power LED not found; check the result");
  else {
    r.ok = true;
    snprintf(r.message, sizeof r.message, "ok");
  }
  if (!separated) strlcat(r.message, "; lit and unlit brightness overlap, threshold left at 235", sizeof r.message);
  if (r.dimLit) strlcat(r.message, "; a step light too dim for a spot counted as lit", sizeof r.message);
  r.ms = millis() - t0;
  return r;
}

// --------------------------------------------------------------- reader ---

bool Reading::sameAs(const Reading &o) const {
  if (valid != o.valid || step != o.step) return false;
  for (int i = 0; i < kLeds; i++)
    if (leds[i] != o.leds[i]) return false;
  return true;
}

void Reading::mode(char *out, size_t n) const {
  out[0] = 0;
  for (int i = kMotorcycle; i <= kRecond; i++) {
    if (leds[i] == kOff) continue;
    if (out[0]) strlcat(out, "+", n);
    strlcat(out, kNames[i], n);
  }
  if (!out[0]) strlcpy(out, "none", n);
}

void Reading::ledCodes(char *out) const {
  for (int i = 0; i < kLeds; i++) out[i] = leds[i] == kOn ? '1' : leds[i] == kBlinking ? 'b' : '0';
  out[kLeds] = 0;
}

int Layout::thresholdFor(int led) const {
  return (led == kStep7 || led == kStep8) && dimThreshold ? dimThreshold : threshold;
}

void Reader::setLayout(const Layout &l) {
  layout_ = l;
  for (auto &h : history_) h = 0;
  for (auto &d : dark_) d = kBlinkHold;    // nothing seen yet: no blink to hold
  samples_ = 0;
  reading_.valid = false;
}

bool Reader::sample(const Yuv422 &f) {
  Reading next = reading_;
  next.background = medianLuma(f);
  samples_ = std::min(samples_ + 1, kWindow);
  const uint64_t mask = (1ULL << samples_) - 1;
  for (int i = 0; i < kLeds; i++) {
    const int peak = peakAt(f, std::lround(layout_.x[i]), std::lround(layout_.y[i]), layout_.radius);
    const bool lit = peak >= layout_.thresholdFor(i) && peak >= next.background + 80;
    next.peaks[i] = peak;
    history_[i] = (history_[i] << 1) | (lit ? 1 : 0);
    dark_[i] = lit ? 0 : (uint16_t)std::min(dark_[i] + 1, (int)kBlinkHold);
    const uint64_t h = history_[i] & mask;
    const int ones = __builtin_popcountll(h);
    const int changes = samples_ > 1 ? __builtin_popcountll((h ^ (h >> 1)) & (mask >> 1)) : 0;
    if (ones * 10 >= samples_ * 9) next.leds[i] = kOn;
    else if (reading_.leds[i] == kBlinking) {
      if (dark_[i] >= kBlinkHold) next.leds[i] = kOff;   // else still blinking: see kBlinkHold
    } else if (ones * 10 <= samples_) next.leds[i] = kOff;
    else if (changes >= 2) next.leds[i] = kBlinking;
    // otherwise mid-change: keep the previous state until the window settles
  }
  next.valid = samples_ >= 10;
  next.step = 0;
  for (int s = 8; s >= 1; s--)
    if (next.leds[kStep1 + s - 1] != kOff) {
      next.step = s;
      break;
    }
  const bool changed = !next.sameAs(reading_);
  reading_ = next;
  return changed;
}

}  // namespace ctek

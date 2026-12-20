// Runs the firmware's LED reader (esp32-camera-stream/ctek_leds.cpp, Reader) on made-up frames, to
// see how it reads blinking lights. Built with MSVC by tools/test-leds.ps1, once from the working
// tree and once from git's copy, so the two can be compared. Not part of the firmware.
//
// The frames are flat grey (luma 28, as on 2026-12-16 with the charger in energy-save mode), with
// each LED drawn as a bright spot (luma 250) at its place in the layout while it's lit. They're
// read 10 times a second, as the capture task does, with a little jitter.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "ctek_leds.h"

using namespace ctek;

namespace {

constexpr int kW = 640, kH = 480;
constexpr double kStep = 0.1;     // seconds per frame: 10 fps
constexpr double kWarmUp = 10;    // seconds before changes count

using LitFn = std::function<bool(int led, double t)>;

struct Run {
  int changes = 0;                                   // after the warm-up
  char last = '0';                                   // power's state at the end
  std::vector<std::pair<double, std::string>> log;   // (time, LED codes) of each change
  std::map<char, std::vector<double>> holds;         // power's state -> how long each spell lasted
};

std::string codes(const Reading &r) {
  char c[kLeds + 1];
  r.ledCodes(c);
  return c;
}

Run simulate(const LitFn &lit, double seconds, double jitterS = 0.01, unsigned seed = 1) {
  std::vector<uint8_t> frame((size_t)kW * kH * 2);
  for (size_t i = 0; i < frame.size(); i += 2) {
    frame[i] = 28;
    frame[i + 1] = 128;
  }
  Layout l = defaultLayout();
  l.threshold = 174;
  Reader reader;
  reader.setLayout(l);
  bool drawn[kLeds] = {};
  auto spot = [&](int led, bool on) {
    const int cx = (int)std::lround(l.x[led]), cy = (int)std::lround(l.y[led]);
    for (int y = cy - 4; y <= cy + 4; y++)
      for (int x = cx - 4; x <= cx + 4; x++)
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 16) frame[((size_t)y * kW + x) * 2] = on ? 250 : 28;
  };
  std::mt19937 rng(seed);
  std::uniform_real_distribution<double> jitter(-jitterS, jitterS);
  Run run;
  char state = 0;
  double since = 0;
  for (int k = 0; k * kStep < seconds; k++) {
    const double t = k * kStep + jitter(rng);
    for (int i = 0; i < kLeds; i++) {
      const bool on = lit(i, t);
      if (on != drawn[i]) spot(i, drawn[i] = on);
    }
    const bool changed = reader.sample({frame.data(), kW, kH});
    const Reading &r = reader.reading();
    if (!r.valid) continue;
    const char p = codes(r)[kPower];
    run.last = p;
    if (p != state) {
      if (state && t >= kWarmUp) run.holds[state].push_back(t - since);
      state = p;
      since = t;
    }
    if (changed && t >= kWarmUp) {
      run.changes++;
      run.log.push_back({t, codes(r)});
    }
  }
  return run;
}

// The median spell of power's state s ('1', '0' or 'b'), in seconds.
double medianHold(const Run &r, char s) {
  auto it = r.holds.find(s);
  if (it == r.holds.end() || it->second.empty()) return 0;
  std::vector<double> v = it->second;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

// A flash of onS seconds every periodS seconds, from phase.
LitFn flashing(int led, double periodS, double onS, double phase = 0.37) {
  return [=](int i, double t) { return i == led && std::fmod(t + phase, periodS) < onS; };
}

}  // namespace

int main() {
  // 1. The power light flashing with no battery (energy-save mode), as on 16 Dec: changes per
  // minute over an hour, for each flash period and length.
  const double periods[] = {1, 1.5, 2, 2.5, 3, 3.5, 4, 5, 6, 7, 8, 10};
  const double ons[] = {0.1, 0.2, 0.3, 0.4, 0.5, 0.7, 1.0};
  std::printf("1. Power flashing, everything else dark: reading changes in an hour, and power's state at\n");
  std::printf("   the end (b blinking, 0 off)\n");
  std::printf("   (16 Dec, 12:56:52-14:17:19: 1,402 changes in 80.5 min = 1,045 an hour, blinking and off\n");
  std::printf("   spells both lasting a median of 2 s)\n");
  std::printf("   period \\ lit for:");
  for (double on : ons) std::printf(" %6.1f s", on);
  std::printf("\n");
  int worst = 0;
  for (double p : periods) {
    std::printf("   %5.1f s          ", p);
    for (double on : ons) {
      if (on >= p) {
        std::printf("        -");
        continue;
      }
      const Run r = simulate(flashing(kPower, p, on), 3600 + kWarmUp);
      std::printf(" %7d%c", r.changes, r.last);
      worst = std::max(worst, r.changes);
    }
    std::printf("\n");
  }
  std::printf("   most changes in any case: %d\n", worst);

  // 1b. The cases nearest 16 Dec's figures, with how long each spell lasted.
  std::printf("\n   Spells (median s) where it flips: blinking / off\n");
  for (double p : {2.5, 3.0, 3.5, 4.0, 5.0})
    for (double on : {0.3, 0.4, 0.5}) {
      const Run r = simulate(flashing(kPower, p, on), 3600 + kWarmUp);
      if (r.changes == 0) continue;
      std::printf("   every %.1f s, lit %.1f s: %5.1f changes/min, blinking %.1f s, off %.1f s\n", p, on,
                  r.changes / 60.0, medianHold(r, 'b'), medianHold(r, '0'));
    }

  // 2. Lights that must read as before.
  std::printf("\n2. Lights that must read as before (changes after the first 10 s)\n");
  const int floatLeds[] = {kPower, kStep1, kStep1 + 1, kStep1 + 2, kStep1 + 3, kStep1 + 4, kStep1 + 5, kStep7, kCar, kAgm};
  const Run steady = simulate([&](int i, double) { return std::find(std::begin(floatLeds), std::end(floatLeds), i) != std::end(floatLeds); }, 600);
  std::printf("   Float, steady for 10 min: %d changes, reading %s\n", steady.changes,
              steady.log.empty() ? "unchanged" : steady.log.back().second.c_str());
  const Run fast = simulate(flashing(kError, 1.0, 0.5), 600);
  std::printf("   Error light blinking at 1 Hz, half on: %d changes after it settled%s\n", fast.changes,
              fast.changes ? "" : " (blinking throughout)");
  const Run fast2 = simulate(flashing(kStep8, 2.0, 0.5), 600);
  std::printf("   Step 8 lit 0.5 s every 2 s: %d changes\n", fast2.changes);

  // 3. How long a change takes to show.
  std::printf("\n3. How long a change takes to show\n");
  auto report = [](const char *what, const Run &r) {
    std::printf("   %s:", what);
    for (auto &c : r.log) std::printf("  %.1f s -> power %c", c.first, c.second[kPower]);
    std::printf("\n");
  };
  report("Power on 20-60 s, then off", simulate([](int i, double t) { return i == kPower && t >= 20 && t < 60; }, 80));
  report("Power blinking 1 Hz 20-60 s, then off",
         simulate([](int i, double t) { return i == kPower && t >= 20 && t < 60 && std::fmod(t, 1.0) < 0.5; }, 80));
  report("Power blinking 1 Hz 20-60 s, then on",
         simulate([](int i, double t) { return i == kPower && t >= 20 && (t >= 60 || std::fmod(t, 1.0) < 0.5); }, 80));
  report("Power flashing 0.4 s every 3 s from 20 s, then off at 60 s",
         simulate([](int i, double t) { return i == kPower && t >= 20 && t < 60 && std::fmod(t, 3.0) < 0.4; }, 90));
  report("Power flashing 0.6 s every 7 s from 20 s, then off at 80 s",
         simulate([](int i, double t) { return i == kPower && t >= 20 && t < 80 && std::fmod(t, 7.0) < 0.6; }, 110));

  // 4. Stray lit frames on an unlit light: single frames at random.
  std::printf("\n4. Single stray lit frames on the motorcycle light, for an hour\n");
  for (double every : {30.0, 10.0, 3.0}) {
    std::mt19937 rng(7);
    std::bernoulli_distribution stray(kStep / every);
    std::map<long, bool> lit;
    const Run r = simulate(
        [&](int i, double t) {
          if (i != kMotorcycle) return false;
          const long k = std::lround(t / kStep);
          auto it = lit.find(k);
          return it != lit.end() ? it->second : (lit[k] = stray(rng));
        },
        3600 + kWarmUp);
    std::printf("   one every %.0f s on average: %d changes\n", every, r.changes);
  }
  return 0;
}

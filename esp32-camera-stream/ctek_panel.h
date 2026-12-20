// ctek_panel.h - the charger's LEDs as a picture for the CYD display (/panel.rgb565): the part of a
// raw camera frame around the 14 LEDs, turned so steps 1-8 lie level, scaled to fit, with a ring on
// each LED's position in the reader's colours: solid if lit, dashed if blinking, dashed grey if off.
//
// No Arduino code, so it also builds on a PC: tools/panel-host-test.cpp runs it on a snapshot.
#pragma once

#include <cstdint>

namespace ctek {

constexpr int kPanelLeds = 14;   // the reader's order: error, power, steps 1-8, motorcycle, car, AGM, recond

struct PanelView {
  // The raw frame: YUV422 stored as Y0 Cb Y1 Cr.
  const uint8_t *yuv = nullptr;
  int frameWidth = 0, frameHeight = 0;
  // Each LED's position in the frame, and their spacing, from the layout.
  float x[kPanelLeds] = {}, y[kPanelLeds] = {};
  float pitch = 0;
  char codes[kPanelLeds + 1] = "00000000000000";   // the reading: '1' on, '0' off, 'b' blinking
  // The picture to make.
  int width = 320, height = 159;
  int greenPct = 100;   // green scale, in percent: the CYD's TFT shows green strongly
  bool level = true;    // turn the picture so steps 1-8 lie level
  // Set by renderPanel.
  float angleDeg = 0;   // the turn applied, in degrees
  float scale = 0;      // picture pixels per frame pixel
};

// Writes width x height big-endian RGB565 pixels (as the CYD's display takes them) to out, row by
// row. False, and nothing written, if the frame, layout or size make no sense.
bool renderPanel(PanelView &v, uint8_t *out);

}  // namespace ctek

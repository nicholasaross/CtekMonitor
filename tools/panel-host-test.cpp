// Runs the firmware's LED panel picture (esp32-camera-stream/ctek_panel.cpp, behind /panel.rgb565)
// on a JPEG snapshot, to see it without the ESP32. Built with MSVC by tools/test-panel.ps1; Windows
// only (GDI+ reads the JPEG and writes the PNG). Not part of the firmware.
//
//   panel-host-test SNAPSHOT.jpg LAYOUT.json CODES OUT.png [--size 320x159] [--green 90] [--flat]
//                   [--zoom 2] [--raw OUT.rgb565]
//
// LAYOUT.json: the ESP32's /layout. CODES: the reading's 14 LED codes, as /status's "leds".
// The snapshot is turned back into the YUV422 frame the camera sent (its JPEG compression stays).
#define NOMINMAX
#include <windows.h>

#include <algorithm>
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "ctek_panel.h"

#pragma comment(lib, "gdiplus.lib")

static std::wstring wide(const char *s) {
  std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0), 0);
  MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], (int)w.size());
  return w;
}

// Reads n numbers after "name":[ (or one after "name":) in a JSON text.
static bool numbers(const std::string &json, const char *name, float *out, int n) {
  const std::string key = std::string("\"") + name + "\":";
  size_t at = json.find(key);
  if (at == std::string::npos) return false;
  const char *p = json.c_str() + at + key.size();
  if (*p == '[') p++;
  for (int i = 0; i < n; i++) {
    char *end;
    out[i] = std::strtof(p, &end);
    if (end == p) return false;
    p = end;
    while (*p == ',' || *p == ' ') p++;
  }
  return true;
}

static bool pngClsid(CLSID *clsid) {
  UINT count = 0, size = 0;
  Gdiplus::GetImageEncodersSize(&count, &size);
  std::vector<uint8_t> buf(size);
  auto *info = reinterpret_cast<Gdiplus::ImageCodecInfo *>(buf.data());
  Gdiplus::GetImageEncoders(count, size, info);
  for (UINT i = 0; i < count; i++)
    if (wcscmp(info[i].MimeType, L"image/png") == 0) {
      *clsid = info[i].Clsid;
      return true;
    }
  return false;
}

static int run(int argc, char **argv) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: panel-host-test SNAPSHOT.jpg LAYOUT.json CODES OUT.png [--size WxH] [--green N] "
                         "[--flat] [--zoom N] [--raw OUT.rgb565]\n");
    return 2;
  }
  ctek::PanelView v;
  int zoom = 2;
  const char *raw = nullptr;
  for (int i = 5; i < argc; i++) {
    if (!std::strcmp(argv[i], "--size") && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &v.width, &v.height);
    else if (!std::strcmp(argv[i], "--green") && i + 1 < argc) v.greenPct = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--zoom") && i + 1 < argc) zoom = std::max(1, std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--raw") && i + 1 < argc) raw = argv[++i];
    else if (!std::strcmp(argv[i], "--flat")) v.level = false;
    else {
      std::fprintf(stderr, "unknown option %s\n", argv[i]);
      return 2;
    }
  }

  std::ifstream lf(argv[2]);
  std::stringstream ls;
  ls << lf.rdbuf();
  const std::string layout = ls.str();
  if (!numbers(layout, "pitch", &v.pitch, 1) || !numbers(layout, "x", v.x, ctek::kPanelLeds) ||
      !numbers(layout, "y", v.y, ctek::kPanelLeds)) {
    std::fprintf(stderr, "can't read pitch, x and y from %s\n", argv[2]);
    return 1;
  }
  if (std::strlen(argv[3]) != ctek::kPanelLeds) {
    std::fprintf(stderr, "CODES must be 14 characters\n");
    return 2;
  }
  std::memcpy(v.codes, argv[3], ctek::kPanelLeds);

  // The snapshot, back to YUV422 (Y0 Cb Y1 Cr), with JFIF's conversion and each pair's mean chroma.
  Gdiplus::Bitmap snap(wide(argv[1]).c_str());
  if (snap.GetLastStatus() != Gdiplus::Ok) {
    std::fprintf(stderr, "can't read %s\n", argv[1]);
    return 1;
  }
  const int fw = snap.GetWidth() & ~1, fh = snap.GetHeight();
  Gdiplus::Rect all(0, 0, fw, fh);
  Gdiplus::BitmapData bd;
  snap.LockBits(&all, Gdiplus::ImageLockModeRead, PixelFormat24bppRGB, &bd);
  std::vector<uint8_t> yuv((size_t)fw * fh * 2);
  for (int y = 0; y < fh; y++) {
    const uint8_t *row = static_cast<const uint8_t *>(bd.Scan0) + (ptrdiff_t)y * bd.Stride;
    for (int x = 0; x < fw; x += 2) {
      float cb = 0, cr = 0;
      for (int k = 0; k < 2; k++) {
        const float b = row[(x + k) * 3], g = row[(x + k) * 3 + 1], r = row[(x + k) * 3 + 2];
        yuv[((size_t)y * fw + x + k) * 2] = (uint8_t)std::lround(0.299f * r + 0.587f * g + 0.114f * b);
        cb += -0.168736f * r - 0.331264f * g + 0.5f * b;
        cr += 0.5f * r - 0.418688f * g - 0.081312f * b;
      }
      yuv[((size_t)y * fw + x) * 2 + 1] = (uint8_t)std::clamp(std::lround(128 + cb / 2), 0L, 255L);
      yuv[((size_t)y * fw + x) * 2 + 3] = (uint8_t)std::clamp(std::lround(128 + cr / 2), 0L, 255L);
    }
  }
  snap.UnlockBits(&bd);
  v.yuv = yuv.data();
  v.frameWidth = fw;
  v.frameHeight = fh;

  std::vector<uint8_t> out((size_t)v.width * v.height * 2);
  const auto t0 = std::chrono::steady_clock::now();
  if (!ctek::renderPanel(v, out.data())) {
    std::fprintf(stderr, "renderPanel refused the frame or layout\n");
    return 1;
  }
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::printf("%dx%d, turned %.1f deg, scale %.2f (LED spacing %.1f px), %.1f ms on this PC\n", v.width, v.height,
              v.angleDeg, v.scale, v.pitch * v.scale, ms);

  if (raw) {
    std::ofstream rf(raw, std::ios::binary);
    rf.write(reinterpret_cast<const char *>(out.data()), (std::streamsize)out.size());
  }
  // The PNG, each pixel zoom x zoom, from the RGB565 as sent.
  Gdiplus::Bitmap png(v.width * zoom, v.height * zoom, PixelFormat24bppRGB);
  Gdiplus::Rect area(0, 0, v.width * zoom, v.height * zoom);
  png.LockBits(&area, Gdiplus::ImageLockModeWrite, PixelFormat24bppRGB, &bd);
  for (int y = 0; y < v.height * zoom; y++) {
    uint8_t *row = static_cast<uint8_t *>(bd.Scan0) + (ptrdiff_t)y * bd.Stride;
    for (int x = 0; x < v.width * zoom; x++) {
      const uint8_t *p = &out[((size_t)(y / zoom) * v.width + x / zoom) * 2];
      const int px = p[0] << 8 | p[1], r = px >> 11, g = (px >> 5) & 63, b = px & 31;
      row[x * 3] = (uint8_t)(b << 3 | b >> 2);
      row[x * 3 + 1] = (uint8_t)(g << 2 | g >> 4);
      row[x * 3 + 2] = (uint8_t)(r << 3 | r >> 2);
    }
  }
  png.UnlockBits(&bd);
  CLSID clsid;
  if (!pngClsid(&clsid) || png.Save(wide(argv[4]).c_str(), &clsid) != Gdiplus::Ok) {
    std::fprintf(stderr, "can't write %s\n", argv[4]);
    return 1;
  }
  std::printf("saved %s\n", argv[4]);
  return 0;
}

int main(int argc, char **argv) {
  Gdiplus::GdiplusStartupInput in;
  ULONG_PTR token;
  Gdiplus::GdiplusStartup(&token, &in, nullptr);
  const int rc = run(argc, argv);
  Gdiplus::GdiplusShutdown(token);
  return rc;
}

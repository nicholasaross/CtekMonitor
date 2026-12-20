// Stand-in for the Arduino core's Arduino.h, so the firmware's ctek_leds.cpp builds on a PC with
// MSVC (tools/test-leds.ps1). Only what that file uses.
#pragma once

#define _USE_MATH_DEFINES   // M_PI, which MSVC's <cmath> gives only on request
#include <intrin.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#define __builtin_popcountll(x) ((int)__popcnt64(x))

inline uint32_t millis() {
  using namespace std::chrono;
  return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// FreeRTOS: discovery yields to other tasks now and then; on a PC there are none to yield to.
inline void vTaskDelay(uint32_t) {}

// BSD's bounded string copies, which the ESP32's C library has and MSVC's doesn't.
inline size_t strlcpy(char *dst, const char *src, size_t n) {
  const size_t len = std::strlen(src);
  if (n) {
    const size_t k = len < n - 1 ? len : n - 1;
    std::memcpy(dst, src, k);
    dst[k] = 0;
  }
  return len;
}
inline size_t strlcat(char *dst, const char *src, size_t n) {
  const size_t used = strnlen(dst, n);
  return used == n ? n + std::strlen(src) : used + strlcpy(dst + used, src, n - used);
}

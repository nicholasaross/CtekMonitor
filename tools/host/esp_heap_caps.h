// Stand-in for ESP-IDF's esp_heap_caps.h, so the firmware's ctek_leds.cpp builds on a PC
// (tools/test-leds.ps1): PSRAM allocations become ordinary ones.
#pragma once

#include <cstddef>
#include <cstdlib>

#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_8BIT 0

inline void *heap_caps_malloc(size_t n, unsigned) { return std::malloc(n); }
inline void *heap_caps_calloc(size_t n, size_t size, unsigned) { return std::calloc(n, size); }
inline void heap_caps_free(void *p) { std::free(p); }

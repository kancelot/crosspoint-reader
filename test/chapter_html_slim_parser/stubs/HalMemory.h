#pragma once

#include <Arduino.h>

#include <cstddef>

struct HalMemory {
  struct HeapStats {
    size_t freeBytes;
    size_t totalBytes;
    size_t minFreeBytes;
    size_t largestBlockBytes;
  };
  static HeapStats getDefaultHeap() { return {ESP.getFreeHeap(), 0, 0, ESP.getMaxAllocHeap()}; }
};

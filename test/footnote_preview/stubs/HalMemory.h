#pragma once
#include <cstddef>
// Host stub: heap values tests can lower to exercise the guard.
class HalMemory {
 public:
  struct HeapStats {
    size_t freeBytes;
    size_t totalBytes;
    size_t minFreeBytes;
    size_t largestBlockBytes;
  };
  static inline HeapStats defaultHeap{512 * 1024, 512 * 1024, 512 * 1024, 256 * 1024};
  static HeapStats getDefaultHeap() { return defaultHeap; }
};

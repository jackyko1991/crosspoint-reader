#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
inline bool sdFontFailPsram = false;
class HalMemory {
 public:
  struct HeapStats {
    size_t freeBytes;
    size_t totalBytes;
    size_t minFreeBytes;
    size_t largestBlockBytes;
  };
  using PsramBuffer = std::unique_ptr<uint8_t[]>;
  // Empty, so heap checks see the ESP stub's internal-heap values the tests set.
  static HeapStats getPsramHeap() { return {}; }
  static PsramBuffer allocatePsram(size_t bytes) {
    return sdFontFailPsram ? nullptr : PsramBuffer(new (std::nothrow) uint8_t[bytes]);
  }
};

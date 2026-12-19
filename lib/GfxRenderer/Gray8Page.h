#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "GlyphBitmap.h"

// An 8-bit gray page in physical panel coordinates: one byte per pixel,
// 0 black .. 255 white. Panels with a multi-level waveform show it as real
// gray. Callers rotate logical coordinates; this only bounds-checks.
class Gray8Page {
 public:
  Gray8Page() = default;
  Gray8Page(uint8_t* buffer, int width, int height) : buf_(buffer), width_(width), height_(height) {}

  uint8_t* data() const { return buf_; }
  int width() const { return width_; }
  int height() const { return height_; }

  void clear(const uint8_t level) const {
    if (buf_) memset(buf_, level, static_cast<size_t>(width_) * height_);
  }

  void set(const int x, const int y, const uint8_t level) const {
    if (inside(x, y)) buf_[index(x, y)] = level;
  }

  // Black ink only darkens the page and white ink only lightens it, so
  // overlapping anti-aliased edges keep the strongest ink.
  void blend(const int x, const int y, const uint8_t level, const bool black) const {
    if (!inside(x, y)) return;
    uint8_t& p = buf_[index(x, y)];
    if (black) {
      p = std::min(p, level);
    } else {
      p = std::max<uint8_t>(p, 255 - level);
    }
  }

  // Inclusive physical rectangle, clipped to the page.
  void fillRect(int x0, int y0, int x1, int y1, const uint8_t level) const {
    if (!buf_) return;
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, width_ - 1);
    y1 = std::min(y1, height_ - 1);
    if (x1 < x0 || y1 < y0) return;
    for (int y = y0; y <= y1; ++y) memset(buf_ + index(x0, y), level, x1 - x0 + 1);
  }

  // Copies n levels starting at (x, y), stepping (stepX, stepY) per pixel.
  // The caller clips; a run with an end outside the page is dropped whole.
  void writeRun(const int x, const int y, const int stepX, const int stepY, const uint8_t* src, const int n) const {
    if (n <= 0 || !inside(x, y) || !inside(x + (n - 1) * stepX, y + (n - 1) * stepY)) return;
    uint8_t* dst = buf_ + index(x, y);
    const ptrdiff_t step = static_cast<ptrdiff_t>(stepY) * width_ + stepX;
    for (int i = 0; i < n; ++i, dst += step) *dst = src[i];
  }

  void invert() const {
    if (!buf_) return;
    for (size_t i = 0, n = static_cast<size_t>(width_) * height_; i < n; ++i) buf_[i] = 255 - buf_[i];
  }

  // Draws a 1- or 2-bit glyph placed by a physical frame. levels[i] is the
  // gray for ink strength i (0 strongest .. 3 none); 1-bit ink uses levels[0].
  void drawGlyph(const uint8_t* bitmap, const int width, const int height, const bool twoBit,
                 const glyphBitmap::Frame& frame, const glyphBitmap::Clip& clip, const uint8_t levels[4],
                 const bool black) const {
    (void)height;
    for (int gy = clip.top; gy < clip.bottom; ++gy) {
      for (int gx = clip.left; gx < clip.right; ++gx) {
        const int pos = gy * width + gx;
        const uint8_t raw = twoBit ? (bitmap[pos >> 2] >> ((3 - (pos & 3)) * 2)) & 0x3
                                   : (((bitmap[pos >> 3] >> (7 - (pos & 7))) & 1) ? 3 : 0);
        if (raw == 0) continue;
        blend(frame.x + gx * frame.dxX + gy * frame.dyX, frame.y + gx * frame.dxY + gy * frame.dyY, levels[3 - raw],
              black);
      }
    }
  }

 private:
  bool inside(const int x, const int y) const { return buf_ && x >= 0 && y >= 0 && x < width_ && y < height_; }
  size_t index(const int x, const int y) const { return static_cast<size_t>(y) * width_ + x; }

  uint8_t* buf_ = nullptr;
  int width_ = 0;
  int height_ = 0;
};

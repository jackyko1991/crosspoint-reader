#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

#include "DitherUtils.h"

// .px8 image cache (CROSSPOINT_GRAY8_IMAGES): an image decoded at its page
// size, one byte per pixel (0 black .. 255 white), for true gray pages.
// Layout: "PX8" + version, width and height (uint16 LE), then rows.
namespace px8 {

constexpr size_t HEADER_SIZE = 8;
constexpr uint8_t VERSION = 2;  // 2: progressive JPEGs at full detail

inline void writeHeader(uint8_t out[HEADER_SIZE], const uint16_t width, const uint16_t height) {
  out[0] = 'P';
  out[1] = 'X';
  out[2] = '8';
  out[3] = VERSION;
  out[4] = width & 0xFF;
  out[5] = width >> 8;
  out[6] = height & 0xFF;
  out[7] = height >> 8;
}

inline bool readHeader(const uint8_t in[HEADER_SIZE], uint16_t& width, uint16_t& height) {
  if (in[0] != 'P' || in[1] != 'X' || in[2] != '8' || in[3] != VERSION) return false;
  width = static_cast<uint16_t>(in[4] | in[5] << 8);
  height = static_cast<uint16_t>(in[6] | in[7] << 8);
  return width != 0 && height != 0;
}

inline std::string pathFor(const std::string& imagePath) {
  const size_t dot = imagePath.rfind('.');
  const size_t slash = imagePath.rfind('/');
  const bool hasExtension = dot != std::string::npos && (slash == std::string::npos || dot > slash);
  return (hasExtension ? imagePath.substr(0, dot) : imagePath) + ".px8";
}

// Ordered-dither ink for the B/W framebuffer copy of a gray image.
inline bool bwInk(const uint8_t gray, const int x, const int y) { return gray < bayer4x4[y & 3][x & 3] * 16 + 8; }

enum class JpegFrame : uint8_t { Unknown, Baseline, Progressive };

// Finds the frame (SOF) marker of a JPEG by walking its segment headers.
// readAt(offset, out, n) returns false past the end of the data.
template <typename ReadAt>
JpegFrame jpegFrame(const ReadAt& readAt) {
  uint8_t b[4];
  if (!readAt(0, b, 2) || b[0] != 0xFF || b[1] != 0xD8) return JpegFrame::Unknown;
  size_t pos = 2;
  for (int segments = 0; segments < 256; ++segments) {
    if (!readAt(pos, b, 2) || b[0] != 0xFF) return JpegFrame::Unknown;
    const uint8_t marker = b[1];
    if (marker == 0xFF) {  // fill byte
      ++pos;
      continue;
    }
    if (marker == 0xC0 || marker == 0xC1) return JpegFrame::Baseline;
    if (marker == 0xC2) return JpegFrame::Progressive;
    const bool otherFrame = marker >= 0xC3 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC;
    if (otherFrame || marker == 0xDA || marker == 0xD9) return JpegFrame::Unknown;
    if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {  // no length
      pos += 2;
      continue;
    }
    if (!readAt(pos + 2, b + 2, 2)) return JpegFrame::Unknown;
    pos += 2 + (b[2] << 8 | b[3]);
  }
  return JpegFrame::Unknown;
}

// The smallest progressive decode scale (1, 2, 4 or 8) whose ceil(w / s) x
// ceil(h / s) result still covers the target, so resampling only shrinks.
inline int lumaScale(const int width, const int height, const int targetWidth, const int targetHeight) {
  int scale = 1;
  while (scale < 8 && (width + 2 * scale - 1) / (2 * scale) >= targetWidth &&
         (height + 2 * scale - 1) / (2 * scale) >= targetHeight) {
    scale *= 2;
  }
  return scale;
}

// Resizes gray pixels: area average when shrinking both ways, otherwise
// bilinear.
inline void resample(const uint8_t* src, const int sw, const int sh, uint8_t* dst, const int tw, const int th) {
  if (sw == tw && sh == th) {
    std::copy_n(src, static_cast<size_t>(sw) * sh, dst);
    return;
  }
  if (sw >= tw && sh >= th) {
    for (int y = 0; y < th; ++y) {
      const int y0 = static_cast<int>(static_cast<int64_t>(y) * sh / th);
      const int y1 = std::max(y0 + 1, static_cast<int>(static_cast<int64_t>(y + 1) * sh / th));
      for (int x = 0; x < tw; ++x) {
        const int x0 = static_cast<int>(static_cast<int64_t>(x) * sw / tw);
        const int x1 = std::max(x0 + 1, static_cast<int>(static_cast<int64_t>(x + 1) * sw / tw));
        uint32_t sum = 0;
        for (int sy = y0; sy < y1; ++sy) {
          const uint8_t* row = src + static_cast<size_t>(sy) * sw;
          for (int sx = x0; sx < x1; ++sx) sum += row[sx];
        }
        const uint32_t n = static_cast<uint32_t>((y1 - y0) * (x1 - x0));
        dst[static_cast<size_t>(y) * tw + x] = static_cast<uint8_t>((sum + n / 2) / n);
      }
    }
    return;
  }
  // Pixel centres, 16.16 fixed point, clamped to the source edges.
  const auto sourceAt = [](const int d, const int sn, const int tn) {
    const int64_t v = ((2 * static_cast<int64_t>(d) + 1) * sn * 65536) / (2 * tn) - 32768;
    return static_cast<int32_t>(std::clamp<int64_t>(v, 0, static_cast<int64_t>(sn - 1) * 65536));
  };
  for (int y = 0; y < th; ++y) {
    const int32_t fy = sourceAt(y, sh, th);
    const int y0 = fy >> 16;
    const int y1 = std::min(y0 + 1, sh - 1);
    const uint32_t wy = fy & 0xFFFF;
    for (int x = 0; x < tw; ++x) {
      const int32_t fx = sourceAt(x, sw, tw);
      const int x0 = fx >> 16;
      const int x1 = std::min(x0 + 1, sw - 1);
      const uint32_t wx = fx & 0xFFFF;
      const uint8_t* r0 = src + static_cast<size_t>(y0) * sw;
      const uint8_t* r1 = src + static_cast<size_t>(y1) * sw;
      const uint64_t top = r0[x0] * (65536 - wx) + r0[x1] * wx;
      const uint64_t bottom = r1[x0] * (65536 - wx) + r1[x1] * wx;
      dst[static_cast<size_t>(y) * tw + x] =
          static_cast<uint8_t>((top * (65536 - wy) + bottom * wy + (1ull << 31)) >> 32);
    }
  }
}

}  // namespace px8

#pragma once

#include <HalStorage.h>

class Print;
class ZipFile;

class JpegToBmpConverter {
  static bool jpegFileToBmpStreamInternal(HalFile& jpegFile, Print& bmpOut, int targetWidth, int targetHeight,
                                          bool oneBit, bool crop = true);

 public:
  static bool jpegFileToBmpStream(HalFile& jpegFile, Print& bmpOut, bool crop = true);
  // Convert with custom target size (for thumbnails)
  static bool jpegFileToBmpStreamWithSize(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight);
  // Convert to 1-bit BMP (black and white only, no grays) for fast home screen rendering
  // Decode a JPEG held in memory to an 8-bit grayscale BMP of `targetHeight`
  // rows (width from the aspect ratio, capped at targetMaxWidth), box-resampled,
  // auto-levelled (1st..99th percentile) and gamma-adjusted (>1 darkens
  // midtones). For panels that show true gray levels.
  static bool jpegBytesToGray8Bmp(const uint8_t* jpg, size_t size, Print& bmpOut, int targetMaxWidth,
                                  int targetHeight, float gamma);
  static bool jpegFileTo1BitBmpStreamWithSize(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth,
                                              int targetMaxHeight);
};

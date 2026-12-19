#ifdef CROSSPOINT_GRAY8_IMAGES
#include "ProgressiveJpegGray8.h"

#include <Arduino.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>

#include "Gray8ImageFile.h"

// All stb allocations go to PSRAM.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(bytes) HalMemory::psramMalloc(bytes)
#define STBI_REALLOC(buffer, bytes) HalMemory::psramRealloc(buffer, bytes)
#define STBI_FREE(buffer) HalMemory::psramFree(buffer)
#include <stb_image.h>

namespace px8 {

bool isProgressiveJpeg(const std::string& path) {
  HalFile file;
  if (!Storage.openFileForRead("IMG", path, file)) return false;
  const auto readAt = [&file](const size_t offset, uint8_t* out, const size_t n) {
    return file.seekSet(offset) && file.read(out, n) == static_cast<int>(n);
  };
  const bool progressive = jpegFrame(readAt) == JpegFrame::Progressive;
  file.close();
  return progressive;
}

bool decodeProgressiveJpeg(const std::string& path, uint8_t* out, const int width, const int height) {
  const unsigned long t0 = millis();
  HalFile file;
  if (!Storage.openFileForRead("IMG", path, file)) return false;
  // stb decodes from memory: the whole file goes to PSRAM for the decode.
  const size_t size = file.size();
  HalMemory::PsramBuffer data = HalMemory::allocatePsram(size);
  const bool read = data && file.read(data.get(), size) == static_cast<int>(size);
  file.close();
  int w = 0, h = 0, comp = 0;
  if (!read || !stbi_info_from_memory(data.get(), static_cast<int>(size), &w, &h, &comp)) return false;

  // The patched decoder allocates, per 8x8 luma block (MCUs pad to 16 px):
  // one block of an 8-byte mask plus 2 * (8 / scale)^2 bytes of coefficients,
  // an 8-byte mask per chroma block, and then the output. RGB or CMYK files
  // decode at full size; if PSRAM runs out, stb fails and the caller falls
  // back to JPEGDEC's preview.
  const uint64_t blocks = static_cast<uint64_t>((w + 15) / 16 * 2) * ((h + 15) / 16 * 2);
  const auto lumaBlock = [blocks](const int s) { return blocks * (8 + 2 * (8 / s) * (8 / s)); };
  const auto total = [&](const int s) {
    return lumaBlock(s) + 2 * blocks * 8 + static_cast<uint64_t>((w + s - 1) / s) * ((h + s - 1) / s);
  };
  const auto psram = HalMemory::getPsramHeap();
  const auto fits = [&](const int s) {
    return lumaBlock(s) <= static_cast<uint64_t>(psram.largestBlockBytes) * 9 / 10 &&
           total(s) <= static_cast<uint64_t>(psram.freeBytes) * 8 / 10;
  };
  int scale = lumaScale(w, h, width, height);
  while (scale < 8 && !fits(scale)) scale *= 2;
  if (!fits(scale)) {
    LOG_ERR("IMG", "Progressive %dx%d: too large for PSRAM", w, h);
    return false;
  }

  stbi__jpeg_luma_only_request = 1;
  stbi__jpeg_luma_scale_request = scale;
  uint8_t* pixels = stbi_load_from_memory(data.get(), static_cast<int>(size), &w, &h, &comp, 1);
  stbi__jpeg_luma_scale_request = 1;
  stbi__jpeg_luma_only_request = 0;
  data.reset();
  if (!pixels) {
    LOG_ERR("IMG", "Progressive decode failed: %s", stbi_failure_reason());
    return false;
  }
  resample(pixels, w, h, out, width, height);
  stbi_image_free(pixels);
  LOG_DBG("IMG", "Progressive JPEG at 1/%d (%dx%d) -> %dx%d in %lums", scale, w, h, width, height, millis() - t0);
  return true;
}

}  // namespace px8
#endif  // CROSSPOINT_GRAY8_IMAGES

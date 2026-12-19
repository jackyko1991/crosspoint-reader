// True gray image pages (CROSSPOINT_GRAY8_IMAGES): the upstream decoders
// write 8-bit gray into a PSRAM buffer that is saved as a .px8 file next to
// the extracted image; pages draw from that file.
#ifdef CROSSPOINT_GRAY8_IMAGES
#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "Epub/converters/Gray8ImageFile.h"
#include "Epub/converters/ImageDecoderFactory.h"
#include "Epub/converters/ProgressiveJpegGray8.h"
#include "ImageBlock.h"

namespace {
bool hasExtension(const std::string& path, const char* ext) {
  const size_t n = strlen(ext);
  if (path.size() < n) return false;
  for (size_t i = 0; i < n; ++i) {
    if (tolower(static_cast<unsigned char>(path[path.size() - n + i])) != ext[i]) return false;
  }
  return true;
}

// Opens a .px8 file and checks it holds exactly width x height pixels.
bool openPx8(const std::string& path, const int width, const int height, HalFile& file) {
  if (!Storage.exists(path.c_str()) || !Storage.openFileForRead("IMG", path, file)) return false;
  uint8_t header[px8::HEADER_SIZE];
  uint16_t w = 0, h = 0;
  const size_t expected = px8::HEADER_SIZE + static_cast<size_t>(width) * height;
  if (file.read(header, sizeof(header)) != static_cast<int>(sizeof(header)) || !px8::readHeader(header, w, h) ||
      w != width || h != height || file.size() != expected) {
    file.close();
    return false;
  }
  return true;
}

// The last image decoded or drawn stays in PSRAM (at most one screen, ~518 KB,
// freed when the reader closes), so a looked-ahead page draws both of its
// passes without SD reads.
struct Px8Slot {
  HalMemory::PsramBuffer pixels;
  std::string path;
  int width = 0;
  int height = 0;

  bool holds(const std::string& p, const int w, const int h) const {
    return pixels && width == w && height == h && path == p;
  }
  void keep(HalMemory::PsramBuffer buffer, const std::string& p, const int w, const int h) {
    pixels = std::move(buffer);
    path = p;
    width = w;
    height = h;
  }
  void release() {
    pixels.reset();
    path.clear();
  }
};
Px8Slot slot;

// Images whose decode failed, so turns don't retry them at once. A failure
// can be a passing shortage of heap, so it is retried after a while.
constexpr unsigned long FAILURE_RETRY_MS = 60 * 1000;
struct FailedImage {
  std::string path;
  unsigned long atMs;
};
std::vector<FailedImage> failedImages;

// Loads a .px8 file into the slot; false leaves the slot empty.
bool loadSlot(const std::string& path, const int width, const int height) {
  slot.release();
  HalFile file;
  if (!openPx8(path, width, height, file)) return false;
  const size_t bytes = static_cast<size_t>(width) * height;
  HalMemory::PsramBuffer pixels = HalMemory::allocatePsram(bytes);
  const bool loaded = pixels && file.read(pixels.get(), bytes) == static_cast<int>(bytes);
  file.close();
  if (!loaded) return false;
  slot.keep(std::move(pixels), path, width, height);
  return true;
}
}  // namespace

void ImageBlock::releaseGray8Cache() {
  slot.release();
  failedImages.clear();
  failedImages.shrink_to_fit();
}

bool ImageBlock::gray8Failed() const {
  const auto it = std::find_if(failedImages.begin(), failedImages.end(),
                               [this](const FailedImage& f) { return f.path == imagePath; });
  return it != failedImages.end() && millis() - it->atMs < FAILURE_RETRY_MS;
}

bool ImageBlock::canDecodeGray8() const {
  return hasExtension(imagePath, ".jpg") || hasExtension(imagePath, ".jpeg") || hasExtension(imagePath, ".png");
}

bool ImageBlock::hasGray8Cache() const {
  if (slot.holds(px8::pathFor(imagePath), width, height)) return true;
  HalFile file;
  if (!openPx8(px8::pathFor(imagePath), width, height, file)) return false;
  file.close();
  return true;
}

void ImageBlock::extractIfNeeded() const {
  if (!srcPath.empty() && extractFn && !Storage.exists(imagePath.c_str())) {
    if (!extractFn(extractCtx, srcPath.c_str(), imagePath.c_str())) {
      LOG_ERR("IMG", "Lazy extraction failed: %s", srcPath.c_str());
    }
  }
}

bool ImageBlock::decodeGray8(const GfxRenderer& renderer, bool (*abort)()) const {
  if (!canDecodeGray8() || width <= 0 || height <= 0 || gray8Failed()) return false;
  const unsigned long t0 = millis();
  extractIfNeeded();
  ImageToFramebufferDecoder* decoder = ImageDecoderFactory::getDecoder(imagePath);
  if (!decoder) return false;

  // One byte per pixel at page size (at most one screen, ~518 KB); kept in the slot.
  slot.release();
  const size_t bytes = static_cast<size_t>(width) * height;
  HalMemory::PsramBuffer pixels = HalMemory::allocatePsram(bytes);
  if (!pixels) {
    LOG_ERR("IMG", "OOM: gray8 image %dx%d", width, height);
    return false;
  }
  memset(pixels.get(), 0xFF, bytes);

  // JPEGDEC shows progressive JPEGs at 1/8 detail: their fallback when stb
  // cannot decode them (e.g. CMYK files, or short of PSRAM at 1/8 scale).
  bool decoded = !hasExtension(imagePath, ".png") && px8::isProgressiveJpeg(imagePath) &&
                 px8::decodeProgressiveJpeg(imagePath, pixels.get(), width, height);
  if (!decoded) {
    RenderConfig config;
    config.x = 0;
    config.y = 0;
    config.maxWidth = width;
    config.maxHeight = height;
    config.useExactDimensions = true;
    config.gray8Out = pixels.get();
    config.gray8Abort = abort;
    // The decoders take a non-const renderer but only read its geometry here.
    decoded = decoder->decodeToFramebuffer(imagePath, const_cast<GfxRenderer&>(renderer), config);
  }
  if (!decoded) {
    if (abort && abort()) return false;
    LOG_ERR("IMG", "Gray8 decode failed: %s", imagePath.c_str());
    const auto it = std::find_if(failedImages.begin(), failedImages.end(),
                                 [this](const FailedImage& f) { return f.path == imagePath; });
    if (it != failedImages.end()) {
      it->atMs = millis();
    } else {
      failedImages.push_back({imagePath, millis()});
    }
    return false;
  }
  const unsigned long tDecoded = millis();

  const std::string path = px8::pathFor(imagePath);
  HalFile file;
  if (!Storage.openFileForWrite("IMG", path, file)) return false;
  uint8_t header[px8::HEADER_SIZE];
  px8::writeHeader(header, width, height);
  const bool written = file.write(header, sizeof(header)) == sizeof(header) && file.write(pixels.get(), bytes) == bytes;
  file.close();
  if (!written) {
    Storage.remove(path.c_str());
    return false;
  }
  LOG_DBG("IMG", "Gray8 %dx%d: decode %lums, save %lums", width, height, tDecoded - t0, millis() - tDecoded);
  slot.keep(std::move(pixels), path, width, height);
  return true;
}

bool ImageBlock::renderGray8(GfxRenderer& renderer, const int x, const int y) const {
  const std::string path = px8::pathFor(imagePath);
  if (!slot.holds(path, width, height) && !loadSlot(path, width, height)) return false;
  const bool gray = renderer.getRenderMode() == GfxRenderer::GRAY8;
  for (int row = 0; row < height; ++row) {
    const uint8_t* line = slot.pixels.get() + static_cast<size_t>(row) * width;
    if (gray) {
      renderer.drawGray8Row(x, y + row, line, width);
      continue;
    }
    for (int c = 0; c < width; ++c) {
      if (px8::bwInk(line[c], x + c, y + row)) renderer.drawPixel(x + c, y + row, true);
    }
  }
  return true;
}
#endif  // CROSSPOINT_GRAY8_IMAGES

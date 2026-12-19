// True 8-bit gray page rendering (CROSSPOINT_T5S3_RENDER). Upstream drawing code
// only hooks in here; without the flag this file is empty.
#ifdef CROSSPOINT_T5S3_RENDER
#include <Logging.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "GfxRenderer.h"

bool GfxRenderer::supportsGray8() const { return display.supportsGray8(); }

bool GfxRenderer::beginGray8(const uint8_t darkGray, const uint8_t lightGray) {
  if (!supportsGray8()) return false;
  if (!gray8Buffer_) {
    // One byte per pixel (518 KB on the T5 S3), kept so page turns don't
    // fragment PSRAM by allocating it again.
    const size_t bytes = static_cast<size_t>(panelWidth) * panelHeight;
    gray8Buffer_ = HalMemory::allocatePsram(bytes);
    if (!gray8Buffer_) {
      LOG_ERR("GFX", "OOM: gray8 page (%u bytes)", static_cast<unsigned>(bytes));
      return false;
    }
    gray8_ = Gray8Page(gray8Buffer_.get(), panelWidth, panelHeight);
  }
  gray8_.clear(255);
  gray8Levels_[1] = darkGray;
  gray8Levels_[2] = lightGray;
  renderMode = GRAY8;
  return true;
}

bool GfxRenderer::displayGray8Buffer() {
  renderMode = BW;
  if (!gray8Buffer_) return false;
  return display.displayGray8Region(gray8_.data(), 0, 0, panelWidth, panelHeight, freeink::Gray8Waveform::Text);
}

void GfxRenderer::drawGray8Row(const int x, const int y, const uint8_t* gray, const int count) const {
  if (renderMode != GRAY8 || y < std::max(0, clipTop_) || y >= std::min(getScreenHeight(), clipBottom_)) return;
  const int from = std::max({x, clipLeft_, 0});
  const int to = std::min({x + count, clipRight_, getScreenWidth()});
  if (from >= to) return;
  // Rotation is rigid: one physical start and step serve the whole row.
  int px, py, nx, ny;
  toPhysical(from, y, &px, &py);
  toPhysical(from + 1, y, &nx, &ny);
  gray8_.writeRun(px, py, nx - px, ny - py, gray + (from - x), to - from);
}

void GfxRenderer::setGray8Logical(const int x, const int y, const uint8_t level) const {
  if (x < clipLeft_ || y < clipTop_ || x >= clipRight_ || y >= clipBottom_) return;
  int px, py;
  toPhysical(x, y, &px, &py);
  gray8_.set(px, py, level);
}

// Same fit and crop as drawBitmap(), but each pixel keeps its full luminance.
bool GfxRenderer::drawBitmapGray8(const Bitmap& bitmap, const int x, const int y, const int maxWidth,
                                  const int maxHeight, const float cropX, const float cropY,
                                  const bool whiteAsTransparent) const {
  const int width = bitmap.getWidth();
  const int height = bitmap.getHeight();
  const int cropPixX = static_cast<int>(std::floor(width * cropX / 2.0f));
  const int cropPixY = static_cast<int>(std::floor(height * cropY / 2.0f));
  const float croppedWidth = (1.0f - cropX) * static_cast<float>(width);
  const float croppedHeight = (1.0f - cropY) * static_cast<float>(height);
  float scale = 1.0f;
  bool bounded = false;
  if (maxWidth > 0 && croppedWidth > 0.0f) {
    scale = static_cast<float>(maxWidth) / croppedWidth;
    bounded = true;
  }
  if (maxHeight > 0 && croppedHeight > 0.0f) {
    const float hs = static_cast<float>(maxHeight) / croppedHeight;
    scale = bounded ? std::min(scale, hs) : hs;
    bounded = true;
  }
  if (!bounded || scale > 1.0f) scale = 1.0f;

  // One gray row plus one raw file row; freed on return.
  auto scratch = std::unique_ptr<uint8_t[]>(new (std::nothrow) uint8_t[width + bitmap.getRowBytes()]);
  if (!scratch) {
    LOG_ERR("GFX", "OOM: gray8 bitmap rows");
    return false;
  }
  uint8_t* gray = scratch.get();
  uint8_t* fileRow = gray + width;
  for (int row = cropPixY; row < height - cropPixY; ++row) {
    const int screenY = y + static_cast<int>(std::floor((row - cropPixY) * scale));
    if (screenY >= getScreenHeight()) break;
    if (screenY < 0) continue;
    if (bitmap.readRowGray(row, gray, fileRow) != BmpReaderError::Ok) return false;
    for (int col = cropPixX; col < width - cropPixX; ++col) {
      const int screenX = x + static_cast<int>(std::floor((col - cropPixX) * scale));
      if (screenX >= getScreenWidth()) break;
      if (screenX < 0) continue;
      if (whiteAsTransparent && gray[col] >= 0xF0) continue;
      setGray8Logical(screenX, screenY, gray[col]);
    }
  }
  return true;
}
#endif  // CROSSPOINT_T5S3_RENDER

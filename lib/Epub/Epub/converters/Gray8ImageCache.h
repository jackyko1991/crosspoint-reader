#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

class GfxRenderer;

// Full-quality 8-bit gray image path for panels that can show real gray
// (renderer.supportsGray8(), e.g. LilyGo T5 S3).
//
// The stock path decodes straight into 2-bit pixels (4 levels, Bayer dither)
// and, for progressive JPEGs, only at 1/8 resolution (JPEGDEC decodes DC
// coefficients only), which shows up as visible 8x8 tiles. This path instead:
//   * decodes baseline JPEGs with JPEGDEC (power-of-two pre-scale) and
//     progressive JPEGs / PNGs fully with stb_image, into PSRAM;
//   * area-resamples to the laid-out size, auto-levels + gamma;
//   * caches the result as `<image>.pxg` (versioned header, 8 bpp) on SD and
//     keeps the last few images in PSRAM so the B/W and gray passes of a page
//     don't re-read the SD card;
//   * draws a 1-bit ordered dither in BW mode (the fast preview) and the full
//     8-bit luminance in GRAY8 mode.
//
// Enabled per board with -DEPUB_IMAGE_GRAY8=1.
#ifndef EPUB_IMAGE_GRAY8
#define EPUB_IMAGE_GRAY8 0
#endif

// Gamma applied after auto-levels, x10 (16 = 1.6). >1 darkens mid-tones,
// which the ED047TC1 renders on the light side.
#ifndef EPUB_IMAGE_GRAY8_GAMMA10
#define EPUB_IMAGE_GRAY8_GAMMA10 16
#endif

namespace Gray8ImageCache {

// True when a valid .pxg for this image and size exists on SD (or in RAM).
bool hasCache(const std::string& imagePath, int width, int height);

// Draws the image at (x, y) scaled to width x height in the renderer's current
// mode, decoding + caching it first if needed. False when the image can't be
// handled here (unsupported format, not enough PSRAM, decode error): the
// caller then falls back to the stock 2-bit path.
bool render(GfxRenderer& renderer, const std::string& imagePath, int x, int y, int width, int height);

// Full-quality decode resampled to exactly width x height, no tone mapping.
// Returns a PSRAM buffer the caller releases with free(), or nullptr.
uint8_t* decodeRaw(const std::string& imagePath, int width, int height);

// Auto-levels (1st..99th percentile) + gamma, in place.
void toneMap(uint8_t* img, size_t n, float gamma);

// .pxg writes of newly decoded images are deferred off the render path. Call
// flushPendingSaves() when idle (no render in flight) and before sleep.
// Look-ahead support: is the image already decoded in PSRAM; and make it so
// (load .pxg or decode) without drawing. prepare() returns false on failure.
bool isInRam(const std::string& imagePath, int width, int height);
bool prepare(const std::string& imagePath, int width, int height);

bool hasPendingSaves();
void flushPendingSaves();

}  // namespace Gray8ImageCache

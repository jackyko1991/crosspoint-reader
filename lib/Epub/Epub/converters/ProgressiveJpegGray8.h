#pragma once

#ifdef CROSSPOINT_GRAY8_IMAGES
#include <cstdint>
#include <string>

// Progressive JPEGs in full detail for gray8 pages. JPEGDEC decodes only
// their 1/8-scale DC scan; this decodes luma with a patched stb_image at the
// smallest scale that still covers the page size, then resamples.
namespace px8 {
bool isProgressiveJpeg(const std::string& path);
// Writes width x height gray into out. False when the file can't be read or
// PSRAM can't hold the decode.
bool decodeProgressiveJpeg(const std::string& path, uint8_t* out, int width, int height);
}  // namespace px8
#endif

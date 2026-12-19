#pragma once

#if defined(CROSSPOINT_GRAY8_IMAGES) && !defined(CROSSPOINT_GRAY8)
#error "CROSSPOINT_GRAY8_IMAGES needs CROSSPOINT_GRAY8"
#endif
#include <HalStorage.h>

#include <memory>
#include <string>

#include "Block.h"

class ImageBlock final : public Block {
 public:
  ImageBlock(const std::string& imagePath, const std::string& srcPath, int16_t width, int16_t height);
  ~ImageBlock() override = default;

  int16_t getWidth() const { return width; }
  int16_t getHeight() const { return height; }

  bool hasValidCache() const;
  bool needsDecode() const;
  void renderPlaceholder(GfxRenderer& renderer, int x, int y) const;
  static void clearRenderFailures();

  // A page render draws its image up to ~13 times (BW double-refresh plus every
  // grayscale band pass), and each draw streams the whole .pxc off SD. The
  // first draw caches the pixel payload in RAM (chunked, heap-gated, falls back
  // to streaming when it doesn't fit); the reader calls this when the page
  // render completes so nothing stays resident between pages.
  static void releaseRenderCache();

  // Lazy extraction hook: the section build only header-probes images for their
  // dimensions; the file at imagePath is extracted out of the book on first
  // render, via this callback (function pointer + context, not std::function —
  // this is render-loop code). Registered by the reader activity that owns the
  // Epub, cleared on its exit.
  using ExtractFn = bool (*)(void* ctx, const char* srcPath, const char* destPath);
  static void setExtractor(void* ctx, ExtractFn fn);

  BlockType getType() override { return IMAGE_BLOCK; }
  bool isEmpty() override { return false; }

  void render(GfxRenderer& renderer, const int x, const int y);
  bool serialize(HalFile& file);
  static std::unique_ptr<ImageBlock> deserialize(HalFile& file);

#ifdef CROSSPOINT_GRAY8_IMAGES
  // True gray image pages: the image decoded once at page size into an 8-bit
  // .px8 file, drawn in full gray on GRAY8 pages and dithered on the B/W copy.
  bool canDecodeGray8() const;  // JPEG or PNG
  bool hasGray8Cache() const;
  // A failed decode is not retried for a minute. abort, when given, is asked
  // during the decode; true stops it without counting as a failure.
  bool decodeGray8(const GfxRenderer& renderer, bool (*abort)() = nullptr) const;
  bool gray8Failed() const;
  // While on, render() draws from the .px8 file (or a placeholder) instead
  // of the upstream 2-bit path. Set by the reader around a true gray page,
  // on the render path only (not thread-safe).
  static void setGray8Pages(bool on) { gray8Pages = on; }
  static void releaseGray8Cache();  // the image kept in PSRAM and failure memo
#endif

 private:
  std::string imagePath;
  std::string srcPath;  // book-internal source href; empty once known-extracted
  int16_t width;
  int16_t height;

  static void* extractCtx;
  static ExtractFn extractFn;
#ifdef CROSSPOINT_GRAY8_IMAGES
  static inline bool gray8Pages = false;
  void extractIfNeeded() const;
  bool renderGray8(GfxRenderer& renderer, int x, int y) const;
#endif
};

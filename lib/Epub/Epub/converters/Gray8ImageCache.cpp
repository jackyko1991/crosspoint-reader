#include "Gray8ImageCache.h"

#if EPUB_IMAGE_GRAY8

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <JPEGDEC.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

#include "DirectPixelWriter.h"
#include "DitherUtils.h"

namespace {

// Large buffers come from PSRAM only: falling back to the internal heap for a
// multi-MB decode would starve the rest of the firmware. A failed allocation
// just makes stb_image / the caller give up and use the stock path.
void* psAlloc(size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return (p || n > 32768) ? p : malloc(n);
}
void* psRealloc(void* p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

}  // namespace

// stb_image: JPEG (baseline + progressive) and PNG only, decoding from memory
// into PSRAM.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(sz) psAlloc(sz)
#define STBI_REALLOC(p, newsz) psRealloc(p, newsz)
#define STBI_FREE(p) free(p)
#include <stb_image.h>

namespace {

// Header: 'P','X','G',version, u16 width, u16 height, u8 tone tag, u8 reserved.
// The tone tag records the tone mapping baked into the pixels, so changing
// EPUB_IMAGE_GRAY8_GAMMA10 makes old files a cache miss (rebuilt on view).
constexpr uint8_t kMagic[4] = {'P', 'X', 'G', 2};
constexpr size_t kHeaderSize = 10;
constexpr uint8_t kToneTag = static_cast<uint8_t>(EPUB_IMAGE_GRAY8_GAMMA10);
constexpr size_t kIoChunk = 4096;                  // SD I/O via an internal-RAM bounce buffer
constexpr size_t kRamCacheBytes = 3u << 19;        // PSRAM kept for recently drawn images
constexpr int kRamCacheEntries = 4;

struct PsFree {
  void operator()(uint8_t* p) const { free(p); }
};
using PsBuf = std::unique_ptr<uint8_t, PsFree>;

PsBuf allocBuf(size_t n) { return PsBuf(static_cast<uint8_t*>(psAlloc(n))); }

uint64_t pathHash(const std::string& s) {
  uint64_t h = 14695981039346656037ull;
  for (char c : s) h = (h ^ static_cast<uint8_t>(c)) * 1099511628211ull;
  return h;
}

std::string pxgPath(const std::string& imagePath) {
  const size_t dot = imagePath.rfind('.');
  return (dot == std::string::npos ? imagePath : imagePath.substr(0, dot)) + ".pxg";
}

// --- Small PSRAM LRU of decoded images --------------------------------------
struct RamEntry {
  uint64_t hash = 0;
  int w = 0, h = 0;
  uint32_t lastUse = 0;
  PsBuf buf;
  // Non-empty: freshly decoded, its .pxg not yet written. The SD write is
  // deferred off the page-render path (flushPendingSaves() when idle) and
  // forced before the entry is dropped.
  std::string pendingPath;
};
RamEntry ramCache[kRamCacheEntries];
uint32_t useCounter = 0;

void savePxg(const std::string& path, const uint8_t* data, int w, int h);

void releaseEntry(RamEntry& e) {
  if (!e.pendingPath.empty() && e.buf) savePxg(e.pendingPath, e.buf.get(), e.w, e.h);
  e.pendingPath.clear();
  e.buf.reset();
}

RamEntry* ramFind(uint64_t hash, int w, int h) {
  for (auto& e : ramCache) {
    if (e.buf && e.hash == hash && e.w == w && e.h == h) {
      e.lastUse = ++useCounter;
      return &e;
    }
  }
  return nullptr;
}

RamEntry* ramInsert(uint64_t hash, int w, int h, PsBuf buf) {
  const size_t bytes = static_cast<size_t>(w) * h;
  if (bytes > kRamCacheBytes) return nullptr;
  auto used = [] {
    size_t s = 0;
    for (auto& e : ramCache)
      if (e.buf) s += static_cast<size_t>(e.w) * e.h;
    return s;
  };
  // Evict least recently used entries until the new one fits.
  while (true) {
    RamEntry* victim = nullptr;
    bool freeSlot = false;
    for (auto& e : ramCache) {
      if (!e.buf) {
        freeSlot = true;
        continue;
      }
      if (!victim || e.lastUse < victim->lastUse) victim = &e;
    }
    if (freeSlot && used() + bytes <= kRamCacheBytes) break;
    if (!victim) break;
    releaseEntry(*victim);
  }
  for (auto& e : ramCache) {
    if (!e.buf) {
      e.hash = hash;
      e.w = w;
      e.h = h;
      e.lastUse = ++useCounter;
      e.buf = std::move(buf);
      return &e;
    }
  }
  return nullptr;
}

// --- .pxg file --------------------------------------------------------------
bool readHeader(HalFile& f, int& w, int& h) {
  uint8_t hdr[kHeaderSize];
  if (f.read(hdr, sizeof(hdr)) != static_cast<int>(sizeof(hdr))) return false;
  if (memcmp(hdr, kMagic, sizeof(kMagic)) != 0) return false;
  w = hdr[4] | (hdr[5] << 8);
  h = hdr[6] | (hdr[7] << 8);
  if (hdr[8] != kToneTag) return false;
  return w > 0 && h > 0 && f.size() >= kHeaderSize + static_cast<size_t>(w) * h;
}

bool sizeMatches(int cw, int ch, int w, int h) { return std::abs(cw - w) <= 1 && std::abs(ch - h) <= 1; }

PsBuf loadPxg(const std::string& path, int w, int h, int& outW, int& outH) {
  HalFile f;
  if (!Storage.openFileForRead("IMG", path, f)) return nullptr;
  int cw = 0, ch = 0;
  if (!readHeader(f, cw, ch) || !sizeMatches(cw, ch, w, h)) {
    f.close();
    return nullptr;
  }
  const size_t total = static_cast<size_t>(cw) * ch;
  PsBuf buf = allocBuf(total);
  if (!buf) {
    f.close();
    return nullptr;
  }
  uint8_t bounce[kIoChunk];
  for (size_t off = 0; off < total;) {
    const size_t n = std::min(kIoChunk, total - off);
    if (f.read(bounce, n) != static_cast<int>(n)) {
      f.close();
      return nullptr;
    }
    memcpy(buf.get() + off, bounce, n);
    off += n;
  }
  f.close();
  outW = cw;
  outH = ch;
  return buf;
}

void savePxg(const std::string& path, const uint8_t* data, int w, int h) {
  HalFile f;
  if (!Storage.openFileForWrite("IMG", path, f)) return;
  uint8_t hdr[kHeaderSize];
  memcpy(hdr, kMagic, sizeof(kMagic));
  hdr[4] = w & 0xFF;
  hdr[5] = (w >> 8) & 0xFF;
  hdr[6] = h & 0xFF;
  hdr[7] = (h >> 8) & 0xFF;
  hdr[8] = kToneTag;
  hdr[9] = 0;
  const size_t total = static_cast<size_t>(w) * h;
  f.preAllocate(sizeof(hdr) + total);  // contiguous clusters, one FAT update (best effort)
  bool ok = f.write(hdr, sizeof(hdr)) == sizeof(hdr);
  uint8_t bounce[kIoChunk];
  for (size_t off = 0; ok && off < total;) {
    // First chunk tops the header up to a 4 KB boundary so later writes are
    // sector aligned (whole-sector writes skip SdFat's cache copy).
    const size_t n = std::min(off == 0 ? kIoChunk - sizeof(hdr) : kIoChunk, total - off);
    memcpy(bounce, data + off, n);
    ok = f.write(bounce, n) == n;
    off += n;
  }
  f.close();
  if (!ok) {
    LOG_ERR("IMG", "pxg write failed: %s", path.c_str());
    Storage.remove(path.c_str());
  }
}

// --- Decoding ---------------------------------------------------------------
PsBuf readWholeFile(const std::string& path, size_t& size) {
  HalFile f;
  if (!Storage.openFileForRead("IMG", path, f)) return nullptr;
  size = f.size();
  if (size == 0 || size > (24u << 20)) {
    f.close();
    return nullptr;
  }
  PsBuf buf = allocBuf(size);
  if (!buf) {
    f.close();
    return nullptr;
  }
  uint8_t bounce[kIoChunk];
  for (size_t off = 0; off < size;) {
    const size_t n = std::min(kIoChunk, size - off);
    if (f.read(bounce, n) != static_cast<int>(n)) {
      f.close();
      return nullptr;
    }
    memcpy(buf.get() + off, bounce, n);
    off += n;
  }
  f.close();
  return buf;
}

struct JpegGrayCtx {
  uint8_t* buf;
  int w, h;
};

int jpegGrayDraw(JPEGDRAW* d) {
  auto* c = static_cast<JpegGrayCtx*>(d->pUser);
  const auto* px = reinterpret_cast<const uint8_t*>(d->pPixels);
  for (int r = 0; r < d->iHeight; ++r) {
    const int y = d->y + r;
    if (y >= c->h) break;
    const int n = std::min(d->iWidthUsed, c->w - d->x);
    if (n > 0) memcpy(c->buf + static_cast<size_t>(y) * c->w + d->x, px + r * d->iWidth, n);
  }
  return 1;
}

// Baseline JPEG via JPEGDEC, pre-scaled by the largest power of two that
// still covers the target. Progressive streams return nullptr (stb decodes
// them at full quality) unless `progressiveDc`: then JPEGDEC decodes just
// their first scan, the DC terms, as a 1/8-size image. That is the fallback
// for progressive images too big for stb, which keeps every coefficient of
// the full image in PSRAM (2 bytes per pixel and up).
PsBuf decodeBaselineJpeg(uint8_t* data, size_t size, int tw, int th, int& ow, int& oh, bool progressiveDc = false) {
  std::unique_ptr<JPEGDEC> jpeg(new (std::nothrow) JPEGDEC());
  if (!jpeg || !jpeg->openRAM(data, static_cast<int>(size), jpegGrayDraw)) return nullptr;
  const int fw = jpeg->getWidth(), fh = jpeg->getHeight();
  const bool progressive = jpeg->getJPEGType() == JPEG_MODE_PROGRESSIVE;
  if (progressive && !progressiveDc) {
    // Hand it to stb unless its coefficient buffer cannot fit at all.
    const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    if (static_cast<int64_t>(fw) * fh * 2 <= static_cast<int64_t>(largest) * 9 / 10) {
      jpeg->close();
      return nullptr;
    }
    LOG_DBG("IMG", "gray8: progressive %dx%d too big for a full decode, using its 1/8 preview scan", fw, fh);
  }
  int shift = 0;
  while (shift < 3 && (fw >> (shift + 1)) >= tw && (fh >> (shift + 1)) >= th) ++shift;
  if (progressive) shift = 3;  // JPEGDEC only decodes the DC scan, at 1/8
  static constexpr int kOpts[] = {0, JPEG_SCALE_HALF, JPEG_SCALE_QUARTER, JPEG_SCALE_EIGHTH};
  JpegGrayCtx ctx{nullptr, (fw + (1 << shift) - 1) >> shift, (fh + (1 << shift) - 1) >> shift};
  PsBuf out = allocBuf(static_cast<size_t>(ctx.w) * ctx.h);
  if (!out) {
    jpeg->close();
    return nullptr;
  }
  memset(out.get(), 0xFF, static_cast<size_t>(ctx.w) * ctx.h);
  ctx.buf = out.get();
  jpeg->setPixelType(EIGHT_BIT_GRAYSCALE);
  jpeg->setUserPointer(&ctx);
  const int rc = jpeg->decode(0, 0, kOpts[shift]);
  jpeg->close();
  if (!rc) return nullptr;
  ow = ctx.w;
  oh = ctx.h;
  return out;
}

PsBuf decodeWithStb(const uint8_t* data, size_t size, int tw, int th, int& ow, int& oh) {
  int w = 0, h = 0, comp = 0;
  if (!stbi_info_from_memory(data, static_cast<int>(size), &w, &h, &comp)) return nullptr;
  // Progressive JPEGs (luma-only path) can be decoded at 1/2, 1/4 or 1/8 size:
  // pick the largest scale that still covers the target, so the box resample
  // afterwards only shrinks. stb ignores the hint for PNG and baseline JPEG.
  int scale = 1;
  while (scale < 8 && (w + 2 * scale - 1) / (2 * scale) >= tw && (h + 2 * scale - 1) / (2 * scale) >= th) scale *= 2;
  // Luma working set per pixel: 2 B (s=1) .. ~0.16 B (s=8) of coefficients +
  // mask, plus the 1/s^2-size output. Beyond ~4 MP at full size PSRAM can't hold it.
  const bool isJpeg = size > 2 && data[0] == 0xFF && data[1] == 0xD8;
  if (isJpeg) {
    // Memory fallback: a source just under 2x the target picks a full-size
    // decode (~2 B/px of coefficients in one block) that a fragmented PSRAM may
    // not hold. Then decode a scale step smaller and let the resample upscale
    // slightly, rather than failing over to the old low-quality cache.
    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    if (static_cast<int64_t>(w) * h * 2 / (scale * scale) > static_cast<int64_t>(largest) * 9 / 10) {
      // Recently drawn images fragment PSRAM: drop them before settling for a
      // smaller decode.
      for (auto& e : ramCache)
        if (e.buf) releaseEntry(e);
      largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    }
    while (scale < 8 && static_cast<int64_t>(w) * h * 2 / (scale * scale) > static_cast<int64_t>(largest) * 9 / 10) {
      scale *= 2;
      LOG_DBG("IMG", "gray8: %dx%d needs a smaller decode (largest PSRAM block %u KB), scale 1/%d", w, h,
              static_cast<unsigned>(largest >> 10), scale);
    }
  }
  if (static_cast<int64_t>(w) * h > 4000000LL * (isJpeg ? scale : 1)) {
    LOG_ERR("IMG", "gray8: %dx%d too large for decode", w, h);
    return nullptr;
  }
  stbi__jpeg_luma_only_request = 1;  // patched stb: chroma of progressive JPEGs kept as masks only
  stbi__jpeg_luma_scale_request = scale;
  uint8_t* px = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &comp, 1);
  stbi__jpeg_luma_scale_request = 1;
  stbi__jpeg_luma_only_request = 0;
  if (!px) {
    LOG_ERR("IMG", "gray8: stb decode failed (%s), %u KB PSRAM free", stbi_failure_reason(),
            (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 10));
    return nullptr;
  }
  ow = w;
  oh = h;
  return PsBuf(px);
}

// Area-average downscale (or bilinear upscale) to tw x th.
PsBuf resample(const uint8_t* src, int sw, int sh, int tw, int th) {
  PsBuf out = allocBuf(static_cast<size_t>(tw) * th);
  if (!out) return nullptr;
  uint8_t* dst = out.get();
  if (sw >= tw && sh >= th) {
    // Column spans are the same for every row: compute them once.
    std::unique_ptr<uint16_t[]> xs(new (std::nothrow) uint16_t[tw + 1]);
    std::unique_ptr<uint32_t[]> acc(new (std::nothrow) uint32_t[tw]);
    if (!xs || !acc) return nullptr;
    for (int x = 0; x <= tw; ++x) xs[x] = static_cast<uint16_t>(static_cast<int64_t>(x) * sw / tw);
    for (int y = 0; y < th; ++y) {
      const int sy0 = static_cast<int>(static_cast<int64_t>(y) * sh / th);
      const int sy1 = std::max(sy0 + 1, static_cast<int>(static_cast<int64_t>(y + 1) * sh / th));
      memset(acc.get(), 0, sizeof(uint32_t) * tw);
      for (int yy = sy0; yy < sy1; ++yy) {
        const uint8_t* row = src + static_cast<size_t>(yy) * sw;
        for (int x = 0; x < tw; ++x) {
          const int x1 = std::max<int>(xs[x] + 1, xs[x + 1]);
          uint32_t sum = 0;
          for (int xx = xs[x]; xx < x1; ++xx) sum += row[xx];
          acc[x] += sum;
        }
      }
      uint8_t* out = dst + static_cast<size_t>(y) * tw;
      const int rows = sy1 - sy0;
      for (int x = 0; x < tw; ++x) {
        const int cols = std::max<int>(xs[x] + 1, xs[x + 1]) - xs[x];
        out[x] = static_cast<uint8_t>(acc[x] / static_cast<uint32_t>(rows * cols));
      }
    }
  } else {
    for (int y = 0; y < th; ++y) {
      const float fy = std::max(0.0f, (y + 0.5f) * sh / th - 0.5f);
      const int y0 = std::min(static_cast<int>(fy), sh - 1), y1 = std::min(y0 + 1, sh - 1);
      const float wy = fy - y0;
      for (int x = 0; x < tw; ++x) {
        const float fx = std::max(0.0f, (x + 0.5f) * sw / tw - 0.5f);
        const int x0 = std::min(static_cast<int>(fx), sw - 1), x1 = std::min(x0 + 1, sw - 1);
        const float wx = fx - x0;
        const float top = src[y0 * sw + x0] * (1 - wx) + src[y0 * sw + x1] * wx;
        const float bot = src[y1 * sw + x0] * (1 - wx) + src[y1 * sw + x1] * wx;
        dst[static_cast<size_t>(y) * tw + x] = static_cast<uint8_t>(top * (1 - wy) + bot * wy + 0.5f);
      }
    }
  }
  return out;
}

// Auto-levels (1st..99th percentile) + gamma, in place.
void toneMapImpl(uint8_t* img, size_t n, float gamma) {
  uint32_t hist[256] = {};
  for (size_t i = 0; i < n; ++i) hist[img[i]]++;
  const uint32_t cut = n / 100;
  int lo = 0, hi = 255;
  for (uint32_t acc = 0; lo < 255 && (acc += hist[lo]) <= cut;) ++lo;
  for (uint32_t acc = 0; hi > 0 && (acc += hist[hi]) <= cut;) --hi;
  if (hi - lo < 32) lo = 0, hi = 255;  // flat/line-art image: don't amplify noise
  uint8_t lut[256];
  for (int i = 0; i < 256; ++i) {
    const float v = std::clamp((i - lo) / static_cast<float>(hi - lo), 0.0f, 1.0f);
    lut[i] = static_cast<uint8_t>(std::lround(255.0f * std::pow(v, gamma)));
  }
  for (size_t i = 0; i < n; ++i) img[i] = lut[img[i]];
}

PsBuf decodeRawImpl(const std::string& imagePath, int tw, int th) {
  const bool isJpeg = FsHelpers::hasJpgExtension(imagePath);
  const bool isPng = FsHelpers::hasPngExtension(imagePath);
  if (!isJpeg && !isPng) return nullptr;
  const auto t0 = millis();
  size_t size = 0;
  PsBuf file = readWholeFile(imagePath, size);
  if (!file) return nullptr;
  int sw = 0, sh = 0;
  PsBuf full;
  const char* via = "stb";
  if (isJpeg) {
    full = decodeBaselineJpeg(file.get(), size, tw, th, sw, sh);
    if (full) via = sw * 8 <= tw ? "jpegdec-dc" : "jpegdec";
  }
  if (!full) full = decodeWithStb(file.get(), size, tw, th, sw, sh);
  if (!full && isJpeg) {
    full = decodeBaselineJpeg(file.get(), size, tw, th, sw, sh, true);
    if (full) via = "jpegdec-dc";
  }
  file.reset();
  if (!full) return nullptr;
  const auto t1 = millis();
  PsBuf out = resample(full.get(), sw, sh, tw, th);
  full.reset();
  if (!out) return nullptr;
  LOG_DBG("IMG", "gray8 %s: %dx%d -> %dx%d, decode %lu ms, resample %lu ms", via, sw, sh, tw, th, t1 - t0,
          millis() - t1);
  return out;
}

PsBuf decodeImage(const std::string& imagePath, int tw, int th) {
  PsBuf out = decodeRawImpl(imagePath, tw, th);
  if (!out) {
    // PSRAM may be held by recently drawn images: drop them and retry once.
    bool freed = false;
    for (auto& e : ramCache)
      if (e.buf) releaseEntry(e), freed = true;
    if (freed) out = decodeRawImpl(imagePath, tw, th);
  }
  if (out && EPUB_IMAGE_GRAY8_GAMMA10 > 0) {
    toneMapImpl(out.get(), static_cast<size_t>(tw) * th, EPUB_IMAGE_GRAY8_GAMMA10 / 10.0f);
  }
  return out;
}

// 8x8 Bayer thresholds (0..63) for the 1-bit fast preview.
constexpr uint8_t kBayer8[8][8] = {{0, 32, 8, 40, 2, 34, 10, 42},  {48, 16, 56, 24, 50, 18, 58, 26},
                                   {12, 44, 4, 36, 14, 46, 6, 38},  {60, 28, 52, 20, 62, 30, 54, 22},
                                   {3, 35, 11, 43, 1, 33, 9, 41},   {51, 19, 59, 27, 49, 17, 57, 25},
                                   {15, 47, 7, 39, 13, 45, 5, 37},  {63, 31, 55, 23, 61, 29, 53, 21}};

void draw(GfxRenderer& renderer, const uint8_t* img, int w, int h, int x, int y) {
  DirectPixelWriter pw;
  pw.init(renderer);
  const auto mode = renderer.getRenderMode();
  for (int row = 0; row < h; ++row) {
    const int oy = y + row;
    pw.beginRow(oy);
    int c0, c1;
    pw.bandColRange(x, w, c0, c1);
    const uint8_t* src = img + static_cast<size_t>(row) * w;
    for (int col = c0; col < c1; ++col) {
      const int ox = x + col;
      const uint8_t g = src[col];
      switch (mode) {
        case GfxRenderer::GRAY8:
          pw.writeGray8(ox, g);
          break;
        case GfxRenderer::BW:
          // Threshold at (bayer+0.5)*4: g == 255 stays white, g == 0 black.
          pw.writePixel(ox, g < kBayer8[oy & 7][ox & 7] * 4 + 2 ? 0 : 3);
          break;
        default:
          pw.writePixel(ox, applyBayerDither4Level(g, ox, oy));
          break;
      }
    }
  }
}

}  // namespace

namespace Gray8ImageCache {

uint8_t* decodeRaw(const std::string& imagePath, int width, int height) {
  return decodeRawImpl(imagePath, width, height).release();
}

void toneMap(uint8_t* img, size_t n, float gamma) { toneMapImpl(img, n, gamma); }

bool hasCache(const std::string& imagePath, int width, int height) {
  if (ramFind(pathHash(imagePath), width, height)) return true;
  HalFile f;
  if (!Storage.openFileForRead("IMG", pxgPath(imagePath), f)) return false;
  int cw = 0, ch = 0;
  const bool ok = readHeader(f, cw, ch) && sizeMatches(cw, ch, width, height);
  f.close();
  return ok;
}

namespace {
RamEntry* findAny(uint64_t hash, int width, int height) {
  RamEntry* e = ramFind(hash, width, height);
  if (!e) {
    // Accept any RAM entry for this path within the same +-1 px tolerance.
    for (auto& r : ramCache)
      if (r.buf && r.hash == hash && sizeMatches(r.w, r.h, width, height)) e = &r;
  }
  return e;
}

// RAM entry for the image, loading its .pxg or decoding it if needed.
// Images whose decode failed this session (e.g. a progressive JPEG too large
// for PSRAM): skip straight to the fallback path instead of re-trying a decode
// that takes seconds and fails again. Small ring; cleared on restart.
uint64_t failedHashes[8] = {};
int failedNext = 0;
bool decodeFailedBefore(uint64_t hash) {
  for (const uint64_t h : failedHashes)
    if (h == hash) return true;
  return false;
}

RamEntry* ensure(const std::string& imagePath, int width, int height) {
  const uint64_t hash = pathHash(imagePath);
  if (RamEntry* e = findAny(hash, width, height)) return e;
  if (decodeFailedBefore(hash)) return nullptr;
  const std::string cachePath = pxgPath(imagePath);
  int cw = 0, ch = 0;
  PsBuf buf = loadPxg(cachePath, width, height, cw, ch);
  if (buf) return ramInsert(hash, cw, ch, std::move(buf));
  buf = decodeImage(imagePath, width, height);
  if (!buf) {
    failedHashes[failedNext] = hash;
    failedNext = (failedNext + 1) % 8;
    return nullptr;
  }
  // Too big for the RAM cache: nothing to defer to, write it now.
  if (static_cast<size_t>(width) * height > kRamCacheBytes) savePxg(cachePath, buf.get(), width, height);
  RamEntry* e = ramInsert(hash, width, height, std::move(buf));
  if (e) e->pendingPath = cachePath;  // written later by flushPendingSaves()
  return e;
}
}  // namespace

bool isInRam(const std::string& imagePath, int width, int height) {
  return width > 0 && height > 0 && findAny(pathHash(imagePath), width, height) != nullptr;
}

bool prepare(const std::string& imagePath, int width, int height) {
  if (width <= 0 || height <= 0) return false;
  const auto t0 = millis();
  const bool ok = ensure(imagePath, width, height) != nullptr;
  LOG_DBG("IMG", "Look-ahead %s %s in %lu ms", ok ? "ready" : "failed", imagePath.c_str(), millis() - t0);
  return ok;
}

bool render(GfxRenderer& renderer, const std::string& imagePath, int x, int y, int width, int height) {
  if (width <= 0 || height <= 0) return false;
  RamEntry* e = ensure(imagePath, width, height);
  if (!e) return false;
  draw(renderer, e->buf.get(), e->w, e->h, x, y);
  return true;
}

bool hasPendingSaves() {
  for (auto& e : ramCache)
    if (e.buf && !e.pendingPath.empty()) return true;
  return false;
}

void flushPendingSaves() {
  for (auto& e : ramCache) {
    if (!e.buf || e.pendingPath.empty()) continue;
    const auto t0 = millis();
    savePxg(e.pendingPath, e.buf.get(), e.w, e.h);
    LOG_DBG("IMG", "Deferred pxg save %dx%d in %lu ms", e.w, e.h, millis() - t0);
    e.pendingPath.clear();
  }
}

}  // namespace Gray8ImageCache

#endif  // EPUB_IMAGE_GRAY8

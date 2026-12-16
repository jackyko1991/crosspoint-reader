#include "DisplayCalibration.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <JPEGDEC.h>
#include <Logging.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "RecentBooksStore.h"
#include "fontIds.h"

namespace {

constexpr const char* kSampleText = "從北齋到吉卜力走進博物館";

struct DecodeCtx {
  uint8_t* buf;
  int w;
  int h;
};

int decodeDraw(JPEGDRAW* d) {
  auto* ctx = static_cast<DecodeCtx*>(d->pUser);
  const auto* px = reinterpret_cast<const uint8_t*>(d->pPixels);
  for (int r = 0; r < d->iHeight; ++r) {
    const int y = d->y + r;
    if (y >= ctx->h) break;
    const int n = std::min(d->iWidthUsed, ctx->w - d->x);
    if (n > 0) memcpy(ctx->buf + y * ctx->w + d->x, px + r * d->iWidth, n);
  }
  return 1;
}

// Decode the cover JPEG to 8-bit gray, then box-resize to fit tw x th (white
// letterbox). Returns empty on failure.
std::vector<uint8_t> loadCoverGray(int tw, int th) {
  const auto& books = RECENT_BOOKS.getBooks();
  if (books.empty() || !FsHelpers::hasEpubExtension(books[0].path)) {
    LOG_ERR("CAL", "No recent EPUB to sample");
    return {};
  }
  Epub epub(books[0].path, "/.crosspoint");
  if (!epub.load(false, true)) return {};
  const std::string href = epub.getCoverItemHref();
  if (href.empty() || !FsHelpers::hasJpgExtension(href)) {
    LOG_ERR("CAL", "Cover is not a JPEG: %s", href.c_str());
    return {};
  }
  const auto t0 = millis();
  size_t size = 0;
  uint8_t* jpg = epub.readItemContentsToBytes(href, &size);
  if (!jpg) return {};
  LOG_INF("CAL", "Cover %u bytes unzipped to RAM in %lu ms", static_cast<unsigned>(size), millis() - t0);

  std::vector<uint8_t> out;
  auto jpeg = std::make_unique<JPEGDEC>();
  if (jpeg->openRAM(jpg, static_cast<int>(size), decodeDraw)) {
    const int fw = jpeg->getWidth(), fh = jpeg->getHeight();
    int shift = 0, opt = 0;
    const int opts[] = {0, JPEG_SCALE_HALF, JPEG_SCALE_QUARTER, JPEG_SCALE_EIGHTH};
    while (shift < 3 && (fw >> (shift + 1)) >= tw && (fh >> (shift + 1)) >= th) ++shift;
    opt = opts[shift];
    DecodeCtx ctx{nullptr, fw >> shift, fh >> shift};
    ctx.buf = static_cast<uint8_t*>(calloc(ctx.w * ctx.h, 1));
    if (ctx.buf) {
      jpeg->setPixelType(EIGHT_BIT_GRAYSCALE);
      jpeg->setUserPointer(&ctx);
      const auto t1 = millis();
      const int rc = jpeg->decode(0, 0, opt);
      LOG_INF("CAL", "Decoded %dx%d at 1/%d -> %dx%d in %lu ms (rc=%d)", fw, fh, 1 << shift, ctx.w, ctx.h,
              millis() - t1, rc);
      // Fit inside tw x th preserving aspect, box-average resample.
      const float s = std::min(static_cast<float>(tw) / ctx.w, static_cast<float>(th) / ctx.h);
      const int dw = std::max(1, static_cast<int>(ctx.w * s)), dh = std::max(1, static_cast<int>(ctx.h * s));
      const int ox = (tw - dw) / 2, oy = (th - dh) / 2;
      out.assign(tw * th, 255);
      for (int y = 0; y < dh; ++y) {
        const int sy0 = y * ctx.h / dh, sy1 = std::max(sy0 + 1, (y + 1) * ctx.h / dh);
        for (int x = 0; x < dw; ++x) {
          const int sx0 = x * ctx.w / dw, sx1 = std::max(sx0 + 1, (x + 1) * ctx.w / dw);
          uint32_t sum = 0, n = 0;
          for (int yy = sy0; yy < sy1; ++yy)
            for (int xx = sx0; xx < sx1; ++xx) sum += ctx.buf[yy * ctx.w + xx], ++n;
          out[(oy + y) * tw + ox + x] = static_cast<uint8_t>(sum / n);
        }
      }
      free(ctx.buf);
    }
    jpeg->close();
  }
  free(jpg);
  return out;
}

struct ImageVariant {
  const char* label;
  int levels;     // 2 / 4: Atkinson-dithered to that many levels; 16: raw (panel quantizes)
  float gamma;    // >1 darkens midtones
  bool stretch;   // auto-levels (1st..99th percentile -> 0..255)
};

std::vector<uint8_t> makeVariant(const std::vector<uint8_t>& src, int w, int h, const ImageVariant& v) {
  std::vector<uint8_t> img = src;
  if (v.stretch) {
    uint32_t hist[256] = {};
    for (uint8_t p : img) hist[p]++;
    const uint32_t total = img.size(), cut = total / 100;
    int lo = 0, hi = 255;
    for (uint32_t acc = 0; lo < 255 && (acc += hist[lo]) <= cut;) ++lo;
    for (uint32_t acc = 0; hi > 0 && (acc += hist[hi]) <= cut;) --hi;
    if (hi > lo) {
      for (auto& p : img) p = static_cast<uint8_t>(std::clamp((p - lo) * 255 / (hi - lo), 0, 255));
    }
  }
  if (v.gamma != 1.0f) {
    uint8_t lut[256];
    for (int i = 0; i < 256; ++i) lut[i] = static_cast<uint8_t>(std::lround(255.0 * std::pow(i / 255.0, v.gamma)));
    for (auto& p : img) p = lut[p];
  }
  if (v.levels >= 16) return img;

  // Atkinson error diffusion to `levels` evenly spaced values.
  const int step = 255 / (v.levels - 1);
  std::vector<int16_t> e(img.begin(), img.end());
  auto add = [&](int x, int y, int err) {
    if (x >= 0 && x < w && y < h) e[y * w + x] = static_cast<int16_t>(e[y * w + x] + err);
  };
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int old = std::clamp<int>(e[y * w + x], 0, 255);
      const int q = std::clamp((old + step / 2) / step, 0, v.levels - 1) * step;
      img[y * w + x] = static_cast<uint8_t>(q);
      const int err = (old - q) / 8;
      add(x + 1, y, err), add(x + 2, y, err), add(x - 1, y + 1, err), add(x, y + 1, err), add(x + 1, y + 1, err),
          add(x, y + 2, err);
    }
  }
  return img;
}

}  // namespace

namespace {

// One Chinese text rendering option. kind: 0 = B/W at `threshold` (optionally
// drawn twice 1px apart = faux bold); 1 = gray AA via the plane passes (what
// the reader does); 2 = true 4-level gray pushed as 8-bit pixels with the given
// dark/light gray values (lower = darker).
struct TextVariant {
  const char* label;
  const char* legend;
  uint8_t kind;
  uint8_t threshold;
  bool fauxBold;
  uint8_t dark;
  uint8_t light;
};

const TextVariant kTextVariants[] = {
    {"T1", "B/W bold: every edge pixel black", 0, 3, false, 0, 0},
    {"T2", "B/W crisp: drop light edges (now)", 0, 2, false, 0, 0},
    {"T3", "B/W thin: core pixels only", 0, 1, false, 0, 0},
    {"T4", "B/W crisp + faux bold", 0, 2, true, 0, 0},
    {"T5", "B/W thin + faux bold", 0, 1, true, 0, 0},
    {"T6", "Gray AA, reader-style planes", 1, 3, false, 0, 0},
    {"T7", "True gray AA soft (85/170)", 2, 0, false, 85, 170},
    {"T8", "True gray AA medium (50/150)", 2, 0, false, 50, 150},
    {"T9", "True gray AA dark (20/120)", 2, 0, false, 20, 120},
    {"T10", "Crisp core + gray light edges (0/170)", 2, 0, false, 0, 170},
};

void drawSample(GfxRenderer& r, int x, int y, int lineH, uint8_t threshold, bool fauxBold) {
  r.setTextBwThreshold(threshold);
  for (int dx = 0; dx <= (fauxBold ? 1 : 0); ++dx) {
    r.drawText(UI_12_FONT_ID, x + dx, y, kSampleText, true, EpdFontFamily::REGULAR);
    r.drawText(UI_12_FONT_ID, x + dx, y + lineH, kSampleText, true, EpdFontFamily::BOLD);
  }
}

void runTextPage(GfxRenderer& renderer, bool quality) {
  const int W = renderer.getScreenWidth();
  const int margin = 8, labelW = 44;
  const int lineH = renderer.getLineHeight(UI_12_FONT_ID);
  const int rowH = lineH * 2 + 10;
  const int textX = margin + labelW;
  const int textW = W - textX - margin;
  const int top = 36;
  const uint8_t saved = renderer.textBwThreshold();

  renderer.setRenderMode(GfxRenderer::BW);
  renderer.clearScreen();
  renderer.drawText(SMALL_FONT_ID, margin, 8,
                    quality ? "Chinese text options - gray waveform: QUALITY" : "Chinese text options - gray waveform: TEXT");
  for (size_t i = 0; i < sizeof(kTextVariants) / sizeof(kTextVariants[0]); ++i) {
    const auto& v = kTextVariants[i];
    const int y = top + static_cast<int>(i) * rowH;
    renderer.drawText(SMALL_FONT_ID, margin, y + lineH / 2, v.label);
    drawSample(renderer, textX, y, lineH, v.kind == 0 ? v.threshold : (v.kind == 1 ? 3 : 2), v.fauxBold);
    LOG_INF("CAL", "%s = %s", v.label, v.legend);
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);

  for (size_t i = 0; i < sizeof(kTextVariants) / sizeof(kTextVariants[0]); ++i) {
    const auto& v = kTextVariants[i];
    const int y = top + static_cast<int>(i) * rowH;
    const int h = lineH * 2 + 4;
    if (v.kind == 1) {
      if (!renderer.storeBwBuffer()) continue;
      for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
        renderer.clearScreen(0x00);
        renderer.setRenderMode(mode);
        drawSample(renderer, textX, y, lineH, 3, false);
        if (mode == GfxRenderer::GRAYSCALE_LSB) {
          renderer.copyGrayscaleLsbBuffers();
        } else {
          renderer.copyGrayscaleMsbBuffers();
        }
      }
      renderer.setRenderMode(GfxRenderer::BW);
      renderer.restoreBwBuffer();
      renderer.displayGrayRegion(textX, y, textW, h);
    } else if (v.kind == 2) {
      // Coverage classes from three B/W renders: core (thr 1), dark edge (thr 2),
      // light edge (thr 3). Map them to black / dark / light gray.
      std::vector<uint8_t> gray(static_cast<size_t>(textW) * h, 255);
      const uint8_t levels[3] = {0, v.dark, v.light};
      for (int pass = 2; pass >= 0; --pass) {
        renderer.fillRect(textX, y, textW, h, false);
        drawSample(renderer, textX, y, lineH, static_cast<uint8_t>(pass + 1), false);
        for (int yy = 0; yy < h; ++yy)
          for (int xx = 0; xx < textW; ++xx)
            if (renderer.readPixel(textX + xx, y + yy)) gray[yy * textW + xx] = levels[pass];
      }
      renderer.fillRect(textX, y, textW, h, false);
      drawSample(renderer, textX, y, lineH, 2, false);  // keep a sane B/W base under the gray push
      renderer.displayGray8(textX, y, textW, h, gray.data(), quality);
    }
  }
  renderer.setTextBwThreshold(saved);
}

void runImagePage(GfxRenderer& renderer, bool quality) {
  const int W = renderer.getScreenWidth();
  const int margin = 12, cols = 3;
  const int tileW = (W - (cols + 1) * margin) / cols;
  const int tileH = tileW * 3 / 2;
  const int labelH = 26;
  const int top = 40;

  static const ImageVariant variants[] = {
      {"I1 1-bit", 2, 1.0f, false},        {"I2 4-gray (now)", 4, 1.0f, false},
      {"I3 4-gray dark", 4, 1.6f, true},   {"I4 16-gray", 16, 1.0f, false},
      {"I5 16 g1.6 str", 16, 1.6f, true},  {"I6 16 g2.2 str", 16, 2.2f, true},
  };

  const auto cover = loadCoverGray(tileW, tileH);

  renderer.setRenderMode(GfxRenderer::BW);
  renderer.clearScreen();
  renderer.drawText(SMALL_FONT_ID, margin, 10,
                    quality ? "Cover image options - gray waveform: QUALITY" : "Cover image options - gray waveform: TEXT");
  for (int i = 0; i < 6; ++i) {
    const int x = margin + (i % cols) * (tileW + margin);
    const int y = top + (i / cols) * (tileH + labelH + margin);
    renderer.drawRect(x - 1, y - 1, tileW + 2, tileH + 2);
    renderer.drawText(SMALL_FONT_ID, x, y + tileH + 4, variants[i].label);
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);

  if (cover.empty()) {
    LOG_ERR("CAL", "No cover image decoded; image variants skipped");
    return;
  }
  for (int i = 0; i < 6; ++i) {
    const int x = margin + (i % cols) * (tileW + margin);
    const int y = top + (i / cols) * (tileH + labelH + margin);
    const auto img = makeVariant(cover, tileW, tileH, variants[i]);
    const auto t0 = millis();
    if (!renderer.displayGray8(x, y, tileW, tileH, img.data(), quality)) {
      LOG_ERR("CAL", "displayGray8 unsupported");
      return;
    }
    LOG_INF("CAL", "%s pushed in %lu ms", variants[i].label, millis() - t0);
  }
}

}  // namespace

void runDisplayCalibration(GfxRenderer& renderer, bool textPage, bool quality) {
  if (textPage) {
    runTextPage(renderer, quality);
  } else {
    runImagePage(renderer, quality);
  }
}

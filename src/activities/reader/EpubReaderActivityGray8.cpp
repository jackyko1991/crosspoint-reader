// Image pages in true gray (CROSSPOINT_GRAY8_IMAGES): upstream decodes the
// images once into 8-bit .px8 files; the page then shows with one 16-level
// refresh. Text-only pages keep the upstream path.
#ifdef CROSSPOINT_GRAY8_IMAGES
#include <BlePageTurner.h>
#include <Epub/Page.h>
#include <Epub/Section.h>
#include <Epub/blocks/ImageBlock.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <TextLook.h>

#include "CrossPointSettings.h"
#include "EpubReaderActivity.h"
#include "ReaderUtils.h"

namespace {
template <typename Fn>
void forEachImage(const Page& page, Fn&& fn) {
  for (const auto& el : page.elements) {
    if (el && el->getTag() == TAG_PageImage) fn(static_cast<const PageImage&>(*el).getImageBlock());
  }
}

// Look-ahead decodes wait this long after a page is shown: touch is sampled
// only between loop passes, so it cannot stop a decode midway.
constexpr unsigned long LOOKAHEAD_IDLE_MS = 1500;
// Opening a chapter inflates its whole HTML in one call, which no input can
// interrupt: the look-ahead skips larger chapters until they are opened.
constexpr size_t LOOKAHEAD_MAX_HTML_BYTES = 256 * 1024;

bool lookAheadInterrupted = false;
unsigned long lastKeyCheckMs = 0;

// Abort hook for look-ahead decodes. Latches, so a decode stopped by a key is
// not taken for a failed one.
bool keyPressedDuringLookAhead() {
  if (lookAheadInterrupted) return true;
  const unsigned long now = millis();
  if (now - lastKeyCheckMs < 20) return false;  // the T5S3 key is read over I2C
  lastKeyCheckMs = now;
  lookAheadInterrupted = gpio.rawInputActive();
  return lookAheadInterrupted;
}

bool keyContact() { return gpio.rawInputActive(); }

struct Gray8PagesScope {
  Gray8PagesScope() { ImageBlock::setGray8Pages(true); }
  ~Gray8PagesScope() { ImageBlock::setGray8Pages(false); }
};
}  // namespace

bool EpubReaderActivity::renderGray8ImagePage(Page& page, const int fontId, const int marginTop, const int marginLeft,
                                              readertest::TurnTimer& timer) {
  if (!renderer.supportsGray8()) return false;
  bool decodable = true;
  bool ready = true;
  forEachImage(page, [&](const ImageBlock& image) {
    decodable &= image.canDecodeGray8();
    ready &= image.hasGray8Cache() || image.gray8Failed();
  });
  if (!decodable) return false;  // e.g. GIF: upstream path

  const unsigned long t0 = millis();
  Gray8PagesScope gray8Pages;
  if (!ready) {
    // Text first, with image placeholders, while the images decode.
    page.renderWithImagePlaceholders(renderer, fontId, marginLeft, marginTop);
    renderStatusBar();
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    timer.markBwShown();
    forEachImage(page, [&](const ImageBlock& image) {
      if (!image.hasGray8Cache()) image.decodeGray8(renderer);
    });
    renderer.clearScreen();
  }
  const unsigned long tDecoded = millis();

#ifdef CROSSPOINT_TEXT_LOOK
  const auto edges = textLook::grayLevels(static_cast<textLook::Darkness>(SETTINGS.textDarkness));
#else
  const auto edges = textLook::grayLevels(textLook::Darkness::Medium);
#endif
  // Gray page first, so it reaches the panel sooner.
  const bool gray = renderer.beginGray8(edges.dark, edges.light);
  unsigned long tGray = tDecoded;
  if (gray) {
    drawClippingHighlights(page, fontId, marginTop, marginLeft);
    page.render(renderer, fontId, marginLeft, marginTop);
    renderStatusBar();
    tGray = millis();
  }
  const bool pushed = gray && renderer.displayGray8Buffer();
  if (pushed) {
    if (ready) timer.markBwShown();
    // The multi-level refresh drives every pixel, which also clears ghosting.
    pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
  }
  const unsigned long tPush = millis();

  // B/W copy of the page, for overlays and later fast refreshes.
  drawClippingHighlights(page, fontId, marginTop, marginLeft);
  page.render(renderer, fontId, marginLeft, marginTop);
  renderStatusBar();
  if (!pushed) {
    ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
    return true;
  }
  LOG_DBG("ERS", "Gray8 image page: decode=%lums gray_render=%lums push=%lums bw=%lums", tDecoded - t0,
          tGray - tDecoded, tPush - tGray, millis() - tPush);
  return true;
}

bool EpubReaderActivity::predecodeGray8Images(const Page& page) {
  if (!renderer.supportsGray8()) return true;
  const auto needsDecode = [](const ImageBlock& image) {
    return image.canDecodeGray8() && !image.gray8Failed() && !image.hasGray8Cache();
  };
  bool pending = false;
  forEachImage(page, [&](const ImageBlock& image) { pending = pending || needsDecode(image); });
  if (!pending) return true;
  if (millis() - lastRenderCompleteMs < LOOKAHEAD_IDLE_MS) {
    gray8LookAheadAt = lastRenderCompleteMs + LOOKAHEAD_IDLE_MS;
    return false;
  }
  lookAheadInterrupted = false;
  forEachImage(page, [&](const ImageBlock& image) {
    if (lookAheadInterrupted || !needsDecode(image)) return;
    // Progressive JPEGs decode without abort checks: look before each image.
    lookAheadInterrupted = gpio.rawInputActive();
    if (!lookAheadInterrupted) image.decodeGray8(renderer, &keyPressedDuringLookAhead);
  });
  return !lookAheadInterrupted;
}

EpubReaderActivity::LookAhead EpubReaderActivity::lookAheadNextChapter(const int page) {
  const int spine = currentSpineIndex + 1;
  // Upstream never runs a chapter parser beside the BLE radio or on a short heap.
  if (!renderer.supportsGray8() || section->isPartial() || buildViewportWidth == 0 ||
      spine >= epub->getSpineItemsCount() || bleturner::holdsHeap() || !buildTickHeapGate()) {
    return LookAhead::Stop;
  }
  if (nextChapterSpine != spine) nextChapter.reset();
  HalPowerManager::Lock powerLock;
  if (!nextChapter) {
    nextChapterSpine = spine;
    nextChapter.reset(new Section(epub, spine, renderer));
    const ReaderRenderSpec spec = SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight);
    if (!nextChapter->loadSectionFile(spec)) {
      const size_t htmlBytes = epub->getCumulativeSpineItemSize(spine) - epub->getCumulativeSpineItemSize(spine - 1);
      if ((!nextChapter->hasHtmlCache() && htmlBytes > LOOKAHEAD_MAX_HTML_BYTES) || !nextChapter->startBuild(spec)) {
        nextChapter.reset();
        return LookAhead::Stop;
      }
    }
  }
  if (page >= static_cast<int>(nextChapter->pageCount)) {
    if (!nextChapter->isBuilding()) return LookAhead::Stop;  // a short chapter, or a partial file
    const uint32_t loansBefore = renderer.frameBufferLoanCount();
    const bool built = nextChapter->buildSomeMore(1, &keyContact);
    if (renderer.frameBufferLoanCount() != loansBefore) {
      // An image probe borrowed the framebuffer: redraw the page shown.
      pageBufferStale = true;
      requestUpdate();
    }
    if (!built) {
      nextChapter.reset();
      return LookAhead::Stop;
    }
    if (page >= static_cast<int>(nextChapter->pageCount)) return LookAhead::Busy;
  }
  const auto p = nextChapter->loadPage(page);
  // Saves the layout so far as a partial section file and frees the parser
  // and its open files. A later call reloads that file, which cannot grow, so
  // the look-ahead covers the pages built so far: usually the first page.
  nextChapter.reset();
  if (!p) return LookAhead::Stop;
  return predecodeGray8Images(*p) ? LookAhead::Done : LookAhead::Busy;
}
#endif  // CROSSPOINT_GRAY8_IMAGES

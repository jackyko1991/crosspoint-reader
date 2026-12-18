#include "HomeActivity.h"

#include <Bitmap.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Utf8.h>
#include <Xtc.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "RecentBooksStore.h"
#include "components/UITheme.h"
#include "fontIds.h"

int HomeActivity::getMenuItemCount() const {
  int count = 4 + (kHasUsbTransfer ? 1 : 0);  // File Browser, Recents, File transfer, [USB], Settings
  if (!recentBooks.empty()) {
    count += recentBooks.size();
  }
  if (hasOpdsServers) {
    count++;
  }
  return count;
}

void HomeActivity::loadRecentBooks(int maxBooks) {
  recentBooks.clear();
  const auto& books = RECENT_BOOKS.getBooks();
  recentBooks.reserve(std::min(static_cast<int>(books.size()), maxBooks));

  for (const RecentBook& book : books) {
    // Limit to maximum number of recent books
    if (recentBooks.size() >= maxBooks) {
      break;
    }

    // Skip if file no longer exists
    if (RecentBooksStore::isMissing(book)) {
      continue;
    }

    recentBooks.push_back(book);
  }
}

#if HOME_GRAYSCALE
namespace {
// Bits per pixel of an existing thumbnail (0 if unreadable).
int thumbBpp(const std::string& path) {
  HalFile file;
  if (!Storage.openFileForRead("HOME", path, file)) return 0;
  Bitmap bitmap(file);
  const int bpp = bitmap.parseHeaders() == BmpReaderError::Ok ? bitmap.getBpp() : 0;
  file.close();
  return bpp;
}

// Thumbnails made by older firmware are 1-bit (or 2-bit); rebuild EPUB ones
// whose cover is a JPEG, which now become 8-bit gray. PNG covers stay 2-bit, so
// they're only rebuilt from 1-bit (otherwise they'd regenerate every boot).
bool thumbNeedsUpgrade(const RecentBook& book, const std::string& path) {
  if (!FsHelpers::hasEpubExtension(book.path)) return false;
  const int bpp = thumbBpp(path);
  if (bpp == 0 || bpp >= 8) return false;
  if (bpp == 1) return true;
  Epub epub(book.path, "/.crosspoint");
  epub.load(false, true);
  return FsHelpers::hasJpgExtension(epub.getCoverItemHref());
}
}  // namespace
#endif

bool HomeActivity::inputSince(uint32_t sinceMs) const {
  return static_cast<int32_t>(lastInputMs.load() - sinceMs) >= 0 && lastInputMs.load() != 0;
}

// Small "Loading…" badge over the continue-reading cover, so the rest of the
// home screen stays usable-looking while a thumbnail is generated.
void HomeActivity::drawCoverLoadingBadge() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const char* label = tr(STR_LOADING_POPUP);
  const int textW = renderer.getTextWidth(UI_10_FONT_ID, label);
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int boxW = textW + 24;
  const int boxH = lineH + 16;
  // Centre of the whole continue-reading card (cover + book info).
  const int cx = renderer.getScreenWidth() / 2;
  const int cy = metrics.homeTopPadding + metrics.homeCoverTileHeight / 2;
  const int x = std::max(0, cx - boxW / 2);
  const int y = cy - boxH / 2;
  renderer.fillRect(x, y, boxW, boxH, false);
  renderer.drawRect(x, y, boxW, boxH, true);
  renderer.drawText(UI_10_FONT_ID, x + 12, y + 8, label, true);
  renderer.displayBuffer();
}

void HomeActivity::loadRecentCovers(int coverHeight) {
  recentsLoading = true;
  const uint32_t startMs = millis();
  bool badgeShown = false;

  for (size_t i = 0; i < recentBooks.size(); ++i) {
    RecentBook& book = recentBooks[i];
    // A tap/press arrived: stop generating so the requested action (e.g.
    // opening the book) gets the render lock now. Missing thumbnails are
    // generated the next time home is shown.
    if (inputSince(startMs)) {
      LOG_DBG("HOME", "Cover loading interrupted by input");
      break;
    }
    if (book.coverBmpPath.empty()) continue;
    std::string coverPath = UITheme::getCoverThumbPath(book.coverBmpPath, coverHeight);
#if HOME_GRAYSCALE
    if (thumbNeedsUpgrade(book, coverPath)) {
      LOG_DBG("HOME", "Upgrading thumbnail %s", coverPath.c_str());
      Storage.remove(coverPath.c_str());
    }
#endif
    if (Storage.exists(coverPath.c_str())) continue;

    const bool isEpub = FsHelpers::hasEpubExtension(book.path);
    const bool isXtc = !isEpub && FsHelpers::hasXtcExtension(book.path);
    if (!isEpub && !isXtc) continue;
    if (i == 0 && !badgeShown) {
      badgeShown = true;
      drawCoverLoadingBadge();
    }

    bool success = false;
    if (isEpub) {
      Epub epub(book.path, "/.crosspoint");
      // Skip loading css since we only need metadata here
      epub.load(false, true);
      success = epub.generateThumbBmp(coverHeight);
    } else {
      Xtc xtc(book.path, "/.crosspoint");
      if (!xtc.load()) continue;
      success = xtc.generateThumbBmp(coverHeight);
    }
    if (!success) {
      RECENT_BOOKS.updateBook(book.path, book.title, book.author, "");
      book.coverBmpPath = "";
    }
    coverRendered = false;
    requestUpdate();
  }

  recentsLoaded = true;
  recentsLoading = false;
}

bool HomeActivity::coversNeedWork(int coverHeight) const {
  for (const RecentBook& book : recentBooks) {
    if (book.coverBmpPath.empty()) continue;
    const bool isEpub = FsHelpers::hasEpubExtension(book.path);
    if (!isEpub && !FsHelpers::hasXtcExtension(book.path)) continue;
    const std::string coverPath = UITheme::getCoverThumbPath(book.coverBmpPath, coverHeight);
#if HOME_GRAYSCALE
    if (thumbNeedsUpgrade(book, coverPath)) return true;
#endif
    if (!Storage.exists(coverPath.c_str())) return true;
  }
  return false;
}

void HomeActivity::onEnter() {
  Activity::onEnter();

  hasOpdsServers = OPDS_STORE.hasServers();

  const auto& metrics = UITheme::getInstance().getMetrics();
  loadRecentBooks(metrics.homeRecentBooksCount);

  const auto base = static_cast<int>(recentBooks.size());
  selectorIndex = initialMenuItem == HomeMenuItem::NONE ? 0 : base + menuItemToIndex(initialMenuItem, hasOpdsServers);

  // Trigger first update
  requestUpdate();
}

void HomeActivity::onExit() {
  Activity::onExit();

  // Free the stored cover buffer if any
  freeCoverBuffer();
}

bool HomeActivity::storeCoverBuffer() {
  // render() must have already set the cover rect; without it we'd be back to
  // cloning the whole framebuffer.
  if (coverRectW <= 0 || coverRectH <= 0) return false;
  freeCoverBuffer();
  const size_t needed = renderer.getRegionByteSize(coverRectX, coverRectY, coverRectW, coverRectH);
  if (needed == 0) return false;
  coverBuffer = static_cast<uint8_t*>(malloc(needed));
  if (!coverBuffer) {
    LOG_ERR("HOME", "OOM: cover buffer (%u bytes)", (unsigned)needed);
    return false;
  }
  coverBufferSize = needed;
  if (!renderer.copyRegionToBuffer(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize)) {
    free(coverBuffer);
    coverBuffer = nullptr;
    coverBufferSize = 0;
    return false;
  }
  return true;
}

bool HomeActivity::restoreCoverBuffer() {
  if (!coverBuffer || coverRectW <= 0 || coverRectH <= 0) return false;
  return renderer.copyBufferToRegion(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize);
}

void HomeActivity::freeCoverBuffer() {
  if (coverBuffer) {
    free(coverBuffer);
    coverBuffer = nullptr;
  }
  coverBufferSize = 0;
  coverBufferStored = false;
}

void HomeActivity::loop() {
  {
    int ix = 0, iy = 0;
    if (mappedInput.wasAnyPressed() || mappedInput.wasAnyReleased() || mappedInput.wasScreenTouchDown(ix, iy) ||
        mappedInput.isScreenTouchHeld(ix, iy)) {
      uint32_t now = millis();
      lastInputMs = now ? now : 1;
    }
  }
#if HOME_GRAYSCALE
  // Upgrade the screen to true gray once things have settled.
  if (!grayDone && !grayOnlyRequested && recentsLoaded && !recentsLoading &&
      millis() - lastInputMs.load() >= HOME_GRAY_IDLE_MS) {
    grayOnlyRequested = true;
    requestUpdate();
  }
#endif

  const int menuCount = getMenuItemCount();
  const auto& metrics = UITheme::getInstance().getMetrics();

  auto activateSelection = [this] {
    if (selectorIndex < recentBooks.size()) {
      onSelectBook(recentBooks[selectorIndex].path);
      return;
    }
    const int menuIndex = selectorIndex - static_cast<int>(recentBooks.size());
    switch (indexToMenuItem(menuIndex, hasOpdsServers)) {
      case HomeMenuItem::FILE_BROWSER:
        onFileBrowserOpen();
        break;
      case HomeMenuItem::RECENTS:
        onRecentsOpen();
        break;
      case HomeMenuItem::OPDS_BROWSER:
        onOpdsBrowserOpen();
        break;
      case HomeMenuItem::FILE_TRANSFER:
        onFileTransferOpen();
        break;
      case HomeMenuItem::USB_TRANSFER:
        activityManager.goToUsbTransfer();
        break;
      case HomeMenuItem::SETTINGS_MENU:
        onSettingsOpen();
        break;
      default:
        break;
    }
  };

  buttonNavigator.onNext([this, menuCount] {
    selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
    requestUpdate();
  });

  buttonNavigator.onPrevious([this, menuCount] {
    selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
    requestUpdate();
  });

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) {
    selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
    requestUpdate();
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down) {
    selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
    requestUpdate();
    return;
  }

  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) backPressSeen = true;

  // Back is otherwise unused on the home menu: open the most recently read
  // book directly (recentBooks is most-recent-first and already pruned of
  // files missing from the SD card). backPressSeen guards against the stale
  // release of the Back press that closed the previous activity.
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) && backPressSeen && !recentBooks.empty()) {
    onSelectBook(recentBooks[0].path);
    return;
  }

  int tx = 0;
  int ty = 0;
  if (!recentBooks.empty() && mappedInput.wasScreenTouchDown(tx, ty) && tx >= 0 && tx < renderer.getScreenWidth() &&
      ty >= metrics.homeTopPadding && ty < metrics.homeTopPadding + metrics.homeCoverTileHeight) {
    if (selectorIndex != 0 && !ButtonNavigator::touchSelectMode()) {
      selectorIndex = 0;
      requestUpdate();
    }
    return;
  }

  if (!recentBooks.empty() &&
      mappedInput.wasTapInRect(0, metrics.homeTopPadding, renderer.getScreenWidth(), metrics.homeCoverTileHeight)) {
    selectorIndex = 0;
    activateSelection();
    return;
  }

  const int menuTop = metrics.homeTopPadding + metrics.homeCoverTileHeight + metrics.homeMenuTopOffset;
  const int renderedMenuSelection =
      metrics.homeContinueReadingInMenu ? selectorIndex : selectorIndex - recentBooks.size();
  const int renderedMenuCount =
      menuCount - (metrics.homeContinueReadingInMenu ? 0 : static_cast<int>(recentBooks.size()));
  int menuRow = -1;
  const auto menuTouch = mappedInput.rowTouch(menuRow, menuTop, metrics.menuRowHeight + metrics.menuSpacing,
                                              renderedMenuCount, 0, INT32_MAX, metrics.menuRowHeight);
  if (menuTouch != MappedInputManager::RowTouch::None) {
    const int touchedIndex =
        metrics.homeContinueReadingInMenu ? menuRow : menuRow + static_cast<int>(recentBooks.size());
    if (menuTouch == MappedInputManager::RowTouch::Down) {
      if (selectorIndex != touchedIndex && !ButtonNavigator::touchSelectMode()) {
        selectorIndex = touchedIndex;
        requestUpdate();
      }
    } else {
      selectorIndex = touchedIndex;
      activateSelection();
    }
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelection();
  }
}

void HomeActivity::render(RenderLock&&) {
#if HOME_GRAYSCALE
  // Deferred gray pass: the gray page holds the complete screen, so it can
  // stand in for a BW redraw too. Skip it if the user is interacting.
  if (grayOnlyRequested.exchange(false) && millis() - lastInputMs.load() >= HOME_GRAY_IDLE_MS) {
    if (renderGrayscalePasses()) {
      grayDone = true;
      return;
    }
  }
#endif

#if HOME_GRAYSCALE
  // First draw with every cover thumbnail already on the card: go straight to
  // the gray screen (one refresh) instead of B/W, an identical B/W redraw and
  // then the gray pass.
  if (!firstRenderDone && !coversNeedWork(UITheme::getInstance().getMetrics().homeCoverHeight)) {
    firstRenderDone = true;
    recentsLoaded = true;
    if (renderGrayscalePasses()) {
      grayDone = true;
      return;
    }
  }
#endif

  renderer.clearScreen();
  bool bufferRestored = coverBufferStored && restoreCoverBuffer();
  drawContent(coverRendered, coverBufferStored, bufferRestored, std::bind(&HomeActivity::storeCoverBuffer, this));
  renderer.displayBuffer();
#if HOME_GRAYSCALE
  grayDone = !(SETTINGS.trueGrayRendering && renderer.supportsGray8());
#endif

  if (!firstRenderDone) {
    firstRenderDone = true;
    requestUpdate();
  } else if (!recentsLoaded && !recentsLoading) {
    recentsLoading = true;
    loadRecentCovers(UITheme::getInstance().getMetrics().homeCoverHeight);
  }
}

#if HOME_GRAYSCALE
// True gray: redraw the whole home screen into the 8-bit gray page
// (anti-aliased text, full-range cover thumbnail) and push it with the
// multi-level waveform. The cover is re-read from its thumbnail file because
// the stored cover snapshot is B/W only.
bool HomeActivity::renderGrayscalePasses() {
  if (!SETTINGS.trueGrayRendering || !renderer.supportsGray8()) return false;
  uint8_t dark = 0, light = 0;
  SETTINGS.textGrayLevels(dark, light);
  const auto t0 = millis();
  if (!renderer.beginGray8(dark, light)) return false;
  bool rendered = false, stored = false, restored = false;
  drawContent(rendered, stored, restored, [] { return false; });
  const auto t1 = millis();
  renderer.displayGray8Buffer();
  LOG_DBG("HOME", "True gray: render %lu ms, display %lu ms", t1 - t0, millis() - t1);
  return true;
}
#endif

void HomeActivity::drawContent(bool& coverRenderedRef, bool& coverBufferStoredRef, bool& bufferRestored,
                               const std::function<bool()>& storeCover) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.homeTopPadding},
                 metrics.homeContinueReadingInMenu && !recentBooks.empty() ? recentBooks[0].title.c_str() : nullptr);

  // Record the tile rect so storeCoverBuffer (called from the theme) knows
  // which sub-region of the framebuffer to snapshot. ~16 KB in Portrait
  // instead of the 48 KB full framebuffer the previous bind captured.
  coverRectX = 0;
  coverRectY = metrics.homeTopPadding;
  coverRectW = pageWidth;
  coverRectH = metrics.homeCoverTileHeight;

  GUI.drawRecentBookCover(renderer, Rect{0, metrics.homeTopPadding, pageWidth, metrics.homeCoverTileHeight},
                          recentBooks, selectorIndex, coverRenderedRef, coverBufferStoredRef, bufferRestored,
                          storeCover);

  // Build menu items dynamically
  std::vector<const char*> menuItems = {tr(STR_BROWSE_FILES), tr(STR_MENU_RECENT_BOOKS), tr(STR_FILE_TRANSFER),
                                        tr(STR_SETTINGS_TITLE)};
  std::vector<UIIcon> menuIcons = {Folder, Recent, Transfer, Settings};
  if (kHasUsbTransfer) {
    menuItems.insert(menuItems.begin() + 3, tr(STR_USB_TRANSFER));
    menuIcons.insert(menuIcons.begin() + 3, Usb);
  }

  if (hasOpdsServers) {
    menuItems.insert(menuItems.begin() + 2, tr(STR_OPDS_BROWSER));
    menuIcons.insert(menuIcons.begin() + 2, Library);
  }

  if (metrics.homeContinueReadingInMenu && !recentBooks.empty()) {
    // Insert Continue Reading at the top if enabled in theme
    menuItems.insert(menuItems.begin(), tr(STR_CONTINUE_READING));
    menuIcons.insert(menuIcons.begin(), Book);
  }

  GUI.drawButtonMenu(
      renderer,
      Rect{0, metrics.homeTopPadding + metrics.homeCoverTileHeight + metrics.homeMenuTopOffset, pageWidth,
           pageHeight - (metrics.headerHeight + metrics.homeTopPadding + metrics.verticalSpacing +
                         metrics.homeMenuTopOffset + metrics.buttonHintsHeight)},
      static_cast<int>(menuItems.size()),
      metrics.homeContinueReadingInMenu ? selectorIndex : selectorIndex - recentBooks.size(),
      [&menuItems](int index) { return std::string(menuItems[index]); },
      [&menuIcons](int index) { return menuIcons[index]; });

  const auto labels = mappedInput.mapLabels(recentBooks.empty() ? "" : tr(STR_RESUME), tr(STR_SELECT), tr(STR_DIR_UP),
                                            tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void HomeActivity::showOpeningBadge() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const char* label = tr(STR_LOADING_POPUP);
  const int textW = renderer.getTextWidth(UI_10_FONT_ID, label);
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int boxW = textW + 24;
  const int boxH = lineH + 16;
  // Centre of the whole continue-reading card (cover + book info).
  const int cx = renderer.getScreenWidth() / 2;
  const int cy = metrics.homeTopPadding + metrics.homeCoverTileHeight / 2;
  const int x = std::max(0, cx - boxW / 2);
  const int y = cy - boxH / 2;

  RenderLock lock;
#if HOME_GRAYSCALE
  // Gray screen: draw the badge into the gray page and push only its
  // rectangle with the fast waveform, leaving the rest of the gray screen.
  uint8_t dark = 0, light = 0;
  SETTINGS.textGrayLevels(dark, light);
  if (SETTINGS.trueGrayRendering && renderer.beginGray8(dark, light)) {
    renderer.fillRect(x, y, boxW, boxH, false);
    renderer.drawRect(x, y, boxW, boxH, true);
    renderer.drawText(UI_10_FONT_ID, x + 12, y + 8, label, true);
    if (renderer.displayGray8BufferRegion(x, y, boxW, boxH, true)) return;
  }
#endif
  renderer.fillRect(x, y, boxW, boxH, false);
  renderer.drawRect(x, y, boxW, boxH, true);
  renderer.drawText(UI_10_FONT_ID, x + 12, y + 8, label, true);
  renderer.displayBuffer();
}

void HomeActivity::onSelectBook(const std::string& path) {
  showOpeningBadge();
  activityManager.goToReader(path);
}

void HomeActivity::onFileBrowserOpen() { activityManager.goToFileBrowser(); }

void HomeActivity::onRecentsOpen() { activityManager.goToRecentBooks(); }

void HomeActivity::onSettingsOpen() { activityManager.goToSettings(); }

void HomeActivity::onFileTransferOpen() { activityManager.goToFileTransfer(); }

void HomeActivity::onOpdsBrowserOpen() { activityManager.goToBrowser(); }

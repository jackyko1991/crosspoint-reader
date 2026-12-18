#pragma once
#include <BoardConfig.h>

#include <atomic>
#include <functional>
#include <vector>

#include "./FileBrowserActivity.h"
#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

// Grayscale home screen cover: 4-level gray thumbnails refreshed in the cover
// tile only. Enabled per board in platformio build_flags.
#ifndef HOME_GRAYSCALE
#define HOME_GRAYSCALE 0
#endif

// The true-gray pass (~1.5 s panel refresh, not interruptible) only starts
// once the screen has been free of input for this long, so taps stay snappy.
#ifndef HOME_GRAY_IDLE_MS
#define HOME_GRAY_IDLE_MS 700
#endif

struct RecentBook;
struct Rect;

class HomeActivity final : public Activity {
  ButtonNavigator buttonNavigator;
  int selectorIndex = 0;
  bool recentsLoading = false;
  bool recentsLoaded = false;
  bool firstRenderDone = false;
  bool hasOpdsServers = false;
  bool coverRendered = false;      // Track if cover has been rendered once
  bool coverBufferStored = false;  // Track if cover buffer is stored
  // Home can be entered while Back is still held (e.g. leaving Settings with
  // Back): ignore that stale release until a fresh press is seen here.
  bool backPressSeen = false;
  // Written by loop() (main task), read by render() (render task).
  std::atomic<uint32_t> lastInputMs{0};
  // True once the panel shows the true-gray version of the current content.
  std::atomic<bool> grayDone{true};
  // Next render should only run the gray pass (BW content is already shown).
  std::atomic<bool> grayOnlyRequested{false};
  uint8_t* coverBuffer = nullptr;  // HomeActivity's own buffer for cover image
  size_t coverBufferSize = 0;      // Bytes allocated to coverBuffer
  // Logical rect last passed to drawRecentBookCover. The cover snapshot only
  // needs to cover this region, not the entire framebuffer, so we cache the
  // tile instead of all 48 KB. Set in render() before the call.
  int coverRectX = 0;
  int coverRectY = 0;
  int coverRectW = 0;
  int coverRectH = 0;
  std::vector<RecentBook> recentBooks;
  const HomeMenuItem initialMenuItem;

  // Convert HomeMenuItem to menu index (used in onEnter)
  // "USB Transfer" (SD card as a USB drive) on builds that support it.
  static constexpr bool kHasUsbTransfer = FREEINK_CAP_USB_MSC;
  static int menuItemToIndex(HomeMenuItem item, bool hasOpdsUrl) {
    int i = 0;
    if (item == HomeMenuItem::FILE_BROWSER) return i;
    ++i;
    if (item == HomeMenuItem::RECENTS) return i;
    ++i;
    if (item == HomeMenuItem::OPDS_BROWSER) return hasOpdsUrl ? i : 0;
    if (hasOpdsUrl) ++i;
    if (item == HomeMenuItem::FILE_TRANSFER) return i;
    ++i;
    if (kHasUsbTransfer && item == HomeMenuItem::USB_TRANSFER) return i;
    if (kHasUsbTransfer) ++i;
    if (item == HomeMenuItem::SETTINGS_MENU) return i;
    return 0;
  }

  // Convert menu index to HomeMenuItem (used in loop)
  static HomeMenuItem indexToMenuItem(int idx, bool hasOpdsUrl) {
    int i = 0;
    if (idx == i++) return HomeMenuItem::FILE_BROWSER;
    if (idx == i++) return HomeMenuItem::RECENTS;
    if (hasOpdsUrl && idx == i++) return HomeMenuItem::OPDS_BROWSER;
    if (idx == i++) return HomeMenuItem::FILE_TRANSFER;
    if (kHasUsbTransfer && idx == i++) return HomeMenuItem::USB_TRANSFER;
    if (idx == i) return HomeMenuItem::SETTINGS_MENU;
    return HomeMenuItem::NONE;
  }
  void onSelectBook(const std::string& path);
  void onFileBrowserOpen();
  void onRecentsOpen();
  void onSettingsOpen();
  void onFileTransferOpen();
  void onOpdsBrowserOpen();

  int getMenuItemCount() const;
  bool storeCoverBuffer();    // Store frame buffer for cover image
  // Draws the whole home screen into the framebuffer in the current render mode.
  void drawContent(bool& coverRenderedRef, bool& coverBufferStoredRef, bool& bufferRestored,
                   const std::function<bool()>& storeCover);
#if HOME_GRAYSCALE
  bool renderGrayscalePasses();
#endif
  // True when a recent book's cover thumbnail is missing or must be regenerated.
  bool coversNeedWork(int coverHeight) const;
  bool inputSince(uint32_t sinceMs) const;
  void drawCoverLoadingBadge();
  // Instant "Loading" feedback on the tapped cover before a book opens.
  void showOpeningBadge();
  bool restoreCoverBuffer();  // Restore frame buffer from stored cover
  void freeCoverBuffer();     // Free the stored cover buffer
  void loadRecentBooks(int maxBooks);
  void loadRecentCovers(int coverHeight);

 public:
  explicit HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                        HomeMenuItem initialMenuItemValue = HomeMenuItem::NONE)
      : Activity("Home", renderer, mappedInput), initialMenuItem(initialMenuItemValue) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }
};

#include <HalDisplay.h>
#include <HalGPIO.h>
#ifdef HAL_DISPLAY_GRAY_CAPTURE
#include <HalMemory.h>

#include <cstring>
#endif

// Global HalDisplay instance
HalDisplay display;

#define SD_SPI_MISO 7

HalDisplay::HalDisplay() : einkDisplay(EPD_SCLK, EPD_MOSI, EPD_CS, EPD_DC, EPD_RST, EPD_BUSY) {}

HalDisplay::~HalDisplay() {}

HalDisplay::Controller HalDisplay::getController() const { return BoardConfig::ACTIVE.displayController; }

void HalDisplay::begin(bool seamless) {
  // Set X3-specific panel mode before initializing.
  if (gpio.deviceIsX3()) {
    einkDisplay.setDisplayX3();
  }

  einkDisplay.begin();

  if (seamless) {
    // Defuse the SDK's X3 _x3InitialFullSyncsRemaining counter (no-op on X4)
    // so the first paint isn't promoted to FULL (~770ms). Skips the wakeup-
    // gated requestResync() below for the same reason.
    einkDisplay.skipInitialResync();
    return;
  }
  // Request resync after specific wakeup events to ensure clean display state.
  const auto wakeupReason = gpio.getWakeupReason();
  if (wakeupReason == HalGPIO::WakeupReason::PowerButton || wakeupReason == HalGPIO::WakeupReason::AfterFlash ||
      wakeupReason == HalGPIO::WakeupReason::Other) {
    einkDisplay.requestResync();
  }
}

void HalDisplay::clearScreen(uint8_t color) const { einkDisplay.clearScreen(color); }

void HalDisplay::drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                           bool fromProgmem) const {
  einkDisplay.drawImage(imageData, x, y, w, h, fromProgmem);
}

EInkDisplay::RefreshMode convertRefreshMode(HalDisplay::RefreshMode mode) {
  switch (mode) {
    case HalDisplay::FULL_REFRESH:
      return EInkDisplay::FULL_REFRESH;
    case HalDisplay::HALF_REFRESH:
      return EInkDisplay::HALF_REFRESH;
    case HalDisplay::FAST_REFRESH:
    default:
      return EInkDisplay::FAST_REFRESH;
  }
}

#ifdef HAL_DISPLAY_GRAY_CAPTURE
// Test hook: copies of the gray planes last sent to the panel, so a screenshot
// can show the antialiased page. PSRAM only; off when it cannot be allocated.
namespace {
HalMemory::PsramBuffer capturedPlanes[2];  // [0] LSB, [1] MSB
uint32_t capturedSize = 0;
bool captureFailed = false;

void resetCapturedPlanes(const uint32_t size) {
  if (captureFailed) return;
  if (capturedSize != size) {
    for (auto& plane : capturedPlanes) plane = HalMemory::allocatePsram(size);
    captureFailed = !capturedPlanes[0] || !capturedPlanes[1];
    capturedSize = captureFailed ? 0 : size;
    if (captureFailed) {
      for (auto& plane : capturedPlanes) plane.reset();
      return;
    }
  }
  for (auto& plane : capturedPlanes) memset(plane.get(), 0x00, size);  // nothing marked gray
}

void capturePlaneRows(const bool lsb, const uint8_t* rows, const uint32_t offset, const uint32_t bytes) {
  uint8_t* plane = capturedPlanes[lsb ? 0 : 1].get();
  if (plane && offset <= capturedSize && bytes <= capturedSize - offset) memcpy(plane + offset, rows, bytes);
}
}  // namespace

const uint8_t* HalDisplay::capturedGrayPlane(const bool lsb) const { return capturedPlanes[lsb ? 0 : 1].get(); }
#endif

void HalDisplay::displayBuffer(HalDisplay::RefreshMode mode, bool turnOffScreen) {
#ifdef HAL_DISPLAY_GRAY_CAPTURE
  resetCapturedPlanes(getBufferSize());
#endif
  if (gpio.deviceIsX3() && mode == RefreshMode::HALF_REFRESH) {
    einkDisplay.requestResync(1);
  }

  einkDisplay.displayBuffer(convertRefreshMode(mode), turnOffScreen);
}

void HalDisplay::displayWindow(uint16_t x, uint16_t y, uint16_t w, uint16_t h, bool turnOffScreen) {
  // X4 UC8279 limits the scan. UC8179 Pro/Classic and A4 hold unchanged pixels.
  const auto controller = getController();
  if ((controller == Controller::UC8279 && !gpio.deviceIsX3()) ||
      (controller == Controller::UC8179 && (BoardConfig::isX4Pro() || BoardConfig::isX4Classic())) ||
      BoardConfig::isEegoA4()) {
    einkDisplay.displayWindow(x, y, w, h, turnOffScreen);
    return;
  }
  displayBuffer(FAST_REFRESH, turnOffScreen);
}

void HalDisplay::displayBufferAsync(HalDisplay::RefreshMode mode) {
#ifdef HAL_DISPLAY_GRAY_CAPTURE
  resetCapturedPlanes(getBufferSize());
#endif
  if (gpio.deviceIsX3() && mode == RefreshMode::HALF_REFRESH) {
    einkDisplay.requestResync(1);
  }

  einkDisplay.displayBufferAsyncNoShadow(convertRefreshMode(mode));
}

void HalDisplay::waitRefreshComplete() { einkDisplay.waitRefreshComplete(); }

bool HalDisplay::supportsAsyncRefresh() const { return einkDisplay.supportsAsyncRefresh(); }

HalDisplay::GrayscaleCapabilities HalDisplay::grayscaleCapabilities(GrayscaleMode mode) const {
  return einkDisplay.grayscaleCapabilities(mode);
}

void HalDisplay::setInverted(bool inverted) { einkDisplay.setInverted(inverted); }

bool HalDisplay::isInverted() const { return einkDisplay.isInverted(); }

void HalDisplay::deepSleep() { einkDisplay.deepSleep(); }

void HalDisplay::controllerIdle() { einkDisplay.controllerIdle(); }

uint8_t* HalDisplay::getFrameBuffer() const { return einkDisplay.getFrameBuffer(); }

uint8_t* HalDisplay::lendFrameBufferStorage(uint32_t* sizeOut) { return einkDisplay.lendBuildStorage(sizeOut); }

void HalDisplay::returnFrameBufferStorage() { einkDisplay.returnBuildStorage(); }

bool HalDisplay::displayGrayscaleBase(GrayscaleMode mode, RefreshMode fallback, bool turnOffScreen) {
  if (gpio.deviceIsX3() && fallback == HALF_REFRESH) einkDisplay.requestResync();
  return einkDisplay.displayGrayscaleBase(mode, static_cast<EInkDisplay::RefreshMode>(fallback), turnOffScreen);
}

void HalDisplay::displayGrayscaleBase(RefreshMode fallback, bool turnOffScreen) {
  // X3: a HALF fallback means the caller wants a clean base (e.g. the sleep
  // cover, a full-screen swap from arbitrary prior content). Without this, the
  // X3 grayscale base takes its gentle differential happy path and the prior
  // home/reader frame ghosts through the soft aa_pre_bw_mid waveform. Forcing a
  // resync makes displayGrayscaleBase clear first, matching displayBuffer(HALF).
  // The reader's FAST path is deliberately left on the differential path so
  // per-page grayscale stays cheap.
  if (gpio.deviceIsX3() && fallback == RefreshMode::HALF_REFRESH) {
    einkDisplay.requestResync(1);
  }

  einkDisplay.displayGrayscaleBase(convertRefreshMode(fallback), turnOffScreen);
}

void HalDisplay::preconditionGrayscale() { einkDisplay.preconditionGrayscale(); }

void HalDisplay::preconditionGrayscale(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
  einkDisplay.preconditionGrayscale(x, y, w, h);
}

void HalDisplay::copyGrayscaleLsbBuffers(const uint8_t* lsbBuffer) {
#ifdef HAL_DISPLAY_GRAY_CAPTURE
  capturePlaneRows(true, lsbBuffer, 0, getBufferSize());
#endif
  einkDisplay.copyGrayscaleLsbBuffers(lsbBuffer);
}

void HalDisplay::copyGrayscaleMsbBuffers(const uint8_t* msbBuffer) {
#ifdef HAL_DISPLAY_GRAY_CAPTURE
  capturePlaneRows(false, msbBuffer, 0, getBufferSize());
#endif
  einkDisplay.copyGrayscaleMsbBuffers(msbBuffer);
}

void HalDisplay::cleanupGrayscaleBuffers(const uint8_t* bwBuffer) { einkDisplay.cleanupGrayscaleBuffers(bwBuffer); }

void HalDisplay::displayGrayBuffer(bool turnOffScreen) { einkDisplay.displayGrayBuffer(turnOffScreen); }

void HalDisplay::writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t* rows, uint16_t yStart, uint16_t numRows) {
#ifdef HAL_DISPLAY_GRAY_CAPTURE
  const uint32_t rowBytes = getDisplayWidthBytes();
  capturePlaneRows(lsbPlane, rows, static_cast<uint32_t>(yStart) * rowBytes, static_cast<uint32_t>(numRows) * rowBytes);
#endif
  einkDisplay.writeGrayscalePlaneStrip(lsbPlane ? EInkDisplay::GRAY_PLANE_LSB : EInkDisplay::GRAY_PLANE_MSB, rows,
                                       yStart, numRows);
}

uint16_t HalDisplay::getDisplayWidth() const { return einkDisplay.getDisplayWidth(); }

uint16_t HalDisplay::getDisplayHeight() const { return einkDisplay.getDisplayHeight(); }

uint16_t HalDisplay::getDisplayWidthBytes() const { return einkDisplay.getDisplayWidthBytes(); }

uint32_t HalDisplay::getBufferSize() const { return einkDisplay.getBufferSize(); }

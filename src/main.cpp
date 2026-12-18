#include <Arduino.h>
#include <BoardConfig.h>
#if defined(FREEINK_DEVICE_LILYGO) && FREEINK_DEVICE_LILYGO
#include <BoardT5S3.h>
#include <Wire.h>
#include <esp_intr_alloc.h>
#include <hal/gpio_ll.h>
#include <soc/gpio_struct.h>
#include <soc/interrupts.h>
#endif
#include <Epub.h>
#include <Epub/converters/Gray8ImageCache.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <HalSystem.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <Logging.h>
#include <SPI.h>
#include <WiFi.h>
#include <builtinFonts/all.h>

#include <cstring>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "KOReaderCredentialStore.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/settings/UsbTransferActivity.h"
#include "activities/reader/EpubReaderActivity.h"
#include "activities/settings/SdFirmwareUpdateActivity.h"
#include "activities/util/FrontlightPopupActivity.h"
#include "activities/util/ShutdownConfirmActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "images/LoadingIcon.h"
#include "util/BatteryLog.h"
#include "util/SdLog.h"
#include "util/ButtonNavigator.h"
#include "util/DisplayCalibration.h"
#include <BatteryMonitor.h>
#include "util/ScreenshotUtil.h"

GfxRenderer renderer(display);
MappedInputManager mappedInputManager(gpio, renderer);
ActivityManager activityManager(renderer, mappedInputManager);
FontDecompressor fontDecompressor;
SdCardFontSystem sdFontSystem;
FontCacheManager fontCacheManager(renderer.getFontMap(), renderer.getSdCardFonts());
static unsigned long allowSleepAt = 0;
// A wake hold must never become an in-app power-button action.  Boot may continue
// while the button is held; swallow the one release that ends that wake gesture.
static bool wakePowerReleasePending = false;

// Fonts
EpdFont notoserif14RegularFont(&notoserif_14_regular);
EpdFont notoserif14BoldFont(&notoserif_14_bold);
EpdFont notoserif14ItalicFont(&notoserif_14_italic);
EpdFont notoserif14BoldItalicFont(&notoserif_14_bolditalic);
EpdFontFamily notoserif14FontFamily(&notoserif14RegularFont, &notoserif14BoldFont, &notoserif14ItalicFont,
                                    &notoserif14BoldItalicFont);
#ifndef OMIT_FONTS
EpdFont notoserif12RegularFont(&notoserif_12_regular);
EpdFont notoserif12BoldFont(&notoserif_12_bold);
EpdFont notoserif12ItalicFont(&notoserif_12_italic);
EpdFont notoserif12BoldItalicFont(&notoserif_12_bolditalic);
EpdFontFamily notoserif12FontFamily(&notoserif12RegularFont, &notoserif12BoldFont, &notoserif12ItalicFont,
                                    &notoserif12BoldItalicFont);
EpdFont notoserif16RegularFont(&notoserif_16_regular);
EpdFont notoserif16BoldFont(&notoserif_16_bold);
EpdFont notoserif16ItalicFont(&notoserif_16_italic);
EpdFont notoserif16BoldItalicFont(&notoserif_16_bolditalic);
EpdFontFamily notoserif16FontFamily(&notoserif16RegularFont, &notoserif16BoldFont, &notoserif16ItalicFont,
                                    &notoserif16BoldItalicFont);
EpdFont notoserif18RegularFont(&notoserif_18_regular);
EpdFont notoserif18BoldFont(&notoserif_18_bold);
EpdFont notoserif18ItalicFont(&notoserif_18_italic);
EpdFont notoserif18BoldItalicFont(&notoserif_18_bolditalic);
EpdFontFamily notoserif18FontFamily(&notoserif18RegularFont, &notoserif18BoldFont, &notoserif18ItalicFont,
                                    &notoserif18BoldItalicFont);

EpdFont notosans12RegularFont(&notosans_12_regular);
EpdFont notosans12BoldFont(&notosans_12_bold);
EpdFont notosans12ItalicFont(&notosans_12_italic);
EpdFont notosans12BoldItalicFont(&notosans_12_bolditalic);
EpdFontFamily notosans12FontFamily(&notosans12RegularFont, &notosans12BoldFont, &notosans12ItalicFont,
                                   &notosans12BoldItalicFont);
EpdFont notosans14RegularFont(&notosans_14_regular);
EpdFont notosans14BoldFont(&notosans_14_bold);
EpdFont notosans14ItalicFont(&notosans_14_italic);
EpdFont notosans14BoldItalicFont(&notosans_14_bolditalic);
EpdFontFamily notosans14FontFamily(&notosans14RegularFont, &notosans14BoldFont, &notosans14ItalicFont,
                                   &notosans14BoldItalicFont);
EpdFont notosans16RegularFont(&notosans_16_regular);
EpdFont notosans16BoldFont(&notosans_16_bold);
EpdFont notosans16ItalicFont(&notosans_16_italic);
EpdFont notosans16BoldItalicFont(&notosans_16_bolditalic);
EpdFontFamily notosans16FontFamily(&notosans16RegularFont, &notosans16BoldFont, &notosans16ItalicFont,
                                   &notosans16BoldItalicFont);
EpdFont notosans18RegularFont(&notosans_18_regular);
EpdFont notosans18BoldFont(&notosans_18_bold);
EpdFont notosans18ItalicFont(&notosans_18_italic);
EpdFont notosans18BoldItalicFont(&notosans_18_bolditalic);
EpdFontFamily notosans18FontFamily(&notosans18RegularFont, &notosans18BoldFont, &notosans18ItalicFont,
                                   &notosans18BoldItalicFont);

#endif  // OMIT_FONTS

EpdFont smallFont(&notosans_8_regular);
EpdFontFamily smallFontFamily(&smallFont);

EpdFont ui10RegularFont(&ubuntu_10_regular);
EpdFont ui10BoldFont(&ubuntu_10_bold);
EpdFontFamily ui10FontFamily(&ui10RegularFont, &ui10BoldFont);

EpdFont ui12RegularFont(&ubuntu_12_regular);
EpdFont ui12BoldFont(&ubuntu_12_bold);
EpdFontFamily ui12FontFamily(&ui12RegularFont, &ui12BoldFont);

// measurement of power button press duration calibration value
unsigned long t1 = 0;
unsigned long t2 = 0;

// Definitions for SilentRestart.h. RTC_NOINIT survives ESP.restart() but not power loss.
RTC_NOINIT_ATTR uint32_t silentRebootMagic;
RTC_NOINIT_ATTR uint32_t silentRebootTarget;
constexpr uint32_t SILENT_REBOOT_MAGIC = 0xC1EAB007;
constexpr uint32_t SILENT_REBOOT_TARGET_HOME = 0;
constexpr uint32_t SILENT_REBOOT_TARGET_READER = 1;

// How the device is coming back to life, resolved once at boot. Both resume
// flows suppress the splash and leave the panel holding its pre-boot frame; a
// plain boot shows the splash. See setup() for the resolution.
enum class BootResume : uint8_t {
  Splash,          // cold boot, flash, panic, or plain reboot
  Silent,          // heap-defrag ESP.restart() (RTC flag; lost on power loss)
  SplashlessWake,  // wake from deep sleep with the splash suppressed by the SD flag
};

// Latched true once enterDeepSleep() commits to sleeping, before it tears down
// the current activity. WiFi activities call silentRestart() in onExit() to
// clear heap fragmentation on the way out, but deep sleep is a full chip reset
// on wake and already clears the heap, so rebooting here would just power the
// device back up against the user's sleep gesture. Never cleared:
// startDeepSleep() does not return, so a set latch only ends at the wakeup reset.
static bool deepSleepInProgress = false;

void silentRestart() {
  if (deepSleepInProgress) return;  // sleeping supersedes the heap-defrag reboot
  silentRebootTarget = SILENT_REBOOT_TARGET_HOME;
  silentRebootMagic = SILENT_REBOOT_MAGIC;
  LOG_DBG("MAIN", "Silent restart (target=home)");
  // E-ink retains the previous frame until Home's first paint lands (~2-3s).
  // Without an overlay, users don't see the reboot and fire input through to
  // Home. Select on the default selectorIndex=0 then opens the most-recent
  // book, looking like a trampoline back to the reader they just exited.
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  delay(50);
  ESP.restart();
}

void silentRestartToReader() {
  if (deepSleepInProgress) return;  // sleeping supersedes the heap-defrag reboot
  silentRebootTarget = SILENT_REBOOT_TARGET_READER;
  silentRebootMagic = SILENT_REBOOT_MAGIC;
  LOG_DBG("MAIN", "Silent restart (target=reader)");
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  delay(50);
  ESP.restart();
}

constexpr char SLEEP_FRAME_FILE[] = "/.crosspoint/sleep_frame.bin";

static void saveSleepFrameBuffer() {
  HalFile file;
  if (!Storage.openFileForWrite("SLP", SLEEP_FRAME_FILE, file)) return;
  file.write(renderer.getFrameBuffer(), renderer.getBufferSize());
  file.close();
}

static bool loadSleepFrameBuffer() {
  HalFile file;
  if (!Storage.openFileForRead("SLP", SLEEP_FRAME_FILE, file)) return false;
  const size_t bufferSize = display.getBufferSize();
  const size_t bytesRead = file.read(display.getFrameBuffer(), bufferSize);
  file.close();
  if (bytesRead != bufferSize) {
    Storage.remove(SLEEP_FRAME_FILE);
    return false;
  }
  Storage.remove(SLEEP_FRAME_FILE);
  return true;
}

// Enter deep sleep mode
// Boards whose first screen is a full multi-level refresh (T5S3 true gray
// home) don't need the splash's own full refresh to clean the panel: skip it
// and save ~1.7 s of boot.
#ifndef BOOT_SKIP_SPLASH
#define BOOT_SKIP_SPLASH 0
#endif
#ifndef IDLE_LIGHT_SLEEP
#define IDLE_LIGHT_SLEEP 0
#endif
#ifndef IDLE_TICK_MS
#define IDLE_TICK_MS 500  // idle loop tick on battery (light sleep between ticks)
#endif
#ifndef TOUCH_SLEEP_IDLE_MS
#define TOUCH_SLEEP_IDLE_MS 120000UL  // idle time before the touch controller sleeps
#endif
#ifndef IDLE_POWER_TEST_ON_USB
#define IDLE_POWER_TEST_ON_USB 0  // dev only: slow tick + touch sleep while on USB
#endif
static bool idleLongTick = false;
// Serial test hooks (CMD:KEY): a button mask held until injectedKeyUntil.
static volatile uint8_t injectedKeyMask = 0;
static volatile unsigned long injectedKeyUntil = 0;
// After a wake pin fires, poll fast for a moment: input debouncing needs to see
// a press on consecutive polls, which a 500 ms tick would miss entirely.
static unsigned long fastPollUntil = 0;

#if defined(FREEINK_DEVICE_LILYGO) && FREEINK_DEVICE_LILYGO
// Early wake for the slow idle tick: BOOT (GPIO0), the PCA9535 button expander
// INT (GPIO38) and the touch INT (GPIO3) wake the chip from light sleep and the
// loop task from its wait, so input stays instant even with a 500 ms tick.
// Pins are level-low wake sources; the ISR masks its pin until the next arm().
namespace IdleWake {
// Own binary semaphore: the loop task's notification value is already used by
// ActivityManager to wait for render completion, so it must not be touched here.
SemaphoreHandle_t wakeSem = nullptr;
bool installed = false;
bool armed = false;
constexpr gpio_num_t kPins[] = {GPIO_NUM_0, static_cast<gpio_num_t>(T5S3_PCA9535_INT),
                                static_cast<gpio_num_t>(T5S3_TOUCH_INT)};

intr_handle_t intrHandle = nullptr;

// Own handler on the shared GPIO interrupt, allocated directly from the loop
// task: gpio_install_isr_service() registers through the IPC task, whose 1 KB
// stack overflows here (stack canary panic). Level-low sources are masked as
// they fire and re-armed by arm() on the next idle tick.
void IRAM_ATTR isr(void*) {
  const uint32_t core = xPortGetCoreID();
  uint32_t lo = 0;
  uint32_t hi = 0;
  gpio_ll_get_intr_status(&GPIO, core, &lo);
  gpio_ll_get_intr_status_high(&GPIO, core, &hi);
  for (const auto p : kPins) {
    const bool fired = p < 32 ? (lo & (1UL << p)) : (hi & (1UL << (p - 32)));
    if (fired) gpio_ll_intr_disable(&GPIO, p);
  }
  gpio_ll_clear_intr_status(&GPIO, lo);
  gpio_ll_clear_intr_status_high(&GPIO, hi);
  BaseType_t woken = pdFALSE;
  if (wakeSem) xSemaphoreGiveFromISR(wakeSem, &woken);
  if (woken) portYIELD_FROM_ISR();
}

void arm(const bool touchPinOk) {
  if (!installed) {
    wakeSem = xSemaphoreCreateBinary();
    if (esp_intr_alloc(ETS_GPIO_INTR_SOURCE, ESP_INTR_FLAG_LEVEL1, isr, nullptr, &intrHandle) != ESP_OK) {
      LOG_ERR("PWR", "Idle wake: GPIO interrupt alloc failed");
    }
    esp_sleep_enable_gpio_wakeup();
    installed = true;
  }
  for (const auto p : kPins) {
    // A pin already low (button held, INT pending) would wake immediately and
    // forever; leave it unarmed this tick — the 500 ms tick still polls it.
    const bool use = (p != static_cast<gpio_num_t>(T5S3_TOUCH_INT) || touchPinOk) && gpio_get_level(p) == 1;
    if (use) {
      gpio_wakeup_enable(p, GPIO_INTR_LOW_LEVEL);
      gpio_intr_enable(p);
    } else {
      gpio_intr_disable(p);
      gpio_wakeup_disable(p);
    }
  }
  armed = true;
}

void disarm() {
  if (!armed) return;
  for (const auto p : kPins) {
    gpio_intr_disable(p);
    gpio_wakeup_disable(p);
  }
  armed = false;
}

// Returns true when a wake pin (button / touch) ended the wait early.
bool wait(const unsigned long ms) {
  if (wakeSem) return xSemaphoreTake(wakeSem, pdMS_TO_TICKS(ms)) == pdTRUE;
  delay(ms);
  return false;
}
}  // namespace IdleWake
#endif

// Redraw just the status-bar touch icon (crossed out) when touch falls asleep on
// a book page: a small fast-waveform region push, no page re-render.
void refreshTouchIcon() {
  const Rect r = BaseTheme::touchIconRect;
  if (r.width == 0 || !activityManager.isCurrentReaderActivity() || RenderLock::peek()) return;
  RenderLock lock;
  auto draw = [&] {
    renderer.fillRect(r.x, r.y, r.width, r.height, false);
    BaseTheme::drawTouchIcon(renderer, r.x + 1, r.y + 1, gpio.isTouchAsleep());
  };
  uint8_t dark = 0, light = 0;
  SETTINGS.textGrayLevels(dark, light);
  if (SETTINGS.trueGrayRendering && renderer.beginGray8(dark, light)) {
    draw();
    if (renderer.displayGray8BufferRegion(r.x, r.y, r.width, r.height, true)) return;
  }
  draw();
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void enterDeepSleep(bool fromTimeout = false) {
  // USB drive mode: a computer owns the SD card. Sleeping would cut the card's
  // power under it mid-transfer; the user must finish (eject / Done) first.
  if (Storage.isLent()) {
    LOG_INF("PWR", "Sleep ignored: SD card is in USB drive mode");
    return;
  }
  BatteryLog::flush();
  SdLog::flush();
#if EPUB_IMAGE_GRAY8
  {
    RenderLock lock;  // the render task may be using the image cache
    Gray8ImageCache::flushPendingSaves();
  }
#endif
  BatteryLog::markDeepSleep(gpio.isUsbConnected());
  HalPowerManager::Lock powerLock;  // Ensure we are at normal CPU frequency for sleep preparation
  APP_STATE.lastSleepFromReader = activityManager.isReaderActivity();

  const bool isQuickResumeSleep =
      SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME ||
      (fromTimeout &&
       SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT);
  // A custom sleep image already provides retained boot-time content. Keep it
  // on-panel until the first useful reader or home paint replaces it.
  APP_STATE.showBootScreen =
      !(isQuickResumeSleep || SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM);

  APP_STATE.saveToFile();

  // Commit to sleeping before goToSleep() runs the outgoing activity's onExit():
  // a WiFi activity would otherwise silentRestart() here and reboot instead.
  deepSleepInProgress = true;
  activityManager.goToSleep(fromTimeout);

  if (isQuickResumeSleep) {
    saveSleepFrameBuffer();
  } else if (SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM &&
             Storage.exists(SLEEP_FRAME_FILE)) {
    // A stale Quick Resume frame must not turn a custom wake into the loading-icon path.
    Storage.remove(SLEEP_FRAME_FILE);
  }

  // Tear down WiFi so the modem power domain isn't held alive across deep sleep.
  // Wake from deep sleep is effectively a chip reset, so no state needs to survive.
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }

  halTiltSensor.deepSleep();
  display.deepSleep();
  LOG_DBG("MAIN", "Entering deep sleep");

  powerManager.startDeepSleep(gpio);
}

void setupDisplayAndFonts(bool seamless = false) {
  display.begin(seamless);
  renderer.begin();
  activityManager.begin();
  LOG_DBG("MAIN", "Display initialized");

  // Initialize font decompressor for compressed reader fonts
  if (!fontDecompressor.init()) {
    LOG_ERR("MAIN", "Font decompressor init failed");
  }
  fontCacheManager.setFontDecompressor(&fontDecompressor);
  renderer.setFontCacheManager(&fontCacheManager);
  renderer.insertFont(NOTOSERIF_14_FONT_ID, notoserif14FontFamily);
#ifndef OMIT_FONTS
  renderer.insertFont(NOTOSERIF_12_FONT_ID, notoserif12FontFamily);
  renderer.insertFont(NOTOSERIF_16_FONT_ID, notoserif16FontFamily);
  renderer.insertFont(NOTOSERIF_18_FONT_ID, notoserif18FontFamily);

  renderer.insertFont(NOTOSANS_12_FONT_ID, notosans12FontFamily);
  renderer.insertFont(NOTOSANS_14_FONT_ID, notosans14FontFamily);
  renderer.insertFont(NOTOSANS_16_FONT_ID, notosans16FontFamily);
  renderer.insertFont(NOTOSANS_18_FONT_ID, notosans18FontFamily);
#endif  // OMIT_FONTS
  renderer.insertFont(UI_10_FONT_ID, ui10FontFamily);
  renderer.insertFont(UI_12_FONT_ID, ui12FontFamily);
  renderer.insertFont(SMALL_FONT_ID, smallFontFamily);

  // Discover and load SD card fonts
  sdFontSystem.begin(renderer);

  LOG_DBG("MAIN", "Fonts setup");
}

void setup() {
  BoardConfig::holdPowerRails();

  t1 = millis();

#ifdef ENABLE_SERIAL_LOG
  // Earliest possible Serial setup. The 250 ms stall before begin() lets the
  // USB Serial/JTAG peripheral finish power-on and lets the host complete USB
  // enumeration before we touch the CDC state — otherwise cold boot races
  // and the host has to be physically replugged for logs to flow. Warm reboot
  // worked without the delay because USB was already enumerated.
  delay(250);
  Serial.begin(115200);
#if LOG_SERIAL_HAS_TX_TIMEOUT
  logSerial.setTxTimeoutMs(1);  // This is a load-bearing 1. Do not modify.
#endif
#endif

#if defined(FREEINK_DEVICE_LILYGO) && FREEINK_DEVICE_LILYGO
  // LilyGo T5 S3 board-support owns the shared I2C setup plus non-reader
  // peripherals that can otherwise contend with SD/display pins. Also
  // registers the PCA9535 "IO48" user-button hook that InputManager polls
  // for BTN_DOWN — without this call the button is never configured as an
  // input and its presses are never observed.
  BoardT5S3::begin();
  // Wrap the board's button hook so serial test commands (CMD:KEY) can inject
  // presses; the real PCA9535 button still maps to BTN_DOWN.
  InputManager::setButtonHook(+[]() -> uint8_t {
    uint8_t state = BoardT5S3::readButton() ? static_cast<uint8_t>(1U << InputManager::BTN_DOWN) : 0;
    if (static_cast<long>(injectedKeyUntil - millis()) > 0) state |= injectedKeyMask;
    return state;
  });
#endif

  HalSystem::begin();
  // checkPanic() clears the watchdog capture marker after a successful SD
  // dump, so retain the boot classification for the later activity route.
  const bool rebootedFromPanic = HalSystem::isRebootFromPanic();

  // Read-and-clear so a panic later in setup() doesn't loop into silent reboot.
  // Bound the target range too — RTC_NOINIT memory is uninitialized on cold boot.
  const bool isSilentReboot = (silentRebootMagic == SILENT_REBOOT_MAGIC);
  const uint32_t snapshotTarget =
      (isSilentReboot && silentRebootTarget <= SILENT_REBOOT_TARGET_READER) ? silentRebootTarget : 0;
  silentRebootMagic = 0;
  silentRebootTarget = 0;

  gpio.begin();
  powerManager.begin();
#if defined(BATTERY_CAPACITY_MAH) && BATTERY_CAPACITY_MAH > 0
  {
    // The BQ27220 keeps its config in RAM and falls back to a 3000 mAh default
    // after a cold reset, which makes the percentage read far too low. Two I2C
    // reads when already configured.
    static const BatteryMonitor battery;
    battery.configureGaugeCapacity(BATTERY_CAPACITY_MAH);
  }
#endif
  halTiltSensor.begin();
  halClock.begin();

#if defined(FREEINK_DEVICE_LILYGO) && FREEINK_DEVICE_LILYGO
  LOG_INF("MAIN", "Hardware detect: LilyGo T5S3");
#else
  LOG_INF("MAIN", "Hardware detect: %s", gpio.deviceIsX3() ? "X3" : "X4");
#endif

  // SD Card Initialization
  // We need 6 open files concurrently when parsing a new chapter
  if (!Storage.begin()) {
    LOG_ERR("MAIN", "SD card initialization failed");
    setupDisplayAndFonts(isSilentReboot);
    activityManager.goToFullScreenMessage("SD card error", EpdFontFamily::BOLD);
    return;
  }

  HalSystem::checkPanic();

  SETTINGS.loadFromFile();
  SdLog::tick(SETTINGS.sdCardLog);
  APP_STATE.loadFromFile();
  RECENT_BOOKS.loadFromFile();
  I18N.setLanguage(static_cast<Language>(SETTINGS.language));
  KOREADER_STORE.loadFromFile();
  OPDS_STORE.loadFromFile();
  UITheme::getInstance().reload();
  ButtonNavigator::setMappedInputManager(mappedInputManager);

  const auto wakeupReason = gpio.getWakeupReason();
  switch (wakeupReason) {
    case HalGPIO::WakeupReason::PowerButton:
      LOG_DBG("MAIN", "Verifying power button press duration");
      if (!gpio.verifyPowerButtonWakeup(SETTINGS.getPowerButtonDuration(),
                                        SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP)) {
        powerManager.startDeepSleep(gpio);
      }
      wakePowerReleasePending = true;
      break;
    case HalGPIO::WakeupReason::AfterUSBPower:
      // If USB power caused a cold boot, go back to sleep
      LOG_DBG("MAIN", "Wakeup reason: After USB Power");
      powerManager.startDeepSleep(gpio);
      break;
    case HalGPIO::WakeupReason::AfterFlash:
      // After flashing, just proceed to boot
    case HalGPIO::WakeupReason::Other:
    default:
      break;
  }

  // Recovery firmware mode: hold left side button (BTN_UP) together with the power button at
  // boot to skip directly to the SD-card firmware update screen. Useful on devices where USB
  // flashing has been locked down (e.g. recent X3 firmware).
  bool recoveryFirmwareMode = false;
  if (wakeupReason == HalGPIO::WakeupReason::PowerButton) {
    // Refresh the cached button state a few times — isPressed() needs ~half a second to settle
    // after boot per the HalGPIO contract. Use a millis-based deadline so we always wait the full
    // settle window even if the loop body takes longer than expected on slow boots.
    const unsigned long settleStart = millis();
    while (millis() - settleStart < 500) {
      gpio.update();
      delay(10);
    }
    if (gpio.isPressed(HalGPIO::BTN_UP)) {
      recoveryFirmwareMode = true;
      LOG_INF("MAIN", "Recovery firmware mode (UP + POWER held at boot)");
    }
  }

  // First serial output only here to avoid timing inconsistencies for power button press duration verification
  LOG_DBG("MAIN", "Starting CrossPoint version " CROSSPOINT_VERSION);

  // Resolve the single boot-presentation decision. Skipping the splash also
  // skips the panel-clearing pass and the X3 initial-full-sync arming (see
  // HalDisplay::begin), so the first paint is FAST_REFRESH (~500ms) over the
  // retained frame and input dispatches against a visible UI.
  const BootResume resume = isSilentReboot              ? BootResume::Silent
                            : !APP_STATE.showBootScreen ? BootResume::SplashlessWake
                                                        : BootResume::Splash;
  bool allowFastInitialReaderRefresh = false;

  setupDisplayAndFonts(resume != BootResume::Splash);

  switch (resume) {
    case BootResume::Silent:
      // Splash skipped: the routing block below picks the target activity; the
      // panel keeps showing the pre-reboot popup until that first paint lands.
      break;
    case BootResume::SplashlessWake:
      // One-shot flag: re-arm the splash for the next ordinary boot. Save
      // before any painting so a hang in the blocking paint path can't strand
      // us in a splashless-with-no-frame loop on the next boot.
      APP_STATE.showBootScreen = true;
      APP_STATE.saveToFile();
      if (loadSleepFrameBuffer()) {
        const bool useDifferentialRefresh = gpio.deviceIsX3();
        if (useDifferentialRefresh) {
          // begin() clears the X3 controller RAM, so restore the saved frame as
          // the baseline before replacing the moon with the loading icon.
          renderer.cleanupGrayscaleWithFrameBuffer();
        }

        const auto pageHeight = renderer.getScreenHeight();
        renderer.drawImage(LoadingIcon, 0, pageHeight - LOADINGICON_HEIGHT, LOADINGICON_WIDTH, LOADINGICON_HEIGHT);
        if (useDifferentialRefresh) {
          renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
          allowFastInitialReaderRefresh = true;
        } else {
          renderer.displayBuffer(HalDisplay::HALF_REFRESH);
        }
      } else if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM) {
        activityManager.goToBoot();  // frame file missing, fall back to the splash
      }
      break;
    case BootResume::Splash:
#if !BOOT_SKIP_SPLASH
      activityManager.goToBoot();
#endif
      break;
  }

  // Output polarity is resolved per render by ActivityManager (night mode
  // inverts only the reading surfaces), so nothing to restore here.

  if (recoveryFirmwareMode) {
    // Skip normal home/reader routing: jump straight into the SD firmware picker.
    activityManager.replaceActivity(
        std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInputManager, /*recoveryMode=*/true));
  } else if (rebootedFromPanic) {
    // If we rebooted from a panic, go to crash report screen to show the panic info
    activityManager.goToCrashReport();
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_READER &&
             !APP_STATE.openEpubPath.empty()) {
    activityManager.goToReader(APP_STATE.openEpubPath);
  } else if (resume == BootResume::Silent) {
    // target == home (or reader with no open book): land on home — don't fall
    // through to the sleep-wake "resume reader" logic, which fires on stale
    // openEpubPath + lastSleepFromReader from a prior session.
    activityManager.goHome();
  } else if (APP_STATE.openEpubPath.empty() || !APP_STATE.lastSleepFromReader ||
             mappedInputManager.isPressed(MappedInputManager::Button::Back) || APP_STATE.readerActivityLoadCount > 0) {
    // Boot to home screen if no book is open, last sleep was not from reader, back button is held, or reader activity
    // crashed (indicated by readerActivityLoadCount > 0)
    activityManager.goHome();
  } else {
    // Clear app state to avoid getting into a boot loop if the epub doesn't load
    const auto path = APP_STATE.openEpubPath;
    APP_STATE.openEpubPath = "";
    APP_STATE.readerActivityLoadCount++;
    APP_STATE.saveToFile();
    activityManager.goToReader(path, allowFastInitialReaderRefresh);
  }

  if (resume == BootResume::Silent) {
    // Block until the first paint physically completes. refreshDisplay()
    // waits on the panel BUSY pin so when this returns the user can see the
    // new activity. Without the wait, an edge captured by gpio.update()
    // during boot dispatches against an invisible Home and the default
    // selectorIndex=0 opens the most-recent book.
    activityManager.requestUpdateAndWait();
    // Absorb any button held at this point into currentState as a non-edge:
    // two gpio.update() calls separated by > InputManager's 5ms debounce
    // transition the held bit through lastDebounceTime into currentState
    // without setting pressedEvents, so the first loop()'s own gpio.update()
    // sees state == currentState and emits nothing.
    gpio.update();
    delay(10);
    gpio.update();
  }

  allowSleepAt = millis() + 2000;
}

void loop() {
  static unsigned long maxLoopDuration = 0;
  const unsigned long loopStartTime = millis();
  static unsigned long lastMemPrint = 0;

  gpio.setSharedConfirmPowerShortPressEmitsPower(SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP);
  gpio.update();
  halTiltSensor.update(SETTINGS.tiltPageTurn, SETTINGS.orientation, activityManager.isReaderActivity());

  renderer.setFadingFix(SETTINGS.fadingFix);
  renderer.setTextBwThreshold(SETTINGS.textBwThreshold());

  if (Serial && millis() - lastMemPrint >= 10000) {
    LOG_INF("MEM", "Free: %d bytes, Total: %d bytes, Min Free: %d bytes, MaxAlloc: %d bytes", ESP.getFreeHeap(),
            ESP.getHeapSize(), ESP.getMinFreeHeap(), ESP.getMaxAllocHeap());
    lastMemPrint = millis();
  }

  // Handle incoming serial commands,
  // nb: we use logSerial from logging to avoid deprecation warnings
  if (logSerial.available() > 0) {
    String line = logSerial.readStringUntil('\n');
    if (line.startsWith("CMD:")) {
      String cmd = line.substring(4);
      cmd.trim();
      if (cmd == "SCREENSHOT") {
        const uint32_t bufferSize = display.getBufferSize();
        logSerial.printf("SCREENSHOT_START:%d\n", bufferSize);
        uint8_t* buf = display.getFrameBuffer();
        logSerial.write(buf, bufferSize);
        logSerial.printf("SCREENSHOT_END\n");
      } else if (cmd == "INKBOX") {
        // Bounding box of black pixels in logical (rotated) coordinates.
        RenderLock lock;
        const int W = renderer.getScreenWidth(), H = renderer.getScreenHeight();
        int x0 = W, x1 = -1, y0 = H, y1 = -1;
        for (int y = 0; y < H; ++y)
          for (int x = 0; x < W; ++x)
            if (renderer.readPixel(x, y)) {
              x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
            }
        logSerial.printf("[INK] screen %dx%d ink x=%d..%d (left gap %d, right gap %d) y=%d..%d\n", W, H, x0, x1, x0,
                         W - 1 - x1, y0, y1);
      } else if (cmd.startsWith("OPEN ")) {
        // Test hook: open a book by path, e.g. CMD:OPEN /book/x.epub
        LOG_INF("TEST", "Open %s", cmd.substring(5).c_str());
        activityManager.goToReader(cmd.substring(5).c_str());
      } else if (cmd.startsWith("RM ")) {
        // Test hook: delete one file (e.g. an image cache) to force a rebuild.
        const bool ok = Storage.remove(cmd.substring(3).c_str());
        LOG_INF("TEST", "rm %s: %s", cmd.substring(3).c_str(), ok ? "ok" : "failed");
      } else if (cmd == "REBOOT") {
        esp_restart();
      } else if (cmd.startsWith("SPINE ")) {
        EpubReaderActivity::pendingSpineJump = cmd.substring(6).toInt();
      } else if (cmd == "PAGETEXT" || cmd == "PAGETEXT OFF") {
        EpubReaderActivity::dumpPageText = (cmd == "PAGETEXT");
      } else if (cmd.startsWith("LS ")) {
        // Test hook: list a directory on the card.
        HalFile dir = Storage.open(cmd.substring(3).c_str(), O_RDONLY);
        if (dir && dir.isDirectory()) {
          for (HalFile f = dir.openNextFile(); f; f = dir.openNextFile()) {
            char name[256];
            f.getName(name, sizeof(name));
            LOG_INF("LS", "%s%s", name, f.isDirectory() ? "/" : "");
          }
        } else {
          LOG_INF("LS", "not a directory");
        }
      } else if (cmd.startsWith("GLYPH ")) {
        // Diagnostics: how the reader font draws each character of a string.
        const String t = cmd.substring(6);
        renderer.debugGlyphs(SETTINGS.getReaderFontId(), t.c_str(), EpdFontFamily::REGULAR);
        renderer.debugGlyphs(SETTINGS.getReaderFontId(), t.c_str(), EpdFontFamily::BOLD);
      } else if (cmd == "HOME") {
        activityManager.goHome();
      } else if (cmd == "USB" || cmd == "USB NOPROG") {
        // Test hook: start USB Transfer; NOPROG = no on-screen progress updates.
        UsbTransferActivity::showProgress = (cmd == "USB");
        activityManager.goToUsbTransfer();
      } else if (cmd.startsWith("KEY ")) {
        // Test hook: short press of BACK/CONFIRM/LEFT/RIGHT/UP/DOWN/POWER.
        static const char* kNames[] = {"BACK", "CONFIRM", "LEFT", "RIGHT", "UP", "DOWN", "POWER"};
        const String name = cmd.substring(4);
        for (uint8_t i = 0; i < 7; ++i) {
          if (name == kNames[i]) {
            injectedKeyMask = static_cast<uint8_t>(1U << i);
            injectedKeyUntil = millis() + 120;
            fastPollUntil = millis() + 1500;
            LOG_INF("TEST", "Key %s", kNames[i]);
          }
        }
      } else if (cmd == "CRASHREPORT") {
        HalFile f = Storage.open("/crash_report.txt", O_RDONLY);
        if (f) {
          char buf[256];
          int n;
          while ((n = f.read(buf, sizeof(buf))) > 0) logSerial.write(reinterpret_cast<const uint8_t*>(buf), n);
          f.close();
          logSerial.println();
        } else {
          logSerial.println("[SYS] no crash report");
        }
      } else if (cmd == "BATTLOG") {
        BatteryLog::flush();
        BatteryLog::dump(logSerial);
#if defined(FREEINK_DEVICE_LILYGO) && FREEINK_DEVICE_LILYGO
      } else if (cmd == "CHGREGS") {
        // BQ25896 register dump (REG02 bit6 = continuous ADC, REG07 = watchdog).
        BoardT5S3::ScopedI2CLock lock;
        for (uint8_t r = 0; r <= 0x14; ++r) {
          Wire.beginTransmission(T5S3_BQ25896_ADDR);
          Wire.write(r);
          uint8_t v = 0xFF;
          if (Wire.endTransmission(false) == 0 && Wire.requestFrom(static_cast<uint8_t>(T5S3_BQ25896_ADDR), static_cast<uint8_t>(1)) == 1) {
            v = Wire.read();
          }
          logSerial.printf("[CHG] REG%02X=0x%02X\n", r, v);
        }
#endif
      } else if (cmd == "BATTERY") {
        static const BatteryMonitor battery;
        logSerial.printf("[BATT] ui percent=%u usb=%d charging=%d\n", powerManager.getBatteryPercentage(),
                         gpio.isUsbConnected(), battery.isCharging());
        battery.logDiagnostics();
      } else if (cmd.startsWith("GAUGECAP ")) {
        static const BatteryMonitor battery;
        battery.configureGaugeCapacity(static_cast<uint16_t>(cmd.substring(9).toInt()));
        battery.logDiagnostics();
      } else if (cmd.startsWith("CALIBRATE IMG ")) {
        // CALIBRATE IMG <path> <w> <h> [Q]
        char path[160] = {};
        int w = 0, h = 0;
        if (sscanf(cmd.c_str() + 14, "%159s %d %d", path, &w, &h) == 3 && w > 0 && h > 0) {
          RenderLock lock;
          HalPowerManager::Lock cpuLock;  // full CPU clock, as during a real render
          runBookImageCalibration(renderer, path, w, h, cmd.endsWith(" Q"));
        }
      } else if (cmd.startsWith("CALIBRATE")) {
        // Developer display calibration screens (see util/DisplayCalibration.h).
        RenderLock lock;
        runDisplayCalibration(renderer, cmd.indexOf("TEXT") >= 0, cmd.endsWith(" Q"));
      }
    }
  }

  // Check for any user activity (button press or release) or active background work
  static unsigned long lastActivityTime = millis();
  if (gpio.wasAnyPressed() || gpio.wasAnyReleased() || gpio.wasTouchActivity() || halTiltSensor.hadActivity() ||
      activityManager.preventAutoSleep()) {
    lastActivityTime = millis();         // Reset inactivity timer
    powerManager.setPowerSaving(false);  // Restore normal CPU frequency on user activity
    powerManager.setLightSleepAllowed(false);
    BatteryLog::noteActivity();
  }

#if EPUB_IMAGE_GRAY8
  // Write .pxg caches of newly decoded images once the reader is idle, so the
  // SD write is not on the page-render path.
  if (millis() - lastActivityTime > 1000 && !RenderLock::peek() && Gray8ImageCache::hasPendingSaves()) {
    RenderLock lock;
    Gray8ImageCache::flushPendingSaves();
  }
#endif

  // Let wake continue as soon as its hold has been verified. The release can
  // arrive after setup, so consume that one input frame rather than making it
  // a page turn, refresh, or other short power-button action.
  if (wakePowerReleasePending && !gpio.isPressed(HalGPIO::BTN_POWER)) {
    wakePowerReleasePending = false;
    return;
  }

  static bool screenshotButtonsReleased = true;
  static bool screenshotComboActive = false;
  if (gpio.isPressed(HalGPIO::BTN_POWER) && gpio.isPressed(HalGPIO::BTN_DOWN)) {
    screenshotComboActive = true;
    if (screenshotButtonsReleased) {
      screenshotButtonsReleased = false;
      {
        RenderLock lock;
        ScreenshotUtil::takeScreenshot(renderer);
      }
    }
    return;
  }
  if (screenshotComboActive) {
    if (gpio.isPressed(HalGPIO::BTN_POWER)) return;
    if (gpio.wasReleased(HalGPIO::BTN_POWER)) {
      screenshotButtonsReleased = true;
      screenshotComboActive = false;
      return;
    }
    screenshotButtonsReleased = true;
    screenshotComboActive = false;
  }

  const unsigned long sleepTimeoutMs = SETTINGS.getSleepTimeoutMs();
  if (sleepTimeoutMs > 0 && millis() - lastActivityTime >= sleepTimeoutMs) {
    LOG_DBG("SLP", "Auto-sleep triggered after %lu ms of inactivity", sleepTimeoutMs);
    enterDeepSleep(true);
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  // A hold that woke the device must be released before it can count as a new
  // in-app long press. Otherwise a user who keeps holding after wake would put
  // the device straight back to sleep once allowSleepAt expires.
  static bool powerReleasedSinceWake = false;
  if (!gpio.isPressed(HalGPIO::BTN_POWER)) powerReleasedSinceWake = true;

  if (powerReleasedSinceWake && millis() >= allowSleepAt && gpio.isPressed(HalGPIO::BTN_POWER) &&
      gpio.getPowerButtonHeldTime() > SETTINGS.getPowerButtonDuration()) {
    // If the screenshot combination is potentially being pressed, don't sleep
    if (gpio.isPressed(HalGPIO::BTN_DOWN)) {
      return;
    }
    enterDeepSleep();
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  // SLEEP via release edge: the hold-based trigger above requires BTN_POWER to
  // still read isPressed() at the exact loop iteration that checks it, so a
  // genuinely quick tap (press and release faster than one loop cadence) can
  // release before that check ever sees it held. wasReleased() doesn't have
  // that timing gap — it's latched from the edge, not sampled live — so add
  // it as a safety net alongside the existing mechanism (harmless overlap:
  // if the hold-based path already slept, this line never gets a chance to run).
  if (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP &&
      mappedInputManager.wasReleased(MappedInputManager::Button::Power)) {
    enterDeepSleep();
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  // Refresh screen when power button is short-pressed with FORCE_REFRESH setting.
  if (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH &&
      mappedInputManager.wasReleased(MappedInputManager::Button::Power)) {
    LOG_DBG("MAIN", "Manual screen refresh triggered");
    if (!activityManager.handleForcedRefresh()) {
      RenderLock lock;
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    }
  }

  // Frontlight brightness popup. Gated on hasFrontlight() so this stays inert
  // on boards without one, consistent with FrontlightManager's own
  // always-safe-to-construct design; FRONT_LIGHT is only offered in Settings
  // on boards where it does something, but the runtime gate is unconditional
  // in case a build without the UI check ever has this value set.
  if (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FRONT_LIGHT &&
      mappedInputManager.wasReleased(MappedInputManager::Button::Power) && display.hasFrontlight()) {
    activityManager.pushActivity(std::make_unique<FrontlightPopupActivity>(renderer, mappedInputManager));
  }

#if defined(FREEINK_DEVICE_LILYGO) && FREEINK_DEVICE_LILYGO
  // T5S3's two extra buttons get the same FORCE_REFRESH short-click action as
  // BOOT/Power (see SETTINGS.shortIo48Btn / shortHomeBtn).
  if (SETTINGS.shortIo48Btn == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH &&
      mappedInputManager.wasReleased(MappedInputManager::Button::Down)) {
    LOG_DBG("MAIN", "Manual screen refresh triggered (IO48)");
    if (!activityManager.handleForcedRefresh()) {
      RenderLock lock;
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    }
  }
  if (SETTINGS.shortHomeBtn == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH &&
      mappedInputManager.wasReleased(MappedInputManager::Button::Home)) {
    LOG_DBG("MAIN", "Manual screen refresh triggered (Home)");
    if (!activityManager.handleForcedRefresh()) {
      RenderLock lock;
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    }
  }

  // SLEEP for IO48/Home: unlike Power/BOOT (which reinterprets its own
  // hold-to-sleep duration via getPowerButtonDuration()), these are tap-only
  // buttons with no hold gesture of their own, so SLEEP dispatches directly.
  if ((SETTINGS.shortIo48Btn == CrossPointSettings::SHORT_PWRBTN::SLEEP &&
       mappedInputManager.wasReleased(MappedInputManager::Button::Down)) ||
      (SETTINGS.shortHomeBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP &&
       mappedInputManager.wasReleased(MappedInputManager::Button::Home))) {
    enterDeepSleep();
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  if (((SETTINGS.shortIo48Btn == CrossPointSettings::SHORT_PWRBTN::FRONT_LIGHT &&
       mappedInputManager.wasReleased(MappedInputManager::Button::Down)) ||
      (SETTINGS.shortHomeBtn == CrossPointSettings::SHORT_PWRBTN::FRONT_LIGHT &&
       mappedInputManager.wasReleased(MappedInputManager::Button::Home))) &&
      display.hasFrontlight()) {
    activityManager.pushActivity(std::make_unique<FrontlightPopupActivity>(renderer, mappedInputManager));
  }

  // IO48 long-press (2s): confirm, then a real power-off (BQ25896 BATFET
  // disconnect via HalPowerManager::requestShutdown()), not deep sleep.
  // Fixed gesture (not a shortIo48Btn option) since it needs to coexist with
  // whatever short-click action is already assigned to this button.
  static constexpr unsigned long IO48_SHUTDOWN_HOLD_MS = 2000;
  static bool io48ShutdownArmed = true;
  if (mappedInputManager.isPressed(MappedInputManager::Button::Down)) {
    if (io48ShutdownArmed && mappedInputManager.getHeldTime() >= IO48_SHUTDOWN_HOLD_MS) {
      io48ShutdownArmed = false;  // fire once per hold, not every loop tick while still held
      activityManager.pushActivity(std::make_unique<ShutdownConfirmActivity>(renderer, mappedInputManager));
    }
  } else {
    io48ShutdownArmed = true;
  }
#endif

  // Refresh the battery icon when USB is plugged or unplugged.
  // Placed after sleep guards so we never queue a render that won't be processed.
  if (gpio.wasUsbStateChanged()) {
    activityManager.requestUpdate();
  }

  {
    uint8_t f = 0;
    if (gpio.isUsbConnected()) f |= BatteryLog::FLAG_USB;
    if (powerManager.lightSleepAllowed()) f |= BatteryLog::FLAG_LIGHT_SLEEP;
    if (display.isFrontlightOn()) f |= BatteryLog::FLAG_FRONTLIGHT;
    if (idleLongTick) f |= BatteryLog::FLAG_EXP_TICK;
    if (gpio.isTouchAsleep()) f |= BatteryLog::FLAG_TOUCH_SLEEP;
    BatteryLog::tick(f);
    static bool sleepReported = false;
    if (!sleepReported) {
      sleepReported = true;
      BatteryLog::reportDeepSleep(gpio.isUsbConnected());
    }
  }
  SdLog::tick(SETTINGS.sdCardLog);

  const unsigned long activityStartTime = millis();
  activityManager.loop();
  const unsigned long activityDuration = millis() - activityStartTime;

  const unsigned long loopDuration = millis() - loopStartTime;
  if (loopDuration > maxLoopDuration) {
    maxLoopDuration = loopDuration;
    if (maxLoopDuration > 50) {
      LOG_DBG("LOOP", "New max loop duration: %lu ms (activity: %lu ms)", maxLoopDuration, activityDuration);
    }
  }

  // Add delay at the end of the loop to prevent tight spinning
  // When an activity requests skip loop delay (e.g., webserver running), use yield() for faster response
  // Otherwise, use longer delay to save power
  if (activityManager.skipLoopDelay()) {
    powerManager.setPowerSaving(false);  // Make sure we're at full performance when skipLoopDelay is requested
    yield();                             // Give FreeRTOS a chance to run tasks, but return immediately
  } else {
    if (millis() - lastActivityTime >= HalPowerManager::IDLE_POWER_SAVING_MS) {
      // If we've been inactive for a while, increase the delay to save power
      powerManager.setPowerSaving(true);  // Lower CPU frequency after extended inactivity
#if IDLE_LIGHT_SLEEP
      // Automatic light sleep between loop ticks: the chip sleeps during
      // delay() and wakes on the next timer tick, so input polling continues.
      // Not while USB is attached (USB serial drops in light sleep, and the
      // battery is charging anyway), the front light is on (its PWM stops),
      // or a render is in flight.
      const bool sleepOk = !gpio.isUsbConnected() && !display.isFrontlightOn() && !RenderLock::peek();
      powerManager.setLightSleepAllowed(sleepOk);
#endif
      // Touch sleep (setting): after TOUCH_SLEEP_IDLE_MS idle on battery, either
      // on a book page only or anywhere. Any button press wakes it again.
      bool wantTouchSleep = false;
      if (gpio.hasTouch() && (IDLE_POWER_TEST_ON_USB || !gpio.isUsbConnected()) &&
          millis() - lastActivityTime >= TOUCH_SLEEP_IDLE_MS) {
        wantTouchSleep = SETTINGS.touchSleep == CrossPointSettings::TOUCH_SLEEP_ALWAYS ||
                         (SETTINGS.touchSleep == CrossPointSettings::TOUCH_SLEEP_READING &&
                          activityManager.isCurrentReaderActivity());
      }
      if (wantTouchSleep != gpio.isTouchAsleep()) {
        gpio.setTouchSleep(wantTouchSleep);
        LOG_DBG("PWR", "Touch %s", wantTouchSleep ? "asleep" : "awake");
        if (gpio.isTouchAsleep()) refreshTouchIcon();
      }
#if defined(FREEINK_DEVICE_LILYGO) && FREEINK_DEVICE_LILYGO && IDLE_LIGHT_SLEEP
      // Slow tick on battery, with GPIO wake so buttons/touch stay instant.
      idleLongTick = (sleepOk || IDLE_POWER_TEST_ON_USB) && static_cast<long>(millis() - fastPollUntil) >= 0;
      if (idleLongTick) {
        IdleWake::arm(!gpio.isTouchAsleep());
        if (IdleWake::wait(IDLE_TICK_MS)) {
          fastPollUntil = millis() + 1000;
          LOG_DBG("PWR", "Idle wake by input pin");
        }
      } else if (sleepOk || IDLE_POWER_TEST_ON_USB) {
        IdleWake::disarm();
        delay(10);
      } else {
        IdleWake::disarm();
        delay(50);
      }
#else
      delay(50);
#endif
    } else {
      idleLongTick = false;
#if defined(FREEINK_DEVICE_LILYGO) && FREEINK_DEVICE_LILYGO && IDLE_LIGHT_SLEEP
      IdleWake::disarm();
#endif
      if (gpio.isTouchAsleep()) {
        gpio.setTouchSleep(false);
        LOG_DBG("PWR", "Touch awake");
        // Clear the crossed-out icon; coalesces with the page turn that
        // usually caused the wake, so it costs nothing extra then.
        if (activityManager.isCurrentReaderActivity()) activityManager.requestUpdate();
      }
      // Short delay to prevent tight loop while still being responsive
      delay(10);
    }
  }
}

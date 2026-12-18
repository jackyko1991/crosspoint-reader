#include "UsbTransferActivity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <HalPowerManager.h>
#include <SDCardManager.h>

#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/BatteryLog.h"
#include "util/SdLog.h"

#if FREEINK_CAP_USB_MSC
#include <UsbMassStorage.h>
#endif
#if EPUB_IMAGE_GRAY8
#include <Epub/converters/Gray8ImageCache.h>
#endif

namespace {
#if FREEINK_CAP_USB_MSC
freeink::UsbMassStorage msc;
#endif

Rect doneButton(const GfxRenderer& r) {
  const int w = 220, h = 64;
  return Rect{(r.getScreenWidth() - w) / 2, r.getScreenHeight() - 60 - h, w, h};
}
}  // namespace

struct UsbTransferActivity::PowerHold {
  HalPowerManager::Lock lock;
};

void UsbTransferActivity::onExit() {
  delete powerHold;
  powerHold = nullptr;
  Activity::onExit();
}

void UsbTransferActivity::onEnter() {
  Activity::onEnter();
  powerHold = new PowerHold();
#if FREEINK_CAP_USB_MSC
  // Write out everything the reader still holds for the card, then hand the
  // card over. From here until restart all storage calls fail harmlessly.
  BatteryLog::flush();
  SdLog::flush();
#if EPUB_IMAGE_GRAY8
  {
    RenderLock lock;  // the image cache is shared with the render task
    Gray8ImageCache::flushPendingSaves();
  }
#endif
  // Keep macOS from indexing the card (Spotlight reads every book over the
  // slow USB link) or keeping a trash folder and an event log on it.
  auto touch = [](const char* path) {
    if (!Storage.exists(path)) {
      HalFile f = Storage.open(path, O_WRONLY | O_CREAT);
      f.close();
    }
  };
  touch("/.metadata_never_index");
  touch("/.Trashes");
  Storage.ensureDirectoryExists("/.fseventsd");
  touch("/.fseventsd/no_log");
  if (!Storage.lendToUsb()) {
    LOG_ERR("USB", "SD card not ready, USB transfer not started");
    state = State::Failed;
  } else if (!msc.begin(SdMan.rawBlockDevice())) {
    LOG_ERR("USB", "USB mass storage start failed");
    state = State::Failed;  // the volume is unmounted: Done restarts
  } else {
    LOG_INF("USB", "SD card shown over USB");
    state = State::Waiting;
  }
#else
  state = State::Failed;
#endif
  requestUpdate();
}

void UsbTransferActivity::finishAndRestart() {
#if FREEINK_CAP_USB_MSC
  if (state == State::Failed && Storage.ready()) {
    finish();  // the card was never handed over
    return;
  }
  state = State::Restarting;
  requestUpdateAndWait();
  msc.end();  // flushes buffered writes, waits for any transfer in flight
  // One summary line (no periodic logging: serial output shares the USB link).
  freeink::UsbMassStorage::logStats([](const char* l) { LOG_INF("USB", "%s", l); });
  // Do NOT return the card to the app here: SdFat's view of the volume predates
  // the host's changes. The restart mounts it fresh.
  LOG_INF("USB", "USB transfer finished, restarting to Home");
  silentRestart();  // lands on Home, not back in the last book
#else
  finish();
#endif
}

void UsbTransferActivity::loop() {
  if (state == State::Restarting) return;
  int tx = 0, ty = 0;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      (mappedInput.wasScreenTapped(tx, ty) && [&] {
        const Rect b = doneButton(renderer);
        return tx >= b.x && tx < b.x + b.width && ty >= b.y && ty < b.y + b.height;
      }())) {
    finishAndRestart();
    return;
  }
#if FREEINK_CAP_USB_MSC
  if (state == State::Waiting || state == State::Connected) {
    const bool host = msc.hostConnected();
    // A USB bus reset by the computer drops the link for a moment; only a
    // link gone for 3 s counts as the cable being pulled.
    if (host) {
      hostLostMs = 0;
    } else if (hostSeen && hostLostMs == 0) {
      hostLostMs = millis() | 1;
      LOG_INF("USB", "USB link dropped");
    }
    if (msc.ejected()) {
      LOG_INF("USB", "Computer ejected the drive");
      restartReason = tr(STR_USB_EJECTED);
      finishAndRestart();
    } else if (hostLostMs && millis() - hostLostMs > 3000) {
      LOG_INF("USB", "USB link gone for 3 s (cable pulled)");
      restartReason = tr(STR_USB_LINK_LOST);
      finishAndRestart();
    } else if (host && state == State::Waiting) {
      hostSeen = true;
      state = State::Connected;
      requestUpdate();
    }
    // Progress line, sampled every 4 s (a screen update every 4 s while
    // copying; nothing while idle).
    const unsigned long now = millis();
    if (state == State::Connected && now - lastKbMs >= 4000) {
      const uint32_t kb = freeink::UsbMassStorage::writtenKb();
      const bool nowCopying = kb != lastKb;
      rateKbs = lastKbMs ? (kb - lastKb) * 1000 / (now - lastKbMs) : 0;
      lastKb = kb;
      lastKbMs = now;
      if (nowCopying) LOG_DBG("USB", "written %lu KB, %lu KB/s", (unsigned long)kb, (unsigned long)rateKbs);
      if ((nowCopying || copying) && showProgress) {
        copying = nowCopying;
        shownKb = kb;
        requestUpdate();
      }
    }
  }
#endif
}

void UsbTransferActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, tr(STR_USB_TRANSFER));

  const int lh = renderer.getLineHeight(UI_12_FONT_ID) + 12;
  int y = metrics.topPadding + metrics.headerHeight + 80;
  auto line = [&](const char* s) {
    renderer.drawCenteredText(UI_12_FONT_ID, y, s);
    y += lh;
  };
  switch (state) {
    case State::Starting:
    case State::Waiting:
      line(tr(STR_USB_PLUG_IN));
      break;
    case State::Connected:
      line(tr(STR_USB_CONNECTED));
      y += lh / 2;
      line(tr(STR_USB_EJECT_HINT));
      if (shownKb > 0) {
        char buf[96];
        if (copying)
          snprintf(buf, sizeof(buf), "%s %.1f MB (%.2f MB/s)", tr(STR_USB_RECEIVING), shownKb / 1024.0f,
                   rateKbs / 1024.0f);
        else
          snprintf(buf, sizeof(buf), "%s %.1f MB", tr(STR_USB_RECEIVED), shownKb / 1024.0f);
        y += lh / 2;
        line(buf);
      }
      break;
    case State::Failed:
      line(tr(STR_USB_FAILED));
      break;
    case State::Restarting:
      if (restartReason) line(restartReason);
      line(tr(STR_USB_RESTARTING));
      break;
  }
  if (state != State::Restarting) {
    y += lh / 2;
    line(tr(STR_USB_DONT_UNPLUG));
    const Rect b = doneButton(renderer);
    renderer.drawRect(b.x, b.y, b.width, b.height, 2, true);
    UITheme::drawCenteredText(renderer, b, UI_12_FONT_ID, b.y + (b.height - renderer.getLineHeight(UI_12_FONT_ID)) / 2,
                              tr(STR_DONE));
  }
  renderer.displayBuffer();
}

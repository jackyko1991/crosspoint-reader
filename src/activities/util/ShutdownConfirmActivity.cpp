#include "ShutdownConfirmActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <I18n.h>

#include "fontIds.h"
#include "util/BatteryLog.h"
#include "util/SdLog.h"

ShutdownConfirmActivity::ShutdownConfirmActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("ShutdownConfirm", renderer, mappedInput) {}

void ShutdownConfirmActivity::onOptionSelected(const int index) {
  if (index != 1) {  // 0 = Cancel
    finish();
    return;
  }
  // Rendered in render(): draw + flush the "Shutting Down" screen first, THEN
  // call requestShutdown() — e-ink retains that image with no power, so it's
  // the last thing visible if the cut is immediate. Calling requestShutdown()
  // before the flush risks losing power before the message ever reaches the
  // panel.
  state_ = State::ShuttingDown;
  requestUpdate(true);
}

void ShutdownConfirmActivity::onEnter() {
  Activity::onEnter();
  const char* options[] = {I18N.get(StrId::STR_CANCEL), I18N.get(StrId::STR_SHUT_DOWN)};
  popup_.show(tr(STR_SHUT_DOWN_CONFIRM), options, 2, 0, [this](const int index) { onOptionSelected(index); });
  requestUpdate(true);
}

void ShutdownConfirmActivity::loop() {
  if (state_ != State::Confirming) {
    // Refused screen waits for Back, Confirm or a tap; ShuttingDown has
    // already committed by the time loop() can run again (see render()).
    using Button = MappedInputManager::Button;
    if (state_ == State::Refused &&
        (mappedInput.wasReleased(Button::Back) || mappedInput.wasReleased(Button::Confirm) ||
         mappedInput.wasScreenTouchReleased())) {
      finish();
    }
    return;
  }
  if (popup_.handleInput(mappedInput, [this] { requestUpdate(); })) return;
  finish();  // dismissed without a selection (Back / tap outside)
}

void ShutdownConfirmActivity::render(RenderLock&& lock) {
  renderer.clearScreen();

  if (state_ == State::Confirming) {
    popup_.render(renderer);
    renderer.displayBuffer();
    return;
  }

  const bool shuttingDown = state_ == State::ShuttingDown;
  renderer.drawCenteredText(UI_12_FONT_ID, renderer.getScreenHeight() / 2 - 20,
                            shuttingDown ? tr(STR_SHUTTING_DOWN) : tr(STR_SHUTDOWN_REFUSED), true, EpdFontFamily::BOLD);
  renderer.displayBuffer(HalDisplay::RefreshMode::FULL_REFRESH);

  if (shuttingDown) {
    // The message above is now physically on the panel. If requestShutdown()
    // actually cuts power, everything past this point simply never executes —
    // that's fine, the panel keeps showing what it last displayed.
    BatteryLog::flush();
    SdLog::flush();
    if (!powerManager.requestShutdown()) {
      state_ = State::Refused;
      requestUpdate(true);
    }
  }
}

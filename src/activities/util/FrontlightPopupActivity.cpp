#include "FrontlightPopupActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "components/UITheme.h"
#include "fontIds.h"

FrontlightPopupActivity::FrontlightPopupActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("FrontlightPopup", renderer, mappedInput) {}

void FrontlightPopupActivity::onEnter() {
  Activity::onEnter();
  brightness_ = display.getFrontlightBrightness();
  isOn_ = display.isFrontlightOn();
  lastActivityAt_ = millis();
  requestUpdate();
}

void FrontlightPopupActivity::adjustBrightness(const int delta) {
  const int clamped = std::clamp(static_cast<int>(brightness_) + delta, 0, 100);
  brightness_ = static_cast<uint8_t>(clamped);
  display.setFrontlightBrightness(brightness_);
  isOn_ = brightness_ > 0;
  lastActivityAt_ = millis();
  requestUpdate();
}

void FrontlightPopupActivity::toggleOnOff() {
  if (isOn_) {
    display.frontlightOff();
  } else {
    display.frontlightOn();
  }
  isOn_ = display.isFrontlightOn();
  brightness_ = display.getFrontlightBrightness();
  lastActivityAt_ = millis();
  requestUpdate();
}

void FrontlightPopupActivity::dismiss() { finish(); }

void FrontlightPopupActivity::loop() {
  const int screenWidth = renderer.getScreenWidth();
  const int screenHeight = renderer.getScreenHeight();
  const int barWidth = std::min(360, std::max(0, screenWidth - 40));
  constexpr int barHeight = 16;
  const int barX = std::max(0, (screenWidth - barWidth) / 2);
  const int barY = screenHeight / 2;
  constexpr int sideBtnW = 48;
  constexpr int sideBtnH = 48;
  const Rect minusRect{barX - sideBtnW - 12, barY - (sideBtnH - barHeight) / 2, sideBtnW, sideBtnH};
  const Rect plusRect{barX + barWidth + 12, barY - (sideBtnH - barHeight) / 2, sideBtnW, sideBtnH};
  constexpr int bottomBtnW = 140;
  constexpr int bottomBtnH = 48;
  constexpr int bottomBtnGap = 20;
  const int bottomBtnsX = (screenWidth - (bottomBtnW * 2 + bottomBtnGap)) / 2;
  const Rect toggleRect{bottomBtnsX, barY + 60, bottomBtnW, bottomBtnH};
  const Rect exitRect{bottomBtnsX + bottomBtnW + bottomBtnGap, barY + 60, bottomBtnW, bottomBtnH};

  // Live drag on the slider, mirroring IntervalSelectionActivity: once a touch
  // lands on the bar, brightness follows the finger until release.
  int tx = 0, ty = 0;
  if (mappedInput.isScreenTouchHeld(tx, ty)) {
    if (draggingBar_ || (ty >= barY - 20 && ty < barY + barHeight + 20 && tx >= barX && tx < barX + barWidth)) {
      draggingBar_ = true;
      const int dragged = std::clamp((tx - barX) * 100 / std::max(1, barWidth - 1), 0, 100);
      if (dragged != brightness_) {
        brightness_ = static_cast<uint8_t>(dragged);
        display.setFrontlightBrightness(brightness_);
        isOn_ = brightness_ > 0;
        lastActivityAt_ = millis();
        requestUpdate();
      }
      return;
    }
  } else if (draggingBar_) {
    draggingBar_ = false;
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    dismiss();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    toggleOnOff();
    return;
  }

  if (mappedInput.wasScreenTapped(tx, ty)) {
    if (ty >= barY - 20 && ty < barY + barHeight + 20 && tx >= barX && tx < barX + barWidth) {
      const int tapped = std::clamp((tx - barX) * 100 / std::max(1, barWidth - 1), 0, 100);
      brightness_ = static_cast<uint8_t>(tapped);
      display.setFrontlightBrightness(brightness_);
      isOn_ = brightness_ > 0;
      lastActivityAt_ = millis();
      requestUpdate();
      return;
    }
    if (tx >= minusRect.x && tx < minusRect.x + minusRect.width && ty >= minusRect.y &&
        ty < minusRect.y + minusRect.height) {
      adjustBrightness(-STEP_PERCENT);
      return;
    }
    if (tx >= plusRect.x && tx < plusRect.x + plusRect.width && ty >= plusRect.y &&
        ty < plusRect.y + plusRect.height) {
      adjustBrightness(STEP_PERCENT);
      return;
    }
    if (tx >= toggleRect.x && tx < toggleRect.x + toggleRect.width && ty >= toggleRect.y &&
        ty < toggleRect.y + toggleRect.height) {
      toggleOnOff();
      return;
    }
    if (tx >= exitRect.x && tx < exitRect.x + exitRect.width && ty >= exitRect.y &&
        ty < exitRect.y + exitRect.height) {
      dismiss();
      return;
    }
    // Tap outside every control dismisses, matching the popup convention elsewhere.
    dismiss();
    return;
  }

  const uint8_t brightnessBefore = brightness_;
  // BOOT (nav up) brightens, IO48 (nav down) dims; holding repeats.
  buttonNavigator_.onPressAndContinuous({MappedInputManager::Button::NavPrevious},
                                        [this] { adjustBrightness(STEP_PERCENT); });
  buttonNavigator_.onPressAndContinuous({MappedInputManager::Button::NavNext},
                                        [this] { adjustBrightness(-STEP_PERCENT); });
  buttonNavigator_.onPressAndContinuous({MappedInputManager::Button::Left},
                                        [this] { adjustBrightness(-STEP_PERCENT); });
  buttonNavigator_.onPressAndContinuous({MappedInputManager::Button::Right},
                                        [this] { adjustBrightness(STEP_PERCENT); });
  if (brightness_ != brightnessBefore) {
    return;  // adjustBrightness() already reset lastActivityAt_ and requested an update
  }

  if (millis() - lastActivityAt_ >= IDLE_DISMISS_MS) {
    dismiss();
  }
}

void FrontlightPopupActivity::render(RenderLock&& lock) {
  renderer.clearScreen();

  const int screenWidth = renderer.getScreenWidth();
  const int screenHeight = renderer.getScreenHeight();

  renderer.drawCenteredText(UI_12_FONT_ID, screenHeight / 2 - 80, tr(STR_FRONTLIGHT_BRIGHTNESS), true,
                            EpdFontFamily::BOLD);

  const int barWidth = std::min(360, std::max(0, screenWidth - 40));
  constexpr int barHeight = 16;
  const int barX = std::max(0, (screenWidth - barWidth) / 2);
  const int barY = screenHeight / 2;
  constexpr int sideBtnW = 48;
  constexpr int sideBtnH = 48;
  const Rect minusRect{barX - sideBtnW - 12, barY - (sideBtnH - barHeight) / 2, sideBtnW, sideBtnH};
  const Rect plusRect{barX + barWidth + 12, barY - (sideBtnH - barHeight) / 2, sideBtnW, sideBtnH};
  constexpr int bottomBtnW = 140;
  constexpr int bottomBtnH = 48;
  constexpr int bottomBtnGap = 20;
  const int bottomBtnsX = (screenWidth - (bottomBtnW * 2 + bottomBtnGap)) / 2;
  const Rect toggleRect{bottomBtnsX, barY + 60, bottomBtnW, bottomBtnH};
  const Rect exitRect{bottomBtnsX + bottomBtnW + bottomBtnGap, barY + 60, bottomBtnW, bottomBtnH};

  // [-] and [+] buttons flanking the bar.
  renderer.drawRect(minusRect.x, minusRect.y, minusRect.width, minusRect.height);
  renderer.drawRect(plusRect.x, plusRect.y, plusRect.width, plusRect.height);
  UITheme::drawCenteredText(renderer, minusRect, UI_12_FONT_ID, minusRect.y + (minusRect.height - renderer.getLineHeight(UI_12_FONT_ID)) / 2, "-");
  UITheme::drawCenteredText(renderer, plusRect, UI_12_FONT_ID, plusRect.y + (plusRect.height - renderer.getLineHeight(UI_12_FONT_ID)) / 2, "+");

  // Bar + percentage, between the two buttons.
  renderer.drawRect(barX, barY, barWidth, barHeight);
  const int fillWidth = (barWidth - 4) * brightness_ / 100;
  if (fillWidth > 0) {
    renderer.fillRect(barX + 2, barY + 2, fillWidth, barHeight - 4);
  }
  char percentText[8];
  snprintf(percentText, sizeof(percentText), "%u%%", brightness_);
  renderer.drawCenteredText(UI_12_FONT_ID, barY - 40, percentText, true, EpdFontFamily::BOLD);

  // [Toggle] and [Exit] buttons below, side by side.
  renderer.drawRect(toggleRect.x, toggleRect.y, toggleRect.width, toggleRect.height);
  const int toggleTextY = toggleRect.y + (toggleRect.height - renderer.getLineHeight(UI_12_FONT_ID)) / 2;
  UITheme::drawCenteredText(renderer, toggleRect, UI_12_FONT_ID, toggleTextY,
                            isOn_ ? tr(STR_STATE_ON) : tr(STR_STATE_OFF));

  renderer.drawRect(exitRect.x, exitRect.y, exitRect.width, exitRect.height);
  const int exitTextY = exitRect.y + (exitRect.height - renderer.getLineHeight(UI_12_FONT_ID)) / 2;
  UITheme::drawCenteredText(renderer, exitRect, UI_12_FONT_ID, exitTextY, tr(STR_EXIT));

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_TOGGLE), "-", "+");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
}

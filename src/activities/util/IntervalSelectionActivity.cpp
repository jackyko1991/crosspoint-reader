#include "IntervalSelectionActivity.h"

#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <utility>

#include "components/UITheme.h"
#include "fontIds.h"

namespace {
// On-screen controls for touch boards, which have no front-button hint bar:
// -/+ beside the slider and Cancel/Confirm below the step hints.
struct TouchControls {
  Rect minus, plus, cancel, confirm;
};

TouchControls touchControls(const int screenWidth, const int barX, const int barY, const int barWidth,
                            const int barHeight) {
  constexpr int sideBtn = 48;
  constexpr int btnW = 140;
  constexpr int btnH = 48;
  constexpr int gap = 20;
  const int btnsX = (screenWidth - (btnW * 2 + gap)) / 2;
  const int btnY = barY + 90;
  return TouchControls{Rect{barX - sideBtn - 12, barY - (sideBtn - barHeight) / 2, sideBtn, sideBtn},
                       Rect{barX + barWidth + 12, barY - (sideBtn - barHeight) / 2, sideBtn, sideBtn},
                       Rect{btnsX, btnY, btnW, btnH}, Rect{btnsX + btnW + gap, btnY, btnW, btnH}};
}

bool inRect(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

void drawBoxButton(GfxRenderer& renderer, const Rect& r, const char* label) {
  renderer.drawRect(r.x, r.y, r.width, r.height);
  UITheme::drawCenteredText(renderer, r, UI_12_FONT_ID, r.y + (r.height - renderer.getLineHeight(UI_12_FONT_ID)) / 2,
                            label);
}
}  // namespace

int IntervalSelectionActivity::clampedValue(const int candidate) const {
  return std::clamp(candidate, minValue, maxValue);
}

void IntervalSelectionActivity::onEnter() {
  Activity::onEnter();
  value = clampedValue(value);
  requestUpdate();
}

void IntervalSelectionActivity::adjustValue(const int delta) {
  value = clampedValue(value + delta);
  requestUpdate();
}

void IntervalSelectionActivity::drawStepHintLine(const int y, const StrId labelId, const int step) {
  char stepText[24];
  if (valueFormatId != StrId::STR_NONE_OPT) {
    snprintf(stepText, sizeof(stepText), I18N.get(valueFormatId), static_cast<unsigned int>(step));
  } else {
    snprintf(stepText, sizeof(stepText), "%d", step);
  }
  char line[64];
  snprintf(line, sizeof(line), "%s %s", I18N.get(labelId), stepText);
  renderer.drawCenteredText(SMALL_FONT_ID, y, line, true);
}

void IntervalSelectionActivity::loop() {
  if (ignoreConfirmRelease) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      ignoreConfirmRelease = false;
      return;
    }
    if (!mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
      ignoreConfirmRelease = false;
    }
  }

  int tx = 0;
  int ty = 0;
  const int screenWidth = renderer.getScreenWidth();
  const int barWidth = std::min(360, std::max(0, screenWidth - 40));
  constexpr int barHeight = 16;
  const int barX = std::max(0, (screenWidth - barWidth) / 2);
  const int barY = 140;

  // Live drag on the slider: once a touch lands on the bar, the value follows the
  // finger until release. Runs before the Back/Confirm handlers because the release
  // of a drag can also register as a swipe (e.g. the left-edge rightward back
  // gesture) — the drag must consume it so it can't cancel or confirm the dialog.
  if (mappedInput.isScreenTouchHeld(tx, ty)) {
    if (draggingBar || (ty >= barY - 20 && ty < barY + barHeight + 20 && tx >= barX && tx < barX + barWidth)) {
      draggingBar = true;
      const int range = std::max(1, maxValue - minValue);
      const int dragged =
          clampedValue(minValue + std::clamp(tx - barX, 0, barWidth - 1) * range / std::max(1, barWidth - 1));
      if (dragged != value) {
        value = dragged;
        requestUpdate();
      }
      return;
    }
  } else if (draggingBar) {
    // Release frame of a drag: swallow the tap/swipe events it produced.
    draggingBar = false;
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    ActivityResult result;
    result.isCancelled = true;
    setResult(std::move(result));
    finish();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    setResult(IntervalResult{static_cast<uint32_t>(value)});
    finish();
    return;
  }

  if (mappedInput.wasScreenTapped(tx, ty)) {
    if (ty >= barY - 20 && ty < barY + barHeight + 20 && tx >= barX && tx < barX + barWidth) {
      const int range = std::max(1, maxValue - minValue);
      value = clampedValue(minValue + (tx - barX) * range / std::max(1, barWidth - 1));
      requestUpdate();
      return;
    }
    if (mappedInput.hasTouch()) {
      const auto ctl = touchControls(screenWidth, barX, barY, barWidth, barHeight);
      if (inRect(ctl.minus, tx, ty)) {
        adjustValue(-smallStep);
        return;
      }
      if (inRect(ctl.plus, tx, ty)) {
        adjustValue(smallStep);
        return;
      }
      if (inRect(ctl.cancel, tx, ty)) {
        ActivityResult result;
        result.isCancelled = true;
        setResult(std::move(result));
        finish();
        return;
      }
      if (inRect(ctl.confirm, tx, ty)) {
        setResult(IntervalResult{static_cast<uint32_t>(value)});
        finish();
        return;
      }
    }
    if (ty >= renderer.getScreenHeight() - 80) {
      if (tx < renderer.getScreenWidth() / 3) {
        ActivityResult result;
        result.isCancelled = true;
        setResult(std::move(result));
        finish();
      } else if (tx > renderer.getScreenWidth() * 2 / 3) {
        setResult(IntervalResult{static_cast<uint32_t>(value)});
        finish();
      }
      return;
    }
  }

  // Touch boards (T5S3) have only the up/down nav buttons: BOOT (nav up)
  // increases, IO48 (nav down) decreases. A press is the small step; holding
  // repeats with the large step.
  if (mappedInput.hasTouch()) {
    buttonNavigator.onPress({MappedInputManager::Button::NavPrevious}, [this] { adjustValue(smallStep); });
    buttonNavigator.onPress({MappedInputManager::Button::NavNext}, [this] { adjustValue(-smallStep); });
    buttonNavigator.onContinuous({MappedInputManager::Button::NavPrevious}, [this] { adjustValue(largeStep); });
    buttonNavigator.onContinuous({MappedInputManager::Button::NavNext}, [this] { adjustValue(-largeStep); });
    return;
  }

  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left}, [this] { adjustValue(-smallStep); });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right}, [this] { adjustValue(smallStep); });

  // On X3 the side buttons sit on the left/right edges of the screen rather than as a vertical up/down
  // rocker (X4), so BTN_UP is physically the left button and BTN_DOWN the right one. Flip the large-step
  // direction there so the left button decreases and the right button increases, matching the layout.
  const int upDelta = gpio.deviceIsX3() ? -largeStep : largeStep;
  const int downDelta = gpio.deviceIsX3() ? largeStep : -largeStep;
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up}, [this, upDelta] { adjustValue(upDelta); });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down},
                                       [this, downDelta] { adjustValue(downDelta); });
}

void IntervalSelectionActivity::render(RenderLock&&) {
  renderer.clearScreen();

  renderer.drawCenteredText(UI_12_FONT_ID, 15, I18N.get(titleId), true, EpdFontFamily::BOLD);

  char formattedValue[32];
  if (maxBoundaryLabelId != StrId::STR_NONE_OPT && value == maxValue) {
    snprintf(formattedValue, sizeof(formattedValue), "%s", I18N.get(maxBoundaryLabelId));
  } else if (valueFormatId != StrId::STR_NONE_OPT) {
    snprintf(formattedValue, sizeof(formattedValue), I18N.get(valueFormatId), static_cast<unsigned int>(value));
  } else {
    snprintf(formattedValue, sizeof(formattedValue), "%d", value);
  }
  renderer.drawCenteredText(UI_12_FONT_ID, 90, formattedValue, true, EpdFontFamily::BOLD);

  const int screenWidth = renderer.getScreenWidth();
  const int barWidth = std::min(360, std::max(0, screenWidth - 40));
  constexpr int barHeight = 16;
  const int barX = std::max(0, (screenWidth - barWidth) / 2);
  const int barY = 140;

  renderer.drawRect(barX, barY, barWidth, barHeight);

  const int range = std::max(1, maxValue - minValue);
  const int fillWidth = (barWidth - 4) * (value - minValue) / range;
  if (fillWidth > 0) {
    renderer.fillRect(barX + 2, barY + 2, fillWidth, barHeight - 4);
  }

  const int knobX = std::max(barX + 2, barX + 2 + fillWidth - 2);
  renderer.fillRect(knobX, barY - 4, 4, barHeight + 8, true);

  // Two-line step hint: front buttons do the small step, side buttons the large step. Built from
  // separate label + value strings (rather than splitting one localized sentence) so the layout
  // doesn't depend on translators preserving a hidden separator.
  const bool navButtonsOnly = mappedInput.hasTouch();
  drawStepHintLine(barY + 30, navButtonsOnly ? StrId::STR_STEP_HINT_NAV : StrId::STR_STEP_HINT_FRONT, smallStep);
  drawStepHintLine(barY + 52, navButtonsOnly ? StrId::STR_STEP_HINT_HOLD : StrId::STR_STEP_HINT_SIDE, largeStep);

  if (mappedInput.hasTouch()) {
    const auto ctl = touchControls(screenWidth, barX, barY, barWidth, barHeight);
    drawBoxButton(renderer, ctl.minus, "-");
    drawBoxButton(renderer, ctl.plus, "+");
    drawBoxButton(renderer, ctl.cancel, tr(STR_CANCEL));
    drawBoxButton(renderer, ctl.confirm, tr(STR_CONFIRM));
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), "-", "+");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer();
}

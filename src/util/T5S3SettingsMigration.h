#pragma once

#include <cstdint>

#include "HomeButtonInput.h"

// Settings written by the T5S3 fork before it took upstream 2.1.0. The fork
// stored one short-click list for the power, IO48 and home keys; upstream
// numbers the power key actions differently and gives the home key its own.
namespace t5s3migration {

// The fork's stored values. They never change.
enum class LegacyShortClick : uint8_t { Ignore, Sleep, PageUp, PageTurn, ForceRefresh, Footnotes, FrontLight, Count };

// The stored CrossPointSettings::SHORT_PWRBTN values these map to (checked
// against the enum in CrossPointSettings.cpp).
namespace power {
constexpr uint8_t IGNORE = 0;
constexpr uint8_t SLEEP = 1;
constexpr uint8_t PAGE_TURN = 2;
constexpr uint8_t FORCE_REFRESH = 3;
constexpr uint8_t FOOTNOTES = 4;
constexpr uint8_t FRONTLIGHT = 10;
constexpr uint8_t PAGE_UP = 11;
}  // namespace power

constexpr uint8_t powerAction(const uint8_t legacy) {
  switch (static_cast<LegacyShortClick>(legacy)) {
    case LegacyShortClick::Sleep:
      return power::SLEEP;
    case LegacyShortClick::PageUp:
      return power::PAGE_UP;
    case LegacyShortClick::PageTurn:
      return power::PAGE_TURN;
    case LegacyShortClick::ForceRefresh:
      return power::FORCE_REFRESH;
    case LegacyShortClick::Footnotes:
      return power::FOOTNOTES;
    case LegacyShortClick::FrontLight:
      return power::FRONTLIGHT;
    default:
      return power::IGNORE;
  }
}

// Home key layout, applied once per version to every T5S3 settings file:
// tap switches the frontlight (no double tap, so no tap delay), long press
// goes Home, and the bottom-edge swipe up opens the reader menu.
constexpr const char* HOME_KEY_LAYOUT_KEY = "t5s3HomeKeyLayout";
constexpr uint8_t HOME_KEY_LAYOUT_VERSION = 2;
constexpr HomeButtonAction HOME_TAP = HomeButtonAction::ToggleFrontlight;
constexpr HomeButtonAction HOME_DOUBLE_TAP = HomeButtonAction::Ignore;
constexpr HomeButtonAction HOME_LONG_PRESS = HomeButtonAction::Home;
// CrossPointSettings::READER_MENU_SWIPE_UP (checked in CrossPointSettings.cpp).
constexpr uint8_t READER_MENU_SWIPE_UP = 2;

constexpr bool needsHomeKeyLayout(const uint8_t storedVersion) { return storedVersion < HOME_KEY_LAYOUT_VERSION; }

}  // namespace t5s3migration

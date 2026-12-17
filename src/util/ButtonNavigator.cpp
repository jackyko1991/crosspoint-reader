#include "ButtonNavigator.h"

#include <HalGPIO.h>

#include <algorithm>

const MappedInputManager* ButtonNavigator::mappedInput = nullptr;

#ifndef TOUCH_SELECT_SCROLL
#define TOUCH_SELECT_SCROLL 0
#endif

namespace {
int listItemCount = -1;
int listPageItems = 0;

// Page-scroll step for touch-select mode. The caller's index space is either the
// last drawn list itself, or that list behind one leading header slot (settings:
// index 0 is the tab bar). Anything else (home menu, small pickers) has nothing
// to scroll, so the index stays put.
int touchScrollIndex(const int currentIndex, const int totalItems, const bool forward) {
  int offset;
  if (totalItems == listItemCount) {
    offset = 0;
  } else if (totalItems == listItemCount + 1) {
    offset = 1;
  } else {
    return currentIndex;
  }
  if (listPageItems <= 0 || listItemCount <= listPageItems) return currentIndex;
  const int listIndex = std::max(0, currentIndex - offset);
  const int page = listIndex / listPageItems;
  const int lastPage = (listItemCount - 1) / listPageItems;
  if (forward) {
    return page < lastPage ? (page + 1) * listPageItems + offset : currentIndex;
  }
  return page > 0 ? (page - 1) * listPageItems + offset : currentIndex;
}
}  // namespace

bool ButtonNavigator::touchSelectMode() { return TOUCH_SELECT_SCROLL && gpio.hasTouch(); }

void ButtonNavigator::noteListLayout(const int itemCount, const int pageItems) {
  listItemCount = itemCount;
  listPageItems = pageItems;
}

void ButtonNavigator::onNext(const Callback& callback) {
  onNextPress(callback);
  onNextContinuous(callback);
}

void ButtonNavigator::onPrevious(const Callback& callback) {
  onPreviousPress(callback);
  onPreviousContinuous(callback);
}

void ButtonNavigator::onPressAndContinuous(const Buttons& buttons, const Callback& callback) {
  onPress(buttons, callback);
  onContinuous(buttons, callback);
}

void ButtonNavigator::onNextPress(const Callback& callback) { onPress(getNextButtons(), callback); }

void ButtonNavigator::onPreviousPress(const Callback& callback) { onPress(getPreviousButtons(), callback); }

void ButtonNavigator::onNextRelease(const Callback& callback) { onRelease(getNextButtons(), callback); }

void ButtonNavigator::onPreviousRelease(const Callback& callback) { onRelease(getPreviousButtons(), callback); }

void ButtonNavigator::onNextContinuous(const Callback& callback) { onContinuous(getNextButtons(), callback); }

void ButtonNavigator::onPreviousContinuous(const Callback& callback) { onContinuous(getPreviousButtons(), callback); }

void ButtonNavigator::onPress(const Buttons& buttons, const Callback& callback) {
  const bool wasPressed = std::any_of(buttons.begin(), buttons.end(), [](const MappedInputManager::Button button) {
    return mappedInput != nullptr && mappedInput->wasPressed(button);
  });

  if (wasPressed) {
    callback();
  }
}

void ButtonNavigator::onRelease(const Buttons& buttons, const Callback& callback) {
  const bool wasReleased = std::any_of(buttons.begin(), buttons.end(), [](const MappedInputManager::Button button) {
    return mappedInput != nullptr && mappedInput->wasReleased(button);
  });

  if (wasReleased) {
    if (lastContinuousNavTime == 0) {
      callback();
    }

    lastContinuousNavTime = 0;
  }
}

void ButtonNavigator::onContinuous(const Buttons& buttons, const Callback& callback) {
  const bool isPressed = std::any_of(buttons.begin(), buttons.end(), [this](const MappedInputManager::Button button) {
    return mappedInput != nullptr && mappedInput->isPressed(button) && shouldNavigateContinuously();
  });

  if (isPressed) {
    callback();
    lastContinuousNavTime = millis();
  }
}

bool ButtonNavigator::shouldNavigateContinuously() const {
  if (!mappedInput) return false;

  const bool buttonHeldLongEnough = mappedInput->getHeldTime() > continuousStartMs;
  const bool navigationIntervalElapsed = (millis() - lastContinuousNavTime) > continuousIntervalMs;

  return buttonHeldLongEnough && navigationIntervalElapsed;
}

int ButtonNavigator::nextIndex(const int currentIndex, const int totalItems) {
  if (totalItems <= 0) return 0;
  if (touchSelectMode()) return touchScrollIndex(currentIndex, totalItems, true);

  // Calculate the next index with wrap-around
  return (currentIndex + 1) % totalItems;
}

int ButtonNavigator::previousIndex(const int currentIndex, const int totalItems) {
  if (totalItems <= 0) return 0;
  if (touchSelectMode()) return touchScrollIndex(currentIndex, totalItems, false);

  // Calculate the previous index with wrap-around
  return (currentIndex + totalItems - 1) % totalItems;
}

int ButtonNavigator::nextPageIndex(const int currentIndex, const int totalItems, const int itemsPerPage) {
  if (totalItems <= 0 || itemsPerPage <= 0) return 0;
  if (touchSelectMode()) return touchScrollIndex(currentIndex, totalItems, true);

  // When items fit on one page, use index navigation instead
  if (totalItems <= itemsPerPage) {
    return nextIndex(currentIndex, totalItems);
  }

  const int lastPageIndex = (totalItems - 1) / itemsPerPage;
  const int currentPageIndex = currentIndex / itemsPerPage;

  if (currentPageIndex < lastPageIndex) {
    return (currentPageIndex + 1) * itemsPerPage;
  }

  return 0;
}

int ButtonNavigator::previousPageIndex(const int currentIndex, const int totalItems, const int itemsPerPage) {
  if (totalItems <= 0 || itemsPerPage <= 0) return 0;
  if (touchSelectMode()) return touchScrollIndex(currentIndex, totalItems, false);

  // When items fit on one page, use index navigation instead
  if (totalItems <= itemsPerPage) {
    return previousIndex(currentIndex, totalItems);
  }

  const int lastPageIndex = (totalItems - 1) / itemsPerPage;
  const int currentPageIndex = currentIndex / itemsPerPage;

  if (currentPageIndex > 0) {
    return (currentPageIndex - 1) * itemsPerPage;
  }

  return lastPageIndex * itemsPerPage;
}

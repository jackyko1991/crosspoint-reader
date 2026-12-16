#pragma once

#include "MappedInputManager.h"
#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

class GfxRenderer;

// Centered brightness popup for boards with a frontlight (see
// HalDisplay::hasFrontlight()). Shows a [-] [level%] [+] row plus a separate
// [Toggle] on/off control; adjusts the physical frontlight live as the user
// changes it. Auto-dismisses after a short idle timeout so it doesn't require
// an explicit Back/Confirm press.
class FrontlightPopupActivity final : public Activity {
 public:
  explicit FrontlightPopupActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  static constexpr uint8_t STEP_PERCENT = 10;
  static constexpr unsigned long IDLE_DISMISS_MS = 4000;

  uint8_t brightness_ = 0;
  bool isOn_ = true;
  unsigned long lastActivityAt_ = 0;
  bool draggingBar_ = false;
  ButtonNavigator buttonNavigator_;

  void adjustBrightness(int delta);
  void toggleOnOff();
  void dismiss();
};

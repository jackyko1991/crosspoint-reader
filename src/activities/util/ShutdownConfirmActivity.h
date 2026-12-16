#pragma once

#include "MappedInputManager.h"
#include "activities/Activity.h"
#include "components/OptionPopup.h"

class GfxRenderer;

// Confirms, then requests a real power-off (BQ25896 BATFET disconnect, not
// deep sleep — see HalPowerManager::requestShutdown()). Only meaningful on
// boards with a charger IC (currently the T5S3); requestShutdown() itself
// refuses safely elsewhere, so this activity degrades to just showing the
// refusal reason rather than needing a separate capability check to push it.
class ShutdownConfirmActivity final : public Activity {
 public:
  explicit ShutdownConfirmActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum class State { Confirming, ShuttingDown, Refused };
  State state_ = State::Confirming;
  OptionPopup popup_;

  void onOptionSelected(int index);
};

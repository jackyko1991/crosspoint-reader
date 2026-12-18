#pragma once

#include "activities/Activity.h"

// "USB Transfer": shows the SD card to a computer as a USB drive so books can
// be copied straight onto it. Only in builds with FREEINK_CAP_USB_MSC. While
// active the reader does not touch the card at all; when the transfer ends
// (eject, Done, lost link, card error or timeout) the reader restarts, so
// every cache and listing sees the new files.
class UsbTransferActivity final : public Activity {
 public:
  explicit UsbTransferActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("UsbTransfer", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return true; }
  static inline bool showProgress = true;  // test hook: serial CMD:USB NOPROG turns it off
  void onExit() override;

 private:
  enum class State { Starting, Waiting, Connected, Failed, Restarting };
  State state = State::Starting;
  bool hostSeen = false;
  unsigned long hostLostMs = 0;
  unsigned long waitStartMs = 0;
  static constexpr unsigned long kHostWaitMs = 5UL * 60UL * 1000UL;  // as upstream's USB Drive
  const char* restartReason = nullptr;
  // On-screen copy progress (Finder's own bar is unreliable for slow drives).
  uint32_t lastKb = 0;         // written KB at the last sample
  unsigned long lastKbMs = 0;  // time of the last sample
  uint32_t shownKb = 0;        // KB shown on screen
  uint32_t rateKbs = 0;        // KB/s over the last sample
  bool copying = false;
  struct PowerHold;
  PowerHold* powerHold = nullptr;  // full CPU speed while the host owns the card
  void finishAndRestart();
};
